//
// This file is part of the aMule Project.
//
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

#include "ClientCreditsList.h" // Interface declarations
#include "SecIdentPolicy.h"

#include <protocol/ed2k/Constants.h>
#include <common/Macros.h>
#include <common/DataFileVersion.h>
#include <common/FileFunctions.h> // Needed for GetFileSize

#include "GetTickCount.h"      // Needed for GetTickCount64
#include "Preferences.h"       // Needed for thePrefs
#include "ClientCredits.h"     // Needed for CClientCredits
#include "ClientMetaTrailer.h" // Needed for ClientMetaTrailer
#include "FriendList.h"        // Needed for CFriendList
#include "amule.h"             // Needed for theApp
#include "CFile.h"             // Needed for CFile
#include "Logger.h"            // Needed for Add(Debug)LogLine
#include "CryptoPP_Inc.h"      // Needed for Crypto functions

#define CLIENTS_MET_FILENAME "clients.met"
#define CLIENTS_MET_BAK_FILENAME "clients.met.bak"
#define CRYPTKEY_FILENAME "cryptkey.dat"

CClientCreditsList::CClientCreditsList()
{
	m_nLastSaved = ::GetTickCount64();
	LoadList();

	InitalizeCrypting();
}

CClientCreditsList::~CClientCreditsList()
{
	DeleteContents(m_mapClients);
	delete static_cast<CryptoPP::RSASSA_PKCS1v15_SHA_Signer *>(m_pSignkey);
}

void CClientCreditsList::LoadList()
{
	CFile file;
	CPath fileName = CPath(thePrefs::GetConfigDir() + CLIENTS_MET_FILENAME);

	if (!fileName.FileExists()) {
		return;
	}

	try {
		file.Open(fileName, CFile::read);

		if (file.ReadUInt8() != CREDITFILE_VERSION) {
			AddDebugLogWarningC(logCredits, "Creditfile is outdated and will be replaced");
			file.Close();
			return;
		}

		// everything is ok, lets see if the backup exist...
		CPath bakFileName = CPath(thePrefs::GetConfigDir() + CLIENTS_MET_BAK_FILENAME);

		bool bCreateBackup = TRUE;
		if (bakFileName.FileExists()) {
			CFile hBakFile(bakFileName);
			if (hBakFile.GetLength() > file.GetLength()) {
				// The backup was larger than the original file, so something is
				// wrong here; do not overwrite the old backup.
				bCreateBackup = FALSE;
			}
			// else: backup is smaller or the same size as org.
			// file, proceed with copying of file
		}

		// else: the backup doesn't exist, create it
		if (bCreateBackup) {
			file.Close(); // close the file before copying
			// Small same-directory config backup (clients.met -> clients.met.bak); the
			// plain wxCopyFile path is the right fit, not the buffered CFile::CloneFile
			// used for large, possibly cross-filesystem data-file copies.
			if (!CPath::BackupFile(fileName, wxT(".bak"))) {
				AddDebugLogWarningC(
					logCredits, CFormat("Could not create backup file '%s'") % fileName);
			}
			if (!file.Open(fileName, CFile::read)) {
				AddDebugLogErrorC(logCredits, "Failed to load creditfile");
				return;
			}

			file.Seek(1);
		}

		uint32 count = file.ReadUInt32();

		const uint32 dwExpired = time(NULL) - 12960000; // today - 150 day
		uint32 cDeleted = 0;
		for (uint32 i = 0; i < count; i++) {
			CreditStruct *newcstruct = new CreditStruct();

			newcstruct->key = file.ReadHash();
			newcstruct->uploaded = file.ReadUInt32();
			newcstruct->downloaded = file.ReadUInt32();
			newcstruct->nLastSeen = file.ReadUInt32();
			newcstruct->uploaded += static_cast<uint64>(file.ReadUInt32()) << 32;
			newcstruct->downloaded += static_cast<uint64>(file.ReadUInt32()) << 32;
			newcstruct->nReserved3 = file.ReadUInt16();
			newcstruct->nKeySize = file.ReadUInt8();
			file.Read(newcstruct->abySecureIdent, MAXPUBKEYSIZE);

			if (newcstruct->nKeySize > MAXPUBKEYSIZE) {
				// This is bad mojo: the file is most likely corrupt, so none of the
				// clients in it can be assumed valid and it has to be discarded.
				delete newcstruct;

				DeleteContents(m_mapClients);

				AddDebugLogWarningC(
					logCredits, "WARNING: Corruptions found while reading Creditfile!");
				return;
			}

			if (newcstruct->nLastSeen < dwExpired) {
				cDeleted++;
				delete newcstruct;
				continue;
			}

			CClientCredits *newcredits = new CClientCredits(newcstruct);
			m_mapClients[newcredits->GetKey()] = newcredits;
		}

		AddLogLineN(CFormat(wxPLURAL("Creditfile loaded, %u client is known",
				    "Creditfile loaded, %u clients are known",
				    count - cDeleted)) %
			    (count - cDeleted));

		if (cDeleted) {
			AddLogLineN(CFormat(wxPLURAL(" - Credits expired for %u client!",
					    " - Credits expired for %u clients!",
					    cDeleted)) %
				    cDeleted);
		}

		LoadMetaTrailer(file);
	} catch (const CSafeIOException &e) {
		AddDebugLogErrorC(logCredits, "IO error while loading clients.met file: " + e.what());
	}
}

