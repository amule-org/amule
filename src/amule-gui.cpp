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

#ifndef CLIENT_GUI
#include "ShutdownStatus.h"
#endif
#include "amule.h"                  // Interface declarations.
#include "ProtocolHandlerManager.h" // Needed for ProtocolHandler_QueueSchemeLink

#include <common/EventIDs.h>
#include <common/ClientVersion.h>

#include <wx/config.h>
#include <wx/clipbrd.h> // Needed for wxClipBoard
#include <wx/sizer.h>
#include <wx/tokenzr.h> // Needed for wxStringTokenizer
#include <wx/tooltip.h> // Needed for wxToolTip

#include "SharedFilesWnd.h"      // Needed for CSharedFilesWnd
#include "Timer.h"               // Needed for CTimer
#include "AppImageIntegration.h" // Needed for AppImage first-run prompt
#include "CamuleArtProvider.h"   // Needed for wxArtProvider::Push() in OnInit
#include "PartFile.h"            // Needed for CPartFile
#include "PartFileHashThread.h"  // Needed for EVT_PARTFILE_HASH_RESULT

#include "muuli_wdr.h" // Needed for IDs
#include "amuleDlg.h"  // Needed for CamuleDlg
#ifdef GEOIP_GUI
#include "CountryFlags.h"    // Needed for CCountryFlags
#include "IP2Country.h"      // Needed for CIP2Country
#include "PrefsUnifiedDlg.h" // Needed for NotifyIP2CountryUpdateFailedIfOpen
#endif
#include "PartFileConvert.h"
#include "SearchDlg.h"  // Needed for CSearchDlg, CSearchListCtrl
#include "SearchList.h" // Needed for CSearchList
#include "ThreadTasks.h"
#include "Logger.h"       // Needed for EVT_MULE_LOGGING
#include "MuleGUIEvent.h" // Needed for EVT_MULE_NOTIFY

#ifdef __WXMAC__
#include <CoreFoundation/CFBundle.h>                 // Do_not_auto_remove
#include <ApplicationServices/ApplicationServices.h> // For LSRegisterURL // Do_not_auto_remove
#endif

#ifndef CLIENT_GUI
#include "InternalEvents.h" // Needed for wxEVT_*

wxBEGIN_EVENT_TABLE(CamuleGuiApp, wxApp)

	// Socket timers (TCP + UDP)
	EVT_MULE_TIMER(ID_SERVER_RETRY_TIMER_EVENT, CamuleGuiApp::OnTCPTimer)

	// Core timer
	EVT_MULE_TIMER(ID_CORE_TIMER_EVENT, CamuleGuiApp::OnCoreTimer)
	EVT_MULE_TIMER(ID_QUIC_TIMER_EVENT, CamuleGuiApp::OnQuicTimer)
	EVT_MULE_TIMER(ID_PUNCH_TIMER_EVENT, CamuleGuiApp::OnPunchTimer)

	EVT_MULE_NOTIFY(CamuleGuiApp::OnNotifyEvent)

	// Async dns handling
	EVT_MULE_INTERNAL(wxEVT_CORE_UDP_DNS_DONE, -1, CamuleGuiApp::OnUDPDnsDone)

	EVT_MULE_INTERNAL(wxEVT_CORE_SOURCE_DNS_DONE, -1, CamuleGuiApp::OnSourceDnsDone)

	EVT_MULE_INTERNAL(wxEVT_CORE_SERVER_DNS_DONE, -1, CamuleGuiApp::OnServerDnsDone)

	// Hash ended notifier
	EVT_MULE_HASHING(CamuleGuiApp::OnFinishedHashing)
	EVT_MULE_HASHING_DRAINED(CamuleGuiApp::OnHashingDrained)
	EVT_MULE_AICH_HASHING(CamuleGuiApp::OnFinishedAICHHashing)

	// MediaProbe (#140) -- attaches media tags on the main thread.
	EVT_MULE_MEDIA_PROBE(CamuleGuiApp::OnMediaProbeFinished)

	// Verify Local Data -- records the check's result on the main thread.
	EVT_MULE_VERIFY_LOCAL_DATA(CamuleGuiApp::OnVerifyLocalDataFinished)

	// CPartFileHashThread per-part result
	EVT_PARTFILE_HASH_RESULT(CamuleGuiApp::OnPartFileHashResult)

	// File completion ended notifier
	EVT_MULE_FILE_COMPLETED(CamuleGuiApp::OnFinishedCompletion)

	// HTTPDownload finished
	EVT_MULE_INTERNAL(wxEVT_CORE_FINISHED_HTTP_DOWNLOAD, -1, CamuleGuiApp::OnFinishedHTTPDownload)

	// Disk space preallocation finished
	EVT_MULE_ALLOC_FINISHED(CamuleGuiApp::OnFinishedAllocation)

	// macOS Dock right-click Quit and system session end. Normal exit paths (red X, Cmd+Q, File
	// > Quit) go through CamuleDlg::OnClose -> ShutDown -> OnExit; the Dock Quit path skips
	// OnClose and needs EVT_END_SESSION to run the cleanup.
	EVT_QUERY_END_SESSION(CamuleGuiApp::OnQueryEndSession)
	EVT_END_SESSION(CamuleGuiApp::OnEndSession)
