//
// This file is part of the aMule Project.
//
// Copyright (c) 2006-2011 Mikkel Schubert ( xaignar@amule.org / http://www.amule.org )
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

#include "ThreadScheduler.h" // Interface declarations
#include "Logger.h"          // Needed for Add(Debug)LogLine{C,N}
#include <common/Format.h>   // Needed for CFormat
#include "ScopedPtr.h"       // Needed for CScopedPtr

#include <algorithm> // Needed for std::sort		// Do_not_auto_remove (mingw-gcc-3.4.5)

//! Global lock the scheduler and its thread.
static wxMutex s_lock;
//! Pointer to the global scheduler instance (automatically instantiated).
static CThreadScheduler *s_scheduler = NULL;
//! Specifies if the scheduler is running.
static bool s_running = false;
//! Specifies if the global scheduler has been terminated.
static bool s_terminated = false;

/**
 * Used in a custom implementation of wxThreadHelper.
 *
 * wxThreadHelper is avoided because it uses wxThread::Kill, which the docs warn against repeatedly
 * and which it even calls in its destructor; and because managing the thread object is difficult,
 * the only way to destroy it being to create a new thread.
 */
class CTaskThread : public CMuleThread
{
public:
	CTaskThread(CThreadScheduler *owner)
	: CMuleThread(wxTHREAD_JOINABLE)
	, m_owner(owner)
	{
	}

	//! For simplicity's sake, all code is placed in CThreadScheduler::Entry
	void *Entry() { return m_owner->Entry(); }

private:
	//! The scheduler owning this thread.
	CThreadScheduler *m_owner;
};

void CThreadScheduler::Start()
{
	wxMutexLocker lock(s_lock);

	s_running = true;
	s_terminated = false;

	// Ensures that a thread is started if tasks are already waiting.
	if (s_scheduler) {
		AddDebugLogLineN(logThreads, "Starting scheduler");
		s_scheduler->CreateSchedulerThread();
	}
}

void CThreadScheduler::Terminate()
{
	AddDebugLogLineN(logThreads, "Terminating scheduler");
	CThreadScheduler *ptr = NULL;

	{
		wxMutexLocker lock(s_lock);

		// Safely unlink the scheduler, as to avoid race-conditions.
		ptr = s_scheduler;
		s_running = false;
		s_terminated = true;
		s_scheduler = NULL;
	}

	delete ptr;
	AddDebugLogLineN(logThreads, "Scheduler terminated");
}

bool CThreadScheduler::AddTask(CThreadTask *task, Overwrite overwrite)
{
	return AddTaskInternal(task, overwrite, false);
}

bool CThreadScheduler::AddTaskIfNoneOfType(CThreadTask *task)
{
	return AddTaskInternal(task, Overwrite::Never, true);
}

bool CThreadScheduler::HasTaskOfType(const wxString &type)
{
	wxMutexLocker lock(s_lock);
	if (!s_scheduler) {
		return false;
	}
	const auto existing = s_scheduler->m_taskDescs.find(type);
	return existing != s_scheduler->m_taskDescs.end() && !existing->second.empty();
}

bool CThreadScheduler::AddTaskInternal(CThreadTask *task, Overwrite overwrite, bool uniqueType)
{
	wxMutexLocker lock(s_lock);

	// When terminated (on shutdown), all tasks are ignored.
	if (s_terminated) {
		AddDebugLogLineN(logThreads, "Task discarded: " + task->GetDesc());
		delete task;
		return false;
	} else if (s_scheduler == NULL) {
		s_scheduler = new CThreadScheduler();
		AddDebugLogLineN(logThreads, "Scheduler created.");
	}

	if (uniqueType) {
		const auto existing = s_scheduler->m_taskDescs.find(task->GetType());
		if (existing != s_scheduler->m_taskDescs.end() && !existing->second.empty()) {
			delete task;
			return false;
		}
	}
	return s_scheduler->DoAddTask(task, overwrite);
}

/** Returns string representation of error code. */
static wxString GetErrMsg(wxThreadError err)
{
	switch (err) {
	case wxTHREAD_NO_ERROR:
		return "wxTHREAD_NO_ERROR";
	case wxTHREAD_NO_RESOURCE:
		return "wxTHREAD_NO_RESOURCE";
	case wxTHREAD_RUNNING:
		return "wxTHREAD_RUNNING";
	case wxTHREAD_NOT_RUNNING:
		return "wxTHREAD_NOT_RUNNING";
	case wxTHREAD_KILLED:
		return "wxTHREAD_KILLED";
	case wxTHREAD_MISC_ERROR:
		return "wxTHREAD_MISC_ERROR";
	default:
		return "Unknown error";
	}
}

