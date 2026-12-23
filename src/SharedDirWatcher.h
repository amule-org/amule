//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

#ifndef SHAREDDIRWATCHER_H
#define SHAREDDIRWATCHER_H

#include <wx/event.h>
#include <wx/timer.h>
#include <wx/fswatcher.h>

#ifndef __WXMSW__
#include <sys/types.h>
#endif

#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include <common/Path.h>

#include "Types.h"

class CSharedFileList;

// Watches every directory in CPreferences::shareddir_list for file/dir creation, deletion, rename
// and modification, and triggers a debounced CSharedFileList::Reload() so newly-added files become
// shared without a manual "Reload shared files" click.
//
// New subdirectories created under a recursive share root are auto-added to shareddir_list so the
// watcher keeps following them. They are not saved: the next load expands the root again.
//
// Backends come from wxFileSystemWatcher: inotify on Linux, FSEvents on macOS,
// ReadDirectoryChangesW on Windows, kqueue on BSD. AddTree() handles the initial recursive setup;
// new subdirs are re-Added individually as they are discovered.
class CSharedDirWatcher : public wxEvtHandler
{
public:
	explicit CSharedDirWatcher(CSharedFileList *parent);
	~CSharedDirWatcher();

	// Start watching every path in shareddir_list. Safe to call when
	// already enabled -- no-op in that case.
	void Enable();

	// Stop watching. The watcher object itself is freed from the event queue rather than here
	// -- see Disable(). Safe to call when already disabled.
	void Disable();

	bool IsEnabled() const { return m_watcher != NULL; }

	// Called from CSharedFileList::Reload() after the list has been rebuilt. Re-walks
	// shareddir_list and updates the watcher's path set, so removed dirs stop firing events and
	// newly-added ones start.
	void Refresh();

	// For a shareddir_list rebuilt while events can still arrive.
	void InvalidateSharedDirKeys() { m_sharedDirKeysValid = false; }

	// Event-type flags accumulated for one pending path between fs-watcher delivery and
	// debounce flush. Stored as ints so wxFSW_EVENT_* need not be exposed to includers.
	struct PendingPathEvents
	{
		int flags;          // bitmask of wxFSW_EVENT_CREATE/DELETE/MODIFY
		wxString renamedTo; // populated for RENAME; empty otherwise
	};

private:
	void OnFileSystemEvent(wxFileSystemWatcherEvent &event);
	void OnDebounceTimer(wxTimerEvent &event);
#ifdef __APPLE__
	// macOS amuled (wxAppConsole) does not spin the main thread's CFRunLoop, so FSEvents
	// callbacks scheduled by wx never deliver; a periodic non-blocking drain fixes that without
	// a dedicated thread. No-op under aMule.app.
	void OnMacRunLoopPump(wxTimerEvent &event);
#endif

	// Walk shareddir_list and Add() every path. Per-path errors are logged but do not abort the
	// rest, so a single Linux max_user_watches refusal does not blank the whole watcher.
	void RegisterAllPaths();

	// Coalesce a burst of FS events into per-path deltas applied on the debounce-timer flush.
	// Resets the 5-second timer on every new event; processing runs when the timer finally
	// fires.
	void ScheduleProcessing();

	// Walk m_pendingEvents and apply each one to CSharedFileList. Skipped when a resync is owed
	// from a wxFSW_EVENT_WARNING / _ERROR since the last flush: the backend has signalled it
	// dropped events, so the incremental view cannot be trusted and the bulk Reload() takes
	// over.
	void FlushPendingEvents();

	// Append a newly-created directory to shareddir_list, if not already there, and start
	// watching it. Used for the "auto-share new subdirs of watched parents" behaviour.
	void RegisterNewSubdirectory(const wxString &path);

#ifndef __WXOSX__
	// Call before each Add(). inotify keys a watch by inode and refuses a second path to a
	// watched directory. If `dir` moved from another path, this drops the old one. If `dir` is a
	// symlink to a watched directory, it returns false: that watch reports the events, under the
	// target's name.
	bool PrepareWatch(const CPath &dir);
#endif

	// Tear down a renamed-away or deleted shared dir: detach its subtree, drop it from the
	// runtime shared set and its watch. Never touches the user's explicit/recursive config.
	void HandleDirRemoved(const wxString &path);

	// Shared roots and Incoming folders that do not exist get no watch, and nothing reports
	// their return: a drive or network share mounted after aMule starts, a root renamed away
	// and back. These keep them on a list that a thread checks every 30 s; one that is back
	// gets a reload.
	void NoteMissingRoot(const CPath &root);
	bool IsConfiguredRoot(const CPath &dir) const;
	void OnMissingRootTimer(wxTimerEvent &event);
	void OnMissingRootBack(const wxString &root);

	// Is `path` in the runtime shared set? Distinguishes a dir event from a
	// file event once the path is gone from disk.
	bool IsInSharedSet(const wxString &path);
	const CDirKeySet &SharedDirKeys();
	// Is the file at `filePath` inside an excluded folder of a recursive share?
	bool IsInExcludedFolder(const wxString &filePath) const;

