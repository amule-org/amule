//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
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

#include <wx/app.h>
#include <wx/statline.h> // Needed for wxStaticLine
#include <wx/artprov.h>  // Needed for wxArtProvider::GetBitmap (search-tab close icon)
#include <wx/clipbrd.h>  // Needed for wxTheClipboard (search-name Paste enable check)
#include <wx/bmpcbox.h>
#include <wx/combobox.h> // Needed for the IDC_SEARCHNAME history dropdown
#include <wx/config.h>   // Needed to persist the default search type
#include <wx/dataobj.h>  // Needed for wxTextDataObject (clipboard content check)
#include <wx/weakref.h>  // Needed for the context menu's search-tab lifetime guard
#include <wx/menu.h>     // Needed for the search-history context menu

#include <wx/gauge.h> // Do_not_auto_remove (win32)

#include <algorithm> // Needed for std::min

#include <tags/FileTags.h>

#include "SearchDlg.h" // Interface declarations.
#include "SearchModeIcons.h"
#include "SearchTypeChoices.h"
#include "SearchMetadataPanel.h"
#include "SearchHistory.h"  // Needed for ApplySearchHistoryEntry
#include "SearchListCtrl.h" // Needed for CSearchListCtrl
#include "muuli_wdr.h"      // Needed for IDC_STARTS
#include "amuleDlg.h"       // Needed for CamuleDlg
#include "MuleNotebook.h"
#include "GetTickCount.h"
#include "Preferences.h"
#include "amule.h"        // Needed for theApp
#include "ScopedPtr.h"    // Needed for CScopedFlag
#include "SearchList.h"   // Needed for CSearchList
#include "updownclient.h" // Needed for EBrowseStatus (browse tab lifecycle)
#include <common/Format.h>
#include <common/MenuIDs.h>
#include <common/TextFile.h> // Needed for CTextFile (searchhistory.dat)
#include "Logger.h"

#define ID_SEARCHLISTCTRL wxID_HIGHEST + 667

// just to keep compiler happy
static wxCommandEvent nullEvent;

namespace
{
//! How long typing has to pause before the filter is applied, in ms.
const int kFilterDebounceMs = 250;
const int ID_FILTER_DEBOUNCE_TIMER = wxID_HIGHEST + 1301;

} // namespace

wxBEGIN_EVENT_TABLE(CSearchDlg, wxPanel)
	EVT_BUTTON(IDC_STARTS, CSearchDlg::OnBnClickedStart)
	EVT_TEXT_ENTER(IDC_SEARCHNAME, CSearchDlg::OnBnClickedStart)
	EVT_COMBOBOX(ID_SEARCHTYPE, CSearchDlg::OnSearchTypeChanged)

	EVT_BUTTON(IDC_CANCELS, CSearchDlg::OnBnClickedStop)
	EVT_BUTTON(IDC_SEARCHMORE, CSearchDlg::OnBnClickedSearchMore)

	EVT_DATAVIEW_SELECTION_CHANGED(ID_SEARCHLISTCTRL, CSearchDlg::OnListItemSelected)

	EVT_BUTTON(IDC_SDOWNLOAD, CSearchDlg::OnBnClickedDownload)
	EVT_BUTTON(IDC_SEARCH_RESET, CSearchDlg::OnBnClickedReset)
	EVT_BUTTON(IDC_CLEAR_RESULTS, CSearchDlg::OnBnClickedClear)

	EVT_CHECKBOX(IDC_EXTENDEDSEARCHCHECK, CSearchDlg::OnExtendedSearchChange)
	EVT_CHECKBOX(IDC_FILTERCHECK, CSearchDlg::OnFilterCheckChange)
	EVT_CHECKBOX(ID_HIDE_POOR_RATINGS, CSearchDlg::OnRatingFilterChanged)

	EVT_MULENOTEBOOK_PAGE_CLOSING(ID_NOTEBOOK, CSearchDlg::OnSearchClosing)
	EVT_NOTEBOOK_PAGE_CHANGED(ID_NOTEBOOK, CSearchDlg::OnSearchPageChanged)

	// Event handlers for the parameter fields getting changed
	EVT_CUSTOM(wxEVT_TEXT, IDC_SEARCHNAME, CSearchDlg::OnFieldChanged)
	EVT_CUSTOM(wxEVT_TEXT, IDC_EDITSEARCHEXTENSION, CSearchDlg::OnFieldChanged)
	EVT_CUSTOM(wxEVT_TEXT, IDC_SPINSEARCHMIN, CSearchDlg::OnFieldChanged)
	EVT_CUSTOM(wxEVT_TEXT, IDC_SPINSEARCHMAX, CSearchDlg::OnFieldChanged)
	EVT_CUSTOM(wxEVT_TEXT, IDC_SPINSEARCHAVAILABILITY, CSearchDlg::OnFieldChanged)
	EVT_TEXT_ENTER(IDC_SPINSEARCHMIN, CSearchDlg::OnBnClickedStart)
	EVT_TEXT_ENTER(IDC_SPINSEARCHMAX, CSearchDlg::OnBnClickedStart)
	EVT_TEXT_ENTER(IDC_SPINSEARCHAVAILABILITY, CSearchDlg::OnBnClickedStart)
	EVT_CUSTOM(wxEVT_SPINCTRL, wxID_ANY, CSearchDlg::OnFieldChanged)
	EVT_CUSTOM(wxEVT_CHOICE, wxID_ANY, CSearchDlg::OnFieldChanged)

	// Event handlers for the filter fields getting changed.
	EVT_TEXT(ID_FILTER_TEXT, CSearchDlg::OnFilterTextChanged)
	EVT_TIMER(ID_FILTER_DEBOUNCE_TIMER, CSearchDlg::OnFilterDebounceTimer)
	EVT_TEXT_ENTER(ID_FILTER_TEXT, CSearchDlg::OnFilteringChange)
	EVT_CHECKBOX(ID_FILTER_INVERT, CSearchDlg::OnFilteringChange)
	EVT_CHECKBOX(ID_FILTER_KNOWN, CSearchDlg::OnFilteringChange)
	EVT_BUTTON(ID_FILTER_RESET, CSearchDlg::OnFilterReset)

	EVT_IDLE(CSearchDlg::OnIdle)
wxEND_EVENT_TABLE()

CSearchDlg::CSearchDlg(wxWindow *pParent)
: wxPanel(pParent, -1)
{
	// amuleDlg sets wxIdleEvent::SetMode(wxIDLE_PROCESS_SPECIFIED), so only windows carrying
	// this style are sent idle events at all -- without it OnIdle() never runs and the
	// coalesced hit-count flush never happens.
	SetExtraStyle(GetExtraStyle() | wxWS_EX_PROCESS_IDLE);

	m_filterTimer.SetOwner(this, ID_FILTER_DEBOUNCE_TIMER);

	m_last_search_time = 0;
	m_expiringSearchID = 0;
	m_inSearchClosing = false;
	m_startingLocalSearch = false;

	wxSizer *content = searchDlg(this, true);
	content->Show(this, true);

	m_progressbar = CastChild(ID_SEARCHPROGRESS, wxGauge);
	m_progressbar->SetRange(100);

	m_notebook = CastChild(ID_NOTEBOOK, CMuleNotebook);
	m_notebook->SetPopupHandler(this);
	Bind(wxEVT_RIGHT_DOWN, &CSearchDlg::OnSearchTabMenu, this);
	m_notebook->Bind(wxEVT_LEFT_DCLICK, &CSearchDlg::OnSearchTabDoubleClick, this);

	m_notebook->SetCloseIconWidth(SearchModeCloseWidth(m_notebook));
	m_notebook->AssignImageList(CreateSearchModeImages(m_notebook).release());

	m_metadataFields = new CSearchMetadataPanel(FindWindow(IDC_EDITSEARCHEXTENSION)->GetParent());
	s_extended_sizer->Add(m_metadataFields, wxSizerFlags().Expand().Border(wxALL, 5));
	m_metadataFields->Bind(wxEVT_TEXT, [this](wxCommandEvent &event) {
		OnFieldChanged(event);
		event.Skip();
	});
	m_metadataFields->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent &event) {
		OnFieldChanged(event);
		event.Skip();
	});
	m_metadataFields->Bind(wxEVT_TEXT_ENTER, &CSearchDlg::OnBnClickedStart, this);

	FixSearchTypes();

	CastChild(IDC_TypeSearch, wxChoice)->SetSelection(0);
	CastChild(IDC_SEARCHMINSIZE, wxChoice)->SetSelection(2);
	CastChild(IDC_SEARCHMAXSIZE, wxChoice)->SetSelection(2);

	// Not there initially.
	s_search_sizer->Show(s_extended_sizer, false);
	s_search_sizer->Show(s_filter_sizer, false);
	ApplyFilterSeparator(false);

	// Clear-history button, sitting in the action row directly after "Reset Fields" -- next to
	// the other one-shot commands rather than among the search parameters, and beside "Clear
	// Search Results" so the two destructive actions read as a pair. Anchored ahead of Clear
	// Search Results, so the three read most to least destructive rightwards.
	//
	// Still built here rather than in muuli_wdr because it is not a static control: it is shown
	// or hidden with the remember-history preference and enabled only while the combo holds
	// terms, and it backs up a right-click route that is unreachable on wxMSW -- the native
	// combobox's child EDIT window never forwards WM_CONTEXTMENU to wx.
	//
	// The separator is inserted with it and tracked so the pref-driven hide takes both away; a
	// stray divider would open a gap in the row.
	if (wxWindow *clearResultsBtn = FindWindow(IDC_CLEAR_RESULTS)) {
		if (wxSizer *row = clearResultsBtn->GetContainingSizer()) {
			size_t at = row->GetItemCount();
			size_t index = 0;
			for (const wxSizerItem *item : row->GetChildren()) {
				if (item->GetWindow() == clearResultsBtn) {
					at = index;
					break;
				}
				++index;
			}
			// Button first, then its divider, so both land before the anchor
			// and the row stays button|divider|button all the way across.
			// Parent is the row's own, not the dialog: this sizer lives in a
			// wxStaticBoxSizer and positions in the static box's client area, so a
			// child of the dialog is drawn offset by the box frame and label.
			wxWindow *const rowParent = clearResultsBtn->GetParent();
			m_clearHistoryBtn = new wxButton(rowParent, wxID_ANY, _("Clear Search History"));
			row->Insert(at, m_clearHistoryBtn, wxSizerFlags().Center().Border(wxALL, 5));
			m_clearHistorySep = new wxStaticLine(
				rowParent, wxID_ANY, wxDefaultPosition, wxSize(-1, 20), wxLI_VERTICAL);
			row->Insert(at + 1, m_clearHistorySep, wxSizerFlags().Center().Border(wxALL, 5));
			m_clearHistoryBtn->Bind(wxEVT_BUTTON, &CSearchDlg::OnBnClickedClearHistory, this);
		}
	}

	ApplySearchHistoryPref();

	Layout();
}

