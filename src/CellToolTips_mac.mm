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

#include "CellToolTips_mac.h"

#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#include <wx/weakref.h>
#include <wx/window.h>

@interface AMuleCellToolTipSource : NSObject {
@public
	wxWeakRef<wxWindow> list;
	wxString (*tipAt)(wxWindow *);
}
@end

@implementation AMuleCellToolTipSource
@end

namespace
{
char s_sourceKey;

// Kept on the scroll view: wx replaces the outline view inside it when its columns are cleared.
NSString *ToolTipForCell(id, SEL, NSOutlineView *view, NSCell *, NSRectPointer, NSTableColumn *, id, NSPoint)
{
	NSScrollView *scroll = [view enclosingScrollView];
	AMuleCellToolTipSource *source = scroll == nil ? nil : objc_getAssociatedObject(scroll, &s_sourceKey);
	if (source == nil || !source->list) {
		return nil;
	}
	const wxString tip = source->tipAt(source->list);
	return tip.empty() ? nil : [NSString stringWithUTF8String:tip.utf8_str()];
}
}

void MacEnableCellToolTips(wxWindow *list, wxString (*tipAt)(wxWindow *))
{
	NSScrollView *scroll = static_cast<NSScrollView *>(list->GetHandle());
	NSOutlineView *view = [scroll documentView];
	id delegate = [view delegate];
	if (delegate == nil) {
		return;
	}

	AMuleCellToolTipSource *source = [[AMuleCellToolTipSource alloc] init];
	source->list = list;
	source->tipAt = tipAt;
	objc_setAssociatedObject(scroll, &s_sourceKey, source, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	[source release];

	// wx's outline view is its own delegate and has no per-cell tooltips; a view without our
	// source answers nil, as before.
	const SEL selector = @selector(outlineView:toolTipForCell:rect:tableColumn:item:mouseLocation:);
	if (![delegate respondsToSelector:selector]) {
		const objc_method_description method =
			protocol_getMethodDescription(@protocol(NSOutlineViewDelegate), selector, NO, YES);
		class_addMethod([delegate class], selector, reinterpret_cast<IMP>(ToolTipForCell), method.types);
	}
	// The table checks which delegate methods exist only when its delegate is set.
	[view setDelegate:nil];
	[view setDelegate:delegate];
}
