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

#include "SharedFileList.h" // Interface declarations  // Do_not_auto_remove
#include "SharedDirWatcher.h"

#include "CompletedFileDeletion.h"
#include <algorithm>
#include <map>
#include <unordered_set>

#include <protocol/Protocols.h>
#include <protocol/kad/Constants.h>
#include <tags/FileTags.h>

#include <wx/log.h> // Needed for wxLogNull
#include <wx/utils.h>

#include "Packet.h"           // Needed for CPacket
#include "MemFile.h"          // Needed for CMemFile
#include "ServerConnect.h"    // Needed for CServerConnect
#include "KnownFileList.h"    // Needed for CKnownFileList
#include "ThreadTasks.h"      // Needed for CThreadScheduler and CHasherTask
#include "MediaProbe.h"       // Needed for MediaProbe::DetectedPath
#include "MediaProbeThread.h" // Needed for CMediaProbeThread (media probe queue)
#include "OtherFunctions.h"   // Needed for GetED2KFileTypeID / ED2KFT_* (MaybeScheduleMediaProbe)
#include "ThreadScheduler.h"  // Needed for CThreadScheduler::GetPendingCount (bulk probe logging)
#include "Preferences.h"      // Needed for thePrefs
#include "UploadQueue.h"
#include "ServerSocket.h"
#include "DownloadQueue.h" // Needed for CDownloadQueue
#include "amule.h"         // Needed for theApp
#include "PartFile.h"      // Needed for PartFile
#include "Server.h"        // Needed for CServer
#include "ServerList.h"    // Needed for live UDP publication limits
#include "Statistics.h"    // Needed for theStats
#include "Logger.h"
#include <common/Format.h>
#include <common/FileFunctions.h>
#include "GuiEvents.h"  // Needed for Notify_*
#include "SHAHashSet.h" // Needed for CAICHHash

#include "kademlia/kademlia/Kademlia.h"
#include "kademlia/kademlia/Search.h"
#include "kademlia/routing/RoutingZone.h"
#include "ClientList.h"
#include "updownclient.h"                        // Needed for CUpDownClient (buddy route)
#include "KadCallbackPolicy.h"                   // Needed for the Kad publish policies
#include "kademlia/kademlia/UDPFirewallTester.h" // Needed for CUDPFirewallTester
#include "KadKeywordPublishTimes.h"              // Needed for KadKeywordPublishTimes::Times
#ifdef ENABLE_IPV6
#include "AdvertisedIPv6.h" // Needed for AdvertisedIPv6ForPeers
#endif

#include <vector>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

// A vector: a deque allocates about 600 bytes per keyword however few files it holds.
typedef std::vector<CKnownFile *> KnownFileArray;

// m_pathIndex key canonicalization. macOS hands the same filename to different subsystems
// in different Unicode normalization forms: known.met / download names arrive decomposed
// (NFD) while FSEvents can report the very same path composed (NFC), and a file's CREATE
// and DELETE events may even disagree. A plain map keyed on the raw path string therefore
// misses when the lookup form differs from the stored form, so a completed download with
// an accented name never auto-unshares on delete. Fold every key to NFC so all variants
// of one name collapse to a single entry. Off macOS filenames are opaque byte strings
// with no OS-level normalization, so this is identity.
static wxString NormalizePathKey(const wxString &path)
{
#ifdef __APPLE__
	const wxScopedCharBuffer utf8 = path.utf8_str();
	if (utf8.data() == NULL || utf8.length() == 0) {
		return path;
	}
	CFStringRef s = CFStringCreateWithBytes(kCFAllocatorDefault,
		(const UInt8 *)utf8.data(),
		(CFIndex)utf8.length(),
		kCFStringEncodingUTF8,
		false);
	if (s == NULL) {
		return path;
	}
	CFMutableStringRef mut = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, s);
	CFRelease(s);
	if (mut == NULL) {
		return path;
	}
	CFStringNormalize(mut, kCFStringNormalizationFormC);
	const CFIndex maxLen =
		CFStringGetMaximumSizeForEncoding(CFStringGetLength(mut), kCFStringEncodingUTF8) + 1;
	std::vector<char> buf((size_t)maxLen);
	const Boolean ok = CFStringGetCString(mut, buf.data(), maxLen, kCFStringEncodingUTF8);
	CFRelease(mut);
	return ok ? wxString::FromUTF8(buf.data()) : path;
#else
	return path;
#endif
}

///////////////////////////////////////////////////////////////////////////////
// CPublishKeyword

class CPublishKeyword
{
public:
	CPublishKeyword(const wxString &rstrKeyword)
	{
		m_strKeyword = rstrKeyword;
		// min. keyword char is allowed to be < 3 in some cases (see also 'CSearchManager::getWords')
		// ASSERT( rstrKeyword.GetLength() >= 3 );
		wxASSERT(!rstrKeyword.IsEmpty());
		KadGetKeywordHash(rstrKeyword, &m_nKadID);
		SetNextPublishTime(0);
		SetPublishedCount(0);
	}

	const Kademlia::CUInt128 &GetKadID() const { return m_nKadID; }
	const wxString &GetKeyword() const { return m_strKeyword; }
	int GetRefCount() const { return m_aFiles.size(); }
	const KnownFileArray &GetReferences() const { return m_aFiles; }

	uint32 GetNextPublishTime() const { return m_tNextPublishTime; }
	void SetNextPublishTime(uint32 tNextPublishTime) { m_tNextPublishTime = tNextPublishTime; }

	uint32 GetPublishedCount() const { return m_uPublishedCount; }
	void SetPublishedCount(uint32 uPublishedCount) { m_uPublishedCount = uPublishedCount; }
	void IncPublishedCount() { m_uPublishedCount++; }

	bool AddRef(CKnownFile *pFile)
	{
		if (std::find(m_aFiles.begin(), m_aFiles.end(), pFile) != m_aFiles.end()) {
			wxFAIL;
			return false;
		}
		m_aFiles.push_back(pFile);
		return true;
	}

	int RemoveRef(CKnownFile *pFile)
	{
		KnownFileArray::iterator it = std::find(m_aFiles.begin(), m_aFiles.end(), pFile);
		if (it != m_aFiles.end()) {
			m_aFiles.erase(it);
		}
		return m_aFiles.size();
	}

	void RotateReferences(unsigned iRotateSize)
	{
		wxCHECK_RET(m_aFiles.size(), "RotateReferences: Rotating empty array");

		unsigned shift = (iRotateSize % m_aFiles.size());
		std::rotate(m_aFiles.begin(), m_aFiles.begin() + shift, m_aFiles.end());
	}

protected:
	wxString m_strKeyword;
	Kademlia::CUInt128 m_nKadID;
	uint32 m_tNextPublishTime;
	uint32 m_uPublishedCount;
	KnownFileArray m_aFiles;
};

///////////////////////////////////////////////////////////////////////////////
// CPublishKeywordList

class CPublishKeywordList
{
public:
	CPublishKeywordList();
	~CPublishKeywordList();

	void AddKeyword(const wxString &keyword, CKnownFile *file);
	void AddKeywords(CKnownFile *pFile);
	void RemoveKeyword(const wxString &keyword, CKnownFile *file);
	void RemoveKeywords(CKnownFile *pFile);
	void RemoveAllKeywords();

	int GetCount() const { return m_lstKeywords.size(); }

	CPublishKeyword *GetNextKeyword();
	void ResetNextKeyword();
	CPublishKeyword *Find(const wxString &keyword) { return FindKeyword(keyword); }
	template <typename Fn> void ForEach(Fn fn) const
	{
		for (const CPublishKeyword *keyword : m_lstKeywords) {
			fn(*keyword);
		}
	}

	void LoadPublishTimes(const CPath &path);
	void SavePublishTimes(const CPath &path) const;

	uint32 GetNextPublishTime() const { return m_tNextPublishKeywordTime; }
	void SetNextPublishTime(uint32 tNextPublishKeywordTime)
	{
		m_tNextPublishKeywordTime = tNextPublishKeywordTime;
	}

protected:
	// The list is the canonical container -- its insertion order is load-bearing for
	// GetNextKeyword()'s round-robin publish cursor (m_posNextKeyword), so it cannot be
	// replaced with a map.
	typedef std::list<CPublishKeyword *> CKeyWordList;
	CKeyWordList m_lstKeywords;
	CKeyWordList::iterator m_posNextKeyword;
	uint32 m_tNextPublishKeywordTime;

	// Secondary index: keyword string -> position in m_lstKeywords. Lets FindKeyword() do an
	// O(log N) lookup instead of a linear scan, collapsing AddKeywords()'s hot path on large
	// shared sets from O(N^2) to O(N log N). std::list iterators are stable across other
	// inserts/erases.
	std::map<wxString, CKeyWordList::iterator> m_keywordIndex;

	CPublishKeyword *FindKeyword(const wxString &rstrKeyword, CKeyWordList::iterator *ppos = NULL);

	// Saved times not yet taken by a keyword, keyed by keyword hash.
	KadKeywordPublishTimes::Times m_savedTimes;
};

CPublishKeywordList::CPublishKeywordList()
{
	ResetNextKeyword();
	SetNextPublishTime(0);
}

CPublishKeywordList::~CPublishKeywordList()
{
	RemoveAllKeywords();
}

CPublishKeyword *CPublishKeywordList::GetNextKeyword()
{
	if (m_posNextKeyword == m_lstKeywords.end()) {
		m_posNextKeyword = m_lstKeywords.begin();
		if (m_posNextKeyword == m_lstKeywords.end()) {
			return NULL;
		}
	}
	return *m_posNextKeyword++;
}

void CPublishKeywordList::ResetNextKeyword()
{
	m_posNextKeyword = m_lstKeywords.begin();
}

CPublishKeyword *CPublishKeywordList::FindKeyword(const wxString &rstrKeyword, CKeyWordList::iterator *ppos)
{
	std::map<wxString, CKeyWordList::iterator>::iterator idx = m_keywordIndex.find(rstrKeyword);
	if (idx == m_keywordIndex.end()) {
		return NULL;
	}
	if (ppos) {
		*ppos = idx->second;
	}
	return *(idx->second);
}

void CPublishKeywordList::AddKeyword(const wxString &keyword, CKnownFile *file)
{
	CPublishKeyword *pubKw = FindKeyword(keyword);
	if (pubKw == NULL) {
		pubKw = new CPublishKeyword(keyword);
		const auto saved = m_savedTimes.find(pubKw->GetKadID());
		if (saved != m_savedTimes.end()) {
			pubKw->SetNextPublishTime(saved->second);
			m_savedTimes.erase(saved);
		}
		m_lstKeywords.push_back(pubKw);
		CKeyWordList::iterator it = m_lstKeywords.end();
		--it;
		m_keywordIndex[keyword] = it;
		SetNextPublishTime(0);
	}
	pubKw->AddRef(file);
}

void CPublishKeywordList::AddKeywords(CKnownFile *pFile)
{
	const Kademlia::WordList &wordlist = pFile->GetKadKeywords();

	Kademlia::WordList::const_iterator it;
	for (it = wordlist.begin(); it != wordlist.end(); ++it) {
		AddKeyword(*it, pFile);
	}
}

void CPublishKeywordList::RemoveKeyword(const wxString &keyword, CKnownFile *file)
{
	CKeyWordList::iterator pos;
	CPublishKeyword *pubKw = FindKeyword(keyword, &pos);
	if (pubKw != NULL) {
		if (pubKw->RemoveRef(file) == 0) {
			if (pos == m_posNextKeyword) {
				++m_posNextKeyword;
			}
			m_lstKeywords.erase(pos);
			m_keywordIndex.erase(keyword);
			delete pubKw;
			SetNextPublishTime(0);
		}
	}
}

void CPublishKeywordList::RemoveKeywords(CKnownFile *pFile)
{
	const Kademlia::WordList &wordlist = pFile->GetKadKeywords();
	Kademlia::WordList::const_iterator it;
	for (it = wordlist.begin(); it != wordlist.end(); ++it) {
		RemoveKeyword(*it, pFile);
	}
}

void CPublishKeywordList::RemoveAllKeywords()
{
	DeleteContents(m_lstKeywords);
	m_keywordIndex.clear();
	ResetNextKeyword();
	SetNextPublishTime(0);
}

namespace
{
CPath KeywordPublishTimesPath()
{
	return CPath(thePrefs::GetConfigDir() + KadKeywordPublishTimes::FileName);
}
} // namespace

void CPublishKeywordList::LoadPublishTimes(const CPath &path)
{
	CFile file;
	if (!path.FileExists() || !file.Open(path)) {
		return;
	}
	if (!KadKeywordPublishTimes::Read(file, time(nullptr), m_savedTimes)) {
		AddDebugLogLineN(logKnownFiles,
			CFormat("%s is damaged or newer; keeping what was read") %
				KadKeywordPublishTimes::FileName);
	}
}

void CPublishKeywordList::SavePublishTimes(const CPath &path) const
{
	const uint32 now = time(nullptr);
	KadKeywordPublishTimes::Times times;
	// Keep saved times whose files are not shared now; they may come back.
	for (const auto &saved : m_savedTimes) {
		if (saved.second > now) {
			times.insert(saved);
		}
	}
	for (const CPublishKeyword *keyword : m_lstKeywords) {
		if (keyword->GetNextPublishTime() > now) {
			times[keyword->GetKadID()] = keyword->GetNextPublishTime();
		}
	}
	CFile file(path, CFile::write_safe);
	if (!file.IsOpened()) {
		return;
	}
	try {
		KadKeywordPublishTimes::Write(file, times);
		if (!file.Close()) {
			throw CIOFailureException(
				wxString("Cannot commit ") + KadKeywordPublishTimes::FileName);
		}
	} catch (const CIOFailureException &e) {
		AddLogErrorC(CFormat(_("Error while saving %s file: %s")) % KadKeywordPublishTimes::FileName %
			     e.what());
	}
}

// Starts the publish of a due keyword. Returns false when it cannot start now: a lookup for it
// is running, its nodes reported high load, or it has no complete files.
static bool StartKeywordPublish(CPublishKeyword *pPubKw, uint32 now)
{
	Kademlia::CSearch *pSearch = Kademlia::CSearchManager::PrepareLookup(
		Kademlia::CSearch::STOREKEYWORD, false, pPubKw->GetKadID());
	if (!pSearch) {
		return false;
	}
	// Shows the keyword in the GUI.
	pSearch->SetFileName(pPubKw->GetKeyword());

	const KnownFileArray &aFiles = pPubKw->GetReferences();
	uint32 count = 0;
	for (unsigned int f = 0; f < aFiles.size(); ++f) {
		// Only publish complete files: someone else should have the full file to publish these
		// keywords. As a side effect this may help reduce people finding incomplete files on
		// the network.
		if (!aFiles[f]->IsPartFile()) {
			count++;
			pSearch->AddFileID(Kademlia::CUInt128(aFiles[f]->GetFileHash().GetHash()));
			if (count > 150) {
				// Publish up to 150 files per keyword publish, then rotate the list.
				pPubKw->RotateReferences(f);
				break;
			}
		}
	}
	if (!count) {
		delete pSearch;
		return false;
	}
	const uint32 due = pPubKw->GetNextPublishTime();
	pPubKw->SetNextPublishTime(now + KADEMLIAREPUBLISHTIMEK);
	pPubKw->IncPublishedCount();
	Kademlia::CSearchManager::StartSearch(pSearch);
	// due_ago -1: never published here, or no saved due time after a restart.
	AddDebugLogLineN(logKadPublish,
		CFormat("Kad keyword publish attempt: target=%s files=%u due_ago=%d") %
			pPubKw->GetKadID().ToHexString() % count % (due ? static_cast<int>(now - due) : -1));
	return true;
}

CSharedFileList::CSharedFileList(CKnownFileList *in_filelist)
{
	filelist = in_filelist;
	reloading = false;
	m_lastPublishED2K = 0;
	m_lastPublishED2KFlag = true;
	/* Kad Stuff */
	m_keywords = new CPublishKeywordList;
	m_keywords->LoadPublishTimes(KeywordPublishTimesPath());
	m_lastPublishKadSrc = 0;
	m_lastPublishKadNotes = 0;
	m_currFileKey = 0;
	m_dirWatcher = NULL;
}