	// Closes the inotify/kqueue race window inside RegisterNewSubdirectory: between the kernel
	// mkdir and our wxFileSystemWatcher::Add(), anything created inside the new directory fires
	// on a watch that does not exist yet and is silently dropped. Walks `parent` once the watch
	// is in place and feeds existing entries through NotifyPathAdded and
	// RegisterNewSubdirectory, so the catch-up matches what the live event path would have
	// done. Idempotent.
	void ScanNewSubdirRace(const CPath &parent);

	// Recursively walk each path in shareddir_list and add any subdir not already listed. The
	// "cold" twin of RegisterNewSubdirectory: the watcher only fires CREATE events post-
	// Enable(), so without this a /Music share that grew three albums while aMule was offline
	// would never see them.
	void ColdDiscoverSubdirs();

	// Recursive walker used by ColdDiscoverSubdirs. Visits every subdirectory of `root`,
	// inserting each one not already in `known` into `known` and `out`. Always recurses, even
	// through known subdirs, so a tree whose top layer is in shareddir_list but whose deeper
	// layers are not is still fully covered.
	void WalkForUnknownSubdirs(const CPath &root, std::set<wxString> &known, std::vector<CPath> &out);

	// Destroy the watchers Disable() detached. Queued with CallAfter() so the delete lands
	// between dispatches; also called by the destructor for whatever the queue never reached.
	void ReapPendingWatchers();

	// Stop the debounce (and, on macOS, the run-loop pump) timer. Shared
	// by Disable() and the destructor.
	void StopTimers();

	CSharedFileList *m_parent;
	wxFileSystemWatcher *m_watcher;
	//! Watchers detached by Disable() and not yet destroyed. ~wxFileSystemWatcher frees the
	//! wxFDIOEventLoopSourceHandler wx registered for its inotify fd, and
	//! wxEpollDispatcher::Dispatch walks a snapshot of the ready events without re-checking any
	//! handler -- so freeing one from inside an event handler makes that loop call a virtual on
	//! freed memory. Destruction is therefore deferred to the pending-event queue, which the
	//! loop drains before it dispatches.
	std::vector<wxFileSystemWatcher *> m_pendingDelete;
	wxTimer m_debounceTimer;

	// Per-path accumulator, keyed on the raw filesystem path. Events coalesce per path: a
	// CREATE followed by N MODIFYs followed by CLOSE_WRITE on the same file becomes a single
	// dispatch on the debounce flush. RENAME stores the destination in `renamedTo`.
	std::unordered_map<wxString, PendingPathEvents> m_pendingEvents;

	// Why a full-reload resync is owed; cleared once the fallback fires.
	//
	// ResyncDroppedEvents means the backend reported overflow or drop (inotify queue overflow,
	// kqueue race, ReadDirectoryChangesW buffer exhaust), so FlushPendingEvents() falls back to
	// the bulk Reload() and logs a real fault.
	//
	// ResyncColdDiscovery means subdirectories simply appeared while aMule was not running.
	// Nothing failed. Both reasons used to share one bool and so one message, which reported
	// this routine case as a watcher failure, in red.
	//
	// It is hard to provoke: ReloadSharedFolders expands recursive roots into the shared-dir
	// union and the startup Reload runs before the watcher is enabled, so ColdDiscoverSubdirs
	// normally finds nothing. What remains is the narrow window where a directory appears
	// between that Reload and Enable().
	enum ResyncReason
	{
		ResyncNone,
		//! Backend overflow/error: per-path deltas untrustworthy.
		ResyncDroppedEvents,
		//! New subdirs found at startup; nothing failed.
		ResyncColdDiscovery,
		//! A watched volume was unmounted; the kernel dropped its watches.
		ResyncUnmount,
	};
	ResyncReason m_resyncReason = ResyncNone;
	//! Subdirectory count for the ResyncColdDiscovery message.
	unsigned m_coldDiscoveredDirs = 0;
	// macOS: recursive roots whose symlink-resolved form differs, as FSEvents reports them.
	std::vector<CPath> m_resolvedRecursiveRoots;
	// shareddir_list, indexed for the per-event lookups. Rebuilt on first use after Enable(),
	// Refresh() or InvalidateSharedDirKeys(); a reload calls the last as soon as it has rebuilt the
	// list, since events are handled during its walk. The watcher's own edits keep it in step.
	CDirKeySet m_sharedDirKeys;
	bool m_sharedDirKeysValid = false;
	// Set by an unmount: the next Refresh() removes the watches with no owner; see Refresh().
	bool m_watchesLost = false;
	std::vector<CPath> m_missingRoots;
	wxTimer m_missingRootTimer;
	// Shared with the check thread, which can outlive this object while blocked on a dead mount.
	struct RootCheck;
	std::shared_ptr<RootCheck> m_rootCheck;
#if !defined(__WXMSW__) && !defined(__WXOSX__)
	// The path each watched directory was added under.
	std::map<std::pair<dev_t, ino_t>, CPath> m_watchedInodes;
#endif
#ifdef __APPLE__
	wxTimer m_macPumpTimer;
#endif

	DECLARE_EVENT_TABLE()
};

#endif // SHAREDDIRWATCHER_H
