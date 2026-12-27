//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002 Merkur ( devs@emule-project.net / http://www.emule-project.net )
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

#include "TransferWnd.h" // Interface declarations

#include "ClientListSplitter.h"

#include "MenuIcons.h"
#include "FileLaunch.h" // Needed for opening category folders

#include <common/MenuIDs.h>

#include <wx/artprov.h> // Needed for the "amule:" art ids
#include <wx/config.h>

// This include must be before amuleDlg.h
#ifdef __WINDOWS__
#include <wx/msw/winundef.h> // Needed for windows compilation
#endif

#include "amuleDlg.h"         // Needed for CamuleDlg
#include "PartFile.h"         // Needed for PR_LOW
#include "DownloadQueue.h"    // Needed for CDownloadQueue
#include "CatDialog.h"        // Needed for CCatDialog
#include "DownloadListCtrl.h" // Needed for CDownloadListCtrl
#include "SourceListCtrl.h"   // Needed for CSourceListCtrl
#include "amule.h"            // Needed for theApp
#include "muuli_wdr.h"        // Needed for ID_CATEGORIES
#include "OtherFunctions.h"   // Needed for CastItoXBytes
#include "SearchDlg.h"        // Needed for CSearchDlg->UpdateCatChoice()
#include "MuleNotebook.h"
#include "Preferences.h"
#include "Statistics.h"     // Needed for theStats
#include "SharedFileList.h" // Needed for CSharedFileList
#include "GuiEvents.h"      // Needed for CoreNotify_*
// ReloadSharedFilesIfPending
#include "SharedFilesReloadProgress.h"

#ifdef __WXMAC__
#include "MacAppHelper.h" // Needed for mac_tab_view_buttons_mid_y

#include <vector>
#endif

wxBEGIN_EVENT_TABLE(CTransferWnd, wxPanel)
	EVT_RIGHT_DOWN(CTransferWnd::OnNMRclickDLtab)
	EVT_NOTEBOOK_PAGE_CHANGED(ID_CATEGORIES, CTransferWnd::OnCategoryChanged)

	EVT_SPLITTER_SASH_POS_CHANGING(ID_DOWNLOADSSPLATTER, CTransferWnd::OnSashPositionChanging)

	EVT_BUTTON(ID_BTNCLRCOMPL, CTransferWnd::OnBtnClearDownloads)
	EVT_BUTTON(ID_CLIENTTOGGLE, CTransferWnd::OnToggleClientList)

	EVT_TEXT(IDC_TRANSFER_FILTER, CTransferWnd::OnFilterChanged)

	EVT_MENU_RANGE(MP_CAT_SET0, MP_CAT_SET0 + 15, CTransferWnd::OnSetDefaultCat)
	EVT_MENU(MP_CAT_ADD, CTransferWnd::OnAddCategory)
	EVT_MENU(MP_CAT_EDIT, CTransferWnd::OnEditCategory)
	EVT_MENU(MP_CAT_REMOVE, CTransferWnd::OnDelCategory)
	EVT_MENU(MP_ASSIGNCAT_OTHER, CTransferWnd::OnChooseOtherCategory)
	EVT_MENU(MP_SHOWINFOLDER, CTransferWnd::OnOpenCategoryFolder)
	EVT_MENU(MP_PRIOLOW, CTransferWnd::OnSetCatPriority)
	EVT_MENU(MP_PRIONORMAL, CTransferWnd::OnSetCatPriority)
	EVT_MENU(MP_PRIOHIGH, CTransferWnd::OnSetCatPriority)
	EVT_MENU(MP_PRIOAUTO, CTransferWnd::OnSetCatPriority)
	EVT_MENU(MP_PAUSE, CTransferWnd::OnSetCatStatus)
	EVT_MENU(MP_STOP, CTransferWnd::OnSetCatStatus)
	EVT_MENU(MP_CANCEL, CTransferWnd::OnSetCatStatus)
	EVT_MENU(MP_RESUME, CTransferWnd::OnSetCatStatus)
wxEND_EVENT_TABLE()

