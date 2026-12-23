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

#include "ClipboardLinkUi.h"
#include "GuiTestDiagnostics.h"
#include <wx/wx.h>

#include <iostream>
#include <stdexcept>

class ClipboardLinkTestApp : public wxApp
{
public:
	bool OnInit() override { return true; }
};

wxIMPLEMENT_APP_NO_MAIN(ClipboardLinkTestApp);

namespace
{
void Require(bool condition, const char *description)
{
	if (!condition) {
		throw std::runtime_error(description);
	}
}

void CheckField(wxFrame *frame)
{
	auto *other = new wxTextCtrl(frame, wxID_ANY);
	auto *field =
		new CMuleTextCtrl(frame, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE);
	auto *sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(other, wxSizerFlags().Expand());
	sizer->Add(field, wxSizerFlags(1).Expand());
	frame->SetSizer(sizer);
	frame->SetClientSize(600, 400);
	// Install the hint before showing the window, while the entry is unfocused.
	field->SetPlaceholder("Paste links here");
	ShowAndWaitForPaint(*frame);
	other->SetFocus();
	wxTheApp->Yield(true);
	Require(field->IsShowingPlaceholder(), "The real empty control displays its placeholder");
	ClipboardLinkSuggestion suggestion;
	const wxString link = "ed2k://|file|example.iso|123|d41d8cd98f00b204e9800998ecf8427e|/";
	int reads = 0;
	bool enabled = false;

	// Use a synthetic clipboard reader. A CTest must not modify the developer's clipboard.
	auto read = [&]() {
		++reads;
		return link;
	};
	auto canRead = [&]() { return enabled; };
	auto classify = [&](const wxString &candidate) {
		return candidate == link ? ClipboardLinkSuggestion::LinkState::Available
					 : ClipboardLinkSuggestion::LinkState::Invalid;
	};
	auto offer = [&]() { OfferClipboardLinksToField(field, suggestion, canRead, read, classify); };
	offer();
	Require(reads == 0, "Opt-out does not read clipboard");
	enabled = true;
	field->Hide();
	offer();
	Require(reads == 0, "Hidden field does not read clipboard");
	field->Show();
	field->SetValueReplacingPlaceholder("typed text");
	offer();
	Require(reads == 0 && field->GetValue() == "typed text", "Never overwrite typed text");
	field->SetValueReplacingPlaceholder("");
	Require(field->IsShowingPlaceholder(), "Clearing the unfocused field restores its hint");
	const auto *focusBefore = wxWindow::FindFocus();
	offer();
	Require(reads == 1 && field->GetValue() == link && !field->IsShowingPlaceholder(),
		"Suggestion replaces the placeholder with actual field content");
	// Focus must not change to the link entry; its focus handler would discard a stale hint.
	Require(wxWindow::FindFocus() == focusBefore, "Suggestion never changes focus");
	// Drive the real text-control focus handler without relying on native foreground
	// focus assignment on CI runners, which may have no interactive user session.
	wxFocusEvent focused(wxEVT_SET_FOCUS, field->GetId());
	focused.SetEventObject(field);
	field->GetEventHandler()->ProcessEvent(focused);
	Require(field->GetValue() == link, "Focusing an offered link does not discard it");
	field->SetValueReplacingPlaceholder("");
	offer();
	Require(reads == 2 && (field->GetValue().empty() || field->IsShowingPlaceholder()),
		"Same links are not offered again");
	// Simulate a user edit arriving during a re-entrant clipboard read.
	OfferClipboardLinksToField(
		field,
		suggestion,
		canRead,
		[&]() {
			field->SetValueReplacingPlaceholder("new edit");
			return link;
		},
		classify);
	Require(field->GetValue() == "new edit", "An edit during clipboard access is not overwritten");
}
} // namespace

int main(int argc, char **argv)
{
	std::cerr << "Starting clipboard UI regression checks\n";
	return RunGuiTest(
		argc,
		argv,
		"No GUI display: clipboard checks skipped",
		[] {
			auto *frame = new wxFrame(nullptr, wxID_ANY, "Clipboard link UI test");
			try {
				CheckField(frame);
			} catch (...) {
				frame->Destroy();
				wxTheApp->Yield(true);
				throw;
			}
			frame->Destroy();
			wxTheApp->Yield(true);
			std::cout << "Clipboard UI checks passed\n";
		},
		GuiTestEventLoop::Activate);
}
