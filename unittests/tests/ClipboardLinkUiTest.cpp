// Copyright (c) 2026 aMule Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ClipboardLinkUi.h"
#include "GuiTestDiagnostics.h"
#include <wx/wx.h>
#include <wx/evtloop.h>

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
	frame->Show();
	wxYield();
	other->SetFocus();
	wxYield();
	field->SetPlaceholder("Paste links here");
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
	offer();
	Require(reads == 1 && field->GetValue() == link && !field->IsShowingPlaceholder(),
		"Suggestion replaces the placeholder with actual field content");
	// Focus must not change to the link entry; its focus handler would discard a stale hint.
	Require(wxWindow::FindFocus() != field, "Suggestion never changes focus");
	field->SetFocus();
	wxYield();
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
	InstallGuiTestDiagnostics();
	if (!wxEntryStart(argc, argv)) {
		std::cerr << "No GUI display: clipboard checks skipped\n";
		return 77;
	}
	RestoreGuiTestLog();
	if (!wxTheApp->CallOnInit()) {
		wxEntryCleanup();
		return 1;
	}
	int status = 0;
	{
		wxGUIEventLoop loop;
		wxEventLoopActivator active(&loop);
		auto *frame = new wxFrame(nullptr, wxID_ANY, "Clipboard link UI test");
		try {
			CheckField(frame);
			std::cout << "Clipboard UI checks passed\n";
		} catch (const std::exception &error) {
			std::cerr << error.what() << "\n";
			status = 1;
		}
		frame->Destroy();
		wxYield();
	}
	wxTheApp->OnExit();
	wxEntryCleanup();
	return status;
}
