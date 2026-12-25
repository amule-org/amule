//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

#ifndef ECSPECIALTAGS_H
#define ECSPECIALTAGS_H

// #warning Kry - Preferences packet derived from packet, and that's ok, but shouldn't be here because this is
// a tag file and forces a stupid include
#include "ECPacket.h"                  // Needed for CECPacket
#include "../../../NetworkFunctions.h" // Needed for IsLowID
#include "../../../ClientCredits.h"    // Needed for EIdentState
#include <common/Format.h>             // Needed for CFormat
#include "../../../kademlia/utils/UInt128.h"

#include <wx/arrstr.h> // Needed for wxArrayString (refused-directory out-parameter of Apply)

#include <algorithm> // Needed for std::lower_bound
#include <cstring>   // Needed for memcpy
#include <map>
#include <vector>

/*
 * Specific tags for specific requests.
 *
 * The remote end only uses the getters, so classes that are nothing but a
 * constructor are left out of the remote build.
 */

class CServer;
class CKnownFile;
class CPartFile;
class CSearchFile;
class CUpDownClient;
class CFriend;

/*
 * EC tag encoder: skip a tag whose value is unchanged since the last request
 * for the same object and client.
 */

class CValueMap
{
	// Each type keeps its own cache: the same tag name sent as two types never suppresses itself.
	enum EKind : uint32
	{
		KIND_UINT8,
		KIND_UINT16,
		KIND_UINT32,
		KIND_UINT64,
		KIND_MD4,
		KIND_UINT128,
		KIND_STRING,
		KIND_DOUBLE,
		KIND_BOOL,
		KIND_TAG
	};

	// The last value sent: integers as they are, everything else as a 64-bit hash.
	// One flat vector per object instead of a tree node per tag: a daemon keeps one
	// of these for every object on every EC connection.
	struct SEntry
	{
		uint32 key;
		uint64 value;
	};

	std::vector<SEntry> m_entries; // Sorted by key.

	static uint32 Key(EKind kind, ec_tagname_t tagname)
	{
		return (static_cast<uint32>(kind) << 16) | tagname;
	}

	// A function object, not a function: std::lower_bound then inlines the compare.
	struct SKeyLess
	{
		bool operator()(const SEntry &entry, uint32 key) const { return entry.key < key; }
	};

	std::vector<SEntry>::iterator Find(uint32 key)
	{
		return std::lower_bound(m_entries.begin(), m_entries.end(), key, SKeyLess());
	}

	bool Contains(uint32 key) const
	{
		const std::vector<SEntry>::const_iterator it =
			std::lower_bound(m_entries.begin(), m_entries.end(), key, SKeyLess());
		return it != m_entries.end() && it->key == key;
	}

	// Stores `value` for the key and reports whether it is new or changed.
	bool Update(EKind kind, ec_tagname_t tagname, uint64 value)
	{
		const uint32 key = Key(kind, tagname);
		const std::vector<SEntry>::iterator it = Find(key);
		if (it != m_entries.end() && it->key == key) {
			if (it->value == value) {
				return false;
			}
			it->value = value;
			return true;
		}
		m_entries.insert(it, SEntry{ key, value });
		return true;
	}

	template <class T>
	void CreateTagT(EKind kind, ec_tagname_t tagname, uint64 value, const T &tagValue, CECTag *parent)
	{
		if (Update(kind, tagname, value)) {
			parent->AddTag(CECTag(tagname, tagValue));
		}
	}

	static uint64 Hash(const wxString &value)
	{
#if wxUSE_UNICODE_UTF8
		const wxScopedCharBuffer utf8 = value.utf8_str();
		return ECHashBytes(utf8.data(), utf8.length());
#else
		return ECHashBytes(value.wx_str(), value.length() * sizeof(wxStringCharType));
#endif
	}

public:
	// Whether an integer tag was ever sent through this map (they all go through uint64): lets a
	// caller that omits a value while it is zero still send its reset to zero.
	bool HasSentInt(ec_tagname_t tagname) const { return Contains(Key(KIND_UINT64, tagname)); }

	void CreateTag(ec_tagname_t tagname, uint8 value, CECTag *parent)
	{
		CreateTagT(KIND_UINT8, tagname, value, value, parent);
	}

	void CreateTag(ec_tagname_t tagname, uint16 value, CECTag *parent)
	{
		CreateTagT(KIND_UINT16, tagname, value, value, parent);
	}

