//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Original author: Emilio Sandoz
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

#include "PrefsUnifiedDlg.h"
#include "DialogLayout.h"
#include "BandwidthLimitSlider.h"
#include "BandwidthRateConversion.h"
#include "BandwidthRateInput.h"
#include "PrefsPageRows.h"
#include "PrefsSearch.h"
#include "ModalEventPump.h" // Needed for CModalEventPump

#include <common/Constants.h>
#include <common/Macros.h> // Needed for itemsof()

#include <algorithm> // std::max, std::sort

#include <wx/artprov.h> // wxArtProvider::GetBitmapBundle for the page icons
#include <wx/bmpbndl.h> // wxBitmapBundle for DPI-aware page icons
#include <wx/config.h>
#include <wx/colordlg.h>
#include <wx/combobox.h> // network-interface drop-down (bind-to-interface)
#include <wx/dirdlg.h>   // Browse button on the path-mapping editor (remote GUI)
#include <wx/listctrl.h> // shared-folders editor (remote GUI)
#include <set>           // set-compare of shared roots (session refresh)
#include <wx/progdlg.h>
#include <wx/scrolwin.h>               // independently scrollable preference pages
#include <wx/srchctrl.h>               // the sidebar's search box
#include <wx/wupdlock.h>               // wxWindowUpdateLocker (search highlights)
#include "SharedFilesReloadProgress.h" // ReloadSharedFilesWithProgress

#include <memory>  // std::unique_ptr (progress dialog lifetime)
#include <utility> // std::pair (link-handler rows)
#include <wx/stdpaths.h>
#ifdef __WXGTK__
#include <wx/taskbar.h> // wxTaskBarIcon::IsAvailable (legacy tray availability)
#endif
#include <wx/utils.h> // wxGetUserHome

// Network-interface enumeration for the "Bind to interface" and "Bind to IP"
// drop-downs.
#include <vector>
#include "NetworkInterfaces.h"

#include "AmuleApiCredentials.h"
#include "amule.h" // Needed for theApp
#include "amuleDlg.h"
#include "AutostartManager.h"       // Autostart-on-login toggle backend
#include "ProtocolHandlerManager.h" // ed2k:// + magnet: scheme-handler toggle backend
#ifdef GEOIP_GUI
#include "IP2Country.h"  // CIP2Country::Update / GetDatabasePath
#include <wx/filename.h> // wxFileName for status-line size lookup
#endif
#include "CamuleArtProvider.h" // CamuleArtProvider::MakeId for the page-icon bundles
#include "PrefsSidebar.h"      // The page list (m_PrefsIcons)

#include "MuleColour.h"
#include "EditServerListDlg.h"
#include "SearchDlg.h"      // Needed for CSearchDlg::ApplySearchHistoryPref
#include "SharedFileList.h" // Needed for CSharedFileList
#include "StatisticsDlg.h"  // Needed for graph parameters, colors
#include "IPFilter.h"       // Needed for CIPFilter
#include "ClientList.h"
#include "DirectoryTreeCtrl.h" // Needed for CDirectoryTreeCtrl
#include "Preferences.h"
#ifdef ENABLE_IPV6
#include "AddressFamilyPolicy.h" // Needed for IsIPv6BindAddress
#endif
#include "FilterSelectionSummary.h"
#include "SharedDirsApplyTask.h" // Recursive-share expansion worker
#include "SensitiveShareSelection.h"
#include "muuli_wdr.h"
#include "Logger.h"
#include <common/Format.h> // Needed for CFormat
#include "TransferWnd.h"   // Needed for CTransferWnd::UpdateCatTabTitles()
#include "KadDlg.h"        // Needed for CKadDlg
#include "OScopeCtrl.h"    // Needed for OScopeCtrl
#include "ServerList.h"
#include "Statistics.h"
#include "UserEvents.h"
#include "PlatformSpecific.h"                // Needed for PLATFORMSPECIFIC_CAN_PREVENT_SLEEP_MODE
#include <ec/cpp/ECForwardingCapabilities.h> // Needed for forwarding capability availability
#include <ec/cpp/ECNatTCapabilities.h>       // Needed for NAT-T transport availability
#if defined(ENABLE_IPV6) && !defined(CLIENT_GUI)
#include "AdvertisedIPv6.h" // Needed for AdvertisedIPv6ForPeers
#endif

namespace
{
// Controls can live inside nested panels/static boxes. Refresh their owning page.
void RefreshPreferencesPage(wxWindow *window)
{
	for (; window; window = window->GetParent()) {
		if (auto *page = wxDynamicCast(window, wxScrolledWindow)) {
			page->FitInside();
			return;
		}
	}
}

// A section of a preferences page: a heading, when it has one, over the sizer holding its rows.
// What muuli_wdr.cpp builds as a group box ends up as one of these (see ConvertGroupBoxes()). A
// type of its own so the spacing pass can tell sections from rows.
class PrefsSectionSizer : public wxBoxSizer
{
public:
	PrefsSectionSizer()
	: wxBoxSizer(wxVERTICAL)
	{
	}
};

bool IsSectionSizer(const wxSizer *sizer)
{
	return dynamic_cast<const PrefsSectionSizer *>(sizer) != nullptr;
}

// Whether a vertical sizer item is a section of its own, or a row of sections, rather than a
// single row.
bool IsPageSection(const wxSizerItem *item)
{
	if (!item->IsSizer()) {
		return false;
	}
	if (IsSectionSizer(item->GetSizer())) {
		return true;
	}
	for (const wxSizerItem *child : item->GetSizer()->GetChildren()) {
		if (child->IsSizer() && IsSectionSizer(child->GetSizer())) {
			return true;
		}
	}
	return false;
}

// Turns every group box under @p sizer into a heading over the box's rows. Framed boxes, often
// nested, are what dates a settings page most; a bold heading and some space group the rows as
// clearly, the way current system settings do. The rows keep their indices, now in the section's
// rows sizer.
void ConvertGroupBoxes(wxSizer *sizer)
{
	for (size_t index = 0; index < sizer->GetItemCount(); ++index) {
		wxSizerItem *item = sizer->GetItem(index);
		if (!item->IsSizer()) {
			continue;
		}
		wxSizer *child = item->GetSizer();
		ConvertGroupBoxes(child);
		auto *boxSizer = dynamic_cast<wxStaticBoxSizer *>(child);
		if (!boxSizer) {
			continue;
		}
		// Moving native controls to another parent breaks some of them on Windows (spin controls
		// vanish, sliders lose their background), so the page builders create every control on
		// the page itself, and a box that has controls of its own keeps its frame.
		if (!boxSizer->GetStaticBox()->GetChildren().empty()) {
			wxLogDebug("Preferences: group box \"%s\" has child controls and keeps its frame",
				boxSizer->GetStaticBox()->GetLabelText());
			continue;
		}
		wxStaticBox *box = boxSizer->GetStaticBox();
		wxWindow *parent = box->GetParent();
		auto *section = new PrefsSectionSizer();

		const wxString label = box->GetLabelText().Strip(wxString::both);
		const auto *column = dynamic_cast<wxBoxSizer *>(sizer);
		if (!label.empty() && index > 0 && column && column->GetOrientation() == wxVERTICAL) {
			// A heading sits closer to the rows it names than to those above it.
			section->AddSpacer(parent->FromDIP(8));
		}
		if (!label.empty()) {
			// The heading keeps the box's own id, so code that finds the box to show or hide its
			// section finds the heading instead, whose containing sizer is the whole section.
			auto *heading = new wxStaticText(
				parent, box->GetId() > 0 ? box->GetId() : wxID_ANY, wxEmptyString);
			heading->SetLabelText(label);
			heading->SetFont(heading->GetFont().Bold());
			heading->MoveBeforeInTabOrder(box);
			// A hidden section (an event's commands, until the event is picked) stays hidden.
			heading->Show(box->IsShown());
			section->Add(heading);
		}

		// Some boxes give their first row a left margin that only kept the rows off the frame.
		// Without the frame it moves the section right of the others, so every row loses it.
		const wxSizerItem *first = boxSizer->GetItemCount() ? boxSizer->GetItem(size_t(0)) : nullptr;
		const int inset = (first && (first->GetFlag() & wxLEFT)) ? first->GetBorder() : 0;
		auto *rows = new wxBoxSizer(boxSizer->GetOrientation());
		while (boxSizer->GetItemCount() > 0) {
			const wxSizerItem *row = boxSizer->GetItem(size_t(0));
			const int proportion = row->GetProportion();
			const int flag = row->GetFlag();
			const int border =
				(flag & wxLEFT) ? std::max(0, row->GetBorder() - inset) : row->GetBorder();
			if (row->IsWindow()) {
				wxWindow *window = row->GetWindow();
				boxSizer->Detach(0);
				rows->Add(window, proportion, flag, border);
			} else if (row->IsSizer()) {
				wxSizer *rowSizer = row->GetSizer();
				boxSizer->Detach(0);
				rows->Add(rowSizer, proportion, flag, border);
			} else {
				const wxSize size = row->GetSpacer();
				boxSizer->Detach(0);
				rows->Add(size.GetWidth(), size.GetHeight(), proportion, flag, border);
			}
		}
		section->Add(
			rows, wxSizerFlags(1).Expand().Border(wxTOP, label.empty() ? 0 : parent->FromDIP(4)));

		// Keeps the item's flags, and deletes the box sizer, which takes the empty box with it.
		sizer->Replace(boxSizer, section);
	}
}

// Give a page's rows room to breathe. The page builders in muuli_wdr.cpp stack most rows and
// sections with no space between them, which reads as cramped beside current toolkits. Items with
// a margin of their own keep it; those flush against their neighbours get a small gap, wider
// between sections than between rows. Only vertical box sizers are touched: grids set their own
// gaps, and a horizontal row's spacing is part of its design. Child windows with sizers of their
// own (composite controls, sub-panels) are laid out by their owners and are left alone too.
void SpaceOutPageRows(wxSizer &sizer, const wxWindow *page)
{
	const auto *box = dynamic_cast<wxBoxSizer *>(&sizer);
	const bool vertical = box && box->GetOrientation() == wxVERTICAL;
	for (wxSizerItem *item : sizer.GetChildren()) {
		if (item->IsSizer()) {
			SpaceOutPageRows(*item->GetSizer(), page);
		}
		if (!vertical || item->IsSpacer() || ((item->GetFlag() & wxALL) && item->GetBorder() > 0)) {
			continue;
		}
		item->SetFlag((item->GetFlag() & ~wxALL) | wxTOP | wxBOTTOM);
		item->SetBorder(page->FromDIP(IsPageSection(item) ? 6 : 2));
	}
}

// Calls @p visit for every control under @p parent that is shown there: hidden controls, and
// everything inside a hidden panel, are skipped.
template <typename Visit> void ForEachShownControl(wxWindow *parent, const Visit &visit)
{
	for (wxWindow *child : parent->GetChildren()) {
		if (child->IsShown() && !child->IsTopLevel()) {
			visit(child);
			ForEachShownControl(child, visit);
		}
	}
}

// Lists whose entries are the user's own folders, addresses or interfaces, not setting names.
bool HoldsUserData(const wxWindow *window)
{
	switch (window->GetId()) {
	case IDC_SHAREDDIRS_LIST:
	case IDC_PATHMAP_LIST:
	case IDC_ALLOWED_ROOTS_LIST:
	case IDC_INTERFACE:
	case IDC_EXT_CONN_IP:
	case IDC_EC_INTERFACE:
		return true;
	default:
		return false;
	}
}

// What the search looks at in a control: the label of a label-bearing control, the entries of a
// choice or list, and the tooltip, which often holds the words a user would search for. The text
// of entry fields is the user's own data, not a description of the setting, so it is left out.
wxString SearchableText(wxWindow *window)
{
	wxString text;
	if (wxDynamicCast(window, wxStaticText) || wxDynamicCast(window, wxCheckBox) ||
		wxDynamicCast(window, wxRadioButton) || wxDynamicCast(window, wxButton)) {
		text = static_cast<wxControl *>(window)->GetLabelText();
	}
	if (auto *items = dynamic_cast<wxItemContainerImmutable *>(window); items && !HoldsUserData(window)) {
		for (unsigned i = 0; i < items->GetCount(); ++i) {
			text << '\n' << items->GetString(i);
		}
	} else if (auto *list = wxDynamicCast(window, wxListCtrl); list && !HoldsUserData(window)) {
		for (long i = 0; i < list->GetItemCount(); ++i) {
			text << '\n' << list->GetItemText(i);
		}
	}
	text << '\n' << window->GetToolTipText();
	return text;
}

// Whether a matching control can be shown in bold. Not a button, whose label names an action
// rather than a setting.
bool CanHighlight(wxWindow *window)
{
	return wxDynamicCast(window, wxStaticText) || wxDynamicCast(window, wxCheckBox) ||
	       wxDynamicCast(window, wxRadioButton);
}

// What to show in bold for a match in @p window: the control itself, or for a drop-down, spin or
// field, the label before it in its row. Null when there is neither.
wxWindow *HighlightTarget(wxWindow *window)
{
	if (CanHighlight(window)) {
		return window;
	}
	const wxSizer *row = window->GetContainingSizer();
	if (!row) {
		return nullptr;
	}
	wxWindow *label = nullptr;
	for (const wxSizerItem *item : row->GetChildren()) {
		if (item->GetWindow() == window) {
			return label;
		}
		if (item->IsWindow() && wxDynamicCast(item->GetWindow(), wxStaticText)) {
			label = item->GetWindow();
		}
	}
	return nullptr;
}

// Minimize to Tray needs the tray icon, and on GTK an X11 session: Wayland never reports that
// a window was minimized. SanitiseTrayPreferences() forces the setting off to match.
bool MinToTrayUsable(bool trayIcon)
{
#ifdef __WXGTK__
	return trayIcon && !CamuleAppCommon::IsWaylandSession();
#else
	return trayIcon;
#endif
}

#ifdef CLIENT_GUI
// The open Preferences dialog, or NULL. Lets a GET_SHARED_DIRS reply repaint
// the editor without holding a pointer that could outlive the dialog.
PrefsUnifiedDlg *s_openPrefsDlg = nullptr;
#endif
} // namespace

wxBEGIN_EVENT_TABLE(PrefsUnifiedDlg, wxDialog)
// Events
#define USEREVENTS_EVENT(ID, NAME, VARS) \
	EVT_CHECKBOX(USEREVENTS_FIRST_ID + CUserEvents::ID * USEREVENTS_IDS_PER_EVENT + 1, \
		PrefsUnifiedDlg::OnCheckBoxChange) \
	EVT_CHECKBOX(USEREVENTS_FIRST_ID + CUserEvents::ID * USEREVENTS_IDS_PER_EVENT + 3, \
		PrefsUnifiedDlg::OnCheckBoxChange)
	USEREVENTS_EVENTLIST()
