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

#include <wx/archive.h>
#include <wx/display.h>
#include <wx/config.h>   // Do_not_auto_remove (MacOS 10.3, wx 2.7)
#include <wx/confbase.h> // Do_not_auto_remove (MacOS 10.3, wx 2.7)
#include <wx/html/htmlwin.h>
#include <wx/checkbox.h> // Needed for wxCheckBox (version popup)
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/combo.h>    // Needed for wxComboCtrl
#include <wx/mimetype.h> // Do_not_auto_remove (win32)
#include <wx/statbmp.h>  // Needed for wxStaticBitmap (version popup)
#include <wx/stattext.h>
#include <wx/stdpaths.h>
#include <wx/textfile.h> // Do_not_auto_remove (win32)
#include <wx/tokenzr.h>
#include <wx/wfstream.h>
#include <wx/zipstrm.h>
#include <wx/sysopt.h>
#include <wx/wupdlock.h> // Needed for wxWindowUpdateLocker
#include <wx/utils.h>    // Needed for wxFindWindowAtPoint

#include <common/EventIDs.h>

#include "config.h"   // Needed for GITDATE, PACKAGE, VERSION
#include "amuleDlg.h" // Interface declarations.
#include "TransferRateLabel.h"
#include "AutostartManager.h" // Needed for AutostartManager::RequestFlatpakBackground

#include <common/Format.h>    // Needed for CFormat
#include "AboutDialog.h"      // Needed for CAboutDlg
#include "amule.h"            // Needed for theApp
#include "AppImageEnv.h"      // Needed for GetSanitizedExecEnv
#include "ExternalCommand.h"  // Needed for WithAbsoluteProgram
#include "ChatWnd.h"          // Needed for CChatWnd
#include "ClientsWnd.h"       // Needed for CClientsWnd
#include "SourceListCtrl.h"   // Needed for CSourceListCtrl
#include "DownloadListCtrl.h" // Needed for CDownloadListCtrl
#include "DownloadQueue.h"    // Needed for CDownloadQueue
#include "ClipboardLinkUi.h"
#include "ED2KLink.h"
#include "MagnetURI.h"
#include "PartFile.h"
#include "SharedFileList.h"
#include "KadDlg.h" // Needed for CKadDlg
#include "Logger.h"
#include "MuleTextCtrl.h" // Needed for CMuleTextCtrl (fast-links placeholder)
#include "MuleLogCtrl.h"  // Needed for CMuleLogCtrl (the log/server-info panes)
#include "MuleTrayIcon.h"
#include "BandwidthRateConversion.h"
#include "muuli_wdr.h"   // Needed for ID_BUTTON*
#include "Preferences.h" // Needed for CPreferences
#include "PrefsUnifiedDlg.h"
#include "SearchDlg.h"               // Needed for CSearchDlg
#include "Server.h"                  // Needed for CServer
#include "ServerConnect.h"           // Needed for CServerConnect
#include "ServerWnd.h"               // Needed for CServerWnd
#include "SharedFilesWnd.h"          // Needed for CSharedFilesWnd
#include "SharedFilesCtrl.h"         // Needed for CSharedFilesCtrl::UpdateFreeSpace
#include "SharedFilePeersListCtrl.h" // Needed for CSharedFilePeersListCtrl
#include "Statistics.h"              // Needed for theStats
#include "StatisticsDlg.h"           // Needed for CStatisticsDlg
#include "TerminationProcess.h"      // Needed for CTerminationProcess
#include "TransferWnd.h"             // Needed for CTransferWnd
#ifndef CLIENT_GUI
#include "PartFileConvertDlg.h"
#endif
#include "IPFilter.h"
#include "CamuleArtProvider.h" // Needed for CamuleArtProvider::MakeId
#include "CCtypeAsciiScope.h"  // Needed for locale-safe ASCII lowercasing of art ids

#include <wx/artprov.h>
#if defined(__WXGTK__) && !defined(__APPLE__)
#include <wx/dynlib.h>
#endif
#ifdef __WINDOWS__
#include <wx/msw/private.h> // Needed for wxGetInstance
#endif
#include <wx/bmpbndl.h>  // Needed for wxBitmapBundle
#include <wx/iconbndl.h> // Needed for wxIconBundle // Needed for wxArtProvider::GetIcon

#include "kademlia/kademlia/Kademlia.h"
#include "MuleVersion.h"    // Needed for GetMuleVersion(), GetShortMuleVersion()
#include "InfoGridDialog.h" // Needed for ShowInfoGridDialog

#ifdef ENABLE_IP2COUNTRY
#include "IP2Country.h" // Needed for IP2Country
#endif

#ifdef __WXMAC__
#include "MacAppHelper.h" // mac_set_accessory_mode
#endif

wxBEGIN_EVENT_TABLE(CamuleDlg, wxFrame)

	EVT_TOOL(ID_BUTTONNETWORKS, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_BUTTONSEARCH, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_BUTTONDOWNLOADS, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_BUTTONSHARED, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_BUTTONMESSAGES, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_BUTTONCLIENTS, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_BUTTONSTATISTICS, CamuleDlg::OnToolBarButton)
	EVT_TOOL(ID_ABOUT, CamuleDlg::OnAboutButton)

	EVT_TOOL(ID_BUTTONNEWPREFERENCES, CamuleDlg::OnPrefButton)
	EVT_TOOL(ID_BUTTONIMPORT, CamuleDlg::OnImportButton)

	// Alt+<letter> tab-switch shortcuts. On Windows/Linux these come from the
	// wxAcceleratorEntry table built in OnInit(); on macOS from real NSMenuItem key
	// equivalents (see the __WXMAC__ menu bar there), since a plain accelerator-table entry
	// on wxOSX only fires its wxEVT_MENU once per click-to-refocus. Either path lands here
	// as a wxEVT_MENU with the same button ID.
	EVT_MENU(ID_BUTTONNETWORKS, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONSEARCH, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONDOWNLOADS, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONSHARED, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONMESSAGES, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONCLIENTS, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONSTATISTICS, CamuleDlg::OnToolBarButton)
	EVT_MENU(ID_BUTTONNEWPREFERENCES, CamuleDlg::OnPrefButton)

	EVT_CLOSE(CamuleDlg::OnClose)
	EVT_ICONIZE(CamuleDlg::OnMinimize)
	EVT_SHOW(CamuleDlg::OnShow)

	EVT_BUTTON(ID_BUTTON_FAST, CamuleDlg::OnBnClickedFast)
	EVT_ACTIVATE(CamuleDlg::OnActivate)

	EVT_TIMER(ID_GUI_TIMER_EVENT, CamuleDlg::OnGUITimer)

	EVT_SIZE(CamuleDlg::OnMainGUISizeChange)
	EVT_IDLE(CamuleDlg::OnMainGUIIdle)
	EVT_MAXIMIZE(CamuleDlg::OnMainGUIMaximize)

	EVT_KEY_UP(CamuleDlg::OnKeyPressed)

	EVT_MENU(wxID_EXIT, CamuleDlg::OnExit)

wxEND_EVENT_TABLE()

#ifndef wxCLOSE_BOX
#define wxCLOSE_BOX 0
#endif

CamuleDlg::CamuleDlg(wxWindow *pParent, const wxString &title, wxPoint where, wxSize dlg_size)
: wxFrame(pParent,
	  -1,
	  title,
	  where,
	  dlg_size,
	  wxCAPTION | wxRESIZE_BORDER | wxSYSTEM_MENU | wxDIALOG_NO_PARENT | wxMINIMIZE_BOX | wxMAXIMIZE_BOX |
		  wxCLOSE_BOX,
	  "aMule")
, m_activewnd(NULL)
, m_transferwnd(NULL)
, m_serverwnd(NULL)
, m_sharedfileswnd(NULL)
, m_searchwnd(NULL)
, m_chatwnd(NULL)
, m_statisticswnd(NULL)
, m_kademliawnd(NULL)
, m_prefsDialog(NULL)
, m_srv_split_pos(0)
, m_prefsVisible(false)
, m_wndToolbar(NULL)
, m_wndTaskbarNotifier(NULL)
, m_hiddenTaskbarNotifier(nullptr)
, m_nActiveDialog(DT_NETWORKS_WND)
, m_is_safe_state(false)
, m_BlinkMessages(false)
, m_CurrentBlinkBitmap(Toolbar_Messages)
, m_last_iconizing(0)
, m_skinFileName()
, m_clientSkinNames(CLIENT_SKIN_SIZE)
{
	// Initialize skin names
	m_clientSkinNames[Client_Green_Smiley] = "Transfer";
	m_clientSkinNames[Client_Red_Smiley] = "Connecting";
	m_clientSkinNames[Client_Yellow_Smiley] = "OnQueue";
	m_clientSkinNames[Client_Grey_Smiley] = "A4AFNoNeededPartsQueueFull";
	m_clientSkinNames[Client_White_Smiley] = "StatusUnknown";
	m_clientSkinNames[Client_SecIdent_Smiley] = "SecIdent";
	m_clientSkinNames[Client_BadGuy_Smiley] = "BadGuy";
	m_clientSkinNames[Client_CreditsGrey_Smiley] = "CreditsGrey";
	m_clientSkinNames[Client_CreditsYellow_Smiley] = "CreditsYellow";
	m_clientSkinNames[Client_Upload_Smiley] = "Upload";
	m_clientSkinNames[Client_Friend_Smiley] = "Friend";
	m_clientSkinNames[Client_eMule_Smiley] = "eMule";
	m_clientSkinNames[Client_mlDonkey_Smiley] = "mlDonkey";
	m_clientSkinNames[Client_eDonkeyHybrid_Smiley] = "eDonkeyHybrid";
	m_clientSkinNames[Client_aMule_Smiley] = "aMule";
	m_clientSkinNames[Client_lphant_Smiley] = "lphant";
	m_clientSkinNames[Client_Shareaza_Smiley] = "Shareaza";
	m_clientSkinNames[Client_xMule_Smiley] = "xMule";
	m_clientSkinNames[Client_Unknown] = "Unknown";
	m_clientSkinNames[Client_InvalidRating_Smiley] = "InvalidRatingOnFile";
	m_clientSkinNames[Client_PoorRating_Smiley] = "PoorRatingOnFile";
	m_clientSkinNames[Client_GoodRating_Smiley] = "GoodRatingOnFile";
	m_clientSkinNames[Client_FairRating_Smiley] = "FairRatingOnFile";
	m_clientSkinNames[Client_ExcellentRating_Smiley] = "ExcellentRatingOnFile";
	m_clientSkinNames[Client_CommentOnly_Smiley] = "CommentOnly";
	m_clientSkinNames[Client_Encryption_Smiley] = "Encrypted";

	// wxWidgets send idle events to ALL WINDOWS by default... *SIGH*
	wxIdleEvent::SetMode(wxIDLE_PROCESS_SPECIFIED);
	SetExtraStyle(GetExtraStyle() | wxWS_EX_PROCESS_IDLE);
	wxUpdateUIEvent::SetMode(wxUPDATE_UI_PROCESS_SPECIFIED);
#ifndef WITH_LIBAYATANA_APPINDICATOR
	Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent &event) {
		event.Skip();
		if (m_wndTaskbarNotifier) {
			m_wndTaskbarNotifier->InvalidateForDPIChange();
		}
	});
#endif
	wxInitAllImageHandlers();
	Apply_Clients_Skin();

#ifdef __WINDOWS__
	wxSystemOptions::SetOption("msw.remap", 0);
#endif

#if !defined(__WXMAC__)
	// This crashes on Mac with wx 2.9. On Windows the wxICON macro resolves the icon from
	// the .rc resource bundle (see amule.rc), which already carries every size the window
	// manager might ask for.
#ifdef __WINDOWS__
	// The whole group from amule.rc, not one icon out of it. SetIcon() gives the window a
	// single image, and Windows then derives whichever of ICON_BIG / ICON_SMALL it was not
	// handed by scaling that one -- so one of the two is always resampled rather than read
	// from the size the .ico already carries.
	SetIcons(wxIconBundle("aMule", wxGetInstance()));
#else
	// Elsewhere the icon comes from CamuleArtProvider. A set of sizes rather than one, so the
	// taskbar, the alt-tab switcher and the window frame each get a rendering of their own
	// instead of scaling a single raster.
	wxIconBundle icons;
	const wxBitmapBundle logo = wxArtProvider::GetBitmapBundle("amule:amule");
	for (const int side : { 16, 24, 32, 48, 64, 128, 256 }) {
		const wxBitmap bitmap = logo.GetBitmap(wxSize(side, side));
		if (bitmap.IsOk()) {
			wxIcon icon;
			icon.CopyFromBitmap(bitmap);
			icons.AddIcon(icon);
		}
	}
	if (icons.IsEmpty()) {
		SetIcon(wxArtProvider::GetIcon("amule:amule"));
	} else {
		SetIcons(icons);
	}
#endif
#endif

	srand(time(NULL));

	// Create new sizer and stuff a wxPanel in there.
	wxFlexGridSizer *s_main = new wxFlexGridSizer(1);
	s_main->AddGrowableCol(0);
	s_main->AddGrowableRow(0);

	wxPanel *p_cnt = new wxPanel(this, -1, wxDefaultPosition, wxDefaultSize);
	s_main->Add(p_cnt, wxSizerFlags().Expand().Expand());
	m_contentPanel = p_cnt;
	p_cnt->Bind(wxEVT_PAINT, [this](wxPaintEvent &evt) {
		++m_contentPaints;
		evt.Skip();
	});
	muleDlg(p_cnt, false, true);
	SetSizer(s_main, true);

	m_serverwnd = new CServerWnd(p_cnt, m_srv_split_pos);
	AddLogLineN("");
	AddLogLineN(wxString(" - ") +
		    wxString(CFormat(_("This is aMule %s based on eMule.")) % GetMuleVersion()));
	AddLogLineN(wxString("   ") + wxString(CFormat(_("Running on %s")) % wxGetOsDescription()));