	void CreateTag(ec_tagname_t tagname, uint32 value, CECTag *parent)
	{
		CreateTagT(KIND_UINT32, tagname, value, value, parent);
	}

	void CreateTag(ec_tagname_t tagname, uint64 value, CECTag *parent)
	{
		CreateTagT(KIND_UINT64, tagname, value, value, parent);
	}

	void CreateTag(ec_tagname_t tagname, const CMD4Hash &value, CECTag *parent)
	{
		CreateTagT(KIND_MD4, tagname, ECHashBytes(value.GetHash(), 16), value, parent);
	}

	void CreateTag(ec_tagname_t tagname, const CUInt128 &value, CECTag *parent)
	{
		uint8 bytes[16];
		value.ToByteArray(bytes);
		CreateTagT(KIND_UINT128, tagname, ECHashBytes(bytes, sizeof(bytes)), value, parent);
	}

	// String literals must not reach the bool overload. `const char*` -> bool is a
	// standard conversion and beats the user-defined one to wxString, so without
	// these the same call site would emit a BOOL tag on an incremental update and
	// a STRING tag on a full request.
	void CreateTag(ec_tagname_t tagname, const char *value, CECTag *parent)
	{
		CreateTag(tagname, wxString(value), parent);
	}

#ifdef USE_WX_EXTENSIONS
	void CreateTag(ec_tagname_t tagname, const wxChar *value, CECTag *parent)
	{
		CreateTag(tagname, wxString(value), parent);
	}
#endif

	// bool has its own CECTag constructor, so it needs its own overload: without
	// it a bool is ambiguous across the integer overloads, and casting to one
	// would change the wire type and break every client that reads it.
	void CreateTag(ec_tagname_t tagname, bool value, CECTag *parent)
	{
		CreateTagT(KIND_BOOL, tagname, value, value, parent);
	}

	// Compared by bit pattern, so a NaN is sent once and -0.0 differs from 0.0.
	void CreateTag(ec_tagname_t tagname, double value, CECTag *parent)
	{
		uint64 bits;
		memcpy(&bits, &value, sizeof(bits));
		CreateTagT(KIND_DOUBLE, tagname, bits, value, parent);
	}

	void CreateTag(ec_tagname_t tagname, const wxString &value, CECTag *parent)
	{
		CreateTagT(KIND_STRING, tagname, Hash(value), value, parent);
	}

	bool AddTag(const CECTag &tag, CECTag *parent)
	{
		// parent->AddTag() empties `tag`, so hash it first.
		if (!Update(KIND_TAG, tag.GetTagName(), tag.Fingerprint())) {
			return false;
		}
		parent->AddTag(tag);
		return true;
	}

	void ForgetTag(ec_tagname_t tagname)
	{
		const uint32 key = Key(KIND_TAG, tagname);
		const std::vector<SEntry>::iterator it = Find(key);
		if (it != m_entries.end() && it->key == key) {
			m_entries.erase(it);
		}
	}

	// True when a value for this tag has already gone out on this connection.
	// Decides whether a now-absent field needs an explicit "it is gone" frame: an
	// unoffered tag reads as UNCHANGED, since AddTag transmits only on a
	// difference and every receiver is add-only.
	bool HasTag(ec_tagname_t tagname) const { return Contains(Key(KIND_TAG, tagname)); }
};

// Add `value` under `tagname` to `parent`, letting the value map decide whether
// it changed, and constructing the CECTag only if it did.
//
// Unlike `parent->AddTag(CECTag(tagname, value), valuemap)`, which builds the
// tag first -- getter, string copy, allocation -- and only then asks whether it
// was needed. This compares the raw value against a typed cache and builds
// nothing when unchanged. On the client list, rebuilt on every poll with most
// fields static, that is the difference between paying for every field of every
// peer and paying only for what moved.
template <typename T>
inline void AddDiffTag(CECTag *parent, ec_tagname_t tagname, const T &value, CValueMap *valuemap)
{
	if (valuemap) {
		valuemap->CreateTag(tagname, value, parent);
	} else {
		parent->AddTag(CECTag(tagname, value));
	}
}

class CEC_Category_Tag : public CECTag
{
public:
	CEC_Category_Tag(uint32 cat_index, EC_DETAIL_LEVEL detail_level = EC_DETAIL_FULL);
	// for create-upate commands
	CEC_Category_Tag(
		uint32 cat_index, wxString name, wxString path, wxString comment, uint32 color, uint8 prio);

	bool Apply();
	bool Create();