#undef USEREVENTS_EVENT

	// Proxy
	EVT_CHECKBOX(ID_PROXY_ENABLE_PROXY, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(ID_PROXY_ENABLE_PASSWORD, PrefsUnifiedDlg::OnCheckBoxChange)

	// Connection
	EVT_SPINCTRL(IDC_PORT, PrefsUnifiedDlg::OnTCPClientPortChange)

	// The rest. Organize it!
	EVT_CHECKBOX(IDC_EXTRA_UPLOAD_SLOTS, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_UDPENABLE, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_KADPROTOCOL10, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_CHECKDISKSPACE, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_ONLINESIG, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_REMOVEDEAD, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_AUTOSERVER, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_AUTOIPFILTER, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_MSGADVSPAM, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_MSGFILTER, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_MSGFILTER_ALL, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_MSGFILTER_WORD, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_FILTERCOMMENTS, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_MSGFILTER_NONFRIENDS, PrefsUnifiedDlg::OnFilterSummaryChange)
	EVT_CHECKBOX(IDC_MSGFILTER_NONSECURE, PrefsUnifiedDlg::OnFilterSummaryChange)
	EVT_CHECKBOX(IDC_MSGCAPTCHA, PrefsUnifiedDlg::OnFilterSummaryChange)
	EVT_CHECKBOX(IDC_MSGLOG, PrefsUnifiedDlg::OnFilterSummaryChange)
	EVT_TEXT(IDC_MSGWORD, PrefsUnifiedDlg::OnFilterSummaryChange)
	EVT_TEXT(IDC_COMMENTWORD, PrefsUnifiedDlg::OnFilterSummaryChange)
	EVT_CHECKBOX(IDC_STARTNEXTFILE, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_ENDGAME, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_ENABLETRAYICON, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_MACHIDEONCLOSE, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_VERTTOOLBAR, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_SUPPORT_PO, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_ENABLE_PO_OUTGOING, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_ENFORCE_PO_INCOMING, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_SHOWRATEONTITLE, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_NETWORKED2K, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_NETWORKKAD, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_UPNP_ENABLED, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_EXT_CONN_ACCEPT, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_ENABLE_AMULEAPI, PrefsUnifiedDlg::OnCheckBoxChange)
	EVT_CHECKBOX(IDC_AMULEAPI_GUEST_ENABLED, PrefsUnifiedDlg::OnCheckBoxChange)

	// Autostart-on-login: state lives in the OS (registry / plist / .desktop), not
	// aMule.conf, so it gets its own handler that writes immediately on toggle.
	EVT_CHECKBOX(IDC_AUTOSTART_LOGIN, PrefsUnifiedDlg::OnAutostartToggle)

	// ed2k:// and magnet: URL-scheme handler toggles: same live-OS-state model as
	// autostart above, plus an "another app is currently registered, overwrite?" confirm
	// gate before Enable.
	EVT_CHECKBOX(IDC_PROTOCOL_ED2K, PrefsUnifiedDlg::OnProtocolEd2kToggle)
	EVT_CHECKBOX(IDC_PROTOCOL_MAGNET, PrefsUnifiedDlg::OnProtocolMagnetToggle)
	EVT_CHECKBOX(IDC_ASSOC_COLLECTION, PrefsUnifiedDlg::OnAssocCollectionToggle)

	EVT_BUTTON(ID_PREFS_OK_TOP, PrefsUnifiedDlg::OnOk)
	EVT_BUTTON(ID_PREFS_CANCEL_TOP, PrefsUnifiedDlg::OnCancel)

	// Browse buttons
	//	EVT_BUTTON(IDC_SELSKIN,		PrefsUnifiedDlg::OnButtonDir)
	EVT_BUTTON(IDC_BROWSEV, PrefsUnifiedDlg::OnButtonBrowseApplication)
	EVT_BUTTON(IDC_SELTEMPDIR, PrefsUnifiedDlg::OnButtonDir)
	EVT_BUTTON(IDC_SELINCDIR, PrefsUnifiedDlg::OnButtonDir)
	EVT_BUTTON(IDC_SELOSDIR, PrefsUnifiedDlg::OnButtonDir)
#ifdef CLIENT_GUI
	EVT_BUTTON(IDC_SHAREDDIR_ADD, PrefsUnifiedDlg::OnSharedDirAdd)
	EVT_BUTTON(IDC_SHAREDDIR_REMOVE, PrefsUnifiedDlg::OnSharedDirRemove)
	EVT_BUTTON(IDC_PATHMAP_ADD, PrefsUnifiedDlg::OnPathMappingAdd)
	EVT_BUTTON(IDC_PATHMAP_REMOVE, PrefsUnifiedDlg::OnPathMappingRemove)
	EVT_BUTTON(IDC_PATHMAP_BROWSE, PrefsUnifiedDlg::OnPathMappingBrowse)
#else
	// The allowed-remote-roots editor is local config, shown only on monolithic amule (on the
	// remote GUI the same list is read-only, reported by the daemon).
	EVT_BUTTON(IDC_ALLOWED_ROOT_ADD, PrefsUnifiedDlg::OnAllowedRootAdd)
	EVT_BUTTON(IDC_ALLOWED_ROOT_REMOVE, PrefsUnifiedDlg::OnAllowedRootRemove)
	EVT_BUTTON(IDC_ALLOWED_ROOT_BROWSE, PrefsUnifiedDlg::OnAllowedRootBrowse)
#endif
	EVT_BUTTON(IDC_SELBROWSER, PrefsUnifiedDlg::OnButtonBrowseApplication)
	EVT_BUTTON(IDC_TWEAKS_RESET, PrefsUnifiedDlg::OnButtonTweaksReset)
#ifndef CLIENT_GUI
	EVT_BUTTON(IDC_EXCLUDE_SHARE_PREVIEW, PrefsUnifiedDlg::OnButtonExcludePreview)
#endif

	EVT_BUTTON(IDC_EDITADR, PrefsUnifiedDlg::OnButtonEditAddr)
	EVT_BUTTON(IDC_IPFRELOAD, PrefsUnifiedDlg::OnButtonIPFilterReload)
	EVT_BUTTON(IDC_COLOR_BUTTON, PrefsUnifiedDlg::OnButtonColorChange)
	EVT_BUTTON(IDC_IPFILTERUPDATE, PrefsUnifiedDlg::OnButtonIPFilterUpdate)
#ifdef GEOIP_GUI
	EVT_CHOICE(IDC_GEOIP_SOURCE, PrefsUnifiedDlg::OnGeoIPSourceChange)
	EVT_BUTTON(IDC_GEOIP_UPDATE_NOW, PrefsUnifiedDlg::OnGeoIPUpdateNow)
	EVT_CHECKBOX(IDC_SHOW_COUNTRY_FLAGS, PrefsUnifiedDlg::OnGeoIPMasterToggle)
#endif
#ifdef ENABLE_IPV6
	EVT_CHOICE(IDC_ADDRESSFAMILIES, PrefsUnifiedDlg::OnAddressFamiliesChange)
	EVT_TEXT(IDC_ADDRESS, PrefsUnifiedDlg::OnAddressFamiliesChange)
#endif
	EVT_CHOICE(IDC_COLORSELECTOR, PrefsUnifiedDlg::OnColorCategorySelected)
	EVT_CHOICE(ID_LOGLEVEL, PrefsUnifiedDlg::OnLogLevelChange)
#ifdef CLIENT_GUI
	EVT_CHOICE(ID_LOGLEVEL_CORE, PrefsUnifiedDlg::OnLogLevelChange)
#endif
	EVT_LISTBOX(ID_PREFSLISTCTRL, PrefsUnifiedDlg::OnPrefsPageChange)

	EVT_INIT_DIALOG(PrefsUnifiedDlg::OnInitDialog)

	EVT_COMMAND_SCROLL(IDC_SLIDER, PrefsUnifiedDlg::OnScrollBarChange)
	EVT_COMMAND_SCROLL(IDC_SLIDER3, PrefsUnifiedDlg::OnScrollBarChange)
	EVT_COMMAND_SCROLL(IDC_SLIDER4, PrefsUnifiedDlg::OnScrollBarChange)
	EVT_COMMAND_SCROLL(IDC_SLIDER2, PrefsUnifiedDlg::OnScrollBarChange)
	EVT_COMMAND_SCROLL(IDC_FILEBUFFERSIZE, PrefsUnifiedDlg::OnScrollBarChange)
	EVT_COMMAND_SCROLL(IDC_QUEUESIZE, PrefsUnifiedDlg::OnScrollBarChange)
	EVT_COMMAND_SCROLL(IDC_SERVERKEEPALIVE, PrefsUnifiedDlg::OnScrollBarChange)

	EVT_BUTTON(IDC_BANDWIDTH_CALCULATOR, PrefsUnifiedDlg::OnBandwidthCalculator)
	EVT_SPINCTRL(IDC_MAXUP, PrefsUnifiedDlg::OnRateLimitChanged)

	EVT_LIST_ITEM_SELECTED(IDC_EVENTLIST, PrefsUnifiedDlg::OnUserEventSelected)

	EVT_CLOSE(PrefsUnifiedDlg::OnClose)

wxEND_EVENT_TABLE()

/**
 * Creates a command event for the given checkbox.
 *
 * Use it to enforce logical constraints by sending a check-box event for each
 * checkbox when transferring to the UI, and also for checkboxes whose only effect
 * is enabling or disabling other widgets.
 */
// amulegui has no core code, so most categories can never log there. Add one here when a
// reachable GUI call starts using it.
static bool OffersDebugCategory(const CDebugCategory &category)
{
#ifdef CLIENT_GUI
	switch (category.GetType()) {
	case logGeneral:
	case logCFile:
	case logSearch:
	case logEC:
	case logHTTP:
	case logAsio:
	case logGUI:
		return true;
	default:
		return false;
	}
#else
	wxUnusedVar(category);
	return true;
#endif
}

// The offered categories by name, the order the list shows them in and is read back in.
static std::vector<int> OfferedDebugCategories()
{
	std::vector<int> offered;
	for (int i = 0; i < static_cast<int>(theLogger.GetDebugCategoryCount()); ++i) {
		if (OffersDebugCategory(theLogger.GetDebugCategory(i))) {
			offered.push_back(i);
		}
	}
	std::sort(offered.begin(), offered.end(), [](int a, int b) {
		return theLogger.GetDebugCategory(a).GetName().CmpNoCase(
			       theLogger.GetDebugCategory(b).GetName()) < 0;
	});
	return offered;
}

/** Represents one config tab. */
struct PrefsPage
{
	//! The title of the page, used on the listctrl and in the header above the page.
	wxString m_title;
	//! One line under the title saying what the page is for.
	wxString m_description;
	//! Function pointer to the wxDesigner function creating the dialog.
	wxSizer *(*m_function)(wxWindow *, bool, bool);
	//! The index of the image used on the list.
	int m_imageidx;
	//! CamuleArtProvider icon name ("prefs_general"): resolved as "amule:<name>" for an
	//! SVG-backed bundle before falling back to the legacy m_imageidx art.
	const char *m_artName;
};

PrefsPage pages[] = { { wxTRANSLATE("General"),
			      wxTRANSLATE("Your nickname and language, how aMule starts and closes, and the "
					  "programs it opens links and previews with."),
			      PreferencesGeneralTab,
			      13,
			      "prefs_general" },
	{ wxTRANSLATE("Interface"),
		wxTRANSLATE("Appearance, the window title and how the transfer lists are drawn."),
		PreferencesGuiTweaksTab,
		19,
		"prefs_interface" },
	{ wxTRANSLATE("Connection"),
		wxTRANSLATE("Line capacity, bandwidth limits, ports and the networks aMule joins."),
		PreferencesConnectionTab,
		14,
		"prefs_connection" },
	{ wxTRANSLATE("Proxy"),
		wxTRANSLATE("Send aMule's connections through a proxy server."),
		PreferencesProxyTab,
		24,
		"prefs_proxy" },
	{ wxTRANSLATE("Servers"),
		wxTRANSLATE("How aMule keeps its eD2k server list and chooses the servers it connects to."),
		PreferencesServerTab,
		15,
		"prefs_servers" },
	{ wxTRANSLATE("Directories"),
		wxTRANSLATE("Where downloads are stored and which folders you share."),
		PreferencesDirectoriesTab,
		17,
		"prefs_directories" },
#ifdef CLIENT_GUI
	// Remote-only (issue #843): mapping a daemon's path space onto this machine's has no
	// meaning for the monolithic app, which is its own daemon. Placed right after
	// Directories, the other page about paths.
	{ wxTRANSLATE("Path Mappings"),
		wxTRANSLATE("Where the core's folders can be reached from this computer."),
		PreferencesPathMappingTab,
		17,
		"prefs_pathmapping" },
#endif
	{ wxTRANSLATE("Files"),
		wxTRANSLATE("How downloads and uploads are handled, corruption recovery and media details."),
		PreferencesFilesTab,
		16,
		"prefs_files" },
	{ wxTRANSLATE("Events"),
		wxTRANSLATE("Run your own commands when something happens in aMule."),
		PreferencesEventsTab,
		5,
		"prefs_events" },
	{ wxTRANSLATE("Statistics"),
		wxTRANSLATE("Graph timing and colors, and what the statistics tree shows."),
		PreferencesStatisticsTab,
		10,
		"prefs_statistics" },
	{ wxTRANSLATE("Filters"),
		wxTRANSLATE("Keep spam and unwanted words out of your chat messages and file comments."),
		PreferencesFilteringTab,
		23,
		"prefs_filters" },
	{ wxTRANSLATE("Security"),
		wxTRANSLATE("Secure identification, protocol obfuscation, IP filtering and who may browse "
			    "your shared files."),
		PreferencesSecurityTab,
		22,
		"prefs_security" },
	{ wxTRANSLATE("Remote Controls"),
		wxTRANSLATE("Let amulegui, amuleapi and other tools control aMule."),
		PreferencesRemoteControlsTab,
		11,
		"prefs_remote" },
	{ wxTRANSLATE("Online Signature"),
		wxTRANSLATE("Save aMule's status to a file that other programs can show."),
		PreferencesOnlineSigTab,
		21,
		"prefs_onlinesig" },
#ifdef GEOIP_GUI
	// Hidden when ENABLE_IP2COUNTRY is off: builds without libmaxminddb cannot use it.
	{ wxTRANSLATE("IP2Country"),
		wxTRANSLATE("Show each client's country, looked up in a GeoIP database."),
		PreferencesIP2CountryTab,
		13,
		"prefs_ip2country" },
#endif
	{ wxTRANSLATE("Advanced"),
		wxTRANSLATE("Connection rates, source lookups, buffers and queues, for fine-tuning."),
		PreferencesaMuleTweaksTab,
		12,
		"prefs_advanced" },
	{ wxTRANSLATE("Debugging"),
		wxTRANSLATE("Choose which kinds of debug messages are written to the log."),
		PreferencesDebug,
		25,
		"prefs_debug" } };

PrefsUnifiedDlg::PrefsUnifiedDlg(wxWindow *parent)
: wxDialog(parent,
	  -1,
	  _("Preferences"),
	  wxDefaultPosition,
	  wxDefaultSize,
	  wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
#ifdef GEOIP_GUI
	s_activeInstance = this;
#endif
#ifdef CLIENT_GUI
	s_openPrefsDlg = this;
	m_sharedDirsDirty = false;
	m_sharedDirsLoaded = false;
#endif
	preferencesDlgTop(this, false);
	// Escape means Cancel, as in any other dialog. wx only finds that on its own for a button
	// with the stock wxID_CANCEL id, so without this Escape did nothing here.
	SetEscapeId(ID_PREFS_CANCEL_TOP);

	m_search = CastChild(ID_PREFS_SEARCH, wxSearchCtrl);
	m_noMatches = CastChild(ID_PREFS_NO_MATCHES, WrappingStaticText);
	m_pageTitle = CastChild(ID_PREFS_PAGE_TITLE, wxStaticText);
	m_pageDescription = CastChild(ID_PREFS_PAGE_DESCRIPTION, WrappingStaticText);
	// The list decides how wide the sidebar is; the search box fills whatever that comes to.
	m_search->SetMinSize(wxSize(FromDIP(80), -1));
	m_search->Bind(wxEVT_TEXT, &PrefsUnifiedDlg::OnSearchText, this);
	m_search->Bind(wxEVT_SEARCH_CANCEL, &PrefsUnifiedDlg::OnSearchCancel, this);
	Bind(wxEVT_CHAR_HOOK, &PrefsUnifiedDlg::OnCharHook, this);

	m_PrefsIcons = CastChild(ID_PREFSLISTCTRL, PrefsSidebar);

	// The page art only exists at one (16x16) size. Wrap each icon in a wxBitmapBundle
	// with a smooth 2x upscale so DPI-aware builds render it at the correct logical size
	// on hi-DPI screens instead of a tiny 16-physical-pixel square. The mask is turned into
	// an alpha channel first because high-quality scaling needs it.
	auto makeIcon = [&](const wxBitmap &src) -> wxBitmapBundle {
		wxImage img = src.ConvertToImage();
		if (!img.HasAlpha()) {
			img.InitAlpha();
		}
		wxImage img2x = img.Scale(img.GetWidth() * 2, img.GetHeight() * 2, wxIMAGE_QUALITY_HIGH);
		return wxBitmapBundle::FromBitmaps(wxBitmap(img), wxBitmap(img2x));
	};

	// Preferred content size, independent of the scrollable viewport minimum.
	int width = 0;
	int height = 0;

	// Build the page icons, in page order
	const wxSize iconSize(kPrefsIconSize, kPrefsIconSize);
	std::vector<wxString> labels;
	for (unsigned int i = 0; i < itemsof(pages); ++i) {
		// Page icons ship as SVG twins through CamuleArtProvider ("amule:prefs_<name>"),
		// rasterized by wx at whatever size and DPI the list asks for. The legacy raster art
		// below stays as the fallback.
		wxBitmapBundle art = wxArtProvider::GetBitmapBundle(
			CamuleArtProvider::MakeId(pages[i].m_artName), wxART_LIST, iconSize);
		if (art.IsOk()) {
			m_pageIcons.push_back(art);
		} else
#ifdef GEOIP_GUI
			// Art-provider miss: the IP2Country tab asks the art provider once more for a
			// plain bitmap, every other tab uses the hardcoded amuleSpecial raster data.
			if (pages[i].m_function == PreferencesIP2CountryTab) {
				m_pageIcons.push_back(makeIcon(wxArtProvider::GetBitmap(
					"amule:prefs_ip2country", wxART_OTHER, iconSize)));
			} else
#endif
			{
				m_pageIcons.push_back(makeIcon(amuleSpecial(pages[i].m_imageidx)));
			}

		// The rows themselves are added by RebuildSidebar() once every page exists.
		labels.push_back(wxGetTranslation(pages[i].m_title));
	}

	// Wide enough for every title, so the list never needs a horizontal scroller.
	m_PrefsIcons->FitWidth(labels);
#ifdef __WXMAC__
	// macOS measures its own rows, but only once they are on screen.
	Bind(wxEVT_SHOW, [this](wxShowEvent &event) {
		event.Skip();
		if (event.IsShown()) {
			m_PrefsIcons->MeasureWidth();
		}
	});
#endif

	const wxSize minimumPageSize = FromDIP(wxSize(240, 200));

	// Build each page with its own scroll position and virtual content size.
	m_pageWidgets.assign(itemsof(pages), nullptr);
	wxScrolledWindow *DefaultWidget = nullptr;
	for (unsigned int i = 0; i < itemsof(pages); ++i) {
		// Create a container widget and the contents of the page
		wxScrolledWindow *Widget = new wxScrolledWindow(this, wxID_ANY);
		ConfigureDialogScrolling(Widget);
		Widget->SetMinSize(minimumPageSize);
		m_pageWidgets[i] = Widget;
		// The page sits inside the same margin as the header above it, so their left edges
		// line up. The scrollbar stays at the very edge, outside the margin.
		wxSizer *pageContent = pages[i].m_function(Widget, false, false);
		wxBoxSizer *pageMargins = new wxBoxSizer(wxVERTICAL);
		pageMargins->Add(pageContent,
			wxSizerFlags(1).Expand().Border(
				wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(kPrefsPageMargin)));
		Widget->SetSizer(pageMargins);
		if (i == 0) {
			DefaultWidget = Widget;
		}

		// Add it to the sizer
		prefs_sizer->Add(Widget, wxSizerFlags(1).Expand());

		if (pages[i].m_function == PreferencesGeneralTab) {
#if defined CLIENT_GUI || !PLATFORMSPECIFIC_CAN_PREVENT_SLEEP_MODE
			FindWindow(IDC_PREVENT_SLEEP_LABEL)->Hide();
			FindWindow(IDC_PREVENT_SLEEP)->Hide();
#endif

// Adjust visibility before measuring the page contents.
#if defined(CLIENT_GUI)
			// Remote GUI: this checkbox toggles the *daemon's* version-check preference, so
			// its visibility follows the connected daemon's capability, NOT amulegui's own
			// build. The capability arrives via the EC tag on prefs-apply: a 3.1+ daemon
			// built without ENABLE_VERSION_CHECK reports false (hide); a pre-3.1 daemon omits
			// the tag and is treated as capable (show), since it still supports the
			// preference.
			if (!thePrefs::GetVersionCheckAvailable()) {
				if (wxWindow *vc = FindWindow(IDC_NEWVERSION)) {
					vc->Hide();
				}
			}
#elif !defined(ENABLE_VERSION_CHECK)
			// Monolithic built without the in-app check (OS-package build):
			// hide the now-dead "Check for new version at startup" checkbox.
			if (wxWindow *vc = FindWindow(IDC_NEWVERSION)) {
				vc->Hide();
			}
#endif
			// Measure the page with its link rows as they will open: on macOS, those whose links
			// aMule already handles are hidden.
			SyncLinkHandlerRows();
#ifdef __WINDOWS__
			CastChild(IDC_BROWSERTABS, wxCheckBox)->Enable(false);
#endif /* __WINDOWS__ */
			CastChild(IDC_PREVIEW_NOTE, wxStaticText)
				->SetLabel(_("The following variables will be substituted:\n    %PARTFILE - "
					     "full path to the file\n    %PARTNAME - file name only"));
			// Tray-icon checkboxes are visible on every platform now, including macOS:
			// wxTaskBarIcon maps to NSStatusItem on Mac, NOTIFYICONDATA on Windows,
			// GtkStatusIcon / libayatana SNI on Linux.
#if defined(__WXGTK__) && !defined(WITH_LIBAYATANA_APPINDICATOR)
			// On Linux without libayatana-appindicator3 the tray falls back to wxTaskBarIcon,
			// which needs a host it can reach: an X11 system tray for GtkStatusIcon, or an SNI
			// watcher when wx (3.2.12+) is built with AppIndicator support. GNOME Shell and
			// native Wayland often have neither, and the icon is then silently invisible, so
			// disable the option rather than let users enable a feature that does nothing.
			// SanitiseTrayPreferences() force-clears UseTrayIcon at startup for the same reason.
			if (!wxTaskBarIcon::IsAvailable()) {
				FindWindow(IDC_ENABLETRAYICON)->Enable(false);
				FindWindow(IDC_ENABLETRAYICON)
					->SetToolTip(
						_("No system tray found. Use a desktop with a system "
						  "tray, or build aMule with libayatana-appindicator3."));
			}
#endif

#ifdef __WXGTK__
			// xdg-shell intentionally does not deliver iconified-state notifications to
			// clients, so the system minimize button on Wayland cannot trigger our
			// hide-to-tray path -- the same gap qBittorrent, Telegram, KeePassXC and Slack all
			// have. Grey out the option with a tooltip so the user understands why; the
			// runtime sanity check in CamuleApp::OnInit keeps DoMinToTray() returning false
			// regardless of the saved value.
			if (CamuleAppCommon::IsWaylandSession()) {
				FindWindow(IDC_MINTRAY)
					->SetToolTip(_("Not available on Wayland: the protocol does not "
						       "report when a window is minimized, so this option "
						       "cannot intercept the system minimize button. "
						       "Workaround: launch aMule with `GDK_BACKEND=x11` "
						       "to use XWayland instead."));
			}
#endif
		} else if (pages[i].m_function == PreferencesEventsTab) {

#define USEREVENTS_REPLACE_VAR(VAR, DESC, CODE) +wxString("\n  %" VAR " - ") + wxGetTranslation(DESC)
#define USEREVENTS_EVENT(ID, NAME, VARS) \
	case CUserEvents::ID: \
		CreateEventPanels(idx, "" VARS, Widget); \
		break;

			wxListCtrl *list = CastChild(IDC_EVENTLIST, wxListCtrl);
			list->InsertColumn(0, "");
			for (unsigned int idx = 0; idx < CUserEvents::GetCount(); ++idx) {
				long lidx = list->InsertItem(idx,
					wxGetTranslation(CUserEvents::GetDisplayName(
						static_cast<enum CUserEvents::EventType>(idx))));
				if (lidx != -1) {
					list->SetItemData(
						lidx, USEREVENTS_FIRST_ID + idx * USEREVENTS_IDS_PER_EVENT);
					switch (idx) {
						USEREVENTS_EVENTLIST()
						/* This macro expands to handle all user event types. Here is
						   an example: case CUserEvents::NewChatSession: {
						       CreateEventPanels(idx, wxString("\n %SENDER - ") +
						   wxTRANSLATE("Message sender."), Widget); break;
						   } */
					}
				}
			}
			list->SetColumnWidth(0, wxLIST_AUTOSIZE);
		} else if (pages[i].m_function == PreferencesConnectionTab) {
#ifdef ENABLE_IPV6
			// The bind-address note wraps to the page, so its height follows the page width.
			if (auto *note = CastChild(IDC_BINDADDRESSIPV6NOTE, WrappingStaticText)) {
				note->SetLayoutCallback([note, Widget] {
					Widget->Layout();
					RefreshPreferencesPage(note);
				});
			}
#endif
			if (auto *warning = CastChild(IDC_EXTRA_UPLOAD_WARNING, WrappingStaticText)) {
				warning->SetLayoutCallback([warning, Widget] {
					Widget->Layout();
					RefreshPreferencesPage(warning);
				});
			}
		} else if (pages[i].m_function == PreferencesServerTab) {
			m_IndexServerTab = i;
			m_ServerWidget = Widget;
#ifdef GEOIP_GUI
		} else if (pages[i].m_function == PreferencesIP2CountryTab) {
			m_IndexIP2CountryTab = static_cast<int>(i);
#endif
		} else if (pages[i].m_function == PreferencesaMuleTweaksTab) {
			m_aMuleTweaksWidget = Widget;
			// The warning wraps to the page, so its height follows the page width.
			if (auto *warning = CastChild(IDC_AMULE_TWEAKS_WARNING, WrappingStaticText)) {
				warning->SetLayoutCallback([warning, Widget] {
					Widget->Layout();
					RefreshPreferencesPage(warning);
				});
			}
		} else if (pages[i].m_function == PreferencesDebug) {
			wxCheckListBox *list = CastChild(ID_DEBUGCATS, wxCheckListBox);
			for (int j : OfferedDebugCategories()) {
				list->Append(theLogger.GetDebugCategory(j).GetName());
			}
		}

		ConvertGroupBoxes(Widget->GetSizer());
		SpaceOutPageRows(*Widget->GetSizer(), Widget);

		// Preserve the controls' natural size as the scrollable content size without
		// imposing it on the dialog's minimum size.
		Widget->FitInside();
		const wxSize size = Widget->GetSizer()->GetMinSize();
		width = std::max(width, size.GetWidth());
		height = std::max(height, size.GetHeight());

		// Hide it for now
		prefs_sizer->Detach(Widget);
		Widget->Show(false);
	}

	// Default to the General tab; ShowPage() below fills in its header.
	m_CurrentPanel = DefaultWidget;
	prefs_sizer->Add(DefaultWidget, wxSizerFlags(1).Expand());
	m_CurrentPanel->Show(true);

#ifdef CLIENT_GUI
	// The shared-file exclusion preview counts against the core's in-memory shared list,
	// which the remote GUI has no local access to. Remove the button and its info label
	// here; the pattern/regex fields still work and sync to amuled over EC.
	if (wxWindow *previewBtn = FindWindow(IDC_EXCLUDE_SHARE_PREVIEW)) {
		previewBtn->Show(false);
	}
	if (wxWindow *previewInfo = FindWindow(IDC_EXCLUDE_SHARE_PREVIEW_INFO)) {
		previewInfo->Show(false);
	}
#endif

#if !defined(__WINDOWS__) && !defined(CLIENT_GUI)
	// Monolithic non-Windows: this build is its own core and the setting is a no-op on
	// POSIX, so hide it. Still registered, so the value keeps round-tripping through the
	// config and EC.
	if (wxWindow *sparse = FindWindow(IDC_CREATEFILESSPARSE)) {
		sparse->Show(false);
	}
#endif

	m_pageHidden.assign(itemsof(pages), false);
#ifdef CLIENT_GUI
	// amulegui: drop the IP2Country page from the menu when the connected core has no
	// GeoIP support -- a 3.1+ core built without ENABLE_IP2COUNTRY, or a pre-3.1 core that
	// does not know the capability at all. Mirrors how monolithic amule omits the page at
	// compile time. The page widget stays built but becomes unreachable.
	if (!thePrefs::IsGeoIPSupported() && m_IndexIP2CountryTab >= 0) {
		m_pageHidden[m_IndexIP2CountryTab] = true;
		m_IndexIP2CountryTab = -1;
	}
#endif

	// Don't show server prefs if ED2K is disabled
	m_pageHidden[m_IndexServerTab] = !thePrefs::GetNetworkED2K();

	// Fill the sidebar, which selects the General page, then give that page its header.
	RebuildSidebar();
	ShowPage(m_currentPage);

	// Store some often used pointers
	m_ShareSelector = CastChild(IDC_SHARESELECTOR, CDirectoryTreeCtrl);
	m_buttonColor = CastChild(IDC_COLOR_BUTTON, wxButton);
	m_choiceColor = CastChild(IDC_COLORSELECTOR, wxChoice);

	// Fill the "Bind to interface" and EC "listening interface" drop-downs with what this
	// machine actually has. Done before the Cfg->widget transfer below so the stored value
	// -- which may name an interface that is currently down -- is preserved as typed text.
	// In CLIENT_GUI these are plain wxTextCtrls, since the daemon's interfaces are not this
	// machine's.
#ifndef CLIENT_GUI
	// One enumeration feeds all three controls.
	const std::vector<NetworkInterface> detectedInterfaces = DetectNetworkInterfaces();
	wxArrayString interfaceNames;
	for (const NetworkInterface &iface : detectedInterfaces) {
		interfaceNames.Add(iface.name);
	}

	if (wxComboBox *ifaceBox = CastChild(IDC_INTERFACE, wxComboBox)) {
		ifaceBox->Append(interfaceNames);
	}
	// Same for the EC-listener's own interface selector (Remote Controls tab).
	if (wxComboBox *ecIfaceBox = CastChild(IDC_EC_INTERFACE, wxComboBox)) {
		ecIfaceBox->Append(interfaceNames);
	}
	// The EC listen address. 127.0.0.1 leads because it is both the default and the safe
	// answer, and 0.0.0.0 is spelled out so that opening the external connection to every
	// network is a deliberate choice rather than the side effect of an empty field. This
	// machine's own addresses follow.
	if (wxComboBox *ecAddrBox = CastChild(IDC_EXT_CONN_IP, wxComboBox)) {
		ecAddrBox->Append("127.0.0.1");
		ecAddrBox->Append("0.0.0.0");
		for (const NetworkInterface &iface : detectedInterfaces) {
			for (const wxString &address : iface.ipv4) {
				if (ecAddrBox->FindString(address) == wxNOT_FOUND) {
					ecAddrBox->Append(address);
				}
			}
		}
	}
#endif

	// Connect the Cfgs with their widgets
	thePrefs::CFGMap::iterator it = thePrefs::s_CfgList.begin();
	for (; it != thePrefs::s_CfgList.end(); ++it) {
		// Checking for failures
		if (!it->second->ConnectToWidget(it->first, this)) {
			AddLogLineNS(CFormat(_("Failed to connect Cfg to widget with the ID %d and key %s")) %
				     it->first % it->second->GetKey());
		}
	}
	// Allow the viewport to shrink independently of the largest page. Start
	// with enough room for the content when possible, but leave space for the
	// desktop panels and window decorations on the parent's display.
	// Everything beside the page column (the sidebar) comes on top of the largest page's width.
	// It is laid out first: the page description wraps to it, which sets the header's height.
	const int preferredWidth =
		width + GetSizer()->GetMinSize().GetWidth() - prefs_sizer->GetMinSize().GetWidth();
	FitDialogToDisplay(this, wxSize(preferredWidth, height));
	Layout();
	// The page fills what its column leaves, so the rest is the header and the footer. The
	// sidebar's minimum plays no part.
	const int aroundPage = GetClientSize().GetHeight() - DefaultWidget->GetSize().GetHeight();
	FitDialogToDisplay(this, wxSize(preferredWidth, height + aroundPage));
	GrowDialogToContent(this, DefaultWidget, wxSize(width, height));

	// Position the dialog.
	Center();
}

void PrefsUnifiedDlg::EnableServerTab(bool enable)
{
	if (m_pageHidden[m_IndexServerTab] == enable) {
		m_pageHidden[m_IndexServerTab] = !enable;
		RebuildSidebar();
	}
}

void PrefsUnifiedDlg::ShowPage(unsigned page)
{
	wxPanel *widget = m_pageWidgets[page];
	if (widget != m_CurrentPanel) {
		prefs_sizer->Detach(m_CurrentPanel);
		m_CurrentPanel->Show(false);
		m_CurrentPanel = widget;
		if (pages[page].m_function == PreferencesDirectoriesTab) {
#ifdef CLIENT_GUI
			// Nothing to initialise: there is no tree here, and the roots are refreshed per
			// editing session (PrepareSharedDirsForSession) rather than on every page change,
			// which would discard pending edits when the user navigates away and back.
#else
			CastChild(IDC_SHARESELECTOR, CDirectoryTreeCtrl)->Init();
#endif
		}
		prefs_sizer->Add(m_CurrentPanel, wxSizerFlags(1).Expand());
		m_CurrentPanel->Show(true);
	}
	m_currentPage = page;

	// The reset-to-defaults button applies to the current page's controls; keep it to the
	// Advanced page, whose expert tuning knobs it is meant to undo.
	if (wxButton *resetBtn = CastChild(IDC_TWEAKS_RESET, wxButton)) {
		resetBtn->Show(m_CurrentPanel == m_aMuleTweaksWidget);
	}

	m_pageTitle->SetLabelText(wxGetTranslation(pages[page].m_title));
	m_pageDescription->SetWrappedText(wxGetTranslation(pages[page].m_description));

	Layout();
	// The dialog's layout leaves a page whose size did not change as it was, and search
	// highlighting may have changed the width of its labels.
	m_CurrentPanel->Layout();
	RefreshPreferencesPage(m_CurrentPanel);
}

bool PrefsUnifiedDlg::PageMatchesSearch(
	unsigned page, const std::vector<wxString> &terms, std::vector<wxWindow *> &matches) const
{
	bool matched = PrefsSearch::Matches(wxGetTranslation(pages[page].m_title), terms) ||
		       PrefsSearch::Matches(wxGetTranslation(pages[page].m_description), terms);
	ForEachShownControl(m_pageWidgets[page], [&](wxWindow *control) {
		if (PrefsSearch::Matches(SearchableText(control), terms)) {
			matched = true;
			if (wxWindow *target = HighlightTarget(control)) {
				matches.push_back(target);
			}
		}
	});
	return matched;
}

void PrefsUnifiedDlg::RebuildSidebar()
{
	const std::vector<wxString> terms = PrefsSearch::Terms(m_search->GetValue());
	std::vector<unsigned> rows;
	std::vector<wxWindow *> matches;
	for (unsigned page = 0; page < m_pageWidgets.size(); ++page) {
		if (!m_pageHidden[page] && (terms.empty() || PageMatchesSearch(page, terms, matches))) {
			rows.push_back(page);
		}
	}

	// Refilling the list clears its selection, so only do it when the set of rows actually
	// changes -- not, say, when a search gains a letter but keeps its pages.
	if (rows != ShownPages()) {
		// Each row keeps the page's stable pages[] index -- never reordered, only which pages
		// are visible changes -- not its live position, so OnPrefsPageChange can always identify
		// the selected page.
		std::vector<PrefsSidebar::Row> sidebarRows;
		for (unsigned page : rows) {
			sidebarRows.push_back(
				{ wxGetTranslation(pages[page].m_title), m_pageIcons[page], page });
		}
		m_PrefsIcons->SetRows(std::move(sidebarRows));
	}
	const bool noteWasShown = m_noMatches->IsShown();
	if (rows.empty()) {
		// Quotes what was typed, so a typo shows, and says what to try.
		m_noMatches->SetWrappedText(
			CFormat(_("No settings match \"%s\". Try a shorter or different word.")) %
			m_search->GetValue().Strip(wxString::both));
	}
	if (noteWasShown || rows.empty()) {
		m_noMatches->Show(rows.empty());
		m_noMatches->GetParent()->Layout();
	}

	// Only the controls whose match changed get a new font: a short query matches most of the
	// dialog, and every font change makes its page measure that control again.
	wxWindowUpdateLocker freezePage(m_CurrentPanel);
	std::sort(matches.begin(), matches.end());
	std::vector<wxWindow *> changed;
	for (auto it = m_searchHighlights.begin(); it != m_searchHighlights.end();) {
		if (std::binary_search(matches.begin(), matches.end(), it->first)) {
			++it;
		} else {
			it->first->SetFont(it->second);
			changed.push_back(it->first);
			it = m_searchHighlights.erase(it);
		}
	}
	for (wxWindow *control : matches) {
		if (m_searchHighlights.emplace(control, control->GetFont()).second) {
			control->SetFont(control->GetFont().Bold());
			changed.push_back(control);
		}
	}

	// Stay on the current page while it is listed; otherwise move to the first page that is.
	// With nothing listed, the current page stays on show, so the dialog is never blank.
	int row = PrefsPageRows::Find(rows, m_currentPage);
	unsigned page = m_currentPage;
	if (row < 0 && !rows.empty()) {
		row = 0;
		page = rows.front();
	}
	if (row >= 0) {
		m_PrefsIcons->SelectRow(row);
	}
	if (page != m_currentPage) {
		ShowPage(page);
	} else if (std::any_of(changed.begin(), changed.end(), [this](wxWindow *control) {
			   return m_CurrentPanel->IsDescendant(control);
		   })) {
		// Bold labels are wider than plain ones.
		m_CurrentPanel->Layout();
		RefreshPreferencesPage(m_CurrentPanel);
	}
}

void PrefsUnifiedDlg::OnSearchText(wxCommandEvent &event)
{
	m_search->ShowCancelButton(!m_search->IsEmpty());
	RebuildSidebar();
	event.Skip();
}

void PrefsUnifiedDlg::OnSearchCancel(wxCommandEvent &WXUNUSED(event))
{
	// Clear() reports the change as wxEVT_TEXT, which refills the sidebar.
	m_search->Clear();
}

void PrefsUnifiedDlg::OnCharHook(wxKeyEvent &event)
{
	const int key = event.GetKeyCode();
	// Ctrl+F (Cmd+F on macOS) goes to the search box from anywhere in the dialog.
	if (key == 'F' && event.GetModifiers() == wxMOD_CMD) {
		m_search->SetFocus();
		m_search->SelectAll();
		return;
	}
	if (m_search->IsDescendant(wxWindow::FindFocus())) {
		// Escape clears a search before it closes the dialog.
		if (key == WXK_ESCAPE && !m_search->IsEmpty()) {
			m_search->Clear();
			return;
		}
		// Enter or Down moves on to the results rather than pressing OK.
		if (key == WXK_RETURN || key == WXK_NUMPAD_ENTER || key == WXK_DOWN) {
			if (m_PrefsIcons->GetItemCount() > 0) {
				m_PrefsIcons->SetFocus();
			}
			return;
		}
	}
	event.Skip();
}

std::vector<unsigned> PrefsUnifiedDlg::ShownPages() const
{
	std::vector<unsigned> shown;
	for (size_t row = 0; row < m_PrefsIcons->GetItemCount(); ++row) {
		shown.push_back(m_PrefsIcons->PageAt(row));
	}
	return shown;
}

Cfg_Base *PrefsUnifiedDlg::GetCfg(int id)
{
	thePrefs::CFGMap::iterator it = thePrefs::s_CfgList.find(id);

	if (it != thePrefs::s_CfgList.end()) {
		return it->second;
	}

	return NULL;
}

bool PrefsUnifiedDlg::TransferToWindow()
{
	// Each opening starts with the full page list: the dialog is reused, and a search left
	// over from last time would hide pages for no visible reason.
	if (!m_search->IsEmpty()) {
		// Reported as wxEVT_TEXT, which hides the clear button and refills the sidebar.
		m_search->Clear();
	}

	m_ed2kEdit.Reset(thePrefs::GetNetworkED2K());
	m_kadEdit.Reset(thePrefs::GetNetworkKademlia());
	// Connect the Cfgs with their widgets
	thePrefs::CFGMap::iterator it = thePrefs::s_CfgList.begin();
	for (; it != thePrefs::s_CfgList.end(); ++it) {
		// Checking for failures
		if (!it->second->TransferToWindow()) {
			AddLogLineNS(CFormat(_("Failed to transfer data from Cfg to Widget with the ID %d "
					       "and key %s")) %
				     it->first % it->second->GetKey());
		}
	}

	InitializeBandwidthLimitSliders(this);

#ifdef CLIENT_GUI
	// Cfg transfer can re-enable command fields from saved checkbox values.
	for (unsigned int i = 0; i < CUserEvents::GetCount(); ++i) {
		const int base = USEREVENTS_FIRST_ID + static_cast<int>(i) * USEREVENTS_IDS_PER_EVENT;
		FindWindow(base + 1)->Disable();
		FindWindow(base + 2)->Disable();
		const bool localEvent =
			i == CUserEvents::NewChatSession || i == CUserEvents::DownloadCompleted;
		FindWindow(base + 3)->Enable(localEvent);
		FindWindow(base + 4)->Enable(localEvent && CUserEvents::IsGUICommandEnabled(
								   static_cast<CUserEvents::EventType>(i)));
	}
#endif

	// The memory-mapped-I/O checkbox is only meaningful when the core we drive supports
	// mmap: the local build on monolithic (MMAP_SUPPORTED), or the daemon's EC-advertised
	// capability on the remote GUI. Hide it otherwise.
	if (wxWindow *mmapBox = FindWindow(IDC_MMAP_ENABLE)) {
		mmapBox->Show(thePrefs::GetMMapSupported());
	}

	// Without its helper the core cannot extract media metadata: keep the toggle visible,
	// but disabled, and say why.
	if (wxWindow *media = FindWindow(IDC_MEDIAMETA_ENABLED)) {
		const bool available = thePrefs::IsMediaMetadataAvailable();
		media->Enable(available);
		if (!available) {
			media->SetToolTip(_("Media metadata extraction is unavailable: the helper is missing "
					    "or its OS restrictions failed. See the core log for details."));
		}
	}

	// Load the user's intent (explicit non-recursive vs marked-recursive roots) into the
	// tree control's two maps. shareddir_list itself is the runtime expansion, which
	// includes auto-discovered subdirs that should not render as user-selected.
#ifdef CLIENT_GUI
	// Remote GUI: no tree to seed. Show whatever roots we already hold and ask the core
	// for a fresh copy; the reply repaints us via RefreshSharedDirsIfOpen. Until it lands
	// the editor's controls stay disabled, because an edit made before it arrives is an
	// edit against a list we have not seen. Cleared here rather than at close: the dialog
	// is created once and reused for every open.
	m_sharedDirsLoaded = false;
	PopulateSharedDirsList();
	static_cast<CPreferencesRem *>(theApp->glob_prefs)->LoadSharedDirsRemote();

	// Path mappings (#843): purely local, so there is no remote copy to
	// fetch -- unlike shared dirs, this is the whole refresh.
	PopulatePathMappingList();
#else
	m_ShareSelector->SetSharedDirectories(&theApp->glob_prefs->shareddir_explicit_list);
	m_ShareSelector->SetRecursiveSharedDirectories(&theApp->glob_prefs->shareddir_recursive_list);
#endif

	if (auto *appearance = wxDynamicCast(FindWindow(IDC_APPEARANCE), wxChoice)) {
		const long choice = wxConfigBase::Get()->ReadLong(
			"/GUI/Appearance", static_cast<long>(CamuleGuiBase::AppearanceChoice::System));
		const long first = static_cast<long>(CamuleGuiBase::AppearanceChoice::System);
		const long last = static_cast<long>(CamuleGuiBase::AppearanceChoice::Dark);
		appearance->SetSelection(choice >= first && choice <= last
						 ? static_cast<int>(choice)
						 : static_cast<int>(CamuleGuiBase::AppearanceChoice::System));
	}

	// Allowed roots for remote folder changes: read-only on the remote GUI (the daemon reports
	// them in its preferences), editable on monolithic amule (local config). The list widget
	// exists in only one of the two builds; PopulateAllowedRootsList no-ops if it is absent.
	PopulateAllowedRootsList();

	// Autostart checkbox: state lives in the OS, never aMule.conf, so read live
	// each time the dialog opens. The thePrefs Cfg machinery does not know it.
	wxCheckBox *autostartCb = static_cast<wxCheckBox *>(FindWindow(IDC_AUTOSTART_LOGIN));
	if (autostartCb) {
		autostartCb->SetValue(AutostartManager::IsEnabled());
	}

	// URL-scheme and file-type handler checkboxes: same live-OS-state model.
	SyncLinkHandlerRows();

#ifdef GEOIP_GUI
	// Sync the GeoIP source dropdown to the persisted source. The Cfg_ system above
	// handles the credential / URL / auto-update fields, but the dropdown is driven through
	// a custom handler so hide/show of the source sub-panels stays consistent. Also refresh
	// the status block from the live state.
	wxChoice *geoipSource = CastChild(IDC_GEOIP_SOURCE, wxChoice);
	if (geoipSource) {
		geoipSource->SetSelection(static_cast<int>(thePrefs::GetGeoIPSource()));
		UpdateGeoIPSourcePanel();
		UpdateGeoIPStatus();
		UpdateGeoIPControlsEnabled();
	}
	// Snapshot the source + credential values that are not tracked by the Cfg
	// system, so OnOk can tell whether anything download-affecting changed.
	m_GeoIPSourceAtOpen = static_cast<int>(thePrefs::GetGeoIPSource());
	m_GeoIPMaxMindLicenseAtOpen = thePrefs::GetGeoIPMaxMindLicense();
	m_GeoIPCustomUrlAtOpen = thePrefs::GetGeoIPCustomUrl();
#endif

	for (int i = 0; i < cntStatColors; i++) {
		thePrefs::s_colors[i] = CMuleColour(CStatisticsDlg::acrStat[i]).GetULong();
		thePrefs::s_colors_ref[i] = CMuleColour(CStatisticsDlg::acrStat[i]).GetULong();
	}

	// Connection tab
	wxSpinEvent e;
	OnTCPClientPortChange(e);

	// Proxy tab initialization
	FindWindow(ID_PROXY_TYPE)->SetToolTip(_("The type of proxy you are connecting to"));
	if (!CastChild(ID_PROXY_ENABLE_PROXY, wxCheckBox)->IsChecked()) {
		FindWindow(ID_PROXY_TYPE)->Enable(false);
		FindWindow(ID_PROXY_NAME)->Enable(false);
		FindWindow(ID_PROXY_PORT)->Enable(false);
	}
	if (!CastChild(ID_PROXY_ENABLE_PASSWORD, wxCheckBox)->IsChecked()) {
		FindWindow(ID_PROXY_USER)->Enable(false);
		FindWindow(ID_PROXY_PASSWORD)->Enable(false);
	}

	// Enable/Disable some controls
	FindWindow(IDC_MINDISKSPACE)->Enable(thePrefs::IsCheckDiskspaceEnabled());
	FindWindow(IDC_OSDIR)->Enable(thePrefs::IsOnlineSignatureEnabled());
	FindWindow(IDC_OSUPDATE)->Enable(thePrefs::IsOnlineSignatureEnabled());
	FindWindow(IDC_UDPENABLE)->Enable(!thePrefs::GetNetworkKademlia());
	FindWindow(IDC_UDPPORT)->Enable(thePrefs::s_UDPEnable);
	FindWindow(IDC_SERVERRETRIES)->Enable(thePrefs::DeadServer());
	FindWindow(IDC_STARTNEXTFILE_SAME)->Enable(thePrefs::StartNextFile());
	FindWindow(IDC_STARTNEXTFILE_ALPHA)->Enable(thePrefs::StartNextFile());
	FindWindow(IDC_AMULEAPI_GUEST_PASSWD)->Enable(thePrefs::GetAmuleApiGuestIsEnabled());
	FindWindow(IDC_WRITEBUFFERLIMIT)->Enable(thePrefs::IsWriteBufferLimitSupported());
	FindWindow(IDC_KADMAXSERVEDBUDDIES)->Enable(thePrefs::IsKadMaxServedBuddiesSupported());
	FindWindow(IDC_KADPROTOCOL10)->Enable(thePrefs::IsKadProtocol10Supported());
	FindWindow(IDC_KADSTRICTAICHPUBLISHERS)
		->Enable(thePrefs::IsKadProtocol10Supported() && thePrefs::GetKadProtocol10());

	// amuleapi's stored password is salted and stretched, so it cannot be loaded back into
	// the field. The field is a write-only request ("set it to
	// this") and empty means "leave it alone", which needs saying somewhere the user looks
	// -- otherwise an empty box reads as "no password configured".
	SetCredentialStateLabel(IDC_AMULEAPI_PASSWD_STATE, thePrefs::GetAmuleApiAdminIsSet());

	// Guest access is on exactly when a guest password is stored, so the checkbox already
	// implies this. Spelled out anyway: an empty field beside a ticked box reads as
	// "nothing configured" unless you know that invariant.
	m_amuleApiGuestWasSet = thePrefs::GetAmuleApiGuestIsEnabled();
	SetCredentialStateLabel(IDC_AMULEAPI_GUEST_PASSWD_STATE, m_amuleApiGuestWasSet);

	// The tray icon is the only recovery surface for a window hidden via the close button:
	// on Linux/Windows the option needs the tray to bring the window back, and on macOS the
	// matching code path drops the Dock icon while hidden, so the tray is also the only way
	// back there.
	FindWindow(IDC_MACHIDEONCLOSE)->Enable(thePrefs::UseTrayIcon());

	FindWindow(IDC_MINTRAY)->Enable(MinToTrayUsable(thePrefs::UseTrayIcon()));

	UpdateMessageFilterControls();
	FindWindow(IDC_COMMENTWORD)->Enable(CastChild(IDC_FILTERCOMMENTS, wxCheckBox)->IsChecked());

#ifdef CLIENT_GUI
	// Disable dirpickers unless it's a localhost connection
	if (!theApp->m_connect->IsConnectedToLocalHost()) {
		FindWindow(IDC_SELINCDIR)->Enable(false);
		FindWindow(IDC_SELTEMPDIR)->Enable(false);
	}

	// Hide preferences that are persisted only to amulegui's local remote.conf but never
	// sent to amuled via EC_OP_SET_PREFERENCES -- i.e. not packed by CEC_Prefs_Packet at
	// all. The widget would otherwise show amulegui's stale local default rather than
	// amuled's real value, and editing it would silently affect nothing on the daemon side.
	//
	// Proxy settings (ID_PROXY_*) are NOT in this list: they are packed by
	// CEC_Prefs_Packet, so the remote GUI configures the daemon's proxy, and amulegui also
	// uses the value locally for its own version-check HTTP. GeoIP, by contrast, is
	// daemon-only -- amulegui has no local resolver.
	const int amuledOnlyPrefs[] = {
		// EC-port UPnP stays hidden (the EC port is not a P2P port); only the P2P-router UPnP
		// is wired over EC, and it is capability-gated in the UPNP block below.
		IDC_UPNP_EC_ENABLED,
		// Online-signature "Browse" is a local file picker; the directory field
		// + update frequency beside it are EC-wired and stay visible.
		IDC_SELOSDIR,
		// The EC listener settings. Their box stays shown: it holds the EC password, which
		// the remote GUI can change.
		IDC_EXT_CONN_ACCEPT,
		IDC_EXT_CONN_IP,
		IDC_EXT_CONN_IPTEXT,
		IDC_EC_INTERFACE,
		IDC_EC_INTERFACETEXT,
		IDC_EXT_CONN_TCP_PORT,
		IDC_EXT_CONN_TCPPORTTEXT,
	};
	for (int id : amuledOnlyPrefs) {
		if (wxWindow *w = FindWindow(id)) {
			w->Hide();
		}
	}
	// follow_symlinks is daemon-local too -- it widens what a share exposes on the host, so it is
	// not remotely settable. Show the daemon's value but disable the checkbox (amulegui no longer
	// sends this tag), so it does not look editable while silently doing nothing.
	if (wxWindow *followSymlinks = FindWindow(IDC_FOLLOW_SYMLINKS_SHARED)) {
		followSymlinks->Enable(false);
		followSymlinks->SetToolTip(
			_("Set in the daemon's own configuration (amule.conf); not editable remotely."));
	}
	// The online-signature folder is daemon-local as well (the daemon writes its signature files
	// there, and amulegui no longer sends this tag): make the field read-only. Its Browse button
	// (IDC_SELOSDIR, a local file picker) is already hidden above.
	if (wxTextCtrl *osdir = CastChild(IDC_OSDIR, wxTextCtrl)) {
		osdir->SetEditable(false);
		osdir->SetToolTip(
			_("Set in the daemon's own configuration (amule.conf); not editable remotely."));
	}
#endif

	// Protocol obfuscation: show the flags in effect. EC, amuleapi or a hand edit can store
	// "outgoing" without "support", or "required" without "outgoing", which the core ignores.
	CastChild(IDC_ENABLE_PO_OUTGOING, wxCheckBox)->SetValue(thePrefs::IsClientCryptLayerRequested());
	CastChild(IDC_ENFORCE_PO_INCOMING, wxCheckBox)->SetValue(thePrefs::IsClientCryptLayerRequired());
	UpdateObfuscationControls();

#ifndef GEOIP_GUI
	// The country-flags checkbox and the rest of the IP2Country controls only live in the
	// dedicated PreferencesIP2CountryTab, which is `#ifdef GEOIP_GUI`-gated in the pages[]
	// table. With libmaxminddb missing, neither the tab nor any of its widgets exists, so
	// there is nothing to disable here.
#endif

#ifdef __GIT__
	// Version is always shown on the title in development versions
	CastChild(IDC_SHOWVERSIONONTITLE, wxCheckBox)->SetValue(true);
	CastChild(IDC_SHOWVERSIONONTITLE, wxCheckBox)->Enable(false);
#endif

	// Show rates on title
	FindWindow(IDC_RATESBEFORETITLE)->Enable(thePrefs::GetShowRatesOnTitle() != 0);
	FindWindow(IDC_RATESAFTERTITLE)->Enable(thePrefs::GetShowRatesOnTitle() != 0);
	CastChild(IDC_SHOWRATEONTITLE, wxCheckBox)->SetValue(thePrefs::GetShowRatesOnTitle() != 0);
	CastChild(IDC_RATESBEFORETITLE, wxRadioButton)->SetValue(thePrefs::GetShowRatesOnTitle() == 2);
	CastChild(IDC_RATESAFTERTITLE, wxRadioButton)->SetValue(thePrefs::GetShowRatesOnTitle() != 2);

	// Automatic router forwarding uses the existing preference for UPnP and PCP. Keep the
	// UPnP-specific port and EC controls gated by UPnP support alone.
#ifdef CLIENT_GUI
	const bool upnpAvailable = thePrefs::GetUPnPAvailable();
	const bool pcpAvailable = thePrefs::GetPCPAvailable();
	// The value belongs to the daemon; do not clobber it locally.
#else
	const bool upnpAvailable = ECForwardingCapabilities::UpnpAvailable();
	const bool pcpAvailable = ECForwardingCapabilities::PcpAvailable();
	// In a build that cannot forward at all, reset the preference so a saved true is
	// not advertised to EC clients.
	if (!upnpAvailable && !pcpAvailable) {
		thePrefs::SetUPnPEnabled(false);
	}
#endif
	FindWindow(IDC_UPNP_ENABLED)->Enable(upnpAvailable || pcpAvailable);
	FindWindow(IDC_UPNPTCPPORT)->Enable(upnpAvailable && thePrefs::GetUPnPEnabled());
	FindWindow(IDC_UPNPTCPPORTTEXT)->Enable(upnpAvailable && thePrefs::GetUPnPEnabled());
#ifndef CLIENT_GUI
#ifndef ENABLE_UPNP
	FindWindow(IDC_UPNP_EC_ENABLED)->Enable(false);
	thePrefs::SetUPnPECEnabled(false);
#endif
#endif

#ifdef ENABLE_IPV6
#ifdef CLIENT_GUI
	// A daemon that sent no address-families tag is old or lacks ENABLE_IPV6: nothing to edit.
	if (wxWindow *box = FindWindow(IDC_ADDRESSFAMILIESBOX)) {
		// The id is the IPv6 section's heading now (ConvertGroupBoxes), whose containing sizer is
		// the whole section: ShowItems() hides the heading together with its rows.
		if (wxSizer *boxSizer = box->GetContainingSizer()) {
			boxSizer->ShowItems(thePrefs::GetAddressFamiliesTagSupported());
			RefreshPreferencesPage(box);
		}
	}
#endif
	UpdateAddressFamiliesControls();
#endif
	UpdateExtraUploadSlotsControls();

	// NAT traversal: shown for a core that has it, with a transport it lacks disabled.
#ifdef CLIENT_GUI
	const bool natTUtp = thePrefs::GetNatTUtpAvailable();
	const bool natTQuic = thePrefs::GetNatTQuicAvailable();
#else
	const bool natTUtp = ECNatTCapabilities::UtpAvailable();
	const bool natTQuic = ECNatTCapabilities::QuicAvailable();
#endif
	if (wxWindow *box = FindWindow(IDC_NATTBOX)) {
		// The section's heading after ConvertGroupBoxes, as for IPv6 above.
		if (wxSizer *boxSizer = box->GetContainingSizer()) {
			boxSizer->ShowItems(natTUtp || natTQuic);
			RefreshPreferencesPage(box);
		}
	}
	FindWindow(IDC_NATT_PREFER_QUIC)->Enable(natTQuic);
	FindWindow(IDC_NATT_PREFER_UTP)->Enable(natTUtp);
	CastChild(IDC_NATT_PREFER_QUIC, wxRadioButton)->SetValue(!thePrefs::IsUtpPreferredForNatT());
	CastChild(IDC_NATT_PREFER_UTP, wxRadioButton)->SetValue(thePrefs::IsUtpPreferredForNatT());

	// Set debugging toggles
	wxCheckListBox *list = CastChild(ID_DEBUGCATS, wxCheckListBox);
	unsigned int row = 0;
	for (int i : OfferedDebugCategories()) {
		list->Check(row++, theLogger.GetDebugCategory(i).IsEnabled());
	}
#ifdef CLIENT_GUI
	// Rebuilt on each open: the list belongs to the connected core.
	wxCheckListBox *coreList = CastChild(ID_DEBUGCATS_CORE, wxCheckListBox);
	coreList->Clear();
	std::vector<CPreferences::CoreDebugCategory> coreCategories = thePrefs::GetCoreDebugCategories();
	std::sort(coreCategories.begin(), coreCategories.end(), [](const auto &a, const auto &b) {
		return a.name.CmpNoCase(b.name) < 0;
	});
	for (const auto &category : coreCategories) {
		coreList->Check(coreList->Append(category.name), category.enabled);
	}
	coreList->Enable(!coreList->IsEmpty());
	CastChild(ID_LOGLEVEL_CORE, wxChoice)->SetSelection(static_cast<int>(thePrefs::GetCoreLogLevel()));
	CastChild(ID_VERBOSEDEBUGLOGFILE_CORE, wxCheckBox)->SetValue(thePrefs::GetCoreVerboseLogfile());
#endif

	UpdateLogfileOnlyControls();

	m_verticalToolbar = thePrefs::VerticalToolbar();
	m_toolbarOrientationChanged = false;

	for (wxPanel *page : m_pageWidgets) {
		RefreshPreferencesPage(page);
	}

	return true;
}

void PrefsUnifiedDlg::UpdateNetworkPreferences()
{
	auto *ed2k = CastChild(IDC_NETWORKED2K, wxCheckBox);
	auto *kad = CastChild(IDC_NETWORKKAD, wxCheckBox);
	ed2k->SetValue(m_ed2kEdit.Merge(ed2k->GetValue(), thePrefs::GetNetworkED2K()));
	kad->SetValue(m_kadEdit.Merge(kad->GetValue(), thePrefs::GetNetworkKademlia()));
	EnableServerTab(ed2k->GetValue());
	wxSpinEvent event;
	OnTCPClientPortChange(event);
	// Refresh dependencies without simulating a user click: a remote Kad update
	// must not silently change a staged UDP preference.
	FindWindow(IDC_UDPENABLE)->Enable(!kad->GetValue());
	FindWindow(IDC_UDPPORT)->Enable(CastChild(IDC_UDPENABLE, wxCheckBox)->GetValue());
}

bool PrefsUnifiedDlg::TransferFromWindow()
{
	// Connect the Cfgs with their widgets
	thePrefs::CFGMap::iterator it = thePrefs::s_CfgList.begin();
	for (; it != thePrefs::s_CfgList.end(); ++it) {
		// Network flags must not change until OnOk passes validation. Otherwise a
		// rejected/cancelled save consumes the transition without applying it to the core.
		if (it->first == IDC_NETWORKED2K || it->first == IDC_NETWORKKAD) {
			continue;
		}
		// Checking for failures
		if (!it->second->TransferFromWindow()) {
			AddLogLineNS(CFormat(_("Failed to transfer data from Widget to Cfg with the ID %d "
					       "and key %s")) %
				     it->first % it->second->GetKey());
		}
	}

	// shareddir_list is committed separately from OnOk (see CommitSharedDirsWithProgress)
	// so that recursive-share expansion can run on a worker thread with a progress dialog
	// and a cancel button. Doing it eagerly here would re-introduce the multi-minute UI
	// freeze on /home-sized roots.

	for (int i = 0; i < cntStatColors; i++) {
		if (thePrefs::s_colors[i] != thePrefs::s_colors_ref[i]) {
			CStatisticsDlg::acrStat[i] = thePrefs::s_colors[i];
			theApp->amuledlg->m_statisticswnd->ApplyStatsColor(i);
		}
	}
	// The Kad graph re-reads all of its colours in one go, so it only needs
	// telling once, after the loop above has updated acrStat.
	theApp->amuledlg->m_kademliawnd->SetGraphColors();

	thePrefs::SetLogLevel(thePrefs::GetLogLevel());
	thePrefs::SetVerboseLogfile(thePrefs::GetVerboseLogfile());

	// Get debugging toggles
	wxCheckListBox *list = CastChild(ID_DEBUGCATS, wxCheckListBox);
	unsigned int row = 0;
	for (int i : OfferedDebugCategories()) {
		theLogger.SetEnabled(theLogger.GetDebugCategory(i).GetType(), list->IsChecked(row++));
	}
#ifdef CLIENT_GUI
	// SendChangesToRemote serialises from here.
	wxCheckListBox *coreList = CastChild(ID_DEBUGCATS_CORE, wxCheckListBox);
	std::vector<CPreferences::CoreDebugCategory> coreCategories;
	for (unsigned int i = 0; i < coreList->GetCount(); ++i) {
		coreCategories.push_back({ coreList->GetString(i), coreList->IsChecked(i) });
	}
	thePrefs::SetCoreDebugCategories(std::move(coreCategories));
	thePrefs::SetCoreLogLevel(LogLevelFromWire(
		static_cast<uint64_t>(CastChild(ID_LOGLEVEL_CORE, wxChoice)->GetSelection())));
	thePrefs::SetCoreVerboseLogfile(CastChild(ID_VERBOSEDEBUGLOGFILE_CORE, wxCheckBox)->GetValue());
#endif

	thePrefs::SetShowRatesOnTitle(
		CastChild(IDC_SHOWRATEONTITLE, wxCheckBox)->GetValue()
			? (CastChild(IDC_RATESBEFORETITLE, wxRadioButton)->GetValue() ? 2 : 1)
			: 0);
	thePrefs::SetNatTPreferredTransport(
		CastChild(IDC_NATT_PREFER_UTP, wxRadioButton)->GetValue() ? 1 : 0);

#ifdef CLIENT_GUI
#ifdef GEOIP_GUI
	// Parity with monolithic's auto-download-on-OK: if the GeoIP source or the active
	// source's credential changed since the panel opened, ask the daemon to re-download
	// from the new source by piggy-backing a one-shot UPDATE_NOW on the prefs packet.
	// Commit the credential fields to the statics first -- SendChangesToRemote serialises
	// from there, not from the live widgets.
	thePrefs::SetGeoIPMaxMindLicense(CastChild(IDC_GEOIP_MAXMIND_LIC, wxTextCtrl)->GetValue());
	thePrefs::SetGeoIPCustomUrl(CastChild(IDC_GEOIP_CUSTOM_URL, wxTextCtrl)->GetValue());
	const bool geoipSourceChanged = static_cast<int>(thePrefs::GetGeoIPSource()) != m_GeoIPSourceAtOpen;
	bool geoipCredChanged = false;
	switch (thePrefs::GetGeoIPSource()) {
	case CPreferences::GeoIPSourceMaxMind:
		geoipCredChanged = thePrefs::GetGeoIPMaxMindLicense() != m_GeoIPMaxMindLicenseAtOpen;
		break;
	case CPreferences::GeoIPSourceCustom:
		geoipCredChanged = thePrefs::GetGeoIPCustomUrl() != m_GeoIPCustomUrlAtOpen;
		break;
	default:
		break;
	}
	thePrefs::SetGeoIPUpdateRequested(
		thePrefs::IsGeoIPEnabled() && (geoipSourceChanged || geoipCredChanged));
#endif
#endif

	return true;
}

bool PrefsUnifiedDlg::CfgChanged(int ID)
{
	Cfg_Base *cfg = GetCfg(ID);

	if (cfg) {
		return cfg->HasChanged();
	}

	return false;
}

void PrefsUnifiedDlg::UpdateMessageFilterControls()
{
	FindWindow(IDC_MSGADVSPAM)->Enable(thePrefs::GetChatSpamFilterSupported());
	FindWindow(IDC_MSGCAPTCHA)
		->Enable(thePrefs::GetChatSpamFilterSupported() &&
			 CastChild(IDC_MSGADVSPAM, wxCheckBox)->IsChecked());
	const bool filtering = CastChild(IDC_MSGFILTER, wxCheckBox)->IsChecked();
	const bool selective = filtering && !CastChild(IDC_MSGFILTER_ALL, wxCheckBox)->IsChecked();
	FindWindow(IDC_MSGFILTER_ALL)->Enable(filtering);
	FindWindow(IDC_MSGFILTER_NONSECURE)->Enable(selective);
	FindWindow(IDC_MSGFILTER_NONFRIENDS)->Enable(selective);
	FindWindow(IDC_MSGFILTER_WORD)->Enable(selective);
	FindWindow(IDC_MSGWORD)->Enable(selective && CastChild(IDC_MSGFILTER_WORD, wxCheckBox)->IsChecked());
	UpdateFilterSummary();
}

void PrefsUnifiedDlg::UpdateFilterSummary()
{
	FilterSelectionSummary::Settings settings;
	settings.messages = CastChild(IDC_MSGFILTER, wxCheckBox)->IsChecked();
	settings.allMessages = CastChild(IDC_MSGFILTER_ALL, wxCheckBox)->IsChecked();
	settings.nonFriends = CastChild(IDC_MSGFILTER_NONFRIENDS, wxCheckBox)->IsChecked();
	settings.unknownClients = CastChild(IDC_MSGFILTER_NONSECURE, wxCheckBox)->IsChecked();
	settings.messageWords = CastChild(IDC_MSGFILTER_WORD, wxCheckBox)->IsChecked();
	settings.messageTerms = CastChild(IDC_MSGWORD, wxTextCtrl)->GetValue();
	settings.advancedSpamSupported = thePrefs::GetChatSpamFilterSupported();
	settings.advancedSpam = CastChild(IDC_MSGADVSPAM, wxCheckBox)->IsChecked();
	settings.captcha = CastChild(IDC_MSGCAPTCHA, wxCheckBox)->IsChecked();
	settings.logMessages = CastChild(IDC_MSGLOG, wxCheckBox)->IsChecked();
	settings.comments = CastChild(IDC_FILTERCOMMENTS, wxCheckBox)->IsChecked();
	settings.commentTerms = CastChild(IDC_COMMENTWORD, wxTextCtrl)->GetValue();
	auto *summary = CastChild(IDC_FILTER_SUMMARY, wxTextCtrl);
	const wxString text = FilterSelectionSummary::Describe(settings);
	if (summary->GetValue() != text) {
		summary->ChangeValue(text);
	}
}

void PrefsUnifiedDlg::OnFilterSummaryChange(wxCommandEvent &event)
{
	UpdateFilterSummary();
	event.Skip();
}

void PrefsUnifiedDlg::UpdateObfuscationControls()
{
	const bool support = CastChild(IDC_SUPPORT_PO, wxCheckBox)->IsChecked();
	const bool outgoing = CastChild(IDC_ENABLE_PO_OUTGOING, wxCheckBox)->IsChecked();
	const bool required = CastChild(IDC_ENFORCE_PO_INCOMING, wxCheckBox)->IsChecked();
	FindWindow(IDC_SUPPORT_PO)->Enable(!outgoing);
	FindWindow(IDC_ENABLE_PO_OUTGOING)->Enable(support && !required);
	FindWindow(IDC_ENFORCE_PO_INCOMING)->Enable(outgoing);
}

void PrefsUnifiedDlg::OnLogLevelChange(wxCommandEvent &WXUNUSED(event))
{
	UpdateLogfileOnlyControls();
}

// Only debug lines can go to the logfile only, and they are written only at DEBUG.
void PrefsUnifiedDlg::UpdateLogfileOnlyControls()
{
	auto atDebug = [this](int levelId) {
		return CastChild(levelId, wxChoice)->GetSelection() == static_cast<int>(LogLevel::Debug);
	};
	FindWindow(ID_VERBOSEDEBUGLOGFILE)->Enable(atDebug(ID_LOGLEVEL));
#ifdef CLIENT_GUI
	// A core that reports no categories cannot apply the option.
	const bool coreSupported = !CastChild(ID_DEBUGCATS_CORE, wxCheckListBox)->IsEmpty();
	FindWindow(ID_VERBOSEDEBUGLOGFILE_CORE)->Enable(coreSupported && atDebug(ID_LOGLEVEL_CORE));
#endif
}

#ifdef ENABLE_IPV6
void PrefsUnifiedDlg::OnAddressFamiliesChange(wxCommandEvent &WXUNUSED(event))
{
	UpdateAddressFamiliesControls();
}

void PrefsUnifiedDlg::UpdateAddressFamiliesControls()
{
	wxChoice *families = CastChild(IDC_ADDRESSFAMILIES, wxChoice);
	wxWindow *advertise = FindWindow(IDC_ADVERTISEIPV6MODE);
	wxTextCtrl *address = CastChild(IDC_ADDRESS, wxTextCtrl);
	WrappingStaticText *note = CastChild(IDC_BINDADDRESSIPV6NOTE, WrappingStaticText);
	if (!families || !advertise || !address || !note) {
		return;
	}
	// Any bind address keeps aMule off IPv6 (#2707), so the choices here have no effect.
	const wxString text = address->GetValue();
	const bool addressSet = !text.IsEmpty();
	families->Enable(!addressSet);
	advertise->Enable(!addressSet && families->GetSelection() == 1);

	wxString label;
	if (addressSet) {
		label = AddressFamilyPolicy::IsIPv6BindAddress(std::string(text.utf8_str()))
				? _("\"Bind local address to IP\" takes an IPv4 address only, so aMule "
				    "ignores "
				    "this one and listens on all IPv4 addresses, without IPv6.")
				: _("IPv6 stays off while \"Bind local address to IP\" is set. To keep IPv6, "
				    "use "
				    "\"Bind to network interface\" instead.");
	}
#ifdef CLIENT_GUI
	// The section is hidden for a daemon without the address-families tag.
	if (!thePrefs::GetAddressFamiliesTagSupported()) {
		label.clear();
	}
#endif
	const bool show = !label.IsEmpty();
	if (show) {
		note->SetWrappedText(label);
	}
	if (note->IsShown() != show) {
		note->Show(show);
		note->GetParent()->Layout();
		RefreshPreferencesPage(note);
	}
}
#endif

void PrefsUnifiedDlg::UpdateExtraUploadSlotsControls()
{
	wxSpinCtrl *uploadLimit = CastChild(IDC_MAXUP, wxSpinCtrl);
	wxCheckBox *extraSlotsBox = CastChild(IDC_EXTRA_UPLOAD_SLOTS, wxCheckBox);
	WrappingStaticText *warning = CastChild(IDC_EXTRA_UPLOAD_WARNING, WrappingStaticText);
	if (!uploadLimit || !extraSlotsBox || !warning) {
		return;
	}

	const bool limitActive = uploadLimit->GetValue() >= static_cast<int>(SLOT_SCALING_MIN_UPLOAD);
	extraSlotsBox->Enable(limitActive);

	wxWindow *notice = warning->GetParent();
	const bool show = limitActive && extraSlotsBox->IsChecked();
	if (notice->IsShown() != show) {
		notice->Show(show);
		notice->GetParent()->Layout();
		RefreshPreferencesPage(notice);
	}
}

void PrefsUnifiedDlg::SetCredentialStateLabel(int id, bool isSet)
{
	CastChild(id, wxStaticText)->SetLabel(isSet ? _("A password is set.") : _("No password set."));
	RefreshPreferencesPage(FindWindow(id));
}

void PrefsUnifiedDlg::OnOk(wxCommandEvent &WXUNUSED(event))
{
#ifndef CLIENT_GUI
	const uint16 previousTcpPort = thePrefs::GetPort();
	const uint16 previousUdpPort = thePrefs::GetUDPPort();
#endif
	TransferFromWindow();

	// Before the share commit below, whose reload must already use the new filter.
	const bool excludeFilterChanged =
		CfgChanged(IDC_EXCLUDE_SHARE_PATTERNS) || CfgChanged(IDC_EXCLUDE_SHARE_REGEX);
	if (excludeFilterChanged) {
		// Reject-on-apply: in regex mode an invalid expression leaves the filter disabled
		// (fail-open, never exclude-all), so tell the user rather than silently sharing
		// everything.
		if (thePrefs::ExcludeSharePatternsUseRegex()) {
			CShareExcludeFilter probe;
			probe.Compile(thePrefs::GetExcludeSharePatterns(), true);
			if (!probe.IsValid()) {
				theApp->ShowAlert(_("The shared-file exclusion pattern is not a valid "
						    "regular expression. The filter has been left disabled."),
					_("Invalid regular expression"),
					wxOK | wxICON_WARNING,
					this);
			}
		}
		thePrefs::RecompileShareExcludeFilter();
	}

	// Commit the share list with the recursive-expand-on-worker-thread path. After
	// TransferFromWindow, so other prefs are already in glob_prefs, but before Save() so a
	// successful commit is saved alongside the rest. If the user cancels at
	// the confirm or the progress dialog, bail out of OnOk *before* anything is persisted,
	// so the dialog stays open and the rest of their pending changes are not lost.
	const SharedDirsCommitResult shareResult = CommitSharedDirsWithProgress();
	if (shareResult == SharedDirsCommitResult::CancelledByUser) {
		return;
	}
	const bool sharedDirsCommitted = (shareResult == SharedDirsCommitResult::Committed);

	// Guest access ticked, nothing typed, nothing stored: "keep the current password" has
	// nothing to keep. Caught here, before anything is persisted, so the dialog stays open
	// on the offending field -- reporting it after the save would leave the user reading an
	// error about a closed dialog.
	if (thePrefs::GetAmuleApiGuestIsEnabled() && thePrefs::GetAmuleApiGuestPass().IsEmpty() &&
		!m_amuleApiGuestWasSet) {
		theApp->ShowAlert(_("Guest access needs a password. Type one in the guest password "
				    "field, or untick Enable guest access."),
			_("Message"),
			wxOK | wxICON_INFORMATION,
			this);
		if (wxWindow *field = FindWindow(IDC_AMULEAPI_GUEST_PASSWD)) {
			field->SetFocus();
		}
		return;
	}

	// Same for external connections: enabled with no password is not a configuration aMule
	// can act on. This used to report the problem and then quietly clear the checkbox on
	// the way out, so the dialog closed with the user's intent discarded and the message
	// already dismissed. Keep the dialog open on the password field instead. Wording
	// unchanged so existing translations still apply.
	const bool ecPasswordSet = CfgChanged(IDC_EXT_CONN_PASSWD)
					   ? !thePrefs::PendingECPass().IsEmpty()
					   : !thePrefs::ECPasswordVerifier().IsEmpty();
#ifdef CLIENT_GUI
	// A connected remote GUI is necessarily using an enabled EC listener.
	const bool ecEnabled = true;
#else
	const bool ecEnabled = thePrefs::AcceptExternalConnections();
#endif
	if (ecEnabled && !ecPasswordSet) {
		theApp->ShowAlert(_("You have enabled external connections but have not specified a "
				    "password.\nExternal connections cannot be enabled unless a valid "
				    "password is specified."),
			_("Message"),
			wxOK | wxICON_INFORMATION,
			this);
		if (wxWindow *field = FindWindow(IDC_EXT_CONN_PASSWD)) {
			field->SetFocus();
		}
		return;
	}

	// Credential changes commit only after validation and cancellable work above.
#ifndef CLIENT_GUI
	if (CfgChanged(IDC_EXT_CONN_PASSWD)) {
		if (!thePrefs::SetECPass(thePrefs::PendingECPass())) {
			theApp->ShowAlert(_("Could not update EC password verifier."),
				_("ERROR"),
				wxOK | wxICON_ERROR,
				this);
			if (wxWindow *field = FindWindow(IDC_EXT_CONN_PASSWD))
				field->SetFocus();
			return;
		}
		thePrefs::ClearPendingECPass();
	}
#endif

	const bool ed2kWasEnabled = thePrefs::GetNetworkED2K();
	const bool kadWasEnabled = thePrefs::GetNetworkKademlia();
	GetCfg(IDC_NETWORKED2K)->TransferFromWindow();
	GetCfg(IDC_NETWORKKAD)->TransferFromWindow();

	bool restart_needed = false;
	wxString restart_needed_msg = _("aMule must be restarted to enable these changes:\n\n");
#ifndef CLIENT_GUI
	const bool tcpPortChanged = CfgChanged(IDC_PORT);
	const bool udpPortChanged = CfgChanged(IDC_UDPPORT);
#endif
	const bool bindAddressChanged = CfgChanged(IDC_ADDRESS);
	const bool bindInterfaceChanged = CfgChanged(IDC_INTERFACE);

	// do sanity checking, special processing, and user notifications here
	thePrefs::CheckUlDlRatio();

	if (bindInterfaceChanged) {
		restart_needed = true;
		restart_needed_msg += _("- Network interface binding changed.\n");
	}
	if (bindAddressChanged) {
		restart_needed = true;
		restart_needed_msg += _("- Local address binding changed.\n");
	}

#ifdef CLIENT_GUI
	// An older daemon may not support live P2P port rebinding. Keep the notice in
	// the remote GUI because it cannot determine the connected daemon's capability.
	if (CfgChanged(IDC_PORT)) {
		restart_needed = true;
		restart_needed_msg += _("- TCP port changed.\n");
	}
	if (CfgChanged(IDC_UDPPORT)) {
		restart_needed = true;
		restart_needed_msg += _("- UDP port changed.\n");
	}
#endif

	if (CfgChanged(IDC_EXT_CONN_TCP_PORT)) {
		restart_needed = true;
		restart_needed_msg += _("- External connect port changed.\n");
	}
#ifdef ENABLE_IPV6
	if (CfgChanged(IDC_ADDRESSFAMILIES)) {
		restart_needed = true;
		restart_needed_msg += _("- Address families changed.\n");
	}
#endif
	if (CfgChanged(IDC_EXT_CONN_ACCEPT)) {
		restart_needed = true;
		restart_needed_msg += _("- External connect acceptance changed.\n");
	}
	if (CfgChanged(IDC_EXT_CONN_IP) || CfgChanged(IDC_EC_INTERFACE)) {
		restart_needed = true;
		restart_needed_msg += _("- External connect interface changed.\n");
	}
	if (CfgChanged(IDC_SUPPORT_PO)) {
		restart_needed = true;
		restart_needed_msg += _("- Protocol obfuscation support changed.\n");
	}

	// HTTP side-channels (version check, GeoIP, server.met, nodes.dat) go through a
	// wxWebSession that is handed its proxy once, when it is created: wx's WinHTTP backend
	// refuses a proxy change after the session's first request. P2P proxying is not
	// affected -- that runs through CProxySocket and picks the new settings up immediately
	// -- which is why the message names HTTP specifically rather than claiming the whole
	// setting is inert.
	if (CfgChanged(ID_PROXY_ENABLE_PROXY) || CfgChanged(ID_PROXY_TYPE) || CfgChanged(ID_PROXY_NAME) ||
		CfgChanged(ID_PROXY_PORT) || CfgChanged(ID_PROXY_ENABLE_PASSWORD) ||
		CfgChanged(ID_PROXY_USER) || CfgChanged(ID_PROXY_PASSWORD)) {
		restart_needed = true;
		restart_needed_msg += _("- Proxy settings changed (needed for HTTP transfers).\n");
	}

	// amuleapi is launched once at startup with its bind address and port, so a change to
	// either takes effect only after aMule relaunches it. Passwords are deliberately not in
	// this list: amuleapi re-reads amuleapi-passwords on every login, so a password change
	// is live. Skip the prompt when external connections will not be usable, so we do not
	// tell the user to restart for a service that will not run.
	const bool ecUsable = ecEnabled && ecPasswordSet;
	if (ecUsable && (CfgChanged(IDC_ENABLE_AMULEAPI) || CfgChanged(IDC_AMULEAPI_PORT) ||
				CfgChanged(IDC_AMULEAPI_BIND))) {
		restart_needed = true;
		restart_needed_msg += _("- amuleapi settings changed.\n");
	}

	// Force port checking
	thePrefs::SetPort(thePrefs::GetPort());

	if (thePrefs::GetServerListURLs().empty() && CastChild(IDC_AUTOSERVER, wxCheckBox)->IsChecked()) {
		thePrefs::UnsetAutoServerStart();
		theApp->ShowAlert(
			_("Your Auto-update server list is empty.\n'Auto-update server list at startup' "
			  "will be disabled."),
			_("Message"),
			wxOK | wxICON_INFORMATION,
			this);
	}

#ifndef CLIENT_GUI
	// amuleapi is an EC client of the core; without external connections it can never
	// connect. OnCheckBoxChange already warns live and reverts the toggle, so this is a
	// silent backstop that keeps the saved prefs consistent for a config
	// loaded in a mismatched state.
	//
	// amulegui is itself a connected EC client, so external connections are necessarily
	// enabled on the daemon; its local AcceptExternalConnections pref only mirrors
	// remote.conf, so this backstop must not run there.
	if (thePrefs::GetAmuleApiIsEnabled() && !thePrefs::AcceptExternalConnections()) {
		thePrefs::SetAmuleApiIsEnabled(false);
	}
#endif

#ifdef CLIENT_GUI
	// Path mappings (#843): harvest before Save(), same as the shared-dirs
	// commit above, so this ends up persisted alongside the rest.
	HarvestPathMappingList();
#else
	// Allowed roots for remote folder changes are local config in their own file (never over
	// EC), so harvest the editor and persist them here. The remote GUI shows the daemon's roots
	// read-only, so it has nothing to harvest.
	HarvestAllowedRootsList();
	theApp->glob_prefs->SaveAllowedRemoteDirRoots();
#endif

	// This belongs to the local GUI, including amulegui's remote.conf. It must
	// never be sent to the daemon with the EC preferences.
	if (auto *appearance = wxDynamicCast(FindWindow(IDC_APPEARANCE), wxChoice)) {
		if (appearance->GetSelection() != wxNOT_FOUND) {
			wxConfigBase::Get()->Write(
				"/GUI/Appearance", static_cast<long>(appearance->GetSelection()));
		}
	}

#ifdef CLIENT_GUI
	theApp->glob_prefs->SendChangesToRemote(true);
#ifdef GEOIP_GUI
	thePrefs::SetGeoIPUpdateRequested(false);
#endif
#endif
	// save the preferences on ok
	theApp->glob_prefs->Save();

#if defined(ENABLE_IPV6) && !defined(CLIENT_GUI)
	// Act on an AdvertiseIPv6 change now, not at the next periodic refresh.
	if (CfgChanged(IDC_ADVERTISEIPV6MODE)) {
		AdvertisedIPv6ForPeers();
	}
#endif

	// Listening ports are live settings: re-create their sockets as part of applying
	// Preferences. A simultaneous interface change still needs a full restart because the
	// current network reinitialisation path does not safely change the bound interface.
#ifndef CLIENT_GUI
	if ((tcpPortChanged || udpPortChanged) && !bindAddressChanged && !bindInterfaceChanged &&
		theApp->IsRunning()) {
		wxString networkMessage;
		if (!theApp->RebindP2PSockets(
			    tcpPortChanged, udpPortChanged, previousTcpPort, &networkMessage)) {
			thePrefs::SetPort(previousTcpPort);
			thePrefs::SetUDPPort(previousUdpPort);
			theApp->glob_prefs->Save();
			AddLogWarningC(networkMessage);
			theApp->ShowAlert(networkMessage, _("ERROR"), wxOK | wxICON_ERROR, this);
		}
	}
#endif

	// Store any amuleapi password the user just typed. Deliberately after Save(), which is
	// what writes amule.conf locally and what ships the request to the daemon over EC.
#ifndef CLIENT_GUI
	{
		wxString credentialError;
		if (!AmuleApiCredentials::ApplyPrefs(credentialError)) {
			theApp->ShowAlert(
				CFormat(_("The amuleapi password could not be saved: %s")) % credentialError,
				_("ERROR"),
				wxOK | wxICON_ERROR,
				this);
		}
	}
#else
	// A remote GUI has no credential file of its own -- the daemon has already been handed
	// the request by Save() and does the storing. Two things still have to happen here that
	// the daemon cannot do for us: drop the pending digest, so it is not re-sent on every
	// later save and does not sit in memory for the rest of the session; and remember that
	// a password now exists, so reopening this dialog says so instead of "No password set".
	if (!thePrefs::GetAmuleApiPass().IsEmpty()) {
		thePrefs::SetAmuleApiAdminIsSet(true);
		thePrefs::SetAmuleApiPass(wxEmptyString);
	}
	thePrefs::SetAmuleApiGuestPass(wxEmptyString);
#endif

	if (CfgChanged(IDC_FED2KLH) && theApp->amuledlg->GetActiveDialog() != CamuleDlg::DT_SEARCH_WND) {
		theApp->amuledlg->ShowED2KLinksHandler(thePrefs::GetFED2KLH());
	}

	if (CfgChanged(IDC_LANGUAGE)) {
		restart_needed = true;
		restart_needed_msg += _("- Language changed.\n");
	}

	if (CfgChanged(IDC_TEMPFILES)) {
		restart_needed = true;
		restart_needed_msg += _("- Temp folder changed.\n");
	}

#ifdef CLIENT_GUI
	// Older cores still defer loading the server list until startup. Keep their
	// existing warning; the optional poll tag identifies the updated implementation.
	if (!ed2kWasEnabled && thePrefs::GetNetworkED2K() &&
		!theApp->glob_prefs->SupportsLiveNetworkPreferences()) {
		restart_needed = true;
		restart_needed_msg += _("- ED2K network enabled.\n");
	}
#endif

	// CommitSharedDirsWithProgress already ran Reload (with progress and cancel) when
	// shareddir_list itself changed; this only triggers a fresh Reload for the other paths
	// IDC_INCFILES / IDC_TEMPFILES affect. The three settings below each need a re-walk,
	// and a single OK can change all three -- which used to mean up to three full walks
	// back to back. Collect the need and do one walk at the end instead.
	bool needsSharedReload = false;

	if (!sharedDirsCommitted && (CfgChanged(IDC_INCFILES) || CfgChanged(IDC_TEMPFILES))) {
		needsSharedReload = true;
	}

	if (CfgChanged(IDC_AUTO_RESCAN_SHARED)) {
		// Start or stop the fs-watcher immediately so the user sees the
		// effect of toggling without needing to restart amuled.
		theApp->sharedfiles->EnableDirectoryWatcher(thePrefs::AutoRescanSharedDirs());
	}

	if (CfgChanged(IDC_FOLLOW_SYMLINKS_SHARED) && !sharedDirsCommitted) {
		// Re-scan so the new symlink policy takes effect on the existing shared tree:
		// turning the toggle off should drop symlinked entries already in the shareset,
		// turning it on should pick them up.
		needsSharedReload = true;
	}

	if (excludeFilterChanged && !sharedDirsCommitted) {
		// Re-scan so newly excluded files and folders leave the shareset and those no
		// longer matching return.
		needsSharedReload = true;
	}

	// One walk for whichever of the three settings changed. Progress-and-yield rather than
	// a bare Reload(): the walk costs roughly a stat per shared file, so on a large or
	// network-mounted tree it runs for seconds to minutes, and without a yield callback
	// CSharedFileList pumps nothing at all -- the window greys out as "not responding" with
	// no indication why.
	//
	// Pumping here is safe: wxProgressDialog's yield is restricted to UI events, so it
	// cannot dispatch the queued socket events that carry EC requests, and no request runs in
	// the middle of the walk.
	//
	// No cancel button, for the same reason as the shared-files Reload button: an aborted
	// walk keeps the files it did not reach, so the share list would be a mix of the old and
	// the new folders, with nothing to restore. CommitSharedDirsWithProgress can offer one
	// only because it keeps the previous directory list.
	if (needsSharedReload) {
		ReloadSharedFilesWithProgress(this);
	}

	if (CfgChanged(IDC_OSDIR) || CfgChanged(IDC_ONLINESIG)) {
		wxTextCtrl *widget = CastChild(IDC_OSDIR, wxTextCtrl);

		// Build the filenames for the two OS files
		theApp->SetOSFiles(widget->GetValue());
	}

	if (CfgChanged(IDC_IPFCLIENTS) && thePrefs::IsFilteringClients()) {
		theApp->clientlist->FilterQueues();
	}

	if (CfgChanged(IDC_IPFSERVERS) && thePrefs::IsFilteringServers()) {
		theApp->serverlist->FilterServers();
	}

	if (CfgChanged(ID_IPFILTERLEVEL)) {
		theApp->ipfilter->Reload();
	}

	theApp->ResetTitle();

	if (thePrefs::GetShowRatesOnTitle()) {
		// This avoids a 5 seconds delay to show the title
		theApp->amuledlg->ShowTransferRate();
	} else {
		// This resets the title
		theApp->amuledlg->SetTitle(theApp->m_FrameTitle);
	}

	if (CfgChanged(IDC_EXTCATINFO)) {
		theApp->amuledlg->m_transferwnd->UpdateCatTabTitles();
	}

	// Applied live rather than listed as restart-needed: the search panel swaps the Name
	// field between a history dropdown and a plain text field, hides or shows its Clear
	// button, and (re)loads the stored terms -- all of which it can do in place (issue
	// #697).
	if (CfgChanged(IDC_SEARCHHISTORYENABLED) && theApp->amuledlg->m_searchwnd != nullptr) {
		theApp->amuledlg->m_searchwnd->ApplySearchHistoryPref();
	}

	// Changes related to the statistics-dlg
	if (CfgChanged(IDC_SLIDER)) {
		theApp->amuledlg->m_statisticswnd->SetUpdatePeriod(thePrefs::GetTrafficOMeterInterval());
		theApp->amuledlg->m_kademliawnd->SetUpdatePeriod(thePrefs::GetTrafficOMeterInterval());
	}

	if (CfgChanged(IDC_SLIDER3)) {
		theApp->amuledlg->m_statisticswnd->ResetAveragingTime();
	}

	if (CfgChanged(IDC_DOWNLOAD_CAP)) {
		theApp->amuledlg->m_statisticswnd->SetARange(true, thePrefs::GetMaxGraphDownloadRate());
	}

	if (CfgChanged(IDC_UPLOAD_CAP)) {
		theApp->amuledlg->m_statisticswnd->SetARange(false, thePrefs::GetMaxGraphUploadRate());
	}

	if (CfgChanged(IDC_SKIN)) {
		theApp->amuledlg->Create_Toolbar(thePrefs::VerticalToolbar());
	}

#ifndef CLIENT_GUI
	theApp->ApplyNetworkChange(ed2kWasEnabled, kadWasEnabled);
#else
	if (ed2kWasEnabled != thePrefs::GetNetworkED2K() || kadWasEnabled != thePrefs::GetNetworkKademlia()) {
		theApp->amuledlg->DoNetworkRearrange();
	}
#endif

	if (!thePrefs::GetNetworkED2K() && !thePrefs::GetNetworkKademlia()) {
		theApp->ShowAlert(
			_("Both eD2k and Kad network are disabled.\nYou won't be able to connect until "
			  "you enable at least one of them."),
			_("Message"),
			wxOK | wxCENTRE,
			this);
	}

	if (thePrefs::GetNetworkKademlia() && thePrefs::IsUDPDisabled()) {
		theApp->ShowAlert(
			_("Kad will not start if your UDP port is disabled.\nEnable UDP port or disable "
			  "Kad."),
			_("Message"),
			wxOK | wxICON_INFORMATION,
			this);
	}

	if (CfgChanged(IDC_TOOLTIPDELAY)) {
		CamuleGuiBase::ApplyToolTipDelay();
	}

	if (CfgChanged(IDC_SHOW_COUNTRY_FLAGS)) {
		// Local enable/disable toggle -- treat as startup so enabling refreshes.
		theApp->EnableIP2Country(true, true);
	}

#if defined(ENABLE_IP2COUNTRY) && !defined(CLIENT_GUI)
	// Auto-download on OK when the user changed anything that affects *which* file should
	// be on disk. Without this, switching source DB-IP -> MaxMind, or pasting a new
	// license, leaves the old file loaded until the user remembers to click Update now.
	// Skipped when IP2Country is disabled, or when the user just toggled the master enable
	// on -- EnableIP2Country above already handles missing-file -> Update() in that case.
	// Triggered as a manual update so bad credentials pop up rather than a silent log line.
	// Monolithic only: amulegui's OK send carries the new settings and the daemon
	// re-downloads.
	if (thePrefs::IsGeoIPEnabled() && !CfgChanged(IDC_SHOW_COUNTRY_FLAGS) && theApp->amuledlg &&
		theApp->GetIP2Country()) {
		const bool sourceChanged =
			static_cast<int>(thePrefs::GetGeoIPSource()) != m_GeoIPSourceAtOpen;
		const bool licenseChanged = thePrefs::GetGeoIPMaxMindLicense() != m_GeoIPMaxMindLicenseAtOpen;
		const bool urlChanged = thePrefs::GetGeoIPCustomUrl() != m_GeoIPCustomUrlAtOpen;
		// Only re-download if the change matters for the *currently* selected source. Editing
		// the MaxMind license while DB-IP is selected should not trigger an unrelated DB-IP
		// fetch.
		bool credentialChangedForActive = false;
		switch (thePrefs::GetGeoIPSource()) {
		case CPreferences::GeoIPSourceMaxMind:
			credentialChangedForActive = licenseChanged;
			break;
		case CPreferences::GeoIPSourceCustom:
			credentialChangedForActive = urlChanged;
			break;
		default:
			break;
		}
		if (sourceChanged || credentialChangedForActive) {
			theApp->GetIP2Country()->Update(true, true);
		}
	}
#endif

	if (restart_needed) {
		theApp->ShowAlert(
			restart_needed_msg + _("\nYou MUST restart aMule now.\nIf you do not restart "
					       "now, don't complain if anything bad happens.\n"),
			_("WARNING"),
			wxOK | wxICON_EXCLAMATION,
			this);
	}

	thePrefs::ClearPendingECPass();
	EndSharedDirsSession();
	Show(false);
}

void PrefsUnifiedDlg::OnClose(wxCloseEvent &event)
{
	thePrefs::ClearPendingECPass();
#if defined(CLIENT_GUI) && defined(GEOIP_GUI)
	thePrefs::SetGeoIPUpdateRequested(false);
#endif
	Show(false);
	EndSharedDirsSession();

	// Try to keep the window alive when possible
	if (event.CanVeto()) {
		event.Veto();
	} else {
		if (theApp->amuledlg) {
			theApp->amuledlg->m_prefsDialog = NULL;
		}

		// Un-Connect the Cfgs
		thePrefs::CFGMap::iterator it = thePrefs::s_CfgList.begin();
		for (; it != thePrefs::s_CfgList.end(); ++it) {
			// Checking for failures
			it->second->ConnectToWidget(0);
		}

		Destroy();
	}
}

void PrefsUnifiedDlg::OnCancel(wxCommandEvent &WXUNUSED(event))
{
	thePrefs::ClearPendingECPass();
#if defined(CLIENT_GUI) && defined(GEOIP_GUI)
	thePrefs::SetGeoIPUpdateRequested(false);
#endif
	Show(false);
	// The edits are being thrown away, so the next session may refresh freely.
	EndSharedDirsSession();
	// restore state of server tab if necessary
	EnableServerTab(thePrefs::GetNetworkED2K());

	if (m_toolbarOrientationChanged) {
		theApp->amuledlg->Create_Toolbar(m_verticalToolbar);
		// Update the first tool (conn button)
		theApp->amuledlg->ShowConnectionState();
		theApp->amuledlg->Layout();
	}
}

void PrefsUnifiedDlg::OnAutostartToggle(wxCommandEvent &event)
{
	// Apply immediately. The OS is the source of truth -- intent is not persisted in
	// aMule.conf, so there is no Apply-on-OK step for this widget. If the write fails (a
	// read-only LaunchAgent dir on a sandboxed macOS install, say), roll the checkbox back
	// so the UI reflects reality.
	bool wanted = event.IsChecked();
	bool ok = wanted ? AutostartManager::Enable() : AutostartManager::Disable();
	if (!ok) {
		wxCheckBox *cb = static_cast<wxCheckBox *>(FindWindow(IDC_AUTOSTART_LOGIN));
		if (cb) {
			cb->SetValue(!wanted);
		}
		theApp->ShowAlert(wanted ? _("Could not register aMule for autostart at login. The autostart "
					     "store may be read-only.")
					 : _("Could not remove the autostart-at-login entry."),
			_("Autostart"),
			wxOK | wxICON_WARNING,
			this);
	}
}

void PrefsUnifiedDlg::SyncLinkHandlerRows()
{
	const std::pair<int, HandlerTarget> rows[] = {
		{ IDC_PROTOCOL_ED2K, HandlerTarget::Ed2kScheme },
		{ IDC_PROTOCOL_MAGNET, HandlerTarget::MagnetScheme },
		{ IDC_ASSOC_COLLECTION, HandlerTarget::CollectionFile },
	};
	for (const auto &[id, target] : rows) {
		if (auto *box = CastChild(id, wxCheckBox)) {
			const bool enabled = ProtocolHandlerManager::IsEnabled(target);
			box->SetValue(enabled);
#ifdef __WXMAC__
			// LaunchServices has no "clear default handler" call, so Disable is a no-op --
			// toggling an already-checked box off changes nothing the user can observe. Rather
			// than expose a dead control, hide the checkbox once aMule is the current handler.
			// If they later switch away via macOS' native "Change All..." chooser, the checkbox
			// reappears on the next open.
			box->Show(!enabled);
#endif
		}
	}
}

void PrefsUnifiedDlg::HandleProtocolToggle(HandlerTarget scheme, int checkboxId, bool wanted)
{
	// Same live-OS-state semantics as the autostart toggle above, with one extra gate:
	// before Enable overwrites a pre-existing third-party handler, confirm with the user.
	// Disable never touches a non-aMule handler. One dialog title for both kinds of
	// registration, worded for the one being toggled.
	const bool isFileType = (scheme == HandlerTarget::CollectionFile);
	const wxString dialogTitle = isFileType ? _("Register file type") : _("Register URL handler");

	if (wanted) {
		wxString current = ProtocolHandlerManager::GetCurrentHandler(scheme);
		if (!current.empty()) {
			wxString msg;
			if (scheme == HandlerTarget::MagnetScheme) {
				msg = wxString::Format(
					_("aMule only handles eD2k-compatible magnets. If you replace the "
					  "current magnet handler (%s), BitTorrent magnet links will stop "
					  "working - aMule cannot download BitTorrent content. Continue?"),
					current);
			} else if (isFileType) {
				msg = wxString::Format(_("Another application currently opens "
							 ".emulecollection files (%s). Replace it with "
							 "aMule?"),
					current);
			} else {
				msg = wxString::Format(_("Another application is currently the default "
							 "handler for these links (%s). Replace it with "
							 "aMule?"),
					current);
			}
			int answer = theApp->ShowAlert(msg, dialogTitle, wxYES_NO | wxICON_QUESTION, this);
			if (answer != wxYES) {
				// Roll the checkbox back - user declined.
				wxCheckBox *cb = static_cast<wxCheckBox *>(FindWindow(checkboxId));
				if (cb) {
					cb->SetValue(false);
				}
				return;
			}
		}
	}

	bool ok = wanted ? ProtocolHandlerManager::Enable(scheme) : ProtocolHandlerManager::Disable(scheme);
	if (!ok) {
		wxCheckBox *cb = static_cast<wxCheckBox *>(FindWindow(checkboxId));
		if (cb) {
			cb->SetValue(!wanted);
		}
		wxString failure;
		if (isFileType) {
			failure = wanted ? _("Could not register aMule for .emulecollection files. The "
					     "registration store may be read-only.")
					 : _("Could not remove the file type registration.");
		} else {
			failure = wanted ? _("Could not register aMule as the URL handler. The registration "
					     "store may be read-only.")
					 : _("Could not remove the URL handler registration.");
		}
#ifdef __WXMAC__
		if (!wanted) {
			failure = _("macOS does not let an application stop being the default handler. To "
				    "stop aMule opening these, make another application the default.");
		}
#endif
		theApp->ShowAlert(failure, dialogTitle, wxOK | wxICON_WARNING, this);
	}
}

void PrefsUnifiedDlg::OnProtocolEd2kToggle(wxCommandEvent &event)
{
	HandleProtocolToggle(HandlerTarget::Ed2kScheme, IDC_PROTOCOL_ED2K, event.IsChecked());
}

void PrefsUnifiedDlg::OnProtocolMagnetToggle(wxCommandEvent &event)
{
	HandleProtocolToggle(HandlerTarget::MagnetScheme, IDC_PROTOCOL_MAGNET, event.IsChecked());
}

void PrefsUnifiedDlg::OnAssocCollectionToggle(wxCommandEvent &event)
{
	HandleProtocolToggle(HandlerTarget::CollectionFile, IDC_ASSOC_COLLECTION, event.IsChecked());
}

void PrefsUnifiedDlg::OnCheckBoxChange(wxCommandEvent &event)
{
	bool value = event.IsChecked();
	int id = event.GetId();

	// Check if this checkbox is one of the User Events checkboxes
	if (id >= USEREVENTS_FIRST_ID &&
		id < USEREVENTS_FIRST_ID + (int)CUserEvents::GetCount() * USEREVENTS_IDS_PER_EVENT) {
		// The corresponding text control always has
		// an ID one greater than the checkbox
		FindWindow(id + 1)->Enable(value && FindWindow(id)->IsEnabled());
		return;
	}

	switch (id) {
	case IDC_EXTRA_UPLOAD_SLOTS:
		UpdateExtraUploadSlotsControls();
		break;

	case IDC_UDPENABLE:
		FindWindow(IDC_UDPPORT)->Enable(value);
		break;

	case IDC_KADPROTOCOL10:
		// The strict filter only applies while repair hashes are shared.
		FindWindow(IDC_KADSTRICTAICHPUBLISHERS)->Enable(value);
		break;

	case IDC_UPNP_ENABLED:
#ifdef CLIENT_GUI
		FindWindow(IDC_UPNPTCPPORT)->Enable(value && thePrefs::GetUPnPAvailable());
		FindWindow(IDC_UPNPTCPPORTTEXT)->Enable(value && thePrefs::GetUPnPAvailable());
#elif defined(ENABLE_UPNP)
		FindWindow(IDC_UPNPTCPPORT)->Enable(value);
		FindWindow(IDC_UPNPTCPPORTTEXT)->Enable(value);
#else
		FindWindow(IDC_UPNPTCPPORT)->Enable(false);
		FindWindow(IDC_UPNPTCPPORTTEXT)->Enable(false);
#endif
		break;

	// amuleapi is an EC client of the core: it can only run when external connections are
	// enabled. Warn live and refuse the invalid combination
	// instead of waiting for OK.
	//
	// amulegui is itself a connected EC client, so the precondition is always met. The
	// IDC_EXT_CONN_ACCEPT checkbox is hidden there and only mirrors remote.conf, so reading
	// it would wrongly block the toggle.
	case IDC_ENABLE_AMULEAPI:
#ifndef CLIENT_GUI
		if (value && !CastChild(IDC_EXT_CONN_ACCEPT, wxCheckBox)->IsChecked()) {
			theApp->ShowAlert(_("The aMule API requires external connections to be enabled."),
				_("Message"),
				wxOK | wxICON_INFORMATION);
			CastChild(id, wxCheckBox)->SetValue(false);
		}
#endif
		break;

#ifndef CLIENT_GUI
	case IDC_EXT_CONN_ACCEPT: {
		// Turning external connections off strands amuleapi. (amulegui hides this checkbox
		// and always runs over EC, so the case is core-only.)
		wxCheckBox *api = CastChild(IDC_ENABLE_AMULEAPI, wxCheckBox);
		if (!value && api->IsChecked()) {
			api->SetValue(false);
			theApp->ShowAlert(_("The aMule API requires external connections to be enabled."),
				_("Message"),
				wxOK | wxICON_INFORMATION);
		}
		break;
	}
#endif

	case IDC_NETWORKKAD: {
		wxCheckBox *udpPort = (wxCheckBox *)FindWindow(IDC_UDPENABLE);
		if (value) {
			// Kad enabled: disable check box, turn UDP on, enable port spin control
			udpPort->Enable(false);
			udpPort->SetValue(true);
			FindWindow(IDC_UDPPORT)->Enable(true);
		} else {
			// Kad disabled: enable check box
			udpPort->Enable(true);
		}
		break;
	}

	case IDC_CHECKDISKSPACE:
		FindWindow(IDC_MINDISKSPACE)->Enable(value);
		break;

	case IDC_AMULEAPI_GUEST_ENABLED:
		// Unchecking clears the stored guest password on OK, so a password
		// typed into a disabled field would be silently discarded.
		FindWindow(IDC_AMULEAPI_GUEST_PASSWD)->Enable(value);
		break;

	case IDC_ONLINESIG:
		FindWindow(IDC_OSDIR)->Enable(value);
		;
		FindWindow(IDC_OSUPDATE)->Enable(value);
		break;

	case IDC_REMOVEDEAD:
		FindWindow(IDC_SERVERRETRIES)->Enable(value);
		;
		break;

	case IDC_AUTOSERVER:
		if (thePrefs::GetServerListURLs().empty() &&
			CastChild(event.GetId(), wxCheckBox)->IsChecked()) {
			theApp->ShowAlert(
				_("Your server list sources are empty.\nPlease add at least one URL "
				  "of a valid server.met file.\nClick the \"Edit sources...\" "
				  "button next to this checkbox to add one."),
				_("Message"),
				wxOK | wxICON_INFORMATION);
			CastChild(event.GetId(), wxCheckBox)->SetValue(false);
		}
		break;

	case IDC_MSGADVSPAM:
	case IDC_MSGFILTER:
	case IDC_MSGFILTER_ALL:
	case IDC_MSGFILTER_WORD:
		UpdateMessageFilterControls();
		break;

	case IDC_FILTERCOMMENTS:
		FindWindow(IDC_COMMENTWORD)->Enable(value);
		UpdateFilterSummary();
		break;

	case ID_PROXY_ENABLE_PROXY:
		FindWindow(ID_PROXY_TYPE)->Enable(value);
		FindWindow(ID_PROXY_NAME)->Enable(value);
		FindWindow(ID_PROXY_PORT)->Enable(value);
		break;

	case ID_PROXY_ENABLE_PASSWORD:
		FindWindow(ID_PROXY_USER)->Enable(value);
		FindWindow(ID_PROXY_PASSWORD)->Enable(value);
		break;

	case IDC_STARTNEXTFILE:
		FindWindow(IDC_STARTNEXTFILE_SAME)->Enable(value);
		FindWindow(IDC_STARTNEXTFILE_ALPHA)->Enable(value);
		break;

	case IDC_ENABLETRAYICON:
		FindWindow(IDC_MINTRAY)->Enable(MinToTrayUsable(value));
		// HideOnClose's recovery surface is the tray icon, so its checkbox follows tray-icon
		// state too. Live-update both here so the user does not have to close and reopen prefs
		// to see dependent options gate correctly.
		FindWindow(IDC_MACHIDEONCLOSE)->Enable(value);
		if (value) {
			theApp->amuledlg->CreateSystray();
		} else {
			theApp->amuledlg->HideSystray();
		}
		thePrefs::SetUseTrayIcon(value);
		break;

	case IDC_NOTIF:
		FindWindow(IDC_NOTIF)->Enable(value);
		break;

	case IDC_VERTTOOLBAR:
		m_toolbarOrientationChanged = (m_verticalToolbar != value);
		theApp->amuledlg->Create_Toolbar(value);
		// Update the first tool (conn button)
		theApp->amuledlg->ShowConnectionState();
		theApp->amuledlg->Layout();
		break;

	case IDC_ENFORCE_PO_INCOMING:
		if (value &&
			theApp->ShowAlert(
				_("With this option, aMule connects only to peers and servers that support "
				  "protocol obfuscation. You lose:\n\n"
				  "- every peer that cannot obfuscate, in both directions;\n"
				  "- sources whose obfuscation support aMule cannot learn, such as "
				  "sources found on other servers;\n"
				  "- servers that do not support obfuscation;\n"
				  "- if both your TCP and UDP ports are firewalled: only peers with NAT "
				  "traversal can reach you through Kad over IPv4, and none if this aMule "
				  "has no NAT traversal;\n"
				  "- NAT traversal with peers and servers that cannot obfuscate.\n\n"
				  "Downloads can get slower, most of all with a LowID. Turn it on?"),
				_("Accept only obfuscated connections?"),
				wxYES_NO | wxICON_WARNING,
				this) != wxYES) {
			CastChild(IDC_ENFORCE_PO_INCOMING, wxCheckBox)->SetValue(false);
		}
		UpdateObfuscationControls();
		break;

	case IDC_ENABLE_PO_OUTGOING:
	case IDC_SUPPORT_PO:
		UpdateObfuscationControls();
		break;

	case IDC_SHOWRATEONTITLE:
		FindWindow(IDC_RATESBEFORETITLE)->Enable(value);
		FindWindow(IDC_RATESAFTERTITLE)->Enable(value);
		break;

	case IDC_NETWORKED2K: {
		EnableServerTab(value);
		wxSpinEvent e;
		OnTCPClientPortChange(e);
		break;
	}

	default:
		break;
	}
}

void PrefsUnifiedDlg::OnButtonColorChange(wxCommandEvent &WXUNUSED(event))
{
	int index = m_choiceColor->GetSelection();
	wxColour col = wxGetColourFromUser(this, CMuleColour(thePrefs::s_colors[index]));
	if (col.Ok()) {
		m_buttonColor->SetBackgroundColour(col);
		thePrefs::s_colors[index] = CMuleColour(col).GetULong();
	}
}

void PrefsUnifiedDlg::OnColorCategorySelected(wxCommandEvent &WXUNUSED(evt))
{
	m_buttonColor->SetBackgroundColour(CMuleColour(thePrefs::s_colors[m_choiceColor->GetSelection()]));
}

void PrefsUnifiedDlg::OnButtonDir(wxCommandEvent &event)
{
	wxString type;

	int id = 0;
	switch (event.GetId()) {
	case IDC_SELTEMPDIR:
		id = IDC_TEMPFILES;
		type = _("Temporary files");
		break;

	case IDC_SELINCDIR:
		id = IDC_INCFILES;
		type = _("Incoming files");
		break;

	case IDC_SELOSDIR:
		id = IDC_OSDIR;
		type = _("Online Signatures");
		break;

		//	case IDC_SELSKIN:
		//		id = IDC_SKIN;
		//		type = _("Skins directory");
		//		break;

	default:
		wxFAIL;
		return;
	}

	type = CFormat(_("Choose a folder for %s")) % type;
	wxTextCtrl *widget = CastChild(id, wxTextCtrl);
	wxString dir = widget->GetValue();
	const CModalEventPump pump;

	wxString str = wxDirSelector(type, dir, wxDD_DEFAULT_STYLE, wxDefaultPosition, this);
	if (!str.IsEmpty()) {
		widget->SetValue(str);
	}
}

#ifndef CLIENT_GUI
void PrefsUnifiedDlg::OnButtonExcludePreview(wxCommandEvent &WXUNUSED(event))
{
	wxStaticText *info = CastChild(IDC_EXCLUDE_SHARE_PREVIEW_INFO, wxStaticText);

	const wxString patterns = CastChild(IDC_EXCLUDE_SHARE_PATTERNS, wxTextCtrl)->GetValue();
	const bool useRegex = CastChild(IDC_EXCLUDE_SHARE_REGEX, wxCheckBox)->GetValue();

	// Counted over what the last walk saw, shared files and rejected ones alike. The shared
	// list on its own holds only what the saved filter let through, so a pattern already in
	// force previewed as near zero while the log reported thousands excluded (issue #1530).
	wxArrayString names;
	bool truncated = false;
	theApp->sharedfiles->GetShareCandidateNames(names, truncated);

	const int excluded = thePrefs::PreviewExcludeCount(patterns, useRegex, names);
	if (excluded == wxNOT_FOUND) {
		info->SetLabel(_("Invalid regular expression"));
	} else {
		wxString label;
		if (truncated) {
			label = CFormat(_("Would exclude %u or more of the files in your shared folders")) %
				(unsigned)excluded;
		} else {
			label = CFormat(wxPLURAL("Would exclude %u of %u file in your shared folders",
					"Would exclude %u of %u files in your shared folders",
					names.GetCount())) %
				(unsigned)excluded % (unsigned)names.GetCount();
		}

		// Subfolders of shares that include their subfolders, as the last expansion saw them.
		wxArrayString folders;
		bool foldersTruncated = false;
		theApp->glob_prefs->GetExpandedFolderNames(folders, foldersTruncated);
		const int excludedFolders = thePrefs::PreviewExcludeCount(patterns, useRegex, folders);
		if (excludedFolders > 0) {
			label += "\n";
			if (foldersTruncated) {
				label += CFormat(_("Would also exclude %u or more folders, with everything "
						   "in them")) %
					 (unsigned)excludedFolders;
			} else {
				label += CFormat(wxPLURAL(
						 "Would also exclude %u folder, with everything in it",
						 "Would also exclude %u folders, with everything in them",
						 excludedFolders)) %
					 (unsigned)excludedFolders;
			}
		}
		info->SetLabel(label);
	}
	// The label size just changed; re-lay-out its row so it is not clipped.
	RefreshPreferencesPage(info->GetParent());
}
#endif

void PrefsUnifiedDlg::OnButtonBrowseApplication(wxCommandEvent &event)
{
	wxString title;
	int id = 0;
	switch (event.GetId()) {
	case IDC_BROWSEV:
		id = IDC_VIDEOPLAYER;
		title = _("Browse for videoplayer");
		break;
	case IDC_SELBROWSER:
		id = IDC_BROWSERSELF;
		title = _("Select browser");
		break;
	default:
		wxFAIL;
		return;
	}
	wxString wildcard = CFormat(_("Executable%s"))
#ifdef __WINDOWS__
			    % " (*.exe)|*.exe";
#else
			    % "|*";
#endif

	const CModalEventPump pump;

	wxString str = wxFileSelector(title, "", "", "", wildcard, 0, this);

#ifdef __WXMAC__
	// wxCocoa quirk: the modal NSOpenPanel steals key-window status; when it dismisses
	// (Open OR Cancel), Cocoa returns focus and Z-order to whichever aMule window was
	// active before Preferences opened, not to Preferences itself. IsShown() still returns
	// true and no wxEVT_CLOSE_WINDOW fires -- the dialog is alive but ordered behind the
	// main window, which reads as "Preferences closed after Browse click". Raise() restores
	// its Z-order.
	Raise();
#endif

	if (!str.IsEmpty()) {
		// The player and browser fields are command templates, split into words.
		if (str.find_first_of(" \t") != wxString::npos) {
			str = "\"" + str + "\"";
		}
		wxTextCtrl *widget = CastChild(id, wxTextCtrl);
		widget->SetValue(str);
	}
}

void PrefsUnifiedDlg::OnButtonTweaksReset(wxCommandEvent &WXUNUSED(evt))
{
	if (theApp->ShowAlert(_("Reset the settings on this page to their default values?"),
		    _("Reset to defaults"),
		    wxYES_NO | wxICON_QUESTION,
		    this) != wxYES) {
		return;
	}

	// Reset every preference whose control is on the currently shown page. Only the widgets
	// are updated; the change is committed on OK and discarded on Cancel. The button is shown
	// only on the Advanced page, so m_CurrentPanel is that page.
	if (!m_CurrentPanel) {
		return;
	}

	// FindWindow, not GetChildren: the controls sit inside a static box, not on the panel.
	for (const auto &entry : thePrefs::s_CfgList) {
		if (m_CurrentPanel->FindWindow(entry.first)) {
			entry.second->ResetToDefault();
		}
	}
}

void PrefsUnifiedDlg::OnButtonEditAddr(wxCommandEvent &WXUNUSED(evt))
{
	EditServerListSources(this);
}

void PrefsUnifiedDlg::OnButtonIPFilterReload(wxCommandEvent &WXUNUSED(event))
{
	theApp->ipfilter->Reload();
}

void PrefsUnifiedDlg::OnButtonIPFilterUpdate(wxCommandEvent &WXUNUSED(event))
{
	const wxString url = CastChild(IDC_IPFILTERURL, wxTextCtrl)->GetValue();
#ifdef CLIENT_GUI
	// Runs on the core, which shows no dialog for a remote request.
	theApp->ipfilter->Update(url);
#else
	theApp->ipfilter->Update(url, true);
#endif
}

#ifdef GEOIP_GUI
PrefsUnifiedDlg *PrefsUnifiedDlg::s_activeInstance = NULL;

PrefsUnifiedDlg::~PrefsUnifiedDlg()
{
	// Clear the active-instance pointer so the IP2Country download callback cannot poke a
	// freed dialog if a download completes after the user has closed Preferences.
	if (s_activeInstance == this) {
		s_activeInstance = NULL;
	}
#ifdef CLIENT_GUI
	// Same reasoning for the shared-dirs editor: a GET_SHARED_DIRS reply can
	// land after the dialog is gone, and must not repaint a freed dialog.
	if (s_openPrefsDlg == this) {
		s_openPrefsDlg = nullptr;
	}
#endif
}

void PrefsUnifiedDlg::RefreshIP2CountryStatusIfOpen()
{
	// IP2Country download-completion hook. CamuleDlg::IP2CountryDownloadFinished calls this
	// after the new MMDB has been opened, so an open prefs dialog can refresh its status
	// line without the user having to flip the source dropdown to trigger a redraw.
	if (s_activeInstance) {
		s_activeInstance->UpdateGeoIPStatus();
	}
}

void PrefsUnifiedDlg::NotifyIP2CountryUpdateFailedIfOpen(const wxString &msg)
{
	// Manual "Update now" failure popup. Skipped if the prefs dialog has been closed in the
	// meantime: the user has already moved on, and an unparented popup with no obvious
	// trigger would be more confusing than the log line they can find under Network -> Log.
	if (s_activeInstance) {
		theApp->ShowAlert(msg, _("IP2Country update failed"), wxICON_WARNING | wxOK);
	}
}

void PrefsUnifiedDlg::OnGeoIPSourceChange(wxCommandEvent &WXUNUSED(event))
{
	// Translate the dropdown index back into the canonical persisted source string. The
	// dropdown order is fixed: 0 = DB-IP, 1 = MaxMind, 2 = Custom -- matching
	// CPreferences::GeoIPSource numeric values.
	const int sel = CastChild(IDC_GEOIP_SOURCE, wxChoice)->GetSelection();
	thePrefs::SetGeoIPSource(static_cast<thePrefs::GeoIPSource>(sel));
	UpdateGeoIPSourcePanel();
	UpdateGeoIPStatus();
}

void PrefsUnifiedDlg::OnGeoIPUpdateNow(wxCommandEvent &WXUNUSED(event))
{
	// Persist the credential / URL fields the user just edited *before* kicking off the
	// download -- the URL helper reads them from the static backing store, not the live
	// widget values. The full prefs commit happens on OK, but for "Update now" we need a
	// partial save.
	thePrefs::SetGeoIPMaxMindLicense(CastChild(IDC_GEOIP_MAXMIND_LIC, wxTextCtrl)->GetValue());
	thePrefs::SetGeoIPCustomUrl(CastChild(IDC_GEOIP_CUSTOM_URL, wxTextCtrl)->GetValue());

#ifdef CLIENT_GUI
	// amulegui has no local resolver; the daemon owns the GeoIP DB (#440). Send the license /
	// custom URL the user typed with a one-shot UPDATE_NOW, and nothing else: the rest of the
	// page is committed on OK.
	CECEmptyTag ip2country(EC_TAG_PREFS_IP2COUNTRY);
	ip2country.AddTag(CECTag(EC_TAG_IP2COUNTRY_MAXMIND_LICENSE, thePrefs::GetGeoIPMaxMindLicense()));
	ip2country.AddTag(CECTag(EC_TAG_IP2COUNTRY_CUSTOM_URL, thePrefs::GetGeoIPCustomUrl()));
	ip2country.AddTag(CECTag(EC_TAG_IP2COUNTRY_UPDATE_NOW, true));
	theApp->glob_prefs->SendPartialToRemote(ip2country);
#else
	// Monolithic amule: kick off the download locally. DownloadFinished swaps the new file
	// in and re-opens the database asynchronously; the status line refreshes next time the
	// panel is shown (the running download is not blocking, so polling would just show
	// "...").
	if (theApp->GetIP2Country()) {
		theApp->GetIP2Country()->Update(true, true);
	}
#endif
}

void PrefsUnifiedDlg::UpdateGeoIPSourcePanel()
{
	// Show exactly one of the three sub-panels based on the selected source. Each is a
	// discrete wxPanel hosting its own labels and fields, so toggling the panel collapses
	// the slot cleanly without leaving orphaned ID-less labels visible.
	//
	// Critical: use the *sizer's* Show(window, bool) -- wxWindow::Show() only hides the
	// window, leaving the sizer item still occupying its slot. Going through
	// wxSizer::Show() releases the slot AND hides the window, which is what actually
	// re-flows the layout.
	const thePrefs::GeoIPSource src = thePrefs::GetGeoIPSource();
	wxWindow *dbip = FindWindow(IDC_GEOIP_INFO_DBIP);
	wxWindow *maxmind = FindWindow(IDC_GEOIP_INFO_MAXMIND);
	wxWindow *custom = FindWindow(IDC_GEOIP_INFO_CUSTOM);
	if (!dbip || !maxmind || !custom) {
		return;
	}

	wxSizer *containerSizer = dbip->GetContainingSizer();
	if (!containerSizer) {
		return;
	}
	containerSizer->Show(dbip, src == thePrefs::GeoIPSourceDBIP);
	containerSizer->Show(maxmind, src == thePrefs::GeoIPSourceMaxMind);
	containerSizer->Show(custom, src == thePrefs::GeoIPSourceCustom);

	// Refresh the owning page even when another page is selected, so the newly
	// shown panel is reachable and hidden panels leave no stale scroll range.
	RefreshPreferencesPage(dbip);
}

void PrefsUnifiedDlg::OnGeoIPMasterToggle(wxCommandEvent &event)
{
	// Forward to the generic CfgChanged tracker so the OK button noticed
	// the dirty state, then grey out everything below the master switch.
	OnCheckBoxChange(event);
	UpdateGeoIPControlsEnabled();
}

void PrefsUnifiedDlg::UpdateGeoIPControlsEnabled()
{
	// Master "Show country flags for clients" gates every downstream control: source
	// selector, all three sub-panel fields, the Update Now button, auto-update checkbox,
	// and the status line. Each control is looked up by ID so missing widgets (e.g. earlier
	// init failure) do not crash. When the connected core has no GeoIP support the whole
	// page is dropped from the menu (see the constructor / CPreferencesRem::LoadRemote), so
	// we never reach here unsupported.
	wxCheckBox *master = CastChild(IDC_SHOW_COUNTRY_FLAGS, wxCheckBox);
	if (!master) {
		return;
	}
	const bool on = master->IsChecked();

	const int ids[] = {
		IDC_GEOIP_SOURCE,
		IDC_GEOIP_INFO_DBIP,
		IDC_GEOIP_INFO_MAXMIND,
		IDC_GEOIP_INFO_CUSTOM,
		IDC_GEOIP_MAXMIND_LIC,
		IDC_GEOIP_CUSTOM_URL,
		IDC_GEOIP_UPDATE_NOW,
		IDC_GEOIP_AUTOUPDATE,
		IDC_GEOIP_STATUS,
	};
	for (size_t i = 0; i < WXSIZEOF(ids); ++i) {
		wxWindow *w = FindWindow(ids[i]);
		if (w) {
			w->Enable(on);
		}
	}
}

void PrefsUnifiedDlg::UpdateGeoIPStatus()
{
	if (!theApp->amuledlg) {
		return;
	}
	wxStaticText *st = CastChild(IDC_GEOIP_STATUS, wxStaticText);
	if (!st) {
		return;
	}
	CIP2Country *ip2c = theApp->GetIP2Country();
	if (!ip2c) {
		// amulegui has no local resolver -- render the status mirrored from the daemon over EC
		// (#440). The "unavailable" case is handled by UpdateGeoIPControlsEnabled(); here we
		// show the loaded-source attribution and the last update result (reusing existing
		// strings).
		if (!thePrefs::IsGeoIPSupported()) {
			return;
		}
		wxString line;
		const wxString &src = thePrefs::GetGeoIPStatusLoadedSource();
		if (thePrefs::IsGeoIPStatusLoaded()) {
			if (src == "maxmind") {
				line = _("Data by MaxMind GeoLite2");
			} else if (src == "custom") {
				line = _("Custom source");
			} else if (src == "dbip") {
				line = _("Data by DB-IP.com");
			}
		}
		const wxString &last = thePrefs::GetGeoIPStatusLastResult();
		if (!last.IsEmpty()) {
			if (!line.IsEmpty()) {
				line += " - ";
			}
			line += last;
		}
		st->SetLabel(line);
		RefreshPreferencesPage(st);
		return;
	}

#ifndef CLIENT_GUI
	// Local-resolver status (monolithic amule). amulegui has no CIP2Country and already
	// returned above via the !ip2c branch, so guarding this out keeps it free of
	// CIP2Country link symbols.
	//
	// Attribution for the *loaded* file (the source that actually wrote it) -- not the
	// currently-selected dropdown source. If the file was hand-installed (LoadedSource is
	// empty), no attribution is shown: we do not know who to credit and the per-source
	// sub-panel below already covers the legal-display obligation.
	wxString attribution;
	const wxString &loaded = thePrefs::GetGeoIPLoadedSource();
	if (loaded == "maxmind") {
		attribution = _("Data by MaxMind GeoLite2");
	} else if (loaded == "custom") {
		attribution = _("Custom source");
	} else if (loaded == "dbip") {
		attribution = _("Data by DB-IP.com");
	}

	if (ip2c->IsEnabled()) {
		// Loaded -- a single-line summary keeps the dialog height bounded across sources. The
		// on-disk path is deliberately omitted: it is already in the log line at load time, and
		// wxStaticText tooltips on wxOSX are unreliable enough that promising it in the UI
		// would mislead Mac users.
		const wxFileName fn(ip2c->GetDatabasePath());
		wxString sizeLabel;
		if (fn.FileExists()) {
			const wxULongLong bytes = fn.GetSize();
			if (bytes != wxInvalidSize) {
				// The unit is a separate argument so it picks up the "MiB"
				// translation the rest of the dialog already uses.
				sizeLabel = wxString::Format(
					" (%.1f %s)", bytes.ToDouble() / (1024.0 * 1024.0), _("MiB"));
			}
		}
		if (attribution.IsEmpty()) {
			// Hand-installed / migrated file -- no attribution to show.
			st->SetLabel(wxString::Format(_("Status: Loaded%s"), sizeLabel));
		} else {
			st->SetLabel(wxString::Format(_("Status: Loaded%s - %s"), sizeLabel, attribution));
		}
	} else if (wxFileName::FileExists(ip2c->GetDatabasePath())) {
		// File exists but database failed to open -- corrupt / wrong format.
		st->SetLabel(_("Status: Failed to load - click 'Update now' to refresh."));
	} else {
		st->SetLabel(_("Status: Not found - click 'Update now' to download."));
	}
#endif // !CLIENT_GUI
	RefreshPreferencesPage(st);
}
#endif // GEOIP_GUI

void PrefsUnifiedDlg::OnPrefsPageChange(wxCommandEvent &event)
{
	// Each row holds the page's stable pages[] index (set in RebuildSidebar), not the row's
	// live position in the sidebar -- which shifts whenever a row is hidden or re-shown.
	const int row = event.GetSelection();
	if (row >= 0 && static_cast<size_t>(row) < m_PrefsIcons->GetItemCount()) {
		ShowPage(m_PrefsIcons->PageAt(row));
	}

	event.Skip();
}

void PrefsUnifiedDlg::OnInitDialog(wxInitDialogEvent &WXUNUSED(evt))
{
	// This function exists solely to avoid automatic transfer-to-widget calls
}

void PrefsUnifiedDlg::OnScrollBarChange(wxScrollEvent &event)
{
	int id = 0;
	wxString label;

	switch (event.GetId()) {
	case IDC_SLIDER:
		id = IDC_SLIDERINFO;
		label = CFormat(wxPLURAL(
				"Update delay: %d second", "Update delay: %d seconds", event.GetPosition())) %
			event.GetPosition();
		theApp->amuledlg->m_statisticswnd->SetUpdatePeriod(event.GetPosition());
		theApp->amuledlg->m_kademliawnd->SetUpdatePeriod(event.GetPosition());
		break;

	case IDC_SLIDER3:
		id = IDC_SLIDERINFO3;
		label = CFormat(wxPLURAL("Time for average graph: %d minute",
				"Time for average graph: %d minutes",
				event.GetPosition())) %
			event.GetPosition();
		theApp->m_statistics->SetAverageMinutes(event.GetPosition());
		break;

	case IDC_SLIDER4:
		id = IDC_SLIDERINFO4;
		label = CFormat(_("Connections Graph Scale: %d")) % event.GetPosition();
		theApp->amuledlg->m_statisticswnd->GetConnScope()->SetRanges(0, event.GetPosition());
		break;

	case IDC_SLIDER2:
		id = IDC_SLIDERINFO2;
		label = CFormat(wxPLURAL(
				"Update delay: %d second", "Update delay: %d seconds", event.GetPosition())) %
			event.GetPosition();
		break;

	case IDC_FILEBUFFERSIZE:
		id = IDC_FILEBUFFERSIZE_STATIC;
		// Yes, it seems odd to add the singular form here, but other languages might need to know the
		// number to select the appropriate translation
		label = CFormat(wxPLURAL("File Buffer Size: %d byte",
				"File Buffer Size: %d bytes",
				event.GetPosition() * 15000)) %
			(event.GetPosition() * 15000);
		break;

	case IDC_QUEUESIZE:
		id = IDC_QUEUESIZE_STATIC;
		// Yes, it seems odd to add the singular form here, but other languages might need to know the
		// number to select the appropriate translation
		label = CFormat(wxPLURAL("Upload Queue Size: %d client",
				"Upload Queue Size: %d clients",
				event.GetPosition() * 100)) %
			(event.GetPosition() * 100);
		break;

	case IDC_SERVERKEEPALIVE:
		id = IDC_SERVERKEEPALIVE_LABEL;

		if (event.GetPosition()) {
			label = CFormat(wxPLURAL("Server connection refresh interval: %d minute",
					"Server connection refresh interval: %d minutes",
					event.GetPosition())) %
				event.GetPosition();
		} else {
			label = _("Server connection refresh interval: Disabled");
		}
		break;

	default:
		return;
	}

	wxStaticText *widget = CastChild(id, wxStaticText);

	if (widget) {
		widget->SetLabel(label);
		RefreshPreferencesPage(widget->GetParent());
	}
}

void PrefsUnifiedDlg::OnBandwidthCalculator(wxCommandEvent &WXUNUSED(event))
{
	BandwidthRateConversion::MegabitInputState values[2];
	wxDialog dialog(this, wxID_ANY, _("Bandwidth calculator"));
	auto *layout = new wxBoxSizer(wxVERTICAL);
	layout->Add(new wxStaticText(&dialog, wxID_ANY, _("Enter limits in Mbit/s. Zero means unlimited.")),
		wxSizerFlags().Border(wxALL, 10));
	auto *grid = new wxFlexGridSizer(3, 5, 10);
	wxSpinCtrlDouble *inputs[2];
	int index = 0;
	for (int id : { IDC_MAXDOWN, IDC_MAXUP }) {
		auto *limit = CastChild(id, wxSpinCtrl);
		const int value = limit->GetValue();
		const int maximum = limit->GetMax();
		grid->Add(new wxStaticText(&dialog,
				  wxID_ANY,
				  id == IDC_MAXDOWN ? _("Download (Mbit/s)") : _("Upload (Mbit/s)")),
			wxSizerFlags().CenterVertical());
		auto *input = new wxSpinCtrlDouble(&dialog,
			wxID_ANY,
			wxEmptyString,
			wxDefaultPosition,
			wxDefaultSize,
			wxSP_ARROW_KEYS,
			0,
			BandwidthRateConversion::ToMegabits(maximum),
			BandwidthRateConversion::ToMegabits(value),
			0.1);
		input->SetDigits(4);
		inputs[index] = input;
		values[index].Update(BandwidthRateConversion::ToMegabits(value));
		grid->Add(input, wxSizerFlags().CenterVertical());
		auto *result = new wxStaticText(&dialog,
			wxID_ANY,
			wxString::Format("%d ", maximum) +
				wxString::Format(_("KiB/s (%.2f MiB/s)"), maximum / 1024.0));
		result->SetMinSize(result->GetBestSize());
		grid->Add(result, wxSizerFlags().CenterVertical());
		auto refresh = [result, maximum](double value) {
			const int rate = BandwidthRateConversion::FromMegabits(value, maximum);
			result->SetLabel(
				rate == 0 ? _("Unlimited")
					  : wxString::Format("%d ", rate) +
						    wxString::Format(_("KiB/s (%.2f MiB/s)"), rate / 1024.0));
		};
		input->Bind(wxEVT_SPINCTRLDOUBLE,
			[refresh, input, &value = values[index]](
				wxSpinDoubleEvent &event) { refresh(value.Spin(input, event.GetValue())); });
		input->Bind(wxEVT_TEXT, [refresh, &value = values[index]](wxCommandEvent &event) {
			// Do not call GetValue() while typing: native GTK controls may commit
			// and reformat the text, interrupting an unfinished decimal.
			refresh(value.Read(event.GetString()));
			event.Skip();
		});
		input->Bind(wxEVT_KILL_FOCUS, [refresh, input, &value = values[index]](wxFocusEvent &event) {
			refresh(value.Commit(input));
			event.Skip();
		});
		refresh(values[index].Read(input));
		++index;
	}
	layout->Add(grid, wxSizerFlags().Border(wxALL, 10));
	layout->Add(
		dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL), wxSizerFlags().Right().Border(wxALL, 10));
	dialog.SetSizerAndFit(layout);
	dialog.CentreOnParent();
	if (dialog.ShowModal() == wxID_OK) {
		int index = 0;
		for (int id : { IDC_MAXDOWN, IDC_MAXUP }) {
			auto *input = inputs[index];
			auto *limit = CastChild(id, wxSpinCtrl);
			limit->SetValue(BandwidthRateConversion::FromMegabits(
				values[index].Read(input), limit->GetMax()));
			++index;
		}
		wxSpinEvent changed(wxEVT_SPINCTRL, IDC_MAXUP);
		changed.SetPosition(CastChild(IDC_MAXUP, wxSpinCtrl)->GetValue());
		OnRateLimitChanged(changed);
	}
}