void CSearchDlg::ApplyFilterSeparator(bool shown)
{
	// The rule introduces the filter row, so it goes away with it: left behind it would sit
	// under the action buttons with nothing beneath, reading as a border on the search box
	// rather than a divider. Found by id rather than held as a member because muuli_wdr owns it
	// -- the row it divides is static, unlike the clear-history pair built here.
	if (wxWindow *sep = FindWindow(ID_FILTER_SEPARATOR)) {
		sep->Show(shown);
	}
}

void CSearchDlg::ApplySearchHistoryPref()
{
	const bool wantHistory = CPreferences::RememberSearchHistory();

	RebuildSearchNameField(wantHistory);

	if (m_clearHistoryBtn) {
		m_clearHistoryBtn->Show(wantHistory);
	}
	if (m_clearHistorySep) {
		m_clearHistorySep->Show(wantHistory);
	}

	// Only populate when the preference allows it. searchhistory.dat is left untouched either
	// way, so turning the preference back on restores the previous terms instead of starting
	// from an empty list.
	if (wantHistory) {
		LoadSearchHistory();
	}

	Layout();
}

wxTextEntry *CSearchDlg::RebuildSearchNameField(bool wantHistory)
{
	wxWindow *current = FindWindow(IDC_SEARCHNAME);
	if (current == nullptr) {
		return nullptr;
	}

	// wxComboBox is not a wxTextCtrl (it is wxWindowWithItems<wxControl, wxComboBoxBase>), so
	// which one is in place decides whether a dropdown and its history exist at all.
	const bool haveCombo = (dynamic_cast<wxComboBox *>(current) != nullptr);
	if (haveCombo == wantHistory) {
		// Right control already in place, so nothing to rebuild -- but it may still need the
		// context menu. At construction the combo here is the one muuli_wdr built, which this
		// class never created and therefore never bound; leaving the binding to the creation path
		// below meant the "Clear search history" item was missing until the preference was
		// toggled.
		if (wantHistory && !m_searchNameCtxBound) {
			dynamic_cast<wxComboBox *>(current)->Bind(
				wxEVT_CONTEXT_MENU, &CSearchDlg::OnSearchNameContextMenu, this);
			m_searchNameCtxBound = true;
		}
		return dynamic_cast<wxTextEntry *>(current);
	}

	wxSizer *slot = current->GetContainingSizer();
	if (slot == nullptr) {
		return dynamic_cast<wxTextEntry *>(current);
	}

	// Carry the typed value across; the swap is a UI change, not a reason to
	// lose what the user was in the middle of typing.
	const wxString typed = dynamic_cast<wxTextEntry *>(current)->GetValue();

	// Same parent as the control being replaced, for the reason given at the
	// clear-history button above.
	wxWindow *const slotParent = current->GetParent();

	wxWindow *replacement = nullptr;
	if (wantHistory) {
		wxComboBox *combo = new wxComboBox(slotParent,
			IDC_SEARCHNAME,
			wxEmptyString,
			wxDefaultPosition,
			wxSize(80, -1),
			0,
			nullptr,
			wxTE_PROCESS_ENTER);
		// The context menu is bound per instance, so a freshly created combo needs it
		// re-attached -- unlike the id-keyed event-table entries, which survive the swap by
		// themselves.
		combo->Bind(wxEVT_CONTEXT_MENU, &CSearchDlg::OnSearchNameContextMenu, this);
		m_searchNameCtxBound = true;
		replacement = combo;
	} else {
		// wxTE_PROCESS_ENTER kept so Enter still starts the search through the existing
		// EVT_TEXT_ENTER entry. A plain text control carries no history menu, so the binding is
		// gone with the old combo.
		m_searchNameCtxBound = false;
		replacement = new wxTextCtrl(slotParent,
			IDC_SEARCHNAME,
			wxEmptyString,
			wxDefaultPosition,
			wxSize(80, -1),
			wxTE_PROCESS_ENTER);
	}

	// Replace() swaps the window inside the existing sizer item, so the slot keeps its
	// proportion and border flags; the detached window is ours to destroy.
	slot->Replace(current, replacement);
	current->Destroy();

	wxTextEntry *entry = dynamic_cast<wxTextEntry *>(replacement);
	if (entry != nullptr) {
		entry->SetValue(typed);
	}
	return entry;
}

void CSearchDlg::OnBnClickedClearHistory(wxCommandEvent &WXUNUSED(evt))
{
	ConfirmAndClearSearchHistory();
}

// Both routes into clearing -- this button and the combo's context menu -- delete
// searchhistory.dat outright with no undo, so both ask first. The prompt lives here rather
// than in ClearSearchHistory() so the latter stays usable as a plain action if anything
// ever needs to clear without asking.
void CSearchDlg::ConfirmAndClearSearchHistory()
{
	const int answer = theApp->ShowAlert(_("Clear the saved search history? This cannot be undone."),
		_("Clear Search History"),
		wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,
		this);
	if (answer == wxYES) {
		ClearSearchHistory();
	}
}

CSearchDlg::~CSearchDlg() {}

namespace
{
// Search *query* history -- the strings typed into the Name field, not the results they
// returned. Deliberately not stored in amule.conf: query terms are arguably private, and
// putting them in the main config both bloats it and makes them travel with the file
// (config backups, for one). A dedicated file mirrors eMule's AC_SearchStrings.dat.
wxString SearchHistoryFilePath()
{
	return thePrefs::GetConfigDir() + "searchhistory.dat";
}
} // namespace

void CSearchDlg::LoadSearchHistory()
{
	// With the preference off the Name field is a plain wxTextCtrl, so there is no dropdown to
	// fill and the cast below would be null. Guarding here as well as at the call site keeps
	// every future caller safe.
	wxComboBox *combo = CastChild(IDC_SEARCHNAME, wxComboBox);
	if (combo == nullptr || !CPreferences::RememberSearchHistory()) {
		UpdateClearHistoryButton();
		return;
	}

	combo->Clear(); // item list, not the (empty at startup) text value

	CTextFile file;
	wxArrayString entries;
	if (file.Open(SearchHistoryFilePath(), CTextFile::read)) {
		// txtIgnoreEmptyLines|txtStripWhitespace has no single named EReadTextFile enumerator to
		// cast to, and txtReadDefault also drops '#'-led lines, which would silently eat a
		// legitimate search term. Read unfiltered and do the trim and empty-drop by hand instead.
		for (const wxString &line : file.ReadLines(txtReadAll)) {
			wxString trimmed = line;
			trimmed.Trim(true).Trim(false);
			if (!trimmed.IsEmpty()) {
				entries.Add(trimmed);
			}
		}
		file.Close();
	}

	size_t count = std::min<size_t>(entries.GetCount(), MAX_SEARCH_HISTORY_ENTRIES);
	for (size_t i = 0; i < count; ++i) {
		combo->Append(entries[i]);
	}
	// Feeds the dropdown's type-ahead suggestion (eMule's ACO_AUTOSUGGEST); re-armed here and
	// after every RecordSearchHistory/ClearSearchHistory call so it always reflects the current
	// entry set.
	combo->AutoComplete(entries);

	UpdateClearHistoryButton();
}

void CSearchDlg::RecordSearchHistory(const wxString &term)
{
	if (!CPreferences::RememberSearchHistory() || term.IsEmpty()) {
		return;
	}

	// Null when the preference was turned off (plain wxTextCtrl in place). The check above
	// already covers that, but this stays defensive because the two states have to agree for
	// the cast to be safe.
	wxComboBox *combo = CastChild(IDC_SEARCHNAME, wxComboBox);
	if (combo == nullptr) {
		return;
	}

	wxArrayString current;
	for (unsigned int i = 0; i < combo->GetCount(); ++i) {
		current.Add(combo->GetString(i));
	}
	wxArrayString entries = ApplySearchHistoryEntry(current, term, MAX_SEARCH_HISTORY_ENTRIES);

	combo->Clear();
	for (const wxString &entry : entries) {
		combo->Append(entry);
	}
	// combo->Clear() above only touches the item list, but set the value back explicitly anyway
	// so behaviour does not depend on that not changing across wx versions/platforms.
	combo->SetValue(term);
	combo->AutoComplete(entries);

	CTextFile file;
	if (file.Open(SearchHistoryFilePath(), CTextFile::write)) {
		file.WriteLines(entries);
		file.Close();
	}

	UpdateClearHistoryButton();
}

void CSearchDlg::ClearSearchHistory()
{
	if (wxFileExists(SearchHistoryFilePath())) {
		wxRemoveFile(SearchHistoryFilePath());
	}

	// Reached from the context menu and from the Clear button, both of which only exist
	// alongside a combo -- but the cast is checked so a future caller cannot turn a
	// disabled-history state into a null dereference.
	if (wxComboBox *combo = CastChild(IDC_SEARCHNAME, wxComboBox)) {
		combo->Clear();
		// Empty array is how wx disables completion (wxMSW routes it to
		// DisableCompletion()), so the last term stops being suggested too.
		combo->AutoComplete(wxArrayString());
	}

	UpdateClearHistoryButton();
}

void CSearchDlg::UpdateClearHistoryButton()
{
	if (m_clearHistoryBtn == nullptr) {
		return;
	}

	const wxComboBox *combo = CastChild(IDC_SEARCHNAME, wxComboBox);
	m_clearHistoryBtn->Enable(combo != nullptr && combo->GetCount() > 0);
}

