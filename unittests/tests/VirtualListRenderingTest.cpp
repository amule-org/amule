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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA.
//

#include <wx/wx.h>

#include "GuiTestDiagnostics.h"
#include "MuleVirtualDataViewCtrl.h"
#include "NativeListTest.h"

namespace
{
class TestList : public CMuleVirtualDataViewCtrl
{
public:
	explicit TestList(wxWindow *parent)
	: CMuleVirtualDataViewCtrl(parent)
	{
		AddTextColumn("Name", 0, "N", 200);
		AssociateVirtualModel();
		ApplySorting(0, 0);
		InitColumnState();
	}

	mutable unsigned reads = 0;

private:
	wxString GetItemColumnText(wxUIntPtr data, unsigned) const override
	{
		++reads;
		return wxString::Format("Row %lu", static_cast<unsigned long>(data));
	}

	int CompareItemData(wxUIntPtr a, wxUIntPtr b, unsigned, bool, int) const override
	{
		return (a > b) - (a < b);
	}
};
} // namespace

void RunTests()
{
	ConfigScope config;
	wxFrame frame(nullptr, wxID_ANY, "Virtual list rendering");
	auto *list = new TestList(&frame);
	auto *sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(list, 1, wxEXPAND);
	frame.SetSizer(sizer);
	frame.SetSize(600, 400);
	ShowAndWaitForPaint(frame);

	// A model count alone cannot detect missing native GTK row insertions.
	// Count cell reads after insertion so only rendering can satisfy the check.
	list->AddItemData(1);
	list->AddItemData(2);
	list->AddItemData(3);
	list->reads = 0;
	list->Refresh();
	for (int i = 0; i < 100 && list->reads == 0; ++i) {
		wxMilliSleep(10);
		wxTheApp->Yield(true);
	}
	Check(list->reads > 0, "Native view did not render inserted rows");
}