void CClientCreditsList::LoadMetaTrailer(CFile &file)
{
	std::vector<ClientMetaTrailer::Entry> entries;
	ClientMetaTrailer::Read(file, entries);

	uint32 restored = 0;
	for (const ClientMetaTrailer::Entry &entry : entries) {
		// Entries whose credit record is gone -- expired by the 150-day prune
		// above, or dropped by a save from a build that did not know about them --
		// describe a client we no longer track.
		ClientMap::iterator it = m_mapClients.find(entry.key);
		if (it != m_mapClients.end()) {
			it->second->SetMeta(entry.meta);
			restored++;
		}
	}
	if (!entries.empty()) {
		AddDebugLogLineN(logCredits,
			CFormat("Restored metadata for %u of %u clients") % restored %
				static_cast<uint32>(entries.size()));
	}
}

namespace
{
//! Whether clients.met keeps this client: it has traffic, or it is a friend whose key we know, which
//! is what proves who the friend is.
bool IsSaved(const CClientCredits &credits)
{
	return credits.GetUploadedTotal() || credits.GetDownloadedTotal() ||
	       (credits.GetDataStruct()->nKeySize != 0 &&
		       theApp->friendlist->LookupFriend(credits.GetKey(), 0, 0) != nullptr);
}
} // namespace

void CClientCreditsList::SaveList()
{
	AddDebugLogLineN(logCredits, "Saved Credit list");
	m_nLastSaved = ::GetTickCount64();

	wxString name(thePrefs::GetConfigDir() + CLIENTS_MET_FILENAME);
	CFile file;

	if (!file.Create(name, true)) {
		AddDebugLogErrorC(logCredits, "Failed to create creditfile");
		return;
	}

	if (file.Open(name, CFile::write)) {
		try {
			uint32 count = 0;

			file.WriteUInt8(CREDITFILE_VERSION);
			file.WriteUInt32(0);

			ClientMap::iterator it = m_mapClients.begin();
			for (; it != m_mapClients.end(); ++it) {
				CClientCredits *cur_credit = it->second;

				if (IsSaved(*cur_credit)) {
					const CreditStruct *const cstruct = cur_credit->GetDataStruct();
					file.WriteHash(cstruct->key);
					file.WriteUInt32(static_cast<uint32>(cstruct->uploaded));
					file.WriteUInt32(static_cast<uint32>(cstruct->downloaded));
					file.WriteUInt32(cstruct->nLastSeen);
					file.WriteUInt32(static_cast<uint32>(cstruct->uploaded >> 32));
					file.WriteUInt32(static_cast<uint32>(cstruct->downloaded >> 32));
					file.WriteUInt16(cstruct->nReserved3);
					file.WriteUInt8(cstruct->nKeySize);
					// Doesn't matter if this saves garbage, will be fixed on load.
					file.Write(cstruct->abySecureIdent, MAXPUBKEYSIZE);
					count++;
				}
			}

			file.Seek(1);
			file.WriteUInt32(count);

			// Append the metadata after the records, where older readers never look.
			// Seek to the end explicitly: the count fixup above left the position at
			// byte 5.
			file.Seek(0, wxFromEnd);
			SaveMetaTrailer(file);
		} catch (const CIOFailureException &e) {
			AddDebugLogErrorC(logCredits, "IO failure while saving clients.met: " + e.what());
		}
	} else {
		AddDebugLogErrorC(logCredits, "Failed to open existing creditfile!");
	}
}