void PrefsUnifiedDlg::OnRateLimitChanged(wxSpinEvent &event)
{
	// Here we do immediate sanity checking of the up/down ratio,
	// so that the user can see if his choice is illegal

	// We only do checks if the rate is limited
	if (event.GetPosition() != (int)UNLIMITED) {
		wxSpinCtrl *dlrate = CastChild(IDC_MAXDOWN, wxSpinCtrl);

		if (event.GetPosition() < 4) {
			if ((event.GetPosition() * 3 < dlrate->GetValue()) ||
				(dlrate->GetValue() == (int)UNLIMITED)) {
				dlrate->SetValue(event.GetPosition() * 3);
			}
		} else if (event.GetPosition() < 10) {
			if ((event.GetPosition() * 4 < dlrate->GetValue()) ||
				(dlrate->GetValue() == (int)UNLIMITED)) {
				dlrate->SetValue(event.GetPosition() * 4);
			}
		}
	}
	SyncBandwidthLimitSliders(this);
	UpdateExtraUploadSlotsControls();
}

void PrefsUnifiedDlg::OnTCPClientPortChange(wxSpinEvent &WXUNUSED(event))
{
	const wxCheckBox *ed2kBox = CastChild(IDC_NETWORKED2K, wxCheckBox);
	const bool ed2k = !ed2kBox || ed2kBox->GetValue();
	CastChild(ID_TEXT_CLIENT_UDP_PORT, wxStaticText)
		->SetLabel(ed2k ? (wxString() << (CastChild(IDC_PORT, wxSpinCtrl)->GetValue() + 3))
				: wxString(_("disabled")));
	RefreshPreferencesPage(FindWindow(ID_TEXT_CLIENT_UDP_PORT));
}

