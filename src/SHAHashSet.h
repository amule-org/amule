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

/*
 SHA hashset basically exists of 1 Tree for all Parts (9.28MB) + n Trees
 for all blocks (180KB) while n is the number of Parts.
 This means it is NOT a complete hashtree, since the 9.28MB is a given level, in order
 to be able to create a hashset format similar to the MD4 one.

 If the number of elements for the next level are odd (for example 21 blocks to spread into 2 hashs)
 the majority of elements will go into the left branch if the parent node was a left branch
 and into the right branch if the parent node was a right branch. The first node is always
 taken as a left branch.

Example tree:
	FileSize: 19506000 Bytes = 18,6 MB

	      X(18,6 MB)						MasterHash
	     /          \
	  X(18,55)       \
	 /        \       \
  X(9,28)         X(9,28)  X(0,05MB)				PartHashs
 /     \         /     \          \
X(4,75) X(4,57) X(4,57) X(4,57)    X(4,75)
[...............]
X(180KB)   X(180KB)  [...] X(140KB) | X(180KB) X(180KB) [...]	BlockHashs
				    v
				    Border between first and second Part (9.28MB)

HashsIdentifier:
When sending hashes, they are sent with a 16bit identifier which specifies its position in the
tree (so StartPosition + HashDataSize would lead to the same hash)
The identifier basically describes the way from the top of the tree to the hash. a set bit (1)
means follow the left branch, a 0 means follow the right. The highest bit which is set is seen as the start-
position (since the first node is always seen as left).

Example

    x                   0000000000000001
   / \
  x   \			0000000000000011
 / \   \
x  _X_  x	        0000000000000110

Version 2 of AICH also supports 32bit identifiers to support large files, check
CAICHHashSet::CreatePartRecoveryData
*/

#ifndef SHAHASHSET_H
#define SHAHASHSET_H

#include <deque>
#include <set>
#include <unordered_map>
#include <vector>

#include <wx/thread.h> // Needed for wxMutex

#include "Types.h"
#include "ClientRef.h"
#include "NetworkAddress.h" // Needed for SigningKey

#define HASHSIZE 20
#define KNOWN2_MET_FILENAME "known2_64.met"
#define OLD_KNOWN2_MET_FILENAME "known2.met"
#define KNOWN2_MET_VERSION 0x02

enum EAICHStatus
{
	AICH_ERROR = 0,
	AICH_EMPTY,
	AICH_UNTRUSTED,
	AICH_TRUSTED,
	AICH_VERIFIED,
	AICH_HASHSETCOMPLETE
};

class CFileDataIO;
class CKnownFile;
class CMemFile;
class CPartFile;
class CUpDownClient;

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHash
class CAICHHash
{
private:
	uint8_t m_abyBuffer[HASHSIZE];

public:
	CAICHHash() { memset(m_abyBuffer, 0, HASHSIZE); }
	CAICHHash(CFileDataIO *file) { Read(file); }
	CAICHHash(uint8_t *data) { Read(data); }
	CAICHHash(const CAICHHash &k1) { *this = k1; }
	~CAICHHash() {}
	// Defaulted: member-wise copy of the POD hash buffer, self-assignment-safe.
	CAICHHash &operator=(const CAICHHash &k1) = default;
	friend bool operator==(const CAICHHash &k1, const CAICHHash &k2)
	{
		return memcmp(k1.m_abyBuffer, k2.m_abyBuffer, HASHSIZE) == 0;
	}
	friend bool operator!=(const CAICHHash &k1, const CAICHHash &k2) { return !(k1 == k2); }
	void Read(CFileDataIO *file);
	void Write(CFileDataIO *file) const;
	void Read(uint8_t *data) { memcpy(m_abyBuffer, data, HASHSIZE); }
	wxString GetString() const;
	uint8_t *GetRawHash() { return m_abyBuffer; }
	const uint8_t *GetRawHash() const { return m_abyBuffer; }
	static uint32 GetHashSize() { return HASHSIZE; }
	unsigned int DecodeBase32(const wxString &base32);
};

namespace std
{
template <> struct hash<CAICHHash>
{
	size_t operator()(const CAICHHash &h) const noexcept
	{
		// Root hashes already have ~uniform bit distribution; any 8
		// contiguous bytes make a perfectly fine size_t-sized hash.
		size_t v;
		memcpy(&v, h.GetRawHash(), sizeof(v));
		return v;
	}
};
} // namespace std

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHashAlgo
class CAICHHashAlgo
{
public:
	virtual ~CAICHHashAlgo() {};
	virtual void Reset() = 0;
	virtual void Add(const void *pData, uint32 nLength) = 0;
	virtual void Finish(CAICHHash &Hash) = 0;
	virtual void GetHash(CAICHHash &Hash) = 0;
};

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHashTree
class CAICHHashTree
{
	friend class CAICHHashSet;

private:
	CAICHHash m_Hash;
	uint64 m_nDataSize;   // size of data which is covered by this hash
	uint64 m_nBaseSize;   // blocksize on which the lowest hash is based on
	bool m_bIsLeftBranch; // left or right branch of the tree
	bool m_bHashValid;    // the hash is valid and not empty
	CAICHHashTree *m_pLeftTree;
	CAICHHashTree *m_pRightTree;

public:
	CAICHHashTree(uint64 nDataSize, bool bLeftBranch, uint64 nBaseSize);
	~CAICHHashTree();