void CClientCreditsList::SaveMetaTrailer(CFile &file)
{
	// Only clients we have actually met since this existed carry metadata, so on a file
	// inherited from an older build this writes nothing at all and the result stays byte-
	// identical to what that build produced.
	std::vector<ClientMetaTrailer::Entry> entries;
	for (const auto &entry : m_mapClients) {
		const CClientCredits *cur = entry.second;
		// Without a record, metadata would have nothing to attach to on the next load.
		if (cur->HasMeta() && IsSaved(*cur)) {
			entries.push_back({ cur->GetKey(), cur->GetMeta() });
		}
	}

	try {
		ClientMetaTrailer::Write(file, entries);
	} catch (const CIOFailureException &e) {
		// The records are already on disk and intact; losing the trailer costs
		// the metadata only, which is why it is written last.
		AddDebugLogErrorC(logCredits, "IO failure while saving clients.met metadata: " + e.what());
	}
}

void CClientCreditsList::GetAllCredits(std::vector<CClientCredits *> &result) const
{
	result.clear();
	result.reserve(m_mapClients.size());
	for (const auto &entry : m_mapClients) {
		result.push_back(entry.second);
	}
}

CClientCredits *CClientCreditsList::GetCredit(const CMD4Hash &key)
{
	CClientCredits *result;

	ClientMap::iterator it = m_mapClients.find(key);

	if (it == m_mapClients.end()) {
		result = new CClientCredits(key);
		m_mapClients[result->GetKey()] = result;
	} else {
		result = it->second;
	}

	result->SetLastSeen();

	return result;
}

void CClientCreditsList::Process()
{
	if (::GetTickCount64() - m_nLastSaved > MIN2MS(13))
		SaveList();
}

bool CClientCreditsList::CreateKeyPair()
{
	try {
		CryptoPP::AutoSeededX917RNG<CryptoPP::DES_EDE3> rng;
		CryptoPP::InvertibleRSAFunction privkey;
		privkey.Initialize(rng, RSAKEYSIZE);

		// Nothing we can do against this filename2char :/
		wxCharBuffer filename = filename2char(thePrefs::GetConfigDir() + CRYPTKEY_FILENAME);
		CryptoPP::FileSink *fileSink = new CryptoPP::FileSink(filename);
		CryptoPP::Base64Encoder *privkeysink = new CryptoPP::Base64Encoder(fileSink);
		privkey.DEREncode(*privkeysink);
		privkeysink->MessageEnd();

		// Do not delete these pointers: cryptopp takes ownership of them.

		AddDebugLogLineN(logCredits, "Created new RSA keypair");
	} catch (const CryptoPP::Exception &e) {
		AddDebugLogErrorC(logCredits,
			wxString("Failed to create new RSA keypair: ") + wxString(char2unicode(e.what())));
		wxFAIL;
		return false;
	}

	return true;
}

void CClientCreditsList::InitalizeCrypting()
{
	m_nMyPublicKeyLen = 0;
	memset(m_abyMyPublicKey, 0, 80); // not really needed; better for debugging tho
	m_pSignkey = NULL;

	if (!thePrefs::IsSecureIdentEnabled()) {
		return;
	}

	try {
		if (wxFileExists(thePrefs::GetConfigDir() + CRYPTKEY_FILENAME)) {
			off_t keySize = CPath::GetFileSize(thePrefs::GetConfigDir() + CRYPTKEY_FILENAME);

			if (keySize == wxInvalidOffset) {
				AddDebugLogErrorC(logCredits,
					"Cannot access 'cryptkey.dat', please check permissions.");
				return;
			} else if (keySize == 0) {
				AddDebugLogWarningC(
					logCredits, "'cryptkey.dat' is empty, recreating keypair.");
				CreateKeyPair();
			}
		} else {
			AddLogLineN(_("No 'cryptkey.dat' file found, creating."));
			CreateKeyPair();
		}

		CryptoPP::FileSource filesource(filename2char(thePrefs::GetConfigDir() + CRYPTKEY_FILENAME),
			true,
			new CryptoPP::Base64Decoder);
		m_pSignkey = new CryptoPP::RSASSA_PKCS1v15_SHA_Signer(filesource);
		CryptoPP::RSASSA_PKCS1v15_SHA_Verifier pubkey(
			*static_cast<CryptoPP::RSASSA_PKCS1v15_SHA_Signer *>(m_pSignkey));
		CryptoPP::ArraySink asink(m_abyMyPublicKey, 80);
		pubkey.GetMaterial().Save(asink);
		m_nMyPublicKeyLen = asink.TotalPutLength();
		asink.MessageEnd();
	} catch (const CryptoPP::Exception &e) {
		delete static_cast<CryptoPP::RSASSA_PKCS1v15_SHA_Signer *>(m_pSignkey);
		m_pSignkey = NULL;

		AddDebugLogErrorC(logCredits,
			wxString("Error while initializing encryption keys: ") +
				wxString(char2unicode(e.what())));
	}
}