wxEND_EVENT_TABLE()

CamuleGuiApp::CamuleGuiApp()
{
	theApp = this;
}

IMPLEMENT_APP(CamuleGuiApp)

#endif // CLIENT_GUI

CamuleGuiBase::CamuleGuiBase()
{
	// Disable these checks for now. The code really needs updating to eliminate these
	// inconsistent flag uses, but the checks are new since wx3.0, and this returns us to what
	// 3.0 did.
	wxSizerFlags::DisableConsistencyChecks();

	amuledlg = NULL;

#ifdef GEOIP_GUI
	// Country flag images, shared by both GUIs. Codes come from the core resolver (monolithic)
	// or the EC tag (amulegui); this maps them to flags. The resolver's manual-update failure
	// popup is wired later, once the core has created the resolver in OnInit.
	m_countryFlags = new CCountryFlags();
#endif
}

CamuleGuiBase::~CamuleGuiBase()
{
#ifndef CLIENT_GUI
	CPartFileConvert::StopThread();
#endif
#ifdef GEOIP_GUI
	delete m_countryFlags;
	m_countryFlags = nullptr;
#endif
}

int CamuleGuiBase::ShowAlert(wxString msg, wxString title, int flags)
{
#ifdef __WXMAC__
	// The native box stops queued wx events while it is open: the core timer in aMule, the EC
	// socket in amuleGUI. Timers still fire, so one runs the queued events meanwhile.
	wxTimer pump;
	pump.Bind(wxEVT_TIMER, [](wxTimerEvent &) { wxTheApp->ProcessPendingEvents(); });
	pump.Start(50);
#endif
	return wxMessageBox(msg, title, flags);
}

void CamuleGuiBase::ApplyConfiguredAppearance()
{
#if wxCHECK_VERSION(3, 3, 0)
	const auto choice = static_cast<AppearanceChoice>(wxConfigBase::Get()->ReadLong(
		"/GUI/Appearance", static_cast<long>(AppearanceChoice::System)));
	wxApp::Appearance appearance = wxApp::Appearance::System;
	switch (choice) {
	case AppearanceChoice::Light:
		appearance = wxApp::Appearance::Light;
		break;
	case AppearanceChoice::Dark:
		appearance = wxApp::Appearance::Dark;
		break;
	case AppearanceChoice::System:
	default:
		break;
	}
#ifndef __WXMSW__
	// GTK/macOS already follow the desktop. Explicitly setting System on macOS
	// pins the current appearance instead of following subsequent desktop changes.
	if (appearance == wxApp::Appearance::System) {
		return;
	}
#endif
	if (wxTheApp->SetAppearance(appearance) != wxApp::AppearanceResult::Ok) {
		AddDebugLogLineN(logGeneral, "Could not apply the configured light/dark appearance");
	}
#endif
}

void CamuleGuiBase::ApplyToolTipDelay()
{
	wxToolTip::SetDelay(thePrefs::GetToolTipDelay() * 1000);
}

