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

#include "GuiTestDiagnostics.h"
#include "LicensesDialog.h"

#include <wx/ffile.h>
#include <wx/textctrl.h>
#include <wx/wx.h>

#include <iostream>

class LicensesTestApp : public wxApp
{
public:
	bool OnInit() override { return true; }
};
wxIMPLEMENT_APP_NO_MAIN(LicensesTestApp);

namespace
{
wxString ReadSource(const wxString &name)
{
	wxFFile file(wxString::FromUTF8(SOURCE_ROOT) + "/" + name, "rb");
	wxString text;
	Check(file.IsOpened() && file.ReadAll(&text, wxConvUTF8), "Cannot read a license file");
	text.Replace("\r\n", "\n");
	return text;
}

void TestDialog()
{
	CLicensesDlg dialog(nullptr);
	wxTextCtrl *text = nullptr;
	for (wxWindow *child : dialog.GetChildren()) {
		if (auto *candidate = dynamic_cast<wxTextCtrl *>(child)) {
			text = candidate;
		}
	}
	Check(text != nullptr, "The dialog has no text");
	Check(!text->IsEditable(), "The text can be edited");
	Check(text->GetInsertionPoint() == 0, "The text does not start at the top");
	wxString shown = text->GetValue();
	shown.Replace("\r\n", "\n");
	Check(shown == ReadSource("LICENSE.md") + "\n\n" + ReadSource("docs/THIRDPARTY.md"),
		"The dialog does not show the two files in full");
}
} // namespace

int main(int argc, char **argv)
{
	return RunGuiTest(
		argc,
		argv,
		"No GUI display available; skipping the licenses dialog test",
		[] {
			TestDialog();
			std::cout << "Licenses dialog test passed\n";
		},
		GuiTestEventLoop::Activate);
}
