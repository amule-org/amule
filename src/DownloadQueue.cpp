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

#include "DownloadQueue.h" // Interface declarations
#include "DiskSpaceResumeBudget.h"
#include "KadPointerPolicy.h" // Needed for KAD_POINTER_VERSION
#include "DirectNatTPolicy.h" // Needed for KeepsType6WhileFirewalled

#include <protocol/Protocols.h>
#include <algorithm> // Needed for std::find
#include <protocol/kad/Constants.h>
#include <common/Macros.h>
#include <common/MenuIDs.h>
#include <common/Constants.h>

#include <wx/utils.h>

#include "Server.h"          // Needed for CServer
#include "Packet.h"          // Needed for CPacket
#include "MemFile.h"         // Needed for CMemFile
#include "ClientList.h"      // Needed for CClientList
#include "ClientUDPSocket.h" // Needed for ServedNatTTransports
#include "updownclient.h"    // Needed for CUpDownClient
#include "ServerList.h"      // Needed for CServerList
#include "ServerConnect.h"   // Needed for CServerConnect
#include "ED2KLink.h"        // Needed for CED2KFileLink
#include "SearchList.h"      // Needed for CSearchFile
#include "SharedFileList.h"  // Needed for CSharedFileList
#include "PartFile.h"        // Needed for CPartFile
#include "Preferences.h"     // Needed for thePrefs
#include "amule.h"           // Needed for theApp
#include "AsyncDNS.h"        // Needed for CAsyncDNS
#include "DownloadBandwidthThrottler.h"
#include "Statistics.h"      // Needed for theStats
#include "FreeSpaceThread.h" // Needed for CFreeSpaceThread
#include "Logger.h"
#include <common/Format.h> // Needed for CFormat
#include "IPFilter.h"
#include <common/FileFunctions.h> // Needed for CDirIterator
#include "GuiEvents.h"            // Needed for Notify_*
#include "UserEvents.h"
#include "MagnetURI.h"        // Needed for CMagnetED2KConverter
#include "ScopedPtr.h"        // Needed for CScopedPtr
#include "PlatformSpecific.h" // Needed for CanFSHandleLargeFiles

#ifdef ENABLE_IPV6
#include "AddressFamilyPolicy.h"    // Needed for AddressFamilyPolicy::Permits
#include "AdvertisedIPv6.h"         // Needed for SelectedLocalIPv6
#include "KadSourceAddressPolicy.h" // Needed for ShouldContactKadSourceOverIPv6
#endif
#include "kademlia/kademlia/Kademlia.h"

// Max file IDs per UDP packet: 576 - 30 bytes of header (28 UDP, 2 "E3 9A" edonkey proto) = 546,
// and 546 / 16 = 34.

#define MAX_FILES_PER_UDP_PACKET 31 // 2+16*31 = 498 ... is still less than 512 bytes!!

CDownloadQueue::CDownloadQueue()
// Needs to be recursive that that is can own an observer assigned to itself
: m_mutex(wxMUTEX_RECURSIVE)
{
	m_datarate = 0;
	m_lastsorttime = 0;
	m_lastudpstattime = 0;
	m_udcounter = 0;
	m_nLastED2KLinkCheck = 0;
	m_lastDiskCheck = 0;

	// Static thresholds until dynamic kicks in.
	m_rareFileThreshold = RARE_FILE;
	m_commonFileThreshold = 100;

	SetLastKademliaFileRequest();
}

CDownloadQueue::~CDownloadQueue()
{
	if (!m_filelist.empty()) {
		for (FileQueue::size_type i = 0; i < m_filelist.size(); i++) {
			AddLogLineNS(CFormat(_("Saving PartFile %u of %u")) % (i + 1) % m_filelist.size());
			delete m_filelist[i];
		}
		AddLogLineNS(_("All PartFiles Saved."));
	}
}

void CDownloadQueue::LoadMetFiles(const CPath &path, const LoadProgressCb &progressCb)
{
	AddLogLineNS(CFormat(_("Loading temp files from %s.")) % path.GetPrintable());

	std::vector<CPath> files;

	CDirIterator TempDir(path);
	CPath fileName = TempDir.GetFirstFile(CDirIterator::File, "*.part.met");
	while (fileName.IsOk()) {
		files.push_back(path.JoinPaths(fileName));

		fileName = TempDir.GetNextFile();
	}

	// Loading in order makes it easier to figure which
	// file is broken in case of crashes, or the like.
	std::sort(files.begin(), files.end());

	for (size_t i = 0; i < files.size(); i++) {
		AddLogLineNS(CFormat(_("Loading PartFile %u of %u")) % (i + 1) % files.size());
		if (progressCb) {
			progressCb(i + 1, files.size());
		}
		fileName = files[i].GetFullName();
		CPartFile *toadd = new CPartFile();
		bool result = toadd->LoadPartFile(path, fileName) != 0;
		if (!result) {
			result = toadd->LoadPartFile(path, fileName, true) != 0;
		}
		if (result && !IsFileExisting(toadd->GetFileHash())) {
			{
				wxMutexLocker lock(m_mutex);
				m_filelist.push_back(toadd);
				m_listGeneration.fetch_add(1, std::memory_order_relaxed);
			}
			NotifyObservers(EventType(EventType::INSERTED, toadd));
			Notify_DownloadCtrlAddFile(toadd);
		} else {
			if (result) {
				AddLogWarningCS(CFormat("WARNING: Duplicate partfile with hash '%s' found, "
							"skipping: %s") %
						toadd->GetFileHash().Encode() % fileName);
			} else {
				// If result is false, then reading of both the primary and the backup .met
				// failed
				AddLogLineN(_("ERROR: Failed to load backup file. Search "
					      "https://github.com/amule-org/amule/discussions for .part.met "
					      "recovery solutions."));
				AddLogErrorCS(CFormat("ERROR: Failed to load PartFile '%s'") % fileName);
			}

			delete toadd;
		}
	}
	AddLogLineNS(_("All PartFiles Loaded."));

	if (GetFileCount() == 0) {
		AddLogLineN(_("No part files found"));
	} else {
		AddLogLineN(CFormat(wxPLURAL("Found %u part file", "Found %u part files", GetFileCount())) %
			    GetFileCount());

		DoSortByPriority();
		CheckDiskspace(path, true);
		Notify_ShowUpdateCatTabTitles();
	}
}

std::vector<CPath> CDownloadQueue::GetPartFileDirs() const
{
	wxMutexLocker lock(m_mutex);
	std::vector<CPath> dirs;
	// Compared as spelled, as CFreeSpaceSamples keys them: CPath's == normalizes, and on
	// Windows that queries the filesystem.
	for (const CPartFile *file : m_filelist) {
		const wxString &raw = file->GetFilePath().GetRaw();
		if (std::none_of(
			    dirs.begin(), dirs.end(), [&raw](const CPath &d) { return d.GetRaw() == raw; })) {
			dirs.push_back(file->GetFilePath());
		}
	}
	return dirs;
}

uint16 CDownloadQueue::GetFileCount() const
{
	wxMutexLocker lock(m_mutex);

	return m_filelist.size();
}

void CDownloadQueue::CopyFileList(std::vector<CPartFile *> &out_list, bool includeCompleted) const
{
	wxMutexLocker lock(m_mutex);
	uint32 reserve = m_filelist.size();
	if (includeCompleted) {
		reserve += m_completedDownloads.size();
	}
	out_list.reserve(reserve);
	for (FileQueue::const_iterator it = m_filelist.begin(); it != m_filelist.end(); ++it) {
		out_list.push_back(*it);
	}
	if (includeCompleted) {
		for (FileList::const_iterator it = m_completedDownloads.begin();
			it != m_completedDownloads.end();
			++it) {
			out_list.push_back(*it);
		}
	}
}

void CDownloadQueue::SaveSourceSeeds()
{
	for (uint16 i = 0; i < GetFileCount(); i++) {
		GetFileByIndex(i)->SaveSourceSeeds();
	}
}

void CDownloadQueue::LoadSourceSeeds()
{
	for (uint16 i = 0; i < GetFileCount(); i++) {
		GetFileByIndex(i)->LoadSourceSeeds();
	}
}