void PrefsUnifiedDlg::OnUserEventSelected(wxListEvent &event)
{
	for (unsigned int i = 0; i < CUserEvents::GetCount(); ++i) {
		IDC_PREFS_EVENTS_PAGE->Hide(i + 1);
	}

	IDC_PREFS_EVENTS_PAGE->Show(
		(event.GetData() - USEREVENTS_FIRST_ID) / USEREVENTS_IDS_PER_EVENT + 1, true);

	RefreshPreferencesPage(IDC_PREFS_EVENTS_PAGE->GetContainingWindow());

	event.Skip();
}

void PrefsUnifiedDlg::CreateEventPanels(const int idx, const wxString &vars, wxWindow *parent)
{
	wxStaticBox *item8 = new wxStaticBox(parent,
		-1,
		CFormat(_("Execute command on '%s' event")) %
			wxGetTranslation(
				CUserEvents::GetDisplayName(static_cast<enum CUserEvents::EventType>(idx))));
	wxStaticBoxSizer *item7 = new wxStaticBoxSizer(item8, wxVERTICAL);

	wxCheckBox *item9 = new wxCheckBox(parent,
		USEREVENTS_FIRST_ID + idx * USEREVENTS_IDS_PER_EVENT + 1,
		_("Enable command execution on core"),
		wxDefaultPosition,
		wxDefaultSize,
		0);
	item7->Add(item9, wxSizerFlags().CenterVertical().Border(wxLEFT | wxRIGHT, 5));

	wxFlexGridSizer *item10 = new wxFlexGridSizer(3, 0, 0);
	item10->AddGrowableCol(2);

	item10->Add(20, 20, wxSizerFlags().Center());

	wxStaticText *item11 =
		new wxStaticText(parent, -1, _("Core command:"), wxDefaultPosition, wxDefaultSize, 0);
	item10->Add(item11, wxSizerFlags().Center().Border(wxALL, 5));

	wxTextCtrl *item12 = new wxTextCtrl(parent,
		USEREVENTS_FIRST_ID + idx * USEREVENTS_IDS_PER_EVENT + 2,
		"",
		wxDefaultPosition,
		wxDefaultSize,
		0);
	item12->Enable(CUserEvents::IsCoreCommandEnabled(static_cast<enum CUserEvents::EventType>(idx)));
	item10->Add(item12, wxSizerFlags().Expand().CenterVertical().Border(wxALL, 5));

	item7->Add(item10, wxSizerFlags().Expand().CenterVertical().Border(wxALL, 0));

	wxCheckBox *item14 = new wxCheckBox(parent,
		USEREVENTS_FIRST_ID + idx * USEREVENTS_IDS_PER_EVENT + 3,
		_("Enable command execution on GUI"),
		wxDefaultPosition,
		wxDefaultSize,
		0);
	item7->Add(item14, wxSizerFlags().CenterVertical().Border(wxLEFT | wxRIGHT, 5));

	wxFlexGridSizer *item15 = new wxFlexGridSizer(3, 0, 0);
	item15->AddGrowableCol(2);

	item15->Add(20, 20, wxSizerFlags().Center());

	wxStaticText *item16 =
		new wxStaticText(parent, -1, _("GUI command:"), wxDefaultPosition, wxDefaultSize, 0);
	item15->Add(item16, wxSizerFlags().Center().Border(wxALL, 5));

	wxTextCtrl *item17 = new wxTextCtrl(parent,
		USEREVENTS_FIRST_ID + idx * USEREVENTS_IDS_PER_EVENT + 4,
		"",
		wxDefaultPosition,
		wxDefaultSize,
		0);
	item17->Enable(CUserEvents::IsGUICommandEnabled(static_cast<enum CUserEvents::EventType>(idx)));
	item15->Add(item17, wxSizerFlags().Expand().CenterVertical().Border(wxALL, 5));

	item7->Add(item15, wxSizerFlags().Expand().CenterVertical().Border(wxALL, 0));

#ifdef CLIENT_GUI
	item9->Disable();
	item12->Disable();
	if (idx != CUserEvents::NewChatSession && idx != CUserEvents::DownloadCompleted) {
		item14->Disable();
		item17->Disable();
	}
	item7->Add(
		new wxStaticText(parent,
			wxID_ANY,
			_("Core commands must be configured in the daemon's amule.conf.\n"
			  "Chat and observed download completions support GUI commands with a remote core.\n"
			  "Already completed downloads do not run commands at first sync or reconnect.")),
		wxSizerFlags().Border(wxALL, 5));
#endif

	wxStaticText *item13 = new wxStaticText(parent,
		-1,
		_("The following variables will be replaced:") + vars,
		wxDefaultPosition,
		wxDefaultSize,
		0);
	item7->Add(item13, wxSizerFlags().Expand().CenterVertical().Border(wxALL, 5));

	IDC_PREFS_EVENTS_PAGE->Add(item7, wxSizerFlags().Expand().CenterVertical().Border(wxALL, 5));

	IDC_PREFS_EVENTS_PAGE->Hide(idx + 1);
	RefreshPreferencesPage(parent);
}

