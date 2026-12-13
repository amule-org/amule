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

#ifndef MODALEVENTPUMP_H
#define MODALEVENTPUMP_H

#include <wx/app.h>
#include <wx/timer.h>

#ifdef __WXMAC__
constexpr bool kNativeModalPausesEvents = true;
#else
constexpr bool kNativeModalPausesEvents = false;
#endif

// Declare one before a native modal dialog: on macOS the box opens with queued wx events paused
// (the core timer in aMule, the EC socket in amuleGUI), and timers still fire, so one runs them
// meanwhile. CamuleApp::ShowAlert does this for every box it opens; library units that cannot
// reach theApp declare it themselves.
class CModalEventPump
{
public:
	CModalEventPump()
	{
		if (kNativeModalPausesEvents) {
			m_pump.Bind(wxEVT_TIMER, [](wxTimerEvent &) { wxTheApp->ProcessPendingEvents(); });
			m_pump.Start(50);
		}
	}

private:
	wxTimer m_pump;
};

#endif // MODALEVENTPUMP_H