void CDownloadQueue::AddSearchToDownload(CSearchFile *toadd, uint32 category)
{
	if (IsFileExisting(toadd->GetFileHash(), toadd->GetFileName().GetPrintable())) {
		return;
	}

	if (toadd->GetFileSize() > OLD_MAX_FILE_SIZE) {
		if (!PlatformSpecific::CanFSHandleLargeFiles(thePrefs::GetTempDir())) {
			AddLogWarningC(_("Filesystem for Temp directory cannot handle large files."));
			return;
		} else if (!PlatformSpecific::CanFSHandleLargeFiles(
				   theApp->glob_prefs->GetCatPath(category))) {
			AddLogWarningC(_("Filesystem for Incoming directory cannot handle large files."));
			return;
		}
	}

	CPartFile *newfile = NULL;
	try {
		newfile = new CPartFile(toadd);
	} catch (const CInvalidPacket &WXUNUSED(e)) {
		AddDebugLogLineC(logDownloadQueue, "Search-result contained invalid tags, could not add");
	}

	if (newfile && newfile->GetStatus() != PS_ERROR) {
		AddDownload(newfile, thePrefs::AddNewFilesPaused(), category);
		if (toadd->GetClientID() && toadd->GetClientPort()) {
			CMemFile sources(1 + 4 + 2);
			sources.WriteUInt8(1);
			sources.WriteUInt32(toadd->GetClientID());
			sources.WriteUInt16(toadd->GetClientPort());
			sources.Reset();
			newfile->AddSources(sources,
				toadd->GetClientServerIP(),
				toadd->GetClientServerPort(),
				SF_SEARCH_RESULT,
				false);
		}
		for (std::list<CSearchFile::ClientStruct>::const_iterator it = toadd->GetClients().begin();
			it != toadd->GetClients().end();
			++it) {
			CMemFile sources(1 + 4 + 2);
			sources.WriteUInt8(1);
			sources.WriteUInt32(it->m_ip);
			sources.WriteUInt16(it->m_port);
			sources.Reset();
			newfile->AddSources(
				sources, it->m_serverIP, it->m_serverPort, SF_SEARCH_RESULT, false);
		}
	} else {
		delete newfile;
	}
}

struct SFindBestPF
{
	void operator()(CPartFile *file)
	{
		// Check if we should filter out other categories
		int alphaorder = 0;

		if ((m_category != -1) && (file->GetCategory() != m_category)) {
			return;
		} else if (file->GetStatus() != PS_PAUSED) {
			return;
		} else if (m_alpha && m_result &&
			   ((alphaorder = file->GetFileName().GetPrintable().CmpNoCase(
				     m_result->GetFileName().GetPrintable())) > 0)) {
			return;
		}

		if (!m_result) {
			m_result = file;
		} else {
			if (m_alpha && (alphaorder < 0)) {
				m_result = file;
			} else if (file->GetDownPriority() > m_result->GetDownPriority()) {
				// Either not alpha ordered, or they have the same alpha ordering (could
				// happen if they have same name)
				m_result = file;
			} else {
			}
		}
	}

	//! The category to look for, or -1 if any category is good
	int m_category;
	//! If any acceptable files are found, this variable store their pointer
	CPartFile *m_result;
	//! If we should order alphabetically
	bool m_alpha;
};

void CDownloadQueue::StartNextFile(CPartFile *oldfile)
{
	if (thePrefs::StartNextFile()) {
		SFindBestPF visitor = { -1, NULL, thePrefs::StartNextFileAlpha() };

		{
			wxMutexLocker lock(m_mutex);

			if (thePrefs::StartNextFileSame()) {
				visitor.m_category = oldfile->GetCategory();

				visitor = std::for_each(m_filelist.begin(), m_filelist.end(), visitor);
			}

			if (visitor.m_result == NULL) {
				visitor.m_category = -1;

				visitor = std::for_each(m_filelist.begin(), m_filelist.end(), visitor);
			}
		}

		if (visitor.m_result) {
			visitor.m_result->ResumeFile();
		}
	}
}

void CDownloadQueue::AddDownload(CPartFile *file, bool paused, uint32 category)
{
	wxCHECK_RET(!IsFileExisting(file->GetFileHash()), "Adding duplicate part-file");

	if (file->GetStatus(true) == PS_ALLOCATING) {
		file->PauseFile();
	} else if (paused) {
		file->StopFile();
	}

	{
		wxMutexLocker lock(m_mutex);
		m_filelist.push_back(file);
		m_listGeneration.fetch_add(1, std::memory_order_relaxed);
		// Sorted on the next Process() tick: a sort per addition slows down a long queue.
		m_sortDue = true;
	}
	RequestGlobalSources(file->GetFileHash());

	NotifyObservers(EventType(EventType::INSERTED, file));
	if (category < theApp->glob_prefs->GetCatCount()) {
		file->SetCategory(category);
	} else {
		AddDebugLogLineN(logDownloadQueue, "Tried to add download into invalid category.");
	}
	Notify_DownloadCtrlAddFile(file);
	theApp->searchlist->UpdateSearchFileByHash(
		file->GetFileHash()); // Update file in the search dialog if it's still open
	AddLogLineC(CFormat(_("Downloading %s")) % file->GetFileName());
}

bool CDownloadQueue::IsFileExisting(const CMD4Hash &fileid, const wxString &requestedName)
{
	if (CKnownFile *file = theApp->sharedfiles->GetFileByID(fileid)) {
		if (file->IsPartFile()) {
			AddLogLineC(CFormat(_("You are already trying to download the file '%s'")) %
				    file->GetFileName());
		} else {
			// Check if the file exists, since otherwise the user is forced to
			// manually reload the shares to download a file again.
			CPath fullpath = file->GetFilePath().JoinPaths(file->GetFileName());
			if (!fullpath.FileExists()) {
				theApp->sharedfiles->RemoveFile(file);

				return false;
			}

			// Files are matched by hash, so the already-present file can carry a
			// different name than the one requested. Surface the requested name too
			// when it differs, so the log can be correlated with the search result or
			// ed2k link the download started from.
			if (!requestedName.IsEmpty() && requestedName != file->GetFileName().GetPrintable()) {
				AddLogLineC(CFormat(_("You already have the file '%s' (requested as '%s')")) %
					    fullpath % requestedName);
			} else {
				AddLogLineC(CFormat(_("You already have the file '%s'")) % fullpath);
			}
		}

		return true;
	} else if ((file = GetFileByID(fileid))) {
		// GetFileByID() also returns finished downloads still lingering in
		// m_completedDownloads, kept so a remote GUI can act on them. Such an entry is not
		// an active download, so a file deleted from disk must not keep blocking a re-
		// download -- a prior shares rescan removes it from the shared list and leaves only
		// this entry, which had no such check.
		CPartFile *part = static_cast<CPartFile *>(file);
		if (part->IsCompleted()) {
			CPath fullpath = part->GetFilePath().JoinPaths(part->GetFileName());
			if (!fullpath.FileExists()) {
				ClearCompleted(ListOfUInts32(1, part->ECID()));
				return false;
			}
		}
		AddLogLineC(
			CFormat(_("You are already trying to download the file %s")) % file->GetFileName());
		return true;
	}

	return false;
}

#define RARITY_FACTOR 4    // < 25%
#define NORMALITY_FACTOR 2 // <50%
// x > NORMALITY_FACTOR -> High availability.