void CSearchDlg::OnSearchNameContextMenu(wxContextMenuEvent &WXUNUSED(evt))
{
	wxComboBox *combo = CastChild(IDC_SEARCHNAME, wxComboBox);

	// Overriding the field's context menu (to append the history action below) must not
	// silently drop the standard edit actions -- a plain wxComboBox's only other context menu
	// is this one, so without these items right-clicking the field would offer no way to paste
	// or copy. Same custom-Paste-ID idiom as CMuleTextCtrl::OnRightDown: wxMenu auto-enables
	// Cut/Copy off wx's own selection tracking, but is too permissive about wxID_PASTE --
	// enabled even with an empty clipboard -- so Paste gets a custom ID and its own check.
	enum
	{
		ID_SEARCHNAME_PASTE = wxID_HIGHEST + 668
	};

	wxMenu menu;
	menu.Append(wxID_CUT);
	menu.Append(wxID_COPY);
	menu.Append(ID_SEARCHNAME_PASTE, _("Paste"));
	menu.Append(wxID_SELECTALL);

	bool canPaste = false;
	if (combo->CanPaste()) {
		if (wxTheClipboard->Open()) {
			if (wxTheClipboard->IsSupported(wxDF_TEXT)) {
				wxTextDataObject data;
				wxTheClipboard->GetData(data);
				canPaste = !data.GetText().IsEmpty();
			}
			wxTheClipboard->Close();
		}
	}
	menu.Enable(ID_SEARCHNAME_PASTE, canPaste);

	// Separator: "Clear" is a one-shot action, not another edit command --
	// keeping it visually apart avoids reading it as one of the group above.
	menu.AppendSeparator();
	wxMenuItem *clearItem = menu.Append(wxID_ANY, _("Clear Search History"));
	clearItem->Enable(combo->GetCount() > 0);

	menu.Bind(wxEVT_MENU, [combo](wxCommandEvent &) { combo->Cut(); }, wxID_CUT);
	menu.Bind(wxEVT_MENU, [combo](wxCommandEvent &) { combo->Copy(); }, wxID_COPY);
	menu.Bind(wxEVT_MENU, [combo](wxCommandEvent &) { combo->Paste(); }, ID_SEARCHNAME_PASTE);
	menu.Bind(wxEVT_MENU, [combo](wxCommandEvent &) { combo->SetSelection(-1, -1); }, wxID_SELECTALL);
	// Deferred off the popup's own modal loop: this handler runs while PopupMenu() is still
	// unwinding, and putting a modal dialog up before the menu has finished tearing down
	// misbehaves on wxOSX. The button route needs no such care -- no popup is involved there.
	menu.Bind(
		wxEVT_MENU,
		[this](wxCommandEvent &) { CallAfter(&CSearchDlg::ConfirmAndClearSearchHistory); },
		clearItem->GetId());

	PopupMenu(&menu);
}

std::optional<CSearchForm> CSearchDlg::GetSearchForm(wxUIntPtr id) const
{
#ifdef CLIENT_GUI
	const CSearchForm *form = theApp->searchlist->GetSearchForm(id);
	return form ? std::optional<CSearchForm>(*form) : std::nullopt;
#else
	const auto *params = theApp->searchlist->GetSearchParams(static_cast<uint32_t>(id));
	if (!params)
		return std::nullopt;
	CSearchForm form{ *params, theApp->searchlist->GetSearchLifecycleKindById(id) };
	// Restored searches keep their query separately from the recorded filters.
	form.params.searchString = theApp->searchlist->GetSearchStringById(static_cast<uint32_t>(id));
	return form;
#endif
}

std::optional<CSearchDlg::SearchFormChoices> CSearchDlg::GetSearchFormChoices(const CSearchForm &form) const
{
	const auto &params = form.params;
	const SearchFormChoices choices{ FindSearchFormChoice(SearchFormFileTypes(), params.typeText),
		FindSearchFormChoice(m_searchTypeChoices, form.type) };
	if (choices.fileType == wxNOT_FOUND || choices.searchType == wxNOT_FOUND ||
		IsRelatedSearchQuery(params.searchString) ||
		params.minLength > SEARCH_MAX_MIN_DURATION_SECONDS ||
		params.minBitrateKbps > SEARCH_MAX_MIN_BITRATE_KBPS)
		return std::nullopt;
#ifdef CLIENT_GUI
	if (SearchFormHasMediaFilters(params) && !theApp->m_connect->ServerSupportsSearchMetadata())
		return std::nullopt;
#endif
	return choices;
}

bool CSearchDlg::CanLoadSearchForm(const CSearchForm &form) const
{
	return GetSearchFormChoices(form).has_value();
}

uint64_t CSearchDlg::GetSearchFormSession() const
{
#ifdef CLIENT_GUI
	return theApp->searchlist->GetSearchFormSession();
#else
	return 0;
#endif
}

bool CSearchDlg::IsFormSearchTab(const CSearchListCtrl &page) const
{
	return page.GetSearchId() && !page.IsBrowse() && !IsRelatedSearchQuery(page.GetSearchTabLabel());
}

void CSearchDlg::OnSearchTabMenu(wxMouseEvent &event)
{
	if (event.GetEventObject() != m_notebook) {
		event.Skip();
		return;
	}
	const int selected = m_notebook->GetSelection();
	if (selected == wxNOT_FOUND)
		return;
	auto *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(selected));
	if (!page)
		return;
	const wxUIntPtr id = page->GetSearchId();
	wxMenu menu;
	if (IsFormSearchTab(*page)) {
		const auto form = GetSearchForm(id);
		const bool loadable = form && CanLoadSearchForm(*form);
		auto *load = menu.Append(wxID_ANY, _("Load into search form"));
		load->Enable(loadable);
		auto *repeat = menu.Append(wxID_ANY, _("Repeat search"));
		// Re-running a search that still runs would only switch to this tab.
		repeat->Enable(loadable && !IsRunningSearchStatus(GetTabSearchStatus(*page)));
		const wxWeakRef<CSearchListCtrl> target(page);
		const uint64_t session = GetSearchFormSession();
		const auto stillValid = [this, id, target, form, session]() {
			return target && GetSearchList(id) == target.get() && form &&
			       session == GetSearchFormSession();
		};
		menu.Bind(
			wxEVT_MENU,
			[this, id, form, stillValid](wxCommandEvent &) {
				if (stillValid())
					LoadSearchForm(id, *form);
			},
			load->GetId());
		menu.Bind(
			wxEVT_MENU,
			[this, id, target, form, stillValid](wxCommandEvent &) {
				if (stillValid() && LoadSearchForm(id, *form))
					StartSearchFromForm(target.get());
			},
			repeat->GetId());
		menu.AppendSeparator();
	}
	menu.Append(MP_CLOSE_TAB, _("Close tab"));
	menu.Append(MP_CLOSE_ALL_TABS, _("Close all tabs"));
	menu.Append(MP_CLOSE_OTHER_TABS, _("Close other tabs"));
	// Keep close-command routing and the synchronous native popup handling in the notebook.
	m_notebook->PopupMenu(&menu);
}

// The same action as "Load into search form", without the menu.
void CSearchDlg::OnSearchTabDoubleClick(wxMouseEvent &event)
{
	const wxPoint position = event.GetPosition();
	long flags = 0;
	const int tab = m_notebook->HitTest(position, &flags);
	// The first click of a double-click on the 'x' already closed that tab.
	if (tab == wxNOT_FOUND || m_notebook->IsCloseIconHit(position, tab, flags)) {
		event.Skip();
		return;
	}
	const auto *page = dynamic_cast<const CSearchListCtrl *>(m_notebook->GetPage(tab));
	if (!page || !IsFormSearchTab(*page)) {
		event.Skip();
		return;
	}
	const auto form = GetSearchForm(page->GetSearchId());
	if (form && CanLoadSearchForm(*form))
		LoadSearchForm(page->GetSearchId(), *form);
}

bool CSearchDlg::LoadSearchForm(wxUIntPtr id, const CSearchForm &expected)
{
	// EC replies can close a tab or replace its cached data while the popup is open.
	if (!GetSearchList(id))
		return false;
	const auto form = GetSearchForm(id);
	if (!form || !CSearchRequest(form->type, form->params)
			      .SameRequest(CSearchRequest(expected.type, expected.params)))
		return false;
	const auto choices = GetSearchFormChoices(*form);
	if (!choices)
		return false;
	const auto &params = form->params;
	CastChild(IDC_SEARCHNAME, wxTextEntry)->ChangeValue(params.searchString);
	CastChild(IDC_EDITSEARCHEXTENSION, wxTextCtrl)->ChangeValue(params.extension);
	const auto setSize = [this](int numberId, int unitId, uint64_t bytes) {
		const auto size = FormatSearchFormSize(bytes);
		CastChild(numberId, wxTextCtrl)->ChangeValue(size.number);
		CastChild(unitId, wxChoice)->SetSelection(size.unit);
	};
	setSize(IDC_SPINSEARCHMIN, IDC_SEARCHMINSIZE, params.minSize);
	setSize(IDC_SPINSEARCHMAX, IDC_SEARCHMAXSIZE, params.maxSize);
	CastChild(IDC_SPINSEARCHAVAILABILITY, wxTextCtrl)
		->ChangeValue(wxString::Format("%u", params.availability));
	CastChild(IDC_TypeSearch, wxChoice)->SetSelection(choices->fileType);
	auto *searchType = CastChild(ID_SEARCHTYPE, wxBitmapComboBox);
	searchType->SetSelection(choices->searchType);
	searchType->SetToolTip(SearchModeHelp(form->type));
#ifdef CLIENT_GUI
	m_metadataFields->SetSupported(theApp->m_connect->ServerSupportsSearchMetadata());
#endif
	m_metadataFields->Set(params);
	const bool extended = SearchFormHasFilters(params);
	CastChild(IDC_EXTENDEDSEARCHCHECK, wxCheckBox)->SetValue(extended);
	s_search_sizer->Show(s_extended_sizer, extended);
	Layout();
	wxCommandEvent changed;
	OnFieldChanged(changed);
	FindWindow(IDC_SEARCHNAME)->SetFocus();
	return true;
}