CSharedFileList::~CSharedFileList()
{
	delete m_dirWatcher;
	delete m_keywords;
}

void CSharedFileList::EnableDirectoryWatcher(bool enable)
{
	if (enable) {
		if (!m_dirWatcher) {
			m_dirWatcher = new CSharedDirWatcher(this);
		}
		m_dirWatcher->Enable();
	} else if (m_dirWatcher) {
		m_dirWatcher->Disable();
	}
}

// Never shared, whatever the folder list says: the user's home folder, the config folder and
// Temp, which holds the downloads' .part and .part.met files. Keyed as IsSameDir() compares.
static std::set<wxString> ReservedDirKeys()
{
	return { CPath(wxGetHomeDir()).GetDirKey(),
		CPath(thePrefs::GetConfigDir()).GetDirKey(),
		thePrefs::GetTempDir().GetDirKey() };
}

static bool IsReservedDir(const CPath &dir)
{
	return ReservedDirKeys().count(dir.GetDirKey()) > 0;
}

void CSharedFileList::FindSharedFiles(const ReloadYieldCb &yieldCb, bool &aborted)
{
	/* Abort loading if we are shutting down. */
	if (theApp->IsOnShutDown()) {
		return;
	}

	// Reload the shared-folder lists
	// Reading the folder trees can take as long as the walk, so the caller is given its turn there too.
	theApp->glob_prefs->ReloadSharedFolders(
		yieldCb ? std::function<void()>([&yieldCb] { yieldCb(0); }) : nullptr);
	// The watcher can run in the walk's yields, and Refresh() comes only after the walk.
	if (m_dirWatcher) {
		m_dirWatcher->InvalidateSharedDirKeys();
	}

	// Create a list of all shared paths and weed out duplicates.
	std::list<CPath> sharedPaths;

	// Global incoming dir and all category incoming directories are automatically shared.
	sharedPaths.push_back(thePrefs::GetIncomingDir());
	for (unsigned int i = 1; i < theApp->glob_prefs->GetCatCount(); ++i) {
		sharedPaths.push_back(theApp->glob_prefs->GetCatPath(i));
	}

	const thePrefs::PathList &shared = theApp->glob_prefs->shareddir_list;
	sharedPaths.insert(sharedPaths.end(), shared.begin(), shared.end());

	sharedPaths.sort();
	sharedPaths.unique();

	StartWalk(sharedPaths);

	// All part files are automatically shared.
	for (uint32 i = 0; i < theApp->downloadqueue->GetFileCount(); ++i) {
		CPartFile *file = theApp->downloadqueue->GetFileByIndex(i);

		if (file->GetStatus(true) == PS_READY) {
			AddLogLineNS(
				CFormat(_("Adding file %s to shares")) % file->GetFullName().GetPrintable());
			DisplaceUnconfirmed(file);
			AddFile(file);
		}
	}

	filelist->PrepareIndex();
	// Gathering is done in the foreground and can be slowed down severely by parallel background hashing.
	// So just store the hashing tasks for now.
	TaskList hashTasks;
	size_t scanned = 0;
	size_t excluded = 0;
	for (std::list<CPath>::iterator it = sharedPaths.begin(); it != sharedPaths.end(); ++it) {
		AddFilesFromDirectory(*it, hashTasks, yieldCb, scanned, excluded, aborted);
		if (aborted) {
			break;
		}
	}
	filelist->ReleaseIndex();
	FinishWalk(aborted);

	// Now that the shared files are gathered feed the hashing tasks to the scheduler to start hashing.
	unsigned addedFiles = 0;
	for (TaskList::iterator it = hashTasks.begin(); it != hashTasks.end(); ++it) {
		if (CThreadScheduler::AddTask(*it)) {
			addedFiles++;
		}
	}
	// Accepted tasks only, matching what the old "%i unknown" suffix counted.
	m_discoveredNewFiles += addedFiles;

	// One unconditional summary. The new-file count used to ride along as a suffix here, in
	// one of two mutually exclusive variants, and only for this route -- the watcher reported
	// nothing at all. It now has its own line, emitted from Process() for both routes.
	AddLogLineN(
		CFormat(wxPLURAL("Found %i known shared file", "Found %i known shared files", GetCount())) %
		GetCount());

	if (addedFiles == 0) {
		// Make sure the AICH hashes are up to date. This is the startup sync run once the
		// shared/known list is authoritative, so it opts into the orphan-prune (drop
		// known2_64.met entries no longer owned by any known file). Post-hashing syncs
		// deliberately do not prune -- see CAICHSyncTask.
		CThreadScheduler::AddTask(new CAICHSyncTask(true));
	}

	if (excluded > 0) {
		AddLogLineN(CFormat(wxPLURAL("Excluded %i file from sharing by filter",
				    "Excluded %i files from sharing by filter",
				    excluded)) %
			    excluded);
	}
}

void CSharedFileList::StartWalk(const std::list<CPath> &sharedPaths)
{
	const std::set<wxString> reservedDirKeys = ReservedDirKeys();
	std::set<wxString> walkedDirKeys;
	for (const CPath &path : sharedPaths) {
		const wxString key = path.GetDirKey();
		if (reservedDirKeys.count(key) == 0) {
			walkedDirKeys.insert(key);
		}
	}

	// The previous list stays shared until the walk ends. The daemon answers peers during the
	// walk (see KeepDaemonAnswering), so a file the walk has not reached yet must not read as
	// unshared to them, and a file the new settings no longer share must not stay shared.
	std::vector<CKnownFile *> unshared;
	{
		wxMutexLocker lock(list_mut);
		// One key per folder, not per file.
		std::unordered_map<wxString, bool> folderWalked;
		m_unconfirmed.clear();
		for (const auto &entry : m_Files_map) {
			CKnownFile *file = entry.second;
			// The walk shares the ready part files again, and FinishWalk() removes the others.
			bool keep = file->IsPartFile();
			if (!keep) {
				const wxString dir = file->GetFilePath().GetRaw();
				auto walked = folderWalked.find(dir);
				if (walked == folderWalked.end()) {
					const bool inList =
						walkedDirKeys.count(file->GetFilePath().GetDirKey()) > 0;
					walked = folderWalked.emplace(dir, inList).first;
				}
				keep = walked->second &&
				       !thePrefs::IsShareExcluded(file->GetFileName().GetPrintable());
			}
			if (keep) {
				m_unconfirmed.insert(file);
			} else {
				unshared.push_back(file);
			}
		}
		m_excludedNames.Clear();
		m_excludedNamesTruncated = false;
	}
	for (CKnownFile *file : unshared) {
		RemoveFile(file);
	}
}

// A walk starts from an empty list in effect: the entry it has not found again yet gives way
// to the copy it finds now, so the first copy found still wins.
void CSharedFileList::DisplaceUnconfirmed(const CKnownFile *file)
{
	CKnownFile *holder = nullptr;
	{
		wxMutexLocker lock(list_mut);
		const CKnownFileMap::const_iterator it = m_Files_map.find(file->GetFileHash());
		if (it != m_Files_map.end() && it->second != file && m_unconfirmed.count(it->second)) {
			holder = it->second;
		}
	}
	if (holder) {
		RemoveFile(holder);
	}
}

void CSharedFileList::FinishWalk(bool aborted)
{
	std::vector<CKnownFile *> gone;
	{
		wxMutexLocker lock(list_mut);
		// An aborted walk did not look for everything, so it keeps what it did not reach.
		if (!aborted) {
			for (const auto &entry : m_Files_map) {
				if (m_unconfirmed.count(entry.second)) {
					gone.push_back(entry.second);
				}
			}
		}
		m_unconfirmed.clear();
	}
	for (CKnownFile *file : gone) {
		RemoveFile(file);
	}

	// Rebuilt rather than trusted: RemoveFile erases only the key it recomputes, so a key left
	// behind by a path that changed under it would outlive its file (issue #1028).
	wxMutexLocker lock(list_mut);
	m_pathIndex.clear();
	for (const auto &entry : m_Files_map) {
		const CKnownFile *file = entry.second;
		m_pathIndex[NormalizePathKey(file->GetFilePath().JoinPaths(file->GetFileName()).GetRaw())] =
			entry.second;
	}
}

unsigned CSharedFileList::AddFilesFromDirectory(const CPath &directory,
	TaskList &hashTasks,
	const ReloadYieldCb &yieldCb,
	size_t &scanned,
	size_t &excluded,
	bool &aborted,
	bool incremental)
{
	if (IsReservedDir(directory)) {
		AddLogErrorC(CFormat(_("ERROR: Attempted to share %s")) % directory.GetPrintable());
		return 0;
	}

	if (!directory.DirExists()) {
		AddLogLineNS(
			CFormat(_("Shared directory not found, skipping: %s")) % directory.GetPrintable());

		return 0;
	}

	CDirIterator::FileType searchFor = CDirIterator::FileNoHidden;
	if (thePrefs::ShareHiddenFiles()) {
		searchFor = CDirIterator::File;
	}

	const int extraFlags = thePrefs::FollowSymlinksInShares() ? 0 : wxDIR_NO_FOLLOW;

	unsigned knownFiles = 0;
	unsigned addedFiles = 0;

	// Yield to the caller every kYieldEvery files so the UI stays responsive on big shared
	// trees. 256 balances progress-bar responsiveness (~4 updates/s on a 1 ms-per-file
	// machine) against the overhead of the callback itself.
#ifdef AMULE_DAEMON
	// The daemon pumps its event loop here to keep answering its control channel, and a client
	// needs several round trips just to log in, so it is yielded to much more often.
	constexpr size_t kYieldEvery = 16;
#else
	constexpr size_t kYieldEvery = 256;
#endif

	// Folders without files count too, or a run of them never yields.
	if (yieldCb && !yieldCb(scanned)) {
		aborted = true;
		return 0;
	}

	CDirIterator SharedDir(directory);
	if (!SharedDir.IsOpened()) {
		AddLogLineNS(
			CFormat(_("Shared directory not readable, skipping: %s")) % directory.GetPrintable());

		return 0;
	}

	for (CPath fname = SharedDir.GetFirstFile(searchFor, wxEmptyString, extraFlags); fname.IsOk();
		fname = SharedDir.GetNextFile()) {
		if (yieldCb && ++scanned % kYieldEvery == 0) {
			if (!yieldCb(scanned)) {
				aborted = true;
				return addedFiles;
			}
		} else if (!yieldCb) {
			++scanned;
		}

		switch (AddPathToShares(directory, fname, hashTasks, incremental)) {
		case kAddPathQueued:
			addedFiles++;
			break;
		case kAddPathKnown:
			if (incremental) {
				++m_attachedKnownFiles;
			}
			knownFiles++;
			break;
		case kAddPathAlreadyShared:
			knownFiles++;
			break;
		case kAddPathExcluded:
			excluded++;
			// The names are for the preview a full walk rebuilds; a folder update would add
			// them again on every pass.
			if (!incremental) {
				RecordExcludedName(fname.GetPrintable());
			}
			break;
		case kAddPathSkipped:
			break;
		}
	}

	// Debug only: an empty folder is normal when a tree is shared with its subfolders.
	if ((addedFiles == 0) && (knownFiles == 0)) {
		AddDebugLogLineN(logKnownFiles,
			CFormat("No shareable files found in directory: %s") % directory.GetPrintable());
	}

	return addedFiles;
}

// Per-path attach. Three outcomes: kAddPathSkipped -- broken link, zero size, stat
// failed; do nothing. kAddPathKnown -- matched a CKnownFile in known.met and was either
// newly attached to the shared list or already there. kAddPathQueued -- unknown file; a
// CHashingTask was pushed into hashTasks, and the shared-list attach happens later, when
// the hashing thread finishes and calls SafeAddKFile().
//
// Shared between the bulk directory walk and the incremental watcher path so the two
// agree on shareability rules.
CSharedFileList::AddPathResult CSharedFileList::AddPathToShares(
	const CPath &directory, const CPath &fname, TaskList &hashTasks, bool notifyGuiOnKnownAdd)
{
	CPath fullPath = directory.JoinPaths(fname);

	// User-configured name exclusion. Checked before touching the filesystem so an excluded
	// file costs a name match and nothing else. Applies identically to the bulk walk and the
	// incremental watcher path.
	if (thePrefs::IsShareExcluded(fname.GetPrintable())) {
		AddDebugLogLineN(logKnownFiles, CFormat("Excluded from shares by filter: %s") % fullPath);
		return kAddPathExcluded;
	}

	// Walks already skip links; the watcher reports one like any other new file.
	if (!thePrefs::FollowSymlinksInShares() && fullPath.IsLink()) {
		AddDebugLogLineN(logKnownFiles, CFormat("Not following link, skipping: %s") % fullPath);
		return kAddPathSkipped;
	}

	// One stat for all three answers. Asking separately -- exists, then modification time,
	// then size -- costs four filesystem round trips per file, and the size query opens the
	// file to measure it. Multiplied by the share, that was the larger half of a cold-cache
	// startup walk. A false here covers all three: a broken symlink, a non-regular file, or
	// permissions too strict to stat.
	time_t fdate;
	sint64 fsize;
	if (!fullPath.GetFileStat(fdate, fsize)) {
		AddDebugLogLineN(logKnownFiles,
			CFormat("Not a readable regular file (broken link, or permissions), skipping: %s") %
				fullPath);
		return kAddPathSkipped;
	}

	AddDebugLogLineN(logKnownFiles, CFormat("Found shared file: %s") % fullPath);

	if (fsize == 0) {
		AddDebugLogLineN(logKnownFiles, CFormat("Skip zero size file '%s'") % fullPath);
		return kAddPathSkipped;
	}

	CKnownFile *toadd = filelist->FindKnownFile(fname, fdate, fsize);
	if (toadd) {
		// Ask before stamping. SetFilePath is not a plain assignment -- it calls
		// MarkECChanged(), which hands the file a new EC generation and so pushes it into the
		// next INC_UPDATE. Stamping and then rolling back on a decline did that twice for a
		// net-zero path change, sending every duplicate-content file to every EC client as
		// "changed" on each reload.
		//
		// The obvious guard -- stamp only when the path differs -- would not have helped: a
		// decline with previousPath == directory is close to unreachable, since the watcher
		// route returns on an index hit before reaching here and the bulk walk visits each root
		// once.
		CKnownFile *sharedCopy = nullptr;
		bool unconfirmed = false;
		bool confirmed = false;
		{
			wxMutexLocker lock(list_mut);
			CKnownFileMap::const_iterator it = m_Files_map.find(toadd->GetFileHash());
			if (it != m_Files_map.end()) {
				sharedCopy = it->second;
				unconfirmed = m_unconfirmed.count(sharedCopy) > 0;
			}
			// Found again at the very path the previous walk stamped on it. Another spelling of
			// the folder takes the remove-and-add below, which stamps the new one.
			if (unconfirmed && sharedCopy == toadd &&
				toadd->GetFilePath().GetRaw() == directory.GetRaw()) {
				m_unconfirmed.erase(toadd);
				confirmed = true;
			}
		}
		if (confirmed) {
			// What AddFile and the code below would do for it after an emptied list.
			filelist->PromoteToCanonical(toadd);
			MaybeScheduleMediaProbe(toadd, MediaProbeMode::Normal, /*bulk=*/true);
			return kAddPathKnown;
		}
		if (unconfirmed) {
			// Not found again yet, so it does not count: the walk's first copy wins.
			RemoveFile(sharedCopy);
			sharedCopy = nullptr;
		}
		if (sharedCopy) {
			// A file moved to another shared folder can be seen at its new path before its old
			// path is gone from the share. Declining it then would leave it unshared once the
			// old path is removed.
			if (sharedCopy->IsPartFile() ||
				sharedCopy->GetFilePath().JoinPaths(sharedCopy->GetFileName()).FileExists()) {
				AddDebugLogLineN(
					logKnownFiles, CFormat("File already shared, skipping: %s") % fname);
				return kAddPathAlreadyShared;
			}
			AddDebugLogLineN(logKnownFiles,
				CFormat("Shared copy of '%s' is gone from disk, sharing it from %s") % fname %
					directory);
			RemoveFile(sharedCopy);
		}

		// Set the path BEFORE AddFile so the path index that AddFile maintains keys off the
		// file's current GetFilePath() rather than whatever stale path was stamped on the
		// CKnownFile by a previous shared-list membership.
		//
		// The rollback below still stands as the fallback for the check-then-insert race: the
		// membership test above drops the lock before AddFile retakes it, so a hashing task
		// completing in between can still make AddFile decline.
		const CPath previousPath = toadd->GetFilePath();
		toadd->SetFilePath(directory);
		if (AddFile(toadd)) {
			AddDebugLogLineN(logKnownFiles, CFormat("Added known file '%s' to shares") % fname);
			// This record matched a file we just saw on disk and it now owns the hash in the
			// shared list. Give it the hash in the known-file map too: that map keeps whichever
			// known.met entry loaded last, which for duplicated content can be a different
			// record -- and if that record's own copy has been deleted, every hash-keyed lookup
			// resolves to a path that cannot be opened. Called outside AddFile's lock on
			// purpose: nothing may enter knownfiles while holding the shared-list lock.
			filelist->PromoteToCanonical(toadd);
			// The bulk-Reload caller repaints the whole view once its walk finishes; the
			// incremental watcher caller has no such follow-up, so tell the GUI about this
			// freshly-shared file directly.
			if (notifyGuiOnKnownAdd) {
				Notify_SharedFilesShowFile(toadd);
			}
		} else {
			// The share set already holds this content, indexed under the path it was first
			// found at. Put the file back on that path: the stamp above would otherwise leave
			// GetFilePath() disagreeing with the index key, and nothing reconciles them. That
			// skew is not cosmetic -- RemoveFile erases by a key it recomputes from
			// GetFilePath(), so the erase silently misses and leaks the real entry, after which
			// NotifyPathAdded short-circuits on the leaked key and the file can never be shared
			// again without a restart. The upload worker also opens GetFilePath(), so it would
			// read the copy the index does not know about.
			//
			// First copy found wins and stays authoritative, which is stable across reloads.
			// Re-keying the index to the new path would make "last directory walked wins" the
			// semantics, so which physical copy serves uploads would depend on the sort order of
			// the shared roots.
			toadd->SetFilePath(previousPath);
			AddDebugLogLineN(logKnownFiles, CFormat("File already shared, skipping: %s") % fname);
			return kAddPathAlreadyShared;
		}
		return kAddPathKnown;
	}

	// Not in knownfilelist - start adding thread to hash file.
	AddDebugLogLineN(logKnownFiles, CFormat("Hashing new unknown shared file '%s'") % fname);

	hashTasks.push_back(new CHashingTask(directory, fname));
	// Not counted here. CThreadScheduler::DoAddTask dedups on (type, desc) and silently drops
	// a task already queued, so a re-walk while hashing is still pending constructs the same
	// tasks again -- counting at construction would report those files as discovered twice.
	return kAddPathQueued;
}