void CDownloadQueue::Process()
{
	ProcessLocalRequests();
	const uint64 curTick = ::GetTickCount64();

	// Refill the global download bucket for this tick. The throttler is a single shared atomic
	// budget every CEMSocket consults before each Read(), so fast peers can claim unused
	// capacity from slow ones within a tick and the global cap is the only constraint; the
	// previous per-peer ratio controller never enforced MaxDownload as a literal byte/sec cap.
	// MaxDownload=0 is bypass mode.
	//
	// Both calls run before the lock, and the wake immediately after the refill, because the
	// part-file walk below reads from every downloading socket synchronously while holding the
	// lock. Refilling inside that block and waking after it hands the whole tick's budget to
	// the peers we are downloading from, so a socket parked mid-packet -- the browse or chat
	// answer this wake exists for -- finds an empty bucket every tick and never finishes
	// reading.
	CDownloadBandwidthThrottler::Get().RefillBudget(thePrefs::GetMaxDownload(), CORE_TIMER_PERIOD);
	// Outside the lock on purpose: this re-enters CEMSocket::OnReceive(),
	// which parses packets and can reach back into the download queue.
	CDownloadBandwidthThrottler::Get().WakePaused();

	{
		wxMutexLocker lock(m_mutex);

		m_datarate = 0;
		m_udcounter++;
		uint32 cur_datarate = 0;
		uint32 cur_udcounter = m_udcounter;

		std::list<int> m_sourcecountlist;

		bool mustPreventSleep = false;

		for (FileQueue::size_type i = 0; i < m_filelist.size(); i++) {
			CPartFile *file = m_filelist[i];

			CMutexUnlocker unlocker(m_mutex);

			uint8 status = file->GetStatus();
			mustPreventSleep |= !(status == PS_ERROR || status == PS_INSUFFICIENT ||
					      status == PS_PAUSED || status == PS_COMPLETE);

			if (status == PS_READY || status == PS_EMPTY) {
				cur_datarate += file->Process(cur_udcounter);
			} else {
				// This will make sure we don't keep old sources to paused and stopped files..
				file->StopPausedFile();

				// Drain leftover Phase 3 hash work for paused files: their
				// Process() does not run, but pre-pause m_aChangedPart entries
				// still need verification.
				//
				// PS_INSUFFICIENT is excluded on purpose: driving FlushBuffer for a
				// disk-full file re-enters its disk-space check every tick, logging
				// "Not enough free disk-space" and re-pausing tens of times a
				// second. The destructor's sync-hash drain still covers their
				// leftover dirty parts at shutdown.
				if (status == PS_PAUSED && file->HasPendingHashWork()) {
					file->FlushBuffer();
				}
			}

			if (!file->IsPaused() && !file->IsStopped()) {
				m_sourcecountlist.push_back(file->GetSourceCount());
			}
		}

		{
			// Synchronous desktop calls can wait for a service; let other queue users proceed.
			CMutexUnlocker unlocker(m_mutex);
			if (PowerManagement::ShouldPreventSleep(thePrefs::GetSleepMode(),
				    mustPreventSleep,
				    theStats::GetSessionSentBytes(),
				    theStats::GetSessionReceivedBytes())) {
				PlatformSpecific::PreventSleepMode(
					thePrefs::GetSleepMode() == PowerManagement::SleepMode::WhileRunning);
			} else {
				// Also release immediately after a preference or queue-state change.
				PlatformSpecific::AllowSleepMode();
			}
		}

		int nSourceGroups = m_sourcecountlist.size();
		if (nSourceGroups) {
			m_sourcecountlist.sort();
			if (nSourceGroups == 1) {
				// High anyway.
				m_rareFileThreshold = m_sourcecountlist.front() + 1;
				m_commonFileThreshold = m_rareFileThreshold + 1;
			} else if (nSourceGroups == 2) {
				// One high, one low (unless they're both 0, then both high)
				m_rareFileThreshold =
					(m_sourcecountlist.back() > 0) ? (m_sourcecountlist.back() - 1) : 1;
				m_commonFileThreshold = m_rareFileThreshold + 1;
			} else {
				// More than two, time to do some math.

				// Lower 25% with the current #define values.
				int rare_cut_point = (nSourceGroups / RARITY_FACTOR);
				for (int i = 0; i < rare_cut_point; ++i) {
					m_sourcecountlist.pop_front();
				}
				m_rareFileThreshold =
					(m_sourcecountlist.front() > 0) ? (m_sourcecountlist.front() - 1) : 1;

				// 50% of the non-rare ones, with the current #define values.
				int common_cut_point = (nSourceGroups - rare_cut_point) / NORMALITY_FACTOR;
				for (int i = 0; i < common_cut_point; ++i) {
					m_sourcecountlist.pop_front();
				}
				m_commonFileThreshold =
					(m_sourcecountlist.front() > 0) ? (m_sourcecountlist.front() - 1) : 1;
			}
		} else {
			m_rareFileThreshold = RARE_FILE;
			m_commonFileThreshold = 100;
		}

		m_datarate += cur_datarate;

		if (m_udcounter == 5) {
			if (theApp->serverconnect->IsUDPSocketAvailable()) {
				if ((curTick - m_lastudpstattime) > UDPSERVERSTATTIME) {
					m_lastudpstattime = curTick;

					CMutexUnlocker unlocker(m_mutex);
					theApp->serverlist->ServerStats();
				}
			}
		}

		if (m_udcounter == 10) {
			m_udcounter = 0;
			if (theApp->serverconnect->IsUDPSocketAvailable()) {
				SendGlobalSources();
			}
		}

		if (m_sortDue || (curTick - m_lastsorttime) > 10000) {
			DoSortByPriority();
		}

		CheckDiskspace(thePrefs::GetTempDir(), false);
	}

	// Check for new links once per second.
	if ((curTick - m_nLastED2KLinkCheck) >= 1000) {
		theApp->AddLinksFromFile();
		m_nLastED2KLinkCheck = curTick;
	}
}

CPartFile *CDownloadQueue::GetFileByID(const CMD4Hash &filehash) const
{
	wxMutexLocker lock(m_mutex);

	for (FileQueue::size_type i = 0; i < m_filelist.size(); ++i) {
		if (filehash == m_filelist[i]->GetFileHash()) {
			return m_filelist[i];
		}
	}
	// Check completed too so we can execute remote commands (like change cat) on them
	for (FileList::const_iterator it = m_completedDownloads.begin(); it != m_completedDownloads.end();
		++it) {
		if (filehash == (*it)->GetFileHash()) {
			return *it;
		}
	}

	return NULL;
}

CPartFile *CDownloadQueue::GetFileByIndex(unsigned int index) const
{
	wxMutexLocker lock(m_mutex);

	if (index < m_filelist.size()) {
		return m_filelist[index];
	}

	wxFAIL;
	return NULL;
}

bool CDownloadQueue::IsPartFile(const CKnownFile *file) const
{
	wxMutexLocker lock(m_mutex);

	for (FileQueue::size_type i = 0; i < m_filelist.size(); ++i) {
		if (file == m_filelist[i]) {
			return true;
		}
	}

	return false;
}

void CDownloadQueue::OnConnectionState(bool bConnected)
{
	wxMutexLocker lock(m_mutex);

	for (FileQueue::size_type i = 0; i < m_filelist.size(); ++i) {
		if (m_filelist[i]->GetStatus() == PS_READY || m_filelist[i]->GetStatus() == PS_EMPTY) {
			m_filelist[i]->SetActive(bConnected);
		}
	}
}

static void LogDroppedSource(const CUpDownClient *source, const CPartFile *file, const char *reason)
{
	AddDebugLogLineN(logDownloadQueue,
		CFormat("Dropped source %s:%u of '%s': %s") % source->GetFullIP() % source->GetUserPort() %
			file->GetFileName().GetPrintable() % reason);
}

void CDownloadQueue::CheckAndAddSource(CPartFile *sender, CUpDownClient *source)
{
	// if we block loopbacks at this point it should prevent us from connecting to ourself
	if (source->HasValidHash()) {
		if (source->GetUserHash() == thePrefs::GetUserHash()) {
			AddDebugLogLineN(
				logDownloadQueue, "Tried to add source with matching hash to your own.");
			source->Safe_Delete();
			return;
		}
	}

	if (sender->IsStopped()) {
		LogDroppedSource(source, sender, "the file is stopped");
		source->Safe_Delete();
		return;
	}

	// Filter sources which are known to be dead/useless
	if (theApp->clientlist->IsDeadSource(source) || sender->IsDeadSource(source)) {
		LogDroppedSource(source, sender, "on the dead source list");
		source->Safe_Delete();
		return;
	}

	if (source->CryptSettingsRuleOutSource()) {
		LogDroppedSource(source, sender, "encryption settings do not match");
		source->Safe_Delete();
		return;
	}

	if (source->HasValidHash()) {
		CClientList::SourceList found = theApp->clientlist->GetClientsByHash(source->GetUserHash());

		CClientList::SourceList::iterator it = found.begin();
		for (; it != found.end(); ++it) {
			CKnownFile *file = it->GetRequestFile();

			if (file) {
				// Is the found source queued for something else?
				if (file != sender) {
					if (it->GetClient()->AddRequestForAnotherFile(
						    sender, source->GetSourceFrom())) {
						Notify_SourceCtrlAddSource(sender, *it, A4AF_SOURCE);
					}
				}

				it->GetClient()->AdoptContactRoutes(*source);
				source->Safe_Delete();
				return;
			}
		}
	}

	// The source may be new to us but already uploading to us. If so the known client is
	// attached to `source` and the old source-client is deleted. A known source whose request
	// file is NULL is treated almost like a new one; if it is neither NULL nor `sender`, add a
	// request for the new file rather than moving it.
	ESourceFrom nSourceFrom = source->GetSourceFrom();
	if (theApp->clientlist->AttachToAlreadyKnown(&source, 0)) {
		// Already queued for another file?
		if (source->GetRequestFile()) {
			// If we're already queued for the right file, then there's nothing to do
			if (sender != source->GetRequestFile()) {
				source->AddRequestForAnotherFile(sender, nSourceFrom);
			}
		} else {
			// Source was known, but reqfile NULL. No contact runs for it, so every route is
			// untried.
			source->ResetContactRoutes();
			source->SetRequestFile(sender);
			source->RestartSourceOrigin(nSourceFrom);
			sender->AddSource(source);
			if (source->GetFileRating() || !source->GetFileComment().IsEmpty()) {
				sender->UpdateFileRatingCommentAvail();
			}

			Notify_SourceCtrlAddSource(sender,
				CCLIENTREF(source,
					"CDownloadQueue::CheckAndAddSource Notify_SourceCtrlAddSource 1"),
				UNAVAILABLE_SOURCE);
		}
	} else {
		source->SetRequestFile(sender);

		theApp->clientlist->AddClient(source);

		sender->AddSource(source);
		if (source->GetFileRating() || !source->GetFileComment().IsEmpty()) {
			sender->UpdateFileRatingCommentAvail();
		}

		Notify_SourceCtrlAddSource(sender,
			CCLIENTREF(source, "CDownloadQueue::CheckAndAddSource Notify_SourceCtrlAddSource 2"),
			UNAVAILABLE_SOURCE);
	}
}