void CSearchDlg::FixSearchTypes()
{
	wxBitmapComboBox *searchchoice = CastChild(ID_SEARCHTYPE, wxBitmapComboBox);

	searchchoice->Clear();

	bool supportsAll = true;
#ifdef CLIENT_GUI
	supportsAll = theApp->m_connect && theApp->m_connect->ServerSupportsSearchAll();
	m_metadataFields->SetSupported(
		theApp->m_connect && theApp->m_connect->ServerSupportsSearchMetadata());
#endif
	long savedType = 0;
	wxConfigBase::Get()->Read("/eMule/DefaultSearchType", &savedType, 0);
	const auto choices = BuildSearchTypeChoices(
		thePrefs::GetNetworkED2K(), thePrefs::GetNetworkKademlia(), supportsAll, savedType);
	m_searchTypeChoices = choices.types;
	for (SearchType type : m_searchTypeChoices) {
		searchchoice->Append(SearchModeLabel(type),
			wxArtProvider::GetBitmapBundle(SearchModeArtId(type), wxART_OTHER, wxSize(16, 16)));
	}
	if (choices.selection >= 0) {
		searchchoice->SetSelection(choices.selection);
		const int canonical = GetSelectedSearchTypeCanonical();
		if (canonical != wxNOT_FOUND) {
			searchchoice->SetToolTip(SearchModeHelp(static_cast<SearchType>(canonical)));
		}
	}
#ifdef __WXOSX__
	// The generic combo's default button slot is narrower than the native
	// bezel, which clips its right edge. Spacing would pull the button inside
	// the frame, so widen the slot instead.
	searchchoice->SetButtonPosition(searchchoice->FromDIP(24));
#endif
	// The control is created empty, so refresh its size after adding the choices.
	searchchoice->SetMinSize(wxDefaultSize);
	searchchoice->InvalidateBestSize();
	wxSize bestSize = searchchoice->GetBestSize();
	// Every port measures the text but omits the bitmap cell from the best width.
	const int bitmapWidth = searchchoice->GetBitmapSize().x;
	if (bitmapWidth > 0) {
		bestSize.x += bitmapWidth + searchchoice->FromDIP(4);
	}
	searchchoice->SetMinSize(bestSize);
	Layout();
}

int CSearchDlg::GetSelectedSearchTypeCanonical()
{
	const int selection = CastChild(ID_SEARCHTYPE, wxBitmapComboBox)->GetSelection();
	return selection >= 0 && static_cast<size_t>(selection) < m_searchTypeChoices.size()
		       ? static_cast<int>(m_searchTypeChoices[selection])
		       : wxNOT_FOUND;
}

void CSearchDlg::OnSearchTypeChanged(wxCommandEvent &WXUNUSED(evt))
{
	const int canonical = GetSelectedSearchTypeCanonical();
	if (canonical != wxNOT_FOUND) {
		CastChild(ID_SEARCHTYPE, wxBitmapComboBox)
			->SetToolTip(SearchModeHelp(static_cast<SearchType>(canonical)));
		wxConfigBase::Get()->Write("/eMule/DefaultSearchType", (long)canonical);
	}
	// A different type is a new request, so the query need not change to search again.
	UpdateStartButtonState();
}

void CSearchDlg::ResetResultViews()
{
	// A restarted daemon restores results, not the running searches behind them.
	// Discard the previous session's progress before its first new poll arrives.
	m_searchProgress.clear();
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));
		if (page == nullptr) {
			continue;
		}
		// Re-show the id the tab already has: same tab, same search, but the model reloads from
		// the index rather than keeping items that no longer point at anything.
		page->ClearSearchRequest();
		page->ShowResults(page->GetSearchId());
	}
}

CSearchListCtrl *CSearchDlg::GetSearchList(wxUIntPtr id)
{
	int nPages = m_notebook->GetPageCount();
	for (int i = 0; i < nPages; i++) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));

		if (page->GetSearchId() == id) {
			return page;
		}
	}

	return NULL;
}

void CSearchDlg::RekeySearch(wxUIntPtr oldID, wxUIntPtr newID)
{
	if (oldID == newID) {
		return;
	}
	if (CSearchListCtrl *page = GetSearchList(oldID)) {
		page->SetSearchId(newID);
	}
}

wxUIntPtr CSearchDlg::GetVisibleSearchId()
{
	int sel = m_notebook->GetSelection();
	// wxWidgets can transiently report an out-of-range selection while closing a tab.
	if (sel < 0 || sel >= static_cast<int>(m_notebook->GetPageCount())) {
		return 0;
	}
	CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(sel));
	return page ? page->GetSearchId() : 0;
}

void CSearchDlg::ApplyProgressToBar(uint32 status)
{
	const bool finished = !IsRunningSearchStatus(status);
	if (finished) {
		// Finished (ed2k or Kad): reset the bar.
		m_progressbar->SetValue(0);
	} else {
		// Running: real global percent, or the Kad cosmetic ramp.
		UpdateProgress(status);
	}
	// Keep Stop in step with the visible tab's lifecycle -- live while the search runs, greyed
	// once it finishes. Both callers feed this the visible tab's status
	// (RefreshVisibleTabProgress on monolithic, UpdateSearchProgress on the remote GUI), so
	// Stop follows the selected tab rather than the most-recently-started search.
	FindWindow(IDC_CANCELS)->Enable(!finished);
}

void CSearchDlg::RefreshVisibleTabProgress()
{
#ifndef CLIENT_GUI
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		auto *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));
		if (page && page->IsSearchRunning() &&
			theApp->searchlist->GetSearchLifecycleStateById(page->GetSearchId()) ==
				CSearchList::SEARCH_LIFECYCLE_FINISHED) {
			page->SetSearchRunning(false);
			UpdateHitCount(page);
		}
	}
#endif
	wxUIntPtr sid = GetVisibleSearchId();
#ifdef CLIENT_GUI
	const auto progress = m_searchProgress.find(sid);
	const CSearchListCtrl *page = sid ? GetSearchList(sid) : nullptr;
	// An optimistic tab with no reply yet is pending; an unknown/restored tab
	// has no running request until the daemon reports one.
	const uint32 status = progress != m_searchProgress.end()
				      ? progress->second
				      : (page && page->GetSearchRequest() ? 0 : 0xffff);
	ApplyProgressToBar(status);
#else
	// No tab => empty bar; otherwise reuse the same sentinel the EC PROGRESS
	// reply builds, so monolithic and the remote GUI stay in lockstep.
	ApplyProgressToBar(sid ? theApp->searchlist->GetSearchBarStatusById(sid) : 0xffff);
#endif
	// Keep the Kad-only "More" button in step with the visible tab: enabled only while it is a
	// running Kad search, greyed once the search completes (IsKadSearch goes false when the Kad
	// search ends). Refreshing it on the same tick the bar updates is what makes it grey out on
	// completion instead of lingering until the next tab switch.
	FindWindow(IDC_SEARCHMORE)->Enable(MoreAllowed((uint32_t)sid));
}

void CSearchDlg::UpdateSearchProgress(uint32 searchID, uint32 status)
{
	// Cache per-tab so a tab switch can refresh the bar instantly.
	const auto cached = m_searchProgress.find(searchID);
	const bool wasRunning = cached == m_searchProgress.end() || IsRunningSearchStatus(cached->second);
	m_searchProgress[searchID] = status;

	if (wasRunning && !IsRunningSearchStatus(status)) {
		// Search finished: clear this tab's Kad "!" marker (a no-op for an ed2k tab, which has
		// none) regardless of which tab is visible, so each tab clears independently as its own
		// search completes. Only on the transition: the remote GUI polls finished tabs too, and
		// each KadSearchEnd re-enables Search while another search still runs.
		KadSearchEnd(searchID);
	}
	// The single bottom bar tracks the visible tab only.
	if (searchID == GetVisibleSearchId()) {
		ApplyProgressToBar(status);
#ifdef CLIENT_GUI
		// Refresh the Kad-only "More" button from the per-search kind/lifecycle the daemon just
		// reported: IsKadSearch reads the remote cache that CSearchListRem::HandlePacket updated
		// immediately before this call. (Monolithic drives the button from the local Kad layer on
		// tab change.)
		FindWindow(IDC_SEARCHMORE)->Enable(MoreAllowed((uint32_t)searchID));
#endif
	}
}

bool CSearchDlg::HasRunningEd2kSearch() const
{
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		const CSearchListCtrl *ctrl = dynamic_cast<const CSearchListCtrl *>(m_notebook->GetPage(i));
		// A browse tab is not an ed2k search, and the placeholder tab that
		// exists before the first search has no id yet.
		if (!ctrl || ctrl->IsBrowse()) {
			continue;
		}
		const wxUIntPtr sid = ctrl->GetSearchId();
		if (!sid) {
			continue;
		}
		// Kad searches carry their own IDs and run in parallel, so a running
		// one is not in the way of a new ed2k search.
		if ((ctrl->GetSearchRequest() && ctrl->GetSearchRequest()->GetType() == KadSearch) ||
			theApp->searchlist->IsKadSearch((uint32_t)sid)) {
			continue;
		}

		if (theApp->searchlist->HasEd2kComponent(static_cast<uint32_t>(sid))) {
			return true;
		}
	}
	return false;
}

void CSearchDlg::AddResult(CSearchFile *toadd)
{
	CSearchListCtrl *outputwnd = GetSearchList(toadd->GetSearchID());

	if (outputwnd) {
		outputwnd->AddResult(toadd);

		// Update the result count -- coalesced to one recompute per idle,
		// see m_pendingHitCount.
		m_pendingHitCount.insert(outputwnd);
	}
}

void CSearchDlg::UpdateResult(CSearchFile *toupdate)
{
	CSearchListCtrl *outputwnd = GetSearchList(toupdate->GetSearchID());

	if (outputwnd) {
		outputwnd->UpdateResult(toupdate);

		// Update the result count -- coalesced to one recompute per idle,
		// see m_pendingHitCount.
		m_pendingHitCount.insert(outputwnd);
	}
}