namespace
{

// Hard-coded list of paths that look like obvious "did you really mean to share this?"
// candidates. Matched by IsSensitiveSharePath as either the exact path or a strict
// descendant (separator-boundary aware), so e.g. ~/Documents/Tax2024 is flagged because
// ~/Documents is on the list. Empty list entries are skipped.
//
// This is not meant to be exhaustive -- its job is to catch the most common "accidental
// right-click" cases (issue #592) by raising a confirmation dialog, not to be a privacy
// boundary. Users can always say "Yes I really do want this" and proceed.
wxArrayString BuildSensitivePathList()
{
	wxArrayString out;

	auto pushIfNotEmpty = [&out](const wxString &s) {
		if (!s.IsEmpty()) {
			out.Add(s);
		}
	};

	const wxString home = wxGetUserHome();
	pushIfNotEmpty(home);
	if (!home.IsEmpty()) {
		const wxChar sep = wxFileName::GetPathSeparator();
		pushIfNotEmpty(home + sep + "Documents");
		pushIfNotEmpty(home + sep + "Desktop");
		pushIfNotEmpty(home + sep + "Pictures");
		pushIfNotEmpty(home + sep + "Library"); // macOS
		pushIfNotEmpty(home + sep + "AppData"); // Windows
		pushIfNotEmpty(home + sep + ".aMule");
		pushIfNotEmpty(home + sep + ".config");
		pushIfNotEmpty(home + sep + ".ssh");
		pushIfNotEmpty(home + sep + ".gnupg");
	}

#ifdef __WINDOWS__
	pushIfNotEmpty("C:\\Windows");
	pushIfNotEmpty("C:\\Program Files");
	pushIfNotEmpty("C:\\Program Files (x86)");
	pushIfNotEmpty("C:\\ProgramData");
	pushIfNotEmpty("C:\\Users"); // parent of every user's home
#else
	pushIfNotEmpty("/");
	pushIfNotEmpty("/etc");
	pushIfNotEmpty("/var");
	pushIfNotEmpty("/tmp");
	pushIfNotEmpty("/boot");
	pushIfNotEmpty("/usr");
	pushIfNotEmpty("/home");         // parent of every user's home on Linux
	pushIfNotEmpty("/root");         // root user's home on Linux
	pushIfNotEmpty("/Applications"); // macOS
	pushIfNotEmpty("/System");       // macOS
	pushIfNotEmpty("/Users");        // parent of every user's home on macOS
#endif

	return out;
}

bool IsSensitiveSharePath(const CPath &path)
{
	static const wxArrayString sensitive = BuildSensitivePathList();
	const wxString raw = path.GetRaw();
#ifdef __WINDOWS__
	if (SensitiveShareSelection::IsWindowsDriveRoot(raw)) {
		return true;
	}
#endif
	const wxChar sep = wxFileName::GetPathSeparator();
	for (size_t i = 0; i < sensitive.GetCount(); ++i) {
		const wxString &root = sensitive[i];
		if (raw == root) {
			return true;
		}
		// Prefix match with a separator boundary so /home does not also flag /home2 or
		// /homework. Filesystem roots are exact-match only, otherwise every
		// share would trip the confirmation. The other roots also match their
		// descendants (drive roots are handled separately above).
		if (root.length() >= 4 && raw.length() > root.length() && raw.StartsWith(root) &&
			(root.Last() == sep || raw[root.length()] == sep)) {
			return true;
		}
	}
	return false;
}

} // namespace