void CDownloadQueue::CheckAndAddKnownSource(CPartFile *sender, CUpDownClient *source)
{

	if (sender->IsStopped()) {
		LogDroppedSource(source, sender, "the file is stopped");
		return;
	}

	// Filter sources which are known to be dead/useless
	if (sender->IsDeadSource(source)) {
		LogDroppedSource(source, sender, "on the dead source list");
		return;
	}

	// "Filter LAN IPs" is needed here for the case where we are on the internet and also on a
	// LAN, and a client from within the LAN connects to us. "IPfilter" is not, because that
	// known client was already IPfiltered when receiving OP_HELLO.
	if (!source->HasLowID()) {
		uint32 nClientIP = wxUINT32_SWAP_ALWAYS(source->GetUserIDHybrid());
		if (!IsGoodIP(nClientIP,
			    thePrefs::FilterLanIPs())) { // check for 0-IP, localhost and LAN addresses
			AddDebugLogLineN(logIPFilter,
				"Ignored already known source with IP=" + Uint32toStringIP(nClientIP));
			return;
		}
	}

	if (source->CryptSettingsRuleOutSource()) {
		LogDroppedSource(source, sender, "encryption settings do not match");
		return;
	}

	CPartFile *file = source->GetRequestFile();

	// Check if the file is already queued for something else
	if (file) {
		if (file != sender) {
			if (source->AddRequestForAnotherFile(sender, SF_PASSIVE)) {
				Notify_SourceCtrlAddSource(sender,
					CCLIENTREF(source,
						"CDownloadQueue::CheckAndAddKnownSource "
						"Notify_SourceCtrlAddSource 1"),
					A4AF_SOURCE);
			}
		}
	} else {
		// No contact runs for a client without a request file, so every route is untried.
		source->ResetContactRoutes();
		source->SetRequestFile(sender);

		if (source->GetFileRating() || !source->GetFileComment().IsEmpty()) {
			sender->UpdateFileRatingCommentAvail();
		}

		source->RestartSourceOrigin(SF_PASSIVE);
		sender->AddSource(source);
		Notify_SourceCtrlAddSource(sender,
			CCLIENTREF(source,
				"CDownloadQueue::CheckAndAddKnownSource Notify_SourceCtrlAddSource 2"),
			UNAVAILABLE_SOURCE);
	}
}

bool CDownloadQueue::RemoveSource(CUpDownClient *toremove, bool WXUNUSED(updatewindow), bool bDoStatsUpdate)
{
	bool removed = false;
	toremove->DeleteAllFileRequests();

	for (uint16 i = 0; i < GetFileCount(); i++) {
		CPartFile *cur_file = GetFileByIndex(i);

		if (cur_file->DelSource(toremove)) {

			Notify_SourceCtrlRemoveSource(toremove->ECID(), cur_file);

			cur_file->RemoveDownloadingSource(toremove);
			removed = true;
			if (bDoStatsUpdate) {
				cur_file->UpdatePartsInfo();
			}
		}

		cur_file->RemoveA4AFSource(toremove);
	}

	if (!toremove->GetFileComment().IsEmpty() || toremove->GetFileRating() > 0) {
		toremove->GetRequestFile()->UpdateFileRatingCommentAvail();
	}

	toremove->SetRequestFile(NULL);
	toremove->SetDownloadState(DS_NONE);
	toremove->ResetFileStatusInfo();

	return removed;
}

void CDownloadQueue::RemoveFile(CPartFile *file, bool keepAsCompleted)
{
	RemoveLocalServerRequest(file);

	NotifyObservers(EventType(EventType::REMOVED, file));

	wxMutexLocker lock(m_mutex);

	EraseValue(m_filelist, file);
	m_listGeneration.fetch_add(1, std::memory_order_relaxed);

	if (keepAsCompleted) {
		m_completedDownloads.push_back(file);
		m_listGeneration.fetch_add(1, std::memory_order_relaxed);
	}
}

void CDownloadQueue::ClearCompleted(const ListOfUInts32 &ecids)
{
	// This used to walk and erase m_completedDownloads with m_mutex unheld, unlike every other
	// mutator, while CopyFileList reads that same list under the lock. It mattered less when
	// the EC file-list reconcile ran unconditionally: a reconcile that raced an erase healed on
	// the next poll. It matters now that the reconcile is skipped while the list generation is
	// unchanged -- an erase observed as "already seen" is never reconciled, and the entry stays
	// in the client's list for the life of the connection.
	//
	// Holding the lock across Notify_DownloadCtrlRemoveFile is safe: m_mutex is
	// wxMUTEX_RECURSIVE, so a notify handler that re-enters the queue re-acquires it rather
	// than deadlocking.
	wxMutexLocker lock(m_mutex);
	for (ListOfUInts32::const_iterator it1 = ecids.begin(); it1 != ecids.end(); ++it1) {
		uint32 ecid = *it1;
		for (FileList::iterator it = m_completedDownloads.begin(); it != m_completedDownloads.end();
			++it) {
			CPartFile *file = *it;
			if (file->ECID() == ecid) {
				m_completedDownloads.erase(it);
				m_listGeneration.fetch_add(1, std::memory_order_relaxed);
				// get a new EC ID so it is resent and cleared in remote gui
				file->RenewECID();
				Notify_DownloadCtrlRemoveFile(file);
				break;
			}
		}
	}
}

CUpDownClient *CDownloadQueue::GetDownloadClientByIP_UDP(
	const CNetworkAddress &address, uint16 nUDPPort, bool anyPortOnUniqueHost) const
{
	if (!PeerAddressing::IsIndexable(address)) {
		return nullptr;
	}

	wxMutexLocker lock(m_mutex);

	DownloadQueueUdpMatch::AnswerSource<CUpDownClient> answer(address, nUDPPort, anyPortOnUniqueHost);
	for (const CPartFile *file : m_filelist) {
		for (const CClientRef &ref : file->GetSourceList()) {
			CUpDownClient *client = ref.GetClient();
			// The identity, or the IPv6 a source known by its IPv4 last said hello from.
			const CNetworkAddress matched = PeerAddressing::MatchUdpSource(
				address, client->GetUserAddress(), client->GetHelloIPv6Alias());
			if (answer.Offer(client, matched, client->GetUDPPort())) {
				return client;
			}
		}
	}
	return answer.Result();
}

/**
 * Checks if the specified server is the one we are connected to.
 */
static bool IsConnectedServer(const CServer *server)
{
	if (server && theApp->serverconnect->GetCurrentServer()) {
		wxString srvAddr = theApp->serverconnect->GetCurrentServer()->GetAddress();
		uint16 srvPort = theApp->serverconnect->GetCurrentServer()->GetPort();

		return server->GetAddress() == srvAddr && server->GetPort() == srvPort;
	}

	return false;
}

// Whether a global source request may ask any server about the file.
static bool WantsGlobalSources(const CPartFile *file)
{
	const uint8 status = file->GetStatus();
	return (status == PS_READY || status == PS_EMPTY) &&
	       file->GetSourceCount() < thePrefs::GetMaxSourcePerFileUDP();
}

// Whether the server can be asked about a file that WantsGlobalSources().
static bool ServerTakesGlobalSources(const CPartFile *file, const CServer *server)
{
	if (file->IsLargeFile() && !server->SupportsLargeFilesUDP()) {
		AddDebugLogLineN(logDownloadQueue,
			"UDP Request for sources on a large file ignored: server doesn't support it");
		return false;
	}
	return true;
}

static void WriteGlobalSourceRequest(CMemFile &data, const CPartFile *file, const CServer *server)
{
	data.WriteHash(file->GetFileHash());
	// See the notes on TCP packet
	if (server->GetUDPFlags() & SRV_UDPFLG_EXT_GETSOURCES2) {
		if (file->IsLargeFile()) {
			data.WriteUInt32(0);
			data.WriteUInt64(file->GetFileSize());
		} else {
			data.WriteUInt32(file->GetFileSize());
		}
	}
}