void CSearchDlg::OnIdle(wxIdleEvent &evt)
{
	evt.Skip();

	if (m_pendingHitCount.empty()) {
		return;
	}

	// Drive off the notebook's live pages rather than the pending set: a tab closed since the
	// mark is simply never matched, so a stale pointer is only ever compared, never followed.
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));
		if (page && m_pendingHitCount.count(page)) {
			UpdateHitCount(page);
		}
	}
	m_pendingHitCount.clear();
}

// The Download button acts on the selection, so one place answers whether it is available
// and both routes here ask it: the selection changing, and a tab switch bringing a
// different list to the front. They disagreed before -- the selection route only ever
// enabled, so deselecting the last row left an armed button that did nothing until a tab
// switch corrected it.
void CSearchDlg::UpdateDownloadButtonState()
{
	bool enable = false;
	const int selection = m_notebook->GetSelection();
	if (selection >= 0 && selection < static_cast<int>(m_notebook->GetPageCount())) {
		// A page that is not a result list (or a half-built tab) leaves the
		// button off rather than dereferencing a failed cast.
		if (const CSearchListCtrl *ctrl =
				dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(selection))) {
			enable = ctrl->GetSelectedItemCount() > 0;
		}
	}
	FindWindow(IDC_SDOWNLOAD)->Enable(enable);
}

void CSearchDlg::OnListItemSelected(wxDataViewEvent &event)
{
	// Recompute rather than Enable(true): wxDataViewCtrl sends this same event when the last
	// selected row is deselected, and the button has to go back off with it.
	UpdateDownloadButtonState();

	event.Skip();
}

void CSearchDlg::OnExtendedSearchChange(wxCommandEvent &event)
{
	s_search_sizer->Show(s_extended_sizer, event.IsChecked());

	Layout();
}

void CSearchDlg::OnFilterCheckChange(wxCommandEvent &event)
{
	s_search_sizer->Show(s_filter_sizer, event.IsChecked());
	ApplyFilterSeparator(event.IsChecked());
	Layout();

	int nPages = m_notebook->GetPageCount();
	for (int i = 0; i < nPages; i++) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));

		page->EnableFiltering(event.IsChecked());

		UpdateHitCount(page);
	}
}

CSearchListCtrl *CSearchDlg::GetRatingFilterPage() const
{
	auto *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetCurrentPage());
	return page && page->GetSearchId() && !page->IsBrowse() ? page : nullptr;
}

void CSearchDlg::RefreshRatingFilter()
{
	const CSearchListCtrl *page = GetRatingFilterPage();
	auto *check = CastChild(ID_HIDE_POOR_RATINGS, wxCheckBox);
	check->Enable(page != nullptr);
	check->SetValue(page && page->GetHidePoorRatings());
}

void CSearchDlg::OnRatingFilterChanged(wxCommandEvent &event)
{
	if (auto *page = GetRatingFilterPage()) {
		page->SetHidePoorRatings(event.IsChecked());
		UpdateHitCount(page);
		UpdateDownloadButtonState();
	}
}

void CSearchDlg::OnSearchClosing(wxBookCtrlEvent &evt)
{
	CSearchListCtrl *ctrl = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(evt.GetSelection()));
	wxASSERT(ctrl);
	// Capture the ID *before* ShowResults(0), which sets m_nResultsID = 0 -- so every
	// GetSearchId() after that line returns 0, and the stop/free calls below silently addressed
	// search 0 rather than this tab's search: no EC_OP_SEARCH_STOP was ever sent,
	// RemoveResults(0) freed nothing, and the progress erase left the real entry behind. That
	// is what made the daemon-side close gate look correct while the request never arrived.
	const wxUIntPtr searchID = ctrl->GetSearchId();
	// RemoveResults below fires MuleNotify::Search_Removed, which routes back into
	// CloseSearchTab for this very tab; the flag makes that a no-op instead of a recursive
	// close. Scoped so it clears on every exit path.
	CScopedFlag closingGuard(m_inSearchClosing);
	// Zero to avoid results added while destructing.
	ctrl->ShowResults(0);
	// No daemon stop when CloseSearchTab drives this -- DeletePage fires this handler
	// synchronously -- since the daemon already discarded this id.
	ReleaseSearch(searchID, searchID != m_expiringSearchID);
	m_expiringSearchID = 0;

	// Do cleanups if this was the last tab
	if (m_notebook->GetPageCount() == 1) {
		RefreshRatingFilter();
		FindWindow(IDC_SDOWNLOAD)->Enable(false);
		FindWindow(IDC_CLEAR_RESULTS)->Enable(false);
	}
}

void CSearchDlg::OnStartRejected(wxUIntPtr searchID, const wxString &error)
{
	// A rejected browse ("View Files") reaches this same path in amuleGUI -- SendBrowseRequest
	// sends the same EC_TAG_SEARCH_REF and the daemon echoes it on its failure exits too. It
	// needs the tab dropped and the reason shown, but NOT the search-button reset below: the
	// user never pressed Search, so clearing Download/Stop would disable them for whatever tab
	// is visible.
	const CSearchListCtrl *ctrl = GetSearchList(searchID);
	const bool wasBrowse = ctrl && ctrl->IsBrowse();

	// Drop the tab the client optimistically created for a start that never
	// happened (no-op in the monolithic build, which creates none).
	CloseSearchTab(searchID);

	if (!error.IsEmpty()) {
		// Deferred off the current call stack: in amuleGUI this runs inside CECSocket's reply
		// handling, and a modal spins a nested event loop that re-enters CECSocket::OnInput
		// and clobbers its rx state -- the same hazard CAddLinkHandler documents. Harmless in the
		// monolithic build, so both go through the one path.
		//
		// `error` is captured BY VALUE, not by reference: it is a const& to the caller's string
		// and this body runs after that caller has returned.
		const wxString title = wasBrowse ? _("ERROR") : _("Search warning");
		wxTheApp->CallAfter([error, title]() {
			theApp->ShowAlert(error, title, wxOK | wxCENTRE | wxICON_INFORMATION);
		});
	}

	if (!wasBrowse) {
		// A rejected replacement leaves the previous search running. Restore
		// controls from the tab that remains visible, not a blanket idle state.
		FindWindow(IDC_STARTS)->Enable();
		UpdateDownloadButtonState();
		RefreshVisibleTabProgress();
	}
}

void CSearchDlg::OnSearchAdded(wxUIntPtr searchID, const wxString &name, uint32 kind)
{
	if (m_startingLocalSearch) {
		// The local user's own search: OnBnClickedStart creates its tab
		// itself, selected, as soon as StartNewSearch returns.
		return;
	}

	if (GetSearchList(searchID)) {
		return; // already have a tab for it
	}
	// Labelled like any other tab -- "(0)" hit count, "!" for a Kad search -- since it is the
	// same kind of thing and needs no separate vocabulary. Unselected: it appears unprompted, so
	// it must not pull the selection away from what the user is doing. Synchronous, matching its
	// mirror Search_Removed -> CloseSearchTab: both run from wherever the core changed the
	// search set, including inside EC packet handling.
	CreateNewTab(((kind == KadSearch || kind == AllSearch) ? "!" : "") + name + " (0)",
		searchID,
		false,
		static_cast<SearchType>(kind));
	if (CSearchListCtrl *page = GetSearchList(searchID)) {
		page->SetSearchTabLabel(name);
		page->SetSearchRunning(kind == KadSearch || kind == AllSearch);
	}
}

void CSearchDlg::ReleaseSearch(wxUIntPtr searchID, bool stopOnDaemon)
{
	m_searchProgress.erase(searchID);
	// The "More"-is-spent memo dies with the search: a re-run gets a fresh searchID anyway, and
	// leaving entries behind would grow this set for the life of the session.
	m_moreExhausted.erase((uint32_t)searchID);
#ifdef CLIENT_GUI
	// Remote multi-search: this stops *and* frees that specific search on the daemon, leaving
	// other tabs' searches running. On a legacy daemon this degrades to a parameterless stop of
	// the single search.
	if (stopOnDaemon) {
		theApp->searchlist->StopSearchById(searchID, true);
	}
#else
	(void)stopOnDaemon;
#endif
	// RemoveResults stops this exact search in the monolithic core. The tab's
	// position says nothing about which search currently owns the eD2k slot.
	theApp->searchlist->RemoveResults(searchID);
}

void CSearchDlg::ReuseTab(CSearchListCtrl &page, const wxString &label, wxUIntPtr searchID, SearchType type)
{
	const wxUIntPtr oldID = page.GetSearchId();
	const int index = m_notebook->FindPage(&page);
	// The list shows one search id, so the old results leave the view with the old id.
	page.ShowResults(searchID);
	m_notebook->SetPageText(index, label);
	m_notebook->SetPageImage(index, SearchModeImage(type));
	m_notebook->SetSelection(index);
	RefreshRatingFilter();
	FindWindow(IDC_SEARCHMORE)->Enable(MoreAllowed((uint32_t)searchID));
	// No tab holds oldID now, so a Search_Removed for it closes nothing.
	ReleaseSearch(oldID, true);
}

void CSearchDlg::CloseSearchTab(wxUIntPtr searchID)
{
	if (m_inSearchClosing) {
		// Already closing a tab: this is the monolithic close path calling back into us
		// (OnSearchClosing -> CSearchList::RemoveResults -> MuleNotify::Search_Removed -> here)
		// for the tab it is itself in the middle of removing. That path does the whole job
		// already.
		return;
	}
	CSearchListCtrl *ctrl = GetSearchList(searchID);
	if (!ctrl) {
		return; // no tab open for this id -- nothing to do
	}
	int nPages = (int)m_notebook->GetPageCount();
	for (int i = 0; i < nPages; i++) {
		if (m_notebook->GetPage(i) != ctrl) {
			continue;
		}
		// DeletePage fires PAGE_CLOSING synchronously, which re-enters OnSearchClosing on this
		// same call stack and does all the cleanup -- ShowResults(0), the progress erase,
		// RemoveResults, last-tab button disabling -- itself. Setting this first tells it to skip
		// only the StopSearchById call: the core has already discarded this id, so a stop request
		// for it would be a wasted round trip.
		m_expiringSearchID = searchID;
		m_notebook->DeletePage(i);
		break;
	}
}