#ifdef ENABLE_VERSION_CHECK
	AddLogLineN(" - " + wxString(_("Visit https://github.com/amule-org/amule/releases/latest to check if "
				       "a new version is available.")));
#endif
	AddLogLineN("");

#ifdef ENABLE_IP2COUNTRY
	// The GeoIP resolver itself is core-owned (CamuleApp); the dialog only
	// records that the build supports it, for the prefs panel.
	m_GeoIPavailable = true;
#else
	m_GeoIPavailable = false;
#endif
	m_searchwnd = new CSearchDlg(p_cnt);
	m_transferwnd = new CTransferWnd(p_cnt);
	m_sharedfileswnd = new CSharedFilesWnd(p_cnt);
	m_statisticswnd = new CStatisticsDlg(p_cnt, theApp->m_statistics);
	m_chatwnd = new CChatWnd(p_cnt);
	m_clientswnd = new CClientsWnd(p_cnt);
	m_kademliawnd = CastChild("kadWnd", CKadDlg);

	// Status-bar core-version field opens its details dialog on click. Null in
	// monolithic aMule, which does not build it.
	if (wxWindow *coreVerLabel = CastChild("coreVersionLabel", wxWindow)) {
		coreVerLabel->Bind(wxEVT_LEFT_UP, &CamuleDlg::OnCoreVersionClicked, this);
	}
	if (wxWindow *coreVerIcon = CastChild("coreVersionImage", wxWindow)) {
		coreVerIcon->Bind(wxEVT_LEFT_UP, &CamuleDlg::OnCoreVersionClicked, this);
	}

	m_serverwnd->Show(false);
	m_searchwnd->Show(false);
	m_transferwnd->Show(false);
	m_sharedfileswnd->Show(false);
	m_statisticswnd->Show(false);
	m_chatwnd->Show(false);
	m_clientswnd->Show(false);

	// Create the GUI timer
	gui_timer = new wxTimer(this, ID_GUI_TIMER_EVENT);
	if (!gui_timer) {
		AddLogLineN(_("FATAL ERROR: Failed to create Timer"));
		exit(1);
	}

	// Set transfers as active window
	Create_Toolbar(thePrefs::VerticalToolbar());
	SetActiveDialog(DT_TRANSFER_WND, m_transferwnd);
	m_wndToolbar->ToggleTool(ID_BUTTONDOWNLOADS, true);

	bool override_where = (where != wxDefaultPosition);
	bool override_size = ((dlg_size.x != DEFAULT_SIZE_X) || (dlg_size.y != DEFAULT_SIZE_Y));
	if (!LoadGUIPrefs(override_where, override_size)) {
		// Prefs not loaded for some reason, exit
		AddLogErrorC(_("Error! Unable to load Preferences"));
		return;
	}

	// Prepare the dialog, sets the splitter-position (AFTER window size is set)
	m_transferwnd->Prepare();

	m_is_safe_state = true;

	// Init statistics stuff, better do it asap
	m_statisticswnd->Init();
	m_kademliawnd->Init();
	m_searchwnd->UpdateCatChoice();

	if (thePrefs::UseTrayIcon()) {
		CreateSystray();
	}

	// The window is not shown here. On the monolithic build the startup splash is up and the
	// work it reports on -- part-file load, shared-file scan, hashing -- runs on this thread. A
	// window shown now would sit there taking clicks it cannot answer, and the first of those
	// would raise it over the splash that was explaining the wait. amulegui waits in the same
	// way for the core's first file list, which on a large share can take minutes. Each calls
	// ShowStartupWindow() when its wait is over.

	// If we are set up to run without a visible window (hide-to-tray on close, or start
	// minimized), ask the desktop portal for background permission so a Flatpak build is not
	// killed on close.
	if (thePrefs::HideOnClose() || thePrefs::GetStartMinimized()) {
		AutostartManager::RequestFlatpakBackground();
	}

	// Set shortcut keys
#ifdef __WXMAC__
	// Alt+<letter> tab-switch shortcuts, exposed as real NSMenuItem key equivalents rather
	// than wxAcceleratorEntry entries: on wxOSX an accelerator-table entry fires its
	// wxEVT_MENU exactly once per click-to-refocus -- the FIRST Alt+<letter> after the window
	// regains key status switches tabs, but every subsequent press is silently swallowed by
	// Cocoa's key-equivalent dispatch until the user clicks in the window again. Real menu key
	// equivalents are dispatched by the OS itself, and VoiceOver can navigate an actual menu.
	wxAcceleratorEntry entries[] = { wxAcceleratorEntry(wxACCEL_CTRL, 'Q', wxID_EXIT) };
	SetAcceleratorTable(wxAcceleratorTable(itemsof(entries), entries));

	wxMenu *navigateMenu = new wxMenu();
	navigateMenu->Append(ID_BUTTONNETWORKS, _("Networks") + "\tAlt+N");
	navigateMenu->Append(ID_BUTTONSEARCH, _("Searches") + "\tAlt+S");
	navigateMenu->Append(ID_BUTTONDOWNLOADS, _("Downloads") + "\tAlt+T");
	navigateMenu->Append(ID_BUTTONSHARED, _("Shared files") + "\tAlt+F");
	navigateMenu->Append(ID_BUTTONCLIENTS, _("Clients") + "\tAlt+C");
	navigateMenu->Append(ID_BUTTONMESSAGES, _("Messages") + "\tAlt+M");
	navigateMenu->Append(ID_BUTTONSTATISTICS, _("Statistics") + "\tAlt+G");
	navigateMenu->AppendSeparator();
	navigateMenu->Append(ID_BUTTONNEWPREFERENCES, _("Preferences") + "\tAlt+P");

	wxMenuBar *menuBar = new wxMenuBar();
	menuBar->Append(navigateMenu, _("Navigate"));
	SetMenuBar(menuBar);
#else
	// Alt+<letter> mirrors the classic eMule tab shortcuts (Alt+S for Search, etc.) and gives
	// keyboard users a way to switch tabs without the mouse. macOS gets the same shortcuts via
	// a real menu instead -- see the __WXMAC__ branch above.
	wxAcceleratorEntry entries[] = {
		wxAcceleratorEntry(wxACCEL_CTRL, 'Q', wxID_EXIT),
		wxAcceleratorEntry(wxACCEL_ALT, 'N', ID_BUTTONNETWORKS),
		wxAcceleratorEntry(wxACCEL_ALT, 'S', ID_BUTTONSEARCH),
		wxAcceleratorEntry(wxACCEL_ALT, 'T', ID_BUTTONDOWNLOADS),
		wxAcceleratorEntry(wxACCEL_ALT, 'F', ID_BUTTONSHARED),
		wxAcceleratorEntry(wxACCEL_ALT, 'M', ID_BUTTONMESSAGES),
		wxAcceleratorEntry(wxACCEL_ALT, 'C', ID_BUTTONCLIENTS),
		wxAcceleratorEntry(wxACCEL_ALT, 'G', ID_BUTTONSTATISTICS),
		wxAcceleratorEntry(wxACCEL_ALT, 'P', ID_BUTTONNEWPREFERENCES),
	};
	SetAcceleratorTable(wxAcceleratorTable(itemsof(entries), entries));
#endif
	ShowED2KLinksHandler(thePrefs::GetFED2KLH());

	wxNotebook *logs_notebook = CastChild(ID_SRVLOG_NOTEBOOK, wxNotebook);
	wxNotebook *networks_notebook = CastChild(ID_NETNOTEBOOK, wxNotebook);

	networks_notebook->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent &event) {
		event.Skip();
		m_kademliawnd->CallAfter(&CKadDlg::ShowContactDistribution);
	});
	wxASSERT(networks_notebook->GetPageCount() == 2);

	// Capture the network-conditional log tabs by the control each hosts, not by index --
	// amulegui's tab layout differs from the monolithic build, and an index-based scheme
	// silently dropped Kad Info when the "aMuleGUI Log" tab was added. DoNetworkRearrange()
	// shows/hides these by identity.
	m_logServerInfo = CaptureLogPage(logs_notebook, ID_SERVERINFO);
	m_logED2KInfo = CaptureLogPage(logs_notebook, ID_ED2KINFO);
	m_logKadInfo = CaptureLogPage(logs_notebook, ID_KADINFO);

	for (uint32 i = 0; i < networks_notebook->GetPageCount(); ++i) {
		m_networkpages[i].page = networks_notebook->GetPage(i);
		m_networkpages[i].name = networks_notebook->GetPageText(i);
	}

	DoNetworkRearrange();
}

#if defined(__WXGTK__) && !defined(__APPLE__)
// Looked up at runtime because only the AppIndicator build has GTK headers.
template <typename Function> static Function GtkFunction(const char *name)
{
	return reinterpret_cast<Function>(
		wxDynamicLibrary::RawGetSymbol(wxDynamicLibrary::GetProgramHandle(), name));
}

// On X11, GTK stops drawing a window until the compositor confirms its last frame. Mutter can lose
// that message (it logs "no frame drawn time"), and the window then stays stale for good while it
// still handles input.
static void DisableFrameSync(wxWindow *window)
{
	if (wxGetDisplayInfo().type != wxDisplayX11) {
		return;
	}
	const auto getGdkWindow = GtkFunction<void *(*)(void *)>("gtk_widget_get_window");
	const auto setFrameSync = GtkFunction<void (*)(void *, int)>("gdk_x11_window_set_frame_sync_enabled");
	if (getGdkWindow && setFrameSync) {
		if (void *gdkWindow = getGdkWindow(window->GetHandle())) {
			setFrameSync(gdkWindow, 0);
		}
	}
}
#endif

// eMule's rule: Start minimized goes to the tray if Minimize to Tray is on. Wayland turns that option
// off, and some of its compositors ignore a minimize request, so there the hide-on-close option counts.
bool CamuleDlg::StartsInTray() const
{
	if (!m_wndTaskbarNotifier) {
		return false;
	}
#ifdef __WXGTK__
	if (CamuleAppCommon::IsWaylandSession()) {
		return thePrefs::HideOnClose();
	}
#endif
	return thePrefs::DoMinToTray();
}

void CamuleDlg::SetUpFirstShow()
{
	if (m_wasShown) {
		return;
	}
	m_wasShown = true;

#if defined(__WXGTK__) && !defined(__APPLE__)
	DisableFrameSync(this);
#endif

	// Workaround for wxMSW: Create_Toolbar() (and the Realize() inside Apply_Toolbar_Skin)
	// runs before the frame is mapped at its final on-screen size. wxMSW's native toolbar
	// measures whether labels fit at *that* moment to pick its display mode, so with
	// long-string locales the initial measurement decides icon-only and never recovers when
	// the frame later resizes to the saved geometry, leaving the labels clipped. Re-realize
	// the toolbar after Show(true), against the actual on-screen frame width.
	if (m_wndToolbar) {
		m_wndToolbar->Realize();
	}
}

void CamuleDlg::ShowStartupWindow(bool allowMinimized)
{
	if (IsShown()) {
		return;
	}

	const bool minimized = allowMinimized && thePrefs::GetStartMinimized();
	if (minimized && StartsInTray()) {
		HideToTray();
	} else {
		Show(true);
		SetUpFirstShow();
		if (minimized) {
			Iconize(true);
		}
	}

#if defined(ENABLE_VERSION_CHECK) && defined(CLIENT_GUI)
	// amulegui only: check for a newer aMule once the window is up, so a "new version" box
	// cannot open over the splash with no window behind it. The monolithic app drives this from
	// the shared core engine instead, so there is a single fetch that also feeds the EC
	// version state.
	CallAfter(&CamuleDlg::StartupVersionCheck);
#endif
}

// Madcat - Sets Fast ED2K Links Handler on/off.
void CamuleDlg::ShowED2KLinksHandler(bool show)
{
	// Errorchecking in case the pointer becomes invalid ...
	if (s_fed2klh == NULL) {
		wxLogWarning("Unable to find Fast ED2K Links handler sizer! Hiding FED2KLH aborted.");
		return;
	}

	s_dlgcnt->Show(s_fed2klh, show);
	s_dlgcnt->Layout();
}

namespace
{
// A wx-drawn combobox (wxBitmapComboBox on macOS) shows its list in a separate window, which
// stays on screen when the page or the frame under it is hidden.
void DismissComboPopups(wxWindow *window)
{
	for (wxWindow *child : window->GetChildren()) {
		auto *combo = wxDynamicCast(child, wxComboCtrl);
		if (combo && combo->IsPopupShown()) {
			combo->Dismiss();
		}
		DismissComboPopups(child);
	}
}
} // namespace

void CamuleDlg::SetActiveDialog(DialogType type, wxWindow *dlg)
{
	m_nActiveDialog = type;

	if (type == DT_TRANSFER_WND) {
		if (thePrefs::ShowCatTabInfos()) {
			m_transferwnd->UpdateCatTabTitles();
		}
	}

	if (m_activewnd) {
		DismissComboPopups(m_activewnd);
		m_activewnd->Show(false);
		contentSizer->Detach(m_activewnd);
	}

	contentSizer->Add(dlg, wxSizerFlags(1).Expand());
	dlg->Show(true);
	m_activewnd = dlg;
	s_dlgcnt->Layout();

	// Since we might be suspending redrawing while hiding the dialog
	// we have to refresh it once it is visible again
	dlg->Refresh(true);
	dlg->SetFocus();

	if (type == DT_SHARED_WND) {
		// set up splitter now that window sizes are defined
		m_sharedfileswnd->Prepare();
	}

	// The panel that just appeared is only refreshed on the timer, so without this it would
	// show its previous figure -- from whenever it was last on screen, which can be a long
	// time -- until the next tick.
	UpdateFreeSpaceLabels();
	m_kademliawnd->ShowContactDistribution();
}