CGlobalSourceQueue &CDownloadQueue::GlobalSources(const CServer *server)
{
	const std::pair<wxString, uint16> key(server->GetAddress(), server->GetPort());
	auto found = m_globalSources.find(key);
	if (found == m_globalSources.end()) {
		// Each server starts its turn elsewhere, so the servers are asked about different
		// downloads first.
		const size_t seed = std::hash<std::string>()(key.first.ToStdString()) ^ key.second;
		unsigned char start[16];
		for (size_t i = 0; i < sizeof(start); ++i) {
			start[i] = static_cast<unsigned char>(seed >> (8 * (i % sizeof(seed))));
		}
		found = m_globalSources.emplace(key, CGlobalSourceQueue(CMD4Hash(start))).first;
	}
	return found->second;
}

void CDownloadQueue::RequestGlobalSources(const CMD4Hash &fileHash)
{
	if (!theApp->serverlist) {
		return;
	}

	wxMutexLocker lock(m_mutex);

	for (const CServer *server : theApp->serverlist->CopySnapshot()) {
		if (!IsConnectedServer(server)) {
			GlobalSources(server).Add(fileHash);
		}
	}
}

void CDownloadQueue::SendGlobalSources()
{
	if (m_filelist.empty() || !theApp->IsConnectedED2K()) {
		return;
	}

	const std::vector<const CServer *> servers = theApp->serverlist->CopySnapshot();
	for (auto it = m_globalSources.begin(); it != m_globalSources.end();) {
		const bool listed = std::any_of(servers.begin(), servers.end(), [&it](const CServer *server) {
			return server->GetAddress() == it->first.first &&
			       server->GetPort() == it->first.second;
		});
		it = listed ? std::next(it) : m_globalSources.erase(it);
	}

	// Filtered once per call, so a paused download costs no lookup per server.
	std::vector<std::pair<CMD4Hash, const CPartFile *>> wanted;
	for (const CPartFile *file : m_filelist) {
		if (WantsGlobalSources(file)) {
			wanted.emplace_back(file->GetFileHash(), file);
		}
	}
	std::sort(wanted.begin(), wanted.end(), [](const auto &left, const auto &right) {
		return left.first < right.first;
	});
	std::vector<CMD4Hash> downloads;
	downloads.reserve(wanted.size());
	for (const auto &entry : wanted) {
		downloads.push_back(entry.first);
	}
	const auto findWanted = [&wanted](const CMD4Hash &hash) -> const CPartFile * {
		const auto it = std::lower_bound(
			wanted.begin(), wanted.end(), hash, [](const auto &entry, const CMD4Hash &key) {
				return entry.first < key;
			});
		return it != wanted.end() && it->first == hash ? it->second : nullptr;
	};

	const uint64 now = ::GetTickCount64();
	for (size_t i = 0; i < servers.size(); ++i) {
		const size_t idx = (m_globalSourcesNext + i) % servers.size();
		if (IsConnectedServer(servers[idx])) {
			continue;
		}
		// By address, as m_globalSources: a server known by name has IP 0 until it resolves.
		CServer *server = theApp->serverlist->GetServerByAddress(
			servers[idx]->GetAddress(), servers[idx]->GetPort());
		if (!server || AwaitsFirstServerStatus(server->IsUDPStatusKnown(),
				       server->GetLastPingedTime(),
				       server->GetRealLastPingedTime(),
				       time(nullptr))) {
			continue;
		}

		const uint32 perPacket =
			(server->GetUDPFlags() & SRV_UDPFLG_EXT_GETSOURCES) ? MAX_FILES_PER_UDP_PACKET : 1;
		const std::vector<CMD4Hash> asked = GlobalSources(server).Next(
			now,
			downloads,
			[&findWanted, server](const CMD4Hash &hash) {
				const CPartFile *file = findWanted(hash);
				return file && ServerTakesGlobalSources(file, server);
			},
			perPacket);
		if (asked.empty()) {
			continue;
		}

		// 28 bytes because 16 + 4 + 8 is the worst case.
		CMemFile data(28);
		wxString hashes;
		for (const CMD4Hash &hash : asked) {
			WriteGlobalSourceRequest(data, findWanted(hash), server);
			hashes += " " + hash.Encode();
		}
		SendGlobGetSourcesUDPPacket(data, server);
		m_globalSourcesNext = idx + 1;
		AddDebugLogLineN(logDownloadQueue,
			CFormat("Asked %s:%u for sources of %u downloads:%s") % server->GetAddress() %
				server->GetPort() % asked.size() % hashes);
		return;
	}
}

void CDownloadQueue::StopUDPRequests()
{
	wxMutexLocker lock(m_mutex);

	m_globalSources.clear();
}

// Comparison function needed by sort. Returns true if file1 precedes file2
static bool ComparePartFiles(const CPartFile *file1, const CPartFile *file2)
{
	if (file1->GetDownPriority() != file2->GetDownPriority()) {
		// Inverted on purpose: PR_LOW is numerically lower than PR_HIGH, and
		// placing a PR_LOW file first would give it sources before a PR_HIGH one.
		return (file1->GetDownPriority() > file2->GetDownPriority());
	} else {
		int sourcesA = file1->GetSourceCount();
		int sourcesB = file2->GetSourceCount();

		int notSourcesA = file1->GetNotCurrentSourcesCount();
		int notSourcesB = file2->GetNotCurrentSourcesCount();

		int cmp = CmpAny(sourcesA - notSourcesA, sourcesB - notSourcesB);

		if (cmp == 0) {
			cmp = CmpAny(notSourcesA, notSourcesB);
		}

		return cmp < 0;
	}
}

void CDownloadQueue::DoSortByPriority()
{
	m_lastsorttime = ::GetTickCount64();
	m_sortDue = false;
	sort(m_filelist.begin(), m_filelist.end(), ComparePartFiles);
}

void CDownloadQueue::ResetLocalServerRequests()
{
	wxMutexLocker lock(m_mutex);

	m_localServerReqQueue.clear();

	for (FileQueue::size_type i = 0; i < m_filelist.size(); i++) {
		m_filelist[i]->SetLocalSrcRequestQueued(false);
	}
}

void CDownloadQueue::RemoveLocalServerRequest(CPartFile *file)
{
	wxMutexLocker lock(m_mutex);

	EraseValue(m_localServerReqQueue, file);

	file->SetLocalSrcRequestQueued(false);
}

