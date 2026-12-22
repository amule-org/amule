//
// This file is part of the aMule Project.
//
// Parts of this file are based on work from pan One (http://home-3.tiscali.nl/~meost/pms/)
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

#include <algorithm>   // std::remove_if
#include "KnownFile.h" // Do_not_auto_remove

#include "CompleteSourcesThrottle.h" // CompleteSourcesNeedRecompute
#include "SearchRatingFilter.h"

#include <protocol/kad/Constants.h>
#include <protocol/ed2k/Client2Client/TCP.h>
#include <protocol/ed2k/ClientSoftware.h>
#include <protocol/Protocols.h>
#include <tags/FileTags.h>

#include <wx/config.h>

#ifdef CLIENT_GUI
#include "UpDownClientEC.h" // Needed for CUpDownClient
#else
#include "updownclient.h" // Needed for CUpDownClient
#endif

#include "MemFile.h"          // Needed for CMemFile
#include "PartStatusWriter.h" // Needed for WriteCompleteFilePartStatus
#include "UploadQueue.h"      // Needed for CUploadQueue (EndCorruptUploadSessions)
#include "Packet.h"           // Needed for CPacket
#include "Preferences.h"      // Needed for CPreferences
#include "KnownFileList.h"    // Needed for CKnownFileList
#include "amule.h"            // Needed for theApp
#include "PartFile.h"         // Needed for SavePartFile
#include "ClientList.h"       // Needed for clientlist (buddy support)
#include "SourceExchangePacket.h"
#include "Logger.h"
#include "ScopedPtr.h"     // Needed for CScopedArray and CScopedPtr
#include "GuiEvents.h"     // Needed for Notify_*
#include "SearchFile.h"    // Needed for CSearchFile
#include "FileArea.h"      // Needed for CFileArea
#include "FileAutoClose.h" // Needed for CFileAutoClose
#include "Server.h"        // Needed for CServer

#include "CryptoPP_Inc.h" // Needed for MD4

#include <common/Format.h>

#ifndef CLIENT_GUI
#include "kademlia/kademlia/Kademlia.h"      // Needed for CKademlia (Kad state)
#include "kademlia/kademlia/Search.h"        // Needed for CSearch::NOTES
#include "kademlia/kademlia/SearchManager.h" // Needed for CSearchManager::PrepareLookup
#include "kademlia/kademlia/Entry.h"         // Needed for Kademlia::CEntry (Kad notes)
#include "DownloadQueue.h"                   // Needed for downloadqueue lookup
#include "SearchList.h"                      // Needed for searchlist lookup
#include "NetworkFunctions.h"                // Needed for Uint32toStringIP (Kad note author)
#include <tags/FileTags.h>                   // Needed for TAG_FILERATING / TAG_DESCRIPTION
#include "Statistics.h"                      // Needed for theStats::GetUptimeMillis
#include "ThreadTasks.h"                     // Needed for CThreadScheduler and CVerifyLocalDataTask

#include "KadCallbackPolicy.h" // Needed for CanPublishSource
#include "KadPointerPolicy.h"  // Needed for DefersKadSourcePublish
#include "SharedFileList.h"    // Needed for CSharedFileList::CurrentKadPublishFacts
#endif

CFileStatistic::CFileStatistic(CKnownFile *parent)
: fileParent(parent)
, requested(0)
, transferred(0)
, accepted(0)
, alltimerequested(0)
, alltimetransferred(0)
, alltimeaccepted(0)
{
}

#ifndef CLIENT_GUI

void CFileStatistic::AddRequest()
{
	wxASSERT(wxThread::IsMain());
	requested++;
	alltimerequested++;
	theApp->knownfiles->requested++;
	if (fileParent && fileParent->IsPartFile()) {
		static_cast<CPartFile *>(fileParent)->MarkStatsDirty();
	}
	if (fileParent) {
		fileParent->MarkECChanged();
	}
	Notify_SharedFilesUpdateItemDeferred(fileParent);
}

void CFileStatistic::AddAccepted()
{
	wxASSERT(wxThread::IsMain());
	accepted++;
	alltimeaccepted++;
	theApp->knownfiles->accepted++;
	if (fileParent && fileParent->IsPartFile()) {
		static_cast<CPartFile *>(fileParent)->MarkStatsDirty();
	}
	if (fileParent) {
		fileParent->MarkECChanged();
	}
	Notify_SharedFilesUpdateItemDeferred(fileParent);
}

void CFileStatistic::AddTransferred(uint64 bytes)
{
	wxASSERT(wxThread::IsMain());
	transferred += bytes;
	alltimetransferred += bytes;
	theApp->knownfiles->transferred += bytes;
	if (fileParent && fileParent->IsPartFile()) {
		static_cast<CPartFile *>(fileParent)->MarkStatsDirty();
	}
	if (fileParent) {
		// Upload-activity stamp (#466), the upload-side analogue of m_lastDateChanged. Here
		// because this is the only point where sent bytes are attributed to the file.
		fileParent->SetLastUpload(time(nullptr));
		fileParent->MarkECChanged();
	}
	// Runs per sent block; the GUI repaints the row on its one-second tick.
	Notify_SharedFilesUpdateItemDeferred(fileParent);
}

#endif // CLIENT_GUI

/* Static storage for the process-wide EC change generation counter.
 * See `CKnownFile::MarkECChanged()` doc in KnownFile.h. */
std::atomic<uint64> CKnownFile::s_globalEcGen{ 0 };

uint32 CKnownFile::GetMetaDataVer() const
{
	// Derived from tag presence, with no separate m_uMetaDataVer field.
	//
	// ANY FT_MEDIA_* tag counts, not FT_MEDIA_LENGTH alone. The length-only test rested on a
	// false premise -- that a successful probe always yields a duration. MediaProbe succeeds on
	// a duration OR a codec, so a file the helper can identify but not time gets a codec and no
	// length. That left the four consumers of this predicate disagreeing: the ed2k publisher
	// checks each tag individually and advertised the codec to every peer, while Kad, EC and
	// the file-detail dialog reported no metadata at all. It also drives the "already probed"
	// gate in CSharedFileList, so those files were re-probed on every startup, forever.
	//
	// One pass over m_taglist rather than six Get*TagValue calls, each scanning it end to end:
	// this runs per file per EC update, and the worst case is the common one -- a non-media
	// file matches nothing.
	for (const CTag &tag : m_taglist) {
		switch (tag.GetNameID()) {
		case FT_MEDIA_LENGTH:
		case FT_MEDIA_BITRATE:
			if (tag.IsInt() && tag.GetInt() > 0) {
				return 1;
			}
			break;
		case FT_MEDIA_CODEC:
		case FT_MEDIA_ARTIST:
		case FT_MEDIA_ALBUM:
		case FT_MEDIA_TITLE:
			if (tag.IsStr() && !tag.GetStr().IsEmpty()) {
				return 1;
			}
			break;
		default:
			break;
		}
	}
	return 0;
}

