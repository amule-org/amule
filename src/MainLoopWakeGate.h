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

#ifndef MAINLOOPWAKEGATE_H
#define MAINLOOPWAKEGATE_H

#include <mutex>

// Passes wake-ups of the main event loop until Close(). wx wakes the loop for each queued event,
// reads the loop pointer without a lock, and deletes the loop once it exits.
class CMainLoopWakeGate
{
public:
	// Runs wake() unless Close() has run.
	template <typename F> void Wake(F &&wake)
	{
		std::lock_guard<std::recursive_mutex> lock(m_lock);
		if (!m_closed) {
			wake();
		}
	}

	// Waits for a wake() in flight, so none runs once this returns.
	void Close()
	{
		std::lock_guard<std::recursive_mutex> lock(m_lock);
		m_closed = true;
	}

private:
	// Recursive: wx can log from inside a wake-up, and the log line wakes the loop again.
	std::recursive_mutex m_lock;
	bool m_closed = false;
};

#endif // MAINLOOPWAKEGATE_H