	// Replace the carried download path with its canonical (symlink/junction-resolved) form, so the
	// stored category path matches what the roots check validated and cannot be re-resolved later
	// through a repointed link. Call only after the path passed IsRemoteDirChangeAllowed().
	void CanonicalizeStoredPath();

	wxString Name() const { return GetTagByNameSafe(EC_TAG_CATEGORY_TITLE)->GetStringData(); }
	wxString Path() const { return GetTagByNameSafe(EC_TAG_CATEGORY_PATH)->GetStringData(); }
	wxString Comment() const { return GetTagByNameSafe(EC_TAG_CATEGORY_COMMENT)->GetStringData(); }
	uint8 Prio() const { return GetTagByNameSafe(EC_TAG_CATEGORY_PRIO)->GetInt(); }
	uint32 Color() const { return GetTagByNameSafe(EC_TAG_CATEGORY_COLOR)->GetInt(); }

private:
	// Reports the path kept on a failed update. The request may carry no path tag.
	void SetPath(const wxString &path)
	{
		if (CECTag *tag = GetTagByName(EC_TAG_CATEGORY_PATH)) {
			tag->SetStringData(path);
		} else {
			AddTag(CECTag(EC_TAG_CATEGORY_PATH, path));
		}
	}
};

class CEC_Prefs_Packet : public CECPacket
{
public:
	CEC_Prefs_Packet(uint32 selection,
		EC_DETAIL_LEVEL prefs_detail = EC_DETAIL_FULL,
		EC_DETAIL_LEVEL cat_details = EC_DETAIL_FULL);

	// Applies the carried preferences to the running instance. On the core, a remote request
	// to point incoming/temp/shared at a folder outside the configured allowed roots is
	// refused: the stored value is kept and, when refusedDirs is non-null, the rejected raw
	// path is appended so EC_OP_SET_PREFERENCES can report it (reason code 3). The default
	// (nullptr) suits callers that do not report refusals, such as amulegui applying the
	// daemon's own state for display.
	// Returns false when a setting could not be saved.
	bool Apply(wxArrayString *refusedDirs = nullptr) const;
};

class CEC_Server_Tag : public CECTag
{
public:
	CEC_Server_Tag(const CServer *, EC_DETAIL_LEVEL);
	CEC_Server_Tag(const CServer *, CValueMap *valuemap);

	wxString ServerName(wxString *target = 0) const { return AssignIfExist(EC_TAG_SERVER_NAME, target); }
	wxString ServerDesc(wxString *target = 0) const { return AssignIfExist(EC_TAG_SERVER_DESC, target); }
	wxString ServerVersion(wxString *target = 0) const
	{
		return AssignIfExist(EC_TAG_SERVER_VERSION, target);
	}
	// Server host country, ISO 3166-1 alpha-2 lowercase, resolved core-side
	// (#440). Empty for an unresolved IP; absent when the daemon has no GeoIP.
	// Check tag presence to tell them apart, since AssignIfExist returns empty
	// for both.
	wxString Country(wxString *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_SERVER_COUNTRY, target);
	}

	uint32 GetPrio(uint32 *target = 0) const { return AssignIfExist(EC_TAG_SERVER_PRIO, target); }
	bool GetStatic(bool *target = 0) const { return AssignIfExist(EC_TAG_SERVER_STATIC, target); }

	uint32 GetPing(uint32 *target = 0) const { return AssignIfExist(EC_TAG_SERVER_PING, target); }
	uint32 GetFailed(uint32 *target = 0) const { return AssignIfExist(EC_TAG_SERVER_FAILED, target); }

	uint32 GetFiles(uint32 *target = 0) const { return AssignIfExist(EC_TAG_SERVER_FILES, target); }
	uint32 GetUsers(uint32 *target = 0) const { return AssignIfExist(EC_TAG_SERVER_USERS, target); }
	uint32 GetMaxUsers(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_SERVER_USERS_MAX, target);
	}
	uint32 GetSoftFiles(uint32 *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_SERVER_FILES_SOFT, target);
	}
	uint32 GetHardFiles(uint32 *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_SERVER_FILES_HARD, target);
	}
	uint32 GetTCPFlags(uint32 *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_SERVER_TCP_FLAGS, target);
	}
	uint32 GetUDPFlags(uint32 *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_SERVER_UDP_FLAGS, target);
	}

	uint32 ID() const { return GetInt(); }
};

