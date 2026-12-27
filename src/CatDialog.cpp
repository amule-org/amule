//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) created by Ornis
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

#include <wx/wx.h>
#include <wx/colordlg.h>

#ifdef __WINDOWS__
#include <io.h> // Do_not_auto_remove
#endif

#include "CatDialog.h"              // Interface declarations.
#include "DownloadListCtrl.h"       // Needed for CDownloadListCtrl
#include "TransferWnd.h"            // Needed for CTransferWnd
#include "amuleDlg.h"               // Needed for CamuleDlg
#include "SearchDlg.h"              // Needed for UpdateCatChoice
#include <common/StringFunctions.h> // Needed for MakeFoldername
#include "OtherFunctions.h"         // Needed for CastChild
#include "Preferences.h"            // Needed for CPreferences
#include "amule.h"                  // Needed for theApp
#include "ModalEventPump.h"         // Needed for CModalEventPump
#include "muuli_wdr.h"              // Needed for CategoriesEditWindow

#include <wx/choicdlg.h> // Needed for wxGetSingleChoiceIndex

wxBEGIN_EVENT_TABLE(CCatDialog, wxDialog)
	EVT_BUTTON(wxID_OK, CCatDialog::OnBnClickedOk)
	EVT_BUTTON(IDC_CATCOLOR, CCatDialog::OnBnClickColor)
	EVT_BUTTON(IDC_BROWSE, CCatDialog::OnBnClickedBrowse)
wxEND_EVENT_TABLE()

/**
 * Used in both amule and amulegui. It cannot go into libmuleappgui because of preferences: on the
 * remote client glob_prefs has a different type, (CPreferencesRem *) rather than (CPreferences *).
 * A proper fix involves a class hierarchy redesign.
 */
