//
// This file is part of the aMule Project.
//
// Copyright (c) 2004-2011 Angel Vidal ( kry@amule.org )
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
//
// Any parts of this program derived from the xMule, lMule or eMule project,
// or contributed by third-party developers are copyrighted by their
// respective authors.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

#include <wx/file.h>

#include "SHAHashSet.h"
#include "amule.h"
#include "MemFile.h"
#include "Preferences.h"
#include "SHA.h"
#include "updownclient.h"
#include "DownloadQueue.h"
#include "PartFile.h"
#include "Logger.h"
#include "NetworkFunctions.h" // Needed for Uint32toStringIP
#include <common/Format.h>

#include <algorithm> // Needed for std::find_if

// The limits are set very high for this version and may be lowered later: to make a hash
// trustworthy, at least 10 unique IPs (255.255.128.0) must have sent it, and if we received more
// than one hash for the file, one hash has to come from more than 95% of all unique IPs.
#define MINUNIQUEIPS_TOTRUST 10 // how many unique IPs have to send us a hash to make it trustworthy
#define MINPERCENTAGE_TOTRUST \
	92 // how many percentage of clients have to send the same hash to make it trustworthy

CAICHRequestedDataList CAICHHashSet::m_liRequestedData;

// Lazily-built index mapping root hash to file offset in known2.met. See SaveHashSet (dedup-on-
// append) and LoadHashSet (O(1) lookup for incoming AICH requests) for usage.
wxMutex CAICHHashSet::s_rootHashCacheMutex;
std::unordered_map<CAICHHash, uint64> CAICHHashSet::s_rootHashCache;
bool CAICHHashSet::s_rootHashCacheLoaded = false;

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHash
wxString CAICHHash::GetString() const
{
	return EncodeBase32(m_abyBuffer, HASHSIZE);
}

void CAICHHash::Read(CFileDataIO *file)
{
	file->Read(m_abyBuffer, HASHSIZE);
}

void CAICHHash::Write(CFileDataIO *file) const
{
	file->Write(m_abyBuffer, HASHSIZE);
}

unsigned int CAICHHash::DecodeBase32(const wxString &base32)
{
	return ::DecodeBase32(base32, HASHSIZE, m_abyBuffer);
}

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHashTree

CAICHHashTree::CAICHHashTree(uint64 nDataSize, bool bLeftBranch, uint64 nBaseSize)
{
	m_nDataSize = nDataSize;
	m_nBaseSize = nBaseSize;
	m_bIsLeftBranch = bLeftBranch;
	m_pLeftTree = NULL;
	m_pRightTree = NULL;
	m_bHashValid = false;
}

CAICHHashTree::~CAICHHashTree()
{
	delete m_pLeftTree;
	delete m_pRightTree;
}