uint8 CClientCreditsList::CreateSignature(CClientCredits *pTarget,
	uint8_t *pachOutput,
	uint8 nMaxSize,
	uint32 ChallengeIP,
	uint8 byChaIPKind,
	void *sigkey)
{
	CryptoPP::RSASSA_PKCS1v15_SHA_Signer *signer =
		static_cast<CryptoPP::RSASSA_PKCS1v15_SHA_Signer *>(sigkey);
	// signer param is used for debug only
	if (signer == NULL)
		signer = static_cast<CryptoPP::RSASSA_PKCS1v15_SHA_Signer *>(m_pSignkey);

	wxASSERT(pTarget);
	wxASSERT(pachOutput);

	if (!CryptoAvailable()) {
		return 0;
	}

	try {
		CryptoPP::SecByteBlock sbbSignature(signer->SignatureLength());
		CryptoPP::AutoSeededX917RNG<CryptoPP::DES_EDE3> rng;
		uint8_t abyBuffer[MAXPUBKEYSIZE + 9];
		uint32 keylen = pTarget->GetSecIDKeyLen();
		memcpy(abyBuffer, pTarget->GetSecureIdent(), keylen);
		// 4 additional bytes random data send from this client
		uint32 challenge = pTarget->m_dwCryptRndChallengeFrom;
		wxASSERT(challenge != 0);
		PokeUInt32(abyBuffer + keylen, challenge);

		uint16 ChIpLen = 0;
		if (byChaIPKind != 0) {
			ChIpLen = 5;
			PokeUInt32(abyBuffer + keylen + 4, ChallengeIP);
			PokeUInt8(abyBuffer + keylen + 4 + 4, byChaIPKind);
		}
		signer->SignMessage(rng, abyBuffer, keylen + 4 + ChIpLen, sbbSignature.begin());
		CryptoPP::ArraySink asink(pachOutput, nMaxSize);
		asink.Put(sbbSignature.begin(), sbbSignature.size());

		return asink.TotalPutLength();
	} catch (const CryptoPP::Exception &e) {
		AddDebugLogErrorC(logCredits,
			wxString("Error while creating signature: ") + wxString(char2unicode(e.what())));
		wxFAIL;

		return 0;
	}
}