bool CSharedFileList::AddFile(CKnownFile *pFile)
{
	wxASSERT(pFile->GetHashCount() == pFile->GetED2KPartHashCount());

	wxMutexLocker lock(list_mut);

	CKnownFileMap::value_type entry(pFile->GetFileHash(), pFile);
	const auto inserted = m_Files_map.insert(entry);
	// Added, or added again, during a walk: FinishWalk keeps it.
	if (inserted.first->second == pFile) {
		m_unconfirmed.erase(pFile);
	}
	if (inserted.second) {
		// Known files added by a reload or watcher bypass SafeAddKFile.
		// Every new shared entry must wake an idle ED2K publisher.
		m_lastPublishED2KFlag = true;
		m_listGeneration.fetch_add(1, std::memory_order_relaxed);
		/* Keywords to publish on Kad */
		m_keywords->AddKeywords(pFile);
		theStats::AddSharedFile(pFile->GetFileSize());
		// Mirror into the path index so the watcher's per-event dispatch can resolve DELETE /
		// MODIFY events to the CKnownFile* in O(1). An empty key (a CPartFile whose SetFilePath
		// has not run yet) is harmless: it lives in m_pathIndex under "" until SafeAddKFile
		// attaches the real path. Stale entries from a previous shared-list membership are
		// overwritten here.
		const wxString key =
			NormalizePathKey(pFile->GetFilePath().JoinPaths(pFile->GetFileName()).GetRaw());
		m_pathIndex[key] = pFile;
		// Two ways this is a mass operation rather than one file the user is watching.
		// `reloading` covers the share walk itself; the hashing queue covers what the walk
		// leaves behind, since files it discovered are hashed asynchronously and only reach here
		// when their task finishes -- so a first import of a large library would print one line
		// per file with `reloading` alone.
		//
		// `> 1`, not `> 0`: GetPendingCount counts the running task too, so a single dropped-in
		// file reads as 1 while it is being hashed. Misjudging the last file of an import as
		// singular costs one extra line; misjudging a single file as bulk would lose the only
		// feedback it ever produces.
		const bool massOperation = reloading || CThreadScheduler::GetPendingCount(wxT("Hashing")) > 1;
		MaybeScheduleMediaProbe(pFile, MediaProbeMode::Normal, massOperation);
		return true;
	}
	return false;
}

bool CSharedFileList::MaybeScheduleMediaProbe(CKnownFile *pFile, MediaProbeMode mode, bool bulk)
{
	// Callers must keep pFile alive for the duration of this call. AddFile holds list_mut,
	// which does that; the refresh walk instead snapshots the pointers under the lock and
	// schedules outside it, which is safe because both callers run on the main thread and
	// only the main thread removes a file from the list. It is that single-thread property
	// doing the work, not the mutex.
	//
	// Extract metadata with the sibling helper on a low-priority worker. Only
	// audio/video candidates without metadata or a current failure marker are queued.
	if (!thePrefs::GetMediaMetadataEnabled()) {
		return false;
	}
	// Shared with the GUI's menu-enable test (IsMediaProbeCandidate, in OtherFunctions): the
	// view must not offer an action the scheduler will silently drop, which is what two copies
	// of this rule would eventually produce.
	if (!IsMediaProbeCandidate(pFile->GetFileName())) {
		return false;
	}
	// Never probe an in-progress download. A partfile is shared while transferring, so this
	// fires from AddFile() during the download; there is no complete file to read yet, and its
	// metadata is derived exactly once, on completion, which re-enters here with
	// bForceReprobe set.
	//
	// Only Completion lifts this, and only because a just-completed download is still a
	// CPartFile object while its bytes are already all on disk. A Refresh walk MUST NOT
	// inherit that licence.
	if (mode != MediaProbeMode::Completion && pFile->IsPartFile()) {
		AddDebugLogLineN(logMediaProbe,
			CFormat(wxT("MediaProbe: skip (incomplete download) %s")) % pFile->GetFileName());
		return false;
	}
	// GetMetaDataVer(), not a second FT_MEDIA_LENGTH test: one definition of "this file has
	// been probed", shared with the publishers and the UI. The length-only form here never
	// considered a codec-only file probed, so every startup re-ran the helper on all of them.
	// A legacy failure still gets one retry even if the file retains preview metadata.
	if (mode == MediaProbeMode::Normal && pFile->GetMetaDataVer() > 0 &&
		pFile->GetIntTagValue(FT_MEDIA_PROBE_FAILED) != 1) {
		AddDebugLogLineN(logMediaProbe,
			CFormat(wxT("MediaProbe: skip (already has metadata) %s")) % pFile->GetFileName());
		return false;
	}
	// Skip helper failures only. Legacy ffprobe marker 1 gets one retry;
	// refresh always retries and successful extraction clears the marker.
	if (mode == MediaProbeMode::Normal && pFile->GetIntTagValue(FT_MEDIA_PROBE_FAILED) == 2) {
		AddDebugLogLineN(logMediaProbe,
			CFormat(wxT("MediaProbe: skip (previous probe found nothing) %s")) %
				pFile->GetFileName());
		return false;
	}
	const CPath fullPath = pFile->GetFilePath().JoinPaths(pFile->GetFileName());
	// Only probe a file that is actually on disk at this resolved path -- a stale known.met
	// record can outlive its deleted file.
	//
	// Skipped for Refresh, which walks the WHOLE share from an EC handler on the main thread:
	// one stat per file is cheap, N of them synchronously before the reply goes out is not.
	// Nothing is lost by deferring it -- Probe stats the path again on the worker and logs the
	// file as vanished. The cost is that `queued` counts a file that has since been deleted,
	// which is honest: it says how many were accepted for probing, not how many produced
	// metadata.
	if (mode != MediaProbeMode::Refresh && !fullPath.FileExists()) {
		return false;
	}
	// A refresh count reports work the helper can actually attempt. Detect once
	// (DetectedPath caches the answer) instead of accepting every file into a
	// queue that the worker will discard when the sibling helper is missing.
	if (MediaProbe::DetectedPath().IsEmpty()) {
		return false;
	}
	// #280: run on the dedicated media-probe worker, NOT the shared
	// CThreadScheduler -- a slow/hung helper there wedges completions.
	if (theApp->mediaProbeThread) {
		if (theApp->mediaProbeThread->QueueProbe(pFile->GetFileHash(), fullPath, bulk)) {
			AddDebugLogLineN(logMediaProbe,
				CFormat(wxT("MediaProbe: queueing %s")) % pFile->GetFileName());
			return true;
		}
	}
	AddDebugLogLineN(logMediaProbe,
		CFormat(wxT("MediaProbe: dropped %s - probe thread not ready")) % pFile->GetFileName());
	return false;
}

// A user-triggered refresh must never decline in silence. The scheduler's own "feature is
// off" check is a debug line, which compiles out of release builds, so a refresh with
// media metadata disabled did exactly nothing and said nothing -- the GUI greys its entry
// out for this now, but an older GUI, a script driving EC, or the REST endpoint can still
// ask.
static bool MediaRefreshAvailable()
{
	if (!thePrefs::GetMediaMetadataEnabled()) {
		AddLogLineN(_("Media metadata extraction is disabled in preferences, so there is "
			      "nothing to re-extract."));
		return false;
	}
	// The scheduler drops every file without a helper, silently after the one startup line.
	if (!thePrefs::IsMediaMetadataAvailable()) {
		AddLogLineN(_("Media metadata extraction is unavailable: the helper is missing or its OS "
			      "restrictions failed. See the core log for details."));
		return false;
	}
	return true;
}

unsigned CSharedFileList::RefreshAllMediaMetadata()
{
	if (!MediaRefreshAvailable()) {
		return 0;
	}
	// Snapshot under the lock, schedule outside it. Holding list_mut across a whole library's
	// worth of scheduling would block every reader, including the EC handlers this is invoked
	// from.
	std::vector<CKnownFile *> files;
	{
		wxMutexLocker lock(list_mut);
		files.reserve(m_Files_map.size());
		for (const auto &entry : m_Files_map) {
			files.push_back(entry.second);
		}
	}

	unsigned queued = 0;
	for (CKnownFile *file : files) {
		if (MaybeScheduleMediaProbe(file, MediaProbeMode::Refresh, /*bulk=*/true)) {
			++queued;
		}
	}
	AddLogLineN(CFormat(wxPLURAL("Re-extracting media metadata for %u shared file",
			    "Re-extracting media metadata for %u shared files",
			    queued)) %
		    queued);
	return queued;
}

unsigned CSharedFileList::RefreshMediaMetadata(const std::vector<CMD4Hash> &hashes)
{
	if (!MediaRefreshAvailable()) {
		return 0;
	}
	unsigned queued = 0;
	for (const CMD4Hash &hash : hashes) {
		CKnownFile *file = GetFileByID(hash);
		// bulk: a selection of many files is one user action and reports one summary, the same
		// as a whole-share refresh. A selection of one is a single file the user is looking at,
		// and keeps its per-file line.
		if (file && MaybeScheduleMediaProbe(file, MediaProbeMode::Refresh, hashes.size() > 1)) {
			++queued;
		}
	}
	return queued;
}

bool CSharedFileList::RefreshMediaMetadata(const CMD4Hash &hash)
{
	if (!MediaRefreshAvailable()) {
		return false;
	}
	CKnownFile *file = GetFileByID(hash);
	return file && MaybeScheduleMediaProbe(file, MediaProbeMode::Refresh);
}

void CSharedFileList::SafeAddKFile(CKnownFile *toadd, bool bOnlyAdd)
{
	// Incomplete downloads remain shared even when their names match the filter.
	// Completion must also detach an existing share, rather than just refuse a new insert.
	if (!toadd->IsPartFile() && thePrefs::IsShareExcluded(toadd->GetFileName().GetPrintable())) {
		if (GetFileByID(toadd->GetFileHash()) == toadd) {
			// RemoveFile erases the current path key. Replace the old Temp/name key first.
			RefreshPathIndex(toadd);
			RemoveFile(toadd);
		}
		return;
	}

	// Straight insert first. If the hash isn't already in m_Files_map
	// this succeeds and fires the notifier as before.
	if (AddFile(toadd)) {
		Notify_SharedFilesShowFile(toadd);
	} else {
		// AddFile failed because some CKnownFile under this hash is already in m_Files_map. Two
		// possibilities: the exact same pointer was re-added, in which case this is a no-op; or
		// CKnownFileList::Append fired the rename-during-hash branch (same hash, same size,
		// different name), which demoted the prior CKnownFile to m_duplicateFileList and
		// installed `toadd` as canonical. The shared-files view still points at the demoted
		// pointer, whose filename no longer matches disk and which the duplicate-list prune may
		// delete later. Detach the stale entry and install the live one so the view mirrors
		// knownfiles.
		CKnownFile *stale = NULL;
		bool alreadyCanonical = false;
		{
			wxMutexLocker lock(list_mut);
			CKnownFileMap::iterator it = m_Files_map.find(toadd->GetFileHash());
			if (it != m_Files_map.end()) {
				if (it->second != toadd) {
					stale = it->second;
				} else {
					alreadyCanonical = true;
				}
			}
		}
		if (stale) {
			AddDebugLogLineN(logKnownFiles,
				CFormat("SafeAddKFile: rename-during-hash swap, "
					"detaching stale '%s' for live '%s'") %
					stale->GetFilePath().JoinPaths(stale->GetFileName()) %
					toadd->GetFilePath().JoinPaths(toadd->GetFileName()));
			RemoveFile(stale);
			if (AddFile(toadd)) {
				Notify_SharedFilesShowFile(toadd);
			}
		} else if (alreadyCanonical) {
			// Same pointer, already the canonical shared entry, but its path may have moved
			// since it was first shared: a partfile downloaded this session was keyed under the
			// Temp dir and has just been re-added from CompleteFileEnded() with
			// SetFilePath(Incoming). AddFile()'s insert no-ops here, so the index still points
			// at the stale Temp path.
			RefreshPathIndex(toadd);
			// A download just completed. Because the file was shared as a partfile, its hash was
			// already in the map, so AddFile()'s insert -- which is what normally schedules the
			// media probe -- no-op'd above, and a media download would otherwise only get its
			// FT_MEDIA_* tags on the next startup rescan. QueueProbe() only enqueues, so this
			// cannot stall the completion. Completion mode bypasses BOTH gates -- the file is
			// still a CPartFile object at this point -- so the authoritative local probe
			// overwrites any metadata inherited from the search result.
			MaybeScheduleMediaProbe(toadd, MediaProbeMode::Completion);
		}
	}

	if (!bOnlyAdd && theApp->IsConnectedED2K()) {
		// Publishing of files is not anymore handled here.
		// Instead, the timer does it by itself.
		m_lastPublishED2KFlag = true;
	}
}