class CEC_ConnState_Tag : public CECTag
{
public:
	CEC_ConnState_Tag(EC_DETAIL_LEVEL);

	uint32 GetEd2kId() const { return GetTagByNameSafe(EC_TAG_ED2K_ID)->GetInt(); }
	uint32 GetClientId() const { return GetTagByNameSafe(EC_TAG_CLIENT_ID)->GetInt(); }
	bool HasLowID() const { return GetEd2kId() < HIGHEST_LOWID_ED2K_KAD; }
	bool IsConnected() const { return IsConnectedED2K() || IsConnectedKademlia(); }
	bool IsConnectedED2K() const { return (GetInt() & 0x01) != 0; }
	bool IsConnectingED2K() const { return (GetInt() & 0x02) != 0; }
	bool IsConnectedKademlia() const { return (GetInt() & 0x04) != 0; }
	bool IsKadFirewalled() const { return (GetInt() & 0x08) != 0; }
	bool IsKadRunning() const { return (GetInt() & 0x10) != 0; }
	bool GetKadID(CUInt128 &target) const { return AssignIfExist(EC_TAG_KAD_ID, target); }

	// Unix timestamp of the most recent connect (amule-org/amule#174). Present
	// only while connected, so gate on IsConnectedED2K()/IsConnectedKademlia()
	// rather than trusting a 0 timestamp.
	bool GetED2KConnectedSince(uint32 &target) const
	{
		return AssignIfExist(EC_TAG_ED2K_CONNECTED_SINCE, target);
	}
	bool GetKadConnectedSince(uint32 &target) const
	{
		return AssignIfExist(EC_TAG_KAD_CONNECTED_SINCE, target);
	}
	// Both absent from an older core or one built without IPv6.
	bool GetIPv6State(uint8 &target) const { return AssignIfExist(EC_TAG_IPV6_STATE, target); }
	bool GetIPv6PublicIP(wxString &target) const { return AssignIfExist(EC_TAG_IPV6_PUBLIC_IP, target); }
};

class CEC_SharedFile_Tag : public CECTag
{
public:
	CEC_SharedFile_Tag(const CKnownFile *file,
		EC_DETAIL_LEVEL detail_level,
		CValueMap *valuemap = NULL,
		ec_tagname_t name = EC_TAG_KNOWNFILE);

	// template needs it
	uint32 ID() const { return GetInt(); }

	CMD4Hash FileHash() const { return GetTagByNameSafe(EC_TAG_PARTFILE_HASH)->GetMD4Data(); }
	wxString FileHashString() const { return FileHash().Encode(); }

	wxString FileName() const { return GetTagByNameSafe(EC_TAG_PARTFILE_NAME)->GetStringData(); }
	bool FileName(wxString &target) const { return AssignIfExist(EC_TAG_PARTFILE_NAME, target); }
	wxString FilePath() const { return GetTagByNameSafe(EC_TAG_KNOWNFILE_FILENAME)->GetStringData(); }
	bool FilePath(wxString &target) const { return AssignIfExist(EC_TAG_KNOWNFILE_FILENAME, target); }
	// The on-disk directory, status-agnostic: Temp for a partfile, the
	// destination once complete. Unlike FilePath(), this always means the folder.
	bool DirectoryPath(wxString &target) const { return AssignIfExist(EC_TAG_KNOWNFILE_PATH, target); }
	uint64 SizeFull() const { return GetTagByNameSafe(EC_TAG_PARTFILE_SIZE_FULL)->GetInt(); }
	wxString FileEd2kLink() const { return GetTagByNameSafe(EC_TAG_PARTFILE_ED2K_LINK)->GetStringData(); }

