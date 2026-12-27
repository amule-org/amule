//								-*- C++ -*-
// This file is part of the aMule Project.
//
// Copyright (c) 2004-2011 Angel Vidal ( kry@amule.org )
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2003-2011 Barry Dunne (http://www.emule-project.net)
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

// Note To Mods //
/*
Please do not change anything here and release it..
There is going to be a new forum created just for the Kademlia side of the client..
If you feel there is an error or a way to improve something, please
post it in the forum first and let us look at it.. If it is a real improvement,
it will be added to the official client.. Changing something without knowing
what all it does can cause great harm to the network if released in mass form..
Any mod that changes anything within the Kademlia side will not be allowed to advertise
there client on the eMule forum..
*/

#ifndef ENTRY_H
#define ENTRY_H

#include <atomic>
#include "AICHHashList.h"
#include <memory>
#include "../utils/UInt128.h"
#include "../../Tag.h"
#include <time.h>
#include <list>
#include <map>

struct SSearchTerm;
class CFileDataIO;

////////////////////////////////////////
namespace Kademlia
{
////////////////////////////////////////

class CEntry
{
protected:
	struct sFileNameEntry
	{
		wxString m_filename;
		uint32_t m_popularityIndex;
	};

public:
	CEntry()
	{
		m_uIP = 0;
		m_uTCPport = 0;
		m_uUDPport = 0;
		m_uSize = 0;
		m_tLifeTime = time(NULL);
		m_bSource = false;
		m_extraTagBytes = 0;
	}

	virtual ~CEntry();
	virtual CEntry *Copy() const;
	virtual bool IsKeyEntry() const noexcept { return false; }

	bool GetIntTagValue(const wxString &tagname, uint64_t &value, bool includeVirtualTags = true) const;
	wxString GetStrTagValue(const wxString &tagname) const;

	// dbgSourceIP is the peer the tag came from, or 0 when we generated it ourselves.
	void AddTag(CTag *tag, uint32_t dbgSourceIP);
	uint32_t GetTagCount() const
	{
		return m_taglist.size() + ((m_uSize != 0) ? 1 : 0) + (GetCommonFileName().IsEmpty() ? 0 : 1);
	}
	void WriteTagList(CFileDataIO *data) { WriteTagListInc(data, 0); }

	wxString GetCommonFileNameLowerCase() const { return GetCommonFileName().MakeLower(); }
	wxString GetCommonFileName() const;
	void SetFileName(const wxString &name);

	uint32_t m_uIP;
	uint16_t m_uTCPport;
	uint16_t m_uUDPport;
	CUInt128 m_uKeyID;
	CUInt128 m_uSourceID;
	uint64_t m_uSize;
	time_t m_tLifeTime;
	bool m_bSource;
	//! Wire size of the tags kept for other clients without being understood here.
	uint32_t m_extraTagBytes;

protected:
	void WriteTagListInc(CFileDataIO *data, uint32_t increaseTagNumber = 0);
	typedef std::list<sFileNameEntry> FileNameList;
	FileNameList m_filenames;
	TagPtrList m_taglist;
};

class CKeyEntry : public CEntry
{
	friend class CIndexed;

protected:
	struct sPublishingIP
	{
		uint32_t m_ip;
		time_t m_lastPublish;
		// Index into m_aichHashes of the AICH root hash this publisher reported, or
		// CKadAICHHashList::INVALID_INDEX when it reported none (a pre-0x09 publisher
		// always reports none).
		uint16_t m_aichHashIdx;
	};

public:
	using PublishTracking = std::map<uint32_t, uint32_t>;
	explicit CKeyEntry(std::shared_ptr<PublishTracking> tracking = {});
	virtual ~CKeyEntry();

	virtual CEntry *Copy() const { return CEntry::Copy(); }
	virtual bool IsKeyEntry() const noexcept { return true; }

	// The matching work one keyword search request may do, in units of about 0.1 ns (see
	// Entry.cpp): roughly 0.1 s on a current desktop. The widest search the eMule
	// and aMule search boxes allow uses a quarter of it on a key that holds 50,000 entries.
	static const uint64_t SEARCH_BUDGET = 1000000000;

	// Takes the cost of the nodes visited, words looked up and tags scanned from budget. A tree
	// that runs out of budget does not match, and the caller stops when it reaches 0.
	bool SearchTermsMatch(const SSearchTerm *searchTerm, uint64_t &budget) const;
	// The words of a text with one space between them, so that "Big.Buck" and "big - buck" compare
	// alike as phrases.
	static wxString JoinWords(const wxString &text);
	void MergeIPsAndFilenames(CKeyEntry *fromEntry);
	void CleanUpTrackedPublishers();
	double GetTrustValue();
	// Use the same format snapshot as the keyword-index header for every entry.
	void WritePublishTrackingDataToFile(CFileDataIO *data, bool includesAICH);
	// `includesAICH` reflects the on-disk keyword-index version: files written before the AICH-
	// carrying version 4 have no hash block and no per-publisher hash index.
	void ReadPublishTrackingDataFromFile(
		CFileDataIO *data, bool includesAICH, const std::atomic<bool> *cancel = nullptr);

	// Records the AICH root hash a publisher sent in TAG_KADAICHHASHPUB. Only meaningful on a
	// freshly parsed entry, before MergeIPsAndFilenames() folds it into the stored entry: that
	// is where the hash gets attached to this publisher and the popularity counts of the merged
	// list are maintained.
	void SetPublishedAICHHash(const CKadAICHHash &hash);
	// Takes a tag of a published or saved entry within the KADEMLIAMAXKEYWORD* limits. tagBytes
	// is its size as sent. A name that is too long is not taken, and CIndexed::AddKeyword()
	// refuses an entry without a name.
	void AddPublishedTag(std::unique_ptr<CTag> tag, uint32_t tagBytes, uint32_t dbgSourceIP);
	uint16_t GetAICHHashCount() const { return m_aichHashes.GetSlotCount(); }
	void DirtyDeletePublishData();
	void WriteTagListWithPublishInfo(CFileDataIO *data);

protected:
	struct MatchState;
	bool MatchTerm(const SSearchTerm *searchTerm, MatchState &state) const;
	//! Whether @a name fits in the limits for one name and for all names of the entry.
	bool HasRoomForName(const wxString &name) const;
	void ReCalculateTrustValue();
	void AdjustGlobalPublishTracking(uint32_t ip, bool increase, const wxString &dbgReason);

	typedef std::list<sPublishingIP> PublishingIPList;
	typedef std::map<uint32_t, uint32_t> GlobalPublishIPMap;

	uint64_t m_lastTrustValueCalc;
	double m_trustValue;
	// The AICH root hashes reported for this entry, with one popularity
	// count per hash.  Empty for entries that only pre-0x09 peers published.
	CKadAICHHashList m_aichHashes;
	PublishingIPList *m_publishingIPs;
	std::shared_ptr<PublishTracking>
		m_publishTracking; // tracks count of publishings for each 255.255.255.0/24 subnet
};

} // namespace Kademlia

#endif // ENTRY_H
// File_checked_for_headers