void CSharedFileList::RefreshPathIndex(CKnownFile *file)
{
	if (!file) {
		return;
	}
	wxMutexLocker lock(list_mut);
	const wxString key = NormalizePathKey(file->GetFilePath().JoinPaths(file->GetFileName()).GetRaw());
	// Drop any stale keys pointing at this file (the pre-completion Temp/<name> entry, or the
	// "" placeholder from a not-yet-pathed CPartFile) so the index maps only its current
	// on-disk location. O(shared files), but only runs on the rare re-add of an
	// already-shared file.
	bool rekeyed = false;
	for (std::unordered_map<wxString, CKnownFile *>::iterator it = m_pathIndex.begin();
		it != m_pathIndex.end();) {
		if (it->second == file && it->first != key) {
			it = m_pathIndex.erase(it);
			rekeyed = true;
		} else {
			++it;
		}
	}
	m_pathIndex[key] = file;
	if (rekeyed) {
		// The file moved without entering or leaving m_Files_map, so nothing else bumps the
		// generation for it: AddFile()'s insert no-ops on a hash that is already shared. Anything
		// caching a view of where files live has to be told, or it keeps serving the old location
		// -- the directory grouping in GetSharedFilesByDirectory() would leave a completed
		// download filed under Temp until some unrelated add or remove invalidated it.
		m_listGeneration.fetch_add(1, std::memory_order_relaxed);
		AddDebugLogLineN(
			logKnownFiles, CFormat("Path index re-keyed to '%s' (file moved/completed)") % key);
	}
}

CSharedFileList::DeleteFileResult CSharedFileList::DeleteFileFromDisk(const CMD4Hash &hash,
	uint32 ecid,
	const wxString &directory,
	const wxString &name,
	wxString &error,
	bool removeOnly)
{
	CKnownFile *shared = GetFileByID(hash);
	CKnownFile *file = shared;
	if (!file || file->ECID() != ecid) {
		file = theApp->downloadqueue->GetFileByID(hash);
	}
	if (!file || file->IsPartFile() || file->ECID() != ecid ||
		file->GetFilePath().GetPrintable() != directory ||
		file->GetFileName().GetPrintable() != name) {
		error = _("The selected file has changed or is not a complete file.");
		AddLogLineC(error);
		return DeleteFileResult::Changed;
	}
	const CPath fullpath = file->GetFilePath().JoinPaths(file->GetFileName());
	// A completed row can survive removal of its shared record. Its name/path
	// still match the confirmation even after another file has been hashed at
	// that path, so check the live path owner before unlinking any bytes.
	bool replaced = false;
	{
		wxMutexLocker lock(list_mut);
		const auto current = m_pathIndex.find(NormalizePathKey(fullpath.GetRaw()));
		replaced = current != m_pathIndex.end() && current->second->GetFileHash() != hash;
	}
	if (replaced) {
		error = _("The selected file has changed or is not a complete file.");
		AddLogLineC(error);
		return DeleteFileResult::Changed;
	}
	ListOfUInts32 completedIds(1, ecid);
	const CPartFile *completed = theApp->downloadqueue->GetFileByID(hash);
	if (completed && completed->IsCompleted() && completed->ECID() != ecid &&
		completed->GetFilePath().JoinPaths(completed->GetFileName()) == fullpath) {
		// A rehash can replace the shared record without replacing its completed
		// transfer row. Both records describe the bytes being deleted.
		completedIds.push_back(completed->ECID());
	}
	if (!removeOnly && !CPath::RemoveFile(fullpath)) {
		// A failed FileExists() is not proof that the path is absent.
		if (!CompletedFilePathIsMissing(fullpath)) {
			error = CFormat(_("Could not delete '%s' from disk.")) % fullpath.GetPrintable();
			AddLogErrorC(error);
			return DeleteFileResult::Failed;
		}
	}
	// Snapshot hash too: callers may have passed a reference into file, which can
	// be retired by known-file pruning once it is detached from the live lists.
	const CMD4Hash detachedHash = hash;
	// A completed row can outlive its canonical shared record. RemoveFile erases
	// by hash, so detach the canonical pointer only when it names the deleted path.
	// Another same-hash copy at a different path must remain shared and uploading.
	const bool detachShared =
		shared && shared->GetFilePath().JoinPaths(shared->GetFileName()) == fullpath;
	if (detachShared) {
		RemoveFile(shared);
	}
	// Neither pointer may be dereferenced after detaching/clearing it.
	if (!shared || detachShared) {
		theApp->uploadqueue->SuspendUpload(detachedHash, true);
	}
	theApp->downloadqueue->ClearCompleted(completedIds);
	if (!removeOnly) {
		AddLogLineN(CFormat(_("Deleted '%s' from disk.")) % fullpath.GetPrintable());
	}
	return DeleteFileResult::Deleted;
}

// removes first occurrence of 'toremove' in 'list'
void CSharedFileList::RemoveFile(CKnownFile *toremove)
{
	Notify_SharedFilesRemoveFile(toremove);
	wxMutexLocker lock(list_mut);
	const CKnownFileMap::iterator it = m_Files_map.find(toremove->GetFileHash());
	const bool wasShared = it != m_Files_map.end();
	if (wasShared) {
		// The entry erased, which is not always toremove: the mark must not outlive it.
		m_unconfirmed.erase(it->second);
		m_Files_map.erase(it);
		m_listGeneration.fetch_add(1, std::memory_order_relaxed);
		theStats::RemoveSharedFile(toremove->GetFileSize());
	}
	// Same path key we wrote into the index in AddFile(). erase() is a no-op if the entry is
	// not present.
	//
	// The premise -- that the key recomputed here is the key AddFile wrote -- holds only while
	// GetFilePath() still matches what was indexed. When it does not, this erase silently
	// misses and leaves the real entry behind, which then makes the file permanently
	// unshareable because NotifyPathAdded short-circuits on it. That is invisible without the
	// diagnostic below.
	const wxString key =
		NormalizePathKey(toremove->GetFilePath().JoinPaths(toremove->GetFileName()).GetRaw());
	const size_t erasedFromIndex = m_pathIndex.erase(key);
	// A download with no verified part was never shared, so it has no entry to erase.
	if (wasShared && erasedFromIndex == 0 && !m_pathIndex.empty()) {
		// Not fatal on its own -- the older-snapshot case above is legitimate -- but it is the
		// signature of a desynchronised index, so say so rather than leaking an entry in
		// silence.
		AddDebugLogWarningC(logKnownFiles,
			CFormat("Path index: no entry under '%s' to erase for a file being removed from "
				"shares; the index may be out of step with the file's path") %
				key);
	}
	/* This file keywords must not be published to kad anymore */
	m_keywords->RemoveKeywords(toremove);
}

// Incremental rescan entry points used by CSharedDirWatcher. These exist so the watcher
// can apply a single fs-watcher event without firing the bulk Reload() path, which on a
// 100 k+ file shareset blocks the GUI for minutes per event.

void CSharedFileList::NotifyPathAdded(const wxString &fullPath, bool bulkScan)
{
	if (fullPath.IsEmpty()) {
		return;
	}

	// Already shared? CPartFile::CompleteFile() and SafeAddKFile() are the canonical add paths
	// for completed downloads -- by the time the watcher's CREATE event fires for a
	// freshly-renamed file in Incoming, the CKnownFile is usually already in m_Files_map and
	// the path index. Scoped lock so list_mut is dropped before any filesystem work.
	{
		wxMutexLocker existsCheck(list_mut);
		if (m_pathIndex.find(NormalizePathKey(fullPath)) != m_pathIndex.end()) {
			return;
		}
	}

	CPath full(fullPath);
	if (!full.IsOk()) {
		return;
	}
	const CPath directory = full.GetPath();
	const CPath fname = CPath(full.GetFullName());
	if (!directory.IsOk() || !fname.IsOk()) {
		return;
	}
	// The startup scan skips these folders, but a listed one still raises watcher events. A hash
	// of a .part file would also discard its download's completion hash, which has the same key.
	if (IsReservedDir(directory)) {
		AddDebugLogLineN(logKnownFiles,
			CFormat("Not sharing a file in the Temp, config or home folder: %s") % fullPath);
		return;
	}

	TaskList hashTasks;
	switch (AddPathToShares(directory, fname, hashTasks, /*notifyGuiOnKnownAdd=*/true)) {
	case kAddPathQueued:
		// Hand the new hashing task to the scheduler. The thread calls SafeAddKFile() when it
		// finishes, which is what publishes the file to peers and the GUI.
		for (TaskList::iterator it = hashTasks.begin(); it != hashTasks.end(); ++it) {
			if (CThreadScheduler::AddTask(*it)) {
				++m_discoveredNewFiles;
			}
		}
		break;
	case kAddPathKnown:
		// A file already in known.met, moved or renamed into a shared directory: nothing is
		// hashed and nothing is probed, so without this the file would silently become shared
		// and be published to peers with no info-level record at all.
		//
		// Deliberately here and not inside AddPathToShares, which the bulk walk also calls:
		// there the already-known case is the overwhelming majority of entries. The watcher path
		// is different in kind -- it is an event, it fires at unpredictable times, and no summary
		// line covers it.
		if (bulkScan) {
			// One line per file would be thousands during a tree walk; the
			// tick prints a single summary instead.
			++m_attachedKnownFiles;
		} else {
			AddLogLineN(CFormat(_("Now sharing file: %s")) % fullPath);
		}
		break;
	case kAddPathAlreadyShared:
	case kAddPathExcluded:
	case kAddPathSkipped:
		// AddPathToShares already wrote a debug log line; no further action needed.
		// Already-shared in particular must not announce a share that did not happen.
		break;
	}
}

void CSharedFileList::NotifyPathRemoved(const wxString &fullPath)
{
	if (fullPath.IsEmpty()) {
		return;
	}

	// RemoveFile re-acquires list_mut itself, so we hold list_mut only long enough to resolve
	// the path -> CKnownFile* lookup and then drop it before calling RemoveFile.
	CKnownFile *file = NULL;
	{
		wxMutexLocker lock(list_mut);
		auto it = m_pathIndex.find(NormalizePathKey(fullPath));
		if (it == m_pathIndex.end()) {
			return;
		}
		file = it->second;
	}

	// Symmetric with "Now sharing file" above: a shared file disappearing
	// behind the user's back is at least as interesting as one appearing.
	AddLogLineN(CFormat(_("Stopped sharing removed file: %s")) % fullPath);
	AddDebugLogLineN(
		logKnownFiles, CFormat("Watcher: detaching deleted file '%s' from shares") % fullPath);
	RemoveFile(file);
}

void CSharedFileList::NotifyDirRemoved(const wxString &dirPath)
{
	if (dirPath.IsEmpty()) {
		return;
	}

	// Trailing separator so ".../Season 1" does not match sibling ".../Season 10".
	// NFC-fold to match the normalized keys stored in m_pathIndex (see NormalizePathKey).
	wxString prefix = NormalizePathKey(dirPath);
	const wxString sep(wxFileName::GetPathSeparator());
	if (!prefix.EndsWith(sep)) {
		prefix += sep;
	}

	// Collect under the lock, detach outside it: RemoveFile re-locks and erases
	// from m_pathIndex.
	std::vector<CKnownFile *> victims;
	{
		wxMutexLocker lock(list_mut);
		for (std::unordered_map<wxString, CKnownFile *>::const_iterator it = m_pathIndex.begin();
			it != m_pathIndex.end();
			++it) {
			if (it->first.StartsWith(prefix)) {
				victims.push_back(it->second);
			}
		}
	}

	if (victims.empty()) {
		return;
	}

	// One summary line, not one per file: a removed subtree can hold thousands of files and
	// the count is already in hand.
	//
	// The count is what this call actually detached, which on some backends is only part of
	// the subtree. macOS FSEvents delivers per-file DELETEs racing the directory DELETE, so
	// NotifyPathRemoved above already detached some files individually and only the remainder
	// is left for this sweep. Every file is still logged exactly once and none is
	// double-counted, so the accounting is right even though the shape is not the single tidy
	// line it is on a backend that coalesces the subtree into one event.
	AddLogLineN(CFormat(wxPLURAL("Stopped sharing %u file under removed directory: %s",
			    "Stopped sharing %u files under removed directory: %s",
			    static_cast<unsigned>(victims.size()))) %
		    static_cast<unsigned>(victims.size()) % dirPath);
	AddDebugLogLineN(logKnownFiles,
		CFormat("Watcher: detaching %zu shared file(s) under removed dir '%s'") % victims.size() %
			dirPath);
	for (std::vector<CKnownFile *>::iterator it = victims.begin(); it != victims.end(); ++it) {
		RemoveFile(*it);
	}
}

// For a file that waits to be hashed again, which is read after every wait. On Windows it cannot be
// opened while another program holds it, and wx would log an error each time.
static bool StatWaitingFile(const wxString &path, time_t &date, sint64 &size)
{
	wxLogNull quiet;
	return CPath(path).GetFileStat(date, size);
}

void CSharedFileList::NotifyPathModified(const wxString &fullPath)
{
	if (fullPath.IsEmpty()) {
		return;
	}

	// MODIFY events fire on metadata touches (utime, chmod, etc.) as well as on content
	// writes. Only a size/mtime delta warrants re-hashing. Look up the file in the path index
	// and compare its known mtime/size against what is on disk.
	CKnownFile *file = NULL;
	const wxString key = NormalizePathKey(fullPath);
	{
		wxMutexLocker lock(list_mut);
		auto it = m_pathIndex.find(key);
		if (it == m_pathIndex.end()) {
			// Path appeared via MODIFY but was not already shared -- treat as add. list_mut is
			// dropped at scope exit before NotifyPathAdded re-acquires it.
			file = NULL;
		} else {
			file = it->second;
		}
	}
	if (file == NULL) {
		if (!m_rehashDelay.IsWaiting(key)) {
			NotifyPathAdded(fullPath);
			return;
		}
		time_t date;
		sint64 size;
		if (StatWaitingFile(fullPath, date, size)) {
			HashAgainWhenQuiet(fullPath, date, size);
		}
		return;
	}

	CPath full(fullPath);
	time_t fdiskDate = CPath::GetModificationTime(full);
	sint64 fdiskSize = full.GetFileSize();

	if (fdiskDate == (time_t)-1 || fdiskSize == wxInvalidOffset) {
		// File vanished or unreadable. Treat as removal.
		AddDebugLogLineN(logKnownFiles,
			CFormat("Watcher: file '%s' became unreadable on MODIFY, detaching") % fullPath);
		RemoveFile(file);
		return;
	}

	// Same size, same mtime: content unchanged, and the event is dropped.
	if (DetachIfChanged(file, fullPath, fdiskDate, fdiskSize)) {
		HashAgainWhenQuiet(fullPath, fdiskDate, fdiskSize);
	}
}

void CSharedFileList::HashAgainWhenQuiet(const wxString &fullPath, time_t date, sint64 size)
{
	if (m_rehashDelay.OnChanged(NormalizePathKey(fullPath), fullPath, date, size, ::GetTickCount64())) {
		AddLogLineN(CFormat(_("File changed, not shared until it stays unchanged: %s")) % fullPath);
	}
}

void CSharedFileList::HashQuietFiles()
{
	const auto stat = [](const wxString &path, time_t &date, sint64 &size) {
		if (StatWaitingFile(path, date, size)) {
			return CRehashDelay::DiskState::Read;
		}
		return CPath(path).FileExists() ? CRehashDelay::DiskState::Unreadable
						: CRehashDelay::DiskState::Gone;
	};
	for (const wxString &path : m_rehashDelay.TakeDue(::GetTickCount64(), stat)) {
		NotifyPathModified(path);
	}
}

bool CSharedFileList::DetachIfChanged(CKnownFile *file, const wxString &path, time_t date, sint64 size)
{
	if (date == file->GetLastChangeDatetime() && size == static_cast<sint64>(file->GetFileSize())) {
		return false;
	}

	// Size or mtime moved: the content has changed and the existing hashes are stale.
	AddDebugLogLineN(logKnownFiles, CFormat("Content changed on '%s' (size/mtime delta)") % path);
	RemoveFile(file);
	return true;
}