void CThreadScheduler::CreateSchedulerThread()
{
	// Not IsAlive(): a worker that found the queue empty stays alive for a moment after
	// releasing s_lock, and a task added then would wait for the next AddTask.
	if (m_threadRunning || m_tasks.empty()) {
		return;
	}

	// A thread can only be run once, so the old one must be safely disposed of. It has left
	// its loop and no longer takes s_lock, so joining it here cannot deadlock.
	if (m_thread) {
		AddDebugLogLineN(logThreads, "CreateSchedulerThread: Disposing of old thread.");
		m_thread->Wait(wxTHREAD_WAIT_BLOCK);
		delete m_thread;
	}

	m_thread = new CTaskThread(this);

	wxThreadError err = m_thread->Create();
	if (err == wxTHREAD_NO_ERROR) {
		// Try to avoid reducing the latency of the main thread
		m_thread->SetPriority(WXTHREAD_MIN_PRIORITY);

		err = m_thread->Run();
		if (err == wxTHREAD_NO_ERROR) {
			m_threadRunning = true;
			AddDebugLogLineN(logThreads, "Scheduler thread started");
			return;
		} else {
			AddDebugLogErrorC(
				logThreads, "Error while starting scheduler thread: " + GetErrMsg(err));
		}
	} else {
		AddDebugLogErrorC(logThreads, "Error while creating scheduler thread: " + GetErrMsg(err));
	}

	// Creation or running failed.
	m_thread->Stop();
	delete m_thread;
	m_thread = NULL;
}

/** This is the sorter functor for the task-queue. */
struct CTaskSorter
{
	bool operator()(const CThreadScheduler::CEntryPair &a, const CThreadScheduler::CEntryPair &b)
	{
		if (a.first->GetPriority() != b.first->GetPriority()) {
			return a.first->GetPriority() > b.first->GetPriority();
		}

		// Compare tasks numbers.
		return a.second < b.second;
	}
};

CThreadScheduler::CThreadScheduler()
: m_tasksDirty(false)
, m_thread(NULL)
, m_threadRunning(false)
, m_currentTask(NULL)
{
}

CThreadScheduler::~CThreadScheduler()
{
	if (m_thread) {
		m_thread->Stop();
		delete m_thread;
	}
	// The worker owns only its current task; queued snapshots are still ours on shutdown.
	for (const CEntryPair &entry : m_tasks) {
		delete entry.first;
	}
}

size_t CThreadScheduler::GetTaskCount() const
{
	wxMutexLocker lock(s_lock);

	return m_tasks.size();
}

size_t CThreadScheduler::GetPendingCount(const wxString &type)
{
	wxMutexLocker lock(s_lock);

	if (s_scheduler == nullptr) {
		return 0;
	}

	// m_taskDescs keeps the running task until it completes, so a batch does not read as finished
	// while its last task runs. Not a walk of m_tasks: AddFile calls this once per hashed file.
	const CTypeMap &byType = s_scheduler->m_taskDescs;
	if (!type.IsEmpty()) {
		const auto it = byType.find(type);
		return it == byType.end() ? 0 : it->second.size();
	}

	size_t count = 0;
	for (const auto &entry : byType) {
		count += entry.second.size();
	}
	return count;
}