int CamuleGuiBase::InitGui(bool geometry_enabled, wxString &geom_string)
{
	// Standard size is 800x600 at position (0,0)
	int geometry_x = 0;
	int geometry_y = 0;
	unsigned int geometry_width = 800;
	unsigned int geometry_height = 600;

	if (geometry_enabled) {
		// TODO: move this to a separate function; it just clutters up OnInit(). It might work with
		// mac too, provided SetSize() works as expected.

		if (geom_string.GetChar(0) == '=') {
			geom_string.Remove(0, 1);
		}

		long width = geometry_width;
		long height = geometry_height;

		wxRect display = wxGetClientDisplayRect();

		long x = display.x;
		long y = display.y;

		wxStringTokenizer tokens(geom_string, "xX+-");

		if (tokens.GetNextToken().ToLong(&width)) {
			wxString prefix = geom_string[tokens.GetPosition() - 1];
			if (prefix == "x" || prefix == "X") {
				if (tokens.GetNextToken().ToLong(&height)) {
					prefix = geom_string[tokens.GetPosition() - 1];
					if (prefix == "+" || prefix == "-") {
						if (tokens.GetNextToken().ToLong(&x)) {
							if (prefix == "-")
								x = display.GetRight() - (width + x);
							prefix = geom_string[tokens.GetPosition() - 1];
							if (prefix == "+" || prefix == "-") {
								if (tokens.GetNextToken().ToLong(&y)) {
									if (prefix == "-")
										y = display.GetBottom() -
										    (height + y);
								}
							}
						}
					}
					// We need at least height and width to override default geometry
					geometry_enabled = true;
					geometry_x = x;
					geometry_y = y;
					geometry_width = width;
					geometry_height = height;
				}
			}
		}
	}

	ApplyToolTipDelay();
	ResetTitle();

	if (geometry_enabled) {
		amuledlg = new CamuleDlg(NULL,
			m_FrameTitle,
			wxPoint(geometry_x, geometry_y),
			wxSize(geometry_width, geometry_height - 58));
	} else {
		amuledlg = new CamuleDlg(NULL, m_FrameTitle);
	}

	return 0;
}

// See CamuleApp::RestoreSearchTabs(). Split out of InitGui() so it can run after the download queue
// is loaded: CSearchList::LoadSearches() computes each restored result's download status against
// downloadqueue/knownfiles/canceledfiles, and the queue is still empty while the GUI is being built
// (#1101 -- restored results that were already downloading came back as NEW).
void CamuleGuiBase::CreateRestoredSearchTabs()
{
#ifndef CLIENT_GUI
	// Create a tab for every search restored from StoredSearches.met. Reuses the same
	// unselected-tab path CSearchDlg::OnSearchAdded provides for a search discovered from
	// another client -- a restored search is the same kind of thing, discovered locally instead
	// of over EC. Nothing has started a search yet at this point in startup, so every entry
	// here is a restored one.
	//
	// Monolithic (CSearchList) only: this file is also compiled into the amuleGUI target, where
	// theApp->searchlist is CSearchListRem and restored searches arrive over EC_OP_SEARCH_LIST
	// instead.
	for (const auto &kv : theApp->searchlist->GetKnownSearchIds()) {
		Notify_Search_Added(static_cast<wxUIntPtr>(kv.first),
			kv.second,
			static_cast<uint32>(theApp->searchlist->GetSearchLifecycleKindById(kv.first)));
		// OnSearchAdded labels the tab " (0)", right for a freshly discovered foreign
		// search but wrong here: LoadSearches() ran before this call, so the tab's list is
		// already populated and only the label needs correcting.
		if (theApp->amuledlg && theApp->amuledlg->m_searchwnd) {
			if (CSearchListCtrl *page = theApp->amuledlg->m_searchwnd->GetSearchList(
				    static_cast<wxUIntPtr>(kv.first))) {
				theApp->amuledlg->m_searchwnd->UpdateHitCount(page);
			}
		}
	}
#endif
}