// recursive
CAICHHashTree *CAICHHashTree::FindHash(uint64 nStartPos, uint64 nSize, uint8 *nLevel)
{
	(*nLevel)++;

	wxCHECK(*nLevel <= 22, NULL);
	wxCHECK(nStartPos + nSize <= m_nDataSize, NULL);
	wxCHECK(nSize <= m_nDataSize, NULL);

	if (nStartPos == 0 && nSize == m_nDataSize) {
		return this;
	} else if (m_nDataSize <= m_nBaseSize) { // sanity
		// this is already the last level, can't go deeper
		wxFAIL;
		return NULL;
	} else {
		uint64 nBlocks = m_nDataSize / m_nBaseSize + ((m_nDataSize % m_nBaseSize != 0) ? 1 : 0);
		uint64 nLeft = (((m_bIsLeftBranch) ? nBlocks + 1 : nBlocks) / 2) * m_nBaseSize;
		uint64 nRight = m_nDataSize - nLeft;
		if (nStartPos < nLeft) {
			if (nStartPos + nSize > nLeft) { // sanity
				wxFAIL;
				return NULL;
			}

			if (m_pLeftTree == NULL) {
				m_pLeftTree = new CAICHHashTree(
					nLeft, true, (nLeft <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE);
			} else {
				wxASSERT(m_pLeftTree->m_nDataSize == nLeft);
			}

			return m_pLeftTree->FindHash(nStartPos, nSize, nLevel);
		} else {
			nStartPos -= nLeft;
			if (nStartPos + nSize > nRight) { // sanity
				wxFAIL;
				return NULL;
			}

			if (m_pRightTree == NULL) {
				m_pRightTree = new CAICHHashTree(
					nRight, false, (nRight <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE);
			} else {
				wxASSERT(m_pRightTree->m_nDataSize == nRight);
			}

			return m_pRightTree->FindHash(nStartPos, nSize, nLevel);
		}
	}
}

// As FindHash(), but creates nothing, and only finds a node whose path from here holds hashes.
const CAICHHashTree *CAICHHashTree::FindExistingHash(uint64 nStartPos, uint64 nSize, uint8 *nLevel) const
{
	(*nLevel)++;

	wxCHECK(*nLevel <= 22, nullptr);
	wxCHECK(nStartPos + nSize <= m_nDataSize, nullptr);
	wxCHECK(nSize <= m_nDataSize, nullptr);

	if (nStartPos == 0 && nSize == m_nDataSize) {
		return m_bHashValid ? this : nullptr;
	}
	wxCHECK(m_nDataSize > m_nBaseSize, nullptr); // already the last level

	uint64 nBlocks = m_nDataSize / m_nBaseSize + ((m_nDataSize % m_nBaseSize != 0) ? 1 : 0);
	uint64 nLeft = (((m_bIsLeftBranch) ? nBlocks + 1 : nBlocks) / 2) * m_nBaseSize;
	uint64 nRight = m_nDataSize - nLeft;
	if (nStartPos < nLeft) {
		wxCHECK(nStartPos + nSize <= nLeft, nullptr);
		if (m_pLeftTree == nullptr || !m_pLeftTree->m_bHashValid) {
			return nullptr;
		}
		return m_pLeftTree->FindExistingHash(nStartPos, nSize, nLevel);
	}
	nStartPos -= nLeft;
	wxCHECK(nStartPos + nSize <= nRight, nullptr);
	if (m_pRightTree == nullptr || !m_pRightTree->m_bHashValid) {
		return nullptr;
	}
	return m_pRightTree->FindExistingHash(nStartPos, nSize, nLevel);
}

// Recursive: calculates the missing hash from the existing ones, overwriting existing hashes. Fails
// if no hash is found for any branch.
bool CAICHHashTree::ReCalculateHash(CAICHHashAlgo *hashalg, bool bDontReplace)
{
	if (m_pLeftTree && m_pRightTree) {
		if (!m_pLeftTree->ReCalculateHash(hashalg, bDontReplace) ||
			!m_pRightTree->ReCalculateHash(hashalg, bDontReplace)) {
			return false;
		}
		if (bDontReplace && m_bHashValid) {
			return true;
		}
		if (m_pRightTree->m_bHashValid && m_pLeftTree->m_bHashValid) {
			hashalg->Reset();
			hashalg->Add(m_pLeftTree->m_Hash.GetRawHash(), HASHSIZE);
			hashalg->Add(m_pRightTree->m_Hash.GetRawHash(), HASHSIZE);
			hashalg->Finish(m_Hash);
			m_bHashValid = true;
			return true;
		} else {
			return m_bHashValid;
		}
	} else if (m_pLeftTree == NULL && m_pRightTree == NULL) {
		return true;
	} else {
		AddDebugLogLineN(logSHAHashSet, "ReCalculateHash failed - Hashtree incomplete");
		return false;
	}
}

bool CAICHHashTree::VerifyHashTree(CAICHHashAlgo *hashalg, bool bDeleteBadTrees)
{
	if (!m_bHashValid) {
		wxFAIL;
		if (bDeleteBadTrees) {
			if (m_pLeftTree) {
				delete m_pLeftTree;
				m_pLeftTree = NULL;
			}
			if (m_pRightTree) {
				delete m_pRightTree;
				m_pRightTree = NULL;
			}
		}
		AddDebugLogLineN(logSHAHashSet, "VerifyHashTree - No masterhash available");
		return false;
	}

	// calculated missing hashs without overwriting anything
	if (m_pLeftTree && !m_pLeftTree->m_bHashValid) {
		m_pLeftTree->ReCalculateHash(hashalg, true);
	}
	if (m_pRightTree && !m_pRightTree->m_bHashValid) {
		m_pRightTree->ReCalculateHash(hashalg, true);
	}

	if ((m_pRightTree && m_pRightTree->m_bHashValid) ^ (m_pLeftTree && m_pLeftTree->m_bHashValid)) {
		// one branch can never be verified
		if (bDeleteBadTrees) {
			if (m_pLeftTree) {
				delete m_pLeftTree;
				m_pLeftTree = NULL;
			}
			if (m_pRightTree) {
				delete m_pRightTree;
				m_pRightTree = NULL;
			}
		}
		AddDebugLogLineN(logSHAHashSet, "VerifyHashSet failed - Hashtree incomplete");
		return false;
	}
	if ((m_pRightTree && m_pRightTree->m_bHashValid) && (m_pLeftTree && m_pLeftTree->m_bHashValid)) {
		// check verify the hashs of both child nodes against my hash

		CAICHHash CmpHash;
		hashalg->Reset();
		hashalg->Add(m_pLeftTree->m_Hash.GetRawHash(), HASHSIZE);
		hashalg->Add(m_pRightTree->m_Hash.GetRawHash(), HASHSIZE);
		hashalg->Finish(CmpHash);

		if (m_Hash != CmpHash) {
			if (bDeleteBadTrees) {
				if (m_pLeftTree) {
					delete m_pLeftTree;
					m_pLeftTree = NULL;
				}
				if (m_pRightTree) {
					delete m_pRightTree;
					m_pRightTree = NULL;
				}
			}
			return false;
		}
		return m_pLeftTree->VerifyHashTree(hashalg, bDeleteBadTrees) &&
		       m_pRightTree->VerifyHashTree(hashalg, bDeleteBadTrees);
	}

	// last hash in branch - nothing below to verify

	// As eMule 0.70b: a branch without a hash may still hold hashes further down, which were never
	// compared with this one. Drop it, or recovery data that leaves out the siblings on a part's
	// path would keep its unchecked block hashes.
	if (bDeleteBadTrees) {
		if (m_pLeftTree && !m_pLeftTree->m_bHashValid) {
			delete m_pLeftTree;
			m_pLeftTree = nullptr;
		}
		if (m_pRightTree && !m_pRightTree->m_bHashValid) {
			delete m_pRightTree;
			m_pRightTree = nullptr;
		}
	}
	return true;
}

void CAICHHashTree::SetBlockHash(uint64 nSize, uint64 nStartPos, CAICHHashAlgo *pHashAlg)
{
	wxASSERT(nSize <= EMBLOCKSIZE);
	CAICHHashTree *pToInsert = FindHash(nStartPos, nSize);
	if (pToInsert == NULL) { // sanity
		wxFAIL;
		AddDebugLogLineN(
			logSHAHashSet, "Critical Error: Failed to Insert SHA-HashBlock, FindHash() failed!");
		return;
	}

	if (pToInsert->m_nBaseSize != EMBLOCKSIZE || pToInsert->m_nDataSize != nSize) {
		wxFAIL;
		AddDebugLogLineN(
			logSHAHashSet, "Critical Error: Logical error on values in SetBlockHashFromData");
		return;
	}

	pHashAlg->Finish(pToInsert->m_Hash);
	pToInsert->m_bHashValid = true;
}

bool CAICHHashTree::CreatePartRecoveryData(
	uint64 nStartPos, uint64 nSize, CFileDataIO *fileDataOut, uint32 wHashIdent, bool b32BitIdent)
{
	wxCHECK(nStartPos + nSize <= m_nDataSize, false);
	wxCHECK(nSize <= m_nDataSize, false);

	if (nStartPos == 0 && nSize == m_nDataSize) {
		// this is the searched part, now write all blocks of this part
		// hashident for this level will be adjusted by WriteLowestLevelHash
		return WriteLowestLevelHashs(fileDataOut, wHashIdent, false, b32BitIdent);
	} else if (m_nDataSize <= m_nBaseSize) { // sanity
		// this is already the last level, can't go deeper
		wxFAIL;
		return false;
	} else {
		wHashIdent <<= 1;
		wHashIdent |= (m_bIsLeftBranch) ? 1 : 0;

		uint64 nBlocks = m_nDataSize / m_nBaseSize + ((m_nDataSize % m_nBaseSize != 0) ? 1 : 0);
		uint64 nLeft = (((m_bIsLeftBranch) ? nBlocks + 1 : nBlocks) / 2) * m_nBaseSize;
		uint64 nRight = m_nDataSize - nLeft;
		if (m_pLeftTree == NULL || m_pRightTree == NULL) {
			wxFAIL;
			return false;
		}
		if (nStartPos < nLeft) {
			if (nStartPos + nSize > nLeft || !m_pRightTree->m_bHashValid) { // sanity
				wxFAIL;
				return false;
			}
			m_pRightTree->WriteHash(fileDataOut, wHashIdent, b32BitIdent);
			return m_pLeftTree->CreatePartRecoveryData(
				nStartPos, nSize, fileDataOut, wHashIdent, b32BitIdent);
		} else {
			nStartPos -= nLeft;
			if (nStartPos + nSize > nRight || !m_pLeftTree->m_bHashValid) { // sanity
				wxFAIL;
				return false;
			}
			m_pLeftTree->WriteHash(fileDataOut, wHashIdent, b32BitIdent);
			return m_pRightTree->CreatePartRecoveryData(
				nStartPos, nSize, fileDataOut, wHashIdent, b32BitIdent);
		}
	}
}

void CAICHHashTree::WriteHash(CFileDataIO *fileDataOut, uint32 wHashIdent, bool b32BitIdent) const
{
	wxASSERT(m_bHashValid);
	wHashIdent <<= 1;
	wHashIdent |= (m_bIsLeftBranch) ? 1 : 0;

	if (!b32BitIdent) {
		wxASSERT(wHashIdent <= 0xFFFF);
		fileDataOut->WriteUInt16((uint16)wHashIdent);
	} else {
		fileDataOut->WriteUInt32(wHashIdent);
	}

	m_Hash.Write(fileDataOut);
}

// write lowest level hashs into file, ordered from left to right optional without identifier
bool CAICHHashTree::WriteLowestLevelHashs(
	CFileDataIO *fileDataOut, uint32 wHashIdent, bool bNoIdent, bool b32BitIdent) const
{
	wHashIdent <<= 1;
	wHashIdent |= (m_bIsLeftBranch) ? 1 : 0;
	if (m_pLeftTree == NULL && m_pRightTree == NULL) {
		if (m_nDataSize <= m_nBaseSize && m_bHashValid) {
			if (!bNoIdent && !b32BitIdent) {
				wxASSERT(wHashIdent <= 0xFFFF);
				fileDataOut->WriteUInt16((uint16)wHashIdent);
			} else if (!bNoIdent && b32BitIdent) {
				fileDataOut->WriteUInt32(wHashIdent);
			}

			m_Hash.Write(fileDataOut);
			return true;
		} else {
			wxFAIL;
			return false;
		}
	} else if (m_pLeftTree == NULL || m_pRightTree == NULL) {
		wxFAIL;
		return false;
	} else {
		return m_pLeftTree->WriteLowestLevelHashs(fileDataOut, wHashIdent, bNoIdent, b32BitIdent) &&
		       m_pRightTree->WriteLowestLevelHashs(fileDataOut, wHashIdent, bNoIdent, b32BitIdent);
	}
}

// recover all low level hashs from given data. hashs are assumed to be ordered in left to right - no
// identifier used
bool CAICHHashTree::LoadLowestLevelHashs(CFileDataIO *fileInput)
{
	if (m_nDataSize <= m_nBaseSize) { // sanity
		// lowest level, read hash
		m_Hash.Read(fileInput);
		m_bHashValid = true;
		return true;
	} else {
		uint64 nBlocks = m_nDataSize / m_nBaseSize + ((m_nDataSize % m_nBaseSize != 0) ? 1 : 0);
		uint64 nLeft = (((m_bIsLeftBranch) ? nBlocks + 1 : nBlocks) / 2) * m_nBaseSize;
		uint64 nRight = m_nDataSize - nLeft;
		if (m_pLeftTree == NULL) {
			m_pLeftTree =
				new CAICHHashTree(nLeft, true, (nLeft <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE);
		} else {
			wxASSERT(m_pLeftTree->m_nDataSize == nLeft);
		}
		if (m_pRightTree == NULL) {
			m_pRightTree = new CAICHHashTree(
				nRight, false, (nRight <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE);
		} else {
			wxASSERT(m_pRightTree->m_nDataSize == nRight);
		}
		return m_pLeftTree->LoadLowestLevelHashs(fileInput) &&
		       m_pRightTree->LoadLowestLevelHashs(fileInput);
	}
}

// write the hash, specified by wHashIdent, with Data from fileInput.
bool CAICHHashTree::SetHash(CFileDataIO *fileInput, uint32 wHashIdent, sint8 nLevel, bool bAllowOverwrite)
{
	if (nLevel == (-1)) {
		// first call, check how many level we need to go
		uint8 i = 0;
		for (; i != 32 && (wHashIdent & 0x80000000) == 0; ++i) {
			wHashIdent <<= 1;
		}
		if (i > 31) {
			AddDebugLogLineN(
				logSHAHashSet, "CAICHHashTree::SetHash - found invalid HashIdent (0)");
			return false;
		} else {
			nLevel = 31 - i;
		}
	}
	if (nLevel == 0) {
		if (m_bHashValid && !bAllowOverwrite) {
			// not allowed to overwrite this hash, however move the filepointer as if we read a
			// hash
			fileInput->Seek(HASHSIZE, wxFromCurrent);
			return true;
		}
		m_Hash.Read(fileInput);
		m_bHashValid = true;
		return true;
	} else if (m_nDataSize <= m_nBaseSize) {
		// The last level already: the identifier, which a peer sends, is too deep.
		return false;
	} else {
		// adjust ident to point the path to the next node
		wHashIdent <<= 1;
		nLevel--;
		uint64 nBlocks = m_nDataSize / m_nBaseSize + ((m_nDataSize % m_nBaseSize != 0) ? 1 : 0);
		uint64 nLeft = (((m_bIsLeftBranch) ? nBlocks + 1 : nBlocks) / 2) * m_nBaseSize;
		uint64 nRight = m_nDataSize - nLeft;
		if ((wHashIdent & 0x80000000) > 0) {
			if (m_pLeftTree == NULL) {
				m_pLeftTree = new CAICHHashTree(
					nLeft, true, (nLeft <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE);
			} else {
				wxASSERT(m_pLeftTree->m_nDataSize == nLeft);
			}
			return m_pLeftTree->SetHash(fileInput, wHashIdent, nLevel);
		} else {
			if (m_pRightTree == NULL) {
				m_pRightTree = new CAICHHashTree(
					nRight, false, (nRight <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE);
			} else {
				wxASSERT(m_pRightTree->m_nDataSize == nRight);
			}
			return m_pRightTree->SetHash(fileInput, wHashIdent, nLevel);
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHUntrustedHash
namespace
{
//! An IPv4 key is a /20; an IPv6 key is only a hash of its /48.
wxString SigningKeyText(uint32 key)
{
	if (key & CAICHUntrustedHash::kIPv6KeyBit) {
		return CFormat("IPv6 /48 key %08x") % key;
	}
	return CFormat("IP/20 %s") % Uint32toStringIP(key);
}
} // namespace

bool CAICHUntrustedHash::AddSigningKey(uint32 key, bool testOnly)
{
	if (testOnly) {
		return m_adwIpsSigning.count(key) == 0;
	}
	return m_adwIpsSigning.insert(key).second;
}

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHashSet
CAICHHashSet::CAICHHashSet(CKnownFile *pOwner)
: m_pHashTree(0, true, PARTSIZE)
{
	m_eStatus = AICH_EMPTY;
	m_pOwner = pOwner;
}

CAICHHashSet::~CAICHHashSet(void)
{
	FreeHashSet();
}

bool CAICHHashSet::CreatePartRecoveryData(uint64 nPartStartPos, CFileDataIO *fileDataOut, bool bDbgDontLoad)
{
	if (m_pOwner == nullptr || fileDataOut == nullptr) {
		return false;
	}
	if (m_pOwner->IsPartFile() || m_eStatus != AICH_HASHSETCOMPLETE) {
		wxFAIL;
		return false;
	}
	// Recovery data describes a complete part, starting at a part boundary.
	// Reject invalid offsets before subtracting or looking up a tree range.
	if (nPartStartPos >= m_pOwner->GetFileSize() || nPartStartPos % PARTSIZE != 0) {
		AddDebugLogLineN(logSHAHashSet,
			CFormat("Created RecoveryData error: invalid part start %llu for file '%s'") %
				nPartStartPos % m_pOwner->GetFileName());
		return false;
	}
	if (m_pHashTree.m_nDataSize <= EMBLOCKSIZE) {
		wxFAIL;
		return false;
	}
	if (!bDbgDontLoad) {
		if (!LoadHashSet()) {
			AddDebugLogLineN(logSHAHashSet,
				CFormat("Created RecoveryData error: failed to load hashset. File: %s") %
					m_pOwner->GetFileName());
			SetStatus(AICH_ERROR);
			return false;
		}
	}
	bool bResult;
	uint8 nLevel = 0;
	uint32 nPartSize = min<uint64>(PARTSIZE, m_pOwner->GetFileSize() - nPartStartPos);
	m_pHashTree.FindHash(nPartStartPos, nPartSize, &nLevel);
	uint16 nHashsToWrite =
		(nLevel - 1) + nPartSize / EMBLOCKSIZE + ((nPartSize % EMBLOCKSIZE != 0) ? 1 : 0);
	const bool bUse32BitIdentifier = m_pOwner->IsLargeFile();

	if (bUse32BitIdentifier) {
		fileDataOut->WriteUInt16(0); // no 16bit hashs to write
	}

	fileDataOut->WriteUInt16(nHashsToWrite);
	uint64 nCheckFilePos = fileDataOut->GetPosition();
	if (m_pHashTree.CreatePartRecoveryData(
		    nPartStartPos, nPartSize, fileDataOut, 0, bUse32BitIdentifier)) {
		if (nHashsToWrite * (HASHSIZE + (bUse32BitIdentifier ? 4u : 2u)) !=
			fileDataOut->GetPosition() - nCheckFilePos) {
			wxFAIL;
			AddDebugLogLineN(logSHAHashSet,
				CFormat("Created RecoveryData has wrong length. File: %s") %
					m_pOwner->GetFileName());
			bResult = false;
			SetStatus(AICH_ERROR);
		} else {
			bResult = true;
		}
	} else {
		AddDebugLogLineN(logSHAHashSet,
			CFormat("Failed to create RecoveryData for '%s'") % m_pOwner->GetFileName());
		bResult = false;
		SetStatus(AICH_ERROR);
	}
	if (!bUse32BitIdentifier) {
		fileDataOut->WriteUInt16(0); // no 32bit hashs to write
	}

	if (!bDbgDontLoad) {
		FreeHashSet();
	}
	return bResult;
}

wxString CAICHHashSet::OwnerName() const
{
	return m_pOwner ? m_pOwner->GetFileName().GetPrintable() : wxString();
}

bool CAICHHashSet::ReadRecoveryData(uint64 nPartStartPos, CMemFile *fileDataIn)
{
	if (fileDataIn == nullptr || nPartStartPos >= m_pHashTree.m_nDataSize ||
		nPartStartPos % PARTSIZE != 0) {
		return false;
	}
	if (/*eMule TODO !m_pOwner->IsPartFile() ||*/ !(
		m_eStatus == AICH_VERIFIED || m_eStatus == AICH_TRUSTED)) {
		wxFAIL;
		return false;
	}

	/* V2 AICH Hash Packet:
	     <count1 uint16>                                  16-bit hashes to read
	     (<identifier uint16><hash HASHSIZE>)[count1]     AICH hashes
	     <count2 uint16>                                  32-bit hashes to read
	     (<identifier uint32><hash HASHSIZE>)[count2]     AICH hashes
	*/

	// at this time we check the recoverydata for the correct ammounts of hashs only
	// all hash are then taken into the tree, depending on there hashidentifier (except the masterhash)

	uint8 nLevel = 0;
	// The tree spans the file (CKnownFile::SetFileSize), so no owner is needed here.
	uint32 nPartSize = min<uint64>(PARTSIZE, m_pHashTree.m_nDataSize - nPartStartPos);
	m_pHashTree.FindHash(nPartStartPos, nPartSize, &nLevel);
	uint16 nHashsToRead =
		(nLevel - 1) + nPartSize / EMBLOCKSIZE + ((nPartSize % EMBLOCKSIZE != 0) ? 1 : 0);

	// read hashs with 16 bit identifier
	uint16 nHashsAvailable = fileDataIn->ReadUInt16();
	if (fileDataIn->GetLength() - fileDataIn->GetPosition() < nHashsToRead * (HASHSIZE + 2u) ||
		(nHashsToRead != nHashsAvailable && nHashsAvailable != 0)) {
		// this check is redundant, CSafememfile would catch such an error too
		AddDebugLogLineN(logSHAHashSet,
			CFormat("Failed to read RecoveryData for '%s' - Received datasize/amounts of hashs "
				"was invalid") %
				OwnerName());
		return false;
	}
	for (uint32 i = 0; i != nHashsAvailable; i++) {
		uint16 wHashIdent = fileDataIn->ReadUInt16();
		if (wHashIdent == 1 /*never allow masterhash to be overwritten*/
			|| !m_pHashTree.SetHash(fileDataIn, wHashIdent, (-1), false)) {
			AddDebugLogLineN(logSHAHashSet,
				CFormat("Failed to read RecoveryData for '%s' - Error when trying to read "
					"hash into tree") %
					OwnerName());
			VerifyHashTree(true); // remove invalid hashes which we have already written
			return false;
		}
	}

	// read hashs with 32bit identifier
	if (nHashsAvailable == 0 && fileDataIn->GetLength() - fileDataIn->GetPosition() >= 2) {
		nHashsAvailable = fileDataIn->ReadUInt16();
		// No zero count here: there is no further section, and a zero let the loop below
		// write hashes that the "nothing available" exit then kept unchecked.
		if (fileDataIn->GetLength() - fileDataIn->GetPosition() < nHashsToRead * (HASHSIZE + 4u) ||
			nHashsToRead != nHashsAvailable) {
			// this check is redundant, CSafememfile would catch such an error too
			return false;
		}

		for (uint32 i = 0; i != nHashsAvailable; i++) {
			uint32 wHashIdent = fileDataIn->ReadUInt32();
			if (wHashIdent == 1 /*never allow masterhash to be overwritten*/
				|| wHashIdent > 0x400000 ||
				!m_pHashTree.SetHash(fileDataIn, wHashIdent, (-1), false)) {
				VerifyHashTree(true); // remove invalid hashes which we have already written
				return false;
			}
		}
	}

	if (nHashsAvailable == 0) {
		return false;
	}

	if (VerifyHashTree(true)) {
		// some final check if all hashs we wanted are there
		for (uint32 nPartPos = 0; nPartPos < nPartSize; nPartPos += EMBLOCKSIZE) {
			const CAICHHashTree *phtToCheck = m_pHashTree.FindExistingHash(
				nPartStartPos + nPartPos, min<uint64>(EMBLOCKSIZE, nPartSize - nPartPos));
			if (phtToCheck == NULL || !phtToCheck->m_bHashValid) {
				AddDebugLogLineN(logSHAHashSet,
					CFormat("Failed to read RecoveryData for '%s' - Error while "
						"verifying presence of all lowest level hashes") %
						OwnerName());
				return false;
			}
		}
		return true;
	} else {
		AddDebugLogLineN(logSHAHashSet,
			CFormat("Failed to read RecoveryData for '%s' - Verifying received hashtree failed") %
				OwnerName());
		return false;
	}
}

// this function is only allowed to be called right after successfully calculating the hashset (!)
void CAICHHashSet::InvalidateRootHashCache()
{
	wxMutexLocker lock(s_rootHashCacheMutex);
	s_rootHashCache.clear();
	s_rootHashCacheLoaded = false;
}

void CAICHHashSet::LoadRootHashCacheLocked()
{
	// Walk known2.met once, collecting every root hash. Replaces the per-call in-file linear
	// scan that turned bulk-hashing N files into O(N^2) on-disk work (issue #579).
	s_rootHashCache.clear();
	s_rootHashCacheLoaded = true; // marked early so a partial read still ends the loop

	const wxString fullpath = thePrefs::GetConfigDir() + KNOWN2_MET_FILENAME;
	if (!wxFile::Exists(fullpath)) {
		return;
	}

	CFile file(fullpath, CFile::read);
	if (!file.IsOpened()) {
		// Couldn't open: don't claim the cache is valid; SaveHashSet
		// will retry on the next invocation.
		s_rootHashCacheLoaded = false;
		return;
	}

	try {
		const uint64 nFileSize = file.GetLength();
		if (nFileSize == 0) {
			return;
		}
		const uint8 header = file.ReadUInt8();
		if (header != KNOWN2_MET_VERSION) {
			AddDebugLogWarningC(logSHAHashSet,
				"AICH cache load: unexpected known2.met version, leaving cache empty");
			return;
		}
		while (file.GetPosition() < nFileSize) {
			// Remember the byte offset of the root-hash position, so LoadHashSet
			// can seek straight here instead of rewalking the file.
			const uint64 entryOffset = file.GetPosition();
			CAICHHash rootHash;
			rootHash.Read(&file);
			const uint32 nHashCount = file.ReadUInt32();
			const uint64 skipBytes = static_cast<uint64>(nHashCount) * HASHSIZE;
			if (file.GetPosition() + skipBytes > nFileSize) {
				// known2.met is truncated past this entry; stop here.
				// CAICHSyncTask will handle the actual truncation/recovery.
				AddDebugLogWarningC(
					logSHAHashSet, "AICH cache load: known2.met truncated mid-entry");
				break;
			}
			file.Seek(static_cast<wxFileOffset>(skipBytes), wxFromCurrent);
			s_rootHashCache.emplace(rootHash, entryOffset);
		}
	} catch (const CSafeIOException &e) {
		AddDebugLogErrorC(logSHAHashSet, "IO error walking known2.met for AICH cache: " + e.what());
		// Keep whatever we collected; stay marked loaded so we don't
		// re-scan on every SaveHashSet call (and risk the same error).
	}
}

bool CAICHHashSet::SaveHashSet()
{
	if (m_eStatus != AICH_HASHSETCOMPLETE) {
		wxFAIL;
		return false;
	}
	if (!m_pHashTree.m_bHashValid || m_pHashTree.m_nDataSize != m_pOwner->GetFileSize()) {
		wxFAIL;
		return false;
	}

	wxMutexLocker cacheLock(s_rootHashCacheMutex);

	if (!s_rootHashCacheLoaded) {
		LoadRootHashCacheLocked();
	}

	// O(1) dedup -- replaces the linear file walk that used to make this
	// O(N) per call and O(N^2) over a bulk-hashing batch.
	if (s_rootHashCache.find(m_pHashTree.m_Hash) != s_rootHashCache.end()) {
		return true;
	}

	// Byte offset at which the new entry's root hash will be appended; used after
	// the try block to update the cache once the write has succeeded.
	uint64 newEntryOffset = 0;
	const wxString fullpath = thePrefs::GetConfigDir() + KNOWN2_MET_FILENAME;

	try {
		const bool exists = wxFile::Exists(fullpath);

		CFile file(fullpath, exists ? CFile::read_write : CFile::write);
		if (!file.IsOpened()) {
			AddDebugLogErrorC(logSHAHashSet, "Failed to save HashSet: opening met file failed!");
			return false;
		}

		uint64 nExistingSize = file.GetLength();
		if (nExistingSize) {
			uint8 header = file.ReadUInt8();
			if (header != KNOWN2_MET_VERSION) {
				AddDebugLogErrorC(
					logSHAHashSet, "Saving failed: Current file is not a met-file!");
				return false;
			}
			// Skip the in-file dedup walk; the cache already confirmed
			// our root hash isn't present.
			file.Seek(static_cast<wxFileOffset>(nExistingSize), wxFromStart);
		} else {
			file.WriteUInt8(KNOWN2_MET_VERSION);
			// Update the recorded size, in order for the sanity check below to work.
			nExistingSize += 1;
		}

		// Where the new entry's root hash will land -- captured for the cache so
		// LoadHashSet can seek straight to it later.
		newEntryOffset = nExistingSize;

		m_pHashTree.m_Hash.Write(&file);
		uint32 nHashCount = (PARTSIZE / EMBLOCKSIZE + ((PARTSIZE % EMBLOCKSIZE != 0) ? 1 : 0)) *
				    (m_pHashTree.m_nDataSize / PARTSIZE);
		if (m_pHashTree.m_nDataSize % PARTSIZE != 0) {
			nHashCount += (m_pHashTree.m_nDataSize % PARTSIZE) / EMBLOCKSIZE +
				      (((m_pHashTree.m_nDataSize % PARTSIZE) % EMBLOCKSIZE != 0) ? 1 : 0);
		}
		file.WriteUInt32(nHashCount);
		if (!m_pHashTree.WriteLowestLevelHashs(&file, 0, true, true)) {
			// that's bad... really
			file.SetLength(nExistingSize);
			AddDebugLogErrorC(
				logSHAHashSet, "Failed to save HashSet: WriteLowestLevelHashs() failed!");
			return false;
		}
		if (file.GetLength() != nExistingSize + (nHashCount + 1) * HASHSIZE + 4) {
			// that's even worse
			file.SetLength(nExistingSize);
			AddDebugLogErrorC(logSHAHashSet,
				"Failed to save HashSet: Calculated and real size of hashset differ!");
			return false;
		}
		AddDebugLogLineN(logSHAHashSet,
			CFormat("Successfully saved eMuleAC Hashset, %u Hashs + 1 Masterhash written") %
				nHashCount);
	} catch (const CSafeIOException &e) {
		AddDebugLogErrorC(logSHAHashSet, "IO error while saving AICH HashSet: " + e.what());
		// Cut off half an entry, or the next check drops every entry after it. With a new handle:
		// SetLength() on the old one would first try to write the rest again.
		if (newEntryOffset) {
			try {
				CFile partial(fullpath, CFile::read_write);
				if (partial.IsOpened() && partial.GetLength() > newEntryOffset) {
					partial.SetLength(newEntryOffset);
				}
			} catch (const CSafeIOException &) {
				// CAICHSyncTask cuts it off at the next start.
			}
		}
		return false;
	}

	// Append succeeded, so record the offset: the next SaveHashSet for this root
	// hash dedups in O(1), and LoadHashSet can seek straight to it.
	s_rootHashCache.emplace(m_pHashTree.m_Hash, newEntryOffset);
	return true;
}

bool CAICHHashSet::LoadHashSet()
{
	if (m_eStatus != AICH_HASHSETCOMPLETE) {
		wxFAIL;
		return false;
	}
	if (!m_pHashTree.m_bHashValid || m_pHashTree.m_nDataSize != m_pOwner->GetFileSize() ||
		m_pHashTree.m_nDataSize == 0) {
		wxFAIL;
		return false;
	}

	// O(1) cache lookup: the offset index says where this root hash lives in known2.met. It was
	// the dedup-on-write index; reusing it here skips the linear scan that used to happen on
	// every incoming OP_AICHREQUEST (issue #166). A cold load still pays the one-shot walk, but
	// only once.
	uint64 cachedOffset = 0;
	bool haveCachedOffset = false;
	{
		wxMutexLocker lock(s_rootHashCacheMutex);
		if (!s_rootHashCacheLoaded) {
			LoadRootHashCacheLocked();
		}
		auto it = s_rootHashCache.find(m_pHashTree.m_Hash);
		if (it != s_rootHashCache.end()) {
			cachedOffset = it->second;
			haveCachedOffset = true;
		} else if (s_rootHashCacheLoaded) {
			// Cache is authoritative and the hash isn't there.
			// known2.met genuinely doesn't contain it; skip the I/O.
			return false;
		}
	}

	wxString fullpath = thePrefs::GetConfigDir() + KNOWN2_MET_FILENAME;
	CFile file(fullpath, CFile::read);
	if (!file.IsOpened()) {
		if (wxFileExists(fullpath)) {
			wxString strError("Failed to load " KNOWN2_MET_FILENAME " file");
			AddDebugLogErrorC(logSHAHashSet, strError);
		}
		return false;
	}

	try {
		uint8 header = file.ReadUInt8();
		if (header != KNOWN2_MET_VERSION) {
			AddDebugLogErrorC(logSHAHashSet, "Loading failed: Current file is not a met-file!");
			return false;
		}

		uint64 nExistingSize = file.GetLength();

		// Fast path: seek straight to the cached entry. A stale offset -- past EOF, or a
		// first read there that does not match our root hash -- rewinds once to just past
		// the version header and falls through to a true linear scan, as recovery against
		// external modification of known2.met.
		if (haveCachedOffset) {
			if (cachedOffset >= nExistingSize) {
				haveCachedOffset = false;
			} else {
				file.Seek(static_cast<wxFileOffset>(cachedOffset), wxFromStart);
			}
		}

		CAICHHash CurrentHash;
		uint32 nHashCount;
		bool cacheFallbackTriggered = false;
		while (file.GetPosition() < nExistingSize) {
			// Position of the root hash at the start of the entry we are about to
			// examine, captured pre-read so a stale-cache rewind can stamp it back.
			const uint64 entryStartPos = file.GetPosition();
			CurrentHash.Read(&file);
			if (m_pHashTree.m_Hash == CurrentHash) {
				uint32 nExpectedCount =
					(PARTSIZE / EMBLOCKSIZE + ((PARTSIZE % EMBLOCKSIZE != 0) ? 1 : 0)) *
					(m_pHashTree.m_nDataSize / PARTSIZE);
				if (m_pHashTree.m_nDataSize % PARTSIZE != 0) {
					nExpectedCount +=
						(m_pHashTree.m_nDataSize % PARTSIZE) / EMBLOCKSIZE +
						(((m_pHashTree.m_nDataSize % PARTSIZE) % EMBLOCKSIZE != 0)
								? 1
								: 0);
				}
				nHashCount = file.ReadUInt32();
				if (nHashCount != nExpectedCount) {
					AddDebugLogWarningC(logSHAHashSet,
						"Failed to load HashSet: Available Hashs and expected "
						"hashcount differ!");
					return false;
				}
				if (!m_pHashTree.LoadLowestLevelHashs(&file)) {
					AddDebugLogWarningC(logSHAHashSet,
						"Failed to load HashSet: LoadLowestLevelHashs failed!");
					return false;
				}
				if (!ReCalculateHash(false)) {
					AddDebugLogWarningC(logSHAHashSet,
						"Failed to load HashSet: Calculating loaded hashs failed!");
					return false;
				}
				if (CurrentHash != m_pHashTree.m_Hash) {
					AddDebugLogWarningC(logSHAHashSet,
						"Failed to load HashSet: Calculated Masterhash differs from "
						"given Masterhash - hashset corrupt!");
					return false;
				}
				// Self-heal: reached via the stale-cache rewind, so update the cache
				// and future lookups go straight to the correct offset.
				if (cacheFallbackTriggered) {
					wxMutexLocker lock(s_rootHashCacheMutex);
					s_rootHashCache[m_pHashTree.m_Hash] = entryStartPos;
				}
				return true;
			}
			// The first read after seeking to the cached offset did not match our root
			// hash, so the cache is stale: known2.met was modified externally. Rewind
			// once to just past the version header and restart as a linear scan.
			if (haveCachedOffset && !cacheFallbackTriggered) {
				cacheFallbackTriggered = true;
				haveCachedOffset = false;
				file.Seek(1, wxFromStart);
				continue;
			}
			nHashCount = file.ReadUInt32();
			if (file.GetPosition() + nHashCount * HASHSIZE > nExistingSize) {
				AddDebugLogWarningC(logSHAHashSet,
					"Saving failed: File contains fewer entries than specified!");
				return false;
			}
			// skip the rest of this hashset
			file.Seek(nHashCount * HASHSIZE, wxFromCurrent);
		}
		AddDebugLogWarningC(logSHAHashSet, "Failed to load HashSet: HashSet not found!");
	} catch (const CSafeIOException &e) {
		AddDebugLogErrorC(logSHAHashSet, "IO error while loading AICH HashSet: " + e.what());
	}

	return false;
}

// delete the hashset except the masterhash (we dont keep aich hashsets in memory to save resources)
void CAICHHashSet::FreeHashSet()
{
	if (m_pHashTree.m_pLeftTree) {
		delete m_pHashTree.m_pLeftTree;
		m_pHashTree.m_pLeftTree = NULL;
	}
	if (m_pHashTree.m_pRightTree) {
		delete m_pHashTree.m_pRightTree;
		m_pHashTree.m_pRightTree = NULL;
	}
}

void CAICHHashSet::SetMasterHash(const CAICHHash &Hash, EAICHStatus eNewStatus)
{
	m_pHashTree.m_Hash = Hash;
	m_pHashTree.m_bHashValid = true;
	SetStatus(eNewStatus);
}

CAICHHashAlgo *CAICHHashSet::GetNewHashAlgo()
{
	return new CSHA();
}

bool CAICHHashSet::ReCalculateHash(bool bDontReplace)
{
	CAICHHashAlgo *hashalg = GetNewHashAlgo();
	bool bResult = m_pHashTree.ReCalculateHash(hashalg, bDontReplace);
	delete hashalg;
	return bResult;
}

bool CAICHHashSet::VerifyHashTree(bool bDeleteBadTrees)
{
	CAICHHashAlgo *hashalg = GetNewHashAlgo();
	bool bResult = m_pHashTree.VerifyHashTree(hashalg, bDeleteBadTrees);
	delete hashalg;
	return bResult;
}

void CAICHHashSet::SetFileSize(uint64 nSize)
{
	m_pHashTree.m_nDataSize = nSize;
	m_pHashTree.m_nBaseSize = (nSize <= PARTSIZE) ? EMBLOCKSIZE : PARTSIZE;
}

void CAICHHashSet::HashReceived(const CAICHHash &Hash, uint32 key, bool fromKad)
{
	switch (GetStatus()) {
	case AICH_EMPTY:
	case AICH_UNTRUSTED:
	case AICH_TRUSTED:
		break;
	default:
		return;
	}
	// One key, an IPv4 /20 or an IPv6 /48, may sign only one root for this file, so a
	// contradiction cannot inflate the consensus denominator. Kad search results are replayed
	// before any download source reports, so without the exception below a Kad responder would
	// speak for its whole /20: a source there takes over a slot that only Kad evidence holds.
	auto held = std::find_if(
		m_aUntrustedHashs.begin(), m_aUntrustedHashs.end(), [&](CAICHUntrustedHash &entry) {
			return entry.m_Hash != Hash && !entry.AddSigningKey(key, true);
		});
	if (held != m_aUntrustedHashs.end()) {
		if (fromKad || held->m_kadSigning.count(key) == 0) {
			if (m_pOwner) {
				AddDebugLogLineN(logSHAHashSet,
					CFormat("Received different AICH hashes for file %s from %s, "
						"ignored") %
						m_pOwner->GetFileName() % SigningKeyText(key));
			}
			return;
		}
		held->m_adwIpsSigning.erase(key);
		held->m_kadSigning.erase(key);
		if (held->m_adwIpsSigning.empty()) {
			m_aUntrustedHashs.erase(held);
		}
	}
	bool bFound = false;
	bool bAdded = false;
	for (auto &entry : m_aUntrustedHashs) {
		if (entry.m_Hash == Hash) {
			bAdded = entry.AddSigningKey(key);
			if (!fromKad) {
				entry.m_kadSigning.erase(key); // a source now backs this slot
			} else if (bAdded) {
				entry.m_kadSigning.insert(key);
			}
			bFound = true;
			break;
		}
	}
	if (!bFound) {
		bAdded = true;
		CAICHUntrustedHash uhToAdd;
		uhToAdd.m_Hash = Hash;
		uhToAdd.AddSigningKey(key);
		if (fromKad) {
			uhToAdd.m_kadSigning.insert(key);
		}
		m_aUntrustedHashs.push_back(uhToAdd);
	}

	uint32 nSigningIPsTotal = 0; // unique clients who send us a hash
	int nMostTrustedPos = (-1);  // the hash which most clients send us
	uint32 nMostTrustedIPs = 0;
	for (uint32 i = 0; i < (uint32)m_aUntrustedHashs.size(); ++i) {
		nSigningIPsTotal += m_aUntrustedHashs[i].m_adwIpsSigning.size();
		if ((uint32)m_aUntrustedHashs[i].m_adwIpsSigning.size() > nMostTrustedIPs) {
			nMostTrustedIPs = m_aUntrustedHashs[i].m_adwIpsSigning.size();
			nMostTrustedPos = i;
		}
	}
	if (nMostTrustedPos == (-1) || nSigningIPsTotal == 0) {
		wxFAIL;
		return;
	}
	if (thePrefs::IsTrustingEveryHash() ||
		(nMostTrustedIPs >= MINUNIQUEIPS_TOTRUST &&
			(100 * nMostTrustedIPs) / nSigningIPsTotal >= MINPERCENTAGE_TOTRUST)) {
		if (m_pOwner) {
			AddDebugLogLineN(logSHAHashSet,
				CFormat("AICH Hash received (%sadded), We have now %u hash(es) from %u "
					"unique IP(s). "
					"We trust the Hash %s from %u client(s) (%u%%). File: %s") %
					(bAdded ? "" : "not ") % m_aUntrustedHashs.size() % nSigningIPsTotal %
					m_aUntrustedHashs[nMostTrustedPos].m_Hash.GetString() %
					nMostTrustedIPs % ((100 * nMostTrustedIPs) / nSigningIPsTotal) %
					m_pOwner->GetFileName());
		}

		SetStatus(AICH_TRUSTED);
		if (!HasValidMasterHash() || GetMasterHash() != m_aUntrustedHashs[nMostTrustedPos].m_Hash) {
			SetMasterHash(m_aUntrustedHashs[nMostTrustedPos].m_Hash, AICH_TRUSTED);
			FreeHashSet();
		}
	} else {
		if (m_pOwner) {
			AddDebugLogLineN(logSHAHashSet,
				CFormat("AICH Hash received (%sadded), We have now %u hash(es) from %u "
					"unique IP(s). "
					"Best Hash %s from %u clients (%u%%) - but we don't trust it yet. "
					"File: %s") %
					(bAdded ? "" : "not ") % m_aUntrustedHashs.size() % nSigningIPsTotal %
					m_aUntrustedHashs[nMostTrustedPos].m_Hash.GetString() %
					nMostTrustedIPs % ((100 * nMostTrustedIPs) / nSigningIPsTotal) %
					m_pOwner->GetFileName());
		}

		SetStatus(AICH_UNTRUSTED);
		if (!HasValidMasterHash() || GetMasterHash() != m_aUntrustedHashs[nMostTrustedPos].m_Hash) {
			SetMasterHash(m_aUntrustedHashs[nMostTrustedPos].m_Hash, AICH_UNTRUSTED);
			FreeHashSet();
		}
	}
	if (bAdded) {
	} // get rid of unused variable warning
}

void CAICHHashSet::ClientAICHRequestFailed(CUpDownClient *pClient)
{
	pClient->SetReqFileAICHHash(NULL);
	CAICHRequestedData data = GetAICHReqDetails(pClient);
	RemoveClientAICHRequest(pClient);
	if (data.m_pClient.GetClient() != pClient) {
		return;
	}
	if (theApp->downloadqueue->IsPartFile(data.m_pPartFile)) {
		AddDebugLogLineN(logSHAHashSet,
			CFormat("AICH Request failed, Trying to ask another client (File: '%s', Part: %u, "
				"Client '%s'") %
				data.m_pPartFile->GetFileName() % data.m_nPart %
				pClient->GetClientFullInfo());
		data.m_pPartFile->RequestAICHRecovery(data.m_nPart);
	}
}

void CAICHHashSet::RemoveClientAICHRequest(const CUpDownClient *pClient)
{
	for (CAICHRequestedDataList::iterator it = m_liRequestedData.begin(); it != m_liRequestedData.end();
		++it) {
		if (it->m_pClient.GetClient() == pClient) {
			m_liRequestedData.erase(it);
			return;
		}
	}
	wxFAIL;
}

bool CAICHHashSet::IsClientRequestPending(const CPartFile *pForFile, uint16 nPart)
{
	for (CAICHRequestedDataList::iterator it = m_liRequestedData.begin(); it != m_liRequestedData.end();
		++it) {
		if (it->m_pPartFile == pForFile && it->m_nPart == nPart) {
			return true;
		}
	}
	return false;
}

void CAICHHashSet::DropReferencesTo(const CKnownFile *file)
{
	// Pointer-value strip of any in-flight AICH recovery request naming `file`. Called from
	// MuleNotify::KnownFileBeingDestroyed before the CKnownFile / CPartFile is freed, since the
	// pending request would otherwise deref the dangling partfile when the recovery data
	// arrives -- RequestAICHRecovery's IsPartFile() guard catches some cases, but a freed-then-
	// reused pointer can spoof it and route recovery to the wrong file.
	//
	// CPartFile inherits from CKnownFile at the same address, so the cast in the comparison
	// never derefs. Main-thread only, so the static list needs no synchronisation.
	for (CAICHRequestedDataList::iterator it = m_liRequestedData.begin(); it != m_liRequestedData.end();
		/* manual ++ */) {
		if (static_cast<const CKnownFile *>(it->m_pPartFile) == file) {
			it = m_liRequestedData.erase(it);
		} else {
			++it;
		}
	}
}

CAICHRequestedData CAICHHashSet::GetAICHReqDetails(const CUpDownClient *pClient)
{
	for (CAICHRequestedDataList::iterator it = m_liRequestedData.begin(); it != m_liRequestedData.end();
		++it) {
		if (it->m_pClient.GetClient() == pClient) {
			return *(it);
		}
	}
	wxFAIL;
	CAICHRequestedData empty;
	return empty;
}

bool CAICHHashSet::IsPartDataAvailable(uint64 nPartStartPos)
{
	if (nPartStartPos >= m_pHashTree.m_nDataSize || nPartStartPos % PARTSIZE != 0) {
		return false;
	}
	if (!(m_eStatus == AICH_VERIFIED || m_eStatus == AICH_TRUSTED || m_eStatus == AICH_HASHSETCOMPLETE)) {
		wxFAIL;
		return false;
	}
	uint64 nPartSize = min<uint64>(PARTSIZE, m_pHashTree.m_nDataSize - nPartStartPos);
	for (uint64 nPartPos = 0; nPartPos < nPartSize; nPartPos += EMBLOCKSIZE) {
		// Only block hashes linked to the trusted root count.
		const CAICHHashTree *phtToCheck = m_pHashTree.FindExistingHash(
			nPartStartPos + nPartPos, min<uint64>(EMBLOCKSIZE, nPartSize - nPartPos));
		if (phtToCheck == NULL || !phtToCheck->m_bHashValid) {
			return false;
		}
	}
	return true;
}

// VC++ defines Assert as ASSERT. VC++ also defines VERIFY MACRO, which is the equivalent of ASSERT but also
// works in Released builds.

#define VERIFY(x) wxASSERT(x)

void CAICHHashSet::DbgTest()
{
#ifdef _DEBUG
	uint8 maxLevel = 0;
	uint32 cHash = 1;
	uint8 curLevel = 0;
	maxLevel = 0;
/*	CAICHHashTree* pTest = new CAICHHashTree(TESTSIZE, true, 9728000);
	for (uint64 i = 0; i+9728000 < TESTSIZE; i += 9728000) {
		CAICHHashTree* pTest2 = new CAICHHashTree(9728000, true, EMBLOCKSIZE);
		pTest->ReplaceHashTree(i, 9728000, &pTest2);
		cParts++;
	}
	CAICHHashTree* pTest2 = new CAICHHashTree(TESTSIZE-i, true, EMBLOCKSIZE);
	pTest->ReplaceHashTree(i, (TESTSIZE-i), &pTest2);
	cParts++;
*/
#define TESTSIZE m_pHashTree.m_nDataSize
	if (m_pHashTree.m_nDataSize <= EMBLOCKSIZE) {
		return;
	}
	CAICHHashSet TestHashSet(m_pOwner);
	TestHashSet.SetFileSize(m_pOwner->GetFileSize());
	TestHashSet.SetMasterHash(GetMasterHash(), AICH_VERIFIED);
	CMemFile file;
	uint64 i;
	for (i = 0; i + 9728000 < TESTSIZE; i += 9728000) {
		VERIFY(CreatePartRecoveryData(i, &file));

		/*uint32 nRandomCorruption = (rand() * rand()) % (file.GetLength()-4);
		file.Seek(nRandomCorruption, CFile::begin);
		file.Write(&nRandomCorruption, 4);*/

		file.Seek(0, wxFromStart);
		VERIFY(TestHashSet.ReadRecoveryData(i, &file));
		file.Seek(0, wxFromStart);
		TestHashSet.FreeHashSet();
		uint32 j;
		for (j = 0; j + EMBLOCKSIZE < 9728000; j += EMBLOCKSIZE) {
			VERIFY(m_pHashTree.FindHash(i + j, EMBLOCKSIZE, &curLevel));
			maxLevel = max(curLevel, maxLevel);
			curLevel = 0;
			cHash++;
		}
		VERIFY(m_pHashTree.FindHash(i + j, 9728000 - j, &curLevel));
		maxLevel = max(curLevel, maxLevel);
		curLevel = 0;
		cHash++;
	}
	VERIFY(CreatePartRecoveryData(i, &file));
	file.Seek(0, wxFromStart);
	VERIFY(TestHashSet.ReadRecoveryData(i, &file));
	file.Seek(0, wxFromStart);
	TestHashSet.FreeHashSet();
	for (uint64 j = 0; j + EMBLOCKSIZE < TESTSIZE - i; j += EMBLOCKSIZE) {
		VERIFY(m_pHashTree.FindHash(i + j, EMBLOCKSIZE, &curLevel));
		maxLevel = max(curLevel, maxLevel);
		curLevel = 0;
		cHash++;
	}
	maxLevel = max(curLevel, maxLevel);
#endif
}
// File_checked_for_headers