void CamuleDlg::ShowSearchWindow()
{
	if (!m_is_safe_state || m_nActiveDialog == DT_SEARCH_WND) {
		return;
	}
	// A real toolbar click lets wx toggle the pressed button on, then OnToolBarButton switches
	// the panel and untoggles the previous button. Reproduce that: pre-toggle Search, then run
	// the handler so the panel, the ED2K-links handler, the untoggle, and its lastbutton
	// bookkeeping all match.
	m_wndToolbar->ToggleTool(ID_BUTTONSEARCH, true);
	wxCommandEvent evt(wxEVT_COMMAND_TOOL_CLICKED, ID_BUTTONSEARCH);
	OnToolBarButton(evt);
}

void CamuleDlg::UpdateTrayIcon(int percent)
{
	// set trayicon-icon
	if (!theApp->IsConnected()) {
		m_wndTaskbarNotifier->SetTrayIcon(TRAY_ICON_DISCONNECTED, percent);
	} else {
		if (theApp->IsConnectedED2K() && theApp->serverconnect->IsLowID()) {
			m_wndTaskbarNotifier->SetTrayIcon(TRAY_ICON_LOWID, percent);
		} else {
			m_wndTaskbarNotifier->SetTrayIcon(TRAY_ICON_HIGHID, percent);
		}
	}
}

void CamuleDlg::CreateSystray()
{
	wxCHECK_RET(m_wndTaskbarNotifier == NULL, "Systray already created");

	if (m_hiddenTaskbarNotifier) {
		m_wndTaskbarNotifier = m_hiddenTaskbarNotifier;
		m_hiddenTaskbarNotifier = nullptr;
		m_wndTaskbarNotifier->SetVisible(true);
	} else {
		m_wndTaskbarNotifier = new CMuleTrayIcon();
	}
	// This will effectively show the Tray Icon.
	UpdateTrayIcon(0);
}

void CamuleDlg::HideSystray()
{
#ifdef __WXGTK__
	// SNI hosts key an item by bus name and object path, and a new indicator in this process
	// gets both back. GNOME's AppIndicator extension then resets the stale item instead of
	// showing the new one, so a re-enabled icon stayed away until a restart. Hide the
	// indicator and keep it instead.
	if (m_wndTaskbarNotifier) {
		m_wndTaskbarNotifier->SetVisible(false);
		m_hiddenTaskbarNotifier = m_wndTaskbarNotifier;
		m_wndTaskbarNotifier = nullptr;
	}
#else
	RemoveSystray();
#endif
}

void CamuleDlg::RemoveSystray()
{
	// Deleted on the next idle rather than here. "Exit" on the tray menu is handled by the
	// tray icon itself, and wxTaskBarIcon::PopupMenu() pushes the icon as its own window's
	// event handler for the duration of the menu's nested event loop, popping it again only
	// after the menu returns. Shutting down from that item therefore reaches here with the
	// icon still pushed and its window procedure on the stack, so deleting it now destroys
	// the window while the handler is attached -- which asserts in ~wxWindowBase(), and is
	// undefined behaviour whether or not assertions are compiled in.
	//
	// ScheduleForDestruction() would be the obvious tool but takes a wxObject*, and under
	// WITH_LIBAYATANA_APPINDICATOR CMuleTrayIcon has no base class at all. CallAfter() on the
	// dialog works in both builds.
	//
	// Clearing the member first keeps this idempotent, and the recreate path is unaffected:
	// each click is a separate event, so the pending deletion has run by the time
	// CreateSystray() looks.
	CMuleTrayIcon *icon = m_wndTaskbarNotifier;
	CMuleTrayIcon *hidden = m_hiddenTaskbarNotifier;
	m_wndTaskbarNotifier = NULL;
	m_hiddenTaskbarNotifier = nullptr;
	if (icon || hidden) {
		CallAfter([icon, hidden] {
			delete icon;
			delete hidden;
		});
	}
}

void CamuleDlg::UpdateFreeSpaceLabels()
{
	// Only the panel actually on screen: nobody can read a label on a panel that is behind
	// another one or in a window hidden to the tray, and the Downloads refresh walks the whole
	// queue to decide whether to warn. The figures themselves are free to read, so this skips
	// pointless work, not a block.
	if (!IsVisibleToUser()) {
		return;
	}
	if (IsDialogVisible(DT_TRANSFER_WND) && m_transferwnd && m_transferwnd->downloadlistctrl) {
		m_transferwnd->downloadlistctrl->UpdateFreeSpace();
	}
	if (IsDialogVisible(DT_SHARED_WND) && m_sharedfileswnd && m_sharedfileswnd->sharedfilesctrl) {
		m_sharedfileswnd->sharedfilesctrl->UpdateFreeSpace();
		// The completed figure beside the total moves without the list
		// changing, so it cannot wait for the next add or remove.
		m_sharedfileswnd->sharedfilesctrl->UpdateTotalSize();
	}
}

namespace
{
/**
 * SetLabel() repaints even when the text is unchanged, and this runs once a second for
 * the life of the session. Answers whether the layout has to be redone, so a caller
 * touching two labels relayouts once.
 */
bool SetLabelIfChanged(wxStaticText *label, const wxString &text)
{
	if (!label || label->GetLabel() == text) {
		return false;
	}
	label->SetLabel(text);
	return true;
}

// Re-flow the strip a status label sits in, not its parent.
//
// These labels are children of a horizontal bar that shares its parent sizer with the main
// content area, so laying the parent out re-flowed everything under it -- on the main
// window that includes the search page and its results notebook -- to make room for a few
// characters of text. On wxMSW that invalidation erases the notebook whenever no page
// covers it. The containing sizer is the bar alone, which is the only thing that ever has
// to move.
void RelayoutLabelStrip(wxWindow *label)
{
	if (wxSizer *strip = label->GetContainingSizer()) {
		strip->Layout();
	} else {
		label->GetParent()->Layout();
	}
}

// Set a status label and re-flow its strip, both only when the text changed. The strip
// scope is what fixes the flicker: these run on every stats update -- once per 500 ms EC
// reply in the remote GUI -- and at that rate the text usually has changed, so the guard
// alone would rarely spare the work.
bool UpdateStatusLabel(wxStaticText *label, const wxString &text)
{
	if (!SetLabelIfChanged(label, text)) {
		return false;
	}
	RelayoutLabelStrip(label);
	return true;
}
} // namespace

void CamuleDlg::SetFreeSpaceLabel(
	wxStaticText *label, sint64 freeSpace, bool warn, wxStaticText *separatorLabel)
{
	if (!label) {
		return;
	}

	// Nothing to say rather than something wrong: the figure is missing when the directory
	// could not be queried at all -- it does not exist, or its mount (commonly a NAS) is
	// unreachable. "0 bytes" would read as a full disk.
	if (freeSpace == FREE_SPACE_UNKNOWN) {
		// The separator exists only to join this figure to the field before it, so it goes when
		// the figure does -- otherwise the queue size is left trailing a bare "|". Hidden rather
		// than emptied: its padding is sizer border, which an empty label would still reserve.
		bool relayout = SetLabelIfChanged(label, wxEmptyString);
		if (separatorLabel && separatorLabel->IsShown()) {
			separatorLabel->Show(false);
			relayout = true;
		}
		if (relayout) {
			RelayoutLabelStrip(label);
		}
		return;
	}

	const wxColour colour = warn ? *wxRED : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
	if (label->GetForegroundColour() != colour) {
		label->SetForegroundColour(colour);
		label->Refresh();
	}

	// The separator sits in its own label and is never recoloured: a wxStaticText colours all
	// or nothing, so a separator sharing this label turned red along with the figure whenever
	// the warning fired. It is layout, not language, so it stays out of the catalog -- and the
	// gaps around it are sizer border.
	bool relayout = SetLabelIfChanged(separatorLabel, "|");
	if (separatorLabel && !separatorLabel->IsShown()) {
		separatorLabel->Show(true);
		relayout = true;
	}
	relayout =
		SetLabelIfChanged(label, CFormat(_("Free space: %s")) % CastItoXBytes(freeSpace)) || relayout;
	if (relayout) {
		RelayoutLabelStrip(label);
	}
}

void CamuleDlg::RestoreMainWindow()
{
#ifdef __WXMAC__
	// Restore the regular Dock icon before the window comes back. It has to happen first:
	// activating a Dock-less (accessory) application gives no visible focus change, so the
	// window would return behind whatever the user is looking at.
	mac_set_accessory_mode(false);
#endif
	// Restoring is a decision, not something to infer from events: this is the one place that
	// knows the user asked for the window back, so the logical flag is cleared here rather
	// than left to OnShow/OnMinimize.
	//
	// Those events do not arrive on the path that matters. On Windows, a window that is hidden
	// *and* iconized -- what minimize-to-tray leaves behind -- gets neither wxEVT_SHOW nor
	// wxEVT_ICONIZE from the sequence below: Iconize(false) restores and shows it, so the
	// Show(true) after it sees an already-shown window and never reaches ShowWindow(). The
	// flag then stays set for the rest of the session and IsVisibleToUser() never becomes true
	// again, which stops the free-space refresh and keeps the tray toggle stuck on "restore".
	// Restoring a window that was only hidden does fire wxEVT_SHOW, which is why this looked
	// intermittent.
	m_iconized_logical = false;

#ifdef CLIENT_GUI
	// Same reasoning one step further: a reconnect that has been retrying quietly behind a
	// tray-hidden window now has a window to explain itself in. OnMainWindowRestored() is
	// otherwise reached only from OnShow() and OnMinimize(), i.e. from the two events that do
	// not arrive on this path -- so on Windows the dialog never appeared for a user who came
	// back mid-outage. Cheap to call unconditionally: it returns immediately unless a
	// reconnect is running without a dialog.
	theApp->OnMainWindowRestored();
	// Asked for before the core's first file list came in: show the window now, with the setup
	// a first show gets, and drop the splash.
	theApp->RevealMainWindow(true);
#endif

	// Clear the iconized bit on every platform -- the window might be hidden (Show(false) via
	// HideOnClose / minimize-to-tray) or just iconized to the OS Dock/taskbar; in either case
	// the user wants a normal restored frame. Without this, Show(true) on a still-iconized
	// window would leave it as a taskbar entry without un-minimizing. Iconize(false) is
	// idempotent, so do not gate on IsIconized(): wxGTK can report a stale value
	// mid-transition.
	Iconize(false);
	Show(true);
	SetUpFirstShow();
	Raise();
}

void CamuleDlg::HideToTray()
{
#ifdef __WXMAC__
	// Drop NSApp's activation policy to Accessory before hiding -- that removes the Dock icon,
	// and any in-flight miniaturize-to-Dock target, so hiding does not leave a Dock thumbnail
	// behind. The tray icon stays as the only recovery surface; RestoreMainWindow() restores
	// both.
	mac_set_accessory_mode(true);
#endif
	Show(false);
}

#if defined(__WXGTK__) && !defined(__APPLE__)
bool CamuleDlg::Show(bool show)
{
	// GTK shows a hidden window maximized again if it was, but not fullscreen. So ask for
	// fullscreen before the window maps, from the normal bounds that leaving fullscreen restores.
	if (show != IsShown()) {
		if (!show) {
			m_restoreFullScreen = IsFullScreen();
		} else {
			if (m_restoreFullScreen && m_windowGeometry.IsValid()) {
				SetSize(m_windowGeometry.GetNormalRect(), wxSIZE_ALLOW_MINUS_ONE);
			}
			// The unfullscreen call clears an earlier request, which GTK repeats at every map.
			const auto setFullScreen = GtkFunction<void (*)(void *)>(
				m_restoreFullScreen ? "gtk_window_fullscreen" : "gtk_window_unfullscreen");
			if (setFullScreen) {
				setFullScreen(GetHandle());
			}
		}
	}
	return wxFrame::Show(show);
}
#endif

void CamuleDlg::OnToolBarButton(wxCommandEvent &ev)
{
	static int lastbutton = ID_BUTTONDOWNLOADS;

	AddDebugLogLineN(logGUI,
		CFormat("Toolbar event: id=%d last=%d safe=%d") % ev.GetId() % lastbutton %
			static_cast<int>(m_is_safe_state));

	// Kry - just if the GUI is ready for it
	if (m_is_safe_state) {

		// Leaving the search page hides the handler again, since without GetFED2KLH() it belongs
		// to that page only. Re-clicking the search button while already on the page used to
		// toggle the handler instead -- a 2005 shortcut that no other toolbar button has, that
		// nothing advertises, and that did nothing at all once "show in every window" was
		// enabled.
		if (lastbutton == ID_BUTTONSEARCH && !thePrefs::GetFED2KLH() &&
			ev.GetId() != ID_BUTTONSEARCH) {
			ShowED2KLinksHandler(false);
		}

		if (lastbutton != ev.GetId()) {
			switch (ev.GetId()) {
			case ID_BUTTONNETWORKS:
				SetActiveDialog(DT_NETWORKS_WND, m_serverwnd);
				// Set serverlist splitter position
				CastChild("SrvSplitterWnd", wxSplitterWindow)
					->SetSashPosition(m_srv_split_pos, true);
				break;

			case ID_BUTTONSEARCH:
				// The search dialog should always display the handler
				if (!thePrefs::GetFED2KLH())
					ShowED2KLinksHandler(true);

				SetActiveDialog(DT_SEARCH_WND, m_searchwnd);
				break;

			case ID_BUTTONDOWNLOADS:
				SetActiveDialog(DT_TRANSFER_WND, m_transferwnd);
				// Prepare the dialog, sets the splitter-position
				m_transferwnd->Prepare();
				break;

			case ID_BUTTONSHARED:
				SetActiveDialog(DT_SHARED_WND, m_sharedfileswnd);
				break;

			case ID_BUTTONMESSAGES:
				m_BlinkMessages = false;
				SetActiveDialog(DT_CHAT_WND, m_chatwnd);
				break;

			case ID_BUTTONCLIENTS:
				SetActiveDialog(DT_CLIENTS_WND, m_clientswnd);
				break;

			case ID_BUTTONSTATISTICS:
				SetActiveDialog(DT_STATS_WND, m_statisticswnd);
				break;

			// This shouldn't happen, but just in case
			default:
				AddDebugLogWarningC(logStandard,
					"Unknown button triggered CamuleApp::OnToolBarButton().");
				break;
			}
		}

		// A physical click auto-toggles the clicked wxITEM_CHECK tool, so historically this only
		// had to untoggle the *previous* one. An accelerator or menu event does not click
		// anything, so the new tab's tool never lit up that way -- leaving no toolbar button
		// active until the next mouse click. Toggle both ends explicitly.
		if (lastbutton != ev.GetId()) {
			m_wndToolbar->ToggleTool(lastbutton, false);
		}
		m_wndToolbar->ToggleTool(ev.GetId(), true);
		lastbutton = ev.GetId();

		AddDebugLogLineN(logGUI,
			CFormat("Toolbar event done: page=%d onscreen=%d") %
				static_cast<int>(m_nActiveDialog) %
				static_cast<int>(m_activewnd && m_activewnd->IsShownOnScreen()));
	}
}