void CSharedFileList::RequestFolderUpdate(const CPath &added, const CPath &removed)
{
	if (reloading) {
		// The walk in flight may be past the folders that just changed, so it cannot be trusted
		// to cover them: what it did not see belongs to the next full walk.
		AddDebugLogLineN(logKnownFiles,
			"Full reload of the shared files: a walk is running and may be past the changed "
			"folder");
		m_reloadLatch.Request();
		return;
	}
	if (m_reloadLatch.IsPending()) {
		AddDebugLogLineN(
			logKnownFiles, "Shared folder change left to the full reload that is already due");
		return;
	}
	if (!added.IsOk() && !removed.IsOk()) {
		return;
	}
	FolderUpdate update;
	if (added.IsOk()) {
		update.added = added.GetRaw();
	}
	if (removed.IsOk()) {
		update.removed = removed.GetRaw();
	}
	m_folderUpdates.push_back(update);
}

size_t CSharedFileList::RequestFolderRescan(const CPath &root)
{
	// The folders the walk reads, as IsShared() lists them, that are the root or sit below it.
	// The key of a folder has no trailing separator, so the separator keeps ".../Show" from
	// matching ".../Show 2".
	const wxString sep(wxFileName::GetPathSeparator());
	const wxString rootKey = root.GetDirKey();
	wxString belowKey = rootKey;
	if (!belowKey.EndsWith(sep)) {
		belowKey += sep;
	}
	std::set<wxString> keys;
	std::vector<wxString> folders;
	const auto consider = [&](const CPath &dir) {
		const wxString key = dir.GetDirKey();
		if ((key == rootKey || key.StartsWith(belowKey)) && keys.insert(key).second) {
			folders.push_back(dir.GetRaw());
		}
	};
	for (const CPath &dir : theApp->glob_prefs->shareddir_list) {
		consider(dir);
	}
	for (unsigned i = 0; i < theApp->glob_prefs->GetCatCount(); ++i) {
		consider(theApp->glob_prefs->GetCategory(i)->path);
	}
	// Under a recursive share the tree below the folder is read again, so the folder is asked for
	// even when the last full reload did not know it. Its files take the folder's spelling, so it
	// is spelled as a full reload spells it, whatever the client wrote: the deepest recursive root
	// that holds it, as configured, then the names below it as the disk has them. IsContainedIn()
	// resolves symlinks and refuses "..", as the share endpoints do, so it cannot leave the share.
	const CPath *holder = nullptr;
	wxString holderReal;
	for (const CPath &r : theApp->glob_prefs->shareddir_recursive_list) {
		if (root.IsContainedIn(r)) {
			const wxString real =
				StripSeparators(r.CanonicalForContainment(true).GetRaw(), wxString::trailing);
			if (holder == nullptr || real.length() > holderReal.length()) {
				holder = &r;
				holderReal = real;
			}
		}
	}
	if (holder != nullptr) {
		const wxString below = root.CanonicalForContainment(true).GetRaw().Mid(holderReal.length());
		const CPath folder =
			below.IsEmpty()
				? *holder
				: CPath(StripSeparators(holder->GetRaw(), wxString::trailing) + below);
		if ((below.IsEmpty() || below[0] == sep[0]) &&
			theApp->glob_prefs->IsRecursiveAncestor(folder)) {
			folders.assign(1, folder.GetRaw());
		}
	}
	if (folders.empty()) {
		return 0;
	}

	if (reloading) {
		AddDebugLogLineN(logKnownFiles,
			"Full reload of the shared files: a walk is running and may be past the rescanned "
			"folder");
		m_reloadLatch.Request();
	} else if (m_reloadLatch.IsPending()) {
		AddDebugLogLineN(logKnownFiles, "Folder rescan left to the full reload that is already due");
	} else {
		for (const wxString &folder : folders) {
			FolderUpdate update;
			update.rescan = folder;
			m_folderUpdates.push_back(update);
		}
	}
	return folders.size();
}

void CSharedFileList::ClearSharedDirCaches()
{
	// Under list_mut: IsShared() builds m_sharedDirKeys through a const method and takes the
	// lock to do it, so this side has to take it too. The public-name map and its index are
	// cleared in the same scope so the pair cannot be seen half-emptied.
	wxMutexLocker lock(list_mut);
	m_PublicSharedDirNames.clear();
	m_publicNameByDirKey.clear();
	m_sharedDirKeys.clear();
	m_sharedDirKeysBuilt = false;
}

size_t CSharedFileList::RemoveFilesInDirectory(const CPath &directory)
{
	// Built as JoinPaths() builds the keys, every trailing separator replaced by the native one:
	// a category folder from the config or the local dialog can end in "//", or in "/" on
	// Windows. Only the files that sit directly in the folder: a subfolder may be shared by
	// another root.
	const wxString sep(wxFileName::GetPathSeparator());
	const wxString prefix =
		NormalizePathKey(StripSeparators(directory.GetRaw(), wxString::trailing)) + sep;

	const auto inFolder = [&](const wxString &key) {
		return key.StartsWith(prefix) && key.find(sep, prefix.length()) == wxString::npos;
	};
	m_rehashDelay.ForgetIf(inFolder);

	std::vector<CKnownFile *> victims;
	{
		wxMutexLocker lock(list_mut);
		for (const auto &entry : m_pathIndex) {
			if (inFolder(entry.first)) {
				victims.push_back(entry.second);
			}
		}
	}
	bool copyElsewhere = false;
	for (CKnownFile *victim : victims) {
		copyElsewhere =
			copyElsewhere || !filelist->FindOtherCopies(victim->GetFileHash(), victim).empty();
		RemoveFile(victim);
	}
	if (copyElsewhere) {
		// Only the walk finds a copy of the same content in another shared folder and shares it
		// in place of the one that left.
		AddDebugLogLineN(logKnownFiles,
			"Full reload of the shared files: a file that stopped being shared has a copy "
			"elsewhere");
		m_reloadLatch.Request();
	}
	return victims.size();
}

void CSharedFileList::Reload()
{
	Reload(nullptr);
}

bool CSharedFileList::Reload(ReloadYieldCb yieldCb)
{
	// Madcat - Disable reloading if reloading already in progress.
	// Kry - Fixed to let non-english language users use the 'Reload' button :P
	// deltaHF - removed the old ugly button and changed the code to use the new small one
	// Kry - bah, let's use a var.
	if (reloading) {
		// Already running. The walk in flight started before this caller's roots or filters were
		// in place, so it cannot be the fresh scan they asked for -- leave a request standing so
		// the next tick runs one. Without this a caller that commits new shared roots and reads
		// the return as success persists them and never walks them. Surfaced to the caller as a
		// non-abort, non-complete state.
		m_reloadLatch.Request();
		return true;
	}

	// Take any outstanding RequestReload() with us: this walk is the one that satisfies it, so
	// a GUI caller can run it (with progress) right after something requested one without
	// Process() running a second, redundant walk a tick later. Anything requested from here on
	// belongs to the next walk, and an abort below hands this request back rather than
	// swallowing it.
	const bool servingRequest = m_reloadLatch.BeginWalk();
	// This walk reads every folder again, which covers the folder changes still waiting; an
	// abort hands them back below as a request for the next walk.
	const bool servingFolderUpdates = !m_folderUpdates.empty();
	m_folderUpdates.clear();
	// It also hashes the changed files still waiting, if their folder is still shared.
	m_rehashDelay.Clear();

	// Info, not debug: now that EC callers get an immediate reply instead of blocking until
	// the walk ends, the log is how they observe it starting. The end-of-walk summary is
	// already an info line, so the two form a pair.
	AddLogLineN(_("Reloading shared files..."));
	reloading = true;
	Notify_SharedFilesRemoveAllItems();

	/* Public identifiers must be erased as they might be invalid now */
	ClearSharedDirCaches();

	bool aborted = false;
	FindSharedFiles(yieldCb, aborted);

	Notify_SharedFilesShowFileList();

	// Re-sync the watcher's path set so dirs added or removed from
	// shareddir_list since the previous Reload are picked up.
	if (m_dirWatcher) {
		m_dirWatcher->Refresh();
	}

	// Tell KnownFileList that a full scan has now run -- this gates the duplicate-list
	// cap-prune in Save(), so the prune never fires while the pin set is unpopulated, which
	// would drop records the scan was about to pin. Only on non-aborted scans: a cancelled
	// mid-scan leaves the pin set partial, and satisfies no request, so the request is handed
	// back.
	m_reloadLatch.EndWalk(servingRequest || servingFolderUpdates, aborted);

	if (!aborted && filelist) {
		filelist->MarkInitialShareScanComplete();
	}

	reloading = false;
	return !aborted;
}

const CKnownFile *CSharedFileList::GetFileByIndex(unsigned int index) const
{
	wxMutexLocker lock(list_mut);
	if (index >= m_Files_map.size()) {
		return NULL;
	}
	CKnownFileMap::const_iterator pos = m_Files_map.begin();
	std::advance(pos, index);
	return pos->second;
}

CKnownFile *CSharedFileList::GetNextKadFile(CKadPublishCursor<CMD4Hash> &cursor)
{
	wxMutexLocker lock(list_mut);
	const auto next = cursor.Next(m_Files_map);
	return next == m_Files_map.end() ? nullptr : next->second;
}

CKnownFile *CSharedFileList::GetFileByID(const CMD4Hash &filehash)
{
	wxMutexLocker lock(list_mut);
	CKnownFileMap::iterator it = m_Files_map.find(filehash);

	if (it != m_Files_map.end()) {
		return it->second;
	} else {
		return NULL;
	}
}

short CSharedFileList::GetFilePriorityByID(const CMD4Hash &filehash)
{
	CKnownFile *tocheck = GetFileByID(filehash);
	if (tocheck)
		return tocheck->GetUpPriority();
	else
		return -10; // file doesn't exist
}

void CSharedFileList::CopyFileList(std::vector<CKnownFile *> &out_list) const
{
	wxMutexLocker lock(list_mut);

	out_list.reserve(m_Files_map.size());
	for (CKnownFileMap::const_iterator it = m_Files_map.begin(); it != m_Files_map.end(); ++it) {
		out_list.push_back(it->second);
	}
}

void CSharedFileList::RecordExcludedName(const wxString &fileName)
{
	wxMutexLocker lock(list_mut);

	if (m_excludedNames.GetCount() >= kMaxExcludedNamesTracked) {
		m_excludedNamesTruncated = true;
		return;
	}
	m_excludedNames.Add(fileName);
}

void CSharedFileList::GetShareCandidateNames(wxArrayString &out, bool &truncated) const
{
	wxMutexLocker lock(list_mut);

	out.Alloc(m_Files_map.size() + m_excludedNames.GetCount());
	for (const auto &entry : m_Files_map) {
		out.Add(entry.second->GetFileName().GetPrintable());
	}
	WX_APPEND_ARRAY(out, m_excludedNames);
	truncated = m_excludedNamesTruncated;
}

void CSharedFileList::GetSharedFilesByDirectory(const wxString &directory, CKnownFilePtrList &list)
{
	wxMutexLocker lock(list_mut);

	// Answered from the grouping rather than by walking every shared file: a browsing peer
	// asks one directory at a time, and the walk made that O(directories x files) IsSameDir()
	// calls, each normalising both paths.
	const uint64 generation = m_listGeneration.load(std::memory_order_relaxed);
	if (!m_dirGroupsBuilt || m_dirGroupsAt != generation) {
		m_dirGroups.clear();
		for (const auto &entry : m_Files_map) {
			CKnownFile *cur_file = entry.second;
			m_dirGroups[cur_file->GetFilePath().GetDirKey()].push_back(cur_file);
		}
		m_dirGroupsAt = generation;
		m_dirGroupsBuilt = true;
	}

	const std::map<wxString, CKnownFilePtrList>::const_iterator group =
		m_dirGroups.find(CPath(directory).GetDirKey());
	if (group != m_dirGroups.end()) {
		list.insert(list.end(), group->second.begin(), group->second.end());
	}
}

/* ---------------- Network ----------------- */

void CSharedFileList::ClearED2KPublishInfo()
{
	CKnownFile *cur_file;
	m_lastPublishED2KFlag = true;
	wxMutexLocker lock(list_mut);
	// Suppress per-row GUI updates while we walk every shared file. SetPublishedED2K()
	// notifies the SharedFilesCtrl, which does an O(N) FindItem per call; without this, a
	// 100k-file shared list makes every server disconnect freeze the main thread for minutes.
	// SetPublishedED2K() is also a no-op when the value did not change.
	Notify_SharedFilesBeginBulkUpdate();
	for (CKnownFileMap::iterator pos = m_Files_map.begin(); pos != m_Files_map.end(); ++pos) {
		cur_file = pos->second;
		cur_file->SetPublishedED2K(false);
	}
	Notify_SharedFilesEndBulkUpdate();
}

void CSharedFileList::RepublishOffered(const COfferFilesPublication &publication)
{
	m_lastPublishED2KFlag = true;
	wxMutexLocker lock(list_mut);
	Notify_SharedFilesBeginBulkUpdate();
	for (const auto &entry : m_Files_map) {
		if (publication.Contains(entry.first)) {
			entry.second->SetPublishedED2K(false);
		}
	}
	Notify_SharedFilesEndBulkUpdate();
}

void CSharedFileList::ClearKadSourcePublishInfo()
{
	wxMutexLocker lock(list_mut);
	CKnownFile *cur_file;
	for (CKnownFileMap::iterator pos = m_Files_map.begin(); pos != m_Files_map.end(); ++pos) {
		cur_file = pos->second;
		cur_file->SetLastPublishTimeKadSrc(0, 0);
	}
}

void CSharedFileList::RepublishFile(CKnownFile *pFile)
{
	CServer *server = theApp->serverconnect->GetCurrentServer();
	if (!server) {
		return;
	}
	bool canRepublish = server->GetTCPFlags() & SRV_TCPFLG_COMPRESSION;
	const CServerSocket *socket = theApp->serverconnect->GetConnectedSocket();
	canRepublish = canRepublish || (socket && socket->GetOfferFilesAdvertisement());
	if (canRepublish) {
		m_lastPublishED2KFlag = true;
		pFile->SetPublishedED2K(false); // FIXME: this creates a wrong 'No' for the ed2k shared info
						// in the listview until the file is shared again.
	}
}

static uint8 GetRealPrio(uint8 in)
{
	switch (in) {
	case 4:
		return 0;
	case 0:
		return 1;
	case 1:
		return 2;
	case 2:
		return 3;
	case 3:
		return 4;
	}
	return 0;
}

static bool SortFunc(const CKnownFile *fileA, const CKnownFile *fileB)
{
	return GetRealPrio(fileA->GetUpPriority()) < GetRealPrio(fileB->GetUpPriority());
}

