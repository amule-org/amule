// Copyright (c) 2026 aMule Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef CLIPBOARDLINKUI_H
#define CLIPBOARDLINKUI_H

#include "ClipboardLinkSuggestion.h"
#include "MuleTextCtrl.h"
#include <wx/weakref.h>

// The injected clipboard reader is called only after every UI gate passes. Recheck all gates
// afterwards, because native clipboard access can dispatch other events.
template <typename CanRead, typename ReadClipboard, typename Classify>
void OfferClipboardLinksToField(CMuleTextCtrl *field,
	ClipboardLinkSuggestion &suggestion,
	CanRead canRead,
	ReadClipboard readClipboard,
	Classify classify)
{
	const wxWeakRef<CMuleTextCtrl> liveField(field);
	auto canFill = [&]() {
		return liveField && canRead() && field->IsShownOnScreen() && field->IsEditable() &&
		       (field->IsShowingPlaceholder() || field->GetValue().empty());
	};
	if (!canFill()) {
		return;
	}
	const wxString clipboard = readClipboard();
	if (!canFill()) {
		return;
	}
	const wxString links = suggestion.Offer(clipboard, classify);
	if (!links.empty()) {
		field->SetValueReplacingPlaceholder(links);
	}
}

#endif