// One tab per category, for as many as the assign menus list. Each tab makes the notebook slower,
// so the categories past those share one last tab, which shows one of them at a time.
static const int TabbedCategories = MP_ASSIGNCAT_OTHER - MP_ASSIGNCAT;

CTransferWnd::CTransferWnd(wxWindow *pParent)
: wxPanel(pParent, -1)
{
	wxSizer *content = transferDlg(this, true);
	content->Show(this, true);

	downloadlistctrl = CastChild("downloadList", CDownloadListCtrl);
	clientlistctrl = CastChild(ID_CLIENTLIST, CSourceListCtrl);
	m_dlTab = CastChild(ID_CATEGORIES, CMuleNotebook);

#ifdef __WXMAC__
	// The native tab view draws its buttons across the top edge of its page bezel, so the dark bar
	// sits below the row's centre and the controls beside it looked misaligned. Move them down onto
	// the bar's centre, measured from where AppKit put the buttons. Deferred until laid out.
	CallAfter([this]() { CentreHeaderOnCategoryBar(); });
#endif

	// Render the initial "Total size: 0 bytes" so the field is visible for an empty queue.
	// CDownloadListCtrl::SetTotalSize() cannot do it yet: it reaches the label through
	// theApp->amuledlg->m_transferwnd, which is not assigned until this constructor returns.
	if (wxStaticText *totalSize = CastChild("downloadsTotalSize", wxStaticText)) {
		totalSize->SetLabel(CFormat(_("Total queue size: %s")) % CastItoXBytes(0));
	}

	const wxBitmapBundle clrDisabled =
		wxArtProvider::GetBitmapBundle("amule:transfer_clear_completed_disabled");
	CastChild(ID_BTNCLRCOMPL, wxBitmapButton)->SetBitmapDisabled(clrDisabled);

	// We want to use our own popup
	m_dlTab->SetPopupHandler(this);

	theApp->glob_prefs->GetCategory(0)->title = GetCatTitle(thePrefs::GetAllcatFilter());
	theApp->glob_prefs->GetCategory(0)->path = thePrefs::GetIncomingDir();

	SyncCategoryTabs();

	m_menu = NULL;
	m_splitter = 0;

	wxConfigBase *config = wxConfigBase::Get();

	bool show = true;
	config->Read("/GUI/TransferWnd/ShowClientList", &show, true);
	clientlistctrl->SetShowing(show);
	m_splitter = config->Read("/GUI/TransferWnd/Splitter", 463l);

	m_clientListSplitter =
		std::make_unique<CClientListSplitter>(*CastChild("splitterWnd", wxSplitterWindow),
			*clientlistctrl,
			*CastChild(ID_CLIENTTOGGLE, wxBitmapButton),
			*s_clientlistHeader,
			m_splitter);
}

CTransferWnd::~CTransferWnd()
{
	wxConfigBase *config = wxConfigBase::Get();

	if (!clientlistctrl->GetShowing()) {
		config->Write("/GUI/TransferWnd/Splitter", m_splitter);

		config->Write("/GUI/TransferWnd/ShowClientList", false);
	} else {
		wxSplitterWindow *splitter = CastChild("splitterWnd", wxSplitterWindow);

		config->Write("/GUI/TransferWnd/Splitter", splitter->GetSashPosition());

		config->Write("/GUI/TransferWnd/ShowClientList", true);
	}
}

void CTransferWnd::AddCategory(Category_Struct *WXUNUSED(category))
{
	SyncCategoryTabs();

	UpdateCategory(static_cast<int>(theApp->glob_prefs->GetCatCount()) - 1);

	theApp->amuledlg->m_searchwnd->UpdateCatChoice();
}