PrefsUnifiedDlg::SharedDirsCommitResult PrefsUnifiedDlg::CommitSharedDirsWithProgress()
{
#ifdef CLIENT_GUI
	// Nothing to send unless the user actually edited the list -- the same condition the
	// monolithic branch below gets from HasChanged, and not merely an optimisation.
	// PopulateSharedDirsList() fills the editor from glob_prefs, which is still empty in
	// the window between connecting and the first GET_SHARED_DIRS reply landing. Confirming
	// the dialog inside that window would harvest an empty editor and instruct the daemon
	// to share nothing, since SendSharedDirsToRemote() declines only for a daemon that
	// cannot do this at all.
	if (!m_sharedDirsDirty) {
		return SharedDirsCommitResult::NothingToCommit;
	}

	// The core owns the shared-folder files; we just hand it the roots. No local progress
	// dialog or rescan here -- the rescan happens daemon-side, and any path it refuses
	// comes back as a rejection we surface then.
	HarvestSharedDirsList();
	static_cast<CPreferencesRem *>(theApp->glob_prefs)->SendSharedDirsToRemote();
	m_sharedDirsDirty = false;
	return SharedDirsCommitResult::Committed;
#else
	if (!m_ShareSelector || !m_ShareSelector->HasChanged) {
		return SharedDirsCommitResult::NothingToCommit;
	}

	CDirectoryTreeCtrl::PathList explicitShares;
	CDirectoryTreeCtrl::PathList recursiveIntents;
	m_ShareSelector->GetSharedDirectories(&explicitShares);
	m_ShareSelector->GetRecursiveSharedDirectories(&recursiveIntents);

	// Strip entries that are descendants of a recursive root: the UI's right-click handler
	// populates m_lstShared with the already-rendered subtree as a side-effect of
	// MarkChildren (so the in-tree visual stays consistent), but those subdirs are not
	// "explicit" intent -- they are the recursive expansion. Without this filter they would
	// land in shareddir-explicit.dat and stick around as orphan pinned paths if the user
	// later removed the recursive marker externally (no DelSharesUnder cleanup runs outside
	// the UI). Filtering at the commit boundary keeps the canonical files semantically
	// clean.
	if (!recursiveIntents.empty()) {
		const wxChar sep = wxFileName::GetPathSeparator();
		auto isInsideRecursive = [&recursiveIntents, sep](const CPath &p) {
			const wxString target = p.GetRaw();
			for (const CPath &root : recursiveIntents) {
				const wxString r = root.GetRaw();
				if (r.IsEmpty()) {
					continue;
				}
				if (target == r) {
					return true;
				}
				if (target.length() > r.length() && target.StartsWith(r) &&
					(r.Last() == sep || target[r.length()] == sep)) {
					return true;
				}
			}
			return false;
		};
		CDirectoryTreeCtrl::PathList filtered;
		filtered.reserve(explicitShares.size());
		for (const CPath &p : explicitShares) {
			if (!isInsideRecursive(p)) {
				filtered.push_back(p);
			}
		}
		explicitShares.swap(filtered);
	}

	// Same confirmation for both modes, before persisting a selection or
	// starting the recursive walk/reload. Keep the existing recursive checks.
	std::vector<CPath> sensitiveRecursive;
	for (const CPath &path : recursiveIntents) {
		if (IsSensitiveSharePath(path)) {
			sensitiveRecursive.push_back(path);
		}
	}
#ifdef __WINDOWS__
	constexpr wxPathFormat format = wxPATH_DOS;
#else
	constexpr wxPathFormat format = wxPATH_UNIX;
#endif
	const wxString homeKey = SensitiveShareSelection::DirectoryKey(wxGetHomeDir(), format);
	std::set<wxString> saved;
	for (const auto *paths : { &theApp->glob_prefs->shareddir_explicit_list,
		     &theApp->glob_prefs->shareddir_recursive_list }) {
		for (const CPath &path : *paths) {
			saved.insert(SensitiveShareSelection::DirectoryKey(path.GetRaw(), format));
		}
	}
	std::vector<CPath> sensitiveExplicit;
	for (const CPath &path : explicitShares) {
		if (SensitiveShareSelection::NeedsConfirmation(path.GetRaw(), homeKey, saved, format)) {
			sensitiveExplicit.push_back(path);
		}
	}
	if (!sensitiveRecursive.empty() || !sensitiveExplicit.empty()) {
		wxString msg = _("The following folders look like system or sensitive locations:\n\n");
		auto append = [&](const wxString &label, const std::vector<CPath> &paths) {
			if (!paths.empty()) {
				msg += label + "\n";
				for (const CPath &path : paths) {
					msg += "  " + path.GetPrintable() + "\n";
				}
				msg += "\n";
			}
		};
		append(_("Folders and their subfolders:"), sensitiveRecursive);
		append(_("Folders only (without subfolders):"), sensitiveExplicit);
		msg += _("Files in these folders may become available to other users on the eD2k/Kad "
			 "networks. Do you want to continue?");
		const int rv = theApp->ShowAlert(
			msg, _("Confirm shared folders"), wxICON_QUESTION | wxYES_NO | wxNO_DEFAULT, this);
		if (rv != wxYES) {
			return SharedDirsCommitResult::CancelledByUser;
		}
	}

	// Snapshot the current shared-dirs state so we can restore it atomically if the user
	// cancels at any phase (expansion or reload). Cancel means "leave my saved state alone"
	// -- we do not persist a half-committed list to disk. All three lists are captured: the
	// explicit/recursive intent SaveSharedFolders persists, plus the runtime union.
	const CDirectoryTreeCtrl::PathList originalShares = theApp->glob_prefs->shareddir_list;
	const CDirectoryTreeCtrl::PathList originalExplicit = theApp->glob_prefs->shareddir_explicit_list;
	const CDirectoryTreeCtrl::PathList originalRecursive = theApp->glob_prefs->shareddir_recursive_list;

	// One progress dialog covers both phases: the optional recursive expansion, plus the
	// always-present Reload phase. Even a single double-click add of one folder still
	// triggers a full Reload of CSharedFileList, which on a large library (200k+ files)
	// freezes the UI for a couple of minutes -- so the progress UI applies regardless of
	// whether expansion preceded it. The dialog auto-hides on Update(100), so on small
	// libraries where Reload finishes in milliseconds it just flashes briefly.
	//
	// The initial body text reflects which phase will run first: if there is a recursive
	// intent we start in the expansion walk, if not we go straight into the file-list
	// Reload.
	const wxString initialBody = recursiveIntents.empty() ? _("Reloading shared files...")
							      : _("Scanning for subdirectories...");
	// Held by pointer so it can be destroyed before the rollback below rather than at end
	// of scope. wxPD_APP_MODAL keeps its disabler until destruction, so raising the
	// rollback's dialog while this one is merely hidden would stack two app-modal dialogs
	// -- the misbehaviour CatDialog.cpp:197-202 documents avoiding.
	auto progress = std::make_unique<wxProgressDialog>(_("Updating shared folders"),
		initialBody,
		/*maximum=*/100,
		this,
		wxPD_CAN_ABORT | wxPD_APP_MODAL | wxPD_AUTO_HIDE);

	CDirectoryTreeCtrl::PathList finalShares = explicitShares;

	// ----- Phase 1: optional recursive expansion ---------------------
	//
	// Pass `this` as the event owner so progress and done events flow back into our event
	// handlers below -- keeping the GTK main loop alive during the walk, which in turn
	// keeps the Cancel button on the progress dialog responsive. A pure polling loop with
	// wxMilliSleep+Yield works on Cocoa but starves GTK's event queue and makes the whole
	// UI feel frozen.
	if (!recursiveIntents.empty()) {
		CSharedDirsApplyTask task(explicitShares, recursiveIntents, this);
		if (task.Create() != wxTHREAD_NO_ERROR || task.Run() != wxTHREAD_NO_ERROR) {
			// Worker could not start. Fall back to the explicit list (no recursion) so the
			// user at least gets the non-recursive part of their selection saved.
			finalShares = explicitShares;
		} else {
			bool done = false;
			bool userCancelled = false;
			auto onProgress = [&](wxThreadEvent &ev) {
				const wxString status = CFormat(_("Scanned %u directories...")) %
							static_cast<unsigned>(ev.GetInt());
				if (!progress->Pulse(status)) {
					task.Cancel(); // wxThread::Delete joins the worker
					userCancelled = true;
					done = true;
				}
			};
			auto onDone = [&](wxThreadEvent &ev) {
				userCancelled = userCancelled || (ev.GetInt() != 0);
				done = true;
			};
			Bind(wxEVT_SHARED_DIRS_APPLY_PROGRESS, onProgress);
			Bind(wxEVT_SHARED_DIRS_APPLY_DONE, onDone);

			while (!done) {
				wxTheApp->Yield(/*onlyIfNeeded=*/false);
			}

			Unbind(wxEVT_SHARED_DIRS_APPLY_PROGRESS, onProgress);
			Unbind(wxEVT_SHARED_DIRS_APPLY_DONE, onDone);
			task.Wait();

			if (userCancelled || task.WasCancelled()) {
				// shareddir_list was never touched yet -- nothing to
				// roll back.
				progress->Update(100);
				return SharedDirsCommitResult::CancelledByUser;
			}
			finalShares = task.GetExpandedShares();
		}
	}

	// ----- Phase 2: persist + reload --------------------------------
	//
	// Update all three lists on the Preferences instance and persist the intent to disk
	// *before* invoking Reload(): FindSharedFiles starts by calling ReloadSharedFolders()
	// which re-reads from disk, so the in-memory state alone is not enough.
	// shareddir-explicit.dat and shareddir-recursive.dat record the user's intent
	// (non-recursive vs recursive roots); the union is finalShares from the apply walk.
	theApp->glob_prefs->shareddir_explicit_list = explicitShares;
	theApp->glob_prefs->shareddir_recursive_list = recursiveIntents;
	theApp->glob_prefs->shareddir_list = finalShares;
	theApp->glob_prefs->SaveSharedFolders();

	bool reloadAborted = false;
	// Its own lambda rather than ReloadSharedFilesWithProgress(): this path is the one
	// caller that *can* offer cancel, because it keeps the previous directory list to
	// re-walk against on abort. The wording is shared so the two cannot drift.
	auto reloadYield = [&progress, &reloadAborted](size_t filesScanned) -> bool {
		if (!progress->Pulse(SharedFilesScannedMessage(filesScanned))) {
			reloadAborted = true;
			return false;
		}
		return true;
	};

	const bool reloadOk = theApp->sharedfiles->Reload(reloadYield);
	progress->Update(100);
	// Gone before the rollback runs, for the modality reason above and because
	// wxProgressDialog latches its cancelled state: on the path that matters here the user
	// has just cancelled, so anything reusing this dialog would get false from its first
	// Pulse(), abort the rollback walk and leave the share list a mix of the two lists.
	progress.reset();

	if (!reloadOk || reloadAborted) {
		// Roll back: both the in-memory state and the on-disk files (shareddir-explicit.dat +
		// shareddir-recursive.dat) have to be reverted. The in-memory
		// shared-file map is a mix of the old and the new list, so rebuild it from the
		// restored list.
		//
		// Through the shared helper rather than a bare Reload(): this walk is the same size as
		// the one just cancelled, and the user got here *because* that one was taking too long.
		// A no-yield Reload freezes the window with the dialog already hidden -- no repaint, no
		// progress, no explanation, on the one path where the user has already said they were
		// tired of waiting.
		//
		// The helper is also the right shape, not merely the convenient one: it offers no
		// cancel, which is what a rollback needs: an aborted walk would leave the share list a
		// mix again, and there is no earlier list left to fall back to.
		theApp->glob_prefs->shareddir_list = originalShares;
		theApp->glob_prefs->shareddir_explicit_list = originalExplicit;
		theApp->glob_prefs->shareddir_recursive_list = originalRecursive;
		theApp->glob_prefs->SaveSharedFolders();
		ReloadSharedFilesWithProgress(this);
		return SharedDirsCommitResult::CancelledByUser;
	}

	return SharedDirsCommitResult::Committed;
#endif // CLIENT_GUI
}
#ifdef CLIENT_GUI