void CamuleDlg::OnAboutButton(wxCommandEvent &WXUNUSED(ev))
{
	// The version + credits text, plus a live "Check for updates" control
	// backed by the shared CVersionCheck, now live in CAboutDlg.
	if (m_is_safe_state) {
		CAboutDlg dlg(this);
		dlg.ShowModal();
	}
}

void CamuleDlg::OnPrefButton(wxCommandEvent &WXUNUSED(ev))
{
#ifdef CLIENT_GUI
	// Our copy of the core's preferences dates from the last refresh; another EC client may
	// have changed them since. Looked up again on arrival: a dropped link destroys this window.
	theApp->glob_prefs->RefreshFromRemote([]() {
		if (theApp->amuledlg) {
			theApp->amuledlg->ShowPreferences();
		}
	});
#else
	ShowPreferences();
#endif
}

void CamuleDlg::ShowPreferences()
{
	if (m_is_safe_state) {
		if (m_prefsDialog == NULL) {
			m_prefsDialog = new PrefsUnifiedDlg(this);
		}

		m_prefsDialog->TransferToWindow();
		// The dialog is built once and reused, so the shared-folders editor would otherwise keep
		// the roots it captured the first time this was opened -- stale as soon as anything else
		// changes them, a remote GUI over EC for one. Re-seed it per session; it declines while
		// the user has edits pending so this can never discard them.
		m_prefsDialog->PrepareSharedDirsForSession();
		m_prefsDialog->Show(true);
		m_prefsDialog->Raise();
	}
}

void CamuleDlg::OnImportButton(wxCommandEvent &WXUNUSED(ev))
{
#ifndef CLIENT_GUI
	if (m_is_safe_state) {
		CPartFileConvertDlg::ShowGUI(NULL);
	}
#endif
}

// Always compiled (independent of ENABLE_VERSION_CHECK) so the shared MuleNotify handler
// in GuiEvents.cpp links in an OS-package build with the check compiled out; it is simply
// never invoked there.
void CamuleDlg::ShowVersionAvailable(const wxString &latest)
{
	if (!m_is_safe_state || latest.IsEmpty() || m_versionPopupShown) {
		return;
	}

	// Version-based opt-out: last_version_notified holds the exact version the user ticked
	// "Don't ask again" for. We skip only that version, so a newer release (e.g. muting 3.1,
	// then 3.2 appears) re-triggers the popup. The file is written only on opt-out, not on
	// every show, so an outdated user who dismisses without opting out is reminded again next
	// run.
	const wxString stampPath = thePrefs::GetConfigDir() + wxT("last_version_notified");
	if (wxFileExists(stampPath)) {
		wxTextFile stamp(stampPath);
		if (stamp.Open()) {
			const wxString mutedVersion = stamp.GetLineCount() ? stamp.GetLine(0) : wxString();
			stamp.Close();
			if (mutedVersion == latest) {
				return; // user opted out of this specific version
			}
		}
	}

	// Show at most once per session, so the daily periodic re-check does not re-pop within the
	// same run (and covers the case where startup found us up to date but a release appeared
	// later).
	m_versionPopupShown = true;

	// Custom dialog so it carries the aMule icon (as in the About box) instead of the generic
	// information icon, alongside the per-version "Don't ask again" opt-out.
	wxDialog dlg(this, wxID_ANY, _("New version available"));

	wxStaticText *msg = new wxStaticText(&dlg,
		wxID_ANY,
		CFormat(_("A new version of aMule (%s) is available.\n\n"
			  "You are running %s.\n\n"
			  "Would you like to open the download page?")) %
			latest % VERSION);
	wxCheckBox *dontAsk = new wxCheckBox(&dlg, wxID_ANY, _("Don't ask again"));

	wxBoxSizer *topRow = new wxBoxSizer(wxHORIZONTAL);
	// A bundle at a stated size, like the About dialog, so it renders at the display's scale.
	const wxBitmapBundle logoBmp =
		wxArtProvider::GetBitmapBundle(wxT("amule:amule"), wxART_MESSAGE_BOX, wxSize(42, 42));
	if (logoBmp.IsOk()) {
		topRow->Add(
			new wxStaticBitmap(&dlg, wxID_ANY, logoBmp), wxSizerFlags().Top().Border(wxALL, 12));
	}
	topRow->Add(msg, wxSizerFlags(1).CenterVertical().Border(wxALL, 12));

	// Bottom row: the opt-out checkbox on the left, the Yes/No buttons on the
	// right (a stretch spacer pushes them apart).
	wxBoxSizer *bottomRow = new wxBoxSizer(wxHORIZONTAL);
	bottomRow->Add(dontAsk, wxSizerFlags().CenterVertical());
	bottomRow->AddStretchSpacer();
	bottomRow->Add(dlg.CreateButtonSizer(wxYES | wxNO), wxSizerFlags().CenterVertical());

	wxBoxSizer *top = new wxBoxSizer(wxVERTICAL);
	top->Add(topRow, wxSizerFlags(1).Expand());
	top->Add(bottomRow, wxSizerFlags().Expand().Border(wxALL, 10));

	// wxDialog auto-closes on OK/Cancel but not Yes/No; map them so ShowModal
	// returns wxID_YES / wxID_NO (Enter = Yes, Esc = No).
	dlg.SetAffirmativeId(wxID_YES);
	dlg.SetEscapeId(wxID_NO);

	dlg.SetSizerAndFit(top);
	dlg.Centre();
	const int answer = dlg.ShowModal();

	if (dontAsk->IsChecked()) {
		// Persist the opt-out for this version only.
		wxTextFile stamp(stampPath);
		if (wxFileExists(stampPath) ? stamp.Open() : stamp.Create()) {
			stamp.Clear();
			stamp.AddLine(latest);
			stamp.Write();
			stamp.Close();
		}
	}

	if (answer == wxID_YES) {
		wxLaunchDefaultBrowser(wxT("https://github.com/amule-org/amule/releases/latest"));
	}
}

#if defined(ENABLE_VERSION_CHECK) && defined(CLIENT_GUI)
void CamuleDlg::StartupVersionCheck()
{
	if (!thePrefs::GetCheckNewVersion()) {
		return;
	}
	if (!m_startupVersionCheck) {
		m_startupVersionCheck = new CVersionCheck();
		Bind(wxEVT_VERSION_CHECK_DONE, &CamuleDlg::OnStartupVersionCheckDone, this);
	}
	m_lastGuiVersionCheck = time(nullptr);
	m_startupVersionCheck->Start(this, wxID_ANY);
}

void CamuleDlg::OnStartupVersionCheckDone(wxCommandEvent &evt)
{
	if (evt.GetInt() != CVersionCheck::Outdated || !m_startupVersionCheck) {
		return;
	}
	ShowVersionAvailable(m_startupVersionCheck->LatestVersion());
}
#endif // ENABLE_VERSION_CHECK && CLIENT_GUI

CamuleDlg::~CamuleDlg()
{
	theApp->amuledlg = NULL;

#if defined(ENABLE_VERSION_CHECK) && defined(CLIENT_GUI)
	delete m_startupVersionCheck;
	m_startupVersionCheck = NULL;
#endif

	AddLogLineN(_("aMule dialog destroyed"));
}

void CamuleDlg::OnBnConnect(wxCommandEvent &WXUNUSED(evt))
{

	bool disconnect = (theApp->IsConnectedED2K() || theApp->serverconnect->IsConnecting())
#ifdef CLIENT_GUI
			  || theApp->IsConnectedKad() // there's no Kad running state atm
#else
			  || (Kademlia::CKademlia::IsRunning())
#endif
		;
	if (thePrefs::GetNetworkED2K()) {
		if (disconnect) {
			// disconnect if currently connected
			if (theApp->serverconnect->IsConnecting()) {
				theApp->serverconnect->StopConnectionTry();
			} else {
				theApp->serverconnect->Disconnect();
			}
		} else {
			// connect if not currently connected
			AddLogLineC(_("Connecting"));
			theApp->serverconnect->ConnectToAnyServer();
		}
	} else {
		wxASSERT(!theApp->IsConnectedED2K());
	}

	// Connect Kad also
	if (thePrefs::GetNetworkKademlia()) {
		if (disconnect) {
			theApp->StopKad();
		} else {
			theApp->StartKad();
		}
	} else {
#ifndef CLIENT_GUI
		wxASSERT(!Kademlia::CKademlia::IsRunning());
#endif
	}

	ShowConnectionState();
}

void CamuleDlg::ResetLog(int id)
{
	CMuleLogCtrl *ct = CastByID(id, m_serverwnd, CMuleLogCtrl);
	wxCHECK_RET(ct, "Resetting unknown log");

	ct->ClearLog();

	if (id == ID_LOGVIEW) {
		// Also clear the log line
		wxStaticText *text = CastChild("infoLabel", wxStaticText);
		UpdateStatusLabel(text, wxEmptyString);
	}
}

void CamuleDlg::AddLogLine(const wxString &line)
{
	// The "aMule Log" tab: the daemon/core log (over EC in amulegui, or this
	// process's own log in the monolithic build).
	AddLogLineToView(line, ID_LOGVIEW);
}

void CamuleDlg::AddGuiLogLine(const wxString &line)
{
#ifdef CLIENT_GUI
	// amulegui: the GUI client's own messages go to the separate "aMuleGUI Log"
	// tab, keeping "aMule Log" for the daemon log.
	AddLogLineToView(line, ID_GUILOGVIEW);
#else
	// Monolithic: there is a single log tab.
	AddLogLine(line);
#endif
}

void CamuleDlg::AddLogLineToView(const wxString &line, int viewId)
{
	bool addtostatusbar = line[0] == '!';
	wxString bufferline = line.Mid(1);

	// Add the message to the log-view. CMuleLogCtrl (Scintilla) renders only the visible
	// lines, so a large first-sync backlog no longer reflows per line or mispaints the tail
	// the way the old wxTE_RICH2 control did (issues #445, #547). Critical lines are shown
	// bold.
	CMuleLogCtrl *ct = CastByID(viewId, m_serverwnd, CMuleLogCtrl);
	if (ct) {
		ct->AppendLogLine(bufferline, addtostatusbar);
	}

	// Set the status-bar if the event warrents it
	if (addtostatusbar) {
		// Escape "&"s, which would otherwise not show up
		bufferline.Replace("&", "&&");
		wxStaticText *text = CastChild("infoLabel", wxStaticText);
		text->SetToolTip(bufferline);
		// Only show the first line if multiple lines
		UpdateStatusLabel(text, FormatStatusBarLogLine(bufferline.BeforeFirst('\n')));
	}
}

void CamuleDlg::BeginLogBatch()
{
	// A stats poll can carry a large first-sync backlog; bracket the burst so the log view is
	// written and tail-scrolled once for the whole batch rather than per line (see
	// CMuleLogCtrl::BeginBatch/EndBatch).
	CMuleLogCtrl *ct = CastByID(ID_LOGVIEW, m_serverwnd, CMuleLogCtrl);
	if (ct) {
		ct->BeginBatch();
	}
}

void CamuleDlg::EndLogBatch()
{
	CMuleLogCtrl *ct = CastByID(ID_LOGVIEW, m_serverwnd, CMuleLogCtrl);
	if (ct) {
		ct->EndBatch();
	}
}

void CamuleDlg::AddServerMessageLine(wxString &message)
{
	CMuleLogCtrl *cv = CastByID(ID_SERVERINFO, m_serverwnd, CMuleLogCtrl);
	if (cv) {
		if (message.Length() > 500) {
			cv->AppendLogLine(message.Left(500) + "\n");
		} else {
			cv->AppendLogLine(message + "\n");
		}
	}
}