bool CThreadScheduler::DoAddTask(CThreadTask *task, Overwrite overwrite)
{
	// GetTick is too lowres, so we just use a counter to ensure that
	// the sorted order will match the order in which the tasks were added.
	static unsigned taskAge = 0;

	// Get the map for this task type, implicitly creating it as needed.
	CDescMap &map = m_taskDescs[task->GetType()];

	CDescMap::value_type entry(task->GetDesc(), task);
	if (map.insert(entry).second) {
		AddDebugLogLineN(logThreads, "Task scheduled: " + task->GetType() + " - " + task->GetDesc());
		m_tasks.push_back(CEntryPair(task, taskAge++));
		m_tasksDirty = true;
	} else if (overwrite == Overwrite::Always ||
		   (overwrite == Overwrite::LowerPriority &&
			   task->GetPriority() > map[task->GetDesc()]->GetPriority())) {
		AddDebugLogLineN(
			logThreads, "Task overwritten: " + task->GetType() + " - " + task->GetDesc());

		CThreadTask *existingTask = map[task->GetDesc()];
		if (m_currentTask == existingTask) {
			// The duplicate is already being executed, abort it.
			m_currentTask->m_abort = true;
		} else {
			// Not started yet. Its queue entry must go too, or the worker runs freed memory.
			wxCHECK2(map.erase(existingTask->GetDesc()), /* Do nothing. */);
			const auto isExisting = [existingTask](const CEntryPair &queued) {
				return queued.first == existingTask;
			};
			m_tasks.erase(
				std::remove_if(m_tasks.begin(), m_tasks.end(), isExisting), m_tasks.end());
			delete existingTask;
		}

		m_tasks.push_back(CEntryPair(task, taskAge++));
		map[task->GetDesc()] = task;
		m_tasksDirty = true;
	} else {
		AddDebugLogLineN(logThreads,
			"Duplicate task, discarding: " + task->GetType() + " - " + task->GetDesc());
		delete task;
		return false;
	}

	if (s_running) {
		CreateSchedulerThread();
	}

	return true;
}

void *CThreadScheduler::Entry()
{
	AddDebugLogLineN(logThreads, "Entering scheduling loop");

	while (!m_thread->TestDestroy()) {
		CScopedPtr<CThreadTask> task(NULL);

		{
			wxMutexLocker lock(s_lock);

			// Resort tasks by priority/age if list has been modified.
			if (m_tasksDirty) {
				AddDebugLogLineN(logThreads, "Resorting tasks");
				std::sort(m_tasks.begin(), m_tasks.end(), CTaskSorter());
				m_tasksDirty = false;
			} else if (m_tasks.empty()) {
				AddDebugLogLineN(logThreads, "No more tasks, stopping");
				m_threadRunning = false;
				break;
			}

			// Select the next task
			task.reset(m_tasks.front().first);
			m_tasks.pop_front();
			m_currentTask = task.get();
		}

		AddDebugLogLineN(logThreads, "Current task: " + task->GetType() + " - " + task->GetDesc());
		// Execute the task
		task->m_owner = m_thread;
		task->Entry();
		task->OnExit();

		// Check if this was the last task of this type
		bool isLastTask = false;

		{
			wxMutexLocker lock(s_lock);

			// If the task has been aborted the entry now refers to a different task, so
			// do not remove it. That also means it cannot be the last task of this
			// type.
			if (!task->m_abort) {
				AddDebugLogLineN(logThreads,
					CFormat("Completed task '%s%s', %u tasks remaining.") %
						task->GetType() %
						(task->GetDesc().IsEmpty() ? wxString()
									   : (" - " + task->GetDesc())) %
						m_tasks.size());

				CDescMap &map = m_taskDescs[task->GetType()];
				if (!map.erase(task->GetDesc())) {
					wxFAIL;
				} else if (map.empty()) {
					m_taskDescs.erase(task->GetType());
					isLastTask = true;
				}
			}

			m_currentTask = NULL;
		}

		if (isLastTask) {
			// Allow the task to signal that all sub-tasks have been completed
			AddDebugLogLineN(logThreads, "Last task, calling OnLastTask");
			task->OnLastTask();
		}
	}

	AddDebugLogLineN(logThreads, "Leaving scheduling loop");

	return 0;
}

CThreadTask::CThreadTask(const wxString &type, const wxString &desc, ETaskPriority priority)
: m_type(type)
, m_desc(desc)
, m_priority(priority)
, m_owner(NULL)
, m_abort(false)
{
}

CThreadTask::~CThreadTask() {}

void CThreadTask::OnLastTask()
{
	// Does nothing by default.
}

void CThreadTask::OnExit()
{
	// Does nothing by default.
}

bool CThreadTask::TestDestroy() const
{
	wxCHECK(m_owner, m_abort);

	return m_abort || m_owner->TestDestroy();
}

const wxString &CThreadTask::GetType() const
{
	return m_type;
}

const wxString &CThreadTask::GetDesc() const
{
	return m_desc;
}

ETaskPriority CThreadTask::GetPriority() const
{
	return m_priority;
}

// File_checked_for_headers
