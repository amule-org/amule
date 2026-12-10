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

#include "MacCellToolTip.h"

#import <AppKit/AppKit.h>
#include <wx/window.h>

wxString AskCellToolTip(wxWindow *list)
{
	NSOutlineView *view = [static_cast<NSScrollView *>(list->GetHandle()) documentView];
	id<NSOutlineViewDelegate> delegate = [view delegate];
	if (![delegate respondsToSelector:@selector(outlineView:toolTipForCell:rect:tableColumn:item:mouseLocation:)]) {
		return "no per-cell tooltips";
	}
	// Cocoa passes the row's item, which the delegate ignores: it answers for the row under
	// the pointer, and the test puts the pointer on the first row.
	id item = [view numberOfRows] > 0 ? [view itemAtRow:0] : nil;
	if (item == nil) {
		return "no row to ask about";
	}
	NSCell *cell = [[[NSCell alloc] init] autorelease];
	NSRect rect = NSZeroRect;
	NSString *tip = [delegate outlineView:view
				toolTipForCell:cell
					  rect:&rect
				   tableColumn:[[view tableColumns] firstObject]
					  item:item
				 mouseLocation:NSZeroPoint];
	return tip == nil ? wxString() : wxString::FromUTF8([tip UTF8String]);
}