void CamuleGuiBase::ResetTitle()
{
#ifdef GITDATE
#ifdef CLIENT_GUI
	m_FrameTitle = CFormat("aMule remote control %s %s") % VERSION % GITDATE;
#else
	m_FrameTitle = CFormat("aMule %s %s") % VERSION % GITDATE;
#endif
#else
#ifdef CLIENT_GUI
	m_FrameTitle = _("aMule remote control");
#else
	m_FrameTitle = _("aMule");
#endif

	if (thePrefs::ShowVersionOnTitle()) {
		m_FrameTitle += ' ';
		m_FrameTitle += VERSION;
	}
#endif
}

// Sets the contents of the clipboard. Prior content  erased.
bool CamuleGuiBase::CopyTextToClipboard(wxString strText)
{
	bool ClipBoardOpen = wxTheClipboard->Open();
	if (ClipBoardOpen) {
		wxTheClipboard->UsePrimarySelection(false);
		wxTheClipboard->SetData(new wxTextDataObject(strText));
		wxTheClipboard->Close();
	}

	return ClipBoardOpen;
}

void CamuleGuiBase::AddGuiLogLine(const wxString &line)
{
	if (amuledlg) {
		while (!m_logLines.empty()) {
			amuledlg->AddGuiLogLine(m_logLines.front());
			m_logLines.pop_front();
		}
		amuledlg->AddGuiLogLine(line);
	} else {
		m_logLines.push_back(line);
	}
}

#ifndef CLIENT_GUI

int CamuleGuiApp::InitGui(bool geometry_enable, wxString &geometry_string)
{
	CamuleGuiBase::InitGui(geometry_enable, geometry_string);
	SetTopWindow(amuledlg);
	return 0;
}

int CamuleGuiApp::ShowAlert(wxString msg, wxString title, int flags)
{
	return CamuleGuiBase::ShowAlert(msg, title, flags);
}

int CamuleGuiApp::OnExit()
{
	delete core_timer;

	return CamuleApp::OnExit();
}

void CamuleGuiApp::BeginShutdownStatus()
{
	if (!m_shutdownStatus) {
		m_shutdownStatus = new CShutdownStatus();
	}
}

void CamuleGuiApp::UpdateShutdownStatus(const wxString &status)
{
	if (m_shutdownStatus) {
		m_shutdownStatus->SetStatus(status);
	}
}

void CamuleGuiApp::FinishShutdownStatus()
{
	auto *status = m_shutdownStatus;
	m_shutdownStatus = nullptr;
	delete status;
}

void CamuleGuiApp::ShutDown(wxCloseEvent &WXUNUSED(evt))
{
	// The tray icon's Exit runs its own menu-tracking loop and stays live while a modal dialog
	// is open, so this can be reached with one of the list controls' dialogs still on the stack
	// -- the same hazard the remote GUI hits on an EC drop. See
	// CamuleAppCommon::DeferShutDownToOuterLoop.
	if (DeferShutDownToOuterLoop([this] {
		    if (!IsOnShutDown() && amuledlg) {
			    wxCloseEvent ev;
			    ShutDown(ev);
		    }
	    })) {
		return;
	}

	amuledlg->DlgShutDown();
	amuledlg->Disable();
	amuledlg->Hide();
	BeginShutdownStatus();
	CamuleApp::ShutDown();
	amuledlg->Destroy();
	// Drain callbacks (including deferred tray deletion) while the core is still
	// alive, just as wx does when leaving the main loop. No repaint filter here.
	ProcessPendingEvents();
	// OnExit ends with std::_Exit(), so wx never reaches CallOnExit(), which
	// would destroy the splash before the slow persistence stages can use it.
	OnExit();
}

// macOS Dock right-click Quit bypasses OnClose. wx posts a session-end event for this path; drive
// the same ShutDown sequence so the destructor chain (~CPartFile -> FlushBuffer -> SavePartFile)
// runs and progress is persisted.
void CamuleGuiApp::OnQueryEndSession(wxCloseEvent &evt)
{
	// Mark the app as quitting before letting wx propagate the close to top-level windows:
	// CamuleDlg::OnClose checks this flag and skips its HideOnClose-veto branch, so a session-
	// end path actually quits instead of hiding to tray.
	SetQuitting();
	evt.Skip();
}