	uint8 UpPrio(uint8 *target = 0) const { return AssignIfExist(EC_TAG_KNOWNFILE_PRIO, target); }
	uint16 GetRequests(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_REQ_COUNT, target);
	}
	uint32 GetAllRequests(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_REQ_COUNT_ALL, target);
	}

	uint16 GetAccepts(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_ACCEPT_COUNT, target);
	}
	uint32 GetAllAccepts(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_ACCEPT_COUNT_ALL, target);
	}

	uint64 GetXferred(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_XFERRED, target);
	}
	uint64 GetAllXferred(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_XFERRED_ALL, target);
	}

	uint16 GetCompleteSourcesLow(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_COMPLETE_SOURCES_LOW, target);
	}
	uint16 GetCompleteSourcesHigh(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_COMPLETE_SOURCES_HIGH, target);
	}
	uint16 GetCompleteSources(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_COMPLETE_SOURCES, target);
	}

	uint16 GetOnQueue(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_ON_QUEUE, target);
	}

	bool HashingProgress(uint16 &target) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_HASHED_PART_COUNT, target);
	}

	// Live upload activity and share timestamps (issue #466). amulegui has no
	// m_ClientUploadList to compute them from, so the daemon sends them.
	uint32 GetUploadSpeed(uint32 *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_UPLOAD_SPEED, target);
	}

	uint16 GetUploadingCount(uint16 *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_UPLOADING_COUNT, target);
	}

	time_t GetSharedSince(time_t *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_SHARED_SINCE, target);
	}

	time_t GetLastUpload(time_t *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_LAST_UPLOAD, target);
	}

	// Last Verify Local Data result, in the FT_VERIFY_* encoding.
	bool GetVerifyDate(uint32 &target) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_VERIFY_DATE, target);
	}
	bool GetVerifyCorruptMD4(wxString &target) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_VERIFY_CORRUPT_MD4, target);
	}
	bool GetVerifyCorruptAICH(wxString &target) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_VERIFY_CORRUPT_AICH, target);
	}

	bool GetComment(wxString &target) const { return AssignIfExist(EC_TAG_KNOWNFILE_COMMENT, target); }
	bool GetRating(uint8 &target) const { return AssignIfExist(EC_TAG_KNOWNFILE_RATING, target); }

	bool GetAICHHash(wxString &target) const
	{
		return AssignIfExist(EC_TAG_KNOWNFILE_AICH_MASTERHASH, target);
	}

private:
	CMD4Hash GetMD4Data(); // Block it, because it doesn't work anymore!
};

class CEC_PartFile_Tag : public CEC_SharedFile_Tag
{
public:
	CEC_PartFile_Tag(const CPartFile *file, EC_DETAIL_LEVEL detail_level, CValueMap *valuemap = NULL);

	uint16 PartMetID() const { return GetTagByNameSafe(EC_TAG_PARTFILE_PARTMETID)->GetInt(); }

	uint64 SizeXfer(uint64 *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_SIZE_XFER, target); }
	uint64 SizeDone(uint64 *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_SIZE_DONE, target); }
	uint8 FileStatus(uint8 *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_STATUS, target); }
	bool Stopped(bool *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_STOPPED, target); }
	uint16 SourceCount(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT, target);
	}
	uint16 SourceNotCurrCount(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_NOT_CURRENT, target);
	}
	uint16 SourceXferCount(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_XFER, target);
	}
	uint16 SourceCountA4AF(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_A4AF, target);
	}
	uint32 Speed(uint32 *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_SPEED, target); }
	// Preserve a separately supplied smoothed rate across partial display-only updates.
	// Older daemons supply only SPEED, which was already smoothed before live rates.
	void UpdateDownloadRates(uint32 &displayRate, float &smoothedRate, bool &hasSmoothedRate) const;
	uint8 DownPrio(uint8 *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_PRIO, target); }
	uint32 FileCat(uint32 *target = nullptr) const { return AssignIfExist(EC_TAG_PARTFILE_CAT, target); }
	time_t LastSeenComplete(time_t *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_LAST_SEEN_COMP, target);
	}
	time_t LastDateChanged(time_t *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_LAST_RECV, target);
	}
	uint32 DownloadActiveTime(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_DOWNLOAD_ACTIVE, target);
	}
	uint16 AvailablePartCount(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_AVAILABLE_PARTS, target);
	}
	bool Shared(bool *target = 0) const { return AssignIfExist(EC_TAG_PARTFILE_SHARED, target); }
	bool A4AFAuto(bool &target) const { return AssignIfExist(EC_TAG_PARTFILE_A4AFAUTO, target); }
	bool HashingProgress(uint16 &target) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_HASHED_PART_COUNT, target);
	}

	uint64 GetLostDueToCorruption(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_LOST_CORRUPTION, target);
	}
	uint64 GetGainDueToCompression(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_GAINED_COMPRESSION, target);
	}
	uint32 TotalPacketsSavedDueToICH(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SAVED_ICH, target);
	}

	wxString PartMetName() const
	{
		uint16 id = PartMetID();
		return id ? wxString(CFormat("%03u.part.met") % id) : wxString();
	}

	wxString GetFileStatusString() const;
};

class CEC_UpDownClient_Tag : public CECTag
{
public:
	CEC_UpDownClient_Tag(const CUpDownClient *client, EC_DETAIL_LEVEL detail_level, CValueMap *valuemap);