void CDownloadQueue::ProcessLocalRequests()
{
	wxMutexLocker lock(m_mutex);

	bool bServerSupportsLargeFiles = theApp->serverconnect && theApp->serverconnect->GetCurrentServer() &&
					 theApp->serverconnect->GetCurrentServer()->SupportsLargeFilesTCP();

	const uint64 now = ::GetTickCount64();
	if (!m_localServerReqQueue.empty() && m_localRequests.Available(now) > 0) {
		CMemFile dataTcpFrame(22);
		const uint32 maxFiles = std::min<uint32>(15, m_localRequests.Available(now));
		uint32 sent = 0;
		while (!m_localServerReqQueue.empty() && sent < maxFiles) {
			// find the file with the longest waitingtime
			uint64 dwBestWaitTime = 0xFFFFFFFFFFFFFFFF;

			std::list<CPartFile *>::iterator posNextRequest = m_localServerReqQueue.end();
			std::list<CPartFile *>::iterator it = m_localServerReqQueue.begin();
			while (it != m_localServerReqQueue.end()) {
				CPartFile *cur_file = (*it);
				if (cur_file->GetStatus() == PS_READY || cur_file->GetStatus() == PS_EMPTY) {
					uint8 nPriority = cur_file->GetDownPriority();
					if (nPriority > PR_HIGH) {
						wxFAIL;
						nPriority = PR_HIGH;
					}

					if (cur_file->GetLastSearchTime() + (PR_HIGH - nPriority) <
						dwBestWaitTime) {
						dwBestWaitTime =
							cur_file->GetLastSearchTime() + (PR_HIGH - nPriority);
						posNextRequest = it;
					}

					++it;
				} else {
					it = m_localServerReqQueue.erase(it);
					cur_file->SetLocalSrcRequestQueued(false);
					AddDebugLogLineN(logDownloadQueue,
						CFormat("Local server source request for file '%s' not sent "
							"because of status '%s'") %
							cur_file->GetFileName() %
							cur_file->getPartfileStatus());
				}
			}

			if (posNextRequest != m_localServerReqQueue.end()) {
				CPartFile *cur_file = (*posNextRequest);
				cur_file->SetLocalSrcRequestQueued(false);
				cur_file->SetLastSearchTime(now);
				m_localServerReqQueue.erase(posNextRequest);

				if (!bServerSupportsLargeFiles && cur_file->IsLargeFile()) {
					AddDebugLogLineN(logDownloadQueue,
						"TCP Request for sources on a large file ignored: server "
						"doesn't support it");
				} else {
					AddDebugLogLineN(logDownloadQueue,
						CFormat("Creating local sources request packet for '%s'") %
							cur_file->GetFileName());
					CMemFile data(16 + (cur_file->IsLargeFile() ? 8 : 4));
					data.WriteHash(cur_file->GetFileHash());
					// lugdunum's extended protocol handles filesize from 17.3
					// on; older servers ignore the extra 4 bytes. From 17.9
					// servers accept a 0 32-bit size followed by a 64-bit one.
					if (cur_file->IsLargeFile()) {
						wxASSERT(bServerSupportsLargeFiles);
						data.WriteUInt32(0);
						data.WriteUInt64(cur_file->GetFileSize());
					} else {
						data.WriteUInt32(cur_file->GetFileSize());
					}
					uint8 byOpcode = 0;
					if (thePrefs::IsClientCryptLayerSupported() &&
						theApp->serverconnect->GetCurrentServer() != NULL &&
						theApp->serverconnect->GetCurrentServer()
							->SupportsGetSourcesObfuscation()) {
						byOpcode = OP_GETSOURCES_OBFU;
					} else {
						byOpcode = OP_GETSOURCES;
					}
					CPacket packet(data, OP_EDONKEYPROT, byOpcode);
					dataTcpFrame.Write(packet.GetPacket(), packet.GetRealPacketSize());
					++sent;
				}
			}
		}

		int iSize = dataTcpFrame.GetLength();
		if (iSize > 0) {
			// Build one 'packet' holding every buffered OP_GETSOURCES ED2K packet, to
			// be sent in one TCP frame. Server credits: (16+4)*regularfiles +
			// (16+4+8)*largefiles + 1.
			CScopedPtr<CPacket> packet(
				new CPacket(new uint8_t[iSize], dataTcpFrame.GetLength(), true, false));
			dataTcpFrame.Seek(0, wxFromStart);
			dataTcpFrame.Read(packet->GetPacket(), iSize);
			uint32 size = packet->GetPacketSize();
			theApp->serverconnect->SendPacket(packet.release(), true); // Deletes `packet'.
			AddDebugLogLineN(logDownloadQueue, "Sent local sources request packet.");
			theStats::AddUpOverheadServer(size);
		}
		m_localRequests.Spend(now, sent);
	}
}

void CDownloadQueue::SendLocalSrcRequest(CPartFile *sender)
{
	wxMutexLocker lock(m_mutex);

	// A download never asked goes first, so it is not stuck behind a large batch added earlier.
	if (sender->GetLastSearchTime() == 0) {
		m_localServerReqQueue.push_front(sender);
	} else {
		m_localServerReqQueue.push_back(sender);
	}
}

void CDownloadQueue::ResetCatParts(uint32 cat)
{
	for (FileQueue::iterator it = m_filelist.begin(); it != m_filelist.end(); ++it) {
		CPartFile *file = *it;
		file->RemoveCategory(cat);
	}
	for (FileList::iterator it = m_completedDownloads.begin(); it != m_completedDownloads.end(); ++it) {
		CPartFile *file = *it;
		file->RemoveCategory(cat);
	}
}

void CDownloadQueue::SetCatPrio(uint32 cat, uint8 newprio)
{
	for (uint16 i = 0; i < GetFileCount(); i++) {
		CPartFile *file = GetFileByIndex(i);

		if (!cat || file->GetCategory() == cat) {
			if (newprio == PR_AUTO) {
				file->SetAutoDownPriority(true);
			} else {
				file->SetAutoDownPriority(false);
				file->SetDownPriority(newprio);
			}
		}
	}
}

void CDownloadQueue::SetCatStatus(uint32 cat, int newstatus)
{
	std::list<CPartFile *> files;

	{
		wxMutexLocker lock(m_mutex);

		for (FileQueue::size_type i = 0; i < m_filelist.size(); ++i) {
			if (m_filelist[i]->CheckShowItemInGivenCat(cat)) {
				files.push_back(m_filelist[i]);
			}
		}
	}

	std::list<CPartFile *>::iterator it = files.begin();

	for (; it != files.end(); ++it) {
		switch (newstatus) {
		case MP_CANCEL:
			(*it)->Delete();
			break;
		case MP_PAUSE:
			(*it)->PauseFile();
			break;
		case MP_STOP:
			(*it)->StopFile();
			break;
		case MP_RESUME:
			(*it)->ResumeFile();
			break;
		}
	}
}

uint16 CDownloadQueue::GetDownloadingFileCount() const
{
	wxMutexLocker lock(m_mutex);

	uint16 count = 0;
	for (FileQueue::size_type i = 0; i < m_filelist.size(); i++) {
		uint8 status = m_filelist[i]->GetStatus();
		if (status == PS_READY || status == PS_EMPTY) {
			count++;
		}
	}

	return count;
}

uint16 CDownloadQueue::GetPausedFileCount() const
{
	wxMutexLocker lock(m_mutex);

	uint16 count = 0;
	for (FileQueue::size_type i = 0; i < m_filelist.size(); i++) {
		if (m_filelist[i]->GetStatus() == PS_PAUSED) {
			count++;
		}
	}

	return count;
}

void CDownloadQueue::CheckDiskspace(const CPath &path, bool probe)
{
	const uint64 curTick = ::GetTickCount64();
	if (curTick - m_lastDiskCheck < DISKSPACERECHECKTIME) {
		return;
	}

	m_lastDiskCheck = curTick;

	uint64 min = 0;
	// Check if the user has set an explicit limit
	if (thePrefs::IsCheckDiskspaceEnabled()) {
		min = thePrefs::GetMinFreeDiskSpace();
	}

	// The very least acceptable diskspace is a single PART
	if (min < PARTSIZE) {
		min = PARTSIZE;
	}

	// Probed at startup, before EC listens. While running, the free-space thread's sample: a
	// probe here would block the main thread on a busy or hung mount. None (failed, or stuck on
	// the mount): decide nothing this round.
	const sint64 sampled =
		probe ? CPath::GetFreeSpaceAt(path)
		      : (theApp->freeSpaceThread ? theApp->freeSpaceThread->SampledFreeSpace(path)
						 : FREE_SPACE_UNKNOWN);
	if (sampled < 0) {
		return;
	}
	const uint64 free = static_cast<uint64>(sampled);
	if (free < min) {
		const wxString partition = path.GetRaw();
		CUserEvents::ProcessEvent(CUserEvents::OutOfDiskSpace, partition.wx_str());
	}

	CDiskSpaceResumeBudget resumeBudget(free, min);
	// Reserve the remaining space for active downloads on every check, including
	// files resumed by an earlier check that have not received any data yet.
	for (CPartFile *file : m_filelist) {
		switch (file->GetStatus()) {
		case PS_PAUSED:
		case PS_INSUFFICIENT:
		case PS_ERROR:
		case PS_COMPLETING:
		case PS_COMPLETE:
			continue;
		}

		const uint64 needed = file->GetNeededSpace();
		if (file->GetStatus() != PS_ERROR) {
			resumeBudget.Charge(needed);
		}
	}

	for (FileQueue::size_type i = 0; i < m_filelist.size(); ++i) {
		CPartFile *file = m_filelist[i];

		switch (file->GetStatus()) {
		case PS_ERROR:
		case PS_COMPLETING:
		case PS_COMPLETE:
			continue;
		}

		if (free >= min && file->GetInsufficient()) {
			const uint64 needed = file->GetNeededSpace();
			// GetNeededSpace can mark the file as erroneous on an I/O failure.
			if (file->GetStatus() != PS_ERROR && resumeBudget.Fits(needed)) {
				file->ResumeFile();
				if (!file->GetInsufficient()) {
					resumeBudget.Charge(needed);
				}
			}
		} else if (free < min && !file->IsPaused()) {
			file->PauseFile(true);
		}
	}
}

void CDownloadQueue::SendGlobGetSourcesUDPPacket(CMemFile &data, CServer *server)
{
	CPacket packet(data,
		OP_EDONKEYPROT,
		((server->GetUDPFlags() & SRV_UDPFLG_EXT_GETSOURCES2) ? OP_GLOBGETSOURCES2
								      : OP_GLOBGETSOURCES));

	theStats::AddUpOverheadServer(packet.GetPacketSize());
	theApp->serverconnect->SendUDPPacket(&packet, server, false);
}