void CamuleDlg::ShowConnectionState()
{
	// Wipe the Server Info text ctrl on any transition that leaves it showing messages from a
	// server we are no longer talking to: connected -> disconnected, or connected to A ->
	// connected to B.
	//
	// The data side (amuled's server_msg) is wiped in the matching block inside
	// CamuleApp::ShowConnectionState; here we only ResetLog the text ctrl. The amulegui side's
	// CServerInfoHandlerRem::m_seenSoFar snapshot is deliberately left alone: clearing it
	// locally while amuled's cleanup had not landed yet would make the next poll replay the
	// stale buffer through the "fullLog starts with empty seenSoFar" path. Leaving it lets
	// HandlePacket's StartsWith-vs-else logic handle the transition naturally.
	static bool s_wasConnectedED2K = false;
	static CServer *s_lastConnectedServer = NULL;
	bool nowConnectedED2K = theApp->IsConnectedED2K();
	CServer *nowConnectedServer = nowConnectedED2K ? theApp->serverconnect->GetCurrentServer() : NULL;

	if (s_wasConnectedED2K &&
		(!nowConnectedED2K || (nowConnectedServer && s_lastConnectedServer &&
					      nowConnectedServer != s_lastConnectedServer))) {
		ResetLog(ID_SERVERINFO);
	}
	s_wasConnectedED2K = nowConnectedED2K;
	if (nowConnectedServer) {
		s_lastConnectedServer = nowConnectedServer;
	} else if (!nowConnectedED2K) {
		s_lastConnectedServer = NULL;
	}

	m_serverwnd->UpdateED2KInfo();
	m_serverwnd->UpdateKadInfo();
	m_serverwnd->UpdateED2KConnectButton();
	m_kademliawnd->UpdateConnectButton();

	// Determine the status of the networks
	enum ED2KState
	{
		ED2KOff = 0,
		ED2KLowID = 1,
		ED2KConnecting = 2,
		ED2KHighID = 3,
		ED2KUndef = -1
	};
	enum EKadState
	{
		EKadOff = 4,
		EKadFW = 5,
		EKadConnecting = 5,
		EKadOK = 6,
		EKadUndef = -1
	};

	ED2KState ed2kState = ED2KOff;
	EKadState kadState = EKadOff;

	// Update the label on the status bar and determine the states of the two networks.
	wxString msgED2K;
	if (theApp->IsConnectedED2K()) {
		CServer *server = theApp->serverconnect->GetCurrentServer();
		if (server) {
			// A literal '&' in a server name must not become a mnemonic.
			msgED2K = CFormat("eD2k: %s") % wxControl::EscapeMnemonics(server->GetListName());
		}

		if (theApp->serverconnect->IsLowID()) {
			ed2kState = ED2KLowID;
		} else {
			ed2kState = ED2KHighID;
		}
	} else if (theApp->serverconnect->IsConnecting()) {
		msgED2K = _("eD2k: Connecting");

		ed2kState = ED2KConnecting;
	} else if (thePrefs::GetNetworkED2K()) {
		msgED2K = _("eD2k: Disconnected");
	}

	wxString msgKad;
	if (theApp->IsConnectedKad()) {
		if (theApp->IsFirewalledKad()) {
			msgKad = _("Kad: Firewalled");

			kadState = EKadFW;
		} else {
			msgKad = _("Kad: Connected");

			kadState = EKadOK;
		}
	} else if (theApp->IsKadRunning()) {
		msgKad = _("Kad: Connecting");

		kadState = EKadConnecting;
	} else if (thePrefs::GetNetworkKademlia()) {
		msgKad = _("Kad: Off");
	}

	wxStaticText *connLabel = CastChild("connLabel", wxStaticText);
	{
		wxCHECK_RET(connLabel, "'connLabel' widget not found");
	}

	wxString labelMsg;
	if (msgED2K.Length() && msgKad.Length()) {
		labelMsg = msgED2K + " | " + msgKad;
	} else {
		labelMsg = msgED2K + msgKad;
	}

	UpdateStatusLabel(connLabel, labelMsg);

	// Update the globe icon in the lower-right corner, only if the connection state changed.
	static ED2KState s_ED2KOldState = ED2KUndef;
	static EKadState s_EKadOldState = EKadUndef;
	if (ed2kState != s_ED2KOldState || kadState != s_EKadOldState) {
		s_ED2KOldState = ed2kState;
		s_EKadOldState = kadState;
		wxStaticBitmap *connBitmap = CastChild("connImage", wxStaticBitmap);
		wxCHECK_RET(connBitmap, "'connImage' widget not found");

		// Overlay art ids, indexed by the ED2KState / EKadState enums
		// above (the Kad table is offset by EKadOff).
		static const char *const ed2kArt[] = { "amule:status_conn_ed2k_off",
			"amule:status_conn_ed2k_low",
			"amule:status_conn_ed2k_connecting",
			"amule:status_conn_ed2k_high" };
		static const char *const kadArt[] = { "amule:status_conn_kad_off",
			"amule:status_conn_kad_firewalled",
			"amule:status_conn_kad_ok" };

		// Compose the globe from the base art plus one overlay arrow per network.
		// GetBitmapFor rasterizes each bundle at this window's DPI scale, so the SVG art
		// stays crisp on hi-DPI displays.
		const wxBitmap baseIcon =
			wxArtProvider::GetBitmapBundle("amule:status_conn_base").GetBitmapFor(connBitmap);
		// Sanity check - otherwise there's a crash here if aMule runs out of resources
		if (!baseIcon.IsOk()) {
			return;
		}

		// GetBitmapFor() hands back the art-provider-cached bundle's own (copy-on-write)
		// bitmap, and a wxMemoryDC draws into that shared pixel buffer without unsharing it.
		// Compositing the overlays straight onto it would stamp the arrows into the cached
		// base, so they would accumulate on every later state change. Draw into a private deep
		// copy instead; the overlays are fetched the same way, so they share baseIcon's scale
		// factor.
		wxBitmap statusIcon(baseIcon.ConvertToImage(), -1, baseIcon.GetScaleFactor());

		{
			wxMemoryDC bitmapDC(statusIcon);

			bitmapDC.DrawBitmap(wxArtProvider::GetBitmapBundle(kadArt[kadState - EKadOff])
						    .GetBitmapFor(connBitmap),
				0,
				0,
				true);
			bitmapDC.DrawBitmap(
				wxArtProvider::GetBitmapBundle(ed2kArt[ed2kState]).GetBitmapFor(connBitmap),
				0,
				0,
				true);
		}

		// GetBitmapFor() returns an *unscaled* bitmap (scale factor 1.0) whose pixel size
		// already matches the window DPI. Setting it on the static bitmap as-is renders the
		// globe DPI-scale times larger than the sibling status icons, which are bundle-backed
		// and size themselves in logical units. Stamp the window's scale factor on the
		// composite instead.
		statusIcon.SetScaleFactor(connBitmap->GetDPIScaleFactor());

		connBitmap->SetBitmap(statusIcon);
	}
}

void CamuleDlg::ShowCoreVersion(
	const wxString &coreVersion, const wxString &endpoint, const wxString &encryption, bool encrypted)
{
	wxStaticText *label = CastChild("coreVersionLabel", wxStaticText);
	wxStaticBitmap *icon = CastChild("coreVersionImage", wxStaticBitmap);
	wxWindow *sep = CastChild("coreVersionSep", wxWindow);
	// Absent in monolithic aMule, which never builds them.
	if (!label || !icon || !sep) {
		return;
	}

	// Empty before the handshake, and from a core too old to send
	// EC_TAG_SERVER_VERSION. Hide rather than show a blank.
	if (coreVersion.IsEmpty()) {
		label->Show(false);
		icon->Show(false);
		sep->Show(false);
		return;
	}

	m_coreVersion = coreVersion;
	m_coreEndpoint = endpoint;
	m_coreEncryption = encryption;
	m_coreEncrypted = encrypted;

	// Exact inequality: a dev build reports "GIT rev. <describe>", which has no
	// ordering against a release number, so "newer" is unanswerable.
	const bool differs = (coreVersion != GetShortMuleVersion());

	label->Show(true);
	icon->Show(true);
	sep->Show(true);

	// "%s: %s" is punctuation, so only the word needs translating.
	UpdateStatusLabel(label, CFormat(wxT("%s: %s")) % _("Core") % coreVersion);

	// Same idiom as SetFreeSpaceLabel above: recolour only on a real change.
	const wxColour colour = differs ? *wxRED : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
	if (label->GetForegroundColour() != colour) {
		label->SetForegroundColour(colour);
		label->Refresh();
	}
}

void CamuleDlg::OnCoreVersionClicked(wxMouseEvent &WXUNUSED(event))
{
	if (m_coreVersion.IsEmpty()) {
		return;
	}
	const wxString ownVersion = GetShortMuleVersion();
	const wxString endpoint = m_coreEndpoint;
	const wxString encryption = m_coreEncryption;
	const bool encrypted = m_coreEncrypted;
	const wxString coreVersion = m_coreVersion;

	const bool differs = (coreVersion != ownVersion);

	// Our own client_red / client_green rather than stock wx art: on macOS the stock glyphs
	// are template symbols that take the system label colour, so they render grey and ignore
	// a tint, and tinting is not portable either -- GTK's error icon is already a red disc
	// with a white cross, which a blanket recolour would flatten. These two are a matched
	// pair from one set.
	ShowInfoGridDialog(
		this,
		_("Version"),
		differs ? _("The core and aMuleGUI are different versions.")
			: _("The core and aMuleGUI are the same version."),
		[&](wxWindow *dlg, wxSizer *grid) {
			const struct
			{
				wxString label;
				wxString value;
				wxColour colour;
			} rows[] = {
				{ _("Address"), endpoint, wxNullColour },
				// Red only when off: an encrypted link is the expected
				// state and needs no colour to say so.
				{ _("Encryption"), encryption, encrypted ? wxNullColour : *wxRED },
				{ _("Core"), coreVersion, wxNullColour },
				{ _("aMuleGUI"), ownVersion, wxNullColour },
			};
			for (const auto &row : rows) {
				grid->Add(new wxStaticText(dlg, wxID_ANY, row.label),
					0,
					wxALIGN_CENTRE_VERTICAL);
				wxStaticText *value = new wxStaticText(dlg, wxID_ANY, row.value);
				if (row.colour.IsOk()) {
					value->SetForegroundColour(row.colour);
				}
				grid->Add(value, 0, wxALIGN_CENTRE_VERTICAL);
			}
		},
		differs ? wxString("amule:client_red") : wxString("amule:client_green"),
		differs ? *wxRED : wxNullColour);
}

void CamuleDlg::ShowUserCount(const wxString &info)
{
	wxStaticText *label = CastChild("userLabel", wxStaticText);

	// Update Kad tab
	m_serverwnd->UpdateKadInfo();

	UpdateStatusLabel(label, info);
}

void CamuleDlg::ShowTransferRate()
{
	const double upBytes = static_cast<double>(theStats::GetDisplayUploadRate());
	const double downBytes = static_cast<double>(theStats::GetDisplayDownloadRate());
	const double kBpsUp = upBytes / 1024.0;
	const double kBpsDown = downBytes / 1024.0;
	const double upOverhead = static_cast<double>(theStats::GetDisplayUpOverheadRate());
	const double downOverhead = static_cast<double>(theStats::GetDisplayDownOverheadRate());
	const bool showMBpsUp = kBpsUp >= 1024.0;
	const bool showMBpsDown = kBpsDown >= 1024.0;
	const double up = showMBpsUp ? kBpsUp / 1024.0 : kBpsUp;
	const double down = showMBpsDown ? kBpsDown / 1024.0 : kBpsDown;
	const wxString upUnit = showMBpsUp ? _(" MiB/s") : _(" KiB/s");
	const wxString downUnit = showMBpsDown ? _(" MiB/s") : _(" KiB/s");
	const bool showOverhead = thePrefs::ShowOverhead();

	TransferRateLabel *upload = CastChild("uploadRateLabel", TransferRateLabel);
	TransferRateLabel *download = CastChild("downloadRateLabel", TransferRateLabel);
	const bool uploadChanged = upload->UpdateRate(
		TransferRateLabel::FormatRate(upBytes, upOverhead, showOverhead), showOverhead);
	const bool downloadChanged = download->UpdateRate(
		TransferRateLabel::FormatRate(downBytes, downOverhead, showOverhead), showOverhead);
	if (uploadChanged || downloadChanged) {
		RelayoutLabelStrip(upload);
	}
	if (!upload->GetToolTip()) {
#ifdef CLIENT_GUI
		// Older daemons still send longer averages in the same compatible speed fields.
		const wxString tip = _(
			"Transfer speeds are reported by the daemon. Total upload includes control traffic; "
			"peer upload speeds include file packets only. Values in parentheses show protocol "
			"overhead in KiB/s.");
#else
		const wxString tip = _("Live speeds are averaged over the last second. Total upload includes "
				       "control traffic; "
				       "peer upload speeds include file packets only. Values in parentheses "
				       "show protocol overhead in KiB/s.");
#endif
		for (wxWindow *window : { static_cast<wxWindow *>(upload),
			     static_cast<wxWindow *>(download),
			     FindWindow("uploadRateCaption"),
			     FindWindow("downloadRateCaption") }) {
			window->SetToolTip(tip);
		}
	}

	// Show upload/download speed in title
	if (thePrefs::GetShowRatesOnTitle()) {
		// The title keeps its compact combined rate display.
		wxString UpDownSpeed =
			CFormat(_("Up: %.1f%s | Down: %.1f%s")) % up % upUnit % down % downUnit;
		if (thePrefs::GetShowRatesOnTitle() == 1) {
			SetTitle(theApp->m_FrameTitle + " -- " + UpDownSpeed);
		} else {
			SetTitle(UpDownSpeed + " -- " + theApp->m_FrameTitle);
		}
	}

	wxASSERT((m_wndTaskbarNotifier != NULL) == thePrefs::UseTrayIcon());
	if (m_wndTaskbarNotifier) {
		// set trayicon-icon
		const int percentDown =
			BandwidthRateConversion::ToPercent(kBpsDown, thePrefs::GetMaxGraphDownloadRate());
		UpdateTrayIcon(percentDown);

		wxString rates;
		if (showOverhead) {
			rates = CFormat(_("Up: %.1f%s (%.1f) | Down: %.1f%s (%.1f)")) % up % upUnit %
				(upOverhead / 1024.0) % down % downUnit % (downOverhead / 1024.0);
		} else {
			rates = CFormat(_("Up: %.1f%s | Down: %.1f%s")) % up % upUnit % down % downUnit;
		}
		rates.Truncate(50); // Max size 50

		wxString buffer2;
		if (theApp->IsConnected()) {
			buffer2 = CFormat(_("aMule (%s | Connected)")) % rates;
		} else {
			buffer2 = CFormat(_("aMule (%s | Disconnected)")) % rates;
		}
		m_wndTaskbarNotifier->SetTrayToolTip(buffer2);
	}

	wxStaticBitmap *bmp = CastChild("transferImg", wxStaticBitmap);
	static const char *const speedArt[] = { "amule:status_speed_idle",
		"amule:status_speed_down",
		"amule:status_speed_up",
		"amule:status_speed_both" };
	bmp->SetBitmap(wxArtProvider::GetBitmapBundle(
		speedArt[(kBpsUp > 0.01 ? 2 : 0) + (kBpsDown > 0.01 ? 1 : 0)]));
}