	uint32 ID() const { return GetInt(); }

	CMD4Hash UserHash(CMD4Hash *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_HASH, target); }
	uint32 UserID(uint32 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_USER_ID, target); }

	wxString ClientName(wxString *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_NAME, target); }
	// Peer country ISO 3166-1 alpha-2 code (lowercase), resolved core-side (#439).
	// Empty for an unresolved IP; the tag is absent when the daemon has no GeoIP.
	// Callers wanting to distinguish "absent" from "empty" must check the tag's
	// presence (GetTagByName), since AssignIfExist returns empty for both.
	wxString Country(wxString *target = nullptr) const
	{
		return AssignIfExist(EC_TAG_CLIENT_COUNTRY, target);
	}
	uint32 SpeedUp(uint32 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_UP_SPEED, target); }
	float SpeedDown(float *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_DOWN_SPEED, target); }

	uint64 XferUp(uint64 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_UPLOAD_TOTAL, target); };
	uint64 XferDown(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_DOWNLOAD_TOTAL, target);
	}
	uint64 XferUpSession(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_UPLOAD_SESSION, target);
	}
	uint64 XferDownSession(uint64 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SIZE_XFER, target);
	}

	bool FriendSlot(bool &target) const { return AssignIfExist(EC_TAG_CLIENT_FRIEND_SLOT, target); }

	bool ClientSoftware(uint8 &target) const { return AssignIfExist(EC_TAG_CLIENT_SOFTWARE, target); }
	bool SoftVerStr(wxString &target) const { return AssignIfExist(EC_TAG_CLIENT_SOFT_VER_STR, target); }

	bool ClientUploadState(uint8 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_UPLOAD_STATE, target);
	}
	bool ClientDownloadState(uint8 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_DOWNLOAD_STATE, target);
	}
	//! Unix time of the next ask, 0 if none; absent on a core older than the tag.
	bool GetNextAskTime(uint64 &target) const { return AssignIfExist(EC_TAG_CLIENT_NEXT_ASK_AT, target); }
	bool GetUploadWaitStartedAt(uint64 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_UPLOAD_WAIT_STARTED_AT, target);
	}
	bool GetLastUploadRequestAt(uint64 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_LAST_UPLOAD_REQUEST_AT, target);
	}
	bool GetUploadTurnFailures(uint16 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_UPLOAD_TURN_FAILURES, target);
	}

	// uint32 WaitTime(uint32 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_WAIT_TIME, target);
	// } uint32 XferTime(uint32 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_XFER_TIME,
	// target); } uint32 LastReqTime(uint32 *target = 0) const { return
	// AssignIfExist(EC_TAG_CLIENT_LAST_TIME, target); } uint32 QueueTime(uint32 *target = 0) const {
	// return AssignIfExist(EC_TAG_CLIENT_QUEUE_TIME, target); }
	bool GetSourceFrom(uint8 &target) const { return AssignIfExist(EC_TAG_CLIENT_FROM, target); }
	//! One bit per ESourceFrom; absent on a core older than the tag.
	bool GetSourceOriginMask(uint32 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_FROM_MASK, target);
	}
	//! Packed by PackContactRoute(); absent on a core older than the tag.
	bool GetContactRoute(uint8 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_CONTACT_ROUTE, target);
	}
	//! Packed by PackConnectionRoute(); absent on a core older than the tag.
	bool GetConnectionRoute(uint8 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_CONNECTION_ROUTE, target);
	}

	bool UserIP(uint32 &target) const { return AssignIfExist(EC_TAG_CLIENT_USER_IP, target); }
	//! Empty when the peer has no IPv6 address; absent on a core older than the tag.
	wxString UserIPv6(wxString *target) const { return AssignIfExist(EC_TAG_CLIENT_USER_IPV6, target); }
	uint16 UserPort(uint16 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_USER_PORT, target); }
	uint32 ServerIP(uint32 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_SERVER_IP, target); }
	uint16 ServerPort(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_SERVER_PORT, target);
	}
	wxString ServerName(wxString *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_SERVER_NAME, target);
	}
	bool KadPort(uint16 &target) const { return AssignIfExist(EC_TAG_CLIENT_KAD_PORT, target); }

	uint32 Score(uint32 *target = 0) const { return AssignIfExist(EC_TAG_CLIENT_SCORE, target); }
	uint16 WaitingPosition(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_WAITING_POSITION, target);
	}
	uint16 RemoteQueueRank(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_REMOTE_QUEUE_RANK, target);
	}
	uint16 OldRemoteQueueRank(uint16 *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_OLD_REMOTE_QUEUE_RANK, target);
	}

	EIdentState GetCurrentIdentState(EIdentState *target = 0) const
	{
		return (EIdentState)AssignIfExist(EC_TAG_CLIENT_IDENT_STATE, (uint32 *)target);
	}
	bool ObfuscationStatus(uint8 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_OBFUSCATION_STATUS, target);
	}
	bool ModCapabilities(uint32 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_MOD_CAPABILITIES, target);
	}
	bool HasExtendedProtocol(bool *target = 0) const
	{
		return AssignIfExist(EC_TAG_CLIENT_EXT_PROTOCOL, target);
	}
	bool NextRequestedPart(uint16 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_NEXT_REQUESTED_PART, target);
	}
	bool LastDownloadingPart(uint16 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_LAST_DOWNLOADING_PART, target);
	}

	bool UploadFile(uint32 &target) const { return AssignIfExist(EC_TAG_CLIENT_UPLOAD_FILE, target); }
	bool RequestFile(uint32 &target) const { return AssignIfExist(EC_TAG_CLIENT_REQUEST_FILE, target); }
	bool RemoteFilename(wxString &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_REMOTE_FILENAME, target);
	}
	bool DisableViewShared(bool &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_DISABLE_VIEW_SHARED, target);
	}
	bool Version(uint32 &target) const { return AssignIfExist(EC_TAG_CLIENT_VERSION, target); }
	bool ModVersion(wxString &target) const { return AssignIfExist(EC_TAG_CLIENT_MOD_VERSION, target); }

	//! Remove only the exact legacy version suffix sent by older daemons.
	static wxString StripModSuffix(const wxString &version, const wxString &modVersion);
	bool OSInfo(wxString &target) const { return AssignIfExist(EC_TAG_CLIENT_OS_INFO, target); }
	bool AvailableParts(uint16 &target) const
	{
		return AssignIfExist(EC_TAG_CLIENT_AVAILABLE_PARTS, target);
	}