void PrefsUnifiedDlg::RefreshSharedDirsIfOpen()
{
	if (s_openPrefsDlg == nullptr) {
		return;
	}
	// The daemon's list is here, so the editor may be edited from now on. Set
	// before the repaint below, which reads it to enable the controls.
	s_openPrefsDlg->m_sharedDirsLoaded = true;
	// Never repaint over uncommitted edits: the reply may land after the user has already
	// started adding rows. That can no longer happen before the first reply -- the controls
	// were disabled until this point -- so what this protects is an edit made after one
	// reply against a later one.
	if (!s_openPrefsDlg->m_sharedDirsDirty) {
		s_openPrefsDlg->PopulateSharedDirsList();
	}
}

namespace
{

/**
 * Puts `path` in a list row: `col` shows it, and the row remembers which entry of
 * `store` it actually is.
 *
 * The indirection is the point. A list cell holds display text, and CPath's display
 * form is not the path: GetPrintable() renders the name for a human, which on macOS
 * means the NFD-normalised form wxConvFileName produces, while the filesystem form
 * keeps whatever composition it was given. So "/Motorhead" comes back out of a cell
 * decomposed -- same characters, different bytes -- and a decomposed path does not
 * resolve on a byte-exact filesystem, which is what a Linux daemon has and what an
 * SMB/NFS mount generally presents. Rebuilding a CPath from cell text is therefore
 * not a round trip, and no caller here should do it.
 *
 * The index is stored one-based so that wxListCtrl's default item data of 0 reads as
 * "no path recorded" instead of silently aliasing the first entry.
 */
void SetListRowPath(wxListCtrl *list, long row, int col, const CPath &path, std::vector<CPath> &store)
{
	store.push_back(path);
	list->SetItem(row, col, path.GetPrintable());
	list->SetItemData(row, static_cast<long>(store.size()));
}

/** The path SetListRowPath() recorded for `row`. */
CPath GetListRowPath(wxListCtrl *list, long row, const std::vector<CPath> &store)
{
	const size_t stored = static_cast<size_t>(list->GetItemData(row));
	if (stored == 0 || stored > store.size()) {
		// Every row is created through SetListRowPath(), so this is a bug in
		// the caller rather than a state a user can reach.
		wxFAIL_MSG("List row has no recorded path");
		return CPath();
	}
	return store[stored - 1];
}

} // namespace