void CamuleGuiApp::OnEndSession(wxCloseEvent &evt)
{
	// Run ShutDown if not already running (OnClose may already have triggered it).
	if (!IsOnShutDown() && amuledlg) {
		ShutDown(evt);
	}
	// wxWidgets may skip OnExit on this path, so explicitly run the exit
	// cleanup to destroy downloadqueue → ~CPartFile → FlushBuffer → SavePartFile.
	OnExit();
	evt.Skip();
}

#ifdef __WXMAC__
void CamuleGuiApp::MacReopenApp()
{
	// Cocoa calls this directly, bypassing the shutdown repaint event filter.
	if (IsOnShutDown()) {
		return;
	}

	// Fired when the user clicks the Dock icon with no visible top-level windows, and on a re-
	// launch from Finder / Launchpad. Without this override wxApp's default Reopen handler is a
	// no-op when the frame is hidden, so a window hidden via the close button (HideOnClose)
	// stays hidden and only Cmd+Tab brings aMule back. The restore itself lives on the window,
	// shared with the tray icon.
	if (amuledlg) {
		amuledlg->RestoreMainWindow();
	}
}

void CamuleGuiApp::MacOpenFiles(const wxArrayString &fileNames)
{
	// Fires for a Finder double-click, "Open With > aMule", and files dropped on the Dock icon,
	// so most of what arrives here is not a collection at all; OpenCollectionFiles ignores
	// those silently rather than nagging. wx holds the launch event until after OnInit returns,
	// so thePrefs::GetConfigDir() is set by the time this runs even on a cold launch.
	OpenCollectionFiles(fileNames);
}

void CamuleGuiApp::MacOpenURL(const wxString &url)
{
	ProtocolHandler_QueueSchemeLink(url);
}
#endif

bool CamuleGuiApp::OnInit()
{
	amuledlg = NULL;

	// Register the embedded-PNG art provider before CamuleApp::OnInit() touches anything UI-
	// shaped. wxArtProvider::Push takes ownership of the pointer; wx tears the providers down
	// at app exit.
	wxArtProvider::Push(new CamuleArtProvider());

	if (!CamuleApp::OnInit()) {
		return false;
	}

	core_timer = new CTimer(this, ID_CORE_TIMER_EVENT);
	if (!core_timer) {
		AddLogErrorCS(_("Fatal Error: Failed to create Core Timer"));
		OnExit();
	}

	// Note: wxTimer can be off by more than 10%, and timer cycles are also lost to CPU load --
	// about 0.5% under light load, more than 6% with heavy download traffic or another
	// demanding process. The upload queue process loop compensates for timer error. When adding
	// functionality assume the timer is only approximately correct, and measure with
	// ::GetTickCount64().
	core_timer->Start(CORE_TIMER_PERIOD);
	amuledlg->StartGuiTimer();

#ifdef __WXMAC__
	// This tells the OS to notice the ed2kHelperScript.app inside aMule.app. That app's
	// Info.plist says it handles ed2k URLs, so from then on the OS passes ed2k URLs to the
	// helper.
	CFURLRef ed2kHelperUrl =
		CFBundleCopyAuxiliaryExecutableURL(CFBundleGetMainBundle(), CFSTR("ed2kHelperScript.app"));
	if (ed2kHelperUrl) {
		LSRegisterURL(ed2kHelperUrl, true);
		CFRelease(ed2kHelperUrl);
	}
#endif

#ifdef __WXGTK__
	// AppImage first-run desktop integration prompt. CallAfter defers the dialog until the
	// event loop is fully running, so the modal does not block OnInit's return path.
	CallAfter([this] { AppImageIntegration::PromptAndInstall(amuledlg); });
#endif

	return true;
}

wxString CamuleGuiApp::GetLog(bool reset)
{
	if (reset) {
		amuledlg->ResetLog(ID_LOGVIEW);
	}
	return CamuleApp::GetLog(reset);
}

wxString CamuleGuiApp::GetServerLog(bool reset)
{
	if (reset) {
		amuledlg->ResetLog(ID_SERVERINFO);
	}
	return CamuleApp::GetServerLog(reset);
}

void CamuleGuiApp::AddServerMessageLine(wxString &msg)
{
	amuledlg->AddServerMessageLine(msg);
	CamuleApp::AddServerMessageLine(msg);
}

#endif /* CLIENT_GUI */
// File_checked_for_headers