void CDownloadQueue::AddToResolve(const CMD4Hash &fileid,
	const wxString &pszHostname,
	uint16 port,
	const wxString &hash,
	uint8 cryptoptions)
{
	// double checking
	if (!GetFileByID(fileid)) {
		return;
	}

	wxMutexLocker lock(m_mutex);

	Hostname_Entry entry = { fileid, pszHostname, port, hash, cryptoptions };
	m_toresolve.push_front(entry);

	if (m_toresolve.size() == 1) {
		// Check if it is a simple dot address
		uint32 ip = StringIPtoUint32(pszHostname);

		if (ip) {
			OnHostnameResolved(ip);
		} else {
			CAsyncDNS *dns = new CAsyncDNS(pszHostname, DNS_SOURCE, theApp);

			if ((dns->Create() != wxTHREAD_NO_ERROR) || (dns->Run() != wxTHREAD_NO_ERROR)) {
				dns->Delete();
				m_toresolve.pop_front();
			}
		}
	}
}

void CDownloadQueue::OnHostnameResolved(uint32 ip)
{
	wxMutexLocker lock(m_mutex);

	wxASSERT(m_toresolve.size());

	Hostname_Entry resolved = m_toresolve.front();
	m_toresolve.pop_front();

	if (ip) {
		CPartFile *file = GetFileByID(resolved.fileid);
		if (file) {
			CMemFile sources(1 + 4 + 2);
			sources.WriteUInt8(1); // No. Sources
			sources.WriteUInt32(ip);
			sources.WriteUInt16(resolved.port);
			sources.WriteUInt8(resolved.cryptoptions);
			if (resolved.cryptoptions & 0x80) {
				wxASSERT(!resolved.hash.IsEmpty());
				CMD4Hash sourcehash;
				sourcehash.Decode(resolved.hash);
				sources.WriteHash(sourcehash);
			}
			sources.Seek(0, wxFromStart);

			file->AddSources(sources, 0, 0, SF_LINK, true);
		}
	} else {
		AddDebugLogLineN(logDownloadQueue,
			CFormat("Dropped source %s:%u of a link: the host did not resolve") %
				resolved.strHostname % resolved.port);
	}

	while (!m_toresolve.empty()) {
		Hostname_Entry entry = m_toresolve.front();

		// Check if it is a simple dot address
		uint32 tmpIP = StringIPtoUint32(entry.strHostname);

		if (tmpIP) {
			OnHostnameResolved(tmpIP);
		} else {
			CAsyncDNS *dns = new CAsyncDNS(entry.strHostname, DNS_SOURCE, theApp);

			if ((dns->Create() != wxTHREAD_NO_ERROR) || (dns->Run() != wxTHREAD_NO_ERROR)) {
				dns->Delete();
				m_toresolve.pop_front();
			} else {
				break;
			}
		}
	}
}

bool CDownloadQueue::AddLink(const wxString &link, uint32 category)
{
	wxString uri(link);

	if (CMagnetURI::IsMagnet(link)) {
		uri = CMagnetED2KConverter(link);
		if (uri.empty()) {
			AddLogWarningC(CFormat(_("Cannot convert magnet link to eD2k: %s")) % link);
			return false;
		}
	}

	if (uri.Left(7).IsSameAs("ed2k://", false)) {
		return AddED2KLink(uri, category);
	} else {
		AddLogWarningC(CFormat(_("Unknown protocol of link: %s")) % link);
		return false;
	}
}

void CDownloadQueue::AddLinks(const wxArrayString &links, uint32 category)
{
	unsigned failed = 0;
	for (size_t i = 0; i < links.GetCount(); ++i) {
		if (!AddLink(links[i], category)) {
			++failed;
		}
	}
	if (failed == 0) {
		return;
	}
	const wxString msg = CFormat(wxPLURAL("Could not add %u link (see log for details).",
				     "Could not add %u links (see log for details).",
				     failed)) %
			     failed;
	// Called from the core tick by the ED2KLinks poll.
	theApp->ShowAlertLater(msg, _("ERROR"), wxOK | wxICON_ERROR);
}

bool CDownloadQueue::AddED2KLink(const wxString &link, uint32 category)
{
	wxASSERT(!link.IsEmpty());
	wxString URI = link;

	// Need the links to end with /, otherwise CreateLinkFromUrl crashes us.
	if (URI.Last() != '/') {
		URI += "/";
	}

	try {
		CScopedPtr<CED2KLink> uri(CED2KLink::CreateLinkFromUrl(URI));

		return AddED2KLink(uri.get(), category);
	} catch (const wxString &err) {
		AddLogErrorC(CFormat(_("Invalid eD2k link! ERROR: %s")) % err);
	}

	return false;
}

bool CDownloadQueue::AddED2KLink(const CED2KLink *link, uint32 category)
{
	switch (link->GetKind()) {
	case CED2KLink::kFile:
		return AddED2KLink(dynamic_cast<const CED2KFileLink *>(link), category);

	case CED2KLink::kServer:
		return AddED2KLink(dynamic_cast<const CED2KServerLink *>(link));

	case CED2KLink::kServerList:
		return AddED2KLink(dynamic_cast<const CED2KServerListLink *>(link));

	default:
		return false;
	}
}

bool CDownloadQueue::AddED2KLink(const CED2KFileLink *link, uint32 category)
{
	CPartFile *file = NULL;
	if (IsFileExisting(link->GetHashKey(), link->GetName())) {
		if ((file = GetFileByID(link->GetHashKey())) == NULL) {
			return false;
		}
	} else {
		if (link->GetSize() > OLD_MAX_FILE_SIZE) {
			if (!PlatformSpecific::CanFSHandleLargeFiles(thePrefs::GetTempDir())) {
				AddLogWarningC(_("Filesystem for Temp directory cannot handle large files."));
				return false;
			} else if (!PlatformSpecific::CanFSHandleLargeFiles(
					   theApp->glob_prefs->GetCatPath(category))) {
				AddLogWarningC(
					_("Filesystem for Incoming directory cannot handle large files."));
				return false;
			}
		}

		file = new CPartFile(link);

		if (file->GetStatus() == PS_ERROR) {
			delete file;
			return false;
		}

		AddDownload(file, thePrefs::AddNewFilesPaused(), category);
	}

	if (link->HasValidAICHHash()) {
		CAICHHashSet *hashset = file->GetAICHHashset();

		if (!hashset->HasValidMasterHash() || (hashset->GetMasterHash() != link->GetAICHHash())) {
			hashset->SetMasterHash(link->GetAICHHash(), AICH_VERIFIED);
			file->MarkMetDirty();
			hashset->FreeHashSet();
		}
	}

	const CED2KFileLink::CED2KLinkSourceList &list = link->m_sources;
	CED2KFileLink::CED2KLinkSourceList::const_iterator it = list.begin();
	for (; it != list.end(); ++it) {
		AddToResolve(link->GetHashKey(), it->addr, it->port, it->hash, it->cryptoptions);
	}

	return true;
}

bool CDownloadQueue::AddED2KLink(const CED2KServerLink *link)
{
	CServer *server = new CServer(link->GetPort(), Uint32toStringIP(link->GetIP()));

	server->SetListName(Uint32toStringIP(link->GetIP()));

	if (!theApp->AddServer(server, true)) {
		delete server;
		return false;
	}
	return true;
}

bool CDownloadQueue::AddED2KLink(const CED2KServerListLink *link)
{
	theApp->serverlist->UpdateServerMetFromURL(link->GetAddress());

	return true;
}

void CDownloadQueue::ObserverAdded(ObserverType *o)
{
	CObservableQueue<CPartFile *>::ObserverAdded(o);

	EventType::ValueList list;

	{
		wxMutexLocker lock(m_mutex);
		list.reserve(m_filelist.size());
		list.insert(list.begin(), m_filelist.begin(), m_filelist.end());
	}

	NotifyObservers(EventType(EventType::INITIAL, &list), o);
}

// TAG_ENCRYPTION: the crypt and callback bits, and the NAT-T bits eMuleAI and eMuleQt set there.
static void SetKadSourceConnectOptions(CUpDownClient &source, uint8_t connectOptions)
{
	const uint8_t natT =
		source.SetSourceConnectOptions(connectOptions, EConnectOptionsOrigin::KadSourceRecord, true);
	if (natT == 0) {
		return;
	}
	const char *names = natT == 0xC0 ? "uTP and QUIC" : natT == 0x80 ? "uTP" : "QUIC";
	AddDebugLogLineN(logKadSearch,
		CFormat("Kad source %s declares NAT-T over %s") % source.GetUserHash().Encode() % names);
}