void PrefsUnifiedDlg::PopulateSharedDirsList()
{
	wxListCtrl *list = CastChild(IDC_SHAREDDIRS_LIST, wxListCtrl);
	if (list == nullptr) {
		return;
	}
	if (list->GetColumnCount() == 0) {
		list->InsertColumn(0, _("Shared folder"), wxLIST_FORMAT_LEFT, 320);
		list->InsertColumn(1, _("Recursive"), wxLIST_FORMAT_LEFT, 90);
	}
	list->DeleteAllItems();
	m_sharedDirRowPaths.clear();

	const bool supported =
		theApp->m_connect != nullptr && theApp->m_connect->ServerSupportsSharedDirsConfig();
	// An older core can neither report nor accept these, so leave the editor inert rather
	// than implying an edit here would reach it. Editable only once the daemon's own list
	// is on screen: editing before then sets m_sharedDirsDirty, which makes the arriving
	// reply be discarded to protect the edit, and OK would then replace the daemon's shares
	// with a list assembled without them.
	const bool editable = supported && m_sharedDirsLoaded;
	FindWindow(IDC_SHAREDDIR_PATH)->Enable(editable);
	FindWindow(IDC_SHAREDDIR_RECURSIVE)->Enable(editable);
	FindWindow(IDC_SHAREDDIR_ADD)->Enable(editable);
	FindWindow(IDC_SHAREDDIR_REMOVE)->Enable(editable);
	if (!supported) {
		return;
	}

	long row = 0;
	for (const CPath &dir : theApp->glob_prefs->shareddir_explicit_list) {
		list->InsertItem(row, wxEmptyString);
		SetListRowPath(list, row, 0, dir, m_sharedDirRowPaths);
		list->SetItem(row, 1, wxEmptyString);
		++row;
	}
	for (const CPath &dir : theApp->glob_prefs->shareddir_recursive_list) {
		list->InsertItem(row, wxEmptyString);
		SetListRowPath(list, row, 0, dir, m_sharedDirRowPaths);
		list->SetItem(row, 1, _("Yes"));
		++row;
	}
}

void PrefsUnifiedDlg::HarvestSharedDirsList()
{
	wxListCtrl *list = CastChild(IDC_SHAREDDIRS_LIST, wxListCtrl);
	if (list == nullptr) {
		return;
	}
	CPreferences::PathList explicitDirs;
	CPreferences::PathList recursiveDirs;
	for (long row = 0; row < list->GetItemCount(); ++row) {
		// The recorded path, not the cell text -- see SetListRowPath().
		const CPath path = GetListRowPath(list, row, m_sharedDirRowPaths);
		if (!path.IsOk()) {
			// GetListRowPath() asserts on this, but the assert is debug-only and an empty
			// root would go to the daemon as an empty EC_TAG_SHAREDDIR. Drop the row
			// instead.
			continue;
		}
		wxListItem field;
		field.SetId(row);
		field.SetColumn(1);
		field.SetMask(wxLIST_MASK_TEXT);
		list->GetItem(field);
		if (field.GetText().IsEmpty()) {
			explicitDirs.push_back(path);
		} else {
			recursiveDirs.push_back(path);
		}
	}
	theApp->glob_prefs->shareddir_explicit_list = explicitDirs;
	theApp->glob_prefs->shareddir_recursive_list = recursiveDirs;
}

void PrefsUnifiedDlg::OnSharedDirAdd(wxCommandEvent &WXUNUSED(evt))
{
	wxTextCtrl *pathCtrl = CastChild(IDC_SHAREDDIR_PATH, wxTextCtrl);
	wxListCtrl *list = CastChild(IDC_SHAREDDIRS_LIST, wxListCtrl);
	if (pathCtrl == nullptr || list == nullptr) {
		return;
	}
	const wxString path = pathCtrl->GetValue().Strip(wxString::both);
	if (path.IsEmpty()) {
		return;
	}
	// The path names a folder on the *core's* machine, so it can't be checked
	// here; the core validates on apply and reports anything it refuses.
	const CPath newPath(path);
	// Compared as paths rather than as cell text: the cells show the display form, which
	// does not always match what was typed (see SetListRowPath), so a text compare can miss
	// a duplicate.
	for (long row = 0; row < list->GetItemCount(); ++row) {
		if (GetListRowPath(list, row, m_sharedDirRowPaths) == newPath) {
			return; // already listed
		}
	}
	const bool recursive = CastChild(IDC_SHAREDDIR_RECURSIVE, wxCheckBox)->GetValue();
	const long row = list->InsertItem(list->GetItemCount(), wxEmptyString);
	SetListRowPath(list, row, 0, newPath, m_sharedDirRowPaths);
	list->SetItem(row, 1, recursive ? _("Yes") : wxString(wxEmptyString));
	pathCtrl->Clear();
	m_sharedDirsDirty = true;
}

void PrefsUnifiedDlg::OnSharedDirRemove(wxCommandEvent &WXUNUSED(evt))
{
	wxListCtrl *list = CastChild(IDC_SHAREDDIRS_LIST, wxListCtrl);
	if (list == nullptr) {
		return;
	}
	const long sel = list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	if (sel != -1) {
		list->DeleteItem(sel);
		m_sharedDirsDirty = true;
	}
}

void PrefsUnifiedDlg::PopulatePathMappingList()
{
	wxListCtrl *list = CastChild(IDC_PATHMAP_LIST, wxListCtrl);
	if (list == nullptr) {
		return;
	}
	if (list->GetColumnCount() == 0) {
		list->InsertColumn(0, _("Remote prefix"), wxLIST_FORMAT_LEFT, 220);
		list->InsertColumn(1, _("Local prefix"), wxLIST_FORMAT_LEFT, 220);
	}
	list->DeleteAllItems();
	m_pathMappingRowPaths.clear();

	long row = 0;
	for (const CPreferences::PathMapping &mapping : theApp->glob_prefs->GetPathMappings()) {
		list->InsertItem(row, mapping.remotePrefix);
		SetListRowPath(list, row, 1, mapping.localPrefix, m_pathMappingRowPaths);
		++row;
	}

	if (auto *hint = dynamic_cast<WrappingStaticText *>(FindWindow(IDC_PATHMAP_HINT))) {
		hint->SetLayoutCallback([hint] { RefreshPreferencesPage(hint); });
	}
}

void PrefsUnifiedDlg::HarvestPathMappingList()
{
	wxListCtrl *list = CastChild(IDC_PATHMAP_LIST, wxListCtrl);
	if (list == nullptr) {
		return;
	}
	CPreferences::PathMappingList mappings;
	for (long row = 0; row < list->GetItemCount(); ++row) {
		CPreferences::PathMapping mapping;
		// The daemon's path, in the daemon's own OS convention -- never a
		// CPath (see Preferences.h), so the cell text already round-trips.
		mapping.remotePrefix = list->GetItemText(row);
		mapping.localPrefix = GetListRowPath(list, row, m_pathMappingRowPaths);
		mappings.push_back(mapping);
	}
	theApp->glob_prefs->SetPathMappings(mappings);
}

void PrefsUnifiedDlg::OnPathMappingAdd(wxCommandEvent &WXUNUSED(evt))
{
	wxTextCtrl *remoteCtrl = CastChild(IDC_PATHMAP_REMOTE, wxTextCtrl);
	wxTextCtrl *localCtrl = CastChild(IDC_PATHMAP_LOCAL, wxTextCtrl);
	wxListCtrl *list = CastChild(IDC_PATHMAP_LIST, wxListCtrl);
	if (remoteCtrl == nullptr || localCtrl == nullptr || list == nullptr) {
		return;
	}
	// Stripped here, at entry, rather than only where ApplyPathMapping() substitutes: a
	// trailing separator on the remote prefix silently corrupts every path it maps
	// (StartsWith() still matches, but the join then runs the two halves together with
	// nothing between them). TrimRemotePrefix() rather than StripSeparators() for the
	// remote side: the prefix is the daemon's, and its convention is not this host's.
	const wxString remote = CPreferences::TrimRemotePrefix(remoteCtrl->GetValue().Strip(wxString::both));
	const wxString local =
		StripSeparators(localCtrl->GetValue().Strip(wxString::both), wxString::trailing);
	if (remote.IsEmpty() || local.IsEmpty()) {
		theApp->ShowAlert(
			_("Both the remote and local prefix must be filled in."), _("Path Mappings"), wxOK);
		return;
	}
	for (long row = 0; row < list->GetItemCount(); ++row) {
		if (list->GetItemText(row) == remote) {
			theApp->ShowAlert(
				_("This remote prefix is already mapped."), _("Path Mappings"), wxOK);
			return;
		}
	}
	const long row = list->InsertItem(list->GetItemCount(), remote);
	SetListRowPath(list, row, 1, CPath(local), m_pathMappingRowPaths);
	remoteCtrl->Clear();
	localCtrl->Clear();
}

void PrefsUnifiedDlg::OnPathMappingRemove(wxCommandEvent &WXUNUSED(evt))
{
	wxListCtrl *list = CastChild(IDC_PATHMAP_LIST, wxListCtrl);
	if (list == nullptr) {
		return;
	}
	const long sel = list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	if (sel != -1) {
		list->DeleteItem(sel);
	}
}

void PrefsUnifiedDlg::OnPathMappingBrowse(wxCommandEvent &WXUNUSED(evt))
{
	wxTextCtrl *localCtrl = CastChild(IDC_PATHMAP_LOCAL, wxTextCtrl);
	if (localCtrl == nullptr) {
		return;
	}
	wxDirDialog dlg(this, _("Choose the local folder"), localCtrl->GetValue());

	const CModalEventPump pump;

	if (dlg.ShowModal() == wxID_OK) {
		localCtrl->SetValue(dlg.GetPath());
	}
}

#endif // CLIENT_GUI

void PrefsUnifiedDlg::PopulateAllowedRootsList()
{
	wxListBox *list = CastChild(IDC_ALLOWED_ROOTS_LIST, wxListBox);
	if (list == nullptr) {
		// The list exists on only one of the two builds (read-only Directories page on the
		// remote GUI, editable Remote Controls page on monolithic amule); no-op otherwise.
		return;
	}
	list->Clear();
	// Store the raw path as the item string so it round-trips on harvest; for the usual clean
	// absolute roots the raw form reads the same as the printable one.
	for (const CPath &root : theApp->glob_prefs->allowed_remote_dir_roots) {
		list->Append(root.GetRaw());
	}
}

#ifndef CLIENT_GUI
void PrefsUnifiedDlg::HarvestAllowedRootsList()
{
	wxListBox *list = CastChild(IDC_ALLOWED_ROOTS_LIST, wxListBox);
	if (list == nullptr) {
		return;
	}
	CPreferences::PathList roots;
	const unsigned int count = list->GetCount();
	for (unsigned int i = 0; i < count; ++i) {
		const CPath root(list->GetString(i));
		if (root.IsOk()) {
			roots.push_back(root);
		}
	}
	theApp->glob_prefs->allowed_remote_dir_roots = roots;
}

void PrefsUnifiedDlg::OnAllowedRootAdd(wxCommandEvent &WXUNUSED(evt))
{
	wxTextCtrl *pathCtrl = CastChild(IDC_ALLOWED_ROOT_PATH, wxTextCtrl);
	wxListBox *list = CastChild(IDC_ALLOWED_ROOTS_LIST, wxListBox);
	if (pathCtrl == nullptr || list == nullptr) {
		return;
	}
	const wxString path = pathCtrl->GetValue().Strip(wxString::both);
	if (path.IsEmpty()) {
		return;
	}
	// A root must be absolute: a relative one resolves against the daemon's working directory, so
	// the core drops it on load. Refuse it here too rather than store a line that will be ignored.
	if (!wxFileName(path).IsAbsolute()) {
		theApp->ShowAlert(
			_("Please enter an absolute path. A relative path would be resolved against "
			  "the daemon's working directory, so it is not accepted."),
			_("Allowed folders for remote clients"),
			wxOK | wxICON_EXCLAMATION,
			this);
		return;
	}
	const CPath newRoot(path);
	for (unsigned int i = 0; i < list->GetCount(); ++i) {
		if (CPath(list->GetString(i)) == newRoot) {
			return; // already listed
		}
	}
	list->Append(newRoot.GetRaw());
	pathCtrl->Clear();
}

void PrefsUnifiedDlg::OnAllowedRootRemove(wxCommandEvent &WXUNUSED(evt))
{
	wxListBox *list = CastChild(IDC_ALLOWED_ROOTS_LIST, wxListBox);
	if (list == nullptr) {
		return;
	}
	const int sel = list->GetSelection();
	if (sel != wxNOT_FOUND) {
		list->Delete(static_cast<unsigned int>(sel));
	}
}

void PrefsUnifiedDlg::OnAllowedRootBrowse(wxCommandEvent &WXUNUSED(evt))
{
	wxTextCtrl *pathCtrl = CastChild(IDC_ALLOWED_ROOT_PATH, wxTextCtrl);
	if (pathCtrl == nullptr) {
		return;
	}
	const CModalEventPump pump;

	const wxString dir = wxDirSelector(_("Choose a folder remote clients may use"),
		pathCtrl->GetValue(),
		wxDD_DEFAULT_STYLE,
		wxDefaultPosition,
		this);
	if (!dir.IsEmpty()) {
		pathCtrl->SetValue(dir);
	}
}
#endif

void PrefsUnifiedDlg::EndSharedDirsSession()
{
#ifdef CLIENT_GUI
	m_sharedDirsDirty = false;
#else
	if (m_ShareSelector != nullptr) {
		m_ShareSelector->HasChanged = false;
	}
#endif
}

void PrefsUnifiedDlg::PrepareSharedDirsForSession()
{
#ifndef CLIENT_GUI
	// TransferToWindow() has already refreshed the tree's backing maps from glob_prefs by
	// the time we run, so the model is never the stale part. The view is: marks below the
	// root's immediate children are applied when a node is created, so anything already
	// expanded keeps the marks it was built with. Rebuild only when the roots have actually
	// moved since the paint, since rebuilding collapses the tree and re-scans the drives.
	if (m_ShareSelector == nullptr || m_ShareSelector->HasChanged) {
		// Edits pending in this session; leave them be.
		return;
	}
	if (m_ShareSelector->NeedsRepaintFor(theApp->glob_prefs->shareddir_explicit_list,
		    theApp->glob_prefs->shareddir_recursive_list)) {
		m_ShareSelector->Rebuild();
	}
#endif
}

// File_checked_for_headers