void CamuleDlg::DlgShutDown()
{
	// Are we already shutting down or still on init?
	if (m_is_safe_state == false) {
		return;
	}

	// we are going DOWN
	m_is_safe_state = false;

	// Stop the GUI Timer
	delete gui_timer;
	m_transferwnd->downloadlistctrl->DeleteAllItems();

	// We want to delete the systray too!
	RemoveSystray();
}

void CamuleDlg::OnClose(wxCloseEvent &evt)
{
	// Gated on the tray icon because on Linux and Windows it is the only way back once the
	// frame is hidden. Deliberately a plain Show(false) rather than HideToTray(): on macOS the
	// Dock icon stays, which is what the close button is supposed to leave behind there, and
	// the Dock-reopen handler brings the window back from it.
	bool hideOnClose = thePrefs::HideOnClose() && thePrefs::UseTrayIcon();
	// Quit menus (Cmd+Q, Dock right-click Quit, tray-icon Exit) all either pass force=true to
	// Close() or set the app's IsQuitting() flag from OnQueryEndSession. Either signal bypasses
	// the hide-on-close branch, so HideOnClose only governs the red close-button gesture.
	if (hideOnClose && evt.CanVeto() && !theApp->IsQuitting()) {
		Show(false);
		evt.Veto();
		return;
	}

	// This will be here till the core close is != app close
	if (evt.CanVeto() && thePrefs::IsConfirmExitEnabled()) {
		if (wxNO == theApp->ShowAlert(wxString(CFormat(_("Do you really want to exit %s?")) %
						       theApp->GetMuleAppName()),
				    wxString(_("Exit confirmation")),
				    wxYES_NO | wxNO_DEFAULT,
				    this)) {
			evt.Veto();
			// User cancelled the quit. Clear the IsQuitting flag so a subsequent close-button
			// click respects HideOnClose again (the flag was set by tray-Exit / Dock-Quit but the
			// operation did not go through).
			theApp->ResetQuitting();
			return;
		}
	}

	SaveGUIPrefs();

	Enable(false);
	Show(false);

	theApp->ShutDown(evt);
}

void CamuleDlg::OnActivate(wxActivateEvent &evt)
{
	evt.Skip();
	if (evt.GetActive() && m_is_safe_state && thePrefs::SuggestClipboardLinks()) {
		// Read after the focus event finishes, when Wayland permits clipboard access.
		CallAfter(&CamuleDlg::OfferClipboardLinks);
	}
}

void CamuleDlg::OfferClipboardLinks()
{
	auto canRead = [this]() {
		return m_is_safe_state && IsActive() && !IsIconized() && IsShown() &&
		       thePrefs::SuggestClipboardLinks();
	};
	auto readClipboard = []() -> wxString {
		wxTextDataObject data;
		if (wxTheClipboard->IsOpened()) {
			return {};
		}
		wxClipboardLocker locker;
		if (!locker ||
			(!wxTheClipboard->IsSupported(wxDF_UNICODETEXT) &&
				!wxTheClipboard->IsSupported(wxDF_TEXT)) ||
			!wxTheClipboard->GetData(data)) {
			return {};
		}
		return data.GetText();
	};
	using State = ClipboardLinkSuggestion::LinkState;
	auto classify = [](const wxString &link) {
		wxString uri = link;
		if (CMagnetURI::IsMagnet(uri)) {
			uri = CMagnetED2KConverter(uri).GetED2KLink();
		}
		if (!uri.Left(7).IsSameAs("ed2k://", false)) {
			return State::Invalid;
		}
		// Match the normal Add links path, which also supplies a missing final slash.
		if (!uri.EndsWith("/")) {
			uri += "/";
		}
		try {
			std::unique_ptr<CED2KLink> parsed(CED2KLink::CreateLinkFromUrl(uri));
			if (!parsed || parsed->GetKind() != CED2KLink::kFile) {
				return State::Invalid;
			}
			const auto &hash = static_cast<const CED2KFileLink *>(parsed.get())->GetHashKey();
#ifdef CLIENT_GUI
			for (const auto &entry : *theApp->downloadqueue) {
				if (entry.second->GetFileHash() == hash) {
					return State::AlreadyQueued;
				}
			}
			for (const auto &entry : *theApp->sharedfiles) {
				if (entry.second->GetFileHash() == hash) {
					return State::AlreadyQueued;
				}
			}
#else
			if (theApp->downloadqueue->GetFileByID(hash) ||
				theApp->sharedfiles->GetFileByID(hash)) {
				return State::AlreadyQueued;
			}
#endif
			return State::Available;
		} catch (const wxString &) {
			// Invalid clipboard input is not a user-initiated download: don't log it.
			return State::Invalid;
		}
	};
	OfferClipboardLinksToField(CastChild("FastEd2kLinks", CMuleTextCtrl),
		m_clipboardLinkSuggestion,
		canRead,
		readClipboard,
		classify);
}

void CamuleDlg::OnBnClickedFast(wxCommandEvent &WXUNUSED(evt))
{
	CMuleTextCtrl *ctl = CastChild("FastEd2kLinks", CMuleTextCtrl);

	// Nothing typed yet -- only the placeholder hint is on screen.
	if (ctl->IsShowingPlaceholder()) {
		return;
	}

	// Split on real line breaks: on MSW, GetLineText() returns wrapped screen
	// lines, which cuts a long link in two.
	wxArrayString links;
	wxStringTokenizer lines(ctl->GetValue(), "\r\n", wxTOKEN_STRTOK);
	while (lines.HasMoreTokens()) {
		wxString strlink = lines.GetNextToken();
		strlink.Trim(true);
		strlink.Trim(false);
		if (!strlink.IsEmpty()) {
			links.Add(strlink);
		}
	}

	ctl->SetValue("");
	ctl->RefreshPlaceholder();

	theApp->downloadqueue->AddLinks(links, m_transferwnd->downloadlistctrl->GetCategory());
}

// Formerly known as LoadRazorPrefs()
bool CamuleDlg::LoadGUIPrefs(bool override_pos, bool override_size)
{
	// Create a config base for loading razor preferences
	wxConfigBase *config = wxConfigBase::Get();
	// If config haven't been created exit without loading
	if (config == NULL) {
		return false;
	}

	// The section where to save in in file
	wxString section = "/Razor_Preferences/";

	// Get window size and position
	int x1 = 0;
	int y1 = 0;
	const bool hasX = config->Read(section + "MAIN_X_POS", &x1);
	const bool hasY = config->Read(section + "MAIN_Y_POS", &y1);
	int x2 = config->Read(section + "MAIN_X_SIZE", -1);
	int y2 = config->Read(section + "MAIN_Y_SIZE", -1);

	int maximized = config->Read(section + "Maximized", 01);

	// Kry - Random usable pos for m_srv_split_pos
	m_srv_split_pos = config->Read(section + "SRV_SPLITTER_POS", 463l);
	std::vector<wxRect> workAreas;
	size_t primaryDisplay = 0;
	for (unsigned i = 0; i < wxDisplay::GetCount(); ++i) {
		const wxDisplay display(i);
		workAreas.push_back(display.GetClientArea());
		if (display.IsPrimary()) {
			primaryDisplay = i;
		}
	}
	CWindowRestoreOptions options;
	options.hasSavedPosition = hasX && hasY;
	options.overridePosition = override_pos;
	options.overrideSize = override_size;
#ifdef __WXGTK__
	// Preserve the first-run fallback for window managers without Maximize().
	options.useWorkAreaForMissingSize = true;
#endif
	const wxRect restored = RestoreWindowRect(GetRect(),
		wxRect(x1, y1, x2, y2),
		workAreas,
		FromDIP(wxSize(320, 240)),
		FromDIP(50),
		primaryDisplay,
		options);
	// -1 is a real coordinate on desktops extending left or above the primary display.
	SetSize(restored, wxSIZE_ALLOW_MINUS_ONE);
	m_windowGeometry.Remember(GetRect(), false, false);
#ifndef __WXGTK__
	if (!override_size && (x2 <= 0 || y2 <= 0)) {
		Maximize();
	}
#endif

	if (!override_size && !override_pos && maximized) {
		Maximize();
	}
#ifdef __WXMAC__
	// The maximize event comes before the new bounds.
	if (IsMaximized()) {
		m_windowGeometry.Remember(GetRect(), true, false);
	}
#endif

	return true;
}

bool CamuleDlg::SaveGUIPrefs()
{
	/* Razor 1a - Modif by MikaelB
	   Save client size and position */

	// Create a config base for saving razor preferences
	wxConfigBase *config = wxConfigBase::Get();
	// If config haven't been created exit without saving
	if (config == NULL) {
		return false;
	}
	// The section where to save in in file
	wxString section = "/Razor_Preferences/";

	CacheLastShownGeometry();
	// A window that never left the tray has not applied its saved state, so keep what is in the file.
	if (m_wasShown && m_windowGeometry.IsValid()) {
		const wxRect &normal = m_windowGeometry.GetNormalRect();
		config->Write(section + "MAIN_X_POS", (long)normal.x);
		config->Write(section + "MAIN_Y_POS", (long)normal.y);
		config->Write(section + "MAIN_X_SIZE", (long)normal.width);
		config->Write(section + "MAIN_Y_SIZE", (long)normal.height);
		config->Write(section + "Maximized", (long)(m_windowGeometry.IsMaximized() ? 1 : 0));
	}

	// Saving sash position of splitter in server window
	config->Write(section + "SRV_SPLITTER_POS", (long)m_srv_split_pos);

	config->Flush(true);

	/* End modif */

	return true;
}

void CamuleDlg::OnShow(wxShowEvent &evt)
{
	// When the window becomes visible the iconized state is effectively cleared --
	// Iconize(false) on a non-iconized window does not fire wxIconizeEvent on every platform,
	// so IsTrayLogicallyIconized() would otherwise stay sticky from a previous
	// minimize-to-tray cycle.
	if (evt.IsShown()) {
		m_iconized_logical = false;
		if (m_kademliawnd) {
			m_kademliawnd->CallAfter(&CKadDlg::ShowContactDistribution);
		}
#ifdef CLIENT_GUI
		// Restored from the tray (tray click/menu, or an un-hide after HideOnClose), which
		// never fires wxIconizeEvent -- see OnMinimize for the other half of issue #806.
		theApp->OnMainWindowRestored();
#endif
	} else {
		DismissComboPopups(this);
	}
#ifdef __WXGTK__
	// SNI tray menus are static between rebuilds, so the "Show aMule"/"Hide aMule" entry's
	// label can drift out of sync when the window is hidden via paths that do not go through
	// CMuleTrayIcon::DoShowHide (close-button HideOnClose, minimize-to-tray, a programmatic
	// Show(false)). Re-tracking visibility here keeps the menu honest across every entry point.
	if (m_wndTaskbarNotifier) {
		m_wndTaskbarNotifier->RebuildMenu();
	}
#endif
	evt.Skip();
}

void CamuleDlg::OnMinimize(wxIconizeEvent &evt)
{
	// Snapshot the iconize state straight from the event -- wxFrame's IsIconized() is
	// unreliable on wxGTK during the minimize-button transition, so consumers that need to know
	// read IsTrayLogicallyIconized() instead.
	m_iconized_logical = evt.IsIconized();
	if (evt.IsIconized()) {
		DismissComboPopups(this);
	} else if (m_kademliawnd) {
		m_kademliawnd->CallAfter(&CKadDlg::ShowContactDistribution);
	}

#ifdef CLIENT_GUI
	// Coming back from the taskbar/Dock with a reconnect running quietly behind the window:
	// now that there is a frozen window to explain, put the dialog up. OnShow covers the same
	// for the tray paths, which hide the frame without ever iconizing it.
	if (IsVisibleToUser()) {
		theApp->OnMainWindowRestored();
	}
#endif

#ifdef __WXGTK__
	// SNI tray menu is built once and held; iconize does not fire EVT_SHOW so OnShow's
	// RebuildMenu() does not run. Push the refresh from here so the "Show aMule"/"Hide aMule"
	// label follows iconize transitions too.
	if (m_wndTaskbarNotifier) {
		m_wndTaskbarNotifier->RebuildMenu();
	}
#endif
// Evil Hack: check if the mouse is inside the window. Linux only -- the heuristic filters
// spurious iconize events from window-manager state changes (workspace switches, etc.). On
// macOS it can return NULL during the yellow-button minimize transition itself, which would
// silently skip the hide-to-tray branch entirely.
#if !defined(__WINDOWS__) && !defined(__WXMAC__)
	if (wxFindWindowAtPoint(wxGetMousePosition()))
#endif
	{
		if (m_prefsDialog && m_prefsDialog->IsShown()) {
			// Veto.
		} else {
			if (m_wndTaskbarNotifier && thePrefs::DoMinToTray()) {
				if (evt.IsIconized()) {
					HideToTray();
				} else {
					RestoreMainWindow();
				}
			} else {
				evt.Skip();
			}
		}
	}
}