bool CSharedFileList::SendListToServer()
{
	CServer *server = theApp->serverconnect->GetCurrentServer();
	if (!server || !theApp->IsConnectedED2K()) {
		return false;
	}
	CServerSocket *socket = theApp->serverconnect->GetConnectedSocket();
	if (!socket || !socket->CanPublishOfferFiles(GetTickCount64())) {
		return false;
	}
	auto &publication = socket->GetOfferFilesPublication();
	const auto *policy = socket->GetOfferFilesAdvertisement();
	if (policy && !publication.Due(GetTickCount64(),
			      policy->PublicationIntervalMs(
				      thePrefs::GetED2KAcceleratedPublication(), ED2KREPUBLISHTIME))) {
		return false;
	}
	// Packet capacity applies to every record; the distinct-candidate budget
	// applies only to hashes not previously offered on this connection.
	uint32 limit =
		COfferFilesAdvertisement::LegacyPacketLimit(server->GetSoftFiles(), server->GetHardFiles());
	uint32 newCandidateLimit = limit;
	if (policy) {
		limit = policy->PacketLimit(server->GetHardFiles());
		newCandidateLimit = policy->BatchLimit(
			publication.Count(), server->GetSoftFiles(), server->GetHardFiles());
		// UDP status updates change the list entry, while the socket owns a copy.
		// Either source may tighten the connection snapshot, never enlarge it.
		if (const CServer *listed = theApp->serverlist->GetServerByAddress(
			    server->GetAddress(), server->GetPort())) {
			limit = std::min(limit, policy->PacketLimit(listed->GetHardFiles()));
			newCandidateLimit = std::min(newCandidateLimit,
				policy->BatchLimit(
					publication.Count(), listed->GetSoftFiles(), listed->GetHardFiles()));
		}
	} else if (const CServer *listed =
			   theApp->serverlist->GetServerByAddress(server->GetAddress(), server->GetPort())) {
		limit = std::min(
			limit, COfferFilesAdvertisement::LegacyPacketLimit(0, listed->GetHardFiles()));
	}
	if (!limit) {
		return false;
	}
	std::vector<CKnownFile *> SortedList;

	{
		wxMutexLocker lock(list_mut);

		if (m_Files_map.empty() || !theApp->IsConnectedED2K()) {
			return false;
		}

		// Getting a sorted list of the non-published files.
		SortedList.reserve(m_Files_map.size());

		CKnownFileMap::iterator it = m_Files_map.begin();
		for (; it != m_Files_map.end(); ++it) {
			if ((!policy || newCandidateLimit ||
				    publication.Contains(it->second->GetFileHash())) &&
				!it->second->GetPublishedED2K() &&
				(!it->second->IsLargeFile() || server->SupportsLargeFilesTCP())) {
				SortedList.push_back(it->second);
			}
		}
	}

	std::sort(SortedList.begin(), SortedList.end(), SortFunc);

	if ((uint32)SortedList.size() < limit) {
		limit = SortedList.size();
		if (limit == 0) {
			// Idle ticks remain constant-time, even with an exhausted soft budget.
			// RepublishFile/AddFile and live limit changes reactivate this walk.
			m_lastPublishED2KFlag = false;
			return false;
		}
	}

	CMemFile files;

	// Files-sent count is patched in after the loop. The final number cannot be written up
	// front because the loop body filters out >4GB files when the server does not advertise
	// SRV_TCPFLG_LARGEFILES, and how many made it into the packet is only known once the loop
	// has run. Hard-coding `limit` made the header claim N files while the body carried N-K,
	// and a legacy non-LF server sees a short read against the count.
	files.WriteUInt32(0);

	std::vector<CKnownFile *> offered;
	offered.reserve(limit);
	uint32 count = 0;
	uint32 newCandidates = 0;
	// Add to packet
	std::vector<CKnownFile *>::iterator sorted_it = SortedList.begin();
	for (; (sorted_it != SortedList.end()) && (count < limit); ++sorted_it) {
		CKnownFile *file = *sorted_it;
		const bool newCandidate = !publication.Contains(file->GetFileHash());
		if (policy && newCandidate && newCandidates >= newCandidateLimit) {
			continue;
		}
		if (!file->IsLargeFile() || server->SupportsLargeFilesTCP()) {
			file->CreateOfferedFilePacket(&files, server, NULL);
			offered.push_back(file);
			newCandidates += newCandidate;
			++count;
		}
	}

	// Nothing eligible to publish to this server. Sending an OP_OFFERFILES with
	// count=0 would just be ~28 bytes of TCP overhead per republish tick.
	if (count == 0) {
		return false;
	}

	// Patch the count to match what we actually wrote.
	files.Seek(0);
	files.WriteUInt32(count);

	CPacket *packet = new CPacket(files, OP_EDONKEYPROT, OP_OFFERFILES);
	// Compress the packet: this kind of data is highly compressible (per file, an MD4 plus at
	// least three string meta tags and one integer one), the minimum per published file is
	// ~100 bytes, and this is called rarely -- once on connecting to a server and when a file
	// becomes shareable. If the compressed size is still >= the original, the uncompressed
	// packet is sent.
	if (server->GetTCPFlags() & SRV_TCPFLG_COMPRESSION) {
		packet->PackPacket();
	}

	theStats::AddUpOverheadServer(packet->GetPacketSize());
	// Published means offered to the connection, not acknowledged as indexed.
	// Only mark records when ServerConnect accepts the packet for this connection.
	if (theApp->serverconnect->SendPacket(packet, true, socket)) {
		theStats::AddPublishEvent(EPublishEvent::Ed2kOfferListSent);
		theStats::AddPublishEvent(EPublishEvent::Ed2kFileOffered, count);
		publication.Sent(GetTickCount64());
		if (socket->AwaitingOfferFilesAdvertisement()) {
			publication.SentBeforeAdvertisement(count);
		}
		for (CKnownFile *file : offered) {
			if (socket->RequestedOfferFilesV1()) {
				publication.Record(file->GetFileHash());
			}
			file->SetPublishedED2K(true);
		}
		return true;
	}
	return false;
}

#ifdef AMULE_DAEMON
// The daemon has no window to keep alive, but its control channel has to stay answered while the
// shared files are walked: amuleapi and amulecmd give up on a daemon that is silent for 30 s, and a
// walk over a large share list takes longer than that. A request that arrives during a yield runs
// at once, so the shared-folder lists in CPreferences can change under the walk (the expansion
// therefore works on a copy), and the shared list keeps the previous walk's files that are still
// shared until this one ends; a reload such a request asks for is left standing and runs after the
// walk (see Reload()).
static bool KeepDaemonAnswering(size_t /*filesScanned*/)
{
	if (theApp->IsOnShutDown()) {
		return false;
	}
	wxTheApp->Yield(true);
	return !theApp->IsOnShutDown();
}
#endif

void CSharedFileList::AddFilesInDirectory(const CPath &directory)
{
	// The same files the full walk looks at, looked up through the same index: without it each
	// file costs a pass over every known file. As in FindSharedFiles(), the hashing starts only
	// once the index is released, since a finished hash leads to a known.met save that prunes it.
	TaskList hashTasks;
	filelist->PrepareIndex();
	AddNewFilesInDirectory(directory, hashTasks);
	filelist->ReleaseIndex();
	StartHashing(hashTasks);
}

void CSharedFileList::StartHashing(TaskList &hashTasks)
{
	for (CThreadTask *task : hashTasks) {
		if (CThreadScheduler::AddTask(task)) {
			++m_discoveredNewFiles;
		}
	}
}

bool CSharedFileList::AddNewFilesInDirectory(const CPath &directory, TaskList &hashTasks)
{
	ReloadYieldCb yield;
#ifdef AMULE_DAEMON
	yield = KeepDaemonAnswering;
#endif
	size_t scanned = 0;
	size_t excluded = 0;
	bool aborted = false;
	AddFilesFromDirectory(directory, hashTasks, yield, scanned, excluded, aborted, /*incremental=*/true);
	return !aborted;
}

void CSharedFileList::RescanFilesInDirectories(const std::vector<CPath> &directories)
{
	// The files shared from each folder alone, by their full paths, found in one pass over the
	// index: a pass per folder costs a walk over every shared file for each of them, which made
	// the rescan of a big root slower than a full reload. The checks below can detach a file, so
	// no pointer is kept.
	const wxString sep(wxFileName::GetPathSeparator());
	const auto folderKey = [](const CPath &directory) {
		return NormalizePathKey(StripSeparators(directory.GetRaw(), wxString::trailing));
	};
	std::unordered_map<wxString, std::vector<wxString>> filesByFolder;
	for (const CPath &directory : directories) {
		filesByFolder[folderKey(directory)];
	}
	{
		wxMutexLocker lock(list_mut);
		for (const auto &entry : m_pathIndex) {
			const size_t cut = entry.first.rfind(sep);
			if (cut == wxString::npos || entry.second->IsPartFile()) {
				continue;
			}
			const auto folder = filesByFolder.find(entry.first.substr(0, cut));
			if (folder != filesByFolder.end()) {
				folder->second.push_back(entry.second->GetFilePath()
								 .JoinPaths(entry.second->GetFileName())
								 .GetRaw());
			}
		}
	}

	// What is shared from the folders already, checked against the disk.
	std::vector<CPath> present;
#ifdef AMULE_DAEMON
	size_t checked = 0;
#endif
	for (const CPath &directory : directories) {
#ifdef AMULE_DAEMON
		// Hundreds of folders can be asked for at once, and one without files never reaches the
		// yield inside AddNewFilesInDirectory().
		if (!KeepDaemonAnswering(checked)) {
			return;
		}
#endif
		// A folder that is not there, an unmounted disk for one, keeps what it had, which is
		// what a full walk's "not found, skipping" leaves to chance.
		if (!directory.DirExists()) {
			AddLogLineNS(CFormat(_("Shared directory not found, skipping: %s")) %
				     directory.GetPrintable());
			continue;
		}
		present.push_back(directory);

		for (const wxString &path : filesByFolder[folderKey(directory)]) {
#ifdef AMULE_DAEMON
			if (++checked % 64 == 0 && !KeepDaemonAnswering(checked)) {
				return;
			}
#endif
			time_t date;
			sint64 size;
			if (!CPath(path).GetFileStat(date, size)) {
				NotifyPathRemoved(path);
				continue;
			}
			// Hashed again when its size or date moved, nothing otherwise.
			CKnownFile *file = nullptr;
			{
				wxMutexLocker lock(list_mut);
				const auto it = m_pathIndex.find(NormalizePathKey(path));
				if (it != m_pathIndex.end()) {
					file = it->second;
				}
			}
			if (file && DetachIfChanged(file, path, date, size)) {
				NotifyPathAdded(path);
			}
		}
	}

	// What is new in them; what is shared already is left as it is. The index is prepared once
	// for all the folders, after the checks above, which change what it describes.
	TaskList hashTasks;
	filelist->PrepareIndex();
	for (const CPath &directory : present) {
		if (!AddNewFilesInDirectory(directory, hashTasks)) {
			break;
		}
	}
	filelist->ReleaseIndex();
	StartHashing(hashTasks);
}

void CSharedFileList::ApplyFolderUpdates()
{
	std::vector<FolderUpdate> updates;
	updates.swap(m_folderUpdates);
	m_applyingFolderUpdates = true;
	AddDebugLogLineN(logKnownFiles,
		CFormat("Updating the shared files for %u changed folder(s), no full reload") %
			static_cast<unsigned>(updates.size()));

	// What they hold came from the folders as they were before the change.
	ClearSharedDirCaches();

	// Folders given up first: a file that exists in an old and in a new folder has to be shared
	// from the new one, and AddPathToShares() declines it while the old path is still shared.
	const auto giveUp = [this](const CPath &dir) {
		if (IsShared(dir)) {
			AddDebugLogLineN(logKnownFiles,
				CFormat("Folder %s is still shared by something else, keeping its files") %
					dir);
		} else {
			// Not inside the log call: the macro does not evaluate its argument when the
			// category is off.
			const size_t stopped = RemoveFilesInDirectory(dir);
			AddDebugLogLineN(logKnownFiles,
				CFormat("Stopped sharing %u file(s) in %s, which nothing shares any more") %
					static_cast<unsigned>(stopped) % dir);
		}
	};
	std::set<wxString> seen;
	for (const FolderUpdate &update : updates) {
		if (update.removed.IsEmpty()) {
			continue;
		}
		const CPath dir(update.removed);
		if (!seen.insert(dir.GetDirKey()).second) {
			continue;
		}
		giveUp(dir);
	}

	seen.clear();
	for (const FolderUpdate &update : updates) {
		if (update.added.IsEmpty()) {
			continue;
		}
		const CPath dir(update.added);
		// A later change may have taken the folder away again before this tick.
		if (!seen.insert(dir.GetDirKey()).second || !IsShared(dir)) {
			continue;
		}
		AddDebugLogLineN(logKnownFiles, CFormat("Sharing the files in %s") % dir);
		AddFilesInDirectory(dir);
	}

	seen.clear();
	std::vector<CPath> rescans;
	std::set<wxString> queued;
	const auto queue = [&](const CPath &dir) {
		if (queued.insert(dir.GetDirKey()).second) {
			rescans.push_back(dir);
		}
	};
	for (const FolderUpdate &update : updates) {
		if (update.rescan.IsEmpty()) {
			continue;
		}
		const CPath dir(update.rescan);
		if (!seen.insert(dir.GetDirKey()).second) {
			continue;
		}
		if (!theApp->glob_prefs->IsRecursiveAncestor(dir)) {
			// A folder that is not there is kept too, so that the rescan says it was skipped.
			if (!dir.DirExists() || IsShared(dir)) {
				queue(dir);
			}
			continue;
		}

		// A folder of a recursive share: the tree below it is read again, so a new subfolder is
		// shared and one that is gone is given up, as a full reload would. The daemon answers
		// its clients while the tree is read.
		std::vector<CPath> found, added, gone;
		std::function<void()> yield;
#ifdef AMULE_DAEMON
		yield = [] { KeepDaemonAnswering(0); };
#endif
		if (!theApp->glob_prefs->RescanRecursiveFolder(dir, found, added, gone, yield)) {
			queue(dir); // not there: the rescan says so and keeps what it had
			continue;
		}
		ClearSharedDirCaches();
		if (m_dirWatcher) {
			m_dirWatcher->InvalidateSharedDirKeys();
		}
		AddDebugLogLineN(logKnownFiles,
			CFormat("Recursive share %s read again: %u new folder(s), %u gone") % dir %
				static_cast<unsigned>(added.size()) % static_cast<unsigned>(gone.size()));
		for (const CPath &folder : gone) {
			giveUp(folder);
		}
		for (const CPath &folder : found) {
			queue(folder);
		}
	}
	if (!rescans.empty()) {
		AddDebugLogLineN(logKnownFiles,
			CFormat("Looking again at the files in %u folder(s)") %
				static_cast<unsigned>(rescans.size()));
		RescanFilesInDirectories(rescans);
	}

	// As at the end of a full reload: what the watcher watches follows the folders.
	if (m_dirWatcher) {
		m_dirWatcher->Refresh();
	}
	m_applyingFolderUpdates = false;
}

void CSharedFileList::Process()
{
	// Deferred reloads requested by callers on the core event loop (EC handlers, the watcher's
	// dropped-events fallback) run here rather than inline in the caller. The `reloading`
	// check means a request that arrives mid-walk stays pending and runs on a later tick
	// instead of re-entering.
	if (m_reloadLatch.ShouldStartFromTick(reloading || m_applyingFolderUpdates)) {
#ifdef AMULE_DAEMON
		Reload(KeepDaemonAnswering);
#else
		Reload();
#endif
	} else if (!reloading && !m_applyingFolderUpdates && !m_folderUpdates.empty()) {
		// Changed category folders, applied on their own. A full reload above takes them with
		// it.
		ApplyFolderUpdates();
	}

	if (!reloading && !m_applyingFolderUpdates) {
		HashQuietFiles();
	}

	// Flushed after the drain above, so that when a reload runs on this tick its count is
	// printed immediately after its own "Found N known shared files" summary rather than
	// arriving a second later, detached from it. Only when non-zero: a pass that discovered
	// nothing says nothing.
	if (m_attachedKnownFiles) {
		AddLogLineN(CFormat(wxPLURAL("Now sharing %u file found in a new shared directory",
				    "Now sharing %u files found in new shared directories",
				    m_attachedKnownFiles)) %
			    m_attachedKnownFiles);
		m_attachedKnownFiles = 0;
	}

	if (m_discoveredNewFiles) {
		AddLogLineN(CFormat(wxPLURAL("Discovered %u new shared file",
				    "Discovered %u new shared files",
				    m_discoveredNewFiles)) %
			    m_discoveredNewFiles);
		m_discoveredNewFiles = 0;
	}

	Publish();
	ProcessED2K();
}

