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

#include "MuleNotebook.h"

#ifdef __WXOSX_COCOA__
#import <AppKit/AppKit.h>

// Event monitors need blocks, which GCC builds lack.
#ifdef __BLOCKS__
void *MonitorTabDoubleClicks(wxNotebook *notebook)
{
	id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown
							   handler:^NSEvent *(NSEvent *event) {
		NSTabView *view = (NSTabView *)notebook->GetHandle();
		if ([event clickCount] != 2 || [event window] != [view window]) {
			return event;
		}
		const NSPoint location = [event locationInWindow];
		NSView *hit = [[[view window] contentView] hitTest:location];
		const NSPoint point = [view convertPoint:location fromView:nil];
		// A click on the tab view itself already reaches wx.
		if (hit == view || ![hit isDescendantOf:view] || ![view tabViewItemAtPoint:point]) {
			return event;
		}
		wxMouseEvent dclick(wxEVT_LEFT_DCLICK);
		dclick.SetEventObject(notebook);
		dclick.SetId(notebook->GetId());
		dclick.SetPosition(wxPoint(point.x, [view isFlipped] ? point.y : NSHeight([view bounds]) - point.y));
		dclick.SetLeftDown(true);
		dclick.m_clickCount = 2;
		notebook->HandleWindowEvent(dclick);
		return event;
	}];
	return [monitor retain];
}

void StopTabDoubleClickMonitor(void *monitor)
{
	if (monitor) {
		[NSEvent removeMonitor:(id)monitor];
		[(id)monitor release];
	}
}
#else
void *MonitorTabDoubleClicks(wxNotebook *)
{
	return nullptr;
}

void StopTabDoubleClickMonitor(void *)
{
}
#endif
#endif