void CamuleDlg::LogGuiHeartbeat()
{
	AddDebugLogLineN(logGUI,
		CFormat("Heartbeat: paints=%u page=%d onscreen=%d shown=%d iconized=%d active=%d frozen=%d") %
			m_contentPaints % static_cast<int>(m_nActiveDialog) %
			static_cast<int>(m_activewnd && m_activewnd->IsShownOnScreen()) %
			static_cast<int>(IsShown()) % static_cast<int>(m_iconized_logical) %
			static_cast<int>(IsActive()) % static_cast<int>(IsFrozen()));
	m_contentPaints = 0;
	// With a repaint always pending, paints=0 on the next line means the toolkit stopped drawing
	// this window while its event loop kept running.
	m_contentPanel->Refresh();
}

void CamuleDlg::OnGUITimer(wxTimerEvent &WXUNUSED(evt))
{
	// Former TimerProc section

	static uint32 msPrev1, msPrev5, msPrevHeartbeat;

	uint32 msCur = theStats::GetUptimeMillis();

	// can this actually happen under wxwin ?
	if (!SafeState()) {
		return;
	}

	if (theLogger.IsEnabled(logGUI) && msCur - msPrevHeartbeat > 60000) {
		msPrevHeartbeat = msCur;
		LogGuiHeartbeat();
	}

#ifndef CLIENT_GUI
	static uint32 msPrevGraph, msPrevStats;
	int msGraphUpdate = thePrefs::GetTrafficOMeterInterval() * 1000;
	if ((msGraphUpdate > 0) && ((msCur / msGraphUpdate) > (msPrevGraph / msGraphUpdate))) {
		// trying to get the graph shifts evenly spaced after a change in the update period
		msPrevGraph = msCur;

		GraphUpdateInfo update = theApp->m_statistics->GetPointsForUpdate();

		m_statisticswnd->UpdateStatGraphs(theStats::GetPeakConnections(), update);
		m_kademliawnd->UpdateGraph(update);
	}

	int sStatsUpdate = thePrefs::GetStatsInterval();
	if ((sStatsUpdate > 0) && ((int)(msCur - msPrevStats) > sStatsUpdate * 1000)) {
		if (m_statisticswnd->IsShownOnScreen()) {
			msPrevStats = msCur;
			m_statisticswnd->ShowStatistics();
		}
	}
#endif

	if (msCur - msPrev5 > 5000) { // every 5 seconds
		msPrev5 = msCur;
		if (thePrefs::ShowCatTabInfos() &&
			theApp->amuledlg->m_activewnd == theApp->amuledlg->m_transferwnd) {
			m_transferwnd->UpdateCatTabTitles();
		}
		m_kademliawnd->UpdateNodeCount(CStatistics::GetKadNodes());

#if defined(ENABLE_VERSION_CHECK) && defined(CLIENT_GUI)
		// amulegui periodic re-check (daily). amulegui is not a CamuleApp, so it has no core
		// engine and re-runs its own CVersionCheck. Fires immediately the first time the
		// preference is enabled at runtime. StartupVersionCheck() is a no-op while a check is
		// already in flight.
		if (thePrefs::GetCheckNewVersion() &&
			(m_lastGuiVersionCheck == 0 ||
				time(nullptr) - m_lastGuiVersionCheck >= 24 * 60 * 60)) {
			StartupVersionCheck();
		}
#endif
	}

	if (msCur - msPrev1 > 1000) { // every second
		msPrev1 = msCur;
		// Paint live list rows and totals from the same published core snapshots.
#ifndef CLIENT_GUI
		if (m_transferwnd && m_transferwnd->downloadlistctrl) {
			m_transferwnd->downloadlistctrl->RefreshDeferred();
		}
		if (m_sharedfileswnd && m_sharedfileswnd->sharedfilesctrl) {
			m_sharedfileswnd->sharedfilesctrl->RefreshDeferred();
		}
#endif
		ShowTransferRate();
		if (m_transferwnd && m_transferwnd->clientlistctrl &&
			m_activewnd == static_cast<wxWindow *>(m_transferwnd) &&
			m_transferwnd->clientlistctrl->GetShowing()) {
			m_transferwnd->clientlistctrl->SyncA4AFRows();
			m_transferwnd->clientlistctrl->RefreshWaitingSources();
		}

		// The clients page shows live speeds and transfer totals, so it wants a per-second
		// refresh -- and no more. This timer fires at 10 Hz, so outside this block the whole
		// sweep ran ten times a second: every peer the core knows re-read, both panes rebuilt and
		// the known-client store reconciled, for a display that changes once a second at most.
		if (m_clientswnd && m_activewnd == static_cast<wxWindow *>(m_clientswnd)) {
			m_clientswnd->UpdateAll();
		}
		if (m_CurrentBlinkBitmap == Toolbar_Blink) {
			m_CurrentBlinkBitmap = Toolbar_Messages;
			SetMessagesTool();
		} else {
			if (m_BlinkMessages) {
				m_CurrentBlinkBitmap = Toolbar_Blink;
				SetMessagesTool();
			}
		}
#ifndef CLIENT_GUI
		// Animate the search progress bar for the visible tab while the search window is up.
		// This is the periodic tick the cosmetic Kad ramp needs -- a Kad search has no
		// per-result notify to drive it -- and refreshes a running ed2k percent too. amulegui
		// drives the same bar from EC instead.
		if (m_searchwnd && m_searchwnd->IsShown()) {
			m_searchwnd->RefreshVisibleTabProgress();
		}
#endif

		// Free space moves on its own as the part files grow, so it is
		// refreshed on the clock rather than when a list changes.
		UpdateFreeSpaceLabels();
	}
}

void CamuleDlg::SetMessagesTool()
{
	wxWindowUpdateLocker freezer(m_wndToolbar);
	m_wndToolbar->SetToolNormalBitmap(ID_BUTTONMESSAGES, m_tblist[m_CurrentBlinkBitmap]);
}

void CamuleDlg::LaunchUrl(const wxString &url)
{
	wxString cmd;

	cmd = thePrefs::GetBrowser();
	wxString tmp = url;
	// Pipes cause problems, so escape them
	tmp.Replace("|", "%7C");

	if (!cmd.IsEmpty()) {
		if (!cmd.Replace("%s", tmp)) {
			// No %s found, just append the url
			cmd += " " + tmp;
		}

#ifdef __WINDOWS__
		cmd = ExternalCommand::WithAbsoluteProgram(cmd); // empty if not found
#endif
		// Inside an AppImage, launch the browser with a sanitized environment so it loads
		// system libraries rather than the bundled ones (#334); a no-op copy elsewhere.
		CTerminationProcess *p = new CTerminationProcess(cmd);
		wxExecuteEnv execEnv;
		const bool sanitized = AppImageEnv::GetSanitizedExecEnv(execEnv);
		if (!cmd.IsEmpty() && wxExecute(cmd, wxEXEC_ASYNC, p, sanitized ? &execEnv : nullptr)) {
			AddLogLineN(_("Launch Command: ") + cmd);
			return;
		} else {
			delete p;
		}
	} else {
		wxLaunchDefaultBrowser(tmp);
		return;
	}
	// Unable to execute browser. But this error message doesn't make sense,
	// cosidering that you _can't_ set the browser executable path... =/
	wxLogError("Unable to launch browser. Please set correct browser executable path in Preferences.");
}

bool CamuleDlg::Check_and_Init_Skin()
{
	bool ret = true;
	wxString skinFileName(thePrefs::GetSkin());

	if (skinFileName.IsEmpty() || skinFileName.IsSameAs(_("- default -"))) {
		return false;
	}

	wxString userDir(JoinPaths(thePrefs::GetConfigDir(), "skins") + wxFileName::GetPathSeparator());

	wxStandardPathsBase &spb(wxStandardPaths::Get());
#ifdef __WINDOWS__
	// Windows portable layout: amule.exe lives in bin\ and installable data (skins, ...) in
	// ..\share\amule\. wx returns the exe directory for both GetPluginsDir() and GetDataDir()
	// on Windows, so relocate to the FHS-style path the installer actually populates. Has to
	// match the Preferences enumeration, or the dropdown would offer a skin we cannot load.
	wxString dataDir(JoinPaths(JoinPaths(spb.GetDataDir(), ".."), "share"));
	dataDir = JoinPaths(dataDir, "amule");
#elif defined(__WXMAC__)
	wxString dataDir(spb.GetDataDir());
#else
	wxString dataDir(spb.GetDataDir().BeforeLast('/') + "/amule");
#endif
	wxString systemDir(JoinPaths(dataDir, "skins") + wxFileName::GetPathSeparator());

	skinFileName.Replace("User:", userDir);
	skinFileName.Replace("System:", systemDir);

	m_skinFileName.Assign(skinFileName);
	if (!m_skinFileName.FileExists()) {
		AddLogWarningC(CFormat(_("Skin directory '%s' does not exist")) % skinFileName);
		ret = false;
	} else if (!m_skinFileName.IsFileReadable()) {
		AddLogWarningC(CFormat(_("WARNING: Unable to open skin file '%s' for read")) % skinFileName);
		ret = false;
	}

	wxFFileInputStream in(m_skinFileName.GetFullPath());
	wxZipInputStream zip(in);
	wxZipEntry *entry;

	while ((entry = zip.GetNextEntry()) != NULL) {
		wxZipEntry *&current = cat[entry->GetInternalName()];
		delete current;
		current = entry;
	}

	return ret;
}

namespace
{
// Skin art has one size: add a smooth 2x upscale for hi-DPI screens. A mask becomes alpha first,
// because high-quality scaling of a masked image smears the mask colour into the icon edges.
wxBitmapBundle SkinBundle(const wxImage &image)
{
	wxImage smooth = image.Copy();
	if (!smooth.HasAlpha()) {
		smooth.InitAlpha();
	}
	return wxBitmapBundle::FromBitmaps(wxBitmap(image),
		wxBitmap(smooth.Scale(image.GetWidth() * 2, image.GetHeight() * 2, wxIMAGE_QUALITY_HIGH)));
}
} // namespace

void CamuleDlg::Add_Skin_Icon(const wxString &iconName, const wxBitmapBundle &stdIcon, bool useSkins)
{
	wxImage new_image;
	if (useSkins) {
		wxFFileInputStream in(m_skinFileName.GetFullPath());
		wxZipInputStream zip(in);

		ZipCatalog::iterator it = cat.find(wxZipEntry::GetInternalName(iconName + ".png"));
		if (it != cat.end()) {
			zip.OpenEntry(*it->second);
			if (!new_image.LoadFile(zip, wxBITMAP_TYPE_PNG)) {
				AddLogLineN(LOG_DIAGNOSTIC("Warning: Error loading icon for ") + iconName);
				useSkins = false;
			}
		} else {
			AddLogLineN(LOG_DIAGNOSTIC("Warning: Can't load icon for ") + iconName);
			useSkins = false;
		}
	}

	if (iconName.StartsWith("Client_")) {
		m_clientImages.Add(useSkins ? SkinBundle(new_image) : stdIcon);
	} else if (iconName.StartsWith("Toolbar_")) {
		if (!useSkins) {
			// The built-in toolbar art ships as an SVG twin through CamuleArtProvider
			// ("amule:toolbar_<name>"), which wx rasterizes at whatever size/DPI the
			// toolbar asks for. An active skin keeps full control: its PNG takes the
			// raster path below instead.
			//
			// CCtypeAsciiScope pins LC_CTYPE to "C" so wxString::Lower() stays
			// ASCII-correct when folding "Toolbar_Foo" to the art id: in a Turkic locale
			// it would map 'I' to the dotless 'i'.
			CCtypeAsciiScope asciiCtype;
			wxBitmapBundle art = wxArtProvider::GetBitmapBundle(
				CamuleArtProvider::MakeId(iconName.Lower()), wxART_TOOLBAR, wxSize(32, 32));
			if (!art.IsOk()) {
				// Every built-in toolbar icon ships embedded in icon_data.c, generated from
				// the same src/icons/ sources CamuleArtProvider reads -- this can only fail
				// with a broken build, not a reachable runtime condition. Fall back to a
				// generic stock icon rather than shipping a bespoke raster twin of each
				// toolbar asset for an error path that cannot happen.
				AddLogLineN(LOG_DIAGNOSTIC("Warning: Could not load built-in icon for ") +
					    iconName);
				art = wxArtProvider::GetBitmapBundle(
					wxART_MISSING_IMAGE, wxART_TOOLBAR, wxSize(32, 32));
			}
			m_tblist.push_back(art);
			return;
		}
		m_tblist.push_back(SkinBundle(new_image));
	}
}

void CamuleDlg::Apply_Clients_Skin()
{
	bool useSkins = Check_and_Init_Skin();

	m_clientImages.Clear();
	for (int i = 0; i < CLIENT_SKIN_SIZE; ++i) {
		// Skins draw these as overlays for a corner of the client icon. The name cell draws
		// them as badges beside it, so they always use the built-in art.
		const bool badge = i == Client_SecIdent_Smiley || i == Client_BadGuy_Smiley ||
				   i == Client_CreditsYellow_Smiley || i == Client_Encryption_Smiley;
		Add_Skin_Icon("Client_" + m_clientSkinNames[i], clientImages(i), useSkins && !badge);
	}
}

namespace
{
// The macOS Navigate menu (see the __WXMAC__ branch of the ctor) renders its own
// "\tAlt+N"-style accelerator spec using the platform's native glyph automatically -- Cocoa
// substitutes Alt for the Option symbol when it draws a real NSMenuItem key equivalent.
// Toolbar tooltips are plain text, though, so wx never touches them; spell out the
// platform-correct suffix by hand to match what the menu right above it already shows
// (amule-org/amule#642 follow-up).
wxString TabAccelSuffix(const wxString &letter)
{
#ifdef __WXMAC__
	// Built from the codepoint, not a raw literal, so it cannot be mangled by a narrow->wide
	// conversion through a non-UTF-8 system encoding -- macOS reports GetSystemEncodingName()
	// as Mac OS Roman, which is why #318 had to force UTF-8 under __WXOSX__ elsewhere.
	return " (" + wxString(wxUniChar(0x2325)) + letter + ")"; // U+2325 OPTION KEY
#else
	return " (Alt+" + letter + ")";
#endif
}
} // namespace