void CSharedFileList::ProcessED2K(bool acceleratedOnly)
{
	// An offline attempt must not advance the publication timer and postpone the
	// first real offer after login. Disconnected sockets cannot accept a packet.
	if (!theApp->IsConnectedED2K()) {
		return;
	}
	CServerSocket *socket = theApp->serverconnect->GetConnectedSocket();
	const auto *policy = socket ? socket->GetOfferFilesAdvertisement() : nullptr;
	// The fast core-tick path must not change legacy maintenance scheduling.
	if (acceleratedOnly && (!policy || !thePrefs::GetED2KAcceleratedPublication())) {
		return;
	}
	const uint64 now = ::GetTickCount64();
	if (socket && !socket->CanPublishOfferFiles(now)) {
		return;
	}
	if (policy) {
		const CServer *server = theApp->serverconnect->GetCurrentServer();
		const CServer *listed = server ? theApp->serverlist->GetServerByAddress(
							 server->GetAddress(), server->GetPort())
					       : nullptr;
		if (server && socket->GetOfferFilesPublication().UpdateLimits(server->GetSoftFiles(),
				      server->GetHardFiles(),
				      listed ? listed->GetSoftFiles() : 0,
				      listed ? listed->GetHardFiles() : 0)) {
			m_lastPublishED2KFlag = true;
		}
	}
	// Once a second, from Process(); the core tick runs ten times as often.
	if (policy && !acceleratedOnly && theLogger.IsEnabled(logServer)) {
		AddDebugLogLineN(logServer,
			CFormat("OFFERFILES queue: tick_ms=%llu pending_control_packets=%llu") % now %
				static_cast<unsigned long long>(socket->GetPendingControlPacketCount()));
	}
	// A fresh negotiated connection may publish immediately. Measure subsequent
	// intervals from queue acceptance, without catch-up batches after a late tick.
	const bool due =
		policy ? socket->GetOfferFilesPublication().Due(now,
				 policy->PublicationIntervalMs(
					 thePrefs::GetED2KAcceleratedPublication(), ED2KREPUBLISHTIME))
		       : now - m_lastPublishED2K >= ED2KREPUBLISHTIME;
	if (!m_lastPublishED2KFlag || !due) {
		return;
	}
	if (SendListToServer()) {
		m_lastPublishED2K = ::GetTickCount64();
	}
}

SKadPublishFacts CSharedFileList::CurrentKadIPv4PublishFacts()
{
	SKadPublishFacts facts;
	facts.firewalled = theApp->IsFirewalled();
	facts.directCallback = facts.firewalled && Kademlia::CKademlia::IsRunning() &&
			       Kademlia::DirectCallbackAvailable(facts.firewalled,
				       Kademlia::CUDPFirewallTester::IsFirewalledUDP(true),
				       Kademlia::CUDPFirewallTester::IsVerified());
	return facts;
}

SKadPublishFacts CSharedFileList::CurrentKadPublishFacts()
{
	SKadPublishFacts facts = CurrentKadIPv4PublishFacts();
	if (facts.firewalled) {
		facts.hasBuddy = theApp->clientlist->GetBuddyStatus() == Connected &&
				 theApp->clientlist->GetBuddy() != nullptr;
#ifdef ENABLE_IPV6
		facts.advertisesIPv6 = AdvertisedIPv6ForPeers().has_value();
#endif
		facts.pointerEnabled = thePrefs::IsKadBuddyPointerEnabled();
	}
	return facts;
}

CSharedFileList::SKadSourceRoute CSharedFileList::CurrentKadSourceRoute()
{
	SKadSourceRoute route{ DecideKadSourcePublish(CurrentKadPublishFacts()) };
	if (route.mode == EKadSourcePublish::Buddy) {
		if (const CUpDownClient *buddy = theApp->clientlist->GetBuddy()) {
			route.buddyIP = buddy->GetIP();
			route.buddyPort = buddy->GetUDPPort();
		}
	}
	return route;
}

CSharedFileList::SPublishingState CSharedFileList::GetPublishingState() const
{
	const SKadSourceRoute route = CurrentKadSourceRoute();
	const uint32 now = static_cast<uint32>(time(nullptr));
	SPublishingState state;
	state.kadPointerLive =
		route.mode == EKadSourcePublish::Buddy &&
		IsKadPointerLive(m_kadPointer, route.buddyIP, route.buddyPort, now, KADEMLIAREPUBLISHTIMES);
	wxMutexLocker lock(list_mut);
	for (const auto &entry : m_Files_map) {
		const CKnownFile *file = entry.second;
		++state.shared;
		if (file->GetPublishedED2K()) {
			++state.ed2kOffered;
		}
		if (KadSourceEntriesLive(route.mode,
			    file->GetKadSourceAckTime(),
			    file->GetKadSourceAckBuddyIP(),
			    file->GetKadSourceAckBuddyPort(),
			    now,
			    KADEMLIAREPUBLISHTIMES,
			    route.buddyIP,
			    route.buddyPort)) {
			++state.kadPublished;
			if (file->GetKadSourceAckNodes() >= 5) {
				++state.kadPublishedWell;
			}
		}
		if (KadSourceReachableByPointer(state.kadPointerLive,
			    file->GetKadSourceAckTime(),
			    file->IsKadSourceAckMarked(),
			    now,
			    KADEMLIAREPUBLISHTIMES)) {
			++state.kadPointerReachable;
		}
	}
	return state;
}

void CSharedFileList::SaveKeywordPublishTimes()
{
	wxMutexLocker lock(list_mut);
	m_keywords->SavePublishTimes(KeywordPublishTimesPath());
}

namespace
{
// A due file whose last storing nodes can't take another publish this minute waits, at most this
// long, while files due after it go first.
constexpr unsigned int MaxKadSourceDeferral = MIN2S(5);

bool KadSourcePublishWaits(const CKnownFile &file, uint32 now, uint32 waitingSince)
{
	return Kademlia::KadSourcePublishWaits(
		file.GetLastPublishTimeKadSrc(), now, waitingSince, MaxKadSourceDeferral, [&file] {
			Kademlia::CUInt128 target;
			target.SetValueBE(file.GetFileHash().GetHash());
			return Kademlia::CSearch::PublishSeedsBusy(target);
		});
}
} // namespace

uint32 CSharedFileList::KadSourcePublishSlots()
{
	const size_t files = GetCount();
	const uint32 needed = Kademlia::KadPublishSlotsNeeded(
		files, Kademlia::KadFilesPerSourceSlot, Kademlia::KAD_SOURCE_PUBLISH_SLOTS.min);
	const uint32 max = thePrefs::GetKadMaxSourcePublishes();
	return Kademlia::CappedKadPublishSlots(needed, max, m_kadSourceSlotsCapped, [&] {
		AddLogLineN(CFormat(_("Your %zu shared files need %u Kad source publish slots, but "
				      "/eMule/KadMaxSourcePublishes in amule.conf allows %u. Some files "
				      "will be republished late.")) %
			    files % needed % max);
	});
}

uint32 CSharedFileList::KadKeywordPublishSlots()
{
	size_t keywords;
	{
		wxMutexLocker lock(list_mut);
		keywords = m_keywords->GetCount();
	}
	const uint32 needed = Kademlia::KadPublishSlotsNeeded(
		keywords, Kademlia::KadKeywordsPerKeywordSlot, Kademlia::KAD_KEYWORD_PUBLISH_SLOTS.min);
	const uint32 max = thePrefs::GetKadMaxKeywordPublishes();
	return Kademlia::CappedKadPublishSlots(needed, max, m_kadKeywordSlotsCapped, [&] {
		AddLogLineN(CFormat(_("Your %zu Kad keywords need %u keyword publish slots, but "
				      "/eMule/KadMaxKeywordPublishes in amule.conf allows %u. Some keywords "
				      "will be republished late.")) %
			    keywords % needed % max);
	});
}

void CSharedFileList::CountKadUnreachedDue(const SKadSourceRoute &route, bool pointerLive, uint32 now)
{
	if (m_kadUnreachedDueCounted != 0 && now - m_kadUnreachedDueCounted < 60) {
		return;
	}
	m_kadUnreachedDueCounted = now;
	uint64 unreached = 0;
	// Only a live pointer makes some files wait.
	if (pointerLive) {
		wxMutexLocker lock(list_mut);
		for (const auto &entry : m_Files_map) {
			const CKnownFile *file = entry.second;
			if (file->IsKadSourcePublishDue(route.mode, route.buddyIP, route.buddyPort, now) &&
				!file->IsKadSourceReachableByPointer(pointerLive, now)) {
				++unreached;
			}
		}
	}
	if ((unreached == 0) != (m_kadUnreachedDue == 0)) {
		AddDebugLogLineN(logKadPublish,
			unreached ? CFormat("Kad source publish order: %llu due files lead nowhere, files "
					    "reachable through our pointer wait") %
					    unreached
				  : CFormat("Kad source publish order: no due file leads nowhere, files "
					    "reachable through our pointer go out"));
	}
	m_kadUnreachedDue = unreached;
}

void CSharedFileList::FillKadSourcePublishOrder()
{
	wxMutexLocker lock(list_mut);
	for (const auto &entry : m_Files_map) {
		if (const uint32 due = entry.second->GetLastPublishTimeKadSrc()) {
			m_srcPublishOrder.Add(due, entry.first);
		}
	}
}

CKnownFile *CSharedFileList::NextKadSourcePublish(uint32 now)
{
	const SKadSourceRoute route = CurrentKadSourceRoute();
	const bool pointerLive =
		route.mode == EKadSourcePublish::Buddy &&
		IsKadPointerLive(m_kadPointer, route.buddyIP, route.buddyPort, now, KADEMLIAREPUBLISHTIMES);
	CountKadUnreachedDue(route, pointerLive, now);
	struct SFiles
	{
		CSharedFileList &list;
		bool pointerLive;
		uint64 unreachedDue;
		CKnownFile *Find(const CMD4Hash &hash) { return list.GetFileByID(hash); }
		CKnownFile *Next() { return list.GetNextKadFile(list.m_srcPublishCursor); }
		static const CMD4Hash &Key(const CKnownFile &file) { return file.GetFileHash(); }
		static uint32 PublishTime(const CKnownFile &file) { return file.GetLastPublishTimeKadSrc(); }
		static bool Waits(const CKnownFile &file, uint32 now, uint32 waitingSince)
		{
			return KadSourcePublishWaits(file, now, waitingSince);
		}
		static void Waited(const CKnownFile &file)
		{
			++Kademlia::CKadSendBudgets::Instance().deferredStarts;
			Kademlia::CUInt128 target;
			target.SetValueBE(file.GetFileHash().GetHash());
			AddDebugLogLineN(
				logKadPublish, "Kad source publish deferred: target=" + target.ToHexString());
		}
		bool Publish(CKnownFile &file) const { return file.PublishSrc(pointerLive, unreachedDue); }
	} files{ *this, pointerLive, m_kadUnreachedDue };
	// Pass over files published in the last 5 h in this tick, rather than one per
	// KADEMLIAPUBLISHTIME. The bound caps the work when few files are due.
	if (!m_srcPublishOrderFilled) {
		m_srcPublishOrderFilled = true;
		FillKadSourcePublishOrder();
	}
	return Kademlia::NextKadSourcePublish(
		m_kadSourceWaits, m_srcPublishOrder, now, std::min<size_t>(100, GetCount()), files);
}

bool CSharedFileList::PublishKadPointer(uint32 now)
{
	const SKadSourceRoute route = CurrentKadSourceRoute();
	if (!IsKadPointerDue(thePrefs::IsKadBuddyPointerEnabled(),
		    route.mode,
		    route.buddyIP,
		    route.buddyPort,
		    m_kadPointer,
		    now)) {
		return false;
	}
	uint8_t sourceID[16];
	uint8_t key[16];
	Kademlia::CKademlia::GetPrefs()->GetClientHash().ToByteArray(sourceID);
	KadPointerKey(sourceID, key);
	const Kademlia::CUInt128 target(key);
	// A lookup still running for an older buddy keeps the slot for the files; it is tried again.
	const bool started = Kademlia::CSearchManager::PrepareLookup(
				     Kademlia::CSearch::STOREPOINTER, true, target) != nullptr;
	if (!started) {
		return false;
	}
	if (theLogger.IsEnabled(logKadPublish)) {
		Kademlia::CPublishMetrics::Instance().PointerStart();
	}
	AddDebugLogLineN(logKadPublish,
		CFormat("Kad buddy pointer publish started: target=%s buddy=%s") % target.ToHexString() %
			Uint32_16toStringIP_Port(route.buddyIP, route.buddyPort));
	m_kadPointer =
		KadPointerStarted(m_kadPointer, route.buddyIP, route.buddyPort, now, KADEMLIAREPUBLISHTIMES);
	return true;
}

void CSharedFileList::KadPointerFinished(uint32 acknowledged)
{
	::KadPointerFinished(m_kadPointer, acknowledged, static_cast<uint32>(time(nullptr)));
}