private:
	CMD4Hash GetMD4Data(); // Block it, because it doesn't work anymore!
};

class CEC_SearchFile_Tag : public CECTag
{
public:
	CEC_SearchFile_Tag(const CSearchFile *file,
		EC_DETAIL_LEVEL detail_level,
		CValueMap *valuemap = nullptr,
		uint32 searchID = 0);

	// template needs it
	uint32 ID() const { return GetInt(); }
	uint32 ParentID() const { return GetTagByNameSafe(EC_TAG_SEARCH_PARENT)->GetInt(); }
	// Multi-search: the owning search's ID, present only in the daemon's
	// union-poll reply (amulegui). 0 when absent (legacy single-search) --
	// callers fall back to the single current-search ID.
	uint32 SearchID() const { return GetTagByNameSafe(EC_TAG_SEARCH_ID)->GetInt(); }

	CMD4Hash FileHash() const { return GetTagByNameSafe(EC_TAG_PARTFILE_HASH)->GetMD4Data(); }
	wxString FileHashString() const { return FileHash().Encode(); }

	wxString FileName() const { return GetTagByNameSafe(EC_TAG_PARTFILE_NAME)->GetStringData(); }
	uint64 SizeFull() const { return GetTagByNameSafe(EC_TAG_PARTFILE_SIZE_FULL)->GetInt(); }
	uint32 SourceCount(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT, target);
	}
	uint32 CompleteSourceCount(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_XFER, target);
	}
	bool AlreadyHave() const
	{
		// "Already have" means the file is downloaded/shared or actively
		// downloading -- NOT a result the user canceled/removed, which is
		// re-downloadable and must not read as held. Values mirror
		// CSearchFile::DownloadStatus: NEW=0, DOWNLOADED=1, QUEUED=2,
		// CANCELED=3, QUEUEDCANCELED=4.
		const int st = GetTagByNameSafe(EC_TAG_PARTFILE_STATUS)->GetInt();
		return st != 0 /* NEW */ && st != 3 /* CANCELED */;
	}
	uint32 DownloadStatus(uint32 *target = 0) const
	{
		return AssignIfExist(EC_TAG_PARTFILE_STATUS, target);
	}
	bool GetRating(uint8 &target) const { return AssignIfExist(EC_TAG_KNOWNFILE_RATING, target); }

	// Browse ("View Files") source info: the peer's id/port and the shared
	// folder this result lives in. The daemon emits these only for browse
	// results; for ordinary server/Kad results the tags are absent and the
	// out-params are left untouched (callers keep their defaults).
	void GetBrowseSource(uint32_t &clientID, uint16_t &clientPort, wxString &directory) const
	{
		AssignIfExist(EC_TAG_SEARCHFILE_CLIENT_ID, &clientID);
		AssignIfExist(EC_TAG_SEARCHFILE_CLIENT_PORT, &clientPort);
		AssignIfExist(EC_TAG_SEARCHFILE_DIRECTORY, &directory);
	}