	const CAICHHash &GetHash() const { return m_Hash; }
	uint64 GetNDataSize() const { return m_nDataSize; }
	uint64 GetNBaseSize() const { return m_nBaseSize; }
	bool GetIsLeftBranch() const { return m_bIsLeftBranch; }
	bool GetHashValid() const { return m_bHashValid; }

	void SetBlockHash(uint64 nSize, uint64 nStartPos, CAICHHashAlgo *pHashAlg);
	bool ReCalculateHash(CAICHHashAlgo *hashalg, bool bDontReplace);
	bool VerifyHashTree(CAICHHashAlgo *hashalg, bool bDeleteBadTrees);
	CAICHHashTree *FindHash(uint64 nStartPos, uint64 nSize)
	{
		uint8 buffer = 0;
		return FindHash(nStartPos, nSize, &buffer);
	}
	const CAICHHashTree *FindExistingHash(uint64 nStartPos, uint64 nSize) const
	{
		uint8 buffer = 0;
		return FindExistingHash(nStartPos, nSize, &buffer);
	}

protected:
	CAICHHashTree *FindHash(uint64 nStartPos, uint64 nSize, uint8 *nLevel);
	const CAICHHashTree *FindExistingHash(uint64 nStartPos, uint64 nSize, uint8 *nLevel) const;
	bool CreatePartRecoveryData(uint64 nStartPos,
		uint64 nSize,
		CFileDataIO *fileDataOut,
		uint32 wHashIdent,
		bool b32BitIdent);
	void WriteHash(CFileDataIO *fileDataOut, uint32 wHashIdent, bool b32BitIdent) const;
	bool WriteLowestLevelHashs(
		CFileDataIO *fileDataOut, uint32 wHashIdent, bool bNoIdent, bool b32BitIdent) const;
	bool LoadLowestLevelHashs(CFileDataIO *fileInput);
	bool SetHash(
		CFileDataIO *fileInput, uint32 wHashIdent, sint8 nLevel = (-1), bool bAllowOverwrite = true);
};

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHUntrustedHashs
class CAICHUntrustedHash
{
public:
	CAICHUntrustedHash() = default;
	CAICHUntrustedHash(const CAICHUntrustedHash &) = default;
	CAICHUntrustedHash &operator=(const CAICHUntrustedHash &k1)
	{
		m_adwIpsSigning = k1.m_adwIpsSigning;
		m_kadSigning = k1.m_kadSigning;
		m_Hash = k1.m_Hash;
		return *this;
	}
	// Addresses are in peer byte order, as opposed to Kad wire order.
	static constexpr uint32 SigningSubnet(uint32 ip) { return ip & 0x00F0FFFF; }
	//! Set in every IPv6 key. SigningSubnet() clears the top byte, so no IPv4 key has it.
	static constexpr uint32 kIPv6KeyBit = 0x80000000u;
	/**
	 * The signing key for a source of any family. IPv4 signs per /20, as above; an IPv6 source
	 * per /48, a site, folded into a key with kIPv6KeyBit set, so the two cannot meet. Without
	 * this every IPv6 source shared key 0. A key is stored as given: masked again as a /20, an
	 * IPv6 key would lose that bit and land on some IPv4 subnet's key.
	 */
	static uint32 SigningKey(const CNetworkAddress &address)
	{
		uint32 ipv4 = 0;
		if (address.ToIPv4NetworkOrder(ipv4)) {
			return SigningSubnet(ipv4);
		}
		if (!address.IsIPv6()) {
			return 0;
		}
		uint32 hash = 2166136261u; // FNV-1a over the /48
		for (unsigned i = 0; i < 6; ++i) {
			hash = (hash ^ address.GetOctets()[i]) * 16777619u;
		}
		return hash | kIPv6KeyBit;
	}
	//! @a key is a SigningKey() or a SigningSubnet().
	bool AddSigningKey(uint32 key, bool testOnly = false);

	CAICHHash m_Hash;
	std::set<uint32> m_adwIpsSigning;
	// The subset of m_adwIpsSigning backed only by a replayed Kad search result. A Kad
	// responder relays a publisher's claim and is weaker evidence than a download source,
	// so a source in the same /20 may take such a slot over.
	std::set<uint32> m_kadSigning;
};

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHUntrustedHashs
class CAICHRequestedData
{
public:
	CAICHRequestedData()
	{
		m_nPart = 0;
		m_pPartFile = NULL;
	}
	CAICHRequestedData(const CAICHRequestedData &) = default;
	// Defaulted: member-wise copy (CClientRef::operator= guards self-assignment).
	CAICHRequestedData &operator=(const CAICHRequestedData &) = default;
	uint16 m_nPart;
	CPartFile *m_pPartFile;
	CClientRef m_pClient;
};