CCatDialog::CCatDialog(wxWindow *parent, bool allowbrowse, int index)
: wxDialog(parent, -1, _("Category"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE)
{
	wxSizer *content = CategoriesEditWindow(this, true);
	content->Show(this, true);
	Center();
	m_category = NULL;

	// Try to get the specified category; success does not matter. On failure (too high an
	// index, say) we get NULL and create a new category.
	if (index > -1) {
		m_category = theApp->glob_prefs->GetCategory(index);
	}

	if (m_category) {
		// Filling values by the specified category
		CastChild(IDC_TITLE, wxTextCtrl)->SetValue(m_category->title);
		// We use the 'raw' filename, since the value is also passed to wxDirSelector
		CastChild(IDC_INCOMING, wxTextCtrl)->SetValue(m_category->path.GetRaw());
		CastChild(IDC_COMMENT, wxTextCtrl)->SetValue(m_category->comment);
		CastChild(IDC_PRIOCOMBO, wxChoice)->SetSelection(m_category->prio);

		m_colour = CMuleColour(m_category->color);
	} else {
		// Default values for new categories
		CastChild(IDC_TITLE, wxTextCtrl)->SetValue(_("New Category"));
		CastChild(IDC_INCOMING, wxTextCtrl)->SetValue(thePrefs::GetIncomingDir().GetRaw());
		CastChild(IDC_COMMENT, wxTextCtrl)->SetValue("");
		CastChild(IDC_PRIOCOMBO, wxChoice)->SetSelection(0);

		m_colour = CMuleColour(rand() % 255, rand() % 255, rand() % 255);
	}

	CastChild(ID_BOX_CATCOLOR, wxStaticBitmap)->SetBitmap(MakeBitmap());

	if (!allowbrowse) {
		CastChild(IDC_BROWSE, wxButton)->Destroy();
	}
}

CCatDialog::~CCatDialog() {}

wxBitmap CCatDialog::MakeBitmap()
{
	wxBitmap bitmap(16, 16);
	wxMemoryDC dc(bitmap);

	dc.SetBrush(m_colour.GetBrush());
	dc.DrawRectangle(0, 0, 16, 16);

	return bitmap;
}

void CCatDialog::OnBnClickedBrowse(wxCommandEvent &WXUNUSED(evt))
{
	wxString dir = CastChild(IDC_INCOMING, wxTextCtrl)->GetValue();

	const CModalEventPump pump;

	dir = wxDirSelector(
		_("Choose a folder for incoming files"), dir, wxDD_DEFAULT_STYLE, wxDefaultPosition, this);
	if (!dir.IsEmpty()) {
		CastChild(IDC_INCOMING, wxTextCtrl)->SetValue(dir);
	}
}

void CCatDialog::OnBnClickedOk(wxCommandEvent &WXUNUSED(evt))
{
	wxString newname = CastChild(IDC_TITLE, wxTextCtrl)->GetValue();

	// No empty names
	if (newname.IsEmpty()) {
		theApp->ShowAlert(_("You must specify a name for the category!"), _("Info"), wxOK, this);
		return;
	}

	CPath newpath = CPath(CastChild(IDC_INCOMING, wxTextCtrl)->GetValue());

	// No empty dirs please
	if (!newpath.IsOk()) {
		theApp->ShowAlert(_("You must specify a path for the category!"), _("Info"), wxOK, this);

		return;
	}

	// Remote gui: pass the path unchecked, and do not try to create it on the wrong machine. It
	// is checked on the server, which produces an error message.
#ifndef CLIENT_GUI
	if (!newpath.DirExists()) {
		if (!CPath::MakeDir(newpath)) {
			theApp->ShowAlert(
				_("Failed to create incoming dir for category. Please specify a valid path!"),
				_("Info"),
				wxOK,
				this);
			return;
		}
	}
#endif

	// Check whether we are using an existing category and whether it has been removed
	// meanwhile; otherwise create a new one. lfroen: the only way that happens is removing a
	// category from the remote gui while a local gui amule has a dialog open on it.
	int index = -1;
	if (m_category) {
		// Check if the original category still exists
		bool found = false;
		for (uint32 i = 0; i < theApp->glob_prefs->GetCatCount(); ++i) {
			if (m_category == theApp->glob_prefs->GetCategory(i)) {
				found = true;
				index = i;
				break;
			}
		}
		if (!found) {
			m_category = 0;
		}
	}

	if (!m_category) {
		// New category, or the old one is gone
		theApp->glob_prefs->CreateCategory(m_category,
			newname,
			newpath,
			CastChild(IDC_COMMENT, wxTextCtrl)->GetValue(),
			m_colour.GetULong(),
			CastChild(IDC_PRIOCOMBO, wxChoice)->GetSelection());

		theApp->amuledlg->m_transferwnd->AddCategory(m_category);
	} else {
		theApp->glob_prefs->UpdateCategory(index,
			newname,
			newpath,
			CastChild(IDC_COMMENT, wxTextCtrl)->GetValue(),
			m_colour.GetULong(),
			CastChild(IDC_PRIOCOMBO, wxChoice)->GetSelection());

		theApp->amuledlg->m_transferwnd->UpdateCategory(index);
		// UpdateCategory() may have asked for a shared-files re-walk, when the category's
		// path changed. It is deliberately not run here: this dialog is modal and about to
		// EndModal, and opening an app-modal progress dialog on top of one that is closing
		// invites platform-specific misbehaviour. CTransferWnd runs it after ShowModal()
		// returns instead, parented to the main window.
		theApp->amuledlg->m_transferwnd->downloadlistctrl->Refresh();
		theApp->amuledlg->m_searchwnd->UpdateCatChoice();
	}

	EndModal(wxID_OK);
}

void CCatDialog::OnBnClickColor(wxCommandEvent &WXUNUSED(evt))
{
	wxColour newcol = wxGetColourFromUser(this, m_colour);
	if (newcol.Ok()) {
		m_colour = newcol;
		CastChild(ID_BOX_CATCOLOR, wxStaticBitmap)->SetBitmap(MakeBitmap());
	}
}
// File_checked_for_headers

int ChooseCategory(wxWindow *parent, const wxString &firstTitle)
{
	// A client can remove categories while the dialog is open, which shifts the indexes:
	// remember each entry's category and find it again once the dialog closes.
	std::vector<Category_Struct *> categories;
	wxArrayString titles;
	for (uint32 i = 0; i < theApp->glob_prefs->GetCatCount(); i++) {
		Category_Struct *category = theApp->glob_prefs->GetCategory(i);
		categories.push_back(category);
		titles.Add(i == 0 ? firstTitle : category->title);
	}
	const int chosen = wxGetSingleChoiceIndex(_("Choose a category:"), _("Category"), titles, parent);
	if (chosen < 0) {
		return -1;
	}
	for (uint32 i = 0; i < theApp->glob_prefs->GetCatCount(); i++) {
		if (theApp->glob_prefs->GetCategory(i) == categories[static_cast<size_t>(chosen)]) {
			return static_cast<int>(i);
		}
	}
	return -1;
}