private:
	CMD4Hash GetMD4Data(); // Block it, because it doesn't work anymore!
};

constexpr uint64 SEARCH_MAX_MIN_BITRATE_KBPS = 1000000;
constexpr uint64 SEARCH_MAX_MIN_DURATION_SECONDS = 86400;

// Optional media filters passed to the search-request constructor.
struct CSearchMetadata
{
	uint64 minBitrateKbps = 0;
	uint64 minLength = 0;
	wxString codec;
	wxString title;
	wxString album;
	wxString artist;
};

class CEC_Search_Tag : public CECTag
{
public:
	// search request
	CEC_Search_Tag(const wxString &name,
		EC_SEARCH_TYPE search_type,
		const wxString &file_type,
		const wxString &extension,
		uint32 avail,
		uint64 min_size,
		uint64 max_size,
		const CSearchMetadata &metadata = CSearchMetadata());

	wxString SearchText() const { return GetTagByNameSafe(EC_TAG_SEARCH_NAME)->GetStringData(); }
	EC_SEARCH_TYPE SearchType() const { return (EC_SEARCH_TYPE)GetInt(); }
	uint64 MinSize() const { return GetTagByNameSafe(EC_TAG_SEARCH_MIN_SIZE)->GetInt(); }
	uint64 MaxSize() const { return GetTagByNameSafe(EC_TAG_SEARCH_MAX_SIZE)->GetInt(); }
	uint64 MinBitrate() const { return GetTagByNameSafe(EC_TAG_SEARCH_MIN_BITRATE)->GetInt(); }
	uint64 MinLength() const { return GetTagByNameSafe(EC_TAG_SEARCH_MIN_LENGTH)->GetInt(); }
	wxString Codec() const { return GetTagByNameSafe(EC_TAG_SEARCH_CODEC)->GetStringData(); }
	wxString Title() const { return GetTagByNameSafe(EC_TAG_SEARCH_TITLE)->GetStringData(); }
	wxString Album() const { return GetTagByNameSafe(EC_TAG_SEARCH_ALBUM)->GetStringData(); }
	wxString Artist() const { return GetTagByNameSafe(EC_TAG_SEARCH_ARTIST)->GetStringData(); }
	uint32 Avail() const { return GetTagByNameSafe(EC_TAG_SEARCH_AVAILABILITY)->GetInt(); }
	wxString SearchExt() const { return GetTagByNameSafe(EC_TAG_SEARCH_EXTENSION)->GetStringData(); }
	wxString SearchFileType() const { return GetTagByNameSafe(EC_TAG_SEARCH_FILE_TYPE)->GetStringData(); }
};

class CEC_StatTree_Node_Tag : public CECTag
{
public:
	CEC_StatTree_Node_Tag(); // just to keep compiler happy
	wxString GetDisplayString() const;
};

class CEC_Friend_Tag : public CECTag
{
public:
	CEC_Friend_Tag(const CFriend *Friend, CValueMap *valuemap);

	uint32 ID() const { return GetInt(); }
	bool Name(wxString &target) const { return AssignIfExist(EC_TAG_FRIEND_NAME, target); }
	bool UserHash(CMD4Hash &target) const { return AssignIfExist(EC_TAG_FRIEND_HASH, target); }
	bool IP(uint32 &target) const { return AssignIfExist(EC_TAG_FRIEND_IP, target); }
	bool Port(uint16 &target) const { return AssignIfExist(EC_TAG_FRIEND_PORT, target); }
	bool Client(uint32 &target) const { return AssignIfExist(EC_TAG_FRIEND_CLIENT, target); }
	bool FriendSlot(bool &target) const { return AssignIfExist(EC_TAG_FRIEND_FRIENDSLOT, target); }
};

#endif /* ECSPECIALTAGS_H */
// File_checked_for_headers