void CSearchDlg::OnSearchPageChanged(wxBookCtrlEvent &WXUNUSED(evt))
{
	// Whether Download is available follows the newly-visible list's selection.
	UpdateDownloadButtonState();
	RefreshRatingFilter();
	RefreshVisibleTabProgress();
}

void CSearchDlg::OnBnClickedStart(wxCommandEvent &WXUNUSED(evt))
{
	StartSearchFromForm(nullptr);
}

void CSearchDlg::StartSearchFromForm(CSearchListCtrl *reuse)
{
	if (!thePrefs::GetNetworkED2K() && !thePrefs::GetNetworkKademlia()) {
		theApp->ShowAlert(_("It's impossible to search when both eD2k and Kademlia are disabled."),
			_("Search error"),
			wxOK | wxCENTRE | wxICON_ERROR);
		return;
	}

	// Debounce accidental double-clicks, but keep it short so multi-search
	// users can fire several searches (e.g. global + Kad) back-to-back.
	uint64 now = GetTickCount64();
	if ((now - m_last_search_time) > 500) {
		m_last_search_time = now;
		const auto params = ReadSearchParams(false);
		if (params.searchString.IsEmpty()) {
			ReadSearchParams(true);
			return;
		}
		if (TryReuseSearch(params))
			return;

		// Starting a second ed2k search finalises the one in flight (see HasRunningEd2kSearch for
		// why the protocol forces that), and until now it happened silently: the first tab's
		// progress bar simply cleared, which reads exactly like a search that finished normally.
		// Ask first, so stopping it is the user's decision. Only ed2k-over-ed2k: starting a Kad
		// search alongside a running ed2k one is fine, and so is the reverse.
		const int newType = GetSelectedSearchTypeCanonical();
		if ((newType == LocalSearch || newType == GlobalSearch || newType == AllSearch) &&
			HasRunningEd2kSearch()) {
			const int answer = theApp->ShowAlert(
				_("An eD2k search is still running. Starting a new one will stop it, "
				  "because the eD2k protocol allows only one search at a time.\n\n"
				  "Results already found are kept; only new ones stop arriving.\n\n"
				  "Start the new search anyway?"),
				_("Search in progress"),
				wxYES_NO | wxCENTRE | wxICON_QUESTION,
				this);
			if (answer != wxYES) {
				return;
			}
		}

		StartNewSearch(reuse);
	}
}

uint32 CSearchDlg::GetTabSearchStatus(const CSearchListCtrl &page) const
{
	const wxUIntPtr id = page.GetSearchId();
#ifdef CLIENT_GUI
	// An optimistic tab with no reply yet is pending; a restored tab has no running request.
	const auto progress = m_searchProgress.find(id);
	if (progress != m_searchProgress.end())
		return progress->second;
	return page.GetSearchRequest() ? 0 : 0xffff;
#else
	return theApp->searchlist->GetSearchLifecycleStateById(id) == CSearchList::SEARCH_LIFECYCLE_RUNNING
		       ? theApp->searchlist->GetSearchBarStatusById(id)
		       : 0xffff;
#endif
}

bool CSearchDlg::TryReuseSearch(const CSearchList::CSearchParams &params)
{
	const CSearchRequest request(GetSelectedSearchTypeCanonical(), params);
	std::vector<CSearchReuseCandidate> pages;
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		const auto *page = dynamic_cast<const CSearchListCtrl *>(m_notebook->GetPage(i));
		CSearchReuseCandidate candidate;
		if (page) {
			candidate.request = page->GetSearchRequest();
			candidate.progress = GetTabSearchStatus(*page);
		}
		pages.push_back(candidate);
	}
	const size_t index = FindReusableSearch(pages, request);
	if (index == pages.size()) {
		return false;
	}
	m_notebook->SetSelection(index);
	return true;
}

void CSearchDlg::ClearSearchRequest(wxUIntPtr searchID)
{
	if (auto *page = GetSearchList(searchID)) {
		page->ClearSearchRequest();
	}
}

void CSearchDlg::ClearSearchRequests()
{
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		auto *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));
		if (page) {
			page->ClearSearchRequest();
		}
	}
}

void CSearchDlg::OnFieldChanged(wxEvent &WXUNUSED(evt))
{
	bool enable = m_metadataFields->HasValues();

	// These are the IDs of the search-fields
	int textfields[] = { IDC_SEARCHNAME, IDC_EDITSEARCHEXTENSION };

	for (int textfield : textfields) {
		enable |= !CastChild(textfield, wxTextEntry)->GetValue().IsEmpty();
	}

	// Check if either of the dropdowns have been changed
	enable |= (CastChild(IDC_SEARCHMINSIZE, wxChoice)->GetSelection() != 2);
	enable |= (CastChild(IDC_SEARCHMAXSIZE, wxChoice)->GetSelection() != 2);
	enable |= (CastChild(IDC_TypeSearch, wxChoice)->GetSelection() > 0);
	// ID_AUTOCATASSIGN is deliberately absent: it picks where a download goes, not what is
	// searched for, so choosing one is no reason to offer to reset the search fields (issue
	// #979).

	// These fields accept unsigned values beyond a native spin control's int range.
	const int numberfields[] = { IDC_SPINSEARCHMIN, IDC_SPINSEARCHMAX, IDC_SPINSEARCHAVAILABILITY };
	for (int field : numberfields) {
		const wxString text = CastChild(field, wxTextCtrl)->GetValue();
		enable |= !text.empty() && text != "0";
	}

	// Enable the "Reset" button if any fields contain text
	FindWindow(IDC_SEARCH_RESET)->Enable(enable);

	UpdateStartButtonState();
}

void CSearchDlg::UpdateStartButtonState()
{
	FindWindow(IDC_STARTS)->Enable(!CastChild(IDC_SEARCHNAME, wxTextEntry)->GetValue().IsEmpty());
}

void CSearchDlg::OnFilteringChange(wxCommandEvent &WXUNUSED(evt))
{
	ApplyFilter();
}

void CSearchDlg::OnFilterTextChanged(wxCommandEvent &evt)
{
	evt.Skip();
	// Restarted on every keystroke, so only the pause at the end fires it.
	m_filterTimer.Start(kFilterDebounceMs, wxTIMER_ONE_SHOT);
}

void CSearchDlg::OnFilterDebounceTimer(wxTimerEvent &WXUNUSED(evt))
{
	ApplyFilter();
}

void CSearchDlg::OnFilterReset(wxCommandEvent &WXUNUSED(evt))
{
	// Back to the state a fresh session starts in: empty expression, both toggles off (issue
	// #698). "Reset Fields" covers the search parameters only, so before this there was no way
	// to undo a filter except editing each control by hand.
	CastChild(ID_FILTER_TEXT, wxTextCtrl)->Clear();
	CastChild(ID_FILTER_INVERT, wxCheckBox)->SetValue(false);
	CastChild(ID_FILTER_KNOWN, wxCheckBox)->SetValue(false);

	// SetValue()/Clear() do not emit the change events the filter normally reacts to, so push
	// the cleared state out explicitly -- otherwise the controls would read as reset while the
	// pages stayed filtered.
	ApplyFilter();
}

void CSearchDlg::ApplyFilter()
{
	// Whether we got here from the timer, Enter, the button or a reset, any
	// pending debounced run is now redundant.
	m_filterTimer.Stop();

	wxString filter = CastChild(ID_FILTER_TEXT, wxTextCtrl)->GetValue();
	bool invert = CastChild(ID_FILTER_INVERT, wxCheckBox)->GetValue();
	bool known = CastChild(ID_FILTER_KNOWN, wxCheckBox)->GetValue();

	// Check that the expression compiles before we try to assign it
	// Otherwise we will get an error-dialog for each result-list.
	if (wxRegEx(filter, wxRE_DEFAULT | wxRE_ICASE).IsValid()) {
		int nPages = m_notebook->GetPageCount();
		for (int i = 0; i < nPages; i++) {
			CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));

			page->SetFilter(filter, invert, known);

			UpdateHitCount(page);
		}
	}
}

bool CSearchDlg::CheckTabNameExists(const wxString &searchString)
{
	int nPages = m_notebook->GetPageCount();
	for (int i = 0; i < nPages; i++) {
		// The BeforeLast(' ') is to strip the hit-count from the name
		if (m_notebook->GetPageText(i).BeforeLast(' ') == searchString) {
			return true;
		}
	}

	return false;
}

void CSearchDlg::CreateNewTab(const wxString &searchString, wxUIntPtr nSearchID, bool select, SearchType type)
{
	CSearchListCtrl *list = new CSearchListCtrl(m_notebook, ID_SEARCHLISTCTRL);
	if (type != BrowseSearch) {
		list->SetName(SearchModeLabel(type));
	}
	m_notebook->AddPage(list, searchString, select, SearchModeImage(type));
	if (type != BrowseSearch) {
		m_notebook->SetPageToolTip(
			m_notebook->GetPageCount() - 1, SearchModeLabel(type) + ": " + SearchModeHelp(type));
	}

	// Ensure that new results are filtered
	bool enable = CastChild(IDC_FILTERCHECK, wxCheckBox)->GetValue();
	wxString filter = CastChild(ID_FILTER_TEXT, wxTextCtrl)->GetValue();
	bool invert = CastChild(ID_FILTER_INVERT, wxCheckBox)->GetValue();
	bool known = CastChild(ID_FILTER_KNOWN, wxCheckBox)->GetValue();

	list->SetFilter(filter, invert, known);
	list->EnableFiltering(enable);
	list->ShowResults(nSearchID);
	RefreshRatingFilter();

	Layout();
	FindWindow(IDC_CLEAR_RESULTS)->Enable(true);

	// "More" tracks the *visible* tab. Only touch it when this tab actually became the visible
	// one: an unselected tab (a discovered search) must leave the button reflecting whatever the
	// user is still looking at.
	if (select) {
		// AddPage above made the new tab the selected one; defer to IsKadSearch on its searchID
		// so a freshly-created ED2K tab leaves the button disabled.
		FindWindow(IDC_SEARCHMORE)->Enable(MoreAllowed((uint32_t)nSearchID));
	}
}

uint32 CSearchDlg::s_optimisticIdCounter = 0;