void CKnownFile::MarkECChanged()
{
	// Single atomic pre-increment + atomic store. Generation values ascend strictly across all
	// files and threads; readers (Get_EC_Response_GetUpdate) compare against the highest gen
	// they have already sent and ignore lesser ones.
	m_ecGen.store(s_globalEcGen.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

#ifndef CLIENT_GUI
void CAbstractFile::AddNote(Kademlia::CEntry *pEntry)
{
	CKadEntryPtrList::iterator it = m_kadNotes.begin();
	for (; it != m_kadNotes.end(); ++it) {
		Kademlia::CEntry *entry = *it;
		if (entry->m_uIP == pEntry->m_uIP || entry->m_uSourceID == pEntry->m_uSourceID) {
			delete pEntry;
			return;
		}
	}
	m_kadNotes.push_front(pEntry);
}

void CAbstractFile::GetKadNotesComments(FileRatingList &list) const
{
	// One entry per responding Kad node (stored by CSearch::ProcessResultNotes).
	for (Kademlia::CEntry *entry : getNotes()) {
		uint64_t rating = 0;
		entry->GetIntTagValue(TAG_FILERATING, rating);
		wxString comment = entry->GetStrTagValue(TAG_DESCRIPTION);
		if (comment.IsEmpty() && rating == 0) {
			continue;
		}
		wxString userName = entry->m_uIP ? Uint32toStringIP(entry->m_uIP) : wxString(_("Kad user"));
		list.emplace_back(userName, entry->GetCommonFileName(), (sint16)rating, comment);
	}
}

void CAbstractFile::GetRatingAndComments(FileRatingList &list) const
{
	// Base version: just the on-demand Kad notes, which is exactly what a search result
	// carries. CPartFile overrides to prepend its connected-source comments.
	list.clear();
	GetKadNotesComments(list);
}
#else
void CAbstractFile::AddNote(Kademlia::CEntry *) {}

void CAbstractFile::GetKadNotesComments(FileRatingList &) const {}

void CAbstractFile::GetRatingAndComments(FileRatingList &list) const
{
	// amulegui receives ratings/comments prebuilt over EC, cached in m_FileRatingList by the
	// remote containers. One implementation serves downloads, shared files and search results.
	list = m_FileRatingList;
}
#endif

void CAbstractFile::GetShownRatingAndComments(FileRatingList &list) const
{
	GetRatingAndComments(list);
	// amulegui receives the list already filtered by the core, with the core's current settings.
#ifndef CLIENT_GUI
	list.remove_if([](const SFileRating &entry) { return thePrefs::IsCommentFiltered(entry.Comment); });
#endif
}

bool CAbstractFile::HasFakeKadRating() const
{
	FileRatingList list;
	GetShownRatingAndComments(list);
	return std::any_of(list.begin(), list.end(), [](const SFileRating &entry) {
		return SearchRatingFilter::IsFakeRating(entry.Rating);
	});
}

/* Known File */

CKnownFile::CKnownFile()
: statistic(this)
{
	Init();
}

CKnownFile::CKnownFile(uint32 ecid)
: CECID(ecid)
, statistic(this)
{
	Init();
}

// #warning Experimental: Construct a CKnownFile from a CSearchFile
CKnownFile::CKnownFile(const CSearchFile &searchFile)
: // This will copy the file hash
	CAbstractFile(static_cast<const CAbstractFile &>(searchFile))
, statistic(this)
{
	Init();

	// Use CKnownFile::SetFileName()
	SetFileName(searchFile.GetFileName());

	// Use CKnownFile::SetFileSize()
	SetFileSize(searchFile.GetFileSize());
}

void CKnownFile::Init()
{
	// Stamp the EC generation immediately so a newly-constructed file is `> 0` from every
	// existing connection's m_lastEcGenSeen. Without it the first INC_UPDATE cycle inside the
	// 60 s backstop window after a file is added would skip it, its default-zero gen looking
	// unchanged.
	MarkECChanged();

	m_showSources = false;
	m_showPeers = false;
	m_nCompleteSourcesTime = time(NULL);
	m_nCompleteSourcesCount = 0;
	m_nCompleteSourcesCountLo = 0;
	m_nCompleteSourcesCountHi = 0;
	m_bCommentLoaded = false;
	m_iPartCount = 0;
	m_iED2KPartCount = 0;
	m_iED2KPartHashCount = 0;
	m_PublishedED2K = false;
	kadFileSearchID = 0;
	m_lastPublishTimeKadSrc = 0;
	m_lastPublishTimeKadNotes = 0;
	m_lastBuddyIP = 0;
	m_lastBuddyPort = 0;
	m_lastDateChanged = 0;
	m_lastUploadDatetime = 0;
	m_dateShared = 0;
	// Sentinel "unknown": LoadFromFile fills this from FT_LASTSEEN when present, else from the
	// file's own mtime -- so a known.met predating the tag gets a useful aging signal on the
	// first save after upgrade rather than every record looking "fresh now" for a TTL window.
	// Fresh hashes bump this in CKnownFileList::Append.
	m_lastSeen = 0;
	m_bAutoUpPriority = thePrefs::GetNewAutoUp();
	m_iUpPriority = (m_bAutoUpPriority) ? PR_HIGH : PR_NORMAL;
	m_hashingProgress = 0;

#ifndef CLIENT_GUI
	m_pAICHHashSet = new CAICHHashSet(this);
#endif
}

void CKnownFile::SetFileSize(uint64 nFileSize)
{
	CAbstractFile::SetFileSize(nFileSize);
#ifndef CLIENT_GUI
	m_pAICHHashSet->SetFileSize(nFileSize);
#endif

	// Part hashes per the ed2k protocol. The boundary rule: a file whose size is an exact
	// multiple of PARTSIZE carries one extra part hash, and that last one is always the MD4 of
	// nothing, 31D6CFE0D16AE931B73C59D7E0C089C0 -- the *special part hash*.

	// File size       Data parts      ED2K parts      ED2K part hashs
	// ---------------------------------------------------------------
	// 1..PARTSIZE-1   1               1               0(!)
	// PARTSIZE        1               2(!)            2(!)
	// PARTSIZE+1      2               2               2
	// PARTSIZE*2      2               3(!)            3(!)
	// PARTSIZE*2+1    3               3               3

	if (nFileSize == 0) {
		// wxFAIL; // Kry - Why commented out by lemonfan? it can never be 0
		m_iPartCount = 0;
		m_iED2KPartCount = 0;
		m_iED2KPartHashCount = 0;
		m_sizeLastPart = 0;
		return;
	}

	// nr. of data parts
	m_iPartCount = nFileSize / PARTSIZE + 1;
	// size of last part
	m_sizeLastPart = nFileSize % PARTSIZE;
	// file with size of n * PARTSIZE
	if (m_sizeLastPart == 0) {
		m_sizeLastPart = PARTSIZE;
		m_iPartCount--;
	}

	// nr. of parts to be used with OP_FILESTATUS
	m_iED2KPartCount = nFileSize / PARTSIZE + 1;

	// nr. of parts to be used with OP_HASHSETANSWER
	m_iED2KPartHashCount = nFileSize / PARTSIZE;
	if (m_iED2KPartHashCount != 0) {
		m_iED2KPartHashCount += 1;
	}
}

void CKnownFile::AddUploadingClient(CUpDownClient *client)
{
	m_ClientUploadList.insert(CCLIENTREF(client, "CKnownFile::AddUploadingClient m_ClientUploadList"));

	SourceItemType type = UNAVAILABLE_SOURCE;
	switch (client->GetUploadState()) {
	case US_UPLOADING:
	case US_ONUPLOADQUEUE:
		type = AVAILABLE_SOURCE;
		break;
	default: {
		// Any other state is UNAVAILABLE_SOURCE by default.
	}
	}

	Notify_SharedCtrlAddClient(
		this, CCLIENTREF(client, "CKnownFile::AddUploadingClient Notify_SharedCtrlAddClient"), type);

	UpdateAutoUpPriority();
	// GetQueuedCount() = m_ClientUploadList.size() -- exported via EC.
	MarkECChanged();
}

void CKnownFile::RemoveUploadingClient(CUpDownClient *client)
{
	if (m_ClientUploadList.erase(CCLIENTREF(client, ""))) {
		Notify_SharedCtrlRemoveClient(client->ECID(), this);
		UpdateAutoUpPriority();
		MarkECChanged();
	}
}

#ifndef CLIENT_GUI
void CKnownFile::VerifyLocalData() const
{
	// The task snapshots this file, so the check reads this copy and its result is recorded on
	// it -- not on whichever record a hash lookup would return for the same content.
	if (IsPartFile()) {
		AddLogLineN(CFormat(_("Verify Local Data: %s is still downloading, so it was not "
				      "checked.")) %
			    GetFileName());
		return;
	}
	// Replace a queued automatic check so this explicit request runs at high priority
	// and reports success. A running automatic check restarts as manual; an existing
	// manual check keeps its progress.
	CThreadScheduler::AddTask(new CVerifyLocalDataTask(this), CThreadScheduler::Overwrite::LowerPriority);
}

// Live upload activity summarised from m_ClientUploadList (issue #466). Core-only: the list is
// populated on the daemon and amulegui receives the results over EC. The list holds uploading and
// queued clients alike, so queued ones (datarate 0, state != US_UPLOADING) contribute nothing.
uint32 CKnownFile::GetUploadDatarate() const
{
	uint64 total = 0;
	for (const CClientRef &ref : m_ClientUploadList) {
		total += ref.GetDisplayUploadDatarate();
	}
	return CDisplayRateCounter::ClampRate(total);
}

void CKnownFile::MaybeScheduleVerification()
{
	const uint32 days = thePrefs::GetSharedFileReverifyDays();
	if (days == 0 || IsPartFile()) {
		return;
	}
	const uint64 uptime = theStats::GetUptimeMillis();
	const time_t now = time(nullptr);
	if (now <= 0 ||
		!m_autoVerifySchedule.IsDue(days, m_verifyResult.date, static_cast<uint64>(now), uptime)) {
		return;
	}
	// Avoid even constructing a snapshot on every request while another check is pending.
	// AddTaskIfNoneOfType rechecks under the scheduler lock before taking ownership.
	if (!CThreadScheduler::HasTaskOfType("VerifyLocalData") &&
		CThreadScheduler::AddTaskIfNoneOfType(
			new CVerifyLocalDataTask(this, CVerifyLocalDataTask::Mode::Automatic))) {
		m_autoVerifySchedule.OnQueued(uptime);
	}
}

void CKnownFile::WritePartStatus(CMemFile *file)
{
	WriteCompleteFilePartStatus(*file, m_verifyResult, GetED2KPartCount());
}

void CKnownFile::EndCorruptUploadSessions()
{
	// Collected first: ending a session changes m_ClientUploadList. A session with nothing queued
	// in a corrupt part keeps its slot, so a peer early in its session does not get an eMuleAI
	// "upload faker" strike; it gets the new status at its next reask, or when it requests a
	// corrupt part (AddReqBlock).
	std::vector<CUpDownClient *> affected;
	for (const CClientRef &ref : m_ClientUploadList) {
		if (ref.GetUploadState() == US_UPLOADING &&
			ref.GetClient()->HasQueuedBlockInCorruptPart(this)) {
			affected.push_back(ref.GetClient());
		}
	}
	for (CUpDownClient *client : affected) {
		if (theApp->uploadqueue->RemoveFromUploadQueue(client, "corrupt part")) {
			client->EndUploadSessionWithStatus(this);
		}
	}
}

uint16 CKnownFile::GetTransferringClientCount() const
{
	uint16 count = 0;
	for (const CClientRef &ref : m_ClientUploadList) {
		if (ref.GetUploadState() == US_UPLOADING) {
			++count;
		}
	}
	return count;
}
#endif // ! CLIENT_GUI

#ifdef CLIENT_GUI

CKnownFile::CKnownFile(const CEC_SharedFile_Tag *tag)
: CECID(tag->ID())
, statistic(this)
{
	Init();

	m_abyFileHash = tag->FileHash();
	SetFileSize(tag->SizeFull());
	m_AvailPartFrequency.insert(m_AvailPartFrequency.end(), m_iPartCount, 0);
	m_queuedCount = 0;
	m_uploadDatarateEC = 0;
	m_transferringClientCountEC = 0;
}

CKnownFile::~CKnownFile() {}

void CKnownFile::UpdateAutoUpPriority() {}

#else // ! CLIENT_GUI

CKnownFile::~CKnownFile()
{
	SourceSet::iterator it = m_ClientUploadList.begin();
	for (; it != m_ClientUploadList.end(); ++it) {
		it->ClearUploadFileID();
	}

	delete m_pAICHHashSet;
}

void CKnownFile::SetFilePath(const CPath &filePath)
{
	// Only on a real change: MarkECChanged() below pushes the file into the next INC_UPDATE,
	// and the shared-files walk re-stamps every known file on every reload (issue #1028).
	if (m_filePath == filePath) {
		return;
	}
	m_filePath = filePath;
	// EC exports the path printable for non-partfiles (EC_TAG_KNOWNFILE_FILENAME).
	MarkECChanged();
}

// needed for memfiles. its probably better to switch everything to CFile...
bool CKnownFile::LoadHashsetFromFile(const CFileDataIO *file, bool checkhash)
{
	CMD4Hash checkid = file->ReadHash();

	// Read into a scratch list: a rejected hashset must leave the stored one untouched.
	uint16 parts = file->ReadUInt16();
	ArrayOfCMD4Hash hashlist;
	for (uint16 i = 0; i < parts; ++i) {
		hashlist.push_back(file->ReadHash());
	}

	// SLUGFILLER: SafeHash - always check for valid m_hashlist
	if (!checkhash) {
		m_abyFileHash = checkid;
		if (parts <= 1) { // nothing to check
			m_hashlist = hashlist;
			return true;
		}
	} else {
		if (m_abyFileHash != checkid) {
			return false; // wrong file?
		} else {
			if (parts != GetED2KPartHashCount()) {
				return false;
			}
		}
	}
	// SLUGFILLER: SafeHash

	if (!hashlist.empty()) {
		CreateHashFromHashlist(hashlist, &checkid);
	}

	if (m_abyFileHash == checkid) {
		m_hashlist = hashlist;
		return true;
	} else {
		return false;
	}
}

bool CKnownFile::LoadTagsFromFile(const CFileDataIO *file)
{
	uint32 tagcount = file->ReadUInt32();
	m_taglist.clear();
	m_verifyResult = CVerifyLocalDataResult();
	wxString verifyCorruptMD4, verifyCorruptAICH;
	for (uint32 j = 0; j != tagcount; ++j) {
		CTag newtag(*file, true);
		switch (newtag.GetNameID()) {
		case FT_FILENAME:
			if (GetFileName().IsOk()) {
				// Unlike eMule, we prefer the second filename tag: it holds the
				// 'universal' filename (see CPath::ToUniv).
				CPath path = CPath::FromUniv(newtag.GetStr());

				// May be invalid, if from older versions where
				// unicoded filenames be saved as empty-strings.
				if (path.IsOk()) {
					SetFileName(path);
				}
			} else {
				SetFileName(CPath(newtag.GetStr()));
			}
			break;

		case FT_FILESIZE:
			SetFileSize(newtag.GetInt());
			m_AvailPartFrequency.clear();
			m_AvailPartFrequency.insert(m_AvailPartFrequency.begin(), GetPartCount(), 0);
			break;

		case FT_ATTRANSFERRED:
			statistic.SetAllTimeTransferred(statistic.GetAllTimeTransferred() + newtag.GetInt());
			break;

		case FT_ATTRANSFERREDHI:
			statistic.SetAllTimeTransferred(
				statistic.GetAllTimeTransferred() + (((uint64)newtag.GetInt()) << 32));
			break;

		case FT_ATREQUESTED:
			statistic.SetAllTimeRequests(newtag.GetInt());
			break;

		case FT_ATACCEPTED:
			statistic.SetAllTimeAccepts(newtag.GetInt());
			break;

		case FT_ULPRIORITY:
			m_iUpPriority = newtag.GetInt();
			if (m_iUpPriority == PR_AUTO) {
				m_iUpPriority = PR_HIGH;
				m_bAutoUpPriority = true;
			} else {
				if (m_iUpPriority != PR_VERY_LOW && m_iUpPriority != PR_LOW &&
					m_iUpPriority != PR_NORMAL && m_iUpPriority != PR_HIGH &&
					m_iUpPriority != PR_VERYHIGH && m_iUpPriority != PR_POWERSHARE) {
					m_iUpPriority = PR_NORMAL;
				}

				m_bAutoUpPriority = false;
			}
			break;

		case FT_PERMISSIONS:
		case FT_KADLASTPUBLISHKEY:
		case FT_PARTFILENAME:
			// Old tags, not used anymore. Just purge them.
			break;

		case FT_AICH_HASH: {
			CAICHHash hash;
			bool hashSizeOk = hash.DecodeBase32(newtag.GetStr()) == CAICHHash::GetHashSize();
			wxASSERT(hashSizeOk);
			if (hashSizeOk) {
				m_pAICHHashSet->SetMasterHash(hash, AICH_HASHSETCOMPLETE);
				// EC exports GetAICHMasterHash() as a wxString tag.
				MarkECChanged();
			}
			break;
		}

		case FT_KADLASTPUBLISHSRC:
			SetLastPublishTimeKadSrc(newtag.GetInt(), 0);

			if (GetLastPublishTimeKadSrc() > (uint32)time(NULL) + KADEMLIAREPUBLISHTIMES) {
				// There may be a possibility of an older client that saved a random number
				// here.. This will check for that..
				SetLastPublishTimeKadSrc(0, 0);
			}
			break;

		case FT_KADLASTPUBLISHNOTES:
			SetLastPublishTimeKadNotes(newtag.GetInt());
			break;

		case FT_KADSRCACKTIME:
			// A time ahead of the clock is corrupt; the buddy it named is not saved.
			m_kadSrcAckTime =
				newtag.GetInt() <= static_cast<uint64>(time(nullptr)) ? newtag.GetInt() : 0;
			break;

		case FT_KADSRCACKCOUNT:
			m_kadSrcAckNodes = newtag.GetInt();
			break;

		case FT_LASTSEEN:
			m_lastSeen = newtag.GetInt();
			break;

		case FT_LASTUPLOADED:
			// Live upload-activity timestamp (issue #466). Absent on a
			// known.met that predates the feature -> stays 0 (unknown).
			m_lastUploadDatetime = static_cast<time_t>(newtag.GetInt());
			break;

		case FT_SHAREDSINCE:
			m_dateShared = static_cast<time_t>(newtag.GetInt());
			break;

		case FT_VERIFY_DATE:
			m_verifyResult.date = newtag.GetInt();
			break;

		case FT_VERIFY_CORRUPTMD4:
			verifyCorruptMD4 = newtag.GetStr();
			break;

		case FT_VERIFY_CORRUPTAICH:
			verifyCorruptAICH = newtag.GetStr();
			break;

		default:
			// Store them here and write them back on saving.
			m_taglist.push_back(newtag);
		}
	}

	// Corrupt lists without a date are orphans of a damaged record; drop them. Decoded after
	// the loop, as validating them needs FT_FILESIZE.
	if (m_verifyResult.date) {
		m_verifyResult.DecodeCorrupted(verifyCorruptMD4, verifyCorruptAICH, GetFileSize());
	}

	return true;
}

bool CKnownFile::LoadDateFromFile(const CFileDataIO *file)
{
	m_lastDateChanged = file->ReadUInt32();

	return true;
}

bool CKnownFile::LoadFromFile(const CFileDataIO *file)
{
	// SLUGFILLER: SafeHash - load first, verify later
	bool ret1 = LoadDateFromFile(file);
	bool ret2 = LoadHashsetFromFile(file, false);
	bool ret3 = LoadTagsFromFile(file);
	UpdatePartsInfo();
	// Migration: a known.met written before FT_LASTSEEN leaves m_lastSeen at Init()'s sentinel
	// of 0. Fall back to the file's stored mtime, accurate enough to drive the TTL prune on the
	// first save after upgrade.
	if (m_lastSeen == 0) {
		m_lastSeen = (uint32)m_lastDateChanged;
	}
	// Final hash-count verification, needs to be done after the tags are loaded.
	return ret1 && ret2 && ret3 && GetED2KPartHashCount() == GetHashCount();
	// SLUGFILLER: SafeHash
}

bool CKnownFile::WriteToFile(CFileDataIO *file)
{
	wxCHECK(!IsPartFile(), false);

	// date
	file->WriteUInt32((uint32)m_lastDateChanged);
	// hashset
	file->WriteHash(m_abyFileHash);

	uint16 parts = m_hashlist.size();
	file->WriteUInt16(parts);

	for (int i = 0; i < parts; ++i)
		file->WriteHash(m_hashlist[i]);

	// tags
	const int iFixedTags = 9; // +1 for FT_LASTSEEN
	uint32 tagcount = iFixedTags;
	if (HasProperAICHHashSet()) {
		tagcount++;
	}
	// Float meta tags are not written: every eMule before 0.28a has a bug reading and writing
	// them, and skipping them gives maximum backward compatibility. It costs nothing -- aMule
	// uses no float tags, the only one it may have to handle being the Hybrid's '# Sent', which
	// is useless but can arrive via the servers.
	for (size_t j = 0; j < m_taglist.size(); ++j) {
		if (m_taglist[j].IsInt() || m_taglist[j].IsStr()) {
			++tagcount;
		}
	}

	if (m_lastPublishTimeKadSrc) {
		++tagcount;
	}

	if (m_lastPublishTimeKadNotes) {
		++tagcount;
	}

	if (m_kadSrcAckTime) {
		tagcount += 2;
	}

	// Upload-activity tags (issue #466) -- only persisted once set.
	if (m_lastUploadDatetime) {
		++tagcount;
	}

	if (m_dateShared) {
		++tagcount;
	}

	// Verify Local Data: the date after any completed check, the lists only on damage.
	const wxString &verifyCorruptMD4 = m_verifyResult.EncodedMD4();
	const wxString &verifyCorruptAICH = m_verifyResult.EncodedAICH();
	if (m_verifyResult.date) {
		++tagcount;
		if (!verifyCorruptMD4.IsEmpty()) {
			++tagcount;
		}
		if (!verifyCorruptAICH.IsEmpty()) {
			++tagcount;
		}
	}

	// standard tags

	file->WriteUInt32(tagcount);

	// We still save the unicoded filename, for backwards
	// compatibility with pre-2.2 and other clients.
	CTagString nametag_unicode(FT_FILENAME, GetFileName().GetRaw());
	// We write it with BOM to keep eMule compatibility
	nametag_unicode.WriteTagToFile(file, utf8strOptBOM);

	// The non-unicoded filename is written in a 'universal' format, so files stay identifiable
	// across a system-locale change.
	CTagString nametag(FT_FILENAME, CPath::ToUniv(GetFileName()));
	nametag.WriteTagToFile(file);

	CTagIntSized sizetag(FT_FILESIZE, GetFileSize(), IsLargeFile() ? 64 : 32);
	sizetag.WriteTagToFile(file);

	// statistic
	uint32 tran;
	tran = statistic.GetAllTimeTransferred() & 0xFFFFFFFF;
	CTagInt32 attag1(FT_ATTRANSFERRED, tran);
	attag1.WriteTagToFile(file);

	tran = statistic.GetAllTimeTransferred() >> 32;
	CTagInt32 attag4(FT_ATTRANSFERREDHI, tran);
	attag4.WriteTagToFile(file);

	CTagInt32 attag2(FT_ATREQUESTED, statistic.GetAllTimeRequests());
	attag2.WriteTagToFile(file);

	CTagInt32 attag3(FT_ATACCEPTED, statistic.GetAllTimeAccepts());
	attag3.WriteTagToFile(file);

	// priority N permission
	CTagInt32 priotag(FT_ULPRIORITY, IsAutoUpPriority() ? PR_AUTO : m_iUpPriority);
	priotag.WriteTagToFile(file);

	// Last time this record was matched against a real on-disk file
	// (or freshly hashed). Drives the TTL prune in CKnownFileList.
	CTagInt32 lastseentag(FT_LASTSEEN, m_lastSeen);
	lastseentag.WriteTagToFile(file);

	// AICH Filehash
	if (HasProperAICHHashSet()) {
		CTagString aichtag(FT_AICH_HASH, m_pAICHHashSet->GetMasterHash().GetString());
		aichtag.WriteTagToFile(file);
	}

	// Kad sources
	if (m_lastPublishTimeKadSrc) {
		CTagInt32 kadLastPubSrc(FT_KADLASTPUBLISHSRC, m_lastPublishTimeKadSrc);
		kadLastPubSrc.WriteTagToFile(file);
	}

	// Kad notes
	if (m_lastPublishTimeKadNotes) {
		CTagInt32 kadLastPubNotes(FT_KADLASTPUBLISHNOTES, m_lastPublishTimeKadNotes);
		kadLastPubNotes.WriteTagToFile(file);
	}

	// Kad source acknowledgements
	if (m_kadSrcAckTime) {
		CTagInt32 ackTime(FT_KADSRCACKTIME, m_kadSrcAckTime);
		ackTime.WriteTagToFile(file);
		CTagInt32 ackNodes(FT_KADSRCACKCOUNT, m_kadSrcAckNodes);
		ackNodes.WriteTagToFile(file);
	}

	// Upload activity (issue #466)
	if (m_lastUploadDatetime) {
		CTagInt32 lastUpTag(FT_LASTUPLOADED, (uint32)m_lastUploadDatetime);
		lastUpTag.WriteTagToFile(file);
	}

	if (m_dateShared) {
		CTagInt32 sharedSinceTag(FT_SHAREDSINCE, (uint32)m_dateShared);
		sharedSinceTag.WriteTagToFile(file);
	}

	if (m_verifyResult.date) {
		CTagInt32(FT_VERIFY_DATE, m_verifyResult.date).WriteTagToFile(file);
		if (!verifyCorruptMD4.IsEmpty()) {
			CTagString(FT_VERIFY_CORRUPTMD4, verifyCorruptMD4).WriteTagToFile(file);
		}
		if (!verifyCorruptAICH.IsEmpty()) {
			CTagString(FT_VERIFY_CORRUPTAICH, verifyCorruptAICH).WriteTagToFile(file);
		}
	}

	// other tags
	for (size_t j = 0; j < m_taglist.size(); ++j) {
		if (m_taglist[j].IsInt() || m_taglist[j].IsStr()) {
			m_taglist[j].WriteTagToFile(file);
		}
	}
	return true;
}

void CKnownFile::CreateHashFromHashlist(const ArrayOfCMD4Hash &hashes, CMD4Hash *Output)
{
	wxCHECK_RET(hashes.size(), "No input to hash from in CreateHashFromHashlist");

	std::vector<uint8_t> buffer(hashes.size() * MD4HASH_LENGTH);
	std::vector<uint8_t>::iterator it = buffer.begin();

	for (size_t i = 0; i < hashes.size(); ++i) {
		it = STLCopy_n(hashes[i].GetHash(), MD4HASH_LENGTH, it);
	}

	CreateHashFromInput(&buffer[0], buffer.size(), Output, NULL);
}

void CKnownFile::CreateHashFromFile(
	CFileAutoClose &file, uint64 offset, uint32 Length, CMD4Hash *Output, CAICHHashTree *pShaHashOut)
{
	wxCHECK_RET(Length, "No input to hash from in CreateHashFromFile");

	CFileArea area;
	area.ReadAt(file, offset, Length);

	CreateHashFromInput(area.GetBuffer(), Length, Output, pShaHashOut);
	area.CheckError();
}

void CKnownFile::CreateHashFromInput(
	const uint8_t *input, uint32 Length, CMD4Hash *Output, CAICHHashTree *pShaHashOut)
{
	wxASSERT_MSG(Output || pShaHashOut, "Nothing to do in CreateHashFromInput");
	{
		wxCHECK_RET(input, "No input to hash from in CreateHashFromInput");
	}
	wxASSERT(Length <= PARTSIZE); // We never hash more than one PARTSIZE

	CMemFile data(input, Length);

	uint32 Required = Length;
	uint8 X[64 * 128];

	uint32 posCurrentEMBlock = 0;
	uint32 nIACHPos = 0;
	CScopedPtr<CAICHHashAlgo> pHashAlg(CAICHHashSet::GetNewHashAlgo());

	// This is all AICH.
	while (Required >= 64) {
		uint32 len = Required / 64;
		if (len > sizeof(X) / (64 * sizeof(X[0]))) {
			len = sizeof(X) / (64 * sizeof(X[0]));
		}

		data.Read(&X, len * 64);

		// SHA hash needs 180KB blocks
		if (pShaHashOut) {
			if (nIACHPos + len * 64 >= EMBLOCKSIZE) {
				uint32 nToComplete = EMBLOCKSIZE - nIACHPos;
				pHashAlg->Add(X, nToComplete);
				wxASSERT(nIACHPos + nToComplete == EMBLOCKSIZE);
				pShaHashOut->SetBlockHash(EMBLOCKSIZE, posCurrentEMBlock, pHashAlg.get());
				posCurrentEMBlock += EMBLOCKSIZE;
				pHashAlg->Reset();
				pHashAlg->Add(X + nToComplete, (len * 64) - nToComplete);
				nIACHPos = (len * 64) - nToComplete;
			} else {
				pHashAlg->Add(X, len * 64);
				nIACHPos += len * 64;
			}
		}

		Required -= len * 64;
	}
	// bytes to read
	Required = Length % 64;
	if (Required != 0) {
		data.Read(&X, Required);

		if (pShaHashOut != NULL) {
			if (nIACHPos + Required >= EMBLOCKSIZE) {
				uint32 nToComplete = EMBLOCKSIZE - nIACHPos;
				pHashAlg->Add(X, nToComplete);
				wxASSERT(nIACHPos + nToComplete == EMBLOCKSIZE);
				pShaHashOut->SetBlockHash(EMBLOCKSIZE, posCurrentEMBlock, pHashAlg.get());
				posCurrentEMBlock += EMBLOCKSIZE;
				pHashAlg->Reset();
				pHashAlg->Add(X + nToComplete, Required - nToComplete);
				nIACHPos = Required - nToComplete;
			} else {
				pHashAlg->Add(X, Required);
				nIACHPos += Required;
			}
		}
	}
	if (pShaHashOut != NULL) {
		if (nIACHPos > 0) {
			pShaHashOut->SetBlockHash(nIACHPos, posCurrentEMBlock, pHashAlg.get());
		}
		wxASSERT(posCurrentEMBlock + nIACHPos == Length);
		wxCHECK2(pShaHashOut->ReCalculateHash(pHashAlg.get(), false), );
	}

	if (Output != NULL) {
		CryptoPP::Weak::MD4 md4_hasher;
		md4_hasher.CalculateDigest(Output->GetHash(), input, Length);
	}
}

const CMD4Hash &CKnownFile::GetPartHash(uint16 part) const
{
	wxASSERT(part < m_hashlist.size());

	return m_hashlist[part];
}

CPacket *CKnownFile::CreateSrcInfoPacket(
	const CUpDownClient *forClient, uint8 byRequestedVersion, uint16 nRequestedOptions)
{
	// Kad reviewed

	if (m_ClientUploadList.empty()) {
		return NULL;
	}

	if (((static_cast<CKnownFile *>(forClient->GetRequestFile()) != this) &&
		    (forClient->GetUploadFile() != this)) ||
		forClient->GetUploadFileID() != GetFileHash()) {
		wxString file1 = _("Unknown");
		if (forClient->GetRequestFile() && forClient->GetRequestFile()->GetFileName().IsOk()) {
			file1 = forClient->GetRequestFile()->GetFileName().GetPrintable();
		} else if (forClient->GetUploadFile() && forClient->GetUploadFile()->GetFileName().IsOk()) {
			file1 = forClient->GetUploadFile()->GetFileName().GetPrintable();
		}
		wxString file2 = _("Unknown");
		if (GetFileName().IsOk()) {
			file2 = GetFileName().GetPrintable();
		}
		AddDebugLogLineN(logKnownFiles,
			"File mismatch on source packet (K) Sending: " + file1 + "  From: " + file2);
		return NULL;
	}

	const BitVector &rcvstatus = forClient->GetUpPartStatus();
	bool SupportsUploadChunksState = !rcvstatus.empty();
	// wxASSERT(rcvstatus.size() == GetPartCount()); // Obviously!
	if (SupportsUploadChunksState && rcvstatus.size() != GetPartCount()) {
		// Yuck. Same file but different part count? Seriously fucked up.
		AddDebugLogLineN(logKnownFiles,
			CFormat("Impossible situation: different partcounts for the same known file: %i "
				"(client) and %i (file)") %
				rcvstatus.size() % GetPartCount());
		return NULL;
	}

	CSourceExchangePacket packet(forClient->GetUploadFileID(),
		forClient->SupportsSourceExchange2(),
		forClient->GetSourceExchange1Version(),
		byRequestedVersion,
		nRequestedOptions,
		UsesExtendedSourceExchange(forClient->GetModCapabilities()));
	const bool peerSkipsUnknownTags =
		forClient->GetModCapabilities().SkipsUnknownExtendedSourceExchangeTags();
	const bool peerDeclaresNatT = forClient->GetModCapabilities().DeclaresNatTraversal();
	const ExtSX::SAddressFilter addressFilter = MakeExtendedSourceAddressFilter();
	uint32 cDbgNoSrc = 0;

	SourceSet::iterator it = m_ClientUploadList.begin();
	for (; it != m_ClientUploadList.end(); ++it) {
		const CUpDownClient *cur_src = it->GetClient();

		// Only the extended format describes every route to a LowID; the classic one only a
		// server, for a NAT-T peer. A route no hello has proved may lead to another host: it is
		// not passed on.
		if ((cur_src->HasLowID() && !packet.IsExtended() &&
			    !ExtSX::ShouldOfferClassicLowID(cur_src->GetUserIDHybrid(),
				    packet.GetVersion(),
				    peerDeclaresNatT,
				    cur_src->GetServerIP(),
				    cur_src->GetServerPort())) ||
			cur_src == forClient || cur_src->IsRouteUnproven() ||
			!(cur_src->GetUploadState() == US_UPLOADING ||
				cur_src->GetUploadState() == US_ONUPLOADQUEUE)) {
			continue;
		}

		bool bNeeded = false;

		if (SupportsUploadChunksState) {
			const BitVector &srcstatus = cur_src->GetUpPartStatus();
			if (!srcstatus.empty()) {
				// wxASSERT(srcstatus.size() == GetPartCount()); // Obviously!
				if (srcstatus.size() != GetPartCount()) {
					continue;
				}
				if (cur_src->GetUpPartCount() == forClient->GetUpPartCount()) {
					for (int x = 0; x < GetPartCount(); x++) {
						if (srcstatus.get(x) && !rcvstatus.get(x)) {
							// We know the receiving client needs
							// a chunk from this client.
							bNeeded = true;
							break;
						}
					}
				}
			} else {
				cDbgNoSrc++;
				// This client doesn't support upload chunk status.
				// So just send it and hope for the best.
				bNeeded = true;
			}
		} else {
			// The remote client does not support upload chunk status, so search for
			// sources with at least one complete part. Sorting the sources by available
			// chunks would return more of them, at a noticeable performance cost.
			const BitVector &srcstatus = cur_src->GetUpPartStatus();
			if (!srcstatus.empty()) {
				// wxASSERT(srcstatus.size() == GetPartCount());
				if (srcstatus.size() != GetPartCount()) {
					continue;
				}
				for (int x = 0; x < GetPartCount(); x++) {
					if (srcstatus.get(x)) {
						// this client has at least one chunk
						bNeeded = true;
						break;
					}
				}
			} else {
				// This client doesn't support upload chunk status.
				// So just send it and hope for the best.
				bNeeded = true;
			}
		}

		if (bNeeded && packet.IsExtended()) {
			const ExtSX::SRecord record =
				cur_src->GetExtendedSourceRecord(addressFilter, peerDeclaresNatT);
			if (!ExtSX::ShouldOfferRecord(record, peerSkipsUnknownTags, peerDeclaresNatT)) {
				continue;
			}
			packet.AddExtendedSource(record, peerSkipsUnknownTags);
			if (packet.IsFull()) {
				break;
			}
		} else if (bNeeded) {
			uint32 dwID;
			if (packet.GetVersion() >= 3) {
				dwID = cur_src->GetUserIDHybrid();
			} else {
				dwID = cur_src->GetIP();
			}
			packet.AddSource(dwID,
				cur_src->GetUserPort(),
				cur_src->GetServerIP(),
				cur_src->GetServerPort(),
				cur_src->GetUserHash(),
				cur_src->GetSourceExchangeOptions(peerDeclaresNatT));

			if (packet.IsFull()) {
				break;
			}
		}
	}

	theStats::AddSourceAnswer(packet.Count(), packet.IsExtended(), packet.RoutedLowIDs());
	return packet.CreatePacket();
}

void CKnownFile::CreateOfferedFilePacket(CMemFile *files, CServer *pServer, CUpDownClient *pClient) const
{

	// Used both to offer files to the local server and to send shared files to another client.
	// In each case we send our IP+Port only if we have a HighID.

	wxCHECK_RET(!(pClient && pServer), "pClient and pServer cannot both be non-null");

	// Serialization does not imply publication: the server socket can reject the packet.
	// CSharedFileList::SendListToServer marks only records accepted by that connection.
	// Peer browse responses must also leave the server publication flag unchanged (#898).
	files->WriteHash(GetFileHash());

	uint32 nClientID = 0;
	uint16 nClientPort = 0;

	if (pServer) {
		if (pServer->GetTCPFlags() & SRV_TCPFLG_COMPRESSION) {
#define FILE_COMPLETE_ID 0xfbfbfbfb
#define FILE_COMPLETE_PORT 0xfbfb
#define FILE_INCOMPLETE_ID 0xfcfcfcfc
#define FILE_INCOMPLETE_PORT 0xfcfc
			// complete   file: ip 251.251.251 (0xfbfbfbfb) port 0xfbfb
			// incomplete file: op 252.252.252 (0xfcfcfcfc) port 0xfcfc
			// A file with parts a check found corrupt is offered as incomplete: peers are told
			// we lack those parts (WritePartStatus), so the server should not count us complete.
			if (GetStatus() == PS_COMPLETE && !m_verifyResult.IsCorrupt()) {
				nClientID = FILE_COMPLETE_ID;
				nClientPort = FILE_COMPLETE_PORT;
			} else {
				nClientID = FILE_INCOMPLETE_ID;
				nClientPort = FILE_INCOMPLETE_PORT;
			}
		} else {
			if (theApp->IsConnectedED2K() && !::IsLowID(theApp->GetED2KID())) {
				nClientID = theApp->GetID();
				nClientPort = thePrefs::GetPort();
			}
		}
	} else {
		// Do not merge this with the above case - this one
		// also checks Kad status.
		if (theApp->IsConnected() && !theApp->IsFirewalled()) {
			nClientID = theApp->GetID();
			nClientPort = thePrefs::GetPort();
		}
	}

	files->WriteUInt32(nClientID);
	files->WriteUInt16(nClientPort);

	TagPtrList tags;

	// The printable filename is used because it's destined for another user.
	tags.push_back(new CTagString(FT_FILENAME, GetFileName().GetPrintable()));

	if (!IsLargeFile()) {
		tags.push_back(new CTagInt32(FT_FILESIZE, GetFileSize()));
	} else {
		// Large file
		// we send 2*32 bit tags to servers, but a real 64 bit tag to other clients.
		if (pServer) {
			if (!pServer->SupportsLargeFilesTCP()) {
				wxFAIL;
				tags.push_back(new CTagInt32(FT_FILESIZE, 0));
			} else {
				tags.push_back(new CTagInt32(FT_FILESIZE, (uint32)GetFileSize()));
				tags.push_back(new CTagInt32(FT_FILESIZE_HI, (uint32)(GetFileSize() >> 32)));
			}
		} else {
			if (!pClient->SupportsLargeFiles()) {
				wxFAIL;
				tags.push_back(new CTagInt32(FT_FILESIZE, 0));
			} else {
				tags.push_back(new CTagInt64(FT_FILESIZE, GetFileSize()));
			}
		}
	}

	if (GetFileRating()) {
		uint32 ratingValue = GetFileRating();
		if (pClient) {
			// Servers relay the rating in a packed format (low byte = rating * 51). When we
			// build a source-exchange packet for another client we must use that same format,
			// otherwise remote clients decode it as 0. Servers themselves want the raw 0-5.
			ratingValue *= (255 / 5);
		}
		tags.push_back(new CTagVarInt(FT_FILERATING, ratingValue, 32));
	}

	// NOTE: Archives and disc images are published+searched with file type "Pro"
	bool bAddedFileType = false;
	if (pServer && (pServer->GetTCPFlags() & SRV_TCPFLG_TYPETAGINTEGER)) {
		// Send integer file type tags to newer servers
		EED2KFileType eFileType = GetED2KFileTypeSearchID(GetED2KFileTypeID(GetFileName()));
		if (eFileType >= ED2KFT_AUDIO && eFileType <= ED2KFT_CDIMAGE) {
			tags.push_back(new CTagInt32(FT_FILETYPE, eFileType));
			bAddedFileType = true;
		}
	}
	if (!bAddedFileType) {
		// String file type tags go to newer servers (in case no integer type exists for the
		// file type, e.g. emulecollection), older servers, and all clients.
		wxString strED2KFileType(GetED2KFileTypeSearchTerm(GetED2KFileTypeID(GetFileName())));
		if (!strED2KFileType.IsEmpty()) {
			tags.push_back(new CTagString(FT_FILETYPE, strED2KFileType));
		}
	}

	// Media metadata (populated by MediaProbe at share-add time). Each tag is emitted only when
	// nonzero / non-empty: older ed2k clients and servers ignore unknown tag IDs but should
	// never be asked to parse a 0-valued FT_MEDIA_LENGTH. Fixed 32-bit encoding, as for every
	// other client-bound tag here.
	if (uint32 len = GetIntTagValue(FT_MEDIA_LENGTH)) {
		tags.push_back(new CTagVarInt(FT_MEDIA_LENGTH, len, 32));
	}
	if (uint32 br = GetIntTagValue(FT_MEDIA_BITRATE)) {
		tags.push_back(new CTagVarInt(FT_MEDIA_BITRATE, br, 32));
	}
	// Artist / album / title alongside the other three: this was the only publisher still
	// sending three of the six, so a peer searching by artist could match a Kad-published copy
	// of a file and not the ed2k-published one.
	static const uint8 kMediaStrTags[] = {
		FT_MEDIA_CODEC, FT_MEDIA_ARTIST, FT_MEDIA_ALBUM, FT_MEDIA_TITLE
	};
	for (const uint8 id : kMediaStrTags) {
		const wxString &value = GetStrTagValue(id);
		if (!value.IsEmpty()) {
			tags.push_back(new CTagString(id, value));
		}
	}

	EUtf8Str eStrEncode;

	bool unicode_support =
		// eservers that support UNICODE.
		(pServer && (pServer->GetUnicodeSupport())) ||
		// clients that support unicode
		(pClient && pClient->GetUnicodeSupport());
	eStrEncode = unicode_support ? utf8strRaw : utf8strNone;

	files->WriteUInt32(tags.size());

	// Sadly, eMule doesn't use a MISCOPTIONS flag on hello packet for this, so we
	// have to identify the support for new tags by version.
	bool new_ed2k =
		// eMule client > 0.42f
		(pClient && pClient->IsEmuleClient() &&
			pClient->GetVersion() >= MAKE_CLIENT_VERSION(0, 42, 7)) ||
		// aMule >= 2.0.0rc8. Sadly, there's no way to check the rcN number, so I checked
		// the rc8 changelog. On rc8 OSInfo was introduced, so...
		(pClient && pClient->GetClientSoft() == SO_AMULE && !pClient->GetClientOSInfo().IsEmpty()) ||
		// eservers use a flag for this, at least.
		(pServer && (pServer->GetTCPFlags() & SRV_TCPFLG_NEWTAGS));

	for (TagPtrList::iterator it = tags.begin(); it != tags.end(); ++it) {
		CTag *pTag = *it;
		if (new_ed2k) {
			pTag->WriteNewEd2kTag(files, eStrEncode);
		} else {
			pTag->WriteTagToFile(files, eStrEncode);
		}
		delete pTag;
	}
}

// Updates priority of file if autopriority is activated
void CKnownFile::UpdateAutoUpPriority()
{
	if (IsAutoUpPriority()) {
		uint32 queued = GetQueuedCount();
		uint8 priority = PR_NORMAL;

		if (queued > 20) {
			priority = PR_LOW;
		} else if (queued > 1) {
			priority = PR_NORMAL;
		} else {
			priority = PR_HIGH;
		}

		if (GetUpPriority() != priority) {
			SetUpPriority(priority, false);
			Notify_SharedFilesUpdateItem(this);
		}
	}
}

void CKnownFile::SetFileCommentRating(const wxString &strNewComment, int8 iNewRating)
{
	if (m_strComment != strNewComment || m_iRating != iNewRating) {
		SetLastPublishTimeKadNotes(0);
		if (IsPartFile()) {
			static_cast<CPartFile *>(this)->MarkMetDirty();
		}
		wxString strCfgPath = "/" + m_abyFileHash.Encode() + "/";

		wxConfigBase *cfg = wxConfigBase::Get();
		if (strNewComment.IsEmpty() && iNewRating == 0) {
			cfg->DeleteGroup(strCfgPath);
		} else {
			cfg->Write(strCfgPath + "Comment", strNewComment);
			cfg->Write(strCfgPath + "Rate", (int)iNewRating);
		}

		m_strComment = strNewComment;
		m_iRating = iNewRating;

		SourceSet::iterator it = m_ClientUploadList.begin();
		for (; it != m_ClientUploadList.end(); ++it) {
			it->SetCommentDirty();
		}
		// EC exports both comment and rating.
		MarkECChanged();
	}
}

void CKnownFile::SetUpPriority(uint8 iNewUpPriority, bool m_bsave)
{
	if (m_iUpPriority != iNewUpPriority && IsPartFile()) {
		static_cast<CPartFile *>(this)->MarkMetDirty();
	}
	if (m_iUpPriority != iNewUpPriority) {
		MarkECChanged();
	}
	m_iUpPriority = iNewUpPriority;
	if (IsPartFile() && m_bsave) {
		static_cast<CPartFile *>(this)->SavePartFile();
	}
}

void CKnownFile::SetAutoUpPriority(bool flag)
{
	if (m_bAutoUpPriority != flag && IsPartFile()) {
		static_cast<CPartFile *>(this)->MarkMetDirty();
	}
	if (m_bAutoUpPriority != flag) {
		// EC exports prio with the auto flag folded in (+10 offset for auto).
		MarkECChanged();
	}
	m_bAutoUpPriority = flag;
}

void CKnownFile::SetPublishedED2K(bool val)
{
	if (m_PublishedED2K == val) {
		// No-op state changes are a hot path during ClearED2KPublishInfo, which writes
		// false to every shared file regardless of current state. The GUI cascade is O(N)
		// per call (FindItem in CSharedFilesCtrl::UpdateItem), so an unconditional notify
		// here was O(N^2) on a single-threaded main loop. See #302.
		return;
	}
	m_PublishedED2K = val;
	Notify_SharedFilesUpdateItem(this);
}

bool CKnownFile::PublishNotes()
{
	if (m_lastPublishTimeKadNotes > (uint32)time(NULL)) {
		return false;
	}

	if (!GetFileComment().IsEmpty()) {
		m_lastPublishTimeKadNotes = (uint32)time(NULL) + KADEMLIAREPUBLISHTIMEN;
		return true;
	}

	if (GetFileRating() != 0) {
		m_lastPublishTimeKadNotes = (uint32)time(NULL) + KADEMLIAREPUBLISHTIMEN;
		return true;
	}

	return false;
}

bool CAbstractFile::RequestKadNoteSearch()
{
#ifndef CLIENT_GUI
	// Kad must be up; the notes lookup runs against the DHT.
	if (!Kademlia::CKademlia::IsRunning() || !Kademlia::CKademlia::IsConnected()) {
		AddLogLineN(CFormat(_("Kad note search for '%s' not started: Kad is not connected")) %
			    GetFileName());
		return false;
	}

	// One in-flight lookup per file at a time.
	if (IsKadCommentSearchRunning()) {
		AddLogLineN(
			CFormat(_("Kad note search for '%s' not started: a note lookup is already running "
				  "for this file")) %
			GetFileName());
		return false;
	}

	// The NOTES request builder reads the file size from the local shared list, download queue
	// or current search results (mirroring eMule); a file in none of those cannot be looked up,
	// so do not spawn a search that would immediately self-terminate.
	if (!theApp->sharedfiles->GetFileByID(GetFileHash()) &&
		!theApp->downloadqueue->GetFileByID(GetFileHash()) &&
		!theApp->searchlist->GetSearchFileByID(GetFileHash())) {
		AddLogLineN(CFormat(_("Kad note search for '%s' not started: file is not in the shared list, "
				      "download queue or search results")) %
			    GetFileName());
		return false;
	}

	Kademlia::CUInt128 kadFileID;
	kadFileID.SetValueBE(GetFileHash().GetHash());
	// A Kad search is keyed by its target hash, and a downloading file already runs a source
	// search on that hash (CSearch::FILE), so a notes lookup cannot start until it ends (<=45
	// s). This is the common transient failure; tell the user to retry rather than fail
	// opaquely.
	if (Kademlia::CSearchManager::AlreadySearchingFor(kadFileID)) {
		AddLogLineN(
			CFormat(_("Kad note search for '%s' not started: another Kad search (e.g. a source "
				  "search) is already using this file's hash - try again shortly")) %
			GetFileName());
		return false;
	}

	// Incoming notes are merged by CAbstractFile::AddNote, which dedups by source
	// IP / ID, so refreshing does not accumulate duplicates.
	if (!Kademlia::CSearchManager::PrepareLookup(Kademlia::CSearch::NOTES, true, kadFileID)) {
		AddLogLineN(CFormat(_("Kad note search for '%s' not started: PrepareLookup failed")) %
			    GetFileName());
		return false;
	}

	SetKadCommentSearchRunning(true);
	// For a shared/download file, bump its EC generation so the next incremental update re-
	// serializes it with the running flag set: that is how amulegui and amuleapi observe the
	// lookup starting (the cleared flag is emitted the same way in ~CSearch). A search result
	// carries no EC generation; its flag rides the periodic search-results poll instead.
	CKnownFile *knownFile = theApp->sharedfiles->GetFileByID(GetFileHash());
	if (!knownFile) {
		knownFile = theApp->downloadqueue->GetFileByID(GetFileHash());
	}
	if (knownFile) {
		knownFile->MarkECChanged();
	}
	return true;
#else
	// amulegui has no local Kad; the GUI triggers the lookup over EC instead.
	return false;
#endif
}

bool CKnownFile::IsKadSourcePublishDue(
	EKadSourcePublish mode, uint32 buddyIP, uint16 buddyPort, uint32 now) const
{
	if (mode == EKadSourcePublish::None) {
		return false;
	}
	// Only a buddy route is tracked, so gaining or losing a buddy republishes at once.
	if (!Kademlia::CanPublishSource(mode == EKadSourcePublish::Buddy,
		    buddyIP,
		    m_lastBuddyIP,
		    m_lastPublishTimeKadSrc,
		    now,
		    buddyPort,
		    m_lastBuddyPort)) {
		return false;
	}
	// Without a buddy, type 7 only fills: a record with the pointer route still leads to us.
	return mode != EKadSourcePublish::PointerOnly ||
	       IsKadSourceFillDue(m_kadSrcAckTime, m_kadSrcAckMarked, now, KADEMLIAREPUBLISHTIMES);
}

bool CKnownFile::IsKadSourceReachableByPointer(bool pointerLive, uint32 now) const
{
	return KadSourceReachableByPointer(
		pointerLive, m_kadSrcAckTime, m_kadSrcAckMarked, now, KADEMLIAREPUBLISHTIMES);
}

bool CKnownFile::PublishSrc(bool pointerLive, uint64 unreachedDue)
{
	const CSharedFileList::SKadSourceRoute route = CSharedFileList::CurrentKadSourceRoute();
	const uint32 now = static_cast<uint32>(time(nullptr));
	if (!IsKadSourcePublishDue(route.mode, route.buddyIP, route.buddyPort, now)) {
		return false;
	}
	// Files whose entries lead nowhere go first (#2513).
	if (DefersKadSourcePublish(IsKadSourceReachableByPointer(pointerLive, now), unreachedDue)) {
		return false;
	}

	SetLastPublishTimeKadSrc(now + KADEMLIAREPUBLISHTIMES, route.buddyIP, route.buddyPort);
	return true;
}

void CKnownFile::UpdatePartsInfo()
{
	// Cache part count
	uint16 partcount = GetPartCount();
	bool flag = (time(NULL) - m_nCompleteSourcesTime > 0);

	// One transition must not wait out the throttle: the upload list going empty. Every caller
	// here is driven by a peer event and there is no periodic sweep, so if the last requesting
	// peer leaves inside the 60 s window the throttled call is the final one this file will
	// ever get, and the count would keep its last value for the life of the process. That is
	// the staleness this whole path is about, so the answer that is both certain and free -- no
	// peers, no complete sources -- is not worth deferring.
	//
	// Guarded on the values actually being non-zero, so a file already settled at 0 does not
	// re-enter the recompute on every later call. All three exported fields are asked, not just
	// the scalar: Hi is a percentile of the peers' self-reported counts, floored at the scalar
	// but never tied to it, so it can still be non-zero once the scalar has reached 0 -- and Hi
	// is what the desktop column and the Web UI detail panel render (issue #1065). See
	// CompleteSourcesNeedRecompute().
	if (!flag && CompleteSourcesNeedRecompute(m_ClientUploadList.empty(),
			     m_nCompleteSourcesCount,
			     m_nCompleteSourcesCountLo,
			     m_nCompleteSourcesCountHi)) {
		flag = true;
	}

	// Ensure the frequency-list is ready
	if (m_AvailPartFrequency.size() != GetPartCount()) {
		m_AvailPartFrequency.clear();
		m_AvailPartFrequency.insert(m_AvailPartFrequency.begin(), GetPartCount(), 0);
	}

	if (flag) {
		ArrayOfUInts16 count;
		count.reserve(m_ClientUploadList.size());

		SourceSet::iterator it = m_ClientUploadList.begin();
		for (; it != m_ClientUploadList.end(); ++it) {
			CUpDownClient *client = it->GetClient();
			if (!client->GetUpPartStatus().empty() && client->GetUpPartCount() == partcount) {
				count.push_back(client->GetUpCompleteSourcesCount());
			}
		}

		m_nCompleteSourcesCount = m_nCompleteSourcesCountLo = m_nCompleteSourcesCountHi = 0;

		if (partcount > 0) {
			m_nCompleteSourcesCount = m_AvailPartFrequency[0];
		}
		for (uint16 i = 1; i < partcount; ++i) {
			if (m_nCompleteSourcesCount > m_AvailPartFrequency[i]) {
				m_nCompleteSourcesCount = m_AvailPartFrequency[i];
			}
		}
		count.push_back(m_nCompleteSourcesCount);

		int32 n = count.size();
		if (n > 0) {
			std::sort(count.begin(), count.end(), std::less<uint16>());

			// calculate range
			int i = n >> 1;       // (n / 2)
			int j = (n * 3) >> 2; // (n * 3) / 4
			int k = (n * 7) >> 3; // (n * 7) / 8

			// For complete files, trust the people your uploading to more...

			// Low and normal guesses: use what we see when it exceeds them; when we see
			// fewer than the low guess, credit the network with 100% and what we see
			// with 0%, keeping the result above normal. The high guess always credits
			// the network with 100%.
			if (n < 20) {
				if (count[i] < m_nCompleteSourcesCount) {
					m_nCompleteSourcesCountLo = m_nCompleteSourcesCount;
				} else {
					m_nCompleteSourcesCountLo = count[i];
				}
				m_nCompleteSourcesCount = m_nCompleteSourcesCountLo;
				m_nCompleteSourcesCountHi = count[j];
				if (m_nCompleteSourcesCountHi < m_nCompleteSourcesCount) {
					m_nCompleteSourcesCountHi = m_nCompleteSourcesCount;
				}
			} else {
				// Many sources. Low guess: use what we see. Normal and high
				// guesses: credit the network with 100% and what we see with 0%,
				// keeping each above the previous tier.

				m_nCompleteSourcesCountLo = m_nCompleteSourcesCount;
				m_nCompleteSourcesCount = count[j];
				if (m_nCompleteSourcesCount < m_nCompleteSourcesCountLo) {
					m_nCompleteSourcesCount = m_nCompleteSourcesCountLo;
				}
				m_nCompleteSourcesCountHi = count[k];
				if (m_nCompleteSourcesCountHi < m_nCompleteSourcesCount) {
					m_nCompleteSourcesCountHi = m_nCompleteSourcesCount;
				}
			}
		}
		m_nCompleteSourcesTime = time(NULL) + (60);
		// EC exports the three CompleteSourcesCount{,Lo,Hi} fields; they
		// were just recomputed above.
		MarkECChanged();
	}

	Notify_SharedFilesUpdateItem(this);
}

void CKnownFile::UpdateUpPartsFrequency(CUpDownClient *client, bool increment)
{
	if (m_AvailPartFrequency.size() != GetPartCount()) {
		m_AvailPartFrequency.clear();
		m_AvailPartFrequency.insert(m_AvailPartFrequency.begin(), GetPartCount(), 0);
		if (!increment) {
			return;
		}
	}

	const BitVector &freq = client->GetUpPartStatus();
	unsigned int size = freq.size();
	if (size != m_AvailPartFrequency.size()) {
		return;
	}

	if (increment) {
		for (unsigned int i = 0; i < size; ++i) {
			if (freq.get(i)) {
				m_AvailPartFrequency[i]++;
			}
		}
	} else {
		for (unsigned int i = 0; i < size; ++i) {
			if (freq.get(i)) {
				m_AvailPartFrequency[i]--;
			}
		}
	}
}

void CKnownFile::ClearPriority()
{
	if (!m_bAutoUpPriority)
		return;
	m_iUpPriority = (m_bAutoUpPriority) ? PR_HIGH : PR_NORMAL;
	UpdateAutoUpPriority();
}

static void GuessAndRemoveExt(CPath &name)
{
	wxString ext = name.GetExt();

	// Remove common two-part extensions, such as "tar.gz"
	if (ext == "gz" || ext == "bz2") {
		name = name.RemoveExt();
		if (name.GetExt() == "tar") {
			name = name.RemoveExt();
		}
		// might be an extension if length == 3
		// and also remove some common non-three-character extensions
	} else if (ext.Length() == 3 || ext == "7z" || ext == "rm" || ext == "jpeg" || ext == "mpeg") {
		name = name.RemoveExt();
	}
}

void CKnownFile::SetFileName(const CPath &filename)
{
	CAbstractFile::SetFileName(filename);
	// Invalidate the cached EC ed2k link; SetFileName is the only event that affects the link
	// body in normal operation. Lazy-rebuilt on the next GetCachedED2kLinkBase() call.
	m_cachedED2kLinkBase.clear();
	// EC exports the filename printable (EC_TAG_PARTFILE_NAME) and the
	// ed2k:// link, which is filename-derived.
	MarkECChanged();
	wordlist.clear();
	// Don't publish extension. That'd kill the node indexing e.g. "avi".
	CPath tmpName = GetFileName();
	GuessAndRemoveExt(tmpName);
	Kademlia::CSearchManager::GetWords(tmpName.GetPrintable(), &wordlist);
}

const wxString &CKnownFile::GetCachedED2kLinkBase() const
{
	if (m_cachedED2kLinkBase.IsEmpty()) {
		// CreateED2kLink with add_source=false produces just the base ed2k:// URI. The
		// expensive work (filename Cleanup, several CFormat substitutions) lives entirely
		// in this build and is what we amortise across every EC GET_SHARED_FILES /
		// GET_UPDATE response touching this file.
		m_cachedED2kLinkBase = theApp->CreateED2kLink(this, false /*add_source*/);
	}
	return m_cachedED2kLinkBase;
}

wxString CKnownFile::GetED2kLinkForEC(bool add_source) const
{
	const wxString &base = GetCachedED2kLinkBase();
	if (!add_source) {
		return base;
	}
	// Append the |sources,IP:port|/ suffix. Not cached: IP, port and connection state change
	// independently of the file, and the invalidation surface is not worth it for one short
	// CFormat. Mirrors the suffix branch of CamuleAppCommon::CreateED2kLink.
	if (!theApp->IsConnected() || theApp->IsFirewalled()) {
		// CreateED2kLink would log a warning here ("can't add yourself as a source ...
		// while having a lowid"); the EC path stays quiet -- the caller already gated
		// add_source on IsConnectedED2K && !IsLowID, so reaching here means the state
		// shifted since. Return the base.
		return base;
	}
	uint32 clientID = theApp->GetID();
	return base + CFormat("|sources,%u.%u.%u.%u:%u|/") % (clientID & 0xff) % ((clientID >> 8) & 0xff) %
			      ((clientID >> 16) & 0xff) % ((clientID >> 24) & 0xff) % thePrefs::GetPort();
}

#endif // CLIENT_GUI

// For File Comment //
void CKnownFile::LoadComment() const
{
#ifndef CLIENT_GUI
	wxString strCfgPath = "/" + m_abyFileHash.Encode() + "/";

	wxConfigBase *cfg = wxConfigBase::Get();

	m_strComment = cfg->Read(strCfgPath + "Comment", "");
	m_iRating = cfg->Read(strCfgPath + "Rate", 0l);
#endif

	m_bCommentLoaded = true;
}

wxString CKnownFile::GetAICHMasterHash() const
{
#ifdef CLIENT_GUI
	return m_AICHMasterHash;
#else
	if (HasProperAICHHashSet()) {
		return m_pAICHHashSet->GetMasterHash().GetString();
	}

	return "";
#endif
}

bool CKnownFile::HasProperAICHHashSet() const
{
#ifdef CLIENT_GUI
	return m_AICHMasterHash.Length() != 0;
#else
	return m_pAICHHashSet->HasValidMasterHash() && (m_pAICHHashSet->GetStatus() == AICH_HASHSETCOMPLETE ||
							       m_pAICHHashSet->GetStatus() == AICH_VERIFIED);
#endif
}

void CKnownFile::SetHashingProgress(uint16 val) const
{
	if (m_hashingProgress != val) {
		m_hashingProgress = val;
		const_cast<CKnownFile *>(this)->MarkECChanged();
	}
	Notify_SharedFilesUpdateItem(const_cast<CKnownFile *>(this));
}

wxString CKnownFile::GetFeedback() const
{
	return wxString(_("File name")) + ": " + GetFileName().GetPrintable() + "\n" + _("File size") + ": " +
	       CastItoXBytes(GetFileSize()) + "\n" + _("Share ratio") +
	       wxString(CFormat(": %.2f%%\n") %
			(((double)statistic.GetAllTimeTransferred() / (double)GetFileSize()) * 100.0)) +
	       _("Uploaded") + ": " + CastItoXBytes(statistic.GetTransferred()) + " (" +
	       CastItoXBytes(statistic.GetAllTimeTransferred()) + ")\n" + _("Requested") +
	       wxString(CFormat(": %u (%u)\n") % statistic.GetRequests() % statistic.GetAllTimeRequests()) +
	       _("Accepted") +
	       wxString(CFormat(": %u (%u)\n") % statistic.GetAccepts() % statistic.GetAllTimeAccepts()) +
	       _("On Queue") + wxString(CFormat(": %u\n") % GetQueuedCount()) + _("Complete sources") +
	       wxString(CFormat(": %u\n") % m_nCompleteSourcesCount);
}

// File_checked_for_headers