bool CClientCreditsList::VerifyIdent(CClientCredits *pTarget,
	const uint8_t *pachSignature,
	uint8 nInputSize,
	const CNetworkAddress &address,
	uint8 byChaIPKind,
	uint32 ownIPAsSeen)
{
	wxASSERT(pTarget);
	wxASSERT(pachSignature);
	// A verified identity is bound to the endpoint it was proved on, so there has to be one.
	if (address.IsAbsent()) {
		return false;
	}
	if (!CryptoAvailable()) {
		pTarget->SetIdentState(IS_NOTAVAILABLE);
		return false;
	}
	bool bResult;
	try {
		CryptoPP::StringSource ss_Pubkey(
			(uint8_t *)pTarget->GetSecureIdent(), pTarget->GetSecIDKeyLen(), true, 0);
		CryptoPP::RSASSA_PKCS1v15_SHA_Verifier pubkey(ss_Pubkey);
		// 4 additional bytes random data send from this client +5 bytes v2
		uint8_t abyBuffer[MAXPUBKEYSIZE + 9];
		memcpy(abyBuffer, m_abyMyPublicKey, m_nMyPublicKeyLen);
		uint32 challenge = pTarget->m_dwCryptRndChallengeFor;
		wxASSERT(challenge != 0);
		PokeUInt32(abyBuffer + m_nMyPublicKeyLen, challenge);

		// v2 security improvements (not supported by 29b, not used as default by 29c)
		uint8 nChIpSize = 0;
		if (byChaIPKind != 0) {
			nChIpSize = 5;
			uint32 ChallengeIP = 0;
			switch (byChaIPKind) {
			case CRYPT_CIP_LOCALCLIENT:
				// The only kind that signs the peer's own address, so the only one that
				// needs it. v2 signs exactly four IPv4 bytes.
				if (!SecIdent::PeerIPv4(address, ChallengeIP)) {
					return false;
				}
				break;
			case CRYPT_CIP_REMOTECLIENT: {
				const bool lowID = ::IsLowID(theApp->GetED2KID());
				if (ownIPAsSeen == 0 && !theApp->GetPublicIP(true) && lowID) {
					AddDebugLogLineN(logCredits,
						"Warning: Maybe SecureHash Ident fails because LocalIP is "
						"unknown");
				}
				ChallengeIP = SecIdent::RemoteClientChallengeIP(ownIPAsSeen,
					theApp->GetPublicIP(true),
					theApp->GetPublicIP(),
					lowID,
					theApp->GetED2KID());
				break;
			}
			case CRYPT_CIP_NONECLIENT: // maybe not supported in future versions
				ChallengeIP = 0;
				break;
			}
			PokeUInt32(abyBuffer + m_nMyPublicKeyLen + 4, ChallengeIP);
			PokeUInt8(abyBuffer + m_nMyPublicKeyLen + 4 + 4, byChaIPKind);
		}
		// v2 end

		bResult = pubkey.VerifyMessage(
			abyBuffer, m_nMyPublicKeyLen + 4 + nChIpSize, pachSignature, nInputSize);
	} catch (const CryptoPP::Exception &e) {
		AddDebugLogLineC(logCredits,
			wxString("Error while verifying identity: ") + wxString(char2unicode(e.what())));
		bResult = false;
	}

	if (!bResult) {
		if (pTarget->GetIdentState() == IS_IDNEEDED)
			pTarget->SetIdentState(IS_IDFAILED);
	} else {
		return pTarget->Verified(address);
	}

	return bResult;
}

bool CClientCreditsList::CryptoAvailable() const
{
	return m_nMyPublicKeyLen > 0 && m_pSignkey != NULL;
}

#ifdef _DEBUG
bool CClientCreditsList::Debug_CheckCrypting()
{
	CryptoPP::AutoSeededX917RNG<CryptoPP::DES_EDE3> rng;

	CryptoPP::RSASSA_PKCS1v15_SHA_Signer priv(rng, 384);
	CryptoPP::RSASSA_PKCS1v15_SHA_Verifier pub(priv);

	uint8_t abyPublicKey[80];
	CryptoPP::ArraySink asink(abyPublicKey, 80);
	pub.DEREncode(asink);
	int8 PublicKeyLen = asink.TotalPutLength();
	asink.MessageEnd();
	uint32 challenge = rand();
	// create fake client which pretends to be this emule
	CreditStruct *newcstruct = new CreditStruct();
	CClientCredits newcredits(newcstruct);
	newcredits.SetSecureIdent(m_abyMyPublicKey, m_nMyPublicKeyLen);
	newcredits.m_dwCryptRndChallengeFrom = challenge;
	uint8_t pachSignature[200];
	memset(pachSignature, 0, 200);
	uint8 sigsize = CreateSignature(&newcredits, pachSignature, 200, 0, false, &priv);

	// next fake client uses the random created public key
	CreditStruct *newcstruct2 = new CreditStruct();
	CClientCredits newcredits2(newcstruct2);
	newcredits2.m_dwCryptRndChallengeFor = challenge;

	// Uncommenting any of abyPublicKey[5] = 34, m_abyMyPublicKey[5] = 22 or
	// pachSignature[5] = 232 makes the check below fail, as it should.

	newcredits2.SetSecureIdent(abyPublicKey, PublicKeyLen);

	// now verify this signature - if it's true everything is fine
	return VerifyIdent(&newcredits2, pachSignature, sigsize, CNetworkAddress::FromIPv4NetworkOrder(0), 0);
}
#endif
// File_checked_for_headers