// Single source of the remote-GUI OPTIMISTIC placeholder tab id, used by both a new search
// (StartNewSearch) and a browse. A placeholder tab is created the instant the user acts,
// then rekeyed to the daemon's real search id when the START reply arrives.
//
// The daemon allocates ed2k ids from the low quarter [1, 0x3fffffff] and Kad ids from the
// top half (>= 0x80000000), so a plain low placeholder could numerically equal an earlier
// tab's daemon id once the counters drift apart -- RekeySearch would then match the WRONG
// tab and corrupt the tab map. Reserving bit 30 puts every placeholder in [0x40000000,
// 0x7fffffff], a range no daemon allocator ever produces, while staying bottom-half and
// clear of Kad.
wxUIntPtr CSearchDlg::AllocateOptimisticId()
{
	s_optimisticIdCounter = (s_optimisticIdCounter + 1) & 0x7fffffff;
	return 0x40000000u | (s_optimisticIdCounter & 0x3fffffffu);
}

CSearchListCtrl *CSearchDlg::GetBrowseList(uint32 ecid, int *outPage)
{
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));
		if (page && page->GetBrowseEcid() == ecid) {
			if (outPage) {
				*outPage = static_cast<int>(i);
			}
			return page;
		}
	}
	return nullptr;
}

bool CSearchDlg::ActivateBrowseTabIfOpen(uint32 peerEcid)
{
	// ecid 0 is "no live client" (e.g. an unlinked friend): nothing to match.
	if (peerEcid == 0) {
		return false;
	}
	int page = -1;
	if (GetBrowseList(peerEcid, &page) && page >= 0) {
		m_notebook->SetSelection(static_cast<size_t>(page));
		// The request came from another panel (Friends / Transfers); bring the
		// Search panel forward so the already-open tab is actually revealed.
		if (theApp->amuledlg) {
			theApp->amuledlg->ShowSearchWindow();
		}
		return true;
	}
	return false;
}

void CSearchDlg::EnsureBrowseTab(uint32 peerEcid, const wxString &userName, wxUIntPtr searchID, bool reveal)
{
	// A re-browse of the same peer refreshes the existing tab: rekey its result-routing ID to
	// the new one (the daemon may allocate a fresh ID) and mark it browsing again, rather than
	// opening a duplicate.
	if (CSearchListCtrl *page = GetBrowseList(peerEcid)) {
		page->SetSearchId(searchID);
		page->SetBrowseName(userName);
		page->SetBrowseStatus(BROWSE_IN_PROGRESS);
		UpdateHitCount(page);
		return;
	}

	CreateNewTab(userName, searchID, reveal, BrowseSearch);
	if (CSearchListCtrl *page = GetSearchList(searchID)) {
		page->SetBrowseEcid(peerEcid);
		RefreshRatingFilter();
		page->SetBrowseName(userName);
		page->SetBrowseStatus(BROWSE_IN_PROGRESS);
		UpdateHitCount(page);
	}
	// A freshly-started browse comes from another panel (Friends / Transfers), so bring the
	// Search panel forward to reveal the new tab -- including the toolbar button state, not
	// just the panel content. Only on tab creation, never on a refresh or a streaming result,
	// which would yank the panel out from under the user.
	if (reveal && theApp->amuledlg) {
		theApp->amuledlg->ShowSearchWindow();
	}
}

void CSearchDlg::SetBrowseStatus(wxUIntPtr searchID, uint32 status)
{
	CSearchListCtrl *page = GetSearchList(searchID);
	if (page && page->IsBrowse()) {
		page->SetBrowseStatus(status);
		UpdateHitCount(page);
	}
}

void CSearchDlg::OnBnClickedStop(wxCommandEvent &WXUNUSED(evt))
{
	// Stop only the selected tab's search. The parameterless StopSearch() acts on the scalar
	// most-recently-started search (m_currentSearch), so with several searches open it would
	// stop the wrong tab whenever the visible one is not the newest. Address the daemon/core by
	// the visible tab's own id.
	wxUIntPtr sid = GetVisibleSearchId();
	if (sid) {
		// Remote progress may still say "running" until the STOP is processed.
		// Clear the request permanently so even a delayed progress reply cannot
		// make this stopped tab absorb the user's next identical search.
		if (CSearchListCtrl *page = GetSearchList(sid)) {
			page->ClearSearchRequest();
		}
		theApp->searchlist->StopSearchById(sid);
	} else {
		ClearSearchRequests();
		theApp->searchlist->StopSearch();
	}
	ResetControls();
}

void CSearchDlg::MarkMoreExhausted(uint32_t searchID)
{
	m_moreExhausted.insert(searchID);
	// Only touch the button when the exhausted search is the one on screen -- the verdict
	// arrives asynchronously and the user may have switched tabs meanwhile. Every other path
	// recomputes through MoreAllowed anyway, so a tab switch back to it finds the button
	// correctly disabled.
	const int sel = m_notebook->GetSelection();
	if (sel == -1) {
		return;
	}
	CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(sel));
	if (page && (uint32_t)page->GetSearchId() == searchID) {
		FindWindow(IDC_SEARCHMORE)->Enable(false);
	}
}

bool CSearchDlg::MoreAllowed(uint32_t searchID) const
{
	return searchID && theApp->searchlist->HasKadComponent(searchID) &&
	       m_moreExhausted.find(searchID) == m_moreExhausted.end();
}

void CSearchDlg::OnBnClickedSearchMore(wxCommandEvent &WXUNUSED(evt))
{
	// "More" button: ask the currently-selected Kad search for more results. Uses
	// CSearch::RequestMoreResults(), which dispatches the existing KADEMLIA_FIND_VALUE_MORE
	// wide-reask variant, to widen the search frontier -- peers we already queried return up to
	// 11 closer contacts instead of 2, and the existing ProcessResponse cascade then queries the
	// new neighbours with FIND_VALUE. Bounded per-search by KADEMLIA_FIND_VALUE_MORE_REASKS (4)
	// inside CSearch.
	//
	// For ED2K Local / Global searches there is currently no equivalent -- the "More" button
	// silently no-ops on non-Kad tabs. This mirrors the prior behaviour of the (never-wired)
	// ED2K-only stub.
	int sel = m_notebook->GetSelection();
	if (sel == -1) {
		return;
	}
	CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(sel));
	if (!page) {
		return;
	}
	const uint32_t searchID = (uint32_t)page->GetSearchId();
	// RequestMoreResults logs what actually happened (single source of truth) -- and on amuleGUI
	// that log is the daemon's, forwarded over EC. What it RETURNS is the other question:
	// whether a later press could still widen this search. False is terminal (the search is in
	// its final seconds, or its reask budget is spent), so the button goes away for this search
	// only.
	if (!theApp->searchlist->RequestMoreResults(searchID)) {
		m_moreExhausted.insert(searchID);
		FindWindow(IDC_SEARCHMORE)->Enable(false);
	}
}

void CSearchDlg::ResetControls()
{
	m_progressbar->SetValue(0);

	FindWindow(IDC_CANCELS)->Disable();
	UpdateStartButtonState();
}

void CSearchDlg::LocalSearchEnd()
{
	ResetControls();
}

void CSearchDlg::KadSearchEnd(uint32 id)
{
	int nPages = m_notebook->GetPageCount();
	for (int i = 0; i < nPages; ++i) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(i));
		if (page->GetSearchId() == id || id == 0) {
			// For AllSearch the Kad component may finish while eD2k is still
			// running; only clear the running flag once the whole search is done.
#ifdef CLIENT_GUI
			const auto progress = m_searchProgress.find(page->GetSearchId());
			const bool finished = progress != m_searchProgress.end() &&
					      !IsRunningSearchStatus(progress->second);
#else
			const bool finished =
				theApp->searchlist->GetSearchLifecycleStateById(page->GetSearchId()) ==
				CSearchList::SEARCH_LIFECYCLE_FINISHED;
#endif
			if (finished) {
				page->SetSearchRunning(false);
				// Only the ed2k path calls ResetControls. Kad, and every search on amuleGUI,
				// ends here.
				UpdateStartButtonState();
			}
			UpdateHitCount(page);
		}
	}

	// If the search that just ended is the one currently shown, the
	// "More" button now has no candidate to widen -- disable it.
	int sel = m_notebook->GetSelection();
	if (sel != -1) {
		CSearchListCtrl *page = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(sel));
		if (page) {
			FindWindow(IDC_SEARCHMORE)->Enable(MoreAllowed((uint32_t)page->GetSearchId()));
		}
	}
}

void CSearchDlg::OnBnClickedDownload(wxCommandEvent &WXUNUSED(evt))
{
	int sel = m_notebook->GetSelection();
	if (sel != -1) {
		CSearchListCtrl *list = dynamic_cast<CSearchListCtrl *>(m_notebook->GetPage(sel));

		// Download with items added to category specified in the drop-down menu
		list->DownloadFiles(-1, list->GetSelectedFiles());
	}
}

void CSearchDlg::OnBnClickedClear(wxCommandEvent &WXUNUSED(ev))
{
	OnBnClickedStop(nullEvent);

	m_notebook->DeleteAllPages();

	FindWindow(IDC_CLEAR_RESULTS)->Enable(false);
	FindWindow(IDC_SDOWNLOAD)->Enable(false);
	FindWindow(IDC_SEARCHMORE)->Enable(false);
}

