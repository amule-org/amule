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

#include <muleunit/test.h>

#include "Timer.h"
#include <atomic>
#include <wx/utils.h>

using namespace muleunit;

DECLARE_SIMPLE(Timer)

namespace
{
// Counts what a timer queues. Timer threads call QueueEvent() under the timer's lock.
class CCountingHandler : public wxEvtHandler
{
public:
	void QueueEvent(wxEvent *event) override
	{
		delete event;
		++m_queued;
	}

	std::atomic<int> m_queued{ 0 };
};

bool WaitForEvent(const CCountingHandler &owner)
{
	for (int i = 0; i < 200 && owner.m_queued == 0; ++i) {
		wxMilliSleep(10);
	}
	return owner.m_queued > 0;
}
} // namespace

// The main loop's exit calls StopAllEvents(), since wx deletes the loop that each queued event
// wakes.
TEST(Timer, StopAllEventsEndsQueueing)
{
	CCountingHandler owner;
	CTimer running(&owner, 1);
	ASSERT_TRUE(running.Start(1));
	ASSERT_TRUE(WaitForEvent(owner));

	CTimer::StopAllEvents();
	const int queued = owner.m_queued;
	CTimer late(&owner, 2);
	late.Start(1);
	wxMilliSleep(50);

	ASSERT_EQUALS(queued, owner.m_queued.load());
	ASSERT_FALSE(running.IsRunning());
	ASSERT_FALSE(late.IsRunning());
}