//! A Kad result's source, before its connect options.
static CUpDownClient *NewKadSource(
	const SKadSourceResult &result, const Kademlia::CUInt128 &contactID, CPartFile *file)
{
	CUpDownClient *source =
		new CUpDownClient(result.tcpPort, KadSourceUserID(result), 0, 0, file, false, true);
	source->SetSourceFrom(SF_KADEMLIA);
	SSourceRecord record = source->SourceRecord();
	ApplyKadSourceResult(record, result);
	source->ApplySourceRecord(record);
	uint8_t cID[16];
	contactID.ToByteArray(cID);
	source->SetUserHash(CMD4Hash(cID));
	return source;
}

void CDownloadQueue::KademliaSearchFile(uint32_t searchID,
	const Kademlia::CUInt128 *pcontactID,
	const Kademlia::CUInt128 *pbuddyID,
	uint8_t type,
	uint32_t ip,
	uint16_t tcp,
	uint16_t udp,
	uint32_t buddyip,
	uint16_t buddyport,
	uint8_t byCryptOptions,
	const CNetworkAddress &publishedIPv6,
	uint8_t pointerVersion)
{
	AddDebugLogLineN(logKadSearch, CFormat("Search result sources (type %i)") % type);

	// Safety measure to make sure we are looking for these sources
	CPartFile *temp = GetFileByKadFileSearchID(searchID);
	if (!temp) {
		AddDebugLogLineN(logKadSearch, "This is not the file we're looking for...");
		return;
	}

	// Do we need more sources?
	if (!(!temp->IsStopped() && thePrefs::GetMaxSourcePerFile() > temp->GetSourceCount())) {
		AddDebugLogLineN(logKadSearch, "No more sources needed for this file");
		return;
	}

	uint32_t ED2KID = wxUINT32_SWAP_ALWAYS(ip);

	if (theApp->ipfilter->IsFiltered(ED2KID)) {
		AddDebugLogLineN(logKadSearch, "Source ip got filtered");
		AddDebugLogLineN(logIPFilter,
			CFormat("IPfiltered source IP=%s received from Kademlia") % Uint32toStringIP(ED2KID));
		return;
	}

	// Only where we would contact the source at this address: by TCP, or by UDP for a direct callback.
	// Any other can be a client that shares our IP. Our own record is refused by its hash.
	const Kademlia::CPrefs *kadPrefs = Kademlia::CKademlia::GetPrefs();
	const uint16_t verifiedPort = kadPrefs->GetVerifiedExternKadPort();
	const uint16_t ourUdpPort = verifiedPort ? verifiedPort : kadPrefs->GetInternKadPort();
	const bool contactedThere = type == 1 || type == 4 || (type == 6 && udp == ourUdpPort);
	if (contactedThere && tcp == thePrefs::GetPort() &&
		(ip == Kademlia::CKademlia::GetIPAddress() || ED2KID == theApp->GetED2KID())) {
		AddDebugLogLineN(logKadSearch, "Trying to add myself as source, ignore");
		return;
	}

#ifdef ENABLE_IPV6
	SKadSourceFacts facts;
	facts.sourceType = type;
	facts.publishedIPv6 = publishedIPv6;
	facts.carriesBuddy = buddyip != 0 || buddyport != 0;
	facts.ourHelloID = theApp->GetID();
	facts.ipv6Built = true;
	facts.familyPermitted = AddressFamilyPolicy::Permits(publishedIPv6);
	facts.proxyEnabled = thePrefs::GetProxyData()->m_proxyEnable;
	facts.haveLocalIPv6 = SelectedLocalIPv6().has_value();
	// IsFiltered() counts every match in the statistics, so it only sees an address we would dial.
	if (ShouldContactKadSourceOverIPv6(facts) && !theApp->ipfilter->IsFiltered(publishedIPv6)) {
		// No IPv4 address and no buddy: either would arm an IPv4 callback or a buddy UDP reask
		// whose answer cannot be matched to an IPv6 source.
		CUpDownClient *source = new CUpDownClient(tcp, 1, 0, 0, temp, false, true);
		source->SetSourceFrom(SF_KADEMLIA);
		source->SetKadPort(udp);
		uint8_t cID[16];
		pcontactID->ToByteArray(cID);
		source->SetUserHash(CMD4Hash(cID));
		source->SetUserAddress(publishedIPv6);
		SetKadSourceConnectOptions(*source, byCryptOptions);
		AddDebugLogLineN(logKadSearch,
			CFormat("Adding a firewalled source type %d on its IPv6 address [%s]:%u") % type %
				publishedIPv6.ToWxString() % tcp);
		CheckAndAddSource(temp, source);
		return;
	}
#endif

	SKadSourceResult result;
	result.type = type;
	result.ip = ip;
	result.tcpPort = tcp;
	result.udpPort = udp;
	CUpDownClient *ctemp = NULL;
	switch (type) {
	case 4:
	case 1: {
		// NonFirewalled users
		if (!tcp) {
			AddDebugLogLineN(logKadSearch,
				CFormat("Ignored source (IP=%s) received from Kademlia, no tcp port "
					"received") %
					Uint32toStringIP(ip));
			return;
		}
		if (!IsGoodIP(ED2KID, thePrefs::FilterLanIPs())) {
			AddDebugLogLineN(logKadSearch, CFormat("%s got filtered") % Uint32toStringIP(ED2KID));
			AddDebugLogLineN(logIPFilter,
				CFormat("Ignored source (IP=%s) received from Kademlia, filtered") %
					Uint32toStringIP(ED2KID));
			return;
		}
		// Server IP and port are not actually sent or needed for HighID sources.
		ctemp = NewKadSource(result, *pcontactID, temp);
		break;
	}
	case 2: {
		// Don't use this type... Some clients will process it wrong..
		break;
	}
	case 5:
	case 3: {
		// A firewalled client connected to Kad only: a Kad user has only one buddy.
		pbuddyID->ToByteArray(result.buddyID.data());
		result.buddyIP = buddyip;
		result.buddyPort = buddyport;
		// A marked record has a pointer behind it, published from the IP the storer recorded.
		result.pointer = pointerVersion == KAD_POINTER_VERSION;
		ctemp = NewKadSource(result, *pcontactID, temp);
		break;
	}
	case 6: {
		// firewalled source which supports direct UDP callback
		// While we are firewalled too, the stock callback would dial our TCP: the source is kept
		// only when it declares a NAT-T transport we serve, and asked directly over it.
		if (theApp->IsFirewalled() &&
			!DirectNatT::KeepsType6WhileFirewalled(byCryptOptions,
				theApp->clientudp ? theApp->clientudp->ServedNatTTransports() : 0)) {
			break;
		}

		if ((byCryptOptions & 0x08) == 0) {
			AddDebugLogLineN(logKadSearch,
				CFormat("Received Kad source type 6 (direct callback) which has the direct "
					"callback flag not set (%s)") %
					Uint32toStringIP(ED2KID));
			break;
		}

		ctemp = NewKadSource(result, *pcontactID, temp);
		break;
	}
	case 7: {
		// The IPv6 route above was refused. FT_SOURCEIP must not be dialled, but the pointer route
		// names the buddy to ask once the source has one (#2513, emule-qt ipv6-spec §5.6.1).
		if (pointerVersion == KAD_POINTER_VERSION && thePrefs::IsKadBuddyPointerEnabled()) {
			result.pointer = true;
			ctemp = NewKadSource(result, *pcontactID, temp);
			break;
		}
		AddDebugLogLineN(logKadSearch,
			CFormat("Ignored Kad source type 7 with no usable route (%s)") %
				Uint32toStringIP(ED2KID));
		break;
	}
	}

	if (ctemp) {
		SetKadSourceConnectOptions(*ctemp, byCryptOptions);
#ifdef ENABLE_IPV6
		if (ShouldKeepKadSourceIPv6AsLastResort(facts)) {
			ctemp->SetLastResortIPv6(publishedIPv6);
		}
#endif

		AddDebugLogLineN(logKadSearch,
			CFormat("Happily adding a source (%s) type %d") %
				Uint32_16toStringIP_Port(ED2KID, ctemp->GetUserPort()) % type);
		CheckAndAddSource(temp, ctemp);
	}
}

CPartFile *CDownloadQueue::GetFileByKadFileSearchID(uint32 id) const
{
	wxMutexLocker lock(m_mutex);

	for (FileQueue::size_type i = 0; i < m_filelist.size(); ++i) {
		if (id == m_filelist[i]->GetKadFileSearchID()) {
			return m_filelist[i];
		}
	}

	return NULL;
}

bool CDownloadQueue::DoKademliaFileRequest()
{
	return ((::GetTickCount64() - lastkademliafilerequest) > KADEMLIAASKTIME);
}
// File_checked_for_headers