void CamuleDlg::Apply_Toolbar_Skin(wxToolBar *wndToolbar)
{
	bool useSkins = Check_and_Init_Skin();

	// Clear the toolbar image list
	m_tblist.clear();

	// Add the images to the image list, in ToolbarSkinEnum order. wxNullBitmap: Add_Skin_Icon
	// only falls back to its stdIcon argument when no skin is active AND the built-in
	// CamuleArtProvider lookup failed -- see the comment there for why that combination cannot
	// happen with a correct build, so there is no bespoke bitmap to pass.
	Add_Skin_Icon("Toolbar_Network", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Transfers", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Search", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Shared", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Messages", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Clients", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Stats", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Prefs", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Import", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_About", wxNullBitmap, useSkins);
	Add_Skin_Icon("Toolbar_Blink", wxNullBitmap, useSkins);

	// Build aMule toolbar
	wndToolbar->SetMargins(0, 0);

	wndToolbar->AddTool(ID_BUTTONNETWORKS,
		_("Networks"),
		m_tblist[Toolbar_Network],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Networks Window") + TabAccelSuffix("N"));
	wndToolbar->AddTool(ID_BUTTONSEARCH,
		_("Searches"),
		m_tblist[Toolbar_Search],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Searches Window") + TabAccelSuffix("S"));
	wndToolbar->AddTool(ID_BUTTONDOWNLOADS,
		_("Downloads"),
		m_tblist[Toolbar_Transfers],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Downloads Window") + TabAccelSuffix("T"));
	wndToolbar->AddTool(ID_BUTTONSHARED,
		_("Shared files"),
		m_tblist[Toolbar_Shared],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Shared Files Window") + TabAccelSuffix("F"));
	wndToolbar->AddTool(ID_BUTTONCLIENTS,
		_("Clients"),
		m_tblist[Toolbar_Clients],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Clients Window") + TabAccelSuffix("C"));
	wndToolbar->AddTool(ID_BUTTONMESSAGES,
		_("Messages"),
		m_tblist[Toolbar_Messages],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Messages Window") + TabAccelSuffix("M"));
	wndToolbar->AddTool(ID_BUTTONSTATISTICS,
		_("Statistics"),
		m_tblist[Toolbar_Stats],
		wxNullBitmap,
		wxITEM_CHECK,
		_("Statistics Graph Window") + TabAccelSuffix("G"));
	wndToolbar->AddSeparator();
	wndToolbar->AddTool(ID_BUTTONNEWPREFERENCES,
		_("Preferences"),
		m_tblist[Toolbar_Prefs],
		wxNullBitmap,
		wxITEM_NORMAL,
		_("Preferences Settings Window") + TabAccelSuffix("P"));
#ifndef CLIENT_GUI
	wndToolbar->AddTool(ID_BUTTONIMPORT,
		_("Import"),
		m_tblist[Toolbar_Import],
		wxNullBitmap,
		wxITEM_NORMAL,
		_("The partfile importer tool"));
#endif
	wndToolbar->AddTool(
		ID_ABOUT, _("About"), m_tblist[Toolbar_About], wxNullBitmap, wxITEM_NORMAL, _("About/Help"));

	wndToolbar->ToggleTool(ID_BUTTONDOWNLOADS, true);

	// Needed for non-GTK platforms, where the
	// items don't get added immediately.
	wndToolbar->Realize();

	ShowConnectionState();
}

void CamuleDlg::Create_Toolbar(bool orientation)
{
	Freeze();
	// Create ToolBar from the one designed by wxDesigner (BigBob)
	wxToolBar *current = GetToolBar();

	wxASSERT(current == m_wndToolbar);

	if (current) {
		bool oldorientation = ((current->GetWindowStyle() & wxTB_VERTICAL) == wxTB_VERTICAL);
		if (oldorientation != orientation) {
			current->Destroy();
			SetToolBar(NULL); // Remove old one if present
			m_wndToolbar = NULL;
		} else {
			current->ClearTools();
		}
	}

	if (!m_wndToolbar) {
		m_wndToolbar =
			CreateToolBar((orientation ? wxTB_VERTICAL : wxTB_HORIZONTAL) | int(wxNO_BORDER) |
				      wxTB_TEXT | wxTB_FLAT | wxCLIP_CHILDREN | wxTB_NODIVIDER);

		// No SetToolBitmapSize() here: the tools are wxBitmapBundles, so the toolbar derives the
		// bitmap size from the bundles' default (32 DIP) size and scales it with the monitor's
		// DPI. Forcing a fixed size would pin the icons at 32 physical pixels again.
	}

	Apply_Toolbar_Skin(m_wndToolbar);

	Thaw();

#ifdef __WXMSW__
	// wxMSW's native toolbar control measures itself once, at the moment AddTool / Realize is
	// called inside Apply_Toolbar_Skin. When Create_Toolbar runs from the preferences-OK path
	// (vertical orientation toggle), the frame is at its current settled size but the new
	// toolbar's internal measurement races against the outer sizer's pending re-layout -- the
	// toolbar ends up rendered at the wrong width and does not resize on its own until
	// something (e.g. a ShowConnectionState update from an incoming connection) forces a
	// paint. Defer Realize + Layout to the next event loop iteration so the toolbar measures
	// against the post-layout geometry. (#800)
	CallAfter([this]() {
		if (m_wndToolbar) {
			m_wndToolbar->Realize();
			if (GetSizer()) {
				GetSizer()->Layout();
			}
		}
	});
#endif
}

void CamuleDlg::CacheLastShownGeometry()
{
	// Show() and the saved preferences need the bounds from before fullscreen. A hidden window
	// can have lost its fullscreen or maximized state but not its size.
	if (!IsShown() || IsFullScreen()) {
		return;
	}
	const wxRect rect = GetRect();
	bool maximized = IsMaximized();
#ifdef __WXMAC__
	maximized = maximized || m_windowGeometry.IsStillMaximized(rect);
#endif
	// wxGTK may deliver the iconize event before IsIconized() reflects it.
	m_windowGeometry.Remember(rect, maximized, IsIconized() || m_iconized_logical);
}

void CamuleDlg::OnMainGUIMaximize(wxMaximizeEvent &evt)
{
	// Idle events may stop while the frame is inactive or minimized. Remember
	// the restore state as soon as the native maximize notification arrives.
	m_windowGeometry.Remember(GetRect(), true, false);
	evt.Skip();
}

void CamuleDlg::OnMainGUIIdle(wxIdleEvent &evt)
{
	// Window managers can move a frame before its maximized state is delivered.
	// Sampling at idle lets those events settle so transitional bounds cannot
	// replace the normal restore position.
	CacheLastShownGeometry();
	evt.Skip();
}

void CamuleDlg::OnMainGUISizeChange(wxSizeEvent &evt)
{
	wxFrame::OnSize(evt);
	if (m_transferwnd && m_transferwnd->clientlistctrl) {
		// Transfer window's splitter set again if it's hidden.
		if (!m_transferwnd->clientlistctrl->GetShowing()) {
			int height = m_transferwnd->clientlistctrl->GetSize().GetHeight();
			wxSplitterWindow *splitter = CastChild("splitterWnd", wxSplitterWindow);
			height += splitter->GetWindow1()->GetSize().GetHeight();
			splitter->SetSashPosition(height);
		}
	}
}

void CamuleDlg::OnKeyPressed(wxKeyEvent &event)
{
	if (event.GetKeyCode() == WXK_F1) {
		// Ctrl/Alt/Shift must not be pressed, to avoid
		// conflicts with other (global) shortcuts.
		if (!event.HasModifiers() && !event.ShiftDown()) {
			LaunchUrl("https://amule-org.github.io/docs");
			return;
		}
	}

	event.Skip();
}

void CamuleDlg::OnExit(wxCommandEvent &WXUNUSED(evt))
{
	Close(true);
}

PageType CamuleDlg::CaptureLogPage(wxNotebook *notebook, wxWindowID ctrlId)
{
	PageType result{ nullptr, wxString() };
	// The control lives inside its notebook page (a direct child of the
	// notebook); walk up from the control to that page.
	wxWindow *win = notebook->FindWindow(ctrlId);
	wxASSERT(win);
	if (!win) {
		return result;
	}
	while (win->GetParent() && win->GetParent() != notebook) {
		win = win->GetParent();
	}
	result.page = win;
	const int idx = notebook->FindPage(win);
	if (idx != wxNOT_FOUND) {
		result.name = notebook->GetPageText(idx);
	}
	return result;
}

void CamuleDlg::DoNetworkRearrange()
{
	if (m_prefsDialog && m_prefsDialog->IsShown()) {
		m_prefsDialog->UpdateNetworkPreferences();
	}
#if !defined(__WXOSX_COCOA__)
	// in Mac OS with wxWidgets >= 3.0 and COCOA the following seems to cause problems
	// (window is not refreshed after changes in network settings)
	wxWindowUpdateLocker freezer(this);
#endif

	wxToolBarToolBase *toolbarTool = m_wndToolbar->FindById(ID_BUTTONNETWORKS);

	// set the log windows
	wxNotebook *logs_notebook = CastChild(ID_SRVLOG_NOTEBOOK, wxNotebook);

	// Detach the network-conditional tabs by identity (never by index -- the always-on tabs
	// "aMule Log" and, in amulegui, "aMuleGUI Log" must be left in place), then re-add the ones
	// whose network is enabled.
	for (const PageType *p : { &m_logServerInfo, &m_logED2KInfo, &m_logKadInfo }) {
		const int idx = logs_notebook->FindPage(p->page);
		if (idx != wxNOT_FOUND) {
			logs_notebook->RemovePage(idx);
		}
	}

	if (thePrefs::GetNetworkED2K()) {
		// "Server Info" sub-panel. Previously CLIENT_GUI-gated because amulegui had no way to
		// populate ID_SERVERINFO from amuled; the EC_OP_GET_SERVERINFO / EC_OP_CLEAR_SERVERINFO
		// polling in CamuleRemoteGuiApp now mirrors the server_msg buffer, so the tab is shown
		// unconditionally as in the monolithic build.
		logs_notebook->AddPage(m_logServerInfo.page, m_logServerInfo.name);
		logs_notebook->AddPage(m_logED2KInfo.page, m_logED2KInfo.name);
	}

	if (thePrefs::GetNetworkKademlia()) {
		logs_notebook->AddPage(m_logKadInfo.page, m_logKadInfo.name);
	}

	// Set the main window. With both networks active, use a notebook to select between them;
	// with only one, show that window directly instead of a one-tab notebook.

	// States: 1 = ED2K only, 2 = Kad only, 3 = both (in Notebook)

	static uint8 currentState = 3; // on startup we have both enabled
	uint8 newState;
	if (thePrefs::GetNetworkED2K() && thePrefs::GetNetworkKademlia()) {
		newState = 3;
		toolbarTool->SetLabel(_("Networks"));
	} else if (thePrefs::GetNetworkED2K()) {
		newState = 1;
		toolbarTool->SetLabel(_("eD2k network"));
	} else {              // Kad only or no network
		newState = 2; // no network makes no sense anyway, so just show Kad there
		toolbarTool->SetLabel(thePrefs::GetNetworkKademlia() ? _("Kad network") : _("No network"));
	}

	if (newState != currentState) {
		wxNotebook *networks_notebook = CastChild(ID_NETNOTEBOOK, wxNotebook);
		// First hide all windows
		networks_notebook->Show(false);
		m_networkpages[0].page->Show(false);
		m_networkpages[1].page->Show(false);
		m_networknotebooksizer->Clear();

		wxWindow *replacement = NULL;

		// Move both pages into the notebook if they aren't already there.
		if (currentState == 1) { // ED2K
			m_networkpages[0].page->Reparent(networks_notebook);
			networks_notebook->InsertPage(0, m_networkpages[0].page, m_networkpages[0].name);
		} else if (currentState == 2) { // Kad
			m_networkpages[1].page->Reparent(networks_notebook);
			networks_notebook->AddPage(m_networkpages[1].page, m_networkpages[1].name);
		}

		// Now both pages are in the notebook. If we want to show one of them outside, move it back
		// out again. Windows that are part of a notebook can't be reparented.
		if (newState == 3) {
			// Since we messed with the notebook, both pages now have to be shown one after the
			// other. Otherwise GTK gets confused and shows the first tab only. (So much for
			// "platform independent".)
			networks_notebook->SetSelection(1);
			m_networkpages[1].page->Show();
			networks_notebook->SetSelection(0);
			m_networkpages[0].page->Show();
			replacement = networks_notebook;
		} else if (newState == 1) {
			replacement = m_networkpages[0].page;
			networks_notebook->RemovePage(0);
		} else {
			replacement = m_networkpages[1].page;
			networks_notebook->RemovePage(1);
		}

		replacement->Reparent(m_networknotebooksizer->GetContainingWindow());
		replacement->Show();
		m_networknotebooksizer->Add(
			replacement, wxSizerFlags(1).Expand().CenterVertical().Border(wxTOP, 5));
		m_networknotebooksizer->Layout();
		currentState = newState;
	}

	// Tool bar

	m_wndToolbar->EnableTool(
		ID_BUTTONNETWORKS, (thePrefs::GetNetworkED2K() || thePrefs::GetNetworkKademlia()));

	ShowConnectionState(); // status in the bottom right
	m_searchwnd->FixSearchTypes();
}

// File_checked_for_headers