using namespace std;

typedef std::list<CAICHRequestedData> CAICHRequestedDataList;

/////////////////////////////////////////////////////////////////////////////////////////
/// CAICHHashSet
class CAICHHashSet
{
private:
	CKnownFile *m_pOwner;
	// The owner's file name for log lines, or empty without an owner.
	wxString OwnerName() const;
	EAICHStatus m_eStatus;
	// A vector: a deque allocates about 600 bytes even when empty, and most files have no untrusted hash.
	std::vector<CAICHUntrustedHash> m_aUntrustedHashs;

	//! @a key is a signing key, stored as given.
	void HashReceived(const CAICHHash &Hash, uint32 key, bool fromKad);

public:
	static CAICHRequestedDataList m_liRequestedData;
	CAICHHashTree m_pHashTree;

	CAICHHashSet(CKnownFile *pOwner);
	~CAICHHashSet(void);
	bool CreatePartRecoveryData(
		uint64 nPartStartPos, CFileDataIO *fileDataOut, bool bDbgDontLoad = false);
	bool ReadRecoveryData(uint64 nPartStartPos, CMemFile *fileDataIn);
	bool ReCalculateHash(bool bDontReplace = false);
	bool VerifyHashTree(bool bDeleteBadTrees);
	// A root reported by a download source, or an eD2k server root that Kad evidence disputes.
	void UntrustedHashReceived(const CAICHHash &Hash, uint32 dwFromIP)
	{
		HashReceived(Hash, CAICHUntrustedHash::SigningSubnet(dwFromIP), false);
	}
	void UntrustedHashReceived(const CAICHHash &Hash, const CNetworkAddress &from)
	{
		HashReceived(Hash, CAICHUntrustedHash::SigningKey(from), false);
	}
	// A root replayed from a Kad search result, attributed to its responder's /20.
	void KadHashReceived(const CAICHHash &hash, uint32 responderSubnet)
	{
		HashReceived(hash, CAICHUntrustedHash::SigningSubnet(responderSubnet), true);
	}
	bool IsPartDataAvailable(uint64 nPartStartPos);
	void SetStatus(EAICHStatus bNewValue) { m_eStatus = bNewValue; }
	EAICHStatus GetStatus() const { return m_eStatus; }

	void FreeHashSet();
	void SetFileSize(uint64 nSize);

	CAICHHash &GetMasterHash() { return m_pHashTree.m_Hash; }
	void SetMasterHash(const CAICHHash &Hash, EAICHStatus eNewStatus);
	bool HasValidMasterHash() { return m_pHashTree.m_bHashValid; }

	bool SaveHashSet();
	bool LoadHashSet(); // only call directly when debugging

	static CAICHHashAlgo *GetNewHashAlgo();
	static void ClientAICHRequestFailed(CUpDownClient *pClient);
	static void RemoveClientAICHRequest(const CUpDownClient *pClient);
	static bool IsClientRequestPending(const CPartFile *pForFile, uint16 nPart);

	// Pointer-value strip of any pending AICH-recovery request entry whose m_pPartFile ==
	// `file`. Called from MuleNotify::KnownFileBeingDestroyed before the file is freed, so the
	// IsPartFile() guard in ClientAICHRequestFailed cannot be spoofed by allocator reuse of the
	// same address.
	static void DropReferencesTo(const CKnownFile *file);
	static CAICHRequestedData GetAICHReqDetails(const CUpDownClient *pClient);
	void DbgTest();

	void SetOwner(CKnownFile *owner) { m_pOwner = owner; }

	// Drop the in-memory dedup cache used by SaveHashSet. Call after anything mutates
	// known2.met outside SaveHashSet (CAICHSyncTask's corruption truncation path, say) so the
	// cache does not hold ghost entries.
	static void InvalidateRootHashCache();

private:
	// Cache mapping every root hash currently stored in known2.met to the byte offset of its
	// entry's root-hash position, populated lazily on the first SaveHashSet or LoadHashSet
	// call.
	//
	// For SaveHashSet it replaces the per-call linear file walk that made the dedup check O(N)
	// per call and O(N^2) over a bulk-hash batch. For LoadHashSet, and the AICH request path
	// that calls it, the cached offset lets it seek straight to the matching entry, making that
	// path O(1) and closing the DoS amplification noted in #166.
	static wxMutex s_rootHashCacheMutex;
	static std::unordered_map<CAICHHash, uint64> s_rootHashCache;
	static bool s_rootHashCacheLoaded;

	// Caller must hold s_rootHashCacheMutex.
	static void LoadRootHashCacheLocked();
};

#endif // SHAHASHSET_H

// File_checked_for_headers
