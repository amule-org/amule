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
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

#include <muleunit/test.h>

#include "MainLoopWakeGate.h"
#include <atomic>
#include <chrono>
#include <future>
#include <thread>

using namespace muleunit;

DECLARE_SIMPLE(MainLoopWakeGate)

TEST(MainLoopWakeGate, WakesUntilClosed)
{
	CMainLoopWakeGate gate;
	int wakes = 0;
	gate.Wake([&] { ++wakes; });
	gate.Close();
	gate.Wake([&] { ++wakes; });

	ASSERT_EQUALS(1, wakes);
}

TEST(MainLoopWakeGate, WakeCanNest)
{
	CMainLoopWakeGate gate;
	int wakes = 0;
	gate.Wake([&] {
		gate.Wake([&] { ++wakes; });
		++wakes;
	});

	ASSERT_EQUALS(2, wakes);
}

TEST(MainLoopWakeGate, CloseWaitsForAWakeInFlight)
{
	CMainLoopWakeGate gate;
	std::promise<void> entered;
	std::promise<void> release;
	std::atomic<bool> wakeDone{ false };
	std::thread waker([&] {
		gate.Wake([&] {
			entered.set_value();
			release.get_future().wait();
			wakeDone = true;
		});
	});
	entered.get_future().wait();

	bool doneAtClose = false;
	std::thread closer([&] {
		gate.Close();
		doneAtClose = wakeDone;
	});
	// Lets the closer reach Close() first. Without it, a gate with no lock could still pass.
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	release.set_value();
	waker.join();
	closer.join();

	ASSERT_TRUE(doneAtClose);
}