void CSharedFileList::Publish()
{
	auto &metrics = Kademlia::CPublishMetrics::Instance();
	if (theLogger.IsEnabled(logKadPublish) && metrics.ReportDue(::GetTickCount64())) {
		const auto &lookupIPs = metrics.reportedLookupIPs;
		const auto &publishIPs = metrics.reportedPublishIPs;
		const auto &budgets = Kademlia::CKadSendBudgets::Instance();
		// Busy destinations that are our own contacts point at the first hops of our lookups.
		uint64_t busyContacts = 0;
		if (Kademlia::CKademlia::IsRunning()) {
			for (uint32_t ip : lookupIPs[1]) {
				if (Kademlia::CKademlia::GetRoutingZone()->GetContact(ip, 0, false)) {
					++busyContacts;
				}
			}
		}
		AddDebugLogLineN(logKadPublish,
			CFormat("Kad source publish totals: attempts=%llu start_failures=%llu starts=%llu "
				"seeded_starts=%llu queued=%llu "
				"acknowledged_ips=%llu "
				"finished=%llu zero_ack=%llu cancelled=%llu duration_ms=%llu "
				"max_duration_ms=%llu max_req_per_ip_60s=%llu req_ips_ge6=%zu "
				"req_ips_ge8=%zu "
				"req_ips_gt10=%zu req_ips_ge8_contacts=%llu max_pub_per_ip_60s=%llu "
				"pub_ips_ge2=%zu pub_ips_gt2=%zu omitted_rate_samples=%llu "
				"skipped_req=%llu skipped_src=%llu skipped_key=%llu deferred_starts=%llu "
				"pointer_starts=%llu pointer_queued=%llu pointer_acknowledged=%llu "
				"pointer_zero_ack=%llu bpv_marked=%llu bpv_unkeyed=%llu") %
				metrics.attempts % metrics.startFailures % metrics.starts %
				metrics.seededStarts % metrics.queued % metrics.acknowledged %
				metrics.finished % metrics.zeroAcknowledgements % metrics.cancelled %
				metrics.durationMs % metrics.maxDurationMs % metrics.lookupRequests.peak %
				lookupIPs[0].size() % lookupIPs[1].size() % lookupIPs[2].size() %
				busyContacts % metrics.publishRequests.peak % publishIPs[0].size() %
				publishIPs[1].size() %
				(metrics.lookupRequests.omitted + metrics.publishRequests.omitted) %
				budgets.lookups.skipped % budgets.sourceStores.skipped %
				budgets.keywordStores.skipped % budgets.deferredStarts %
				metrics.pointerStarts % metrics.pointerQueued % metrics.pointerAcknowledged %
				metrics.pointerZeroAcknowledgements % metrics.pointerMarked %
				metrics.pointerUnkeyed);
	}

	// Variables to save cpu.
	unsigned int tNow = time(NULL);

	const SKadPublishFacts publishFacts = CurrentKadPublishFacts();
	if (Kademlia::CKademlia::IsConnected() && PublishesToKad(publishFacts) && GetCount() &&
		Kademlia::CKademlia::GetPublish()) {
		// We are connected to Kad with a route back to us, and Kad is ready to start publishing.
		const bool keywords = PublishesKadKeywords(publishFacts);

		uint32 keywordStarts = 0;
		if (keywords) {
			keywordStarts = Kademlia::KadPublishStartsNow(KadKeywordPublishSlots(),
				Kademlia::CKademlia::GetTotalStoreKey(),
				Kademlia::KadKeywordSlotsPerStart);
		}
		if (keywordStarts != 0) {

			// list_mut serialises CPublishKeywordList access against CUploadDiskIOThread's
			// RemoveFile -> RemoveKeywords path, which mutates pPubKw->references and ref counts
			// from a worker thread. Without the lock the cursor advance and the GetReferences()
			// iteration below race with that path. Kad's StartSearch / Go / GetClosestTo /
			// SendFindValue do not re-enter list_mut, so the lock can be held across the Kad
			// call.
			wxMutexLocker lock(list_mut);

			// We are not at the max simultaneous keyword publishes
			if (tNow >= m_keywords->GetNextPublishTime()) {
				// Pass over keywords that are not due, or cannot publish now, in this tick,
				// rather than one per KADEMLIAPUBLISHTIME. Keywords come due in list order,
				// so checking one per tick reaches most of them a whole pass late, in bursts.
				struct SKeywords
				{
					CPublishKeywordList &list;
					CPublishKeyword *Next()
					{
						CPublishKeyword *keyword = list.GetNextKeyword();
						wxASSERT(!keyword || keyword->GetRefCount() != 0);
						return keyword;
					}
					CPublishKeyword *Find(const wxString &key) { return list.Find(key); }
					static const wxString &Key(const CPublishKeyword &keyword)
					{
						return keyword.GetKeyword();
					}
					static uint32 PublishTime(const CPublishKeyword &keyword)
					{
						return keyword.GetNextPublishTime();
					}
					static bool Due(const CPublishKeyword &keyword, uint32 now)
					{
						return now >= keyword.GetNextPublishTime();
					}
					static bool Start(CPublishKeyword &keyword, uint32 now)
					{
						return StartKeywordPublish(&keyword, now);
					}
				} keywords{ *m_keywords };
				if (!m_keywordPublishOrderFilled) {
					// kadkeywords.dat keeps the publish times, not the order.
					m_keywordPublishOrderFilled = true;
					m_keywords->ForEach([this](const CPublishKeyword &keyword) {
						if (keyword.GetNextPublishTime()) {
							m_keywordPublishOrder.Add(
								keyword.GetNextPublishTime(),
								keyword.GetKeyword());
						}
					});
				}
				const size_t checks =
					std::min<size_t>(100, static_cast<size_t>(m_keywords->GetCount()));
				for (uint32 n = 0; n < keywordStarts; ++n) {
					if (!Kademlia::NextKeywordPublish(
						    m_keywordPublishOrder, tNow, checks, keywords)) {
						break;
					}
				}
				m_keywords->SetNextPublishTime(KADEMLIAPUBLISHTIME + tNow);
			}
		}

		const uint32 sourceSlots = KadSourcePublishSlots();
		if (Kademlia::CKademlia::GetTotalStoreSrc() < sourceSlots) {
			// The pointer goes ahead of the files, in the same slot and under the same limits.
			if (tNow >= m_lastPublishKadSrc && PublishKadPointer(tNow)) {
				m_lastPublishKadSrc = KADEMLIAPUBLISHTIME + tNow;
			}
			if (tNow >= m_lastPublishKadSrc) {
				const uint32 starts = Kademlia::KadPublishStartsNow(sourceSlots,
					Kademlia::CKademlia::GetTotalStoreSrc(),
					Kademlia::KadSourceSlotsPerStart);
				for (uint32 n = 0; n < starts; ++n) {
					CKnownFile *pCurKnownFile = NextKadSourcePublish(tNow);
					if (!pCurKnownFile) {
						break;
					}
					Kademlia::CUInt128 kadFileID;
					kadFileID.SetValueBE(pCurKnownFile->GetFileHash().GetHash());
					const bool started =
						Kademlia::CSearchManager::PrepareLookup(
							Kademlia::CSearch::STOREFILE, true, kadFileID) !=
						nullptr;
					if (theLogger.IsEnabled(logKadPublish)) {
						metrics.Attempt(started);
					}
					if (started) {
						theStats::AddPublishEvent(
							EPublishEvent::KadSourceLookupStarted);
					}
					AddDebugLogLineN(logKadPublish,
						CFormat("Kad source publish attempt: target=%s "
							"started=%u") %
							kadFileID.ToHexString() % started);
					if (!started) {
						pCurKnownFile->SetLastPublishTimeKadSrc(0, 0);
						break;
					}
				}

				m_lastPublishKadSrc = KADEMLIAPUBLISHTIME + tNow;
			}
		}

		if (keywords && Kademlia::CKademlia::GetTotalStoreNotes() < KADEMLIATOTALSTORENOTES) {
			if (tNow >= m_lastPublishKadNotes) {
				CKnownFile *pCurKnownFile = GetNextKadFile(m_notesPublishCursor);
				if (pCurKnownFile) {
					if (pCurKnownFile->PublishNotes()) {
						Kademlia::CUInt128 kadFileID;
						kadFileID.SetValueBE(pCurKnownFile->GetFileHash().GetHash());
						if (Kademlia::CSearchManager::PrepareLookup(
							    Kademlia::CSearch::STORENOTES, true, kadFileID) ==
							NULL)
							pCurKnownFile->SetLastPublishTimeKadNotes(0);
					}
				}

				// even if we did not publish a source, reset the timer so that this list is
				// processed only every KADEMLIAPUBLISHTIME seconds.
				m_lastPublishKadNotes = KADEMLIAPUBLISHTIME + tNow;
			}
		}
	}
}

void CSharedFileList::AddKeywords(CKnownFile *pFile)
{
	m_keywords->AddKeywords(pFile);
}

void CSharedFileList::RemoveKeywords(CKnownFile *pFile)
{
	m_keywords->RemoveKeywords(pFile);
}

void CSharedFileList::VerifyLocalData(const CKnownFile *file) const
{
	if (file)
		file->VerifyLocalData();
}

bool CSharedFileList::RenameFile(CKnownFile *file, const CPath &newName)
{
	// A rename stays in the file's own folder: newName must be a bare file name, never a path. An
	// EC/amuleapi client controls this string, and the completed-file branch below joins it to the
	// file's directory and renames on disk, so a value with a directory component or a ".." element
	// would escape the folder and move the file to an arbitrary location (CWE-22). Refusing it here
	// covers every caller (EC, amuleapi, GUI).
	if (!newName.IsBareFileName()) {
		AddLogWarningC(CFormat(_("Refused to rename '%s' to '%s': the new name must be a plain file "
					 "name, not a path.")) %
			       file->GetFileName() % newName);
		return false;
	}

	if (file->IsPartFile()) {
		CPartFile *pfile = dynamic_cast<CPartFile *>(file);

		if (file->GetStatus() != PS_COMPLETING) {
			pfile->SetFileName(newName);
			pfile->SavePartFile();
			// Else deleting the download leaves its old key pointing at the freed file.
			if (GetFileByID(file->GetFileHash()) == file) {
				RefreshPathIndex(file);
			}

			Notify_SharedFilesUpdateItem(file);
			Notify_DownloadCtrlUpdateItem(file);

			return true;
		}
	} else {
		CPath oldPath = file->GetFilePath().JoinPaths(file->GetFileName());
		CPath newPath = file->GetFilePath().JoinPaths(newName);

		if (CPath::RenameFile(oldPath, newPath)) {
			// Copy the word list, because it is reset on SetFileName() and we want to edit it.
			Kademlia::WordList oldwords = file->GetKadKeywords();
			{
				wxMutexLocker lock(theApp->knownfiles->GetRecordLock());
				file->SetFileName(newName);
			}
			theApp->knownfiles->Save();
			// Renaming a completed file changes its index key just like completion does.
			// Do not index a known file that is no longer shared.
			if (GetFileByID(file->GetFileHash()) != file) {
				Notify_DownloadCtrlUpdateItem(file);
				return true;
			}
			RefreshPathIndex(file);
			if (thePrefs::IsShareExcluded(newName.GetPrintable())) {
				// Remove the old keywords too: SetFileName has already replaced the word
				// list.
				{
					wxMutexLocker lock(list_mut);
					for (const wxString &word : oldwords) {
						m_keywords->RemoveKeyword(word, file);
					}
				}
				RemoveFile(file);
				Notify_DownloadCtrlUpdateItem(file);
				return true;
			}
			RepublishFile(file);

			const Kademlia::WordList &newwords = file->GetKadKeywords();
			Kademlia::WordList::iterator it_old;
			Kademlia::WordList::const_iterator it_new;
			// compare keywords in old and new names
			for (it_new = newwords.begin(); it_new != newwords.end(); ++it_new) {
				for (it_old = oldwords.begin(); it_old != oldwords.end(); ++it_old) {
					if (*it_old == *it_new) {
						break;
					}
				}
				if (it_old != oldwords.end()) {
					// Remove keyword from old name which also exist in new name
					oldwords.erase(it_old);
				} else {
					// This is a new keyword not present in the old name
					m_keywords->AddKeyword(*it_new, file);
				}
			}
			// Remove all remaining old keywords not present in the new name
			for (it_old = oldwords.begin(); it_old != oldwords.end(); ++it_old) {
				m_keywords->RemoveKeyword(*it_old, file);
			}

			Notify_DownloadCtrlUpdateItem(file);
			Notify_SharedFilesUpdateItem(file);

			return true;
		}
	}

	return false;
}

const CPath *CSharedFileList::GetDirForPublicSharedDirName(const wxString &strSharedDir) const
{
	StringPathMap::const_iterator it = m_PublicSharedDirNames.find(strSharedDir);

	if (it != m_PublicSharedDirNames.end()) {
		return &(it->second);
	} else {
		return NULL;
	}
}

wxString CSharedFileList::GetPublicSharedDirName(const CPath &dir)
{
	// The list of shared folders keeps one that is missing, as on an unplugged disk.
	if (!IsShared(dir)) {
		return "";
	}
	// Check if the public name for the directory is cached in our map. Keyed rather than
	// walked: this runs once per shared directory while answering a browse, and comparing
	// every entry with IsSameDir() made it O(directories^2).
	//
	// Under list_mut, like the write further down and like IsShared(). Held for the lookup
	// alone -- not across the IsShared() calls above and below, which take the same
	// non-recursive mutex themselves.
	{
		wxMutexLocker lock(list_mut);
		const std::map<wxString, wxString>::const_iterator cached =
			m_publicNameByDirKey.find(dir.GetDirKey());
		if (cached != m_publicNameByDirKey.end()) {
			// public name for directory was determined earlier
			return cached->second;
		}
	}

	// we store the path separator (forward or back slash) for quick access
	wxChar cPathSeparator = wxFileName::GetPathSeparator();

	// determine and cache the public name for "dir" ...
	// We need to use the 'raw' filename, so the receiving client can recognize it.
	wxString strDirectoryTmp = dir.GetRaw();
	if (strDirectoryTmp.EndsWith(wxString(cPathSeparator))) {
		strDirectoryTmp.RemoveLast();
	}

	wxString strPublicName;
	int iPos;
	// check all the subdirectories in the path for being shared
	// the public name will consist of these concatenated
	while ((iPos = strDirectoryTmp.Find(cPathSeparator, true)) != wxNOT_FOUND) {
		strPublicName = strDirectoryTmp.Right(strDirectoryTmp.Length() - iPos) + strPublicName;
		strDirectoryTmp.Truncate(iPos);
		if (!IsShared(CPath(strDirectoryTmp)))
			break;
	}
	if (!strPublicName.IsEmpty()) {
		// remove first path separator ???
		wxASSERT(strPublicName.GetChar(0) == cPathSeparator);
		strPublicName = strPublicName.Right(strPublicName.Length() - 1);
	} else {
		// A root directory: "C:" on Windows, and nothing is left of "/".
		strPublicName = strDirectoryTmp.IsEmpty() ? wxString(cPathSeparator) : strDirectoryTmp;
	}
	// Now that we have the name, make it unique by appending an index if necessary. Under
	// list_mut for the same reason as the lookup above, and covering both maps together so
	// the pair is never left half-written -- which is what the clear in Reload() is holding
	// the lock against. Safe to take here: every IsShared() call, which takes the same mutex,
	// is behind us.
	wxMutexLocker lock(list_mut);
	if (m_PublicSharedDirNames.find(strPublicName) != m_PublicSharedDirNames.end()) {
		wxString strUniquePublicName;
		for (iPos = 2;; ++iPos) {
			strUniquePublicName = CFormat("%s_%i") % strPublicName % iPos;

			if (m_PublicSharedDirNames.find(strUniquePublicName) ==
				m_PublicSharedDirNames.end()) {
				AddDebugLogLineN(logClient,
					CFormat("Using public name '%s' for directory '%s'") %
						strUniquePublicName % dir.GetPrintable());
				m_publicNameByDirKey[dir.GetDirKey()] = strUniquePublicName;
				m_PublicSharedDirNames.insert(
					std::pair<wxString, CPath>(strUniquePublicName, dir));
				return strUniquePublicName;
			}
			// From eMule: checks whether more than 200 shared folders share the same public name.
			// That can happen when many shared subfolders with the same name live in folders that
			// are not themselves shared, so their names get concatenated -- and those might all
			// be the same. Here for safety, so we do not run out of memory.
			else if (iPos > 200) // Only 200 identical names are indexed.
			{
				return "";
			}
		}
	} else {
		AddDebugLogLineN(logClient,
			CFormat("Using public name '%s' for directory '%s'") % strPublicName %
				dir.GetPrintable());
		m_publicNameByDirKey[dir.GetDirKey()] = strPublicName;
		m_PublicSharedDirNames.insert(std::pair<wxString, CPath>(strPublicName, dir));
		return strPublicName;
	}
}

bool CSharedFileList::IsShared(const CPath &path) const
{
	if (path.IsDir(CPath::exists)) {
		// Under list_mut like every other cache on this class. The lazily built set below is
		// written through a const method, so without it a caller on another thread would be
		// writing a std::set while Reload() cleared it. Today both callers sit in
		// GetPublicSharedDirName() on the main thread and Reload() runs there too, but nothing
		// states that, and this class carries a mutex precisely because the assumption is not
		// general. Neither call site holds the lock, so there is nothing to deadlock against.
		wxMutexLocker lock(list_mut);

		// Both lists below were walked with IsSameDir(), which normalises both paths, and
		// GetPublicSharedDirName() calls this once per shared directory while answering a browse
		// -- O(directories^2), and the other half of the 53 s freeze in issue #898. Keyed
		// instead, built once and dropped in Reload() where the set can change.
		if (!m_sharedDirKeysBuilt) {
			const unsigned folderCount = theApp->glob_prefs->shareddir_list.size();
			for (unsigned i = 0; i < folderCount; ++i) {
				m_sharedDirKeys.insert(theApp->glob_prefs->shareddir_list[i].GetDirKey());
			}
			// category 0 is incoming
			for (unsigned i = 0; i < theApp->glob_prefs->GetCatCount(); ++i) {
				m_sharedDirKeys.insert(theApp->glob_prefs->GetCategory(i)->path.GetDirKey());
			}
			m_sharedDirKeysBuilt = true;
		}

		if (m_sharedDirKeys.count(path.GetDirKey()) != 0) {
			return true;
		}
	}

	return false;
}

void CSharedFileList::CheckAICHHashes(const std::list<CAICHHash> &hashes)
{
	// Index the master-hash list up front: the inner check is otherwise a linear std::find
	// over `hashes` for every shared file, making the whole loop O(N*M). On sharesets of 100
	// k+ files (issue #745) that walk holds `list_mut` long enough to freeze the GUI for
	// minutes. An unordered_set keyed on CAICHHash (std::hash specialisation in SHAHashSet.h)
	// makes each lookup O(1) average and drops the total to O(N + M).
	const std::unordered_set<CAICHHash> hashIndex(hashes.begin(), hashes.end());

	wxMutexLocker locker(list_mut);

	// Now we check that all files which are in the sharedfilelist have a
	// corresponding hash in our list. Those who don't are queued for hashing.
	CKnownFileMap::iterator it = m_Files_map.begin();
	for (; it != m_Files_map.end(); ++it) {
		const CKnownFile *file = it->second;

		if (file->IsPartFile() == false) {
			CAICHHashSet *hashset = file->GetAICHHashset();

			if (hashset->GetStatus() == AICH_HASHSETCOMPLETE) {
				if (hashIndex.count(hashset->GetMasterHash()) > 0) {
					continue;
				}
			}

			hashset->SetStatus(AICH_ERROR);

			CThreadScheduler::AddTask(new CHashingTask(file));
		}
	}
}

// File_checked_for_headers