void CTransferWnd::SyncCategoryTabs()
{
	const int count = static_cast<int>(theApp->glob_prefs->GetCatCount());
	int tabs = static_cast<int>(m_dlTab->GetPageCount()) - (m_hasOtherTab ? 1 : 0);
	for (; tabs < std::min(count, TabbedCategories); tabs++) {
		m_dlTab->InsertPage(static_cast<size_t>(tabs),
			new wxPanel(m_dlTab),
			theApp->glob_prefs->GetCategory(static_cast<size_t>(tabs))->title);
	}
	const bool other = count > TabbedCategories;
	if (other && !m_hasOtherTab) {
		m_dlTab->AddPage(new wxPanel(m_dlTab), _("Other..."));
	} else if (!other && m_hasOtherTab) {
		m_dlTab->RemovePage(m_dlTab->GetPageCount() - 1);
		m_otherCategory = -1;
	}
	m_hasOtherTab = other;
	if (m_hasOtherTab && m_otherCategory < 0) {
		m_dlTab->SetPageText(TabbedCategories, _("Other..."));
	}
}

bool CTransferWnd::IsOtherPage(int page) const
{
	return m_hasOtherTab && page == TabbedCategories;
}

int CTransferWnd::CategoryPage(int category) const
{
	if (category < TabbedCategories) {
		return category;
	}
	return category == m_otherCategory ? TabbedCategories : -1;
}

int CTransferWnd::SelectedCategory() const
{
	const int page = m_dlTab->GetSelection();
	return IsOtherPage(page) ? m_otherCategory : page;
}