CSearchList::CSearchParams CSearchDlg::ReadSearchParams(bool showWarning)
{
	CSearchList::CSearchParams params;

	params.searchString = CastChild(IDC_SEARCHNAME, wxTextEntry)->GetValue();
	params.searchString.Trim(true);
	params.searchString.Trim(false);

	if (params.searchString.IsEmpty()) {
		return params;
	}

	if (CastChild(IDC_EXTENDEDSEARCHCHECK, wxCheckBox)->GetValue()) {
		m_metadataFields->Read(params);

		params.extension = CastChild(IDC_EDITSEARCHEXTENSION, wxTextCtrl)->GetValue();

		uint64_t availability = 0;
		if (!ParseSearchFormSize(CastChild(IDC_SPINSEARCHMIN, wxTextCtrl)->GetValue(),
			    CastChild(IDC_SEARCHMINSIZE, wxChoice)->GetSelection(),
			    params.minSize) ||
			!ParseSearchFormSize(CastChild(IDC_SPINSEARCHMAX, wxTextCtrl)->GetValue(),
				CastChild(IDC_SEARCHMAXSIZE, wxChoice)->GetSelection(),
				params.maxSize) ||
			!ParseSearchFormNumber(CastChild(IDC_SPINSEARCHAVAILABILITY, wxTextCtrl)->GetValue(),
				std::numeric_limits<uint32_t>::max(),
				availability)) {
			if (showWarning)
				theApp->ShowAlert(
					_("Enter whole, non-negative sizes and availability within the "
					  "supported range."),
					_("Search warning"),
					wxOK | wxCENTRE | wxICON_INFORMATION,
					this);
			return CSearchList::CSearchParams();
		}
		params.availability = static_cast<uint32_t>(availability);

		if ((params.maxSize < params.minSize) && (params.maxSize)) {
			if (showWarning) {
				theApp->ShowAlert(
					_("Min size must be smaller than max size. Max size ignored."),
					_("Search warning"),
					wxOK | wxCENTRE | wxICON_INFORMATION,
					this);
			}

			params.maxSize = 0;
		}

		const int fileType = CastChild(IDC_TypeSearch, wxChoice)->GetSelection();
		const auto &types = SearchFormFileTypes();
		if (fileType >= 0 && static_cast<size_t>(fileType) < types.size())
			params.typeText = types[fileType];
	}

	return params;
}

void CSearchDlg::StartNewSearch(CSearchListCtrl *reuse)
{
	auto params = ReadSearchParams(true);
	if (params.searchString.IsEmpty()) {
		return;
	}
	RecordSearchHistory(params.searchString);

	const int selection = GetSelectedSearchTypeCanonical();
	if (selection == wxNOT_FOUND) {
		return;
	}
	const SearchType search_type = static_cast<SearchType>(selection);

	const CSearchRequest request(search_type, params);
	FindWindow(IDC_STARTS)->Disable();
	FindWindow(IDC_SDOWNLOAD)->Disable();
	FindWindow(IDC_CANCELS)->Enable();

#ifdef CLIENT_GUI
	// Remote GUI: real_id is an OPTIMISTIC placeholder tab id. The tab is created immediately
	// (for instant feedback) and rekeyed to the daemon's real search id when the START reply
	// arrives (RemapSearch). AllocateOptimisticId is the single source of both the value and its
	// collision-free range -- shared with browse tabs so search + browse placeholders draw from
	// one counter and never collide with each other or with a daemon id before the rekey. See
	// its definition for why the range (bit 30) matters.
	uint32 real_id = static_cast<uint32>(AllocateOptimisticId());
#else
	// Monolithic: the id is used directly (no remap). Use the single core-search ID counter in
	// CSearchList::AllocateEd2kId, shared with the EC daemon path (s_ecSearches), so every ed2k
	// search -- started locally or by an EC client (amulegui, amulecmd, amuleapi) -- draws from
	// one counter in the range [1, 0x3fffffff]. This range is provably disjoint from Kad's
	// top-half IDs (>= 0x80000000) and from the remote GUI's optimistic placeholder tab IDs
	// (0x40000000-0x7fffffff, see AllocateOptimisticId). Before this fix the monolithic path
	// reused AllocateOptimisticId, whose bit-30 reservation collides with every amulegui
	// placeholder -- the two started at the same counter value and the GUI's tab-rekey would
	// remap results to the wrong tab (amule-org/amule#703 review by got3nks).
	uint32 real_id = theApp->searchlist->AllocateEd2kId();
#endif
	wxString error;
	{
		// StartNewSearch fires MuleNotify::Search_Added before returning; the tab for this search
		// is created just below, selected. Suppress the notification-driven one for the duration
		// (see m_startingLocalSearch).
		CScopedFlag localStartGuard(m_startingLocalSearch);
		error = theApp->searchlist->StartNewSearch(&real_id, search_type, params);
	}
	if (!error.IsEmpty()) {
		// Search failed / Remote in progress. Shared with amuleGUI's EC_OP_FAILED path so both
		// builds report a rejected start the same way. The remote GUI can also reject an
		// unsupported search kind locally before sending it to an older daemon.
		OnStartRejected(real_id, error);
	} else {
		const wxString label = ((search_type == KadSearch || search_type == AllSearch) ? "!" : "") +
				       params.searchString + " (0)";
		if (reuse && m_notebook->FindPage(reuse) != wxNOT_FOUND) {
			ReuseTab(*reuse, label, real_id, search_type);
		} else {
			CreateNewTab(label, real_id, true, search_type);
		}
		if (CSearchListCtrl *page = GetSearchList(real_id)) {
			page->SetSearchRequest(request);
			page->SetSearchTabLabel(params.searchString);
			page->SetSearchRunning(search_type == KadSearch || search_type == AllSearch);
		}
	}
}

void CSearchDlg::UpdateHitCount(CSearchListCtrl *page)
{
	for (uint32 i = 0; i < (uint32)m_notebook->GetPageCount(); ++i) {
		if (m_notebook->GetPage(i) == page) {
			size_t shown = page->GetItemCount();
			size_t hidden = page->GetHiddenItemCount();

			// A "View Files" tab composes its label from the stored peer name + lifecycle marker
			// (kept on the control), so the base name survives re-labelling and never gets
			// mangled by the BeforeLast(' ') strip used for ordinary search tabs.
			if (page->IsBrowse()) {
				wxString count = hidden ? (CFormat(wxT("%u/%u")) % shown % (shown + hidden))
								  .GetString()
							: (CFormat(wxT("%u")) % shown).GetString();
				wxString label;
				switch (page->GetBrowseStatus()) {
				case BROWSE_FAILED:
					// Peer denied, went offline, or dropped mid-list. Reuse the
					// existing "Failed" catalog string (no new translatable string).
					label = CFormat(wxT("%s (%s)")) % page->GetBrowseName() % _("Failed");
					break;
				case BROWSE_FINISHED:
					label = CFormat(wxT("%s (%s)")) % page->GetBrowseName() % count;
					break;
				default: // BROWSE_IN_PROGRESS: trailing dots = still arriving.
					label = CFormat(wxT("%s (%s...)")) % page->GetBrowseName() % count;
					break;
				}
				m_notebook->SetPageText(i, label);
				break;
			}

			wxString searchtxt = page->GetSearchTabLabel();
			if (searchtxt.IsEmpty()) {
				searchtxt = m_notebook->GetPageText(i).BeforeLast(' ');
			} else if (page->IsSearchRunning()) {
				searchtxt = wxT("!") + searchtxt;
			}
			if (!searchtxt.IsEmpty()) {
				if (hidden) {
					searchtxt += CFormat(" (%u/%u)") % shown % (shown + hidden);
				} else {
					searchtxt += CFormat(" (%u)") % shown;
				}

				m_notebook->SetPageText(i, searchtxt);
			}

			break;
		}
	}
}

void CSearchDlg::OnBnClickedReset(wxCommandEvent &WXUNUSED(evt))
{
	// SetValue(""), not Clear(). Casting to wxTextEntry does NOT get you wxTextEntry::Clear()
	// here: that method is virtual and wxComboBoxBase overrides it as { wxItemContainer::Clear();
	// wxTextEntry::Clear(); }, so the call dispatches to the override and wipes the dropdown's
	// item list -- the whole search history -- along with the typed value. That is what issue
	// #697 reported. SetValue() only touches the text.
	CastChild(IDC_SEARCHNAME, wxTextEntry)->SetValue(wxEmptyString);
	CastChild(IDC_EDITSEARCHEXTENSION, wxTextCtrl)->Clear();
	m_metadataFields->Reset();
	CastChild(IDC_SPINSEARCHMIN, wxTextCtrl)->ChangeValue("0");
	CastChild(IDC_SEARCHMINSIZE, wxChoice)->SetSelection(2);
	CastChild(IDC_SPINSEARCHMAX, wxTextCtrl)->ChangeValue("0");
	CastChild(IDC_SEARCHMAXSIZE, wxChoice)->SetSelection(2);
	CastChild(IDC_SPINSEARCHAVAILABILITY, wxTextCtrl)->ChangeValue("0");
	CastChild(IDC_TypeSearch, wxChoice)->SetSelection(0);
	// The download category is not reset here. "Reset Fields" is the counterpart of "Reset
	// Filters" and clears search parameters; quietly redirecting the next download somewhere
	// else is not part of that (issue #979).

	FindWindow(IDC_SEARCH_RESET)->Enable(false);
}

void CSearchDlg::UpdateCatChoice()
{
	wxChoice *c_cat = CastChild(ID_AUTOCATASSIGN, wxChoice);

	// Remember the chosen destination by name, not by index: this runs on every category add,
	// rename and delete, and a delete shifts every index after it. The old code unconditionally
	// selected Main afterwards, so touching any category silently redirected the next download
	// -- invisible while the control lived in the hidden extended-parameters row, but not now
	// that it sits beside the Download button (issue #979).
	const wxString previous =
		c_cat->GetSelection() == wxNOT_FOUND ? wxString() : c_cat->GetStringSelection();

	c_cat->Clear();

	c_cat->Append(_("Main"));

	for (unsigned i = 1; i < theApp->glob_prefs->GetCatCount(); i++) {
		c_cat->Append(theApp->glob_prefs->GetCategory(i)->title);
	}

	// Falls back to Main when the chosen category was the one just removed or
	// renamed, which is the only case where the selection cannot be honoured.
	if (previous.IsEmpty() || !c_cat->SetStringSelection(previous)) {
		c_cat->SetSelection(0);
	}

	// With only Main configured there is nothing to choose, so the selector is noise. Same gate
	// the context menu applies to its own category submenu (SearchListCtrl.cpp), and it lifts as
	// soon as a second category exists -- this runs on every category change, so no restart is
	// needed. The label greys out with it, or it reads as live beside a dead dropdown.
	const bool haveChoice = theApp->glob_prefs->GetCatCount() > 1;
	c_cat->Enable(haveChoice);
	FindWindow(ID_AUTOCATASSIGN_LABEL)->Enable(haveChoice);
}

void CSearchDlg::UpdateProgress(uint32 new_value)
{
	m_progressbar->SetValue(new_value);
}
// File_checked_for_headers