void CTransferWnd::UpdateCategory(int index)
{
	uint32 nrCats = theApp->glob_prefs->GetCatCount();
	std::vector<uint16> files, downloads;
	bool showCatTabInfos = thePrefs::ShowCatTabInfos();
	if (showCatTabInfos) {
		files.insert(files.begin(), nrCats, 0);
		downloads.insert(downloads.begin(), nrCats, 0);

#ifdef CLIENT_GUI
		for (CDownQueueRem::const_iterator it = theApp->downloadqueue->begin();
			it != theApp->downloadqueue->end();
			++it) {
			CPartFile *cur_file = it->second;
#else
		std::vector<CPartFile *> fileList;
		theApp->downloadqueue->CopyFileList(fileList, true);
		int size = fileList.size();
		for (int i = 0; i < size; ++i) {
			CPartFile *cur_file = fileList[i];
#endif
			bool downloading = cur_file->GetTransferingSrcCount() > 0;
			int fileCat = cur_file->GetCategory();
			if ((index == -1 || fileCat == index) && cur_file->CheckShowItemInGivenCat(fileCat)) {
				files[fileCat]++;
				if (downloading) {
					downloads[fileCat]++;
				}
			}
			if (index == -1 && fileCat > 0 && cur_file->CheckShowItemInGivenCat(0)) {
				files[0]++;
				if (downloading) {
					downloads[0]++;
				}
			}
		}
	}
	int start, end;
	if (index == -1) {
		start = 0;
		end = nrCats - 1;
	} else {
		start = index;
		end = index;
	}
	for (int i = start; i <= end; i++) {
		const int page = CategoryPage(i);
		if (page < 0) {
			continue;
		}
		wxString label = theApp->glob_prefs->GetCategory(i)->title;
		if (showCatTabInfos) {
			label += CFormat(" (%u/%u)") % downloads[i] % files[i];
		}
		m_dlTab->SetPageText(page, label);
	}
}

void CTransferWnd::OnSetCatStatus(wxCommandEvent &event)
{
	if (event.GetId() == MP_CANCEL) {
		if (theApp->ShowAlert(
			    _("Are you sure you wish to cancel and delete all files in this category?"),
			    _("Confirmation Required"),
			    wxYES_NO | wxNO_DEFAULT | wxCENTRE | wxICON_EXCLAMATION,
			    this) == wxNO) {
			return;
		}
	}

	CoreNotify_Download_Set_Cat_Status(SelectedCategory(), event.GetId());
}

void CTransferWnd::OnSetCatPriority(wxCommandEvent &event)
{
	int priority = 0;

	switch (event.GetId()) {
	case MP_PRIOLOW:
		priority = PR_LOW;
		break;
	case MP_PRIONORMAL:
		priority = PR_NORMAL;
		break;
	case MP_PRIOHIGH:
		priority = PR_HIGH;
		break;
	case MP_PRIOAUTO:
		priority = PR_AUTO;
		break;
	default:
		return;
	}

	CoreNotify_Download_Set_Cat_Prio(SelectedCategory(), priority);
}

void CTransferWnd::OnAddCategory(wxCommandEvent &WXUNUSED(event))
{
	if (theApp->glob_prefs->GetCatCount() >= CPreferences::MaxCategories) {
		theApp->ShowAlert(
			CFormat(_("Only %u categories are supported.")) % CPreferences::MaxCategories,
			_("Too many categories!"),
			wxOK | wxICON_EXCLAMATION);
		return;
	}
	CCatDialog dialog(this,
	// Allow browse?
#ifdef CLIENT_GUI
		false
#else
		true
#endif
	);
	dialog.ShowModal();
	// The new folder is shared on the next core tick, without a walk. A walk is owed here only
	// if one already was: run it behind its own progress dialog rather than on a core tick.
	ReloadSharedFilesIfPending(this);
}

void CTransferWnd::OnDelCategory(wxCommandEvent &WXUNUSED(event))
{
	RemoveCategory(SelectedCategory());
}

void CTransferWnd::RemoveCategory(int index)
{
	if (index <= 0) {
		return;
	}
	// Granted immediately in the monolithic build; in amulegui it goes out as
	// EC_OP_DELETE_CATEGORY and the reply handler commits instead, so a refused delete cannot
	// close the tab (amule-org/amule#1231).
	if (theApp->glob_prefs->RequestRemoveCat(index)) {
		CommitRemoveCategory(index);
	}
}

void CTransferWnd::CommitRemoveCategory(int index)
{
	if (index <= 0) {
		return;
	}
	theApp->downloadqueue->ResetCatParts(index);
	theApp->glob_prefs->RemoveCat(index);
	RemoveCategoryPage(index);
	if (theApp->glob_prefs->GetCatCount() == 1) {
		thePrefs::SetAllcatFilter(acfAll);
	}
	theApp->glob_prefs->SaveCats();
	theApp->amuledlg->m_searchwnd->UpdateCatChoice();
	// RemoveCat() stops sharing the folder on the next core tick, without a walk. A walk is owed
	// here only if one already was: run it behind a progress dialog. CPreferences is shared
	// with the daemon, so it cannot raise one itself.
	ReloadSharedFilesIfPending(this);
}

void CTransferWnd::RemoveCategoryPage(int index)
{
	if (index < TabbedCategories) {
		m_dlTab->RemovePage(index);
	}
	// The categories after it moved down by one, and the first past the tabs into the freed one.
	if (m_otherCategory == index) {
		m_otherCategory = -1;
	} else if (m_otherCategory > index) {
		m_otherCategory--;
	}
	if (m_otherCategory < TabbedCategories) {
		m_otherCategory = -1;
	}
	SyncCategoryTabs();
	UpdateCatTabTitles();
	m_dlTab->SetSelection(0);
	downloadlistctrl->ChangeCategory(0);
}

void CTransferWnd::OnEditCategory(wxCommandEvent &WXUNUSED(event))
{
	CCatDialog dialog(this,
	// Allow browse?
#ifdef CLIENT_GUI
		false
#else
		true
#endif
		,
		SelectedCategory());

	dialog.ShowModal();
	// As in OnAddCategory. Only a change to the default category's folder still owes a walk.
	ReloadSharedFilesIfPending(this);
}

void CTransferWnd::OnSetDefaultCat(wxCommandEvent &event)
{
	thePrefs::SetAllcatFilter(static_cast<AllCategoryFilter>(event.GetId() - MP_CAT_SET0));
	theApp->glob_prefs->GetCategory(0)->title = GetCatTitle(thePrefs::GetAllcatFilter());

	UpdateCategory(0);

	downloadlistctrl->ChangeCategory(0);

	theApp->glob_prefs->SaveCats();

	downloadlistctrl->SortList();
}

void CTransferWnd::OnCategoryChanged(wxNotebookEvent &evt)
{
	const int page = evt.GetSelection();
	if (!IsOtherPage(page)) {
		ShowCategory(page);
	} else if (m_otherCategory >= 0) {
		ShowCategory(m_otherCategory);
	} else {
		// The last tab shows nothing until a category is chosen. Ask once the tab has changed,
		// unless it changed again meanwhile.
		const int back = evt.GetOldSelection();
		CallAfter([this, back]() {
			if (IsOtherPage(m_dlTab->GetSelection()) && m_otherCategory < 0) {
				ChooseOtherCategory(back);
			}
		});
	}
}

void CTransferWnd::ShowCategory(int category)
{
	// First remove currently showing sources (switching cat will deselect all)
	CKnownFileVector filesVector;
	clientlistctrl->ShowSources(filesVector);
	// Then change cat
	downloadlistctrl->ChangeCategory(category);
	downloadlistctrl->SortList();
}

void CTransferWnd::ChooseOtherCategory(int back)
{
	const int chosen = ChooseCategory(this, theApp->glob_prefs->GetCategory(0)->title);
	if (chosen < 0) {
		if (IsOtherPage(m_dlTab->GetSelection()) && m_otherCategory < 0) {
			const bool valid = back >= 0 && back < static_cast<int>(m_dlTab->GetPageCount());
			m_dlTab->ChangeSelection(valid ? back : 0);
		}
		return;
	}
	if (chosen >= TabbedCategories) {
		m_otherCategory = chosen;
		UpdateCategory(chosen);
	}
	m_dlTab->ChangeSelection(CategoryPage(chosen));
	ShowCategory(chosen);
}

void CTransferWnd::OnChooseOtherCategory(wxCommandEvent &WXUNUSED(event))
{
	ChooseOtherCategory(m_dlTab->GetSelection());
}

// Category zero's stored path is set only at startup, and the Incoming preference may have changed.
static const CPath &CategoryFolder(int category)
{
	return category == 0 ? thePrefs::GetIncomingDir()
			     : theApp->glob_prefs->GetCatPath(static_cast<uint32>(category));
}

void CTransferWnd::OnOpenCategoryFolder(wxCommandEvent &WXUNUSED(event))
{
	FileLaunch::OpenDirectory(CategoryFolder(SelectedCategory()));
}

void CTransferWnd::OnNMRclickDLtab(wxMouseEvent &evt)
{
	// Only handle events from the category-notebook
	if (evt.GetEventObject() != (wxObject *)m_dlTab)
		return;

	const int category = SelectedCategory();
	if (category < 0) {
		return;
	}

	// Avoid opening another menu when it's already open
	if (m_menu == NULL) {
		m_menu = new wxMenu(_("Category"));

		if (category == 0) {
			wxMenu *catmenu = new wxMenu();

			catmenu->Append(MP_CAT_SET0, _("All"));
			catmenu->Append(MP_CAT_SET0 + 1, _("All others"));

			catmenu->AppendSeparator();

			catmenu->Append(MP_CAT_SET0 + 2, _("Incomplete"));
			catmenu->Append(MP_CAT_SET0 + 3, _("Completed"));
			catmenu->Append(MP_CAT_SET0 + 4, _("Waiting"));
			catmenu->Append(MP_CAT_SET0 + 5, _("Downloading"));
			catmenu->Append(MP_CAT_SET0 + 6, _("Erroneous"));
			catmenu->Append(MP_CAT_SET0 + 7, _("Paused"));
			catmenu->Append(MP_CAT_SET0 + 8, _("Stopped"));
			catmenu->Append(MP_CAT_SET0 + 15, _("Active"));

			catmenu->AppendSeparator();

			catmenu->Append(MP_CAT_SET0 + 9, _("Video"));
			catmenu->Append(MP_CAT_SET0 + 10, _("Audio"));
			catmenu->Append(MP_CAT_SET0 + 11, _("Archive"));
			catmenu->Append(MP_CAT_SET0 + 12, _("Disc images"));
			catmenu->Append(MP_CAT_SET0 + 13, _("Pictures"));
			catmenu->Append(MP_CAT_SET0 + 14, _("Text"));

			m_menu->Append(0, _("Select view filter"), catmenu);
		}

		AppendMenuIcon(m_menu, MP_SHOWINFOLDER, _("Show in file manager"), MenuIcon::Folder);
		m_menu->Enable(MP_SHOWINFOLDER, FileLaunch::CanOpenDirectory(CategoryFolder(category)));
		m_menu->AppendSeparator();

		m_menu->Append(MP_CAT_ADD, _("Add category"));

		if (category) {
			m_menu->Append(MP_CAT_EDIT, _("Edit category"));
			m_menu->Append(MP_CAT_REMOVE, _("Remove category"));
		}

		if (m_hasOtherTab) {
			m_menu->Append(MP_ASSIGNCAT_OTHER, _("Show another category..."));
		}

		m_menu->AppendSeparator();

		AppendMenuIcon(m_menu, MP_CANCEL, _("Cancel"), MenuIcon::Cancel);
		AppendMenuIcon(m_menu, MP_STOP, _("&Stop"), MenuIcon::Stop);
		AppendMenuIcon(m_menu, MP_PAUSE, _("&Pause"), MenuIcon::Pause);
		AppendMenuIcon(m_menu, MP_RESUME, _("&Resume"), MenuIcon::Resume);

		PopupMenu(m_menu, evt.GetPosition());

		delete m_menu;
		m_menu = NULL;
	}
}

void CTransferWnd::OnBtnClearDownloads(wxCommandEvent &WXUNUSED(evt))
{
	downloadlistctrl->Freeze();
	downloadlistctrl->ClearCompleted();
	downloadlistctrl->Thaw();
}

void CTransferWnd::OnFilterChanged(wxCommandEvent &WXUNUSED(evt))
{
	downloadlistctrl->SetFilterText(CastChild(IDC_TRANSFER_FILTER, wxTextCtrl)->GetValue());
}

void CTransferWnd::Prepare()
{
	m_clientListSplitter->Prepare();
}

void CTransferWnd::OnToggleClientList(wxCommandEvent &WXUNUSED(evt))
{
	m_clientListSplitter->Toggle();
}

void CTransferWnd::OnSashPositionChanging(wxSplitterEvent &evt)
{
	m_clientListSplitter->OnSashPositionChanging(evt);
}
#ifdef __WXMAC__
void CTransferWnd::CentreHeaderOnCategoryBar()
{
	wxSizer *row = m_dlTab->GetContainingSizer();
	const double buttonsMid = mac_tab_view_buttons_mid_y(m_dlTab->GetHandle());
	if (!row || buttonsMid <= 0) {
		return;
	}
	const wxRect tabs = m_dlTab->GetRect();
	const double barCentre = (buttonsMid + tabs.GetBottom() + 1) / 2.0;
	const int topBorder = wxRound(2 * (barCentre - (tabs.y + tabs.height / 2.0)));
	if (topBorder <= 0) {
		return;
	}

	// A sizer item has one border width for every side it names, so the existing left/right gaps
	// become spacers and the border is left to shift the control down.
	// Nested rows (the filter field with its clear button) move with the controls.
	std::vector<wxSizerItem *> controls;
	for (wxSizerItem *item : row->GetChildren()) {
		if ((item->IsWindow() && item->GetWindow() != m_dlTab) || item->IsSizer()) {
			controls.push_back(item);
		}
	}
	for (wxSizerItem *item : controls) {
		size_t index = 0;
		for (wxSizerItem *child : row->GetChildren()) {
			if (child == item) {
				break;
			}
			++index;
		}
		const int flags = item->GetFlag();
		const int gap = item->GetBorder();
		item->SetFlag((flags & ~wxALL) | wxTOP);
		item->SetBorder(topBorder);
		if (flags & wxRIGHT) {
			row->Insert(index + 1, gap, 0);
		}
		if (flags & wxLEFT) {
			row->Insert(index, gap, 0);
		}
	}
	m_dlTab->GetParent()->Layout();
}
#endif
// File_checked_for_headers
