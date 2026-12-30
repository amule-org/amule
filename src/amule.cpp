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

#include "amule.h" // Interface declarations.
#include "libs/ec/cpp/ECCrypt.h"

#include "BrowseManager.h"
#include "MuleGUIEvent.h" // Needed for CMuleGUIEvent

#include <csignal>
#include <cstring>
#include <set> // Needed for std::set (OnVerifyLocalDataFinished)
#include <stdexcept>
#include <wx/evtloop.h>
#include <wx/process.h>
#include <wx/sstream.h>
#include "config.h" // Needed for HAVE_GETRLIMIT, HAVE_SETRLIMIT,
		    //   HAVE_SYS_RESOURCE_H, HAVE_SYS_STATVFS_H, VERSION
		    //   and ENABLE_NLS
#include <common/ClientVersion.h>
#include <common/MD5Sum.h>
#include <common/MuleDebug.h> // Needed for SuppressNextAbortBacktrace
#include <common/PasswordInput.h>

#include <wx/cmdline.h> // Needed for wxCmdLineParser
#ifndef AMULE_DAEMON
#include <wx/dialog.h>   // Needed for the bootstrap dialog (GUI-only)
#include <wx/sizer.h>    // Needed for wxBoxSizer (GUI-only)
#include <wx/stattext.h> // Needed for wxStaticText (GUI-only)
#include <wx/checkbox.h> // Needed for wxCheckBox (GUI-only)
#endif
#include <wx/config.h> // Do_not_auto_remove (win32)
#include <wx/fileconf.h>
#include <wx/regex.h> // Needed for wxRegEx (version check JSON parse)
#include <wx/socket.h>
#include <wx/tokenzr.h>
#include <wx/wfstream.h>
#ifdef __WINDOWS__
#include <wx/stdpaths.h> // Needed for wxStandardPaths (CA bundle lookup)
#include <wx/filename.h> // Needed for wxFileName (CA bundle lookup)
#endif

#include "AutostartManager.h" // Needed for GetCanonicalExecutablePath
#include "HelperBinaryPath.h" // Needed for ResolveHelperBinary

#if defined(__WXGTK__) && !defined(__APPLE__)
#include <glib.h> // g_set_prgname() -- wl_app_id / WM_CLASS binding
#endif

#include <common/EventIDs.h>        // Needed for ID_SPLASH_POLL_TIMER
#include <common/Format.h>          // Needed for CFormat
#include <tags/FileTags.h>          // Needed for FT_MEDIA_* on OnMediaProbeFinished
#include <common/DataFileVersion.h> // Needed for MET_HEADER (server.met probe)
#include "CFile.h"                  // Needed for CFile (server.met probe)
#include "kademlia/kademlia/Kademlia.h"
#include "kademlia/kademlia/Prefs.h"
#include "kademlia/kademlia/Search.h" // Needed for CSearch::SavePublishSeeds
#include "kademlia/kademlia/UDPFirewallTester.h"
#include "AddressFamilyPolicy.h" // Needed for IsIPv6BindAddress and SetConfigured
#ifdef ENABLE_IPV6
#include "AdvertisedIPv6.h"         // Needed for ChooseAdvertisedIPv6
#include "IPv6ReachabilityProof.h"  // Needed for clearing inbound proof on address changes
#include "IPv6ChangeNotification.h" // Needed for ShouldMarkIPv6ChangeNotification
#include "IPv6PinholePolicy.h"      // Needed for pinhole request and renewal policy
#include "PCPApplicationPolicy.h"   // Needed for PCP target gating
#include "PCPManager.h"             // Needed for PCP gateway mapping lifecycle
#endif
#include "HashListFile.h"
#include "ClientCreditsList.h"    // Needed for CClientCreditsList
#include "ClientList.h"           // Needed for CClientList
#include "ClientUDPSocket.h"      // Needed for CClientUDPSocket & CMuleUDPSocket
#include "ExternalConn.h"         // Needed for ExternalConn & MuleConnection
#include <common/FileFunctions.h> // Needed for CDirIterator
#include "FriendList.h"           // Needed for CFriendList
#include "ChatSessionStore.h"     // Needed for CChatSessionStore
#include "HTTPDownload.h"         // Needed for CHTTPDownloadThread
#include "InternalEvents.h"       // Needed for CMuleInternalEvent
#include "IPFilter.h"             // Needed for CIPFilter
#include "GetTickCount.h"         // Needed for GetTickCount64
#include "KnownFileList.h"        // Needed for CKnownFileList
#include "LibSocket.h"            // Needed for SetSocketBindInterface
#include "ListenSocket.h"         // Needed for CListenSocket
#include "Logger.h"               // Needed for CLogger // Do_not_auto_remove
#include "MagnetURI.h"            // Needed for CMagnetURI
#include "NetworkInterfaces.h"    // Needed for DetectNetworkInterfaces
#include "OtherFunctions.h"
#include "PartFile.h"                   // Needed for CPartFile
#include "PlatformSpecific.h"           // Needed for PlatformSpecific::ShutdownSleepInhibition();
#include "Preferences.h"                // Needed for CPreferences
#include "PublicIPAnswerPolicy.h"       // Needed for PublicIPAnswerVotes
#include "PublicIPv6Corroboration.h"    // Needed for ObservedPublicIPv6
#include "RandomFunctions.h"            // Needed for GetRandomUint16
#include "SearchList.h"                 // Needed for CSearchList
#include "SharedFileList.h"             // Needed for ClearKadSourcePublishInfo
#include "Server.h"                     // Needed for GetListName
#include "ServerList.h"                 // Needed for CServerList
#include "ServerConnect.h"              // Needed for CServerConnect
#include "SourceRecord.h"               // Needed for CanTakeCallback
#include "ServerUDPSocket.h"            // Needed for CServerUDPSocket
#include "Statistics.h"                 // Needed for CStatistics
#include "AmuleApiCredentials.h"        // Needed for AmuleApiCredentials::RefreshState
#include <AtomicFile.h>                 // webcommon::WriteFileAtomic0600 for the EC token
#include <Credentials.h>                // webcommon::EcTokenFilePath / GenerateEcToken
#include "ExternalCommand.h"            // Windows child-process argument quoting
#include "TerminationProcessAmuleApi.h" // Needed for CTerminationProcessAmuleApi
#include "ThreadTasks.h"
#include "ThreadScheduler.h"     // Needed for CThreadScheduler, the pinhole renewal task
#include "UploadQueue.h"         // Needed for CUploadQueue
#include "PartFileWriteThread.h" // Needed for CPartFileWriteThread
#include "PartFileHashThread.h"  // Needed for CPartFileHashThread
#include "PartMetWriter.h"       // Needed for CPartMetWriter
#include "MediaProbeThread.h"    // Needed for CMediaProbeThread
#include "FreeSpaceThread.h"     // Needed for CFreeSpaceThread
#include "UploadBandwidthThrottler.h"
#include "UploadDiskIOThread.h"
#include "UserEvents.h"
#include "ScopedPtr.h"

#ifdef ENABLE_UPNP
#include "UPnPBase.h" // Needed for UPnP
#endif

#ifdef __WXMAC__
#include <wx/sysopt.h> // Do_not_auto_remove
#endif

// Core GeoIP resolver -- headless, now compiled into the daemon too (#439/#440),
// so its header must be visible outside the GUI-only include block below.
#include "IP2Country.h"

#ifndef AMULE_DAEMON
#ifdef __WXMAC__
#include <CoreFoundation/CFBundle.h> // Do_not_auto_remove
#include <wx/osx/core/cfstring.h>    // Do_not_auto_remove
#endif
#include <wx/msgdlg.h>

#include "amuleDlg.h"
#include "PrefsUnifiedDlg.h" // For NotifyIP2CountryUpdateFailedIfOpen (GUI popup)
#include "FirstRunWizard.h"  // Needed for the first-run setup wizard (GUI-only)

// The splash is monolithic-only: amulegui has no local shared-file scan or part-file
// load to wait on -- its startup cost is an EC round trip -- and the daemon has no GUI.
#ifndef CLIENT_GUI
#define AMULE_SHOW_SPLASH 1
#include "SplashScreen.h"
// The splash batches both list controls for the length of startup, so it
// needs the panels that own them.
#include "TransferWnd.h"      // Needed for CTransferWnd::downloadlistctrl
#include "SharedFilesWnd.h"   // Needed for CSharedFilesWnd::sharedfilesctrl
#include "DownloadListCtrl.h" // Needed for Begin/EndBatchUpdate
#include "SharedFilesCtrl.h"  // Needed for Begin/EndBatchUpdate

// The task type CHashingTask registers itself under. The splash counts only these: the
// scheduler queue is shared, and the IP-filter load sits on it too, so an unfiltered
// count would report "hashing" work that is nothing of the sort -- and would keep the
// splash up waiting for it.
static const wxString kSplashHashTaskType = "Hashing";
#endif
#endif

#ifdef HAVE_SYS_RESOURCE_H
#include <sys/resource.h>
#endif

#ifdef HAVE_SYS_STATVFS_H
#include <sys/statvfs.h> // Do_not_auto_remove
#endif

#ifdef __GLIBC__
#define RLIMIT_RESOURCE __rlimit_resource
#else
#define RLIMIT_RESOURCE int
#endif

#ifdef AMULE_DAEMON
CamuleDaemonApp *theApp;
#else
CamuleGuiApp *theApp;
#endif

static void UnlimitResource(RLIMIT_RESOURCE resType)
{
#if defined(HAVE_GETRLIMIT) && defined(HAVE_SETRLIMIT)
	struct rlimit rl;
	getrlimit(resType, &rl);
	rl.rlim_cur = rl.rlim_max;
	setrlimit(resType, &rl);
#endif
}

static void SetResourceLimits()
{
#ifdef HAVE_SYS_RESOURCE_H
	UnlimitResource(RLIMIT_DATA);
#ifndef __UCLIBC__
	UnlimitResource(RLIMIT_FSIZE);
#endif
	UnlimitResource(RLIMIT_NOFILE);
#ifdef RLIMIT_RSS
	UnlimitResource(RLIMIT_RSS);
#endif
#endif
}

// We store the received signal in order to avoid race-conditions
// in the signal handler.
bool g_shutdownSignal = false;

void OnShutdownSignal(int /* sig */)
{
	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);

	g_shutdownSignal = true;

	// The actual shutdown trigger is driven from OnCoreTimer (normal context) since
	// calling ExitMainLoop() from signal context is not async-signal-safe and silently
	// no-ops on macOS's wxAppConsole event loop.
}

CamuleApp::CamuleApp()
{
	// Madcat - Initialize timer as the VERY FIRST thing to avoid any issues later.
	// Kry - I love to init the vars on init, even before timer.
	StartTickTimer();

	// Initialization
	m_app_state = APP_STATE_STARTING;

	clientlist = NULL;
	chatsessions = nullptr;
	searchlist = NULL;
	browsemanager = nullptr;
	knownfiles = NULL;
	canceledfiles = NULL;
	serverlist = NULL;
	serverconnect = NULL;
	m_IP2Country = nullptr;
	sharedfiles = NULL;
	listensocket = NULL;
	clientudp = NULL;
	clientcredits = NULL;
	friendlist = NULL;
	downloadqueue = NULL;
	uploadqueue = NULL;
	ipfilter = NULL;
	ECServerHandler = NULL;
	glob_prefs = NULL;
	m_statistics = NULL;
	uploadBandwidthThrottler = NULL;
	uploadDiskIOThread = NULL;
#ifdef ENABLE_UPNP
	m_upnp = NULL;
	m_upnpMappings.resize(4);
#endif
	core_timer = NULL;
	partFileHashThread = NULL;
	partMetWriter = nullptr;
	mediaProbeThread = nullptr;
	freeSpaceThread = nullptr;

	m_localip = 0;
	m_dwPublicIP = 0;
	amuleapi_pid = 0;

	enable_daemon_fork = false;

	// Apparently needed for *BSD
	SetResourceLimits();

#ifdef _MSC_VER
	_CrtSetDbgFlag(0); // Disable useless memleak debugging
#endif
}

CamuleApp::~CamuleApp()
{
#ifdef ENABLE_IPV6
	for (SIPv6PinholeState *pinhole : { &m_tcpPinhole, &m_udpPinhole }) {
		delete pinhole->pcp;
		pinhole->pcp = nullptr;
	}
#endif
	// Headless GeoIP resolver (owned by the core; NULL when GeoIP is
	// disabled/unsupported). Frees the mmap'd MaxMind DB handle.
	delete m_IP2Country;
	m_IP2Country = nullptr;

	// Closing the log-file as the very last thing, since
	// wxWidgets log-events are saved in it as well.
	theLogger.CloseLogfile();
}

#ifdef ENABLE_IP2COUNTRY
void CamuleApp::EnableIP2Country(bool startup, bool showProgress)
{
	if (thePrefs::IsGeoIPEnabled()) {
		if (!m_IP2Country) {
			m_IP2Country = new CIP2Country(thePrefs::GetConfigDir());
#ifndef AMULE_DAEMON
			// Monolithic amule surfaces manual-update ("Update now") failures
			// as a prefs-dialog popup; the daemon has no dialog and only logs.
			m_IP2Country->SetUpdateFailedNotifier([](const wxString &msg) {
				PrefsUnifiedDlg::NotifyIP2CountryUpdateFailedIfOpen(msg);
			});
#endif
		}
		m_IP2Country->Enable(showProgress);
		// Auto-update refresh from the selected source so the user sees current data
		// without opening Preferences. Fires only at startup or a local enable toggle --
		// NOT on every remote prefs-apply, which would download on each amulegui OK and,
		// alongside an explicit "Update now", double the request. First-run / missing-file
		// is handled inside Enable() regardless.
		if (startup && thePrefs::IsGeoIPAutoUpdate() && m_IP2Country->IsEnabled()) {
			m_IP2Country->Update(false, showProgress);
		}
	} else if (m_IP2Country) {
		m_IP2Country->Disable();
	}
}
#else
void CamuleApp::EnableIP2Country(bool, bool) {}
#endif

void CamuleApp::OnEventLoopExit(wxEventLoopBase *loop)
{
	// wx deletes the main loop after this, while other threads still queue events.
	if (loop->IsMain()) {
		m_mainLoopWake.Close();
	}
	AMULE_APP_BASE::OnEventLoopExit(loop);
}

void CamuleApp::WakeUpIdle()
{
	m_mainLoopWake.Wake([this] { AMULE_APP_BASE::WakeUpIdle(); });
}

int CamuleApp::OnExit()
{
	// Guard against double-entry: on macOS the EVT_END_SESSION handler calls OnExit()
	// explicitly, so the destructor chain runs before Cocoa terminates the process, and
	// wxEntry may also call it on event-loop teardown. Without the guard the queues would
	// be double-freed.
	static bool s_exitDone = false;
	if (s_exitDone) {
		return 0;
	}
	s_exitDone = true;
	m_amuleApiStopping = true;
	m_amuleApiRestart.Cancel();
	if (m_ecTokenVerifier.Valid() || m_ecTokenFileExpiryMs) {
		ClearAmuleApiToken();
	}

	if (m_app_state != APP_STATE_STARTING) {
		AddLogLineNS(_("Now, exiting main app..."));
	}

	ReportShutdownStatus(_("Saving window settings..."));

	// CamuleGuiApp::ShutDown calls OnExit directly with amuledlg->Destroy()
	// still pending. Run the dialog destructor while wxConfig is still alive,
	// before deleting the core objects that its controls may reference.
	DeletePendingObjects();

	// From the wxConfigBase docs: this object must be deleted, usually in wxApp::OnExit,
	// or wxWidgets leaks it -- Get() creates one on demand when none is current, unless
	// DontCreateOnDemand() was called.
	delete wxConfigBase::Set((wxConfigBase *)NULL);

	ReportShutdownStatus(_("Saving client credits..."));

	// Save credits
	clientcredits->SaveList();

	ReportShutdownStatus(_("Stopping helper applications..."));

	// Kill amuleapi if running
	if (amuleapi_pid) {
		AddLogLineNS(CFormat(_("Terminating amuleapi instance with pid '%d' ... ")) % amuleapi_pid);
		wxKillError rc;
		if (wxKill(amuleapi_pid, wxSIGTERM, &rc) == -1) {
			AddLogLineNS(
				CFormat(_("Killing amuleapi instance with pid '%d' ... ")) % amuleapi_pid);
			if (wxKill(amuleapi_pid, wxSIGKILL, &rc) == -1) {
				AddLogLineNS(_("Failed"));
			}
		}
	}

	if (m_amuleApiProcess) {
		// The event loop may already have stopped, so its termination callback
		// need not run. Release the worker/streams before wx teardown, and
		// prevent a late callback from reaching this application.
		m_amuleApiProcess->ReleaseFromApp();
		m_amuleApiProcess = nullptr;
	}

	if (m_app_state != APP_STATE_STARTING) {
		AddLogLineNS(_("aMule OnExit: Terminating core."));
	}

	// Drain upload reads before destroying shared files, clients or uploadqueue.
	// Workers may still own a part-file pin and the coordinator validates completions.
	if (uploadDiskIOThread) {
		uploadDiskIOThread->EndThread();
		delete uploadDiskIOThread;
		uploadDiskIOThread = nullptr;
	}

	delete serverlist;
	serverlist = NULL;

	ReportShutdownStatus(_("Saving search results..."));

	// Persist search results for the next startup, while downloadqueue / knownfiles /
	// canceledfiles -- needed to recompute download status on the next load -- and
	// searchlist itself are all still alive. Must run before the delete below.
	if (searchlist) {
		searchlist->StoreSearches();
	}
	delete searchlist;
	searchlist = NULL;

	delete clientcredits;
	clientcredits = NULL;

	delete friendlist;
	friendlist = NULL;

	delete chatsessions;
	chatsessions = nullptr;

	ReportShutdownStatus(_("Saving downloads and shared files..."));

	if (sharedfiles) {
		sharedfiles->SaveKeywordPublishTimes();
	}
	Kademlia::CSearch::SavePublishSeeds();
	// Destroying CDownloadQueue calls destructor for CPartFile
	// calling CSharedFileList::SafeAddKFile occasionally.
	delete sharedfiles;
	sharedfiles = NULL;

	delete serverconnect;
	serverconnect = NULL;

	delete listensocket;
	listensocket = NULL;

	delete clientudp;
	clientudp = NULL;

	delete knownfiles;
	knownfiles = NULL;

	delete canceledfiles;
	canceledfiles = NULL;

	// Immediately before clientlist, and after everything that destroys clients on its way
	// out -- serverconnect, listensocket, clientudp. Each of those reaps peers through
	// CClientList::RemoveClient, which asks the manager to let go of any browse of them;
	// deleting it earlier left that call reaching through a dangling pointer whenever a
	// peer socket was still open at exit.
	delete browsemanager;
	browsemanager = nullptr;

	delete clientlist;
	clientlist = NULL;

	delete uploadqueue;
	uploadqueue = NULL;

	// Stop the media-probe worker: it is independent of the download pipeline, so tear it
	// down early. Queued probes are dropped; any in-flight helper is bounded by
	// MediaProbe's timeout.
	if (mediaProbeThread) {
		mediaProbeThread->EndThread();
		delete mediaProbeThread;
		mediaProbeThread = nullptr;
	}

	// Same for the free-space worker, and for the same reason it exists: stopping it here
	// means nothing later in this teardown can be held up by a probe waiting on an
	// unresponsive mount. It reads no preferences of its own.
	if (freeSpaceThread) {
		freeSpaceThread->EndThread();
		delete freeSpaceThread;
		freeSpaceThread = nullptr;
	}

	// Stop hash thread first so any in-flight HashSinglePart finishes
	// and m_pendingHashes drops to 0 before ~CPartFile waits on it.
	if (partFileHashThread) {
		partFileHashThread->EndThread();
		delete partFileHashThread;
		partFileHashThread = NULL;
	}

	// Stop write thread before deleting downloadqueue -- must drain pending writes.
	if (partFileWriteThread) {
		partFileWriteThread->EndThread();
		delete partFileWriteThread;
		partFileWriteThread = NULL;
	}

	// Writes the saves still queued; ~CPartFile then saves inline.
	delete partMetWriter;
	partMetWriter = nullptr;

	ReportShutdownStatus(_("Flushing download buffers..."));
	delete downloadqueue;
	downloadqueue = NULL;

	delete ipfilter;
	ipfilter = NULL;

#ifdef ENABLE_UPNP
	if (m_upnp != nullptr) {
		m_upnp->DeleteIPv6Pinholes();
	}
	delete m_upnp;
	m_upnp = NULL;
#endif

	delete ECServerHandler;
	ECServerHandler = NULL;

	delete m_statistics;
	m_statistics = NULL;

	delete glob_prefs;
	glob_prefs = NULL;
	CPreferences::EraseItemList();

	delete uploadBandwidthThrottler;
	uploadBandwidthThrottler = NULL;

	delete m_AsioService;
	m_AsioService = NULL;

	wxSocketBase::Shutdown(); // needed because we also called Initialize() manually

	if (m_app_state != APP_STATE_STARTING) {
		AddLogLineNS(_("aMule shutdown completed."));
	}

#if wxUSE_MEMORY_TRACING
	AddLogLineNS(_("Memory debug results for aMule exit:"));
	// Log mem debug messages to wxLogStderr
	wxLog *oldLog = wxLog::SetActiveTarget(new wxLogStderr);
	// wxDebugContext::PrintClasses() / Dump() also available here.
	AddLogLineNS("***************Stats**************");
	wxDebugContext::PrintStatistics(true);

	// Set back to wxLogGui
	delete wxLog::SetActiveTarget(oldLog);
#endif

	ReportShutdownStatus(_("Finishing shutdown..."));

	StopTickTimer();

	// wxWebSession's destructor is unsafe to run at wx module cleanup time on every
	// platform we ship:
	//
	//   macOS (wxWebSessionURLSession, wx 3.3.2): releases the NSURLSession and its
	//     delegate separately without first calling -invalidateAndCancel. NSURLSession
	//     retains the delegate strongly, so the session's dealloc already drops the
	//     delegate ref; wx's subsequent release hits a freed object and aborts with
	//     "pointer being freed was not allocated".
	//
	//   Linux (wxWebSessionCURL, wx 3.2.6): the dtor calls curl_multi_cleanup, which
	//     invokes the registered socket callback to drop tracked sockets. That callback
	//     dereferences session state the dtor's earlier steps have already torn down; a
	//     wxASSERT fires and the fatal-signal handler raise(SIGABRT)s.
	//
	//   Windows (wxWebSessionWinHTTP): not observed to crash, but the same class of
	//     cleanup-time race is plausible.

#ifndef AMULE_DAEMON
	// The monolithic GUI calls OnExit before leaving the main loop so the
	// splash survives wx's top-level-window cleanup until persistence finishes.
	theApp->FinishShutdownStatus();
#endif
	ReleaseSingleInstance();
	WriteCoverageCounts();
	std::_Exit(0);

	// Return 0 for successful program termination
	return AMULE_APP_BASE::OnExit();
}

int CamuleApp::InitGui(bool, wxString &)
{
	return 0;
}

// Probe server.met for actual server entries rather than mere existence.
// ~CServerList() calls SaveServerMet() unconditionally whenever eD2k is enabled, so a
// cancelled first run with zero servers still leaves a valid-but-empty file (header
// 0xE0 + a uint32 count of 0). Checking the count, not just the file, is what keeps the
// bootstrap page from re-offering the download after such a run.
static bool ServerMetHasServers(const wxString &path)
{
	if (!wxFileExists(path)) {
		return false;
	}
	try {
		CFile file(path, CFile::read);
		if (!file.IsOpened()) {
			return false;
		}
		uint8_t version = file.ReadUInt8();
		if (version != 0xE0 && version != MET_HEADER) {
			return false;
		}
		return file.ReadUInt32() > 0;
	} catch (const CSafeIOException &) {
		return false;
	}
}

#ifdef ENABLE_IPV6
// Logged directly because the network summary is only logged when ReinitializeNetwork() fails, and
// the preferences widget shows the stored setting rather than the families actually in effect.
static void LogAddressFamilies(const wxString &listenerHost)
{
	const long setting = thePrefs::GetAddressFamiliesSetting();
	const std::optional<AddressFamilyPolicy::Families> families =
		AddressFamilyPolicy::FamiliesFromSetting(setting);
	if (!families) {
		AddLogWarningCS(
			CFormat("Address families: unsupported AddressFamilies value %li in amule.conf, "
				"using IPv4 only") %
			setting);
		return;
	}
	if (*families != AddressFamilyPolicy::Families::DualStack) {
		return;
	}
	wxString line = "Address families: IPv4 and IPv6";
	if (!listenerHost.IsEmpty()) {
		line << CFormat(", ed2k TCP listener on %s:%u") % listenerHost %
				static_cast<unsigned int>(thePrefs::GetPort());
	}
	AddLogLineNS(line);
}
#endif

// InitCommon() holds the instance lock by now. A running core would keep its old verifier and
// write it back on exit.
static bool SetECPassFromStdin()
{
	std::string password;
	std::string error;
	if (!mulecommon::ReadPassword("New EC password: ", true, password, error)) {
		AddLogErrorCS(
			CFormat(_("Could not read the EC password: %s")) % wxString::FromUTF8(error.c_str()));
		return false;
	}
	if (password.empty()) {
		AddLogErrorCS(_("The EC password must not be empty."));
		return false;
	}
	if (!thePrefs::SetECPass(MD5Sum(wxString::FromUTF8(password.data(), password.size())).GetHash())) {
		return false;
	}
	// SetECPass() saves only the verifier.
	wxConfigBase *cfg = wxConfigBase::Get();
	if (!cfg->Write("/ExternalConnect/AcceptExternalConnections", true) || !cfg->Flush()) {
		AddLogErrorCS(_("Could not save AcceptExternalConnections to amule.conf."));
		return false;
	}
	AddLogLineNS(_("Password set and external connections enabled."));
	return true;
}

// Application initialization
bool CamuleApp::OnInit()
{
#ifdef AMULE_API_RESTART_TEST_HOOK
	// Compiled only for the daemon in integration-test builds; opt-in per process.
	wxString fastApiRestart;
	if (wxGetEnv("AMULE_TEST_FAST_API_RESTART", &fastApiRestart) && fastApiRestart == "1") {
		m_amuleApiRestart = AmuleApiRestart(100);
	}
#endif

#ifdef AMULE_SHOW_SPLASH
	// Everything until the splash is up runs with nothing on screen; the Startup phases line
	// reports it as "to splash".
	const wxLongLong initStart = wxGetUTCTimeMillis();
#endif
#if wxUSE_MEMORY_TRACING
	// any text before call of Localize_mule needs not to be translated.
	AddLogLineNS("Checkpoint set on app init for memory debug"); // debug output
	wxDebugContext::SetCheckpoint();
#endif

#if defined(__WXGTK__) && !defined(__APPLE__)
	// Set the GTK program name to the canonical app id. On Wayland, GTK derives wl_app_id
	// from g_get_prgname(), and compositors match wl_app_id against the .desktop filename
	// to bind windows to launcher icons. Without this the binding falls back to argv[0],
	// which differs across packaging formats. On X11 the same value feeds WM_CLASS,
	// matching StartupWMClass in the .desktop file. Must run before any GTK window is
	// created.
	//
	// Skipped on macOS even under wxGTK: no Wayland or .desktop binding exists, and app
	// identity is set via Info.plist. Dropping the call lets that build skip glib2.
	g_set_prgname("org.amule.aMule");
#endif

	// Forward wxLog events to CLogger
	wxLog::SetActiveTarget(new CLoggerTarget);

	m_localip = StringHosttoUint32(::wxGetFullHostName());

#ifndef __WINDOWS__
	// get rid of sigpipe
	signal(SIGPIPE, SIG_IGN);
#else
	// Handle CTRL-Break
	signal(SIGBREAK, OnShutdownSignal);
#endif
	// Handle sigint and sigterm
	signal(SIGINT, OnShutdownSignal);
	signal(SIGTERM, OnShutdownSignal);

#ifdef __WXMAC__
	// For listctrl's to behave on Mac
	wxSystemOptions::SetOption("mac.listctrl.always_use_generic", 1);
#endif

#ifdef __WINDOWS__
	// wxWebRequest is backed by libcurl on MSYS2 builds, and MSYS2 libcurl is compiled with
	// `--with-ca-bundle=` pointing at an absolute MSYS2 path that does not exist on end-user
	// machines, so HTTPS -- and any HTTP->HTTPS redirect -- fails with "libcurl error 77".
	// CMake's install step ships a ca-bundle.crt next to the .exe; point CURL_CA_BUNDLE at
	// it unless the user set one explicitly.
	{
		wxString existing;
		if (!wxGetEnv("CURL_CA_BUNDLE", &existing) || existing.IsEmpty()) {
			wxFileName caFile(wxStandardPaths::Get().GetExecutablePath());
			caFile.SetFullName("ca-bundle.crt");
			if (caFile.FileExists()) {
				wxSetEnv("CURL_CA_BUNDLE", caFile.GetFullPath());
			}
		}
	}
#endif

	// Handle uncaught exceptions
	InstallMuleExceptionHandler();

	if (!InitCommon(AMULE_APP_BASE::argc, AMULE_APP_BASE::argv)) {
		if (set_ec_pass_stdin) {
			SetConfigureResult(false);
		}
		return false;
	}

#ifdef AMULE_SHOW_SPLASH
	const wxLongLong prefsStart = wxGetUTCTimeMillis();
#endif
	glob_prefs = new CPreferences();
#ifdef AMULE_SHOW_SPLASH
	const wxLongLong prefsDoneAt = wxGetUTCTimeMillis();
#endif

	// Push the bind-to-interface preference into the socket library before any socket is
	// opened -- mulesocket cannot read CPreferences itself. It is a security-relevant
	// choice (VPN-leak prevention), so make the outcome visible: confirm the bind when it
	// applies, and warn loudly when it does not, or traffic silently stays on the default
	// route.
	const wxString &bindInterface = thePrefs::GetNetworkInterface();
	SetSocketBindInterface(bindInterface);
	switch (TestSocketBindInterface(bindInterface)) {
	case BindIface_Empty:
		break; // no interface configured -- nothing to report
	case BindIface_OK:
		// HTTP follows only where libcurl serves it, so say which traffic is bound.
		if (CanBindHttpToInterface()) {
			AddLogLineN(
				CFormat(_("Binding aMule's peer-to-peer and HTTP traffic to interface: %s")) %
				bindInterface);
		} else {
			AddLogLineN(CFormat(_("Binding aMule's peer-to-peer traffic to interface: %s "
					      "(HTTP updates use the default route)")) %
				    bindInterface);
		}
		break;
	case BindIface_NotFound:
		AddLogWarningC(CFormat(_("WARNING: configured network interface '%s' was not found - "
					 "traffic is NOT bound to it and may leave via the default "
					 "route. Check the interface name in Preferences.")) %
			       bindInterface);
		break;
	case BindIface_Denied:
		AddLogWarningC(CFormat(_("WARNING: binding to network interface '%s' requires elevated "
					 "privileges and was NOT applied - traffic may leave via the "
					 "default route. Grant the capability (e.g. 'sudo setcap "
					 "cap_net_raw+ep' on the aMule binary) or run with sufficient "
					 "privileges.")) %
			       bindInterface);
		break;
	default:
		AddLogWarningC(CFormat(_("WARNING: could not bind to network interface '%s' - traffic "
					 "may leave via the default route.")) %
			       bindInterface);
		break;
	}

#ifdef ENABLE_IPV6
	// Read only here: changing it later would let the next listener Rebind() move to another
	// family without a restart.
	AddressFamilyPolicy::SetConfigured(
		AddressFamilyPolicy::FamiliesFromSetting(thePrefs::GetAddressFamiliesSetting())
			.value_or(AddressFamilyPolicy::Families::IPv4Only));
#endif

	// The temp / incoming directories are validated and created further down, after the
	// first-run wizard has had a chance to point them somewhere else.

	// Initialize wx sockets (needed for http download in background with Asio sockets)
	wxSocketBase::Initialize();

	// Before InitGui() below builds the window that these settings decide
	// how to hide. amulegui does the same from Startup().
	SanitiseTrayPreferences();

	// Build the filenames for the two OS files
	SetOSFiles(thePrefs::GetOSDir().GetRaw());

	// Check if we have the old style locale config
	bool old_localedef = false;
	const wxString &langId = thePrefs::GetLanguageID();
	if (!langId.IsEmpty() && (langId.GetChar(0) >= '0' && langId.GetChar(0) <= '9')) {
		old_localedef = true;
		thePrefs::SetLanguageID(wxLang2Str(wxLANGUAGE_DEFAULT));
		glob_prefs->Save();
	}

#ifdef ENABLE_NLS
	// Load localization settings
	Localize_mule();

	if (old_localedef) {
		ShowAlert(_("Your locale has been changed to System Default due to a configuration change. "
			    "Sorry."),
			_("Info"),
			wxCENTRE | wxOK | wxICON_ERROR);
	}
#endif

	if (set_ec_pass_stdin) {
		SetConfigureResult(SetECPassFromStdin());
		return false;
	}
	if (!OpenLogFile()) {
		return false;
	}

#ifndef __WINDOWS__
	if (getuid() == 0) {
		wxString msg = "Warning! You are running aMule as root.\n"
			       "Doing so is not recommended for security reasons,\n"
			       "and you are advised to run aMule as an normal\n"
			       "user instead.";

		ShowAlert(msg, _("WARNING"), wxCENTRE | wxOK | wxICON_ERROR);

		fprintf(stderr, "\n--------------------------------------------------\n");
		fprintf(stderr, "%s", (const char *)unicode2UTF8(msg));
		fprintf(stderr, "\n--------------------------------------------------\n\n");
	}
#endif

	// Display notification on new version or first run
	wxTextFile vfile(thePrefs::GetConfigDir() + "lastversion");
	wxString newMule(VERSION);

	if (!wxFileExists(vfile.GetName())) {
		vfile.Create();
	}

	if (vfile.Open()) {
		// Check if this version has been run before
		bool found = false;
		for (size_t i = 0; i < vfile.GetLineCount(); i++) {
			// Check if this version has been run before
			if (vfile.GetLine(i) == newMule) {
				found = true;
				break;
			}
		}

		// We haven't run this version before?
		if (!found) {
			// Insert new at top to provide faster searches
			vfile.InsertLine(newMule, 0);

			Trigger_New_version(newMule);
		}

		// Keep at most 10 entries
		while (vfile.GetLineCount() > 10)
			vfile.RemoveLine(vfile.GetLineCount() - 1);

		vfile.Write();
		vfile.Close();
	}

	// First launch: run the guided setup wizard before the network stack comes up, so the
	// chosen ports, enabled networks and UPnP setting take effect when
	// ReinitializeNetwork() runs below. The wizard applies and saves every preference it
	// collects; it only hands back which bootstrap files to fetch.
#ifndef AMULE_DAEMON
	bool firstRunWizardShown = false;
	bool wizardWantsServerMet = false;
	bool wizardWantsNodesDat = false;
	// Gate on the explicit "wizard completed" flag rather than the inferred first-run flag:
	// a cancelled wizard leaves the flag unset, so it reappears next launch until the user
	// actually finishes it.
	if (!thePrefs::IsFirstRunWizardDone()) {
		// Only offer a bootstrap download when the corresponding data is actually missing:
		// the wizard can reappear after a cancelled run, and by then the user may already
		// have populated server.met -- probed for real entries, since a cancelled run leaves
		// an empty one -- or nodes.dat.
		const bool needServerMet = thePrefs::GetNetworkED2K() &&
					   !ServerMetHasServers(thePrefs::GetConfigDir() + "server.met");
		const bool needNodesDat = thePrefs::GetNetworkKademlia() &&
					  !wxFileExists(thePrefs::GetConfigDir() + "nodes.dat");

		FirstRunWizard::Result wiz = FirstRunWizard::Run(NULL, needServerMet, needNodesDat);
		firstRunWizardShown = true;
		wizardWantsServerMet = wiz.downloadServerMet;
		wizardWantsNodesDat = wiz.downloadNodesDat;
	}
#endif

	// Validate (and create if needed) the temp / incoming directories.
	// Deferred to here so the first-run wizard above could redirect them.
	CPath outDir;
	if (CheckMuleDirectory("temp", thePrefs::GetTempDir(), thePrefs::GetConfigDir() + "Temp", outDir)) {
		thePrefs::SetTempDir(outDir);
	} else {
		return false;
	}
	if (CheckMuleDirectory(
		    "incoming", thePrefs::GetIncomingDir(), thePrefs::GetConfigDir() + "Incoming", outDir)) {
		thePrefs::SetIncomingDir(outDir);
	} else {
		return false;
	}

	m_statistics = new CStatistics();

#ifdef AMULE_SHOW_SPLASH
	// Up here rather than after InitGui() because known.met, clients.met and the IP filter are
	// all read below, and on a large library that is the longest stretch of the whole startup
	// with nothing on screen at all. Nothing between here and InitGui() can abort -- the last
	// bail-out is the incoming-directory check above -- so the splash cannot outlive a run that
	// never gets a window. No parent: amuledlg does not exist yet, and the splash centres on
	// the screen rather than on it anyway.
	//
	// known.met gets a band sized by work, like the temp and scan bands below, in the same
	// unit: one file of the shared scan. A 300k-file library reported 21.5 s to load
	// known.met and 22 s to scan, so a record costs about what a scanned file does; retune
	// from the Startup phases line. The scan is estimated from that same record count, so the
	// count cancels and only the weights set the split.
	constexpr int kKnownRecordWeight = 1;
	constexpr int kScanFileWeight = 1;
	constexpr int kScanBandEnd = 100;
	// Stays 0 unless known.met has records: a first run has nothing to load or to estimate.
	int knownBandEnd = 0;
	CSplashScreen *splash = new CSplashScreen(nullptr);
	m_splash = splash;
	splash->Show();
	splash->AwaitFirstPaint();
	const wxLongLong preloadStart = wxGetUTCTimeMillis();
	splash->SetProgress(_("Loading known files"), 0, true);
#endif

	// Empty outside the splash build, which the daemon and the remote GUI are.
	CKnownFileList::LoadProgressCb knownProgress;
#ifdef AMULE_SHOW_SPLASH
	knownProgress = [splash, &knownBandEnd](uint32 loaded, uint32 total) {
		if (loaded == 0) {
			knownBandEnd =
				(kScanBandEnd * kKnownRecordWeight) / (kKnownRecordWeight + kScanFileWeight);
		}
		const int percent =
			total ? static_cast<int>((knownBandEnd * static_cast<uint64>(loaded)) / total) : 0;
		splash->SetProgress(CFormat(_("Loading known files (%u of %u)")) % loaded % total, percent);
	};
#endif

	clientlist = new CClientList();
	friendlist = new CFriendList();
	chatsessions = new CChatSessionStore();
	searchlist = new CSearchList();
	browsemanager = new CBrowseManager();
	knownfiles = new CKnownFileList(knownProgress);
#ifdef AMULE_SHOW_SPLASH
	const wxLongLong knownDoneAt = wxGetUTCTimeMillis();
	splash->SetProgress(_("Loading credits"), knownBandEnd, true);
#endif
	canceledfiles = new CHashListFile("canceled.met");
	serverlist = new CServerList();

	sharedfiles = new CSharedFileList(knownfiles);
	clientcredits = new CClientCreditsList();
#ifdef AMULE_SHOW_SPLASH
	const wxLongLong creditsDoneAt = wxGetUTCTimeMillis();
	splash->SetProgress(_("Loading IP filter"), knownBandEnd, true);
#endif

	// bugfix - do this before creating the uploadqueue
	downloadqueue = new CDownloadQueue();
	uploadqueue = new CUploadQueue();

	// partFileWriteThread / partFileHashThread are constructed AFTER InitGui() further
	// down: both spawn a wxThread in their ctor, and the amuled `-f` fork only carries the
	// calling thread to the child. Constructing them pre-fork would leave the C++ objects
	// alive in the daemon child with their POSIX threads gone, so FlushBuffer's PB_PENDING
	// items would never drain and the `.part` file would stay at 0 bytes while the network
	// side received chunks.
	ipfilter = new CIPFilter();
#ifdef AMULE_SHOW_SPLASH
	const wxLongLong filterDoneAt = wxGetUTCTimeMillis();
#endif

	// Creates all needed listening sockets
	wxString msg;
	if (!ReinitializeNetwork(&msg)) {
		AddLogLineNS("\n");
		AddLogLineNS(msg);
	}
#ifdef ENABLE_IPV6
	LogAddressFamilies(listensocket ? listensocket->BoundHost() : wxString());
#endif

	// The GitHub version check and the server.met auto-update used to fire from here,
	// before the partfile load and shared-file scan below. On busy setups the wxWebSession
	// worker then competes with the saturated main thread for CPU, libcurl's state machine
	// advances less, and DNS resolution can time out. Both now fire after
	// sharedfiles->Reload() returns.

	// Create main dialog, or fork to background (daemon).
	InitGui(m_geometryEnabled, m_geometryString);

#ifdef AMULE_SHOW_SPLASH
	// Both list controls are batched for the whole startup: part-file loading fills the
	// download list and the scan plus hashing fill the shared list, and each
	// individually-sorted insert rebuilds the row index, so a burst of thousands is
	// quadratic. BeginBatchUpdate turns those into appends plus one sort at the end, held
	// until the hash queue drains.
	if (theApp->amuledlg && theApp->amuledlg->m_transferwnd &&
		theApp->amuledlg->m_transferwnd->downloadlistctrl) {
		theApp->amuledlg->m_transferwnd->downloadlistctrl->BeginBatchUpdate();
	}
	if (theApp->amuledlg && theApp->amuledlg->m_sharedfileswnd &&
		theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl) {
		theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl->BeginBatchUpdate();
	}
	// One pump so the window is mapped and painted before the phases start; from here on
	// SetProgress repaints without running the event loop, so a half-initialised
	// application cannot be clicked into.
	wxYield();
	const wxLongLong splashPhaseStart = wxGetUTCTimeMillis();
#endif

#ifdef AMULE_DAEMON
	// Need to refresh wxSingleInstanceChecker after the daemon fork() !
	if (enable_daemon_fork) {
		RefreshSingleInstanceChecker();
		// No need to check IsAnotherRunning() - we've done it before.
	}
#endif

	// Has to be created after the call to InitGui: fork (when using posix threads) only
	// replicates the main thread, and the UBT constructor creates a thread.
	uploadBandwidthThrottler = new UploadBandwidthThrottler();

	// Start disk I/O thread -- must be after uploadBandwidthThrottler.
	// eMule ref: emule.cpp:748
	uploadDiskIOThread = new CUploadDiskIOThread();

	// Download disk-write and hashing threads. Same constraint as the upload disk I/O
	// thread above: each ctor calls wxThread::Run(), and amuled's `-f` fork only carries
	// the calling thread to the child. Constructing them post-fork ensures the spawned
	// POSIX threads belong to the child and actually drain the PartFileBufferedData queue.
	partFileWriteThread = new CPartFileWriteThread();
	partFileHashThread = new CPartFileHashThread();
	partMetWriter = new CPartMetWriter();
	// Detect at startup even when there are no media files to schedule, so an
	// enabled feature with a missing helper is reported once.
	if (thePrefs::GetMediaMetadataEnabled()) {
		thePrefs::IsMediaMetadataAvailable();
	}
	// Dedicated worker for media metadata, isolated from the shared
	// CThreadScheduler so a slow or hung probe can never stall completions.
	mediaProbeThread = new CMediaProbeThread();
	// Dedicated worker for the free-space probe, isolated for the same reason: statvfs()
	// blocks on the directory, and temp or incoming is commonly a network mount. Given its
	// paths straight away so the panels have a figure without waiting for the first core
	// tick.
	freeSpaceThread = new CFreeSpaceThread();
	freeSpaceThread->SetPaths(thePrefs::GetTempDir(), thePrefs::GetIncomingDir(), {});

	m_AsioService = new CAsioService;

	// Start performing background tasks. This starts loading the IP filter right away; the
	// log is confusing, because background log entries only print once the foreground goes
	// idle, which is after the partfiles have loaded.
	CThreadScheduler::Start();

	// These must be initialized after the gui is loaded.
#ifdef AMULE_SHOW_SPLASH
	// Bands per phase, sized from the timings this block logs. Measured on a 10 000-file
	// share: network setup came to 10 ms and 400 part files to 130 ms, against 6010 ms of
	// scanning, so the early phases get almost nothing -- an even split would leave the bar
	// parked at a third for the whole visible wait. The shared scan has no total until it
	// finishes, and counting first would walk the tree twice; known.met is last session's
	// view of the same tree, so it is the best estimate available.
	const size_t sharedEstimate = knownfiles ? knownfiles->GetKnownFileCount() : 0;

	// Weight the temp band by cost rather than by item count. On the same share with 400
	// part files: 130 ms to load them against 6010 ms to scan 10 000 files, i.e. 0.33 ms
	// each against 0.60 ms -- a part file is actually the cheaper item, since loading one
	// reads its .met and only stats the .part. Two rather than one leaves room for the
	// populated ones a real Temp directory holds. Capped well short of half the bar: the
	// scan is the phase that usually runs long, and it must keep room to show it. Both ends are
	// relative to where known.met left the bar.
	constexpr int kPartFileWeight = 2;
	constexpr int kTempBandMaxShare = 40; // percent of what is left after network
	const int networkBandEnd = knownBandEnd + 2;
	const int tempBandMaxEnd =
		networkBandEnd + ((kScanBandEnd - networkBandEnd) * kTempBandMaxShare) / 100;

	splash->SetProgress(_("Initializing network"), knownBandEnd, true);
#endif
	if (thePrefs::GetNetworkED2K()) {
		serverlist->Init();
	}

#ifdef AMULE_SHOW_SPLASH
	const wxLongLong networkDoneAt = wxGetUTCTimeMillis();
	splash->SetProgress(_("Loading temp files"), networkBandEnd, true);
	// Part-file totals are exact: LoadMetFiles enumerates the directory into a vector
	// before loading any of them, so the band end can be sized against the shared estimate
	// on the first callback.
	size_t partFilesLoaded = 0;
	int tempBandEnd = networkBandEnd;
	downloadqueue->LoadMetFiles(thePrefs::GetTempDir(), [&](size_t loaded, size_t total) {
		if (partFilesLoaded == 0) {
			partFilesLoaded = total;
			const size_t weighted = kPartFileWeight * total;
			const size_t whole = weighted + sharedEstimate;
			tempBandEnd = networkBandEnd +
				      static_cast<int>(((kScanBandEnd - networkBandEnd) * weighted) / whole);
			tempBandEnd = std::min(tempBandEnd, tempBandMaxEnd);
		}
		const int percent =
			networkBandEnd + static_cast<int>(((tempBandEnd - networkBandEnd) * loaded) / total);
		splash->SetProgress(CFormat(_("Loading temp files (%u of %u)")) % loaded % total, percent);
	});
	const wxLongLong tempDoneAt = wxGetUTCTimeMillis();

	// With no known.met -- a first run -- there is no estimate, so the bar holds at the band
	// start and the count in the status text carries the information instead. That is also
	// the run where everything found needs hashing, so the held-back band is not wasted:
	// the hashing phase below spends it.
	const int scanBandEnd = (sharedEstimate > 0) ? kScanBandEnd : tempBandEnd;
	splash->SetProgress(_("Loading shared files"), tempBandEnd, true);
	// Kept for the log line below: the scan reports its running count to the splash but had
	// no way to report the final one, so the estimate was printed with nothing to compare
	// it against.
	size_t sharedScanned = 0;
	sharedfiles->Reload([&](size_t scanned) {
		sharedScanned = scanned;
		int percent = tempBandEnd;
		if (sharedEstimate > 0) {
			// Clamped below the band end: an estimate that undershoots must
			// not park the bar at 100% while the scan is still running.
			const size_t capped = std::min(scanned, sharedEstimate);
			percent = tempBandEnd +
				  static_cast<int>(((scanBandEnd - tempBandEnd) * capped) / sharedEstimate);
		}
		splash->SetProgress(CFormat(_("Loading shared files (%u)")) % scanned, percent);
		return true;
	});
	const wxLongLong sharedDoneAt = wxGetUTCTimeMillis();

	// Normal level, not debug: these are the numbers the phase weighting above is meant to
	// be tuned from, and a measurement that needs verbose logging turned on first is one
	// nobody will report back. Both phases report count then duration, and the estimate
	// says what it estimates -- it is a file count from known.met, and printing it as a
	// bare number after a millisecond figure read as an estimated duration. The preferences
	// figure is bracketed because it is part of "to splash", not added to it.
	AddLogLineN(CFormat(LOG_DIAGNOSTIC("Startup phases: to splash %lld ms (preferences %lld ms), known "
					   "files %lld ms, credits %lld ms, IP filter "
					   "%lld ms, network %lld ms, %u part files %lld ms, shared "
					   "scan %u files ") "%lld ms (estimated %u files)") %
		    (preloadStart - initStart).GetValue() % (prefsDoneAt - prefsStart).GetValue() %
		    (knownDoneAt - preloadStart).GetValue() % (creditsDoneAt - knownDoneAt).GetValue() %
		    (filterDoneAt - creditsDoneAt).GetValue() %
		    (networkDoneAt - splashPhaseStart).GetValue() % partFilesLoaded %
		    (tempDoneAt - networkDoneAt).GetValue() % sharedScanned %
		    (sharedDoneAt - tempDoneAt).GetValue() % sharedEstimate);

	// The scan has everything it is going to have: the files it recognised are listed, and
	// the ones it did not are now queued for hashing. That drain is the slowest part of a
	// first run by a wide margin -- hashing cost scales with bytes, not files -- and it
	// used to hold the splash up with it, so a large share of new files left the
	// application unreachable. The window goes up here instead, and the drain finishes
	// behind it.
	splash->SetProgress(_("Starting up"), 100, true);
	ShowMainWindowAfterScan();

	const size_t pendingHashes = CThreadScheduler::GetPendingCount(kSplashHashTaskType);
	if (pendingHashes == 0) {
		FinishStartupHashing();
	} else {
		// Each completion appends its row (the batch is still open, so that stays O(1)) and
		// the tick below sorts them into place, keeping the list ordered without paying a
		// row-index rebuild per file.
		UpdateStartupHashProgress();
		if (theApp->amuledlg && theApp->amuledlg->m_sharedfileswnd &&
			theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl) {
			// Rows from the drain are announced to the model once per tick
			// rather than once per file; see SetStartupDrainMode().
			theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl->SetStartupDrainMode(true);
		}
		m_splashPollTimer.SetOwner(this, ID_SPLASH_POLL_TIMER);
		Bind(wxEVT_TIMER, &CamuleApp::OnSplashPollTimer, this, ID_SPLASH_POLL_TIMER);
		// Once a second: this is the sort cadence now, not a counter
		// animation, and GetPendingCount() takes the scheduler's lock.
		m_splashPollTimer.Start(1000);
	}
#else
	downloadqueue->LoadMetFiles(thePrefs::GetTempDir());
	sharedfiles->Reload();
#endif

	// Restore search results saved on a previous clean shutdown (StoredSearches.met).
	// Registering each restored search with the EC multi-search registry makes it reachable
	// via EC_OP_SEARCH_LIST for any client that connects later.
	//
	// Deliberately *after* LoadMetFiles() and sharedfiles->Reload(), not merely after those
	// objects are constructed. LoadSearches() recomputes each restored result's download
	// status through SetDownloadStatus(), which asks three lists whether they know the
	// hash. knownfiles and canceledfiles load in their own constructors, but
	// CDownloadQueue's constructor only makes an empty queue and it is LoadMetFiles() that
	// fills it -- so running the restore first meant every result asked an empty download
	// queue and came back NEW instead of QUEUED. Nothing corrected it afterwards either:
	// LoadMetFiles() appends to m_filelist directly rather than through AddDownload(), so
	// UpdateSearchFileByHash() never fires.
	for (uint32_t restoredId : searchlist->LoadSearches()) {
		RegisterRestoredSearch(restoredId);
	}
	// The monolithic search tabs are built from what the loop above just restored, so they
	// follow it rather than sitting in InitGui() where the list is still empty. No-op on
	// the daemon.
	RestoreSearchTabs();

	// Source seeds need two things: the part files they belong to, loaded just above, and a
	// filter to check the seeded IPs against, which the load-finished handler waits for
	// before running this same load. When the filter wins that race the handler runs first
	// and iterates an empty queue, dropping every seed, so run it again here. Re-adding a
	// source already in the queue is a no-op, so the overlap is harmless.
	if (thePrefs::GetSrcSeedsOn() && ipfilter->IsReady()) {
		downloadqueue->LoadSourceSeeds();
	}

	// Fire the deferred startup HTTP downloads now that the heavy local
	// I/O is done -- see the comment in OnInit() further up.
#ifdef ENABLE_VERSION_CHECK
	// Both the daemon and the monolithic app run the core version check: it updates the
	// internal state relayed over EC and, on the monolithic, drives the GUI popup. amulegui
	// is not a CamuleApp and runs its own CVersionCheck. The About dialog's "Check for
	// updates" button stays on CVersionCheck.
	if (thePrefs::GetCheckNewVersion()) {
		StartVersionCheck();
	}
#endif // ENABLE_VERSION_CHECK
	if (thePrefs::GetNetworkED2K() && thePrefs::AutoServerlist()) {
		// With an empty list, the manual completion path connects once the update ends.
		serverlist->UpdateServerMetFromURL(wxEmptyString, false, serverlist->GetServerCount() != 0);
	}

	// Start the fs-watcher after the initial scan so directories exist in shareddir_list
	// before Add() runs. The watcher is cheap when no events fire; gating it on the user
	// pref keeps inotify watches off the books.
	if (thePrefs::AutoRescanSharedDirs()) {
		sharedfiles->EnableDirectoryWatcher(true);
	}

	// Ensure that the up/down ratio is used
	CPreferences::CheckUlDlRatio();

	// Load saved friendlist (now, so it can update in GUI right away)
	friendlist->LoadList();

	// The user can start pressing buttons like mad if he feels like it.
	m_app_state = APP_STATE_RUNNING;

	// The listen socket has been bound since ReinitializeNetwork(), so a peer -- typically
	// one that had us in its source list moments ago -- can have connected while the rest
	// of this ran. CListenSocket::OnAccept() declines those, because until the line above
	// there was no loaded client list to hand them to, and declining leaves the connection
	// sitting unread. Take it now: it re-arms the acceptor, which otherwise would not
	// happen until the first core timer tick, well after we have asked a server for a
	// HighID.
	if (listensocket) {
		listensocket->Process();
	}

	{
#ifndef AMULE_DAEMON
		if (firstRunWizardShown) {
			// The first-run wizard already collected the user's bootstrap choices (and
			// UPnP / port settings, which were applied before ReinitializeNetwork ran).
			// Act on them now that the server list and sockets exist.
			if (wizardWantsServerMet && !thePrefs::AutoServerlist()) {
				serverlist->UpdateServerMetFromURL(wxEmptyString);
			}
			if (wizardWantsNodesDat) {
				UpdateNotesDat(thePrefs::GetKadNodesUrl());
			}
		} else {
			const bool needServerMet = !serverlist->GetServerCount() &&
						   thePrefs::GetNetworkED2K() && !thePrefs::AutoServerlist();
			const bool needNodesDat = thePrefs::GetNetworkKademlia() &&
						  !wxFileExists(thePrefs::GetConfigDir() + "nodes.dat");

			if (needServerMet || needNodesDat) {
				// Returning user who is missing a bootstrap file (e.g. just enabled a
				// network): offer to fetch what is gone. UPnP / ports live in
				// Preferences for these users, so this dialog stays focused on the
				// missing files.
				wxDialog dlg(static_cast<wxWindow *>(theApp->amuledlg),
					wxID_ANY,
					_("Network bootstrap"));
				wxBoxSizer *topSizer = new wxBoxSizer(wxVERTICAL);

				topSizer->Add(new wxStaticText(&dlg,
						      wxID_ANY,
						      _("aMule has detected missing network bootstrap "
							"files.\nSelect which ones to download:")),
					0,
					wxALL,
					10);

				wxCheckBox *serverMetCheck = NULL;
				if (needServerMet) {
					serverMetCheck = new wxCheckBox(
						&dlg, wxID_ANY, _("eD2k server list (server.met)"));
					serverMetCheck->SetValue(true);
					topSizer->Add(serverMetCheck, 0, wxLEFT | wxRIGHT | wxTOP, 10);
				}
				wxCheckBox *nodesDatCheck = NULL;
				if (needNodesDat) {
					nodesDatCheck = new wxCheckBox(
						&dlg, wxID_ANY, _("Kad bootstrap nodes (nodes.dat)"));
					nodesDatCheck->SetValue(true);
					topSizer->Add(nodesDatCheck, 0, wxLEFT | wxRIGHT | wxTOP, 10);
				}

				if (wxSizer *btnSizer = dlg.CreateButtonSizer(wxOK | wxCANCEL))
					topSizer->Add(btnSizer, 0, static_cast<int>(wxEXPAND) | wxALL, 10);

				dlg.SetSizerAndFit(topSizer);

				if (dlg.ShowModal() == wxID_OK) {
					if (serverMetCheck && serverMetCheck->GetValue()) {
						serverlist->UpdateServerMetFromURL(wxEmptyString);
					}
					if (nodesDatCheck && nodesDatCheck->GetValue()) {
						UpdateNotesDat(thePrefs::GetKadNodesUrl());
					}
				}
			}
		}
#else
		const bool needServerMet = !serverlist->GetServerCount() && thePrefs::GetNetworkED2K() &&
					   !thePrefs::AutoServerlist();
		const bool needNodesDat = thePrefs::GetNetworkKademlia() &&
					  !wxFileExists(thePrefs::GetConfigDir() + "nodes.dat");
		if (needServerMet) {
			serverlist->UpdateServerMetFromURL(wxEmptyString);
		}
		if (needNodesDat) {
			UpdateNotesDat(thePrefs::GetKadNodesUrl());
		}
#endif
	}

	// Autoconnect if that option is enabled
	if (thePrefs::DoAutoConnect()) {
		// The IP filter may still be loading, in which case its
		// load-finished event starts the networks these flags ask for.
		if (thePrefs::GetNetworkED2K()) {
			ipfilter->ConnectToAnyServerWhenReady();
		}
		if (thePrefs::GetNetworkKademlia()) {
			ipfilter->StartKADWhenReady();
		}
		// It may equally have finished already: it loads on a worker thread, and the splash
		// pumps the event loop while the local I/O above runs, so a fast filter is dispatched
		// long before this point and nothing would start the networks afterwards. No-op while
		// it is still loading.
		ipfilter->StartPendingNetworks();
	}

	// Enable GeoIP. The resolver is headless and core-owned so the daemon resolves country
	// codes for the EC tag exactly as monolithic amule does for local display. The flag
	// *images* are a GUI concern layered on top.
	EnableIP2Country(true, false); // startup: allow the auto-update refresh, in the background

	// Read amuleapi-passwords so the preferences know what is actually configured before
	// the dialog can be opened, and before the bind-vs-password warning below has to reason
	// about it.
	AmuleApiCredentials::RefreshState();

	// Run amuleapi?
	if (thePrefs::GetAmuleApiIsEnabled()) {
		StartAmuleApi(true);
	}

	return true;
}

void CamuleApp::StartAmuleApi(bool startup)
{
	if (!IsRunning() || m_amuleApiStopping || g_shutdownSignal || !thePrefs::GetAmuleApiIsEnabled() ||
		amuleapi_pid) {
		m_amuleApiRestart.Cancel();
		return;
	}
	if (!ClearAmuleApiToken()) {
		// A stale unread token would override the child's configured password.
		// Wait for cleanup to succeed before handing another credential to it.
		ScheduleAmuleApiRestart();
		return;
	}
	wxString amuleapiPath = ResolveHelperBinary(
		thePrefs::GetAmuleApiPath(), AutostartManager::GetCanonicalExecutablePath());

#if defined(__WXMAC__) && !defined(AMULE_DAEMON)
	// For the Mac GUI application, look for amuleapi in the bundle
	CFURLRef amuleapiUrl = CFBundleCopyAuxiliaryExecutableURL(CFBundleGetMainBundle(), CFSTR("amuleapi"));

	if (amuleapiUrl) {
		CFURLRef absoluteUrl = CFURLCopyAbsoluteURL(amuleapiUrl);
		CFRelease(amuleapiUrl);

		if (absoluteUrl) {
			CFStringRef amuleapiCfstr =
				CFURLCopyFileSystemPath(absoluteUrl, kCFURLPOSIXPathStyle);
			CFRelease(absoluteUrl);
			amuleapiPath = wxCFStringRef(amuleapiCfstr).AsString();
		}
	}
#endif

	CTerminationProcessAmuleApi *p = nullptr;
	if (amuleapiPath.IsEmpty()) {
		AddLogErrorC(CFormat(_("Not starting %s: it is neither next to aMule nor on PATH.")) %
			     thePrefs::GetAmuleApiPath());
	} else {
		// Hand the child an ephemeral EC credential instead of letting it read the
		// password-equivalent value out of amule.conf. Written 0600 into the config dir the
		// child is about to be pointed at, under the one name both sides derive from
		// webcommon; the child deletes it the moment it has read it, and OnCoreTimer removes
		// it regardless once the deadline expires. The path is deliberately NOT on the
		// command line: argv is world-readable via ps.
		//
		// A failure here is not fatal -- amuleapi still has its own configured EC password --
		// but it is worth saying, because that fallback is the credential we are trying to
		// stop using.
		std::string ecToken;
		try {
			ecToken = webcommon::GenerateEcToken();
			m_ecTokenVerifier = ECSRP::Verifier::Create(ecToken, GetEcTokenVerifier().salt);
		} catch (const std::exception &) {
			ECCrypt::SecureWipe(reinterpret_cast<uint8_t *>(ecToken.data()), ecToken.size());
			ecToken.clear();
			m_ecTokenVerifier = m_ecDummyTokenVerifier;
		}
		const std::string tokenPath =
			webcommon::EcTokenFilePath(std::string(thePrefs::GetConfigDir().utf8_str()));
		if (!ecToken.empty() && m_ecTokenVerifier.Valid() &&
			webcommon::WriteFileAtomic0600(tokenPath, ecToken + "\n")) {
			m_ecTokenFileExpiryMs = theStats::GetUptimeMillis() + EC_TOKEN_FILE_TTL_MS;
		} else {
			AddLogWarningC(CFormat(_("Could not write the amuleapi EC token to %s; "
						 "amuleapi will fall back to its configured password.")) %
				       wxString::FromUTF8(tokenPath.c_str()));
			m_ecTokenVerifier = m_ecDummyTokenVerifier;
		}

		ECCrypt::SecureWipe(reinterpret_cast<uint8_t *>(ecToken.data()), ecToken.size());
		// No --amule-config-file here: amuleapi takes the ephemeral token written just now
		// instead of reading the hashed EC password out of amule.conf.
		// It finds the token through the config dir passed below, which is also where its
		// admin and guest credentials live. The HTTP bind address and port, and where to reach
		// our EC listener, are passed explicitly; a non-loopback bind requires an admin password
		// or amuleapi refuses to start.
		wxString ecIp;
		uint16 ecPort = 0;
		if (ECServerHandler) {
			ECServerHandler->GetListenEndpoint(ecIp, ecPort);
		}
		const wxString cmd = AmuleApiCommand(amuleapiPath,
			thePrefs::GetConfigDir(),
			thePrefs::GetAmuleApiBindAddress(),
			thePrefs::GetAmuleApiPort(),
			ecIp,
			ecPort);
		const wxArrayString args = AmuleApiArguments(amuleapiPath,
			thePrefs::GetConfigDir(),
			thePrefs::GetAmuleApiBindAddress(),
			thePrefs::GetAmuleApiPort(),
			ecIp,
			ecPort);
#ifndef __WINDOWS__
		std::vector<wxWCharBuffer> buffers;
		std::vector<const wchar_t *> argv;
		buffers.reserve(args.size());
		argv.reserve(args.size() + 1);
		for (const wxString &arg : args) {
			buffers.emplace_back(arg.wc_str());
			argv.push_back(buffers.back().data());
		}
		argv.push_back(nullptr);
#endif
		amuleapi_pid = 0;
		m_amuleApiEarlyExit.reset();
		try {
			p = new CTerminationProcessAmuleApi(
				cmd, [this](int pid, int status) { OnAmuleApiTerminated(pid, status); });
			m_amuleApiProcess = p;
			m_amuleApiLaunching = true;
#ifdef __WINDOWS__
			// wxWidgets' argv overload does not preserve trailing Windows backslashes.
			amuleapi_pid = static_cast<int>(
				wxExecute(ExternalCommand::BuildWindowsCommandLine(args), wxEXEC_ASYNC, p));
#else
			amuleapi_pid = static_cast<int>(wxExecute(argv.data(), wxEXEC_ASYNC, p));
#endif
			if (amuleapi_pid > 0 && !m_amuleApiEarlyExit) {
				p->StartOutputDrain();
			}
		} catch (...) {
			// wxExecute can throw if its launch environment is unusable. A failed
			// retry must not unwind out of the core timer and terminate aMule.
			AddLogLineN(_("An exception occurred while launching amuleapi."));
		}
		m_amuleApiLaunching = false;
		if (m_amuleApiEarlyExit) {
			// wxProcess deleted itself after OnTerminate.
			p = nullptr;
			m_amuleApiProcess = nullptr;
		}
	}
	bool amuleapi_ok = amuleapi_pid > 0;
	if (amuleapi_ok && m_amuleApiEarlyExit) {
		OnAmuleApiTerminated(amuleapi_pid, *m_amuleApiEarlyExit);
	} else if (amuleapi_ok) {
		m_amuleApiRestart.Started(theStats::GetUptimeMillis());
		AddLogLineC(CFormat(_("amuleapi running on pid %d")) % amuleapi_pid);
	} else {
		amuleapi_pid = 0;
		m_amuleApiProcess = nullptr;
		delete p;
		ClearAmuleApiToken();
		// Defer the modal until after OnInit returns. During OnInit the main window is not
		// yet visible on Windows, so a modal ShowAlert spawns invisible and blocks the message
		// loop waiting on input that cannot be given -- aMule then boots into an unresponsive
		// white window with only the error ding audible.
		if (!startup) {
			AddLogLineN(_("Could not launch amuleapi during automatic restart."));
			ScheduleAmuleApiRestart();
			return;
		}
		CallAfter([this]() {
			ShowAlert(_("You requested to run amuleapi on startup, "
				    "but the amuleapi binary cannot be run. Please "
				    "install the package containing aMule's REST API "
				    "server, or build aMule from source with "
				    "-DBUILD_AMULEAPI=YES and install it."),
				_("ERROR"),
				wxOK | wxICON_ERROR);
		});
	}
}

bool CamuleApp::ClearAmuleApiToken()
{
	m_ecTokenVerifier = m_ecDummyTokenVerifier;
	m_ecTokenFileExpiryMs = 0;
	const wxString tokenPath = wxString::FromUTF8(
		webcommon::EcTokenFilePath(std::string(thePrefs::GetConfigDir().utf8_str())).c_str());
	if (wxFileExists(tokenPath) && !wxRemoveFile(tokenPath)) {
		m_ecTokenFileExpiryMs = theStats::GetUptimeMillis() + EC_TOKEN_FILE_TTL_MS;
		AddLogLineN(CFormat(_("Could not remove the amuleapi EC token file: %s")) % tokenPath);
		return false;
	}
	return true;
}

void CamuleApp::ScheduleAmuleApiRestart()
{
	const uint64 now = theStats::GetUptimeMillis();
	m_amuleApiRestart.Failed(now);
	AddLogLineN(CFormat(_("amuleapi will restart in %u seconds.")) %
		    static_cast<unsigned>(m_amuleApiRestart.DelayMs() / 1000));
}

void CamuleApp::OnAmuleApiTerminated(int pid, int status)
{
	if (m_amuleApiLaunching) {
		// amuleapi_pid is not set yet: StartAmuleApi handles this exit once wxExecute returns.
		m_amuleApiEarlyExit = status;
		return;
	}
	if (pid != amuleapi_pid) {
		return;
	}
	amuleapi_pid = 0;
	m_amuleApiProcess = nullptr;
	ClearAmuleApiToken();
	if (status != 0 && IsRunning() && !m_amuleApiStopping && !g_shutdownSignal &&
		thePrefs::GetAmuleApiIsEnabled()) {
		ScheduleAmuleApiRestart();
	} else {
		m_amuleApiRestart.Cancel();
	}
}

static bool BindAddressIsIPv6(const wxString &address)
{
	return AddressFamilyPolicy::IsIPv6BindAddress(std::string(address.utf8_str()));
}

// The P2P sockets' bind address, without a port. One that does not resolve, an IPv6 one
// included, falls back to the IPv4 wildcard with IPv6 off.
static amuleIPV4Address P2PBindAddress()
{
	amuleIPV4Address address;
	SetListenerWidening(true);
	const wxString &configured = thePrefs::GetAddress();
	if (configured.IsEmpty()) {
		address.AnyAddress();
	} else if (!address.Hostname(configured)) {
		address.AnyAddress();
		SetListenerWidening(false);
		if (BindAddressIsIPv6(configured)) {
			AddLogWarningC(CFormat(_("Could not bind ports to %s: \"Bind local address to IP\" "
						 "takes an IPv4 address only. Listening on all IPv4 "
						 "addresses, without IPv6.")) %
				       configured);
		} else {
			AddLogErrorC(
				CFormat(_("Could not bind ports to the specified address: %s")) % configured);
		}
	}
	return address;
}

static amuleIPV4Address GetServerUDPAddress()
{
	amuleIPV4Address address = P2PBindAddress();
	address.Service(thePrefs::GetPort() + 3);
	return address;
}

bool CamuleApp::ReinitializeNetwork(wxString *msg)
{
	bool ok = true;
	static bool firstTime = true;

	if (!firstTime) {
		// TODO: Destroy previously created sockets
	}
	firstTime = false;

	// Some sanity checks first
	if (thePrefs::ECPort() == thePrefs::GetPort()) {
		// Select a random usable port in the range 1025 ... 2^16 - 1
		uint16 port = thePrefs::ECPort();
		while (port < 1024 || port == thePrefs::GetPort()) {
			port = GetRandomUint16();
		}
		thePrefs::SetECPort(port);

		wxString err = "Network configuration failed! You cannot use the same port\n"
			       "for the main TCP port and the External Connections port.\n"
			       "The EC port has been changed to avoid conflict, see the\n"
			       "preferences for the new value.\n";
		*msg << err;

		AddLogLineN("");
		AddLogWarningC(err);
		AddLogLineN("");

		ok = false;
	}

	if (thePrefs::GetUDPPort() == thePrefs::GetPort() + 3) {
		// Select a random usable value in the range 1025 ... 2^16 - 1
		uint16 port = thePrefs::GetUDPPort();
		while (port < 1024 || port == thePrefs::GetPort() + 3) {
			port = GetRandomUint16();
		}
		thePrefs::SetUDPPort(port);

		wxString err = "Network configuration failed! You set your UDP port to\n"
			       "the value of the main TCP port plus 3.\n"
			       "This port has been reserved for the Server-UDP port. The\n"
			       "port value has been changed to avoid conflict, see the\n"
			       "preferences for the new value\n";
		*msg << err;

		AddLogLineN("");
		AddLogWarningC(err);
		AddLogLineN("");

		ok = false;
	}

	// Create the address where we are going to listen
	// TODO: read this from configuration file
	amuleIPV4Address myaddr[4];

	// Create the External Connections socket (default 4712), ready to handle connections
	// from apps like amulecmd.
	//
	// An empty address means "any", which is a deliberate choice the user can make. A
	// configured address that will not resolve is a different case and must not fall
	// through to the same place: binding every interface because the requested one happens
	// to be down would silently expose full control of the daemon to networks the user
	// thought they had excluded. Interface IPs come and go, so this is reachable in normal
	// use -- fall back to loopback instead, where EC keeps working locally.
	if (thePrefs::GetECAddress().IsEmpty()) {
		myaddr[0].AnyAddress();
	} else if (!myaddr[0].Hostname(thePrefs::GetECAddress())) {
		AddLogWarningC(CFormat(_("External connection: could not bind to '%s', "
					 "listening on 127.0.0.1 only.")) %
			       thePrefs::GetECAddress());
		myaddr[0].Hostname("127.0.0.1");
	}
	myaddr[0].Service(thePrefs::ECPort());
	ECServerHandler = new ExternalConn(myaddr[0], msg);

	// Create the UDP socket TCP+3.
	// Used for source asking on servers.
	myaddr[1] = GetServerUDPAddress();
	wxString ip = myaddr[1].IPAddress();
	serverconnect = new CServerConnect(serverlist, myaddr[1]);
	wxString serverUdpHost = serverconnect->ServerUDPSocketBoundHost();
	if (serverUdpHost.IsEmpty()) {
		serverUdpHost = ip;
	}
	*msg << CFormat("*** Server UDP socket (TCP+3) at %s:%u\n") % serverUdpHost %
			((unsigned int)thePrefs::GetPort() + 3u);

	// Create the ListenSocket (aMule TCP socket), used for the client port, connections
	// from other clients and client-to-client source exchange. Default is 4662.
	myaddr[2] = myaddr[1];
	myaddr[2].Service(thePrefs::GetPort());
	listensocket = new CListenSocket(myaddr[2], nullptr, ListenerFamilies::FromPolicy);
	wxString listenHost = listensocket->BoundHost();
	if (listenHost.IsEmpty()) {
		listenHost = ip;
	}
	*msg << CFormat("*** TCP socket (TCP) listening on %s:%u\n") % listenHost %
			(unsigned int)(thePrefs::GetPort());
	// Notify(true) has already been called to the ListenSocket, so events may
	// be already coming in.
	if (!listensocket->IsOk()) {
		// If we weren't able to start listening, we need to warn the user
		wxString err;
		err = CFormat(_("Port %u is not available. You will be LOWID\n")) %
		      (unsigned int)(thePrefs::GetPort());
		*msg << err;
		AddLogErrorC(err);
		err.Clear();
		err = CFormat(_("Port %u is not available!\n\nThis means that you will be LOWID.\n\nCheck "
				"your network to make sure the port is open for output and input.")) %
		      (unsigned int)(thePrefs::GetPort());
		ShowAlert(err, _("ERROR"), wxOK | wxICON_ERROR);
	}
#ifdef ENABLE_IPV6
	const wxString &bindAddress = thePrefs::GetAddress();
	if (AddressFamilyPolicy::PermitsIPv6() && !bindAddress.IsEmpty() && !BindAddressIsIPv6(bindAddress)) {
		AddLogWarningCS(CFormat(_("IPv6 is off: \"Bind local address to IP\" is set to %s. Clear it, "
					  "or use \"Bind to network interface\" instead, to use IPv6.")) %
				bindAddress);
	}
#endif

	// Create the UDP socket, used for the extended eMule protocol (queue rating, file reask
	// ping) and for Kademlia. Default is port 4672.
	myaddr[3] = myaddr[1];
	myaddr[3].Service(thePrefs::GetUDPPort());
	clientudp = new CClientUDPSocket(myaddr[3], thePrefs::GetProxyData());
	if (!thePrefs::IsUDPDisabled()) {
		wxString clientUdpHost = clientudp->BoundHost();
		if (clientUdpHost.IsEmpty()) {
			clientUdpHost = ip;
		}
		*msg << CFormat("*** Client UDP socket (extended eMule) at %s:%u") % clientUdpHost %
				thePrefs::GetUDPPort();
	} else {
		*msg << "*** Client UDP socket (extended eMule) disabled on preferences";
	}

#ifdef ENABLE_IPV6
	// ReinitializeNetwork runs after the daemon fork; each manager owns its worker thread. They
	// exist before StartUPnP's first pinhole pass, so that pass asks PCP first.
	for (SIPv6PinholeState *pinhole : { &m_tcpPinhole, &m_udpPinhole }) {
		if (!pinhole->pcp) {
			pinhole->pcp = new pcp::PCPManager(pinhole->protocol);
		}
	}
#endif
#ifdef ENABLE_UPNP
	StartUPnP();
#endif

	// Sockets have just been (re)created, so the interface list this machine presents is as
	// current as it will ever be. Publishing it here also covers the reinitialisation path,
	// where a changed bind address or a first-run wizard can leave us on a different
	// interface entirely.
	RefreshLocalPublicIPv6Addresses();
	// After the refresh: the pinhole names the address it chooses.
	RequestIPv6Pinholes();

	return ok;
}

bool CamuleApp::RebindP2PSockets(bool tcpPortChanged, bool udpPortChanged, uint16 oldTcpPort, wxString *msg)
{
	if (!IsRunning() || (!tcpPortChanged && !udpPortChanged)) {
		return true;
	}

	const uint16 tcpPort = thePrefs::GetPort();
	const uint16 udpPort = thePrefs::GetUDPPort();
	const uint32 serverUdpPort = static_cast<uint32>(tcpPort) + 3;
	if (tcpPort == thePrefs::ECPort()) {
		*msg << _("The P2P TCP port conflicts with the External Connections port. "
			  "No sockets were changed.\n");
		return false;
	}
	if (serverUdpPort > 65535) {
		*msg << _("The P2P TCP port is too high for its associated server UDP port. "
			  "No sockets were changed.\n");
		return false;
	}
	if (serverUdpPort == udpPort) {
		*msg << _("The client UDP port conflicts with the server UDP port (TCP+3). "
			  "No sockets were changed.\n");
		return false;
	}

	const bool resumeServerConnection = tcpPortChanged && serverconnect &&
					    (serverconnect->IsConnected() || serverconnect->IsConnecting());
	amuleIPV4Address p2pAddress = P2PBindAddress();

	// TCP connections accepted by CListenSocket belong to its socket_list and
	// remain alive when only the acceptor is replaced.
	if (tcpPortChanged) {
		p2pAddress.Service(static_cast<uint16>(serverUdpPort));
		if (!serverconnect || !serverconnect->RebindServerUDPSocket(p2pAddress)) {
			*msg << CFormat(_("Could not rebind the server UDP port %u; no sockets were "
					  "changed.\n")) %
					static_cast<unsigned int>(serverUdpPort);
			return false;
		}

		p2pAddress.Service(tcpPort);
		if (!listensocket || !listensocket->Rebind(p2pAddress)) {
			p2pAddress.Service(static_cast<uint16>(oldTcpPort + 3));
			const bool serverUdpRestored = serverconnect->RebindServerUDPSocket(p2pAddress);
			*msg << CFormat(_("Could not rebind the P2P TCP port %u. %s")) %
					static_cast<unsigned int>(tcpPort) %
					(serverUdpRestored ? _("The previous listener and server UDP socket "
							       "remain active.\n")
							   : _("The server UDP socket could not be restored; "
							       "restart aMule.\n"));
			return false;
		}
	}

	if (udpPortChanged) {
		p2pAddress.Service(udpPort);
		if (!clientudp || !clientudp->Rebind(p2pAddress)) {
			bool listenerRestored = true;
			bool serverUdpRestored = true;
			if (tcpPortChanged) {
				p2pAddress.Service(oldTcpPort);
				listenerRestored = listensocket && listensocket->Rebind(p2pAddress);
				p2pAddress.Service(static_cast<uint16>(oldTcpPort + 3));
				serverUdpRestored =
					serverconnect && serverconnect->RebindServerUDPSocket(p2pAddress);
			}
			wxString restorationMessage;
			if (listenerRestored && serverUdpRestored) {
				restorationMessage =
					tcpPortChanged
						? _("The previous P2P listeners remain active.\n")
						: _("The previous client UDP socket remains active.\n");
			} else {
				restorationMessage = _(
					"Some previous P2P sockets could not be restored; restart aMule.\n");
			}
			*msg << CFormat(_("Could not rebind the client UDP port %u. %s")) %
					static_cast<unsigned int>(udpPort) % restorationMessage;
			return false;
		}
	}

	if (tcpPortChanged && thePrefs::GetNetworkED2K() &&
		(resumeServerConnection || thePrefs::DoAutoConnect())) {
		serverconnect->ConnectToAnyServer();
	}
	if (Kademlia::CKademlia::IsRunning()) {
		Kademlia::CKademlia::RecheckFirewalled();
	}

#ifdef ENABLE_UPNP
	// Keep the existing control point and its discovered WAN service. Recreating
	// it would repeat discovery.
	if (m_upnp) {
		if (!thePrefs::GetUPnPEnabled()) {
			// Disabling UPnP is an explicit request to remove every mapping and pinhole.
			m_upnp->DeletePortMappings(m_upnpMappings);
			m_upnp->DeleteIPv6Pinholes();
		} else {
			std::vector<CUPnPPortMapping> changedMappings;
			if (tcpPortChanged) {
				changedMappings.push_back(m_upnpMappings[1]);
				changedMappings.push_back(m_upnpMappings[2]);
			}
			if (udpPortChanged) {
				changedMappings.push_back(m_upnpMappings[3]);
			}
			if (!changedMappings.empty()) {
				m_upnp->DeletePortMappings(changedMappings);
			}
			if (tcpPortChanged) {
				m_upnpMappings[1] = CUPnPPortMapping(static_cast<uint16>(serverUdpPort),
					"UDP",
					thePrefs::GetUPnPEnabled(),
					"aMule UDP socket (TCP+3)");
				m_upnpMappings[2] = CUPnPPortMapping(tcpPort,
					"TCP",
					thePrefs::GetUPnPEnabled(),
					"aMule TCP Listen Socket");
			}
			if (udpPortChanged) {
				m_upnpMappings[3] = CUPnPPortMapping(udpPort,
					"UDP",
					thePrefs::GetUPnPEnabled(),
					"aMule UDP Extended eMule Socket");
			}
			changedMappings.clear();
			if (tcpPortChanged) {
				changedMappings.push_back(m_upnpMappings[1]);
				changedMappings.push_back(m_upnpMappings[2]);
			}
			if (udpPortChanged) {
				changedMappings.push_back(m_upnpMappings[3]);
			}
			if (!changedMappings.empty()) {
				m_upnp->AddPortMappings(changedMappings);
			}
		}
	}
#endif
#ifdef ENABLE_IPV6
	// The listener may have changed between the IPv6 wildcard and a concrete bind.
	SetSocketLocalIPv6(SelectedLocalIPv6().value_or(CNetworkAddress::Absent()));
#endif
	// Moves the pinhole to the port we now listen on, whichever protocol owns it.
	RequestIPv6Pinholes();

	AddLogLineC(_("P2P listening sockets rebound; established peer connections "
		      "were kept."));
	return true;
}

#ifdef ENABLE_IPV6
static std::optional<CNetworkAddress> s_advertisedIPv6Choice;
static std::optional<CNetworkAddress> s_lastAdvertisedIPv6;
static std::optional<CNetworkAddress> s_lastNotifiedIPv6;
static std::optional<CNetworkAddress> s_lastKadPublishedIPv6;
#endif

void RefreshLocalPublicIPv6Addresses()
{
	const std::vector<NetworkInterface> interfaces = DetectNetworkInterfaces();
	std::vector<CPublicIPv6Corroboration::Address> local;
	for (const NetworkInterface &iface : interfaces) {
		for (const NetworkInterfaceIPv6 &address : iface.ipv6) {
			local.push_back(address.bytes);
		}
	}
	// Publishing the set is only half of it: the same call re-validates an already adopted
	// reflection against the addresses we still hold, which is how a prefix renumber gets
	// noticed at all.
	ObservedPublicIPv6().SetLocalAddresses(local, ::GetTickCount64());
#ifdef ENABLE_IPV6
	std::optional<CNetworkAddress> choice =
		ChooseAdvertisedIPv6(interfaces, thePrefs::GetNetworkInterface());
#ifdef AMULE_IPV6_TEST_HOOK
	// No interface lists ::1, so the test address stands in for the chosen one.
	if (NetworkAddressPolicy::TestLoopbackIPv6()) {
		choice = CNetworkAddress::IPv6FromOctets(NetworkAddressPolicy::kIPv6Loopback);
	}
#endif
	const bool changed = choice != s_advertisedIPv6Choice;
	if (changed) {
		ObservedPublicIPv6().ForgetVerdicts();
		IPv6ReachabilityProof().Clear();
	}
	s_advertisedIPv6Choice = choice;
	// The send path reads the snapshot, not the static written here.
	if (theApp) {
		SetSocketLocalIPv6(SelectedLocalIPv6().value_or(CNetworkAddress::Absent()));
	}
	// The pinhole names the address: move it now, before a server probes the new one.
	if (changed && theApp) {
		theApp->RequestIPv6Pinholes();
	}
#endif
}

#ifdef ENABLE_IPV6
// Only the IPv6 wildcard accepts on whatever address we advertise. An empty host means the
// listener is down; a concrete IPv6 bind (a configured /eMule/Address) accepts on that one
// address only, which need not be the one chosen from the interfaces.
static bool ListenerAcceptsIPv6()
{
	return theApp->listensocket && theApp->listensocket->BoundHost() == "[::]";
}

static bool ClientUDPAcceptsIPv6()
{
	return theApp->clientudp && theApp->clientudp->BoundHost() == "[::]";
}

std::optional<CNetworkAddress> SelectedLocalIPv6()
{
	return UsableLocalIPv6(s_advertisedIPv6Choice, ListenerAcceptsIPv6());
}

SAdvertisedIPv6Facts CurrentAdvertisedIPv6Facts()
{
	SAdvertisedIPv6Facts facts;
	facts.choice = s_advertisedIPv6Choice;
	facts.contradicted = s_advertisedIPv6Choice &&
			     ObservedPublicIPv6().IsPrefixVetoed(*s_advertisedIPv6Choice, ::GetTickCount64());
	facts.mode = thePrefs::GetAdvertiseIPv6Mode();
	// The two kinds of evidence: the server's dial-back verdict, and a hello that reached us from
	// another /48. A failed probe withdraws the address even when the hello proved it, because the
	// server tests what peers actually reach.
	CServer *const server = theApp->serverconnect ? theApp->serverconnect->GetCurrentServer() : nullptr;
	// A verdict is about one address, so a change to another one has not been probed and the old
	// answer must not speak for it.
	const bool verdictIsAboutChoice = server != nullptr && facts.choice.has_value() &&
					  server->GetIPv6VerdictAddress() == *facts.choice;
	facts.serverVerified =
		verdictIsAboutChoice && server->GetIPv6Verdict() == EServerIPv6Verdict::Verified;
	facts.serverProbeFailed =
		verdictIsAboutChoice && server->GetIPv6Verdict() == EServerIPv6Verdict::Failed;
	facts.serverProbes = server != nullptr && server->SupportsIPv6Probe();
	facts.provedByInboundHello = IPv6ReachabilityProof().IsProven(::GetTickCount64());
	facts.ipv6Built = true;
	facts.familyPermitted = AddressFamilyPolicy::PermitsIPv6();
	facts.proxyEnabled = thePrefs::GetProxyData()->m_proxyEnable;
	facts.listenerAcceptsIPv6 = ListenerAcceptsIPv6();
	return facts;
}

bool CamuleApp::GetIPv6Advertising(uint8 &state, wxString &publicIP) const
{
	const SAdvertisedIPv6Facts facts = CurrentAdvertisedIPv6Facts();
	state = static_cast<uint8>(DescribeAdvertisedIPv6(facts));
	publicIP = facts.choice ? facts.choice->ToWxString() : wxString();
	return true;
}

std::optional<CNetworkAddress> AdvertisedIPv6ForPeers()
{
	const SAdvertisedIPv6Facts facts = CurrentAdvertisedIPv6Facts();

	// Always ignores a failed probe by design: the user asserted the port is reachable. It must
	// not pass silently, but this runs on every refresh, so only the transition is logged.
	static bool loggedFailedProbe = false;
	if (facts.mode == EIPv6AdvertisingMode::Always && facts.serverProbeFailed != loggedFailedProbe) {
		loggedFailedProbe = facts.serverProbeFailed;
		if (facts.serverProbeFailed) {
			AddLogLineN(
				CFormat("Advertising our IPv6 address anyway: the server could not "
					"reach %s in its dial-back probe") %
				(facts.choice ? facts.choice->ToWxString() : wxString("the chosen address")));
		}
	}

	// Every call, not only on a change of the advertised address: the chosen one moves with the
	// interface choice and the listener, which this function is called after.
	SetSocketLocalIPv6(SelectedLocalIPv6().value_or(CNetworkAddress::Absent()));
	const std::optional<CNetworkAddress> advertised = DecideAdvertisedIPv6(facts);
	if (ShouldRepublishKadSources(s_lastKadPublishedIPv6, facts)) {
		if (theApp->sharedfiles) {
			theApp->sharedfiles->ClearKadSourcePublishInfo();
		}
		s_lastKadPublishedIPv6 = advertised;
	}
	if (advertised != s_lastAdvertisedIPv6) {
		if (advertised) {
			AddLogLineN(CFormat("Advertising our IPv6 address %s to peers") %
				    advertised->ToWxString());
		} else if (facts.contradicted) {
			AddLogLineN("No longer advertising an IPv6 address to peers: they see us arriving "
				    "from a prefix this host does not hold");
		} else {
			AddLogLineN("No longer advertising an IPv6 address to peers");
		}
		if (ShouldMarkIPv6ChangeNotification(s_lastNotifiedIPv6, advertised) && theApp->clientlist) {
			theApp->clientlist->MarkIPv6ChangeNotificationPending();
			s_lastNotifiedIPv6 = advertised;
		}
		SetSocketAdvertisedIPv6(advertised.value_or(CNetworkAddress::Absent()));
		s_lastAdvertisedIPv6 = advertised;
	}

	if (theApp->serverconnect) {
		// One send per refresh: the address a probing server has to test, or what the peers
		// decision allows. UpdateAdvertisedIPv6() sends only when the address changed.
		theApp->serverconnect->UpdateAdvertisedIPv6(ServerAddressToSend(facts));
	}

	// The ED2K Info rows show both.
	static std::optional<EIPv6AdvertisingState> shownState;
	static std::optional<CNetworkAddress> shownChoice;
	const EIPv6AdvertisingState state = DescribeAdvertisedIPv6(facts);
	if (state != shownState || facts.choice != shownChoice) {
		shownState = state;
		shownChoice = facts.choice;
		Notify_ServerUpdateED2KInfo();
	}
	return advertised;
}
#else
bool CamuleApp::GetIPv6Advertising(uint8 &, wxString &) const
{
	return false;
}
#endif

#ifdef ENABLE_UPNP
void CamuleApp::StartUPnP()
{
	// Nothing to do when UPnP is disabled, and we must never create a second control point
	// if one already exists -- e.g. the first-run bootstrap dialog enabling UPnP after
	// ReinitializeNetwork() ran.
	if (!thePrefs::GetUPnPEnabled() || m_upnp) {
		return;
	}

	// The mapped ports come straight from the preferences rather than the listening
	// sockets, so this can run independently of ReinitializeNetwork() (which owns the local
	// myaddr[] array).
	try {
		m_upnpMappings[0] = CUPnPPortMapping(thePrefs::ECPort(),
			"TCP",
			thePrefs::GetUPnPECEnabled(),
			"aMule TCP External Connections Socket");
		m_upnpMappings[1] = CUPnPPortMapping(thePrefs::GetPort() + 3,
			"UDP",
			thePrefs::GetUPnPEnabled(),
			"aMule UDP socket (TCP+3)");
		m_upnpMappings[2] = CUPnPPortMapping(
			thePrefs::GetPort(), "TCP", thePrefs::GetUPnPEnabled(), "aMule TCP Listen Socket");
		m_upnpMappings[3] = CUPnPPortMapping(thePrefs::GetUDPPort(),
			"UDP",
			thePrefs::GetUPnPEnabled(),
			"aMule UDP Extended eMule Socket");
		m_upnp = new CUPnPControlPoint(thePrefs::GetUPnPTCPPort());
		m_upnp->AddPortMappings(m_upnpMappings);
		RequestIPv6Pinholes();
	} catch (CUPnPException &e) {
		wxString error_msg;
		error_msg << e.what();
		AddLogWarningC(error_msg);
		fprintf(stderr, "%s\n", (const char *)unicode2char(error_msg));
	}
}
#endif

/* Original implementation by Bouc7 of the eMule Project. aMule Signature idea was
   designed by BigBob and implemented by Un-Thesis, with design inputs and suggestions
   from bothie. */
void CamuleApp::OnlineSig(bool zero /* reset stats (used on shutdown) */)
{
	// Do not do anything if online signature is disabled in Preferences
	if (!thePrefs::IsOnlineSignatureEnabled() || m_emulesig_path.IsEmpty()) {
		// We do not need to check m_amulesig_path because if m_emulesig_path is empty,
		// that means m_amulesig_path is empty too.
		return;
	}

	// Remove old signature files
	if (wxFileExists(m_emulesig_path)) {
		wxRemoveFile(m_emulesig_path);
	}
	if (wxFileExists(m_amulesig_path)) {
		wxRemoveFile(m_amulesig_path);
	}

	wxTextFile amulesig_out;
	wxTextFile emulesig_out;

	// Open both files if needed
	if (!emulesig_out.Create(m_emulesig_path)) {
		AddLogErrorC(_("Failed to create OnlineSig File"));
		// Will never try again.
		m_amulesig_path.Clear();
		m_emulesig_path.Clear();
		return;
	}

	if (!amulesig_out.Create(m_amulesig_path)) {
		AddLogErrorC(_("Failed to create aMule OnlineSig File"));
		// Will never try again.
		m_amulesig_path.Clear();
		m_emulesig_path.Clear();
		return;
	}

	wxString emulesig_string;
	wxString temp;

	if (zero) {
		emulesig_string = L"0\xA0.0|0.0|0";
		amulesig_out.AddLine("0\n0\n0\n0\n0\n0\n0.0\n0.0\n0\n0");
	} else {
		if (IsConnectedED2K()) {

			temp = CFormat("%d") % serverconnect->GetCurrentServer()->GetPort();

			// We are online
			emulesig_string =
				// Connected
				"1|"
				// Server name
				+ serverconnect->GetCurrentServer()->GetListName() +
				"|"
				// IP and port of the server
				+ serverconnect->GetCurrentServer()->GetFullIP() + "|" + temp;

			// Now for amule sig

			// Connected. State 1, full info
			amulesig_out.AddLine("1");
			// Server Name
			amulesig_out.AddLine(serverconnect->GetCurrentServer()->GetListName());
			// Server IP
			amulesig_out.AddLine(serverconnect->GetCurrentServer()->GetFullIP());
			// Server Port
			amulesig_out.AddLine(temp);

			if (serverconnect->IsLowID()) {
				amulesig_out.AddLine("L");
			} else {
				amulesig_out.AddLine("H");
			}

		} else if (serverconnect->IsConnecting()) {
			emulesig_string = L"0";

			// Connecting. State 2, No info.
			amulesig_out.AddLine("2\n0\n0\n0\n0");
		} else {
			// Not connected to a server
			emulesig_string = L"0";

			// Not connected, state 0, no info
			amulesig_out.AddLine("0\n0\n0\n0\n0");
		}
		if (IsConnectedKad()) {
			if (Kademlia::CKademlia::IsFirewalled()) {
				// Connected. Firewalled. State 1.
				amulesig_out.AddLine("1");
			} else {
				// Connected. State 2.
				amulesig_out.AddLine("2");
			}
		} else {
			// Not connected.State 0.
			amulesig_out.AddLine("0");
		}
		emulesig_string += "\xA";

		// Datarate for downloads
		temp = CFormat("%.1f") % (theStats::GetDownloadRate() / 1024.0);

		emulesig_string += temp + "|";
		amulesig_out.AddLine(temp);

		// Datarate for uploads
		temp = CFormat("%.1f") % (theStats::GetUploadRate() / 1024.0);

		emulesig_string += temp + "|";
		amulesig_out.AddLine(temp);

		// Number of users waiting for upload
		temp = CFormat("%d") % theStats::GetWaitingUserCount();

		emulesig_string += temp;
		amulesig_out.AddLine(temp);

		// Number of shared files (not on eMule)
		amulesig_out.AddLine(CFormat("%d") % theStats::GetSharedFileCount());
	}

	// eMule signature finished here. Write the line to the wxTextFile.
	emulesig_out.AddLine(emulesig_string);

	// Now for aMule signature extras

	// Nick on the network
	amulesig_out.AddLine(thePrefs::GetUserNick());

	// Total received in bytes
	amulesig_out.AddLine(CFormat("%llu") % theStats::GetTotalReceivedBytes());

	// Total sent in bytes
	amulesig_out.AddLine(CFormat("%llu") % theStats::GetTotalSentBytes());

	// amule version
#ifdef GITDATE
	amulesig_out.AddLine(VERSION " " GITDATE);
#else
	amulesig_out.AddLine(VERSION);
#endif

	if (zero) {
		amulesig_out.AddLine("0");
		amulesig_out.AddLine("0");
		amulesig_out.AddLine("0");
	} else {
		// Total received bytes in session
		amulesig_out.AddLine(CFormat("%llu") % theStats::GetSessionReceivedBytes());

		// Total sent bytes in session
		amulesig_out.AddLine(CFormat("%llu") % theStats::GetSessionSentBytes());

		// Uptime
		amulesig_out.AddLine(CFormat("%llu") % theStats::GetUptimeSeconds());
	}

	// Flush the files
	emulesig_out.Write();
	amulesig_out.Write();
} // End Added By Bouc7

#if wxUSE_ON_FATAL_EXCEPTION
// Gracefully handle fatal exceptions and print backtrace if possible
void CamuleApp::OnFatalException()
{
	/* Print the backtrace */
	wxString msg;
	msg << "\n--------------------------------------------------------------------------------\n"
	    << "A fatal error has occurred and aMule has crashed.\n"
	    << "Please assist us in fixing this problem by reporting the backtrace below as a\n"
	    << "GitHub issue, including as much information as possible regarding the\n"
	    << "circumstances of this crash. Issue tracker:\n"
	    << "    https://github.com/amule-org/amule/issues\n"
	    << "If possible, please try to generate a real backtrace of this crash:\n"
	    << "    https://amule-org.github.io/docs/contributing/bug-report\n\n"
	    << "----------------------------=| BACKTRACE FOLLOWS: |=----------------------------\n"
	    << "Current version is: " << FullMuleVersion << "\nRunning on: " << OSDescription << "\n\n"
	    << get_backtrace(1) // 1 == skip this function.
	    << "\n--------------------------------------------------------------------------------\n";

	theLogger.EmergencyLog(msg, true);

	// wx's handler calls abort() as soon as this returns, so without this the SIGABRT handler
	// adds a second, raw backtrace under a banner that blames the allocator. The symbolicated
	// one above is the report; this keeps it the only one.
	SuppressNextAbortBacktrace();
}
#endif

// Sets the localization of aMule
void CamuleApp::Localize_mule()
{
	InitCustomLanguages();
	InitLocale(m_locale, StrLang2wx(thePrefs::GetLanguageID()));
	if (!m_locale.IsOk()) {
		AddLogLineN(_("The selected locale seems not to be installed on your box. (Note: I'll try to "
			      "set it anyway)"));
	}
}

void CamuleApp::ShowAlertLater(const wxString &msg, const wxString &title, int flags)
{
#ifdef AMULE_DAEMON
	ShowAlert(msg, title, flags);
#else
	CallAfter([this, msg, title, flags] { ShowAlert(msg, title, flags); });
#endif
}

// Displays information related to important changes in aMule.
// Is called when the user runs a new version of aMule
void CamuleApp::Trigger_New_version(wxString new_version)
{
	wxString info = wxString(" --- ") +
			wxString(CFormat(_("This is the first time you run aMule %s")) % new_version) +
			" ---\n\n";
	if (new_version == "GIT") {
		info += _("This version is a testing version, updated daily, and\n");
		info += _("we give no warranty it won't break anything, burn your house,\n");
		info += _("or kill your dog. But it *should* be safe to use anyway.\n");
	}

	// General info
	info += "\n";
	info += _("More information, support and new releases can found at our homepage,\n");
	info += _("at https://amule-org.github.io, or in our IRC channel #aMule at irc.libera.chat.\n");
	info += "\n";
	info += _("Feel free to report any bugs to https://github.com/amule-org/amule/issues");

	ShowAlert(info, _("Info"), wxCENTRE | wxOK | wxICON_ERROR);
}

void CamuleApp::SetOSFiles(const wxString &new_path)
{
	if (thePrefs::IsOnlineSignatureEnabled()) {
		if (::wxDirExists(new_path)) {
			m_emulesig_path = JoinPaths(new_path, "onlinesig.dat");
			m_amulesig_path = JoinPaths(new_path, "amulesig.dat");
		} else {
			ShowAlert(_("The folder for Online Signature files you specified is INVALID!\n "
				    "OnlineSignature will be DISABLED until you fix it on preferences."),
				_("ERROR"),
				wxOK | wxICON_ERROR);
			m_emulesig_path.Clear();
			m_amulesig_path.Clear();
		}
	} else {
		m_emulesig_path.Clear();
		m_amulesig_path.Clear();
	}
}

#ifndef wxUSE_STACKWALKER
#define wxUSE_STACKWALKER 0
#endif
void CamuleApp::OnAssertFailure(
	const wxChar *file, int line, const wxChar *func, const wxChar *cond, const wxChar *msg)
{
	// The log copy, the backtrace and --disable-fatal are the same for every app and live
	// in CamuleAppCommon; only the base to fall through to is ours. IsRunning() gates the
	// dialog because wxWidgets cannot show one before the app is up or once it is tearing
	// down.
	if (ReportAssertFailure(file, line, func, cond, msg, wxThread::IsMain() && IsRunning())) {
		// Through the helper for the trap wx takes on the way out when the user chooses to stop.
		RunWxAssertHandler([&] { AMULE_APP_BASE::OnAssertFailure(file, line, func, cond, msg); });
	}
}

void CamuleApp::OnUDPDnsDone(CMuleInternalEvent &evt)
{
	CServerUDPSocket *socket = reinterpret_cast<CServerUDPSocket *>(evt.GetClientData());
	socket->OnHostnameResolved(evt.GetExtraInt64());
}

void CamuleApp::OnSourceDnsDone(CMuleInternalEvent &evt)
{
	downloadqueue->OnHostnameResolved(evt.GetExtraInt64());
}

void CamuleApp::OnServerDnsDone(CMuleInternalEvent &evt)
{
	AddLogLineNS(_("Server hostname notified"));
	serverconnect->OnServerHostnameResolved(evt.GetClientData(), evt.GetExtraInt64());
}

void CamuleApp::OnTCPTimer(CTimerEvent &WXUNUSED(evt))
{
	if (!IsRunning()) {
		return;
	}
	serverconnect->StopConnectionTry();
	if (IsConnectedED2K()) {
		return;
	}
	serverconnect->ConnectToAnyServer();
}

void CamuleApp::ForgetECObject(uint32 ecid)
{
	if (ECServerHandler) {
		ECServerHandler->ForgetObject(ecid);
	}
}

#if defined(ENABLE_UPNP) && defined(ENABLE_IPV6)
//! Leases are granted by the gateway and expire on their own, so they are asked for an hour at a
//! time and renewed at half of it.
static const unsigned int kIPv6PinholeLeaseSeconds = 3600;
#endif

#if defined(ENABLE_UPNP) && defined(ENABLE_IPV6)
//! Renews the gateway's pinholes off the main thread: the SOAP round trip and the service map
//! mutex belong to the scheduler's worker, not to the loop everything else waits on.
class CIPv6PinholeRenewalTask : public CThreadTask
{
public:
	CIPv6PinholeRenewalTask(CUPnPControlPoint *upnp, std::string currentClient)
	: CThreadTask(wxT("IPv6 pinhole renewal"), wxT("Renew or re-add expiring pinholes"), ETP_High)
	, m_upnp(upnp)
	, m_currentClient(std::move(currentClient))
	{
	}

protected:
	void Entry() override { m_upnp->RenewExpiringIPv6Pinholes(m_currentClient); }

private:
	CUPnPControlPoint *m_upnp;
	const std::string m_currentClient;
};
#endif

void CamuleApp::RequestIPv6Pinholes()
{
#ifdef ENABLE_IPV6
	const std::optional<CNetworkAddress> local = SelectedLocalIPv6();
	std::optional<boost::asio::ip::address_v6> address;
	// Built straight from the stored octets: a text round-trip through make_address_v6 adds
	// nothing but an error path.
	if (local && local->IsIPv6()) {
		address = boost::asio::ip::address_v6(local->GetOctets());
	}
	struct SWanted
	{
		SIPv6PinholeState &state;
		// On [::]: otherwise a pinhole would expose whatever else binds the port.
		bool acceptsIPv6;
		uint16 port;
	};
	// Not the server UDP socket: it stays on IPv4.
	const SWanted wanted[] = {
		{ m_tcpPinhole, ListenerAcceptsIPv6(), thePrefs::GetPort() },
		{ m_udpPinhole, ClientUDPAcceptsIPv6(), thePrefs::GetEffectiveUDPPort() },
	};
#ifdef ENABLE_UPNP
	const bool igd2 = m_upnp != nullptr && thePrefs::GetUPnPEnabled();
	std::string igd2Client;
#endif
	for (const SWanted &pinhole : wanted) {
		pcp::PCPManager *const pcpManager = pinhole.state.pcp;
		// A pinhole names a host, so it needs the address rather than a wildcard.
		const auto target = pcp::ApplicationTarget(
			thePrefs::GetUPnPEnabled(), pinhole.acceptsIPv6, address, pinhole.port);

		// One owner per pinhole, decided here only (see PinholeRoute).
		pcp::PinholeOwners owners;
		if (pcpManager) {
			const pcp::LeaseSnapshot lease = pcpManager->LeaseState();
			owners.pcpLease = lease.active;
			owners.pcpFailed = lease.failed;
		} else {
			owners.pcpFailed = true;
		}
#ifdef ENABLE_UPNP
		owners.igd2Available = igd2;
		owners.igd2Holds = igd2 && m_upnp->HoldsIPv6Pinhole(pinhole.state.protocol);
#endif
		const pcp::PinholeRoute route = pcp::DecidePinholeRoute(target.has_value(), owners);

		if (pcpManager) {
			switch (route) {
			case pcp::PinholeRoute::Close:
				pcpManager->ClearTarget();
				break;
			case pcp::PinholeRoute::IGD2:
				pcpManager->StandBy();
				break;
			case pcp::PinholeRoute::PCP:
			case pcp::PinholeRoute::IGD2Fallback:
				pcpManager->SetTarget(*target, pinhole.port);
				break;
			}
		}

#ifdef ENABLE_UPNP
		if (!igd2) {
			continue;
		}
		if (route == pcp::PinholeRoute::PCP) {
			// A handover is not a close: DeletePinhole would remove a shared PCP entry too.
			m_upnp->ReleaseIPv6Pinhole(pinhole.state.protocol);
			continue;
		}
		std::string client;
		if (route != pcp::PinholeRoute::Close) {
			client = local->ToString();
			igd2Client = client;
		}
		// An empty target closes the IGD2 pinhole.
		m_upnp->SetIPv6PinholeTarget(
			pinhole.state.protocol, client, pinhole.port, kIPv6PinholeLeaseSeconds);
#endif
	}

#ifdef ENABLE_UPNP
	if (igd2) {
		// Queued, not run: the pass sends SOAP and holds the service map mutex, and a slow
		// gateway must not stall the main loop.
		CThreadScheduler::AddTaskIfNoneOfType(new CIPv6PinholeRenewalTask(m_upnp, igd2Client));
	}
#endif
#endif
}

void CamuleApp::RenewIPv6PinholesNow()
{
#if defined(ENABLE_UPNP) && defined(ENABLE_IPV6)
	if (m_upnp) {
		m_upnp->RenewIPv6PinholesNow();
		RequestIPv6Pinholes();
	}
#endif
}

#ifdef ENABLE_IPV6
// A pinhole that opened after the server's dial-back failed is of no use until it dials again,
// whichever protocol opened it.
void CamuleApp::NoteIPv6PinholeOpened()
{
	if (serverconnect) {
		serverconnect->NoteIPv6PinholeOpened();
		AdvertisedIPv6ForPeers();
	}
}
#endif

void CamuleApp::CheckIPv6PinholeSignals()
{
#ifdef ENABLE_IPV6
	bool requestNow = false;
	for (SIPv6PinholeState *pinhole : { &m_tcpPinhole, &m_udpPinhole }) {
		if (!pinhole->pcp) {
			continue;
		}
		const pcp::LeaseSnapshot lease = pinhole->pcp->LeaseState();
		if (lease.active && !pinhole->pcpLeaseSeen && IsServerProbedPinhole(pinhole->protocol)) {
			NoteIPv6PinholeOpened();
		}
		// A PCP refusal hands the pinhole to IGD2, which should not wait for the next pass.
		requestNow = requestNow || lease.active != pinhole->pcpLeaseSeen ||
			     lease.failed != pinhole->pcpFailedSeen;
		pinhole->pcpLeaseSeen = lease.active;
		pinhole->pcpFailedSeen = lease.failed;
	}
#ifdef ENABLE_UPNP
	if (m_upnp) {
		if (m_upnp->TakeSettledGatewayChange()) {
			m_upnp->RenewIPv6PinholesNow();
			requestNow = true;
		}
		const unsigned int openings = m_upnp->IPv6PinholeOpenings();
		// Held during a login: its probe may have run before the pinhole opened, and only a
		// connected session can be asked to test again.
		const bool loggingIn = serverconnect && serverconnect->IsConnecting();
		if (openings != m_IPv6PinholeOpeningsSeen && !loggingIn) {
			m_IPv6PinholeOpeningsSeen = openings;
			NoteIPv6PinholeOpened();
		}
		const unsigned int losses = m_upnp->IPv6PinholeLosses();
		if (losses != m_IPv6PinholeLossesSeen) {
			m_IPv6PinholeLossesSeen = losses;
			// The proof came through the pinhole that closed, whatever the server can do now.
			IPv6ReachabilityProof().Clear();
			if (serverconnect) {
				serverconnect->NoteIPv6PinholeLost();
			}
			AdvertisedIPv6ForPeers();
		}
	}
#endif
	if (requestNow) {
		RequestIPv6Pinholes();
	}
#endif
}

void CamuleApp::OnQuicTimer(CTimerEvent &WXUNUSED(evt))
{
#ifdef AMULE_QUIC_TRANSPORT
	if (IsRunning() && clientudp) {
		clientudp->TickQuicFine();
	}
#endif
}

void CamuleApp::OnPunchTimer(CTimerEvent &WXUNUSED(evt))
{
#ifdef AMULE_NAT_TRAVERSAL
	if (IsRunning() && clientudp) {
		clientudp->TickPunchFine();
	}
#endif
}

void CamuleApp::OnCoreTimer(CTimerEvent &WXUNUSED(evt))
{
	// A walk of the shared files lets the daemon answer its control channel meanwhile, which can
	// deliver the next tick before this one has finished. The tick is not re-entrant: skip it.
	static bool inTick = false;
	if (inTick) {
		return;
	}
	struct TickGuard
	{
		TickGuard() { inTick = true; }
		~TickGuard() { inTick = false; }
	} tickGuard;

	// Former TimerProc section
	static uint64 msPrev1, msPrev5, msPrevSave, msPrevHist, msPrevOS, msPrevKnownMet, msPrevIfaces;
	uint64 msCur = theStats::GetUptimeMillis();
	TheTime = msCur / 1000;

	// Pinhole leases expire whether or not anything else happens, so a renewal is queued here
	// rather than left to an event that may never come. This also opens the pinhole for an address
	// chosen after start.
	static uint64 msPrevPinhole;
	if (msCur - msPrevPinhole >= 30000) {
		msPrevPinhole = msCur;
		RequestIPv6Pinholes();
	}
	CheckIPv6PinholeSignals();

	if (!IsRunning()) {
		return;
	}

	// Search-list changes from local and remote clients are coalesced into a bounded-rate
	// save, rather than rewriting every stored result set on each close or result packet.
	if (searchlist) {
		searchlist->StoreSearchesIfDirty(msCur);
	}

	// Check if we should terminate the app. OnShutdownSignal only sets the flag; the actual
	// exit trigger runs from here (normal context) every CORE_TIMER_PERIOD ms.
	if (g_shutdownSignal) {
#ifdef AMULE_DAEMON
#if defined(__APPLE__)
		// wxBase 3.3.2's wxAppConsole event loop on macOS does not honour ExitMainLoop
		// without a top-level window driving the close. Run OnExit() directly here for a
		// clean shutdown of all subsystems, then _exit() to terminate before wx's own static
		// destructors hit the NSURLSession cleanup crash also handled in OnExit's __APPLE__
		// block.
		static bool s_alreadyExiting = false;
		if (!s_alreadyExiting) {
			s_alreadyExiting = true;
			OnExit();
			_exit(0);
		}
#else
		ExitMainLoop();
#endif
#else
		wxWindow *top = GetTopWindow();

		if (top) {
			top->Close(true);
		} else {
			// No top-window, have to force termination.
			wxExit();
		}
#endif
	}

	// There is a theoretical chance that the core time function can recurse: if an event
	// function gets blocked on a mutex (communicating with the UploadBandwidthThrottler) wx
	// spawns a new event loop and processes more events, so under high CPU load a new core
	// timer event could be generated before the last one finished. Detect that and return
	// early.
	static bool recurse = false;
	if (recurse) {
		return;
	}
	recurse = true;

	if (uploadDiskIOThread) {
		uploadDiskIOThread->ObserveCoreTick(msCur);
	}

	ipfilter->StartPendingNetworks();

	if (!thePrefs::GetAmuleApiIsEnabled() || m_amuleApiStopping || g_shutdownSignal) {
		m_amuleApiRestart.Cancel();
	} else if (!amuleapi_pid && m_amuleApiRestart.IsDue(msCur)) {
		StartAmuleApi(false);
	}

	// clientudp is unguarded like the queues below: ReinitializeNetwork() always constructs it,
	// disabled UDP included -- it simply leaves it unopened. A null check here would also
	// tell the static analyser that the Kad recovery's clientudp->Close() further down can
	// be reached with a null pointer.
#ifdef AMULE_NAT_TRAVERSAL
	clientudp->TickNatT();
#endif
#ifdef AMULE_UTP_TRANSPORT
	clientudp->TickUtp();
#endif
#ifdef AMULE_NAT_TRAVERSAL
	serverconnect->ProcessPunchesAndWakes();
#endif
#ifdef AMULE_QUIC_TRANSPORT
	clientudp->TickQuic();
#endif

	uploadqueue->Process();
	downloadqueue->Process();
	sharedfiles->ProcessED2K(true);
	// theApp->clientcredits->Process();
	theStats::CalculateRates();

	if (msCur - msPrevHist > 1000) {
		// Unlike the other loop counters in this function this one will sometimes produce
		// two calls in quick succession, if there was a gap of more than one second between
		// calls to TimerProc. That is intentional: the history list then keeps an average of
		// one node per second.
		msPrevHist += 1000;

		m_statistics->RecordHistory();
	}

	if (msCur - msPrev1 > 1000) { // approximately every second
		msPrev1 = msCur;

		if (m_IP2Country) {
			m_IP2Country->Process();
		}

		// Keep the free-space worker's directories current. The paths can change under the
		// preferences dialog, and the worker must not read thePrefs itself -- no worker in
		// the tree does, and a wxString read concurrently with an assignment is a race
		// whatever the value.
		if (freeSpaceThread) {
			// A part file's folder is set for as long as it is in the queue, so the folders
			// only change when a download enters or leaves it. Walking every download each
			// second to find them again was a point of a core with tens of thousands of them.
			// The generation is read first, as GetListGeneration() asks: a change racing the
			// walk is then seen again on the next second.
			static uint64 partFileDirsGeneration = ~(uint64)0;
			static std::vector<CPath> partFileDirs;
			const uint64 generation = downloadqueue->GetListGeneration();
			if (generation != partFileDirsGeneration) {
				partFileDirsGeneration = generation;
				partFileDirs = downloadqueue->GetPartFileDirs();
			}
			freeSpaceThread->SetPaths(
				thePrefs::GetTempDir(), thePrefs::GetIncomingDir(), partFileDirs);
		}
		clientcredits->Process();
		clientlist->Process();
#ifdef AMULE_NAT_TRAVERSAL
		serverconnect->ProcessLowIdHolePunchDialBacks();
#endif

		// Publish files to server if needed.
		sharedfiles->Process();

		if (Kademlia::CKademlia::IsRunning()) {
			Kademlia::CKademlia::Process();
			if (Kademlia::CKademlia::GetPrefs()->HasLostConnection()) {
				StopKad();
				clientudp->Close();
				clientudp->Open();
				if (thePrefs::Reconnect()) {
					StartKad();
				}
			}
		}

		if (serverconnect->IsConnecting() && !serverconnect->IsSingleConnect()) {
			serverconnect->TryAnotherConnectionrequest();
		}
		if (serverconnect->IsConnecting()) {
			serverconnect->CheckForTimeout();
		}
		listensocket->UpdateConnectionsStatus();

#ifdef ENABLE_VERSION_CHECK
		// Periodic re-check: once per day, so a long-running amuled or monolithic amule
		// keeps its version state fresh instead of only checking at startup. Fires
		// immediately the first time the preference is enabled at runtime.
		// StartVersionCheck() self-stamps and skips the fetch within its own cooldown, so
		// re-entry here is harmless.
		if (thePrefs::GetCheckNewVersion()) {
			const time_t nowSec = time(nullptr);
			if (m_versionCheckLastAttempt == 0 ||
				nowSec - m_versionCheckLastAttempt >= 24 * 60 * 60) {
				StartVersionCheck();
			}
		}
#endif // ENABLE_VERSION_CHECK
	}

	if (msCur - msPrev5 > 5000) { // every 5 seconds
		msPrev5 = msCur;
		listensocket->Process();
	}

#ifdef ENABLE_NAT_TRAVERSAL
	// ed2k-server's LowID hole punch keepalive: roughly every 60 s, no new thread.
	static uint64 msPrevNatKeepalive;
	if (msCur - msPrevNatKeepalive >= 60 * 1000) {
		msPrevNatKeepalive = msCur;
		serverconnect->TrySendLowIdHolePunchKeepalive();
	}
#endif

	// Roughly every five minutes. An interface walk is too expensive to do per peer claim
	// and too rare to leave to startup: between the two, this is what notices a prefix
	// renumber or a privacy-address rotation on a session that never reconnects to a
	// server.
	if (msCur - msPrevIfaces >= 5 * 60 * 1000) {
		msPrevIfaces = msCur;
		RefreshLocalPublicIPv6Addresses();
#ifdef ENABLE_IPV6
		// Evaluating the advertised address is what republishes Kad sources and marks peers
		// for OP_CHANGE_CLIENT_IP. Left to the next hello, a node with only idle connections
		// would not act on an address change or a veto until one arrives.
		AdvertisedIPv6ForPeers();
#endif
	}

	if (msCur - msPrevSave >= 60000) {
		msPrevSave = msCur;
		theStats::Save();
	}

	// Special
	if (msCur - msPrevOS >= thePrefs::GetOSUpdate() * 1000ull) {
		OnlineSig(); // Added By Bouc7
		msPrevOS = msCur;
	}

	if (msCur - msPrevKnownMet >= 30 * 60 * 1000 /*There must be a prefs option for this*/) {
		// Save Shared Files data
		knownfiles->Save();
		sharedfiles->SaveKeywordPublishTimes();
		Kademlia::CSearch::SavePublishSeeds();
		msPrevKnownMet = msCur;
	}

	// Coalesced flush of media-probe tag and Verify Local Data updates: OnMediaProbeFinished
	// and OnVerifyLocalDataFinished bump m_knownMetDirtiedMs instead of saving inline; save
	// once here when they have been idle for 30 s. Resets the periodic timer above so
	// known.met is not rewritten twice in quick succession.
	if (m_knownMetDirtiedMs && msCur - m_knownMetDirtiedMs >= 30000) {
		knownfiles->Save();
		// This resets the periodic timer too, which would otherwise hold back this save.
		sharedfiles->SaveKeywordPublishTimes();
		Kademlia::CSearch::SavePublishSeeds();
		m_knownMetDirtiedMs = 0;
		msPrevKnownMet = msCur;
	}

	// Backstop for the amuleapi EC token file. The child unlinks it as soon as it has read
	// it, so in the normal case this finds nothing to do -- it exists for the child that
	// never got that far, so a live secret cannot be left at rest by a crash or a failed
	// exec. The in-memory token stays valid either way; only the file is transient.
	if (m_ecTokenFileExpiryMs && msCur >= m_ecTokenFileExpiryMs) {
		m_ecTokenFileExpiryMs = 0;
		const wxString tokenPath = wxString::FromUTF8(
			webcommon::EcTokenFilePath(std::string(thePrefs::GetConfigDir().utf8_str())).c_str());
		if (wxFileExists(tokenPath)) {
			if (!wxRemoveFile(tokenPath)) {
				// Retry cleanup after a transient filesystem failure.
				m_ecTokenFileExpiryMs = msCur + EC_TOKEN_FILE_TTL_MS;
			} else {
				AddDebugLogLineN(logGeneral,
					CFormat("amuleapi EC token file removed unread after %u ms: %s") %
						EC_TOKEN_FILE_TTL_MS % tokenPath);
			}
		}
	}

	// Recommended by lugdunummaster himself - from emule 0.30c
	serverconnect->KeepConnectionAlive();

	// Disarm recursion protection
	recurse = false;
}

#if !defined(CLIENT_GUI) && !defined(AMULE_DAEMON)
void CamuleApp::OnSplashPollTimer(wxTimerEvent &WXUNUSED(evt))
{
	UpdateStartupHashProgress();
}

void CamuleApp::UpdateStartupHashProgress()
{
	// What the scheduler reports is what remains, so the completed count is derived rather
	// than tracked -- one fewer thing to keep in step with a queue that other subsystems
	// also feed.
	const size_t remaining = CThreadScheduler::GetPendingCount(kSplashHashTaskType);

	CSharedFilesCtrl *sharedList = (theApp->amuledlg && theApp->amuledlg->m_sharedfileswnd)
					       ? theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl
					       : nullptr;
	if (sharedList) {
		// The count moves every tick; the order only moves when a hash finished and appended
		// a row. Hashing cost tracks bytes, so a large file is minutes of nothing followed by
		// one append -- sorting per tick regardless would rebuild the row index once a second
		// for no reordering.
		sharedList->SetHashingCount(remaining);
		sharedList->SortIfRowsAppended();
	}

	if (remaining == 0) {
		FinishStartupHashing();
	}
}

void CamuleApp::ShowMainWindowAfterScan()
{
	// The download list holds every part file there is going to be, so its
	// batch is simply over: one sort, one thaw.
	if (theApp->amuledlg && theApp->amuledlg->m_transferwnd &&
		theApp->amuledlg->m_transferwnd->downloadlistctrl) {
		theApp->amuledlg->m_transferwnd->downloadlistctrl->EndBatchUpdate();
	}

	// The shared list is not finished -- hashing still has files to hand it -- so its batch
	// stays open and only the freeze ends. Sorting what the scan found means the list is
	// ordered from the moment it is visible, and rows arriving later are appended and
	// sorted by the poll tick.
	if (theApp->amuledlg && theApp->amuledlg->m_sharedfileswnd &&
		theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl) {
		// Sort-if-dirty rather than an unconditional sort: the scan's files arrived as
		// appends and set the flag, and the first drain tick runs moments from here --
		// sorting outright would leave the flag set and have that tick repeat the largest
		// sort of the whole startup.
		theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl->SortIfRowsAppended();
		theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl->ThawForDisplay();
	}

	if (theApp->amuledlg) {
		theApp->amuledlg->ShowStartupWindow();
	}

	if (m_splash) {
		m_splash->Finish();
		m_splash = nullptr;
	}
}

void CamuleApp::FinishStartupHashing()
{
	m_splashPollTimer.Stop();

	if (theApp->amuledlg && theApp->amuledlg->m_sharedfileswnd &&
		theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl) {
		CSharedFilesCtrl *sharedList = theApp->amuledlg->m_sharedfileswnd->sharedfilesctrl;
		// Off first: it flushes whatever the last tick did not see, so the
		// batch below closes with the model already knowing every row.
		sharedList->SetStartupDrainMode(false);
		sharedList->SetHashingCount(0);
		// Ends the batch opened before the scan, without its sort: whatever was appended has
		// just been sorted, either by the tick that brought the count to zero or, when
		// nothing needed hashing, at the end of the scan. Nothing can append in between --
		// both run synchronously in one handler. The thaw inside is skipped too:
		// ShowMainWindowAfterScan() ended the freeze already.
		sharedList->EndBatchUpdate(false);
	}
}
#endif

void CamuleApp::OnFinishedHashing(CHashingEvent &evt)
{
	CKnownFile *owner = const_cast<CKnownFile *>(evt.GetOwner());
	CKnownFile *result = evt.GetResult();
	wxCHECK_RET(result || owner, "No result of hashing");

	if (owner) {
		// Check if the partfile still exists, as it might have
		// been deleted in the mean time.
		if (downloadqueue->IsPartFile(owner)) {
			// This cast must not be done before the IsPartFile
			// call, as dynamic_cast will barf on dangling pointers.
			dynamic_cast<CPartFile *>(owner)->PartFileHashFinished(result);
		}
	} else {
		static uint64 bytecount = 0;
		static wxLongLong lastFailsafeSave = 0;

		// CHashingTask runs against a stable file descriptor, so the hash completes even if
		// the file is renamed or unlinked mid-hash. Re-check the path at completion: if the
		// file is no longer where we hashed it from -- moved out of the watched tree,
		// deleted, or renamed to a different final path -- drop the result. Surfacing it
		// would leave a shared-list entry under a filename that does not exist on disk.
		const CPath hashedFullPath = result->GetFilePath().JoinPaths(result->GetFileName());
		if (!hashedFullPath.FileExists()) {
			AddDebugLogLineN(logKnownFiles,
				CFormat("Hashed file vanished before share, dropping: %s") % hashedFullPath);
			delete result;
			return;
		}
		// Written to while it was read: the hash can match neither the old content nor the new.
		time_t date;
		sint64 size;
		if (hashedFullPath.GetFileStat(date, size) &&
			(date != result->GetLastChangeDatetime() ||
				size != static_cast<sint64>(result->GetFileSize()))) {
			AddDebugLogLineN(logKnownFiles,
				CFormat("File changed while it was hashed, dropping the hash: %s") %
					hashedFullPath);
			sharedfiles->HashAgainWhenQuiet(hashedFullPath.GetRaw(), date, size);
			delete result;
			return;
		}

		if (knownfiles->SafeAddKFile(result, true)) {
			AddDebugLogLineN(logKnownFiles,
				CFormat("Safe adding file to sharedlist: %s") % result->GetFileName());
			sharedfiles->SafeAddKFile(result);

			bytecount += result->GetFileSize();
			// Save once ~30 GB of new hashes would be lost to a crash, but at most once per
			// window: each save rewrites all of known.met on this thread, seconds on a large
			// library. Waiting drops nothing -- the bytes keep counting, and the hashing worker
			// saves when its queue drains.
			constexpr uint64 kFailsafeSaveBytes = 30ULL * 1024 * 1024 * 1024;
			constexpr long kFailsafeSaveWindowMs = 5 * 60 * 1000;
			const wxLongLong now = wxGetUTCTimeMillis();
			if (bytecount >= kFailsafeSaveBytes &&
				now - lastFailsafeSave >= kFailsafeSaveWindowMs) {
				AddDebugLogLineN(
					logKnownFiles, "Failsafe for crash on file hashing creation");
				if (m_app_state != APP_STATE_SHUTTINGDOWN) {
					knownfiles->Save();
					bytecount = 0;
					lastFailsafeSave = now;
				}
			}
		} else {
			AddDebugLogLineN(logKnownFiles,
				CFormat("File not added to sharedlist: %s") % result->GetFileName());
			delete result;
		}
	}
}

void CamuleApp::OnHashingDrained(wxThreadEvent &WXUNUSED(evt))
{
	if (m_app_state == APP_STATE_SHUTTINGDOWN) {
		return;
	}

	// Queued after the batch's last result, so every file it hashed is registered by now. The
	// save itself still runs on the scheduler thread, as it did from OnLastTask. Overwrite, not
	// drop, a duplicate: a request while a save is pending replaces it, and one while a save is
	// running queues another after it, so nothing registered during that write is left out.
	// Save() never checks the abort flag this sets on a running save, so it still completes.
	CThreadScheduler::AddTask(new CKnownFileSaveTask(), CThreadScheduler::Overwrite::Always);

	// Make sure the AICH hashes are up to date. No orphan-prune: a file hashed after this batch
	// may still be waiting to be registered when this runs, and pruning would delete its freshly
	// written hashset. Only the startup sync prunes.
	CThreadScheduler::AddTask(new CAICHSyncTask());
}

void CamuleApp::OnPartFileHashResult(CPartFileHashResultEvent &evt)
{
	if (m_app_state == APP_STATE_SHUTTINGDOWN || !theApp || !theApp->IsRunning()) {
		return;
	}

	// Look up the file by hash. If it was removed from the download queue between enqueue
	// and dispatch (cancelled, completed early) the lookup returns NULL and we drop the
	// event safely.
	CPartFile *file = downloadqueue->GetFileByID(evt.FileHash());
	if (!file) {
		AddDebugLogLineN(logPartFile,
			CFormat("Hash result for part %u: file no longer in download queue, dropping") %
				evt.PartNumber());
		return;
	}

	file->OnAsyncHashComplete(evt.PartNumber(), evt.Ok(), evt.FromAICHRecoveryDataAvailable());
}

void CamuleApp::OnFinishedAICHHashing(CHashingEvent &evt)
{
	wxCHECK_RET(evt.GetResult(), "No result of AICH-hashing");

	CKnownFile *owner = const_cast<CKnownFile *>(evt.GetOwner());
	CScopedPtr<CKnownFile> result(evt.GetResult());

	// Validate the owner is still alive -- AICH hashing of a multi-GB file can run for many
	// seconds, during which the CKnownFile may have been TTL-evicted from PruneDuplicates
	// or destroyed via CPartFile::Delete. Without this check the swap below would deref
	// freed memory. Same defensive pattern as OnFinishedHashing above.
	if (!owner || (!knownfiles->IsKnownFile(owner) && !downloadqueue->IsPartFile(owner))) {
		AddDebugLogLineN(logKnownFiles,
			"OnFinishedAICHHashing: owner CKnownFile was destroyed "
			"while AICH hashing was in flight; dropping result");
		return;
	}

	if (result->GetAICHHashset()->GetStatus() == AICH_HASHSETCOMPLETE) {
		CAICHHashSet *oldSet = owner->GetAICHHashset();
		CAICHHashSet *newSet = result->GetAICHHashset();

		{
			// `result` deletes oldSet on return, while a save may still be reading it.
			wxMutexLocker lock(knownfiles->GetRecordLock());
			owner->SetAICHHashset(newSet);
			newSet->SetOwner(owner);

			result->SetAICHHashset(oldSet);
			oldSet->SetOwner(result.get());
		}

		// EC exports GetAICHMasterHash(); the swap above just made
		// `owner`'s exported value change.
		owner->MarkECChanged();
	}
}

void CamuleApp::OnMediaProbeFinished(CMediaProbeEvent &evt)
{
	// The task ran off-main; the file may have been unshared while we were probing.
	// Re-resolve the hash instead of holding a CKnownFile* across the boundary.
	CKnownFile *file = theApp->knownfiles->FindKnownFileByID(evt.GetHash());
	// The shared list can hold a DIFFERENT object for the same hash than the known-file map
	// does -- that is what happens when the same content is shared at more than one path,
	// which on a media library is common. The probe is scheduled off the shared-list entry
	// and its gate reads that entry, but the result was only ever applied to the known-file
	// map's, so the shared entry stayed bare, still looked unprobed, and was re-queued on
	// every reload and restart -- succeeding every time, which is why it showed up as a
	// repeating probe with no failures. Both objects are updated now; usually they ARE the
	// same object and the second update is skipped.
	CKnownFile *sharedFile =
		theApp->sharedfiles ? theApp->sharedfiles->GetFileByID(evt.GetHash()) : nullptr;
	if (sharedFile == file) {
		sharedFile = nullptr;
	}
	if (!file && sharedFile) {
		file = sharedFile;
		sharedFile = nullptr;
	}
	if (!file) {
		// The probe ran and its result is being thrown away. That is expected when the file
		// was unshared mid-probe, but it is also the shape a silently dropped result would
		// have -- and a dropped result means the file keeps no metadata and no marker, so it
		// is re-probed on every reload forever.
		AddLogLineN(CFormat(_("Media metadata: probed file is no longer known, result discarded "
				      "(%s)")) %
			    evt.GetHash().Encode());
		return;
	}

	// A probe that produced nothing still has to leave a trace, or the gate that skips
	// already-probed files cannot tell it from a file never tried and re-queues it on every
	// reload and restart. The existing media tags are left alone: a probe that failed has
	// established nothing about the file.
	if (!evt.Succeeded()) {
		// Only a verdict about the file is recorded. A missing or broken helper, a timeout,
		// or a file that vanished between queue and probe says nothing about the file itself,
		// and marking on those would brand every media file in the library.
		if (evt.MarkUnprobeable()) {
			wxMutexLocker lock(knownfiles->GetRecordLock());
			file->AddTagUnique(CTagInt32(FT_MEDIA_PROBE_FAILED, 2));
			if (sharedFile) {
				sharedFile->AddTagUnique(CTagInt32(FT_MEDIA_PROBE_FAILED, 2));
			}
			m_knownMetDirtiedMs = theStats::GetUptimeMillis();
		}
		return;
	}

	// A successful probe is AUTHORITATIVE for every media field: what it found is attached,
	// and what it did NOT find is removed. The alternative to a value the probe could not
	// determine is not "no tag" -- it is whatever was there before, which for a completed
	// download is the unverified preview inherited from the search result. Leaving that in
	// place made aMule republish a peer's numbers to ed2k and Kad as its own, which is
	// exactly what the completion re-probe exists to prevent.
	//
	// This runs only when Probe() returned true; a failed probe never reaches here, so an
	// unreadable file keeps its preview rather than being wiped.
	//
	// KNOWN LIMITATION: this corrects a file only when a probe actually runs for it, and
	// the two callers are the initial share-add and the completion re-probe. Anything
	// already carrying media tags is skipped by the scheduler's gate, so no later start
	// re-probes it. Two populations are therefore left uncorrected, and neither is only
	// about inherited previews:
	//
	//  - a download that COMPLETED BEFORE this change keeps whatever its search result
	//    advertised;
	//  - a file probed by an earlier build keeps what THAT probe stored -- including a
	//    cover-art codec, since such a file also carries a real length and so looks probed
	//    to every version of the gate.
	//
	// There is deliberately no migration for either: correcting them needs an explicit
	// user-triggered re-extraction, which is what issue #1079 is for.
	const MediaMetadata &info = evt.GetInfo();
	const auto setOrClearInt = [&](uint8 id, uint32 value) {
		for (CKnownFile *target : { file, sharedFile }) {
			if (!target) {
				continue;
			}
			if (value) {
				target->AddTagUnique(CTagInt32(id, value));
			} else {
				target->RemoveTag(id);
			}
		}
	};
	const auto setOrClearStr = [&](uint8 id, const wxString &value) {
		for (CKnownFile *target : { file, sharedFile }) {
			if (!target) {
				continue;
			}
			if (!value.IsEmpty()) {
				target->AddTagUnique(CTagString(id, value));
			} else {
				target->RemoveTag(id);
			}
		}
	};
	{
		wxMutexLocker lock(knownfiles->GetRecordLock());
		setOrClearInt(FT_MEDIA_LENGTH, info.length_seconds);
		setOrClearInt(FT_MEDIA_BITRATE, info.bitrate_kbps);
		setOrClearStr(FT_MEDIA_CODEC, info.codec);
		setOrClearStr(FT_MEDIA_ARTIST, info.artist);
		setOrClearStr(FT_MEDIA_ALBUM, info.album);
		setOrClearStr(FT_MEDIA_TITLE, info.title);
		// This probe worked, so any earlier failure is stale -- clear it, or a
		// file that has since been fixed would keep a marker saying otherwise.
		file->RemoveTag(FT_MEDIA_PROBE_FAILED);
		if (sharedFile) {
			sharedFile->RemoveTag(FT_MEDIA_PROBE_FAILED);
		}
	}
	// Traced under logMediaProbe -- the "metadata actually landed"
	// confirmation, logged once per file when tags are attached.
	AddDebugLogLineN(logMediaProbe,
		CFormat(wxT("Media metadata: %s -> length=%us bitrate=%ukbps codec=%s artist=%s album=%s "
			    "title=%s")) %
			file->GetFileName() % info.length_seconds % info.bitrate_kbps % info.codec %
			info.artist % info.album % info.title);
	// EC exports the tag list; the remote GUI + web UI need to see
	// the new values on next refresher tick.
	file->MarkECChanged();
	// The shared-list object is the one EC serves: CFileEncoderMap builds its encoders from
	// CopyFileList(shares) keyed by ECID, so leaving it unmarked means
	// Get_EC_Response_GetUpdate takes its unchanged shortcut and every remote client keeps
	// showing the file bare.
	if (sharedFile) {
		sharedFile->MarkECChanged();
	}
	// Coalesce the known.met save instead of rewriting the whole file per probe.
	// CKnownFileList::Save rewrites every known file, so a per-probe save is O(files) each
	// time -- O(N^2) when the whole library is probed at startup, which pegged a core and
	// could re-enter Save mid-write. Bump the last-change stamp on every probe; OnCoreTimer
	// flushes a single Save once probing has been idle for 30 s. The 30-min periodic save
	// is the backstop.
	m_knownMetDirtiedMs = theStats::GetUptimeMillis();
}

void CamuleApp::OnVerifyLocalDataFinished(CVerifyLocalDataEvent &evt)
{
	// Recorded only on the record that is still the file that was read. Unlike media tags it is
	// not copied to other records of the hash: the same content can be intact at one path and
	// damaged at another.
	const CMD4Hash &hash = evt.GetHash();
	auto isCheckedCopy = [&evt, &hash](const CKnownFile *f) {
		return f && !f->IsPartFile() && f->GetFileHash() == hash &&
		       f->GetFilePath().JoinPaths(f->GetFileName()) == evt.GetFullPath() &&
		       (uint32)f->GetLastChangeDatetime() == evt.GetFileDate() &&
		       f->GetFileSize() == evt.GetFileSize();
	};
	CKnownFile *checked = sharedfiles ? sharedfiles->GetFileByID(hash) : nullptr;
	if (!isCheckedCopy(checked)) {
		checked = knownfiles->FindKnownFileByID(hash);
		if (!isCheckedCopy(checked)) {
			AddDebugLogLineN(logVerifyLocalData,
				CFormat("Verified file changed or is no longer known, result discarded: %s") %
					evt.GetFullPath());
			return;
		}
	}
	const CVerifyLocalDataResult previous = checked->GetVerifyResult();
	{
		wxMutexLocker lock(knownfiles->GetRecordLock());
		checked->SetVerifyResult(evt.GetResult());
	}
	const CVerifyLocalDataResult &result = evt.GetResult();
	const bool damageChanged = result.EncodedMD4() != previous.EncodedMD4() ||
				   result.EncodedAICH() != previous.EncodedAICH();
	// Blocks already queued for current downloaders may come from parts now known corrupt;
	// ending those sessions drops them and sends the peers the new part status.
	if (damageChanged && result.IsCorrupt()) {
		checked->EndCorruptUploadSessions();
	}
	// The server offer marks the file complete or not (CreateOfferedFilePacket).
	if (sharedfiles && result.IsCorrupt() != previous.IsCorrupt()) {
		sharedfiles->RepublishFile(checked);
	}
	// Or the EC update skips the file as unchanged, and amulegui never sees the result.
	checked->MarkECChanged();
	// Redraw the row: the task's last progress update has already gone out before this.
	Notify_SharedFilesUpdateItem(checked);
	m_knownMetDirtiedMs = theStats::GetUptimeMillis();

	// Name other copies in the shared folders. Names only: known.met stores no directory.
	if (evt.GetResult().IsCorrupt()) {
		std::set<wxString> reported;
		for (const CKnownFileList::OtherCopy &copy : knownfiles->FindOtherCopies(hash, checked)) {
			if (copy.fullPath.IsOk() && copy.fullPath == evt.GetFullPath()) {
				continue;
			}
			const bool onDisk = copy.fullPath.IsOk() &&
					    CPath::GetModificationTime(copy.fullPath) == copy.date &&
					    copy.fullPath.GetFileSize() == (sint64)copy.size;
			if (!onDisk && !copy.seenByScan) {
				continue;
			}
			if (!reported.insert(copy.fileName.GetRaw()).second) {
				continue;
			}
			AddLogLineN(
				CFormat(_("Verify Local Data: another file named '%s' in your shared "
					  "folders has the same content as '%s' and may be an intact copy "
					  "of it.")) %
				copy.fileName % evt.GetFullPath());
		}
	}
}

void CamuleApp::OnFinishedCompletion(CCompletionEvent &evt)
{
	CPartFile *completed = const_cast<CPartFile *>(evt.GetOwner());
	wxCHECK_RET(completed, "Completion event sent for unspecified file");
	// wxASSERT_MSG is a no-op in Release; the deref below would UAF silently if the
	// partfile was cancelled while the completion worker was running. Convert to a real
	// validate-before-deref.
	if (!downloadqueue->IsPartFile(completed)) {
		AddDebugLogLineN(logPartFile,
			"OnFinishedCompletion: completed CPartFile was destroyed "
			"while completion was in flight; dropping event");
		return;
	}

	completed->CompleteFileEnded(evt.ErrorOccurred(), evt.GetFullPath());
	if (evt.ErrorOccurred()) {
		CUserEvents::ProcessEvent(CUserEvents::ErrorOnCompletion, completed);
		return;
	}

	// Check if we should execute an script/app/whatever.
	CUserEvents::ProcessEvent(CUserEvents::DownloadCompleted, completed);
}

void CamuleApp::OnFinishedAllocation(CAllocFinishedEvent &evt)
{
	CPartFile *file = evt.GetFile();
	wxCHECK_RET(file, "Allocation finished event sent for unspecified file");
	// Preallocation can take 10+ seconds on slow disks. If the user cancels the download
	// mid-preallocation, the CPartFile is freed before this completion event reaches the
	// main thread -- and wxASSERT would be a no-op in Release.
	if (!downloadqueue->IsPartFile(file)) {
		AddDebugLogLineN(logPartFile,
			"OnFinishedAllocation: partfile was destroyed while "
			"preallocation was in flight; dropping event");
		return;
	}

	file->SetStatus(PS_EMPTY);

	if (evt.Succeeded()) {
		if (evt.IsPaused()) {
			file->StopFile();
		} else {
			file->ResumeFile();
		}
	} else {
		AddLogLineN(CFormat(_("Disk space preallocation for file '%s' failed: %s")) %
			    file->GetFileName() % wxString(UTF82unicode(std::strerror(evt.GetResult()))));
		file->StopFile();
	}

	file->AllocationFinished();
};

void CamuleApp::OnNotifyEvent(CMuleGUIEvent &evt)
{
#ifdef AMULE_DAEMON
	evt.Notify();
#else
	// IsAlways() covers the socket-layer notifications, which have to run whether or not
	// there is a window. The monolithic app builds its dialog before networking starts, so
	// this is far less exposed than amulegui, but the window is gone again during shutdown
	// while sockets are still closing.
	if (evt.IsAlways() || theApp->amuledlg) {
		evt.Notify();
	}
#endif
}

void CamuleApp::ReportShutdownStatus(const wxString &status)
{
	AddDebugLogLineN(logGeneral, status);
#ifndef AMULE_DAEMON
	theApp->UpdateShutdownStatus(status);
#endif
}

void CamuleApp::ShutDown()
{
	// Stop the inhibitor worker before logger and application teardown.
	PlatformSpecific::ShutdownSleepInhibition();

	// Log
	AddDebugLogLineN(logGeneral, "CamuleApp::ShutDown() has started.");

	// Signal the hashing thread to terminate
	m_app_state = APP_STATE_SHUTTINGDOWN;

	// Native timers overriding Notify() bypass the splash event filter on GTK.
	// Stop EC continuations before the first restricted repaint can dispatch them.
	ECServerHandler->CancelNotificationDrains();

	ReportShutdownStatus(_("Stopping network services..."));

#ifdef ENABLE_IPV6
	for (SIPv6PinholeState *pinhole : { &m_tcpPinhole, &m_udpPinhole }) {
		if (pinhole->pcp) {
			pinhole->pcp->Stop();
			delete pinhole->pcp;
			pinhole->pcp = nullptr;
		}
	}
#endif
	// Stop ASIO thread
	m_AsioService->Stop();

	StopKad();

	ReportShutdownStatus(_("Saving source seeds..."));

	// Kry - Save the sources seeds on app exit
	if (thePrefs::GetSrcSeedsOn()) {
		downloadqueue->SaveSourceSeeds();
	}

	OnlineSig(true); // Added By Bouc7

	ReportShutdownStatus(_("Stopping background downloads and workers..."));

	// Exit HTTP downloads
	CHTTPDownloadThread::StopAll();

	// Exit thread scheduler and upload thread
	CThreadScheduler::Terminate();

	AddDebugLogLineN(logGeneral, "Terminate upload thread.");
	uploadBandwidthThrottler->EndThread();

	ReportShutdownStatus(_("Closing connections..."));

	// Close sockets to avoid new clients coming in
	if (listensocket) {
		listensocket->Close();
		listensocket->KillAllSockets();
	}

	if (serverconnect) {
		serverconnect->Disconnect();
	}

	ECServerHandler->KillAllSockets();

#ifdef ENABLE_UPNP
	if (thePrefs::GetUPnPEnabled()) {
		if (m_upnp) {
			m_upnp->DeletePortMappings(m_upnpMappings);
		}
	}
#endif

	ReportShutdownStatus(_("Saving known files and statistics..."));

	// saving data & stuff
	if (knownfiles) {
		knownfiles->Save();
	}

	theStats::Save();

	CPath configFileName = CPath(thePrefs::GetConfigDir() + m_configFile);
	CPath::BackupFile(configFileName, ".bak");

	if (clientlist) {
		clientlist->DeleteAll();
	}

	// Log
	AddDebugLogLineN(logGeneral, "CamuleApp::ShutDown() has ended.");
}

bool CamuleApp::AddServer(CServer *srv, bool fromUser)
{
	if (serverlist->AddServer(srv, fromUser)) {
		Notify_ServerAdd(srv);
		return true;
	}
	return false;
}

uint32 CamuleApp::GetPublicIP(bool ignorelocal) const
{
	if (m_dwPublicIP == 0) {
		if (Kademlia::CKademlia::IsConnected() && Kademlia::CKademlia::GetIPAddress()) {
			return wxUINT32_SWAP_ALWAYS(Kademlia::CKademlia::GetIPAddress());
		} else {
			return ignorelocal ? 0 : m_localip;
		}
	}

	return m_dwPublicIP;
}

void CamuleApp::SetPublicIP(const uint32 dwIP)
{
	// Whatever set or cleared our IP outranks votes cast before it.
	PublicIPAnswerVotes().Reset();

	if (dwIP != 0 && dwIP != m_dwPublicIP && serverlist != NULL) {
		m_dwPublicIP = dwIP;
		serverlist->CheckForExpiredUDPKeys();
	} else {
		m_dwPublicIP = dwIP;
	}
}

wxString CamuleApp::GetLog(bool reset)
{
	wxFile logfile;
	const wxString logfileName = m_logFile;
	logfile.Open(logfileName);
	if (!logfile.IsOpened()) {
		return _("ERROR: can't open logfile");
	}
	int len = logfile.Length();
	if (len == 0) {
		return _("WARNING: logfile is empty. Something is wrong.");
	}
	char *tmp_buffer = new char[len + sizeof(wxChar)];
	logfile.Read(tmp_buffer, len);
	memset(tmp_buffer + len, 0, sizeof(wxChar));

	// try to guess file format
	wxString str;
	if (tmp_buffer[0] && tmp_buffer[1]) {
		str = wxString::FromUTF8(tmp_buffer);
	} else {
		str = wxString(tmp_buffer);
	}
	delete[] tmp_buffer;
	str = LogFileToEC(str);
	if (reset) {
		theLogger.CloseLogfile();
		if (theLogger.OpenLogfile(logfileName)) {
			AddLogLineN(_("Log has been reset"));
		}
		ECServerHandler->ResetAllLogs();
	}
	return str;
}

wxString CamuleApp::GetServerLog(bool reset)
{
	wxString ret = server_msg;
	if (reset) {
		server_msg.Clear();
	}
	return ret;
}

wxString CamuleApp::GetDebugLog(bool reset)
{
	return GetLog(reset);
}

void CamuleApp::AddServerMessageLine(wxString &msg)
{
	server_msg += msg + "\n";
	AddLogLineN(CFormat(_("ServerMessage: %s")) % msg);
}

void CamuleApp::OnFinishedHTTPDownload(CMuleInternalEvent &event)
{
	switch (event.GetInt()) {
	case HTTP_IPFilter:
		ipfilter->DownloadFinished(event.GetExtraInt64());
		break;
	case HTTP_ServerMet:
		if (serverlist->DownloadFinished(event.GetExtraInt64()) && !serverconnect->IsConnected() &&
			!serverconnect->IsConnecting()) {
			// Connect once after the entire update, preserving an existing connection attempt.
			serverconnect->ConnectToAnyServer();
		}
		break;
	case HTTP_ServerMetAuto:
		serverlist->AutoDownloadFinished(event.GetExtraInt64());
		break;
#ifdef ENABLE_VERSION_CHECK
	case HTTP_VersionCheck:
		CheckNewVersion(event.GetExtraInt64());
		break;
#endif
	case HTTP_NodesDat:
		if (event.GetExtraInt64() == HTTP_Success) {

			const CPath file(thePrefs::GetConfigDir() + "nodes.dat");
			// Stop first: Kad saves its nodes on shutdown, which would overwrite the new file.
			if (Kademlia::CKademlia::IsRunning()) {
				Kademlia::CKademlia::Stop();
			}

			// On failure the old nodes.dat is intact, so Kad starts from it.
			wxString detail;
			if (!CPath::ReplaceEntry(file.AppendExt(".download"), file, &detail)) {
				AddLogErrorC(CFormat(_("Failed to replace nodes.dat: %s")) % detail);
			}

			Kademlia::CKademlia::Start();
			theApp->ShowConnectionState();
			// cppcheck-suppress duplicateBranch
		} else if (event.GetExtraInt64() == HTTP_Skipped) {
			AddLogLineN(
				CFormat(_("Skipped download of %s, because requested file is not newer.")) %
				"nodes.dat");
		} else {
			AddLogWarningC(_("Failed to download the nodes list."));
		}
		break;
#ifdef ENABLE_IP2COUNTRY
	case HTTP_GeoIP:
		// Core resolver handles the swap-in of the freshly downloaded DB (daemon +
		// monolithic). GetIP2Country() is NULL on amulegui, which has no local resolver --
		// it never starts a GeoIP download.
		if (theApp->GetIP2Country()) {
			theApp->GetIP2Country()->DownloadFinished(event.GetExtraInt64());
		}
#ifndef AMULE_DAEMON
		// Refresh the prefs IP2Country status block if the user is watching it,
		// and redraw the main dialog so refreshed flags show up.
		PrefsUnifiedDlg::RefreshIP2CountryStatusIfOpen();
		if (theApp->amuledlg) {
			theApp->amuledlg->Refresh();
		}
#endif
		break;
#endif
	}
}

#ifdef ENABLE_VERSION_CHECK
bool CamuleApp::StartVersionCheck()
{
	// Throttle against GitHub's unauthenticated rate limit (60 req/hr): skip triggers
	// arriving within the cooldown of the last attempt. The startup call is the first
	// attempt (m_versionCheckLastAttempt == 0) so it always runs.
	const time_t kMinInterval = 60; // seconds
	const time_t now = time(nullptr);
	if (m_versionCheckLastAttempt != 0 && now - m_versionCheckLastAttempt < kMinInterval) {
		return false;
	}
	m_versionCheckLastAttempt = now;

	// The GitHub Releases "latest" endpoint returns JSON describing the most recent
	// non-prerelease, non-draft Release. CheckNewVersion() parses the tag_name on
	// completion. Fire-and-forget through the download thread so no dialog pops up. Reused
	// by OnInit and the EC_OP_VERSION_CHECK trigger.
	CHTTPDownloadThread *version_check =
		new CHTTPDownloadThread("https://api.github.com/repos/amule-org/amule/releases/latest",
			thePrefs::GetConfigDir() + "last_version_check",
			thePrefs::GetConfigDir() + "last_version",
			HTTP_VersionCheck,
			false,
			false);
	version_check->Create();
	version_check->Run();
	return true;
}

void CamuleApp::CheckNewVersion(uint32 result)
{
	if (result == HTTP_Success) {
		wxString filename = thePrefs::GetConfigDir() + "last_version_check";
		wxTextFile file;

		if (!file.Open(filename)) {
			AddLogWarningC(_("Failed to open the downloaded version check file"));
			return;
		} else if (!file.GetLineCount()) {
			AddLogWarningC(_("Corrupted version check file"));
		} else {
			// The downloaded file is the GitHub Releases /latest JSON response. Concatenate
			// all lines so the regex below matches across the pretty-printed payload.
			wxString jsonContent;
			for (size_t i = 0; i < file.GetLineCount(); ++i) {
				jsonContent += file.GetLine(i);
			}

			// Shared parse + compare (OtherFunctions.cpp: CompareLatestReleaseVersion) -- the
			// same logic the GUI check (CVersionCheck) and amuleapi use. Folds the former
			// regex/strip/tokenize block into one call; the ParseError branch covers every
			// "corrupt input" case the inline code returned on (bad regex, empty tag,
			// non-numeric component).
			const CVersionCompareResult vc = CompareLatestReleaseVersion(jsonContent);
			if (vc.state == CVersionCompareResult::ParseError) {
				AddLogWarningC(_("Corrupted version check file"));
				file.Close();
				wxRemoveFile(filename);
				return;
			}

			// Persist the outcome so it can be relayed over EC to amuleapi (the /version
			// "update" object) and read by the UIs. Set on any successful parse (up-to-date or
			// outdated).
			m_versionCheckLatest = vc.latest;
			m_versionCheckOutdated = (vc.state == CVersionCompareResult::Outdated);
			m_versionCheckDone = true;
			m_versionCheckTimestamp = time(nullptr);

			// Drive the monolithic GUI's "new version" popup from the shared engine (no-op on
			// the daemon; amulegui runs its own check). This is why the monolithic no longer
			// needs a separate CVersionCheck.
			Notify_VersionCheckResult(m_versionCheckLatest, m_versionCheckOutdated);

			AddDebugLogLineN(logGeneral,
				wxString("Running: ") + VERSION + ", Version check: " + vc.latest);

			if (vc.state == CVersionCompareResult::Outdated) {
				AddLogWarningC(_("You are using an outdated version of aMule!"));
				// cppcheck-suppress zerodiv
				AddLogLineN(CFormat(_("Your aMule version is %i.%i.%i and the latest version "
						      "is %li.%li.%li")) %
					    VERSION_MJR % VERSION_MIN % VERSION_UPDATE % vc.major % vc.minor %
					    vc.update);
				AddLogLineN(_("The latest version can always be found at "
					      "https://github.com/amule-org/amule/releases/latest"));
#ifdef AMULE_DAEMON
				AddLogWarningCS(
					CFormat(_("WARNING: Your aMuled version is outdated: %i.%i.%i < "
						  "%li.%li.%li")) %
					VERSION_MJR % VERSION_MIN % VERSION_UPDATE % vc.major % vc.minor %
					vc.update);
#endif
			} else {
				AddLogLineN(_("Your copy of aMule is up to date."));
			}
		}

		file.Close();
		wxRemoveFile(filename);
	} else {
		AddLogWarningC(_("Failed to download the version check file"));
	}
}
#endif // ENABLE_VERSION_CHECK

bool CamuleApp::IsConnected() const
{
	return (IsConnectedED2K() || IsConnectedKad());
}

bool CamuleApp::IsConnectedED2K() const
{
	return serverconnect && serverconnect->IsConnected();
}

bool CamuleApp::IsConnectedKad() const
{
	return Kademlia::CKademlia::IsConnected();
}

bool CamuleApp::IsFirewalled() const
{
	if (theApp->IsConnectedED2K() && !theApp->serverconnect->IsLowID()) {
		return false; // we have an eD2K HighID -> not firewalled
	}

	return IsFirewalledKad(); // If kad says ok, it's ok.
}

bool CamuleApp::IsFirewalledKad() const
{
	return !Kademlia::CKademlia::IsConnected() // not connected counts as firewalled
	       || Kademlia::CKademlia::IsFirewalled();
}

bool CamuleApp::IsFirewalledKadUDP() const
{
	// Not connected, or no verified test result yet, counts as firewalled: the core treats it so,
	// and TCP reads the same before two peers confirm it. The GUI, EC and the reask route read it;
	// Kad itself keeps using IsFirewalledUDP().
	return !Kademlia::CKademlia::IsConnected() || !Kademlia::CUDPFirewallTester::IsVerified() ||
	       Kademlia::CUDPFirewallTester::IsFirewalledUDP(true);
}

bool CamuleApp::IsKadRunning() const
{
	return Kademlia::CKademlia::IsRunning();
}

bool CamuleApp::IsKadRunningInLanMode() const
{
	return Kademlia::CKademlia::IsRunningInLANMode();
}

// Kad stats
uint32 CamuleApp::GetKadUsers() const
{
	return Kademlia::CKademlia::GetKademliaUsers();
}

uint32 CamuleApp::GetKadFiles() const
{
	return Kademlia::CKademlia::GetKademliaFiles();
}

uint32 CamuleApp::GetKadIndexedSources() const
{
	return Kademlia::CKademlia::GetIndexed()->m_totalIndexSource;
}

uint32 CamuleApp::GetKadIndexedKeywords() const
{
	return Kademlia::CKademlia::GetIndexed()->m_totalIndexKeyword;
}

uint32 CamuleApp::GetKadIndexedNotes() const
{
	return Kademlia::CKademlia::GetIndexed()->m_totalIndexNotes;
}

uint32 CamuleApp::GetKadIndexedLoad() const
{
	return Kademlia::CKademlia::GetIndexed()->m_totalIndexLoad;
}

bool CamuleApp::IsKadIndexReady() const
{
	return Kademlia::CKademlia::IsRunning() && Kademlia::CKademlia::GetIndexed()->IsReady();
}

// True IP of machine
uint32 CamuleApp::GetKadIPAddress() const
{
	return wxUINT32_SWAP_ALWAYS(Kademlia::CKademlia::GetPrefs()->GetIPAddress());
}

// Buddy status
uint8 CamuleApp::GetBuddyStatus() const
{
	return clientlist->GetBuddyStatus();
}

uint32 CamuleApp::GetBuddyIP() const
{
	return clientlist->GetBuddyIP();
}

uint32 CamuleApp::GetBuddyPort() const
{
	return clientlist->GetBuddyPort();
}

uint32 CamuleApp::GetServedBuddyCount() const
{
	return clientlist->GetServedBuddyCount();
}

uint32 CamuleApp::GetServedBuddyLimit() const
{
	return clientlist->GetServedBuddyLimit();
}

const Kademlia::CUInt128 &CamuleApp::GetKadID() const
{
	return Kademlia::CKademlia::GetKadID();
}

bool CamuleApp::CanDoCallback(uint32 clientServerIP, uint16 clientServerPort)
{
	return CanTakeCallback(OwnConnections(), clientServerIP, clientServerPort);
}

SOwnConnections CamuleApp::OwnConnections()
{
	SOwnConnections own;
	own.kadConnected = Kademlia::CKademlia::IsConnected();
	own.kadFirewalled = Kademlia::CKademlia::IsFirewalled();
	own.serverConnected = IsConnectedED2K();
	if (own.serverConnected) {
		own.serverLowID = serverconnect->IsLowID();
		if (const CServer *server = serverconnect->GetCurrentServer()) {
			own.serverIP = server->GetIP();
			own.serverPort = server->GetPort();
		}
	}
	return own;
}

void CamuleApp::ShowUserCount()
{
	uint32 totaluser = 0, totalfile = 0;

	theApp->serverlist->GetUserFileStatus(totaluser, totalfile);

	wxString buffer;

	static const wxString s_singlenetstatusformat = _("Users: %s | Files: %s");
	static const wxString s_bothnetstatusformat = _("Users: E: %s K: %s | Files: E: %s K: %s");

	if (thePrefs::GetNetworkED2K() && thePrefs::GetNetworkKademlia()) {
		buffer = CFormat(s_bothnetstatusformat) % CastItoIShort(totaluser) %
			 CastItoIShort(Kademlia::CKademlia::GetKademliaUsers()) % CastItoIShort(totalfile) %
			 CastItoIShort(Kademlia::CKademlia::GetKademliaFiles());
	} else if (thePrefs::GetNetworkED2K()) {
		buffer = CFormat(s_singlenetstatusformat) % CastItoIShort(totaluser) %
			 CastItoIShort(totalfile);
	} else if (thePrefs::GetNetworkKademlia()) {
		buffer = CFormat(s_singlenetstatusformat) %
			 CastItoIShort(Kademlia::CKademlia::GetKademliaUsers()) %
			 CastItoIShort(Kademlia::CKademlia::GetKademliaFiles());
	} else {
		buffer = _("No networks selected");
	}

	Notify_ShowUserCount(buffer);
}

void CamuleApp::ShowConnectionState(bool forceUpdate)
{
	static uint8 old_state = (1 << 7); // This flag doesn't exist

	uint8 state = 0;

	if (theApp->serverconnect->IsConnected()) {
		state |= CONNECTED_ED2K;
	}

	if (Kademlia::CKademlia::IsRunning()) {
		if (Kademlia::CKademlia::IsConnected()) {
			if (!Kademlia::CKademlia::IsFirewalled()) {
				state |= CONNECTED_KAD_OK;
			} else {
				state |= CONNECTED_KAD_FIREWALLED;
			}
		} else {
			state |= CONNECTED_KAD_NOT;
		}
	}

	// Wipe the cumulative server-message buffer when the connected ed2k server changes
	// (either disconnected, or switched A -> B). Without this the Server Info tab keeps
	// showing messages from the server we just left. The data clear happens here so
	// amulegui sees the cleared buffer on its next EC_OP_GET_SERVERINFO poll without any
	// extra round trip -- the existing else branch in CServerInfoHandlerRem::HandlePacket
	// resets the local view when fullLog shortens. The on-screen text ctrl in monolithic
	// builds is cleared from CamuleDlg::ShowConnectionState's matching detection.
	static CServer *s_lastConnectedServer = NULL;
	CServer *nowConnectedServer =
		(state & CONNECTED_ED2K) ? theApp->serverconnect->GetCurrentServer() : NULL;
	if (s_lastConnectedServer != NULL &&
		(!(state & CONNECTED_ED2K) ||
			(nowConnectedServer && nowConnectedServer != s_lastConnectedServer))) {
		server_msg.Clear();
	}
	if (nowConnectedServer) {
		s_lastConnectedServer = nowConnectedServer;
	} else if (!(state & CONNECTED_ED2K)) {
		// Truly disconnected -- drop the cached pointer so a reconnect
		// to the same server doesn't spuriously clear next time.
		s_lastConnectedServer = NULL;
	}

	if (old_state != state) {
		// Get the changed value
		int changed_flags = old_state ^ state;

		if (changed_flags & CONNECTED_ED2K) {
			// ED2K status changed
			wxString connected_server;
			CServer *ed2k_server = theApp->serverconnect->GetCurrentServer();
			if (ed2k_server) {
				connected_server = ed2k_server->GetListName();
			}
			if (state & CONNECTED_ED2K) {
				// We connected to some server
				const wxString id =
					theApp->serverconnect->IsLowID() ? _("with LowID") : _("with HighID");

				AddLogLineC(CFormat(_("Connected to %s %s")) % connected_server % id);
				m_ed2kConnectedSince = wxDateTime::Now();
			} else {
				if (theApp->serverconnect->IsConnecting()) {
					// No current server while connecting; name the one being tried, if
					// there is only one.
					const CServer *connecting =
						theApp->serverconnect->GetConnectingServer();
					if (connecting) {
						AddLogLineC(CFormat(_("Connecting to %s")) %
							    connecting->GetListName());
					} else {
						AddLogLineC(_("Connecting..."));
					}
				} else {
					AddLogLineC(_("Disconnected from eD2k"));
				}
				m_ed2kConnectedSince = wxDateTime();
			}
		}

		// Kad's three flags together mean "running"; CONNECTED_KAD_NOT alone means "running, but no
		// contact yet". Keying these two messages on that single flag mislabelled both its edges:
		// finishing the bootstrap clears it and printed "Kad stopped.", losing contact sets it and
		// printed "Kad started." (amule-org/amule#1369). This pair is about whether Kad is running,
		// so test that; the block below reports the connected edge on its own.
		const uint8 kad_running_flags =
			CONNECTED_KAD_NOT | CONNECTED_KAD_OK | CONNECTED_KAD_FIREWALLED;
		const bool kad_was_running = (old_state & kad_running_flags) != 0;
		const bool kad_is_running = (state & kad_running_flags) != 0;
		if (kad_was_running != kad_is_running) {
			AddLogLineC(kad_is_running ? _("Kad started.") : _("Kad stopped."));
		}

		if (changed_flags & (CONNECTED_KAD_OK | CONNECTED_KAD_FIREWALLED)) {
			if (state & (CONNECTED_KAD_OK | CONNECTED_KAD_FIREWALLED)) {
				// cppcheck-suppress duplicateBranch
				if (state & CONNECTED_KAD_OK) {
					AddLogLineC(_("Connected to Kad (ok)"));
				} else {
					AddLogLineC(_("Connected to Kad (firewalled)"));
				}
				// Between ok and firewalled Kad stays connected: keep the time it connected.
				if (!(old_state & (CONNECTED_KAD_OK | CONNECTED_KAD_FIREWALLED))) {
					m_kadConnectedSince = wxDateTime::Now();
				}
			} else {
				AddLogLineC(_("Disconnected from Kad"));
				m_kadConnectedSince = wxDateTime();
			}
		}

		old_state = state;

		theApp->downloadqueue->OnConnectionState(IsConnected());
	}

	ShowUserCount();
	Notify_ShowConnState(forceUpdate);
}

void CamuleApp::OnUnhandledException()
{
	// Call the generic exception-handler.
	fprintf(stderr, "\taMule Version: %s\n", (const char *)unicode2char(GetFullMuleVersion()));
	::OnUnhandledException();
}

void CamuleApp::StartKad()
{
	if (!Kademlia::CKademlia::IsRunning() && thePrefs::GetNetworkKademlia()) {
		// Kad makes no sense without the Client-UDP socket.
		if (!thePrefs::IsUDPDisabled()) {
			if (ipfilter->IsReady()) {
				Kademlia::CKademlia::Start();
			} else {
				ipfilter->StartKADWhenReady();
			}
		} else {
			AddLogWarningC(_("Kad network cannot be used if UDP port is disabled on preferences, "
					 "not starting."));
		}
	} else if (!thePrefs::GetNetworkKademlia()) {
		AddLogLineC(_("Kad network disabled on preferences, not connecting."));
	}
}

void CamuleApp::StopKad()
{
	// Stop Kad if it's running
	if (Kademlia::CKademlia::IsRunning()) {
		Kademlia::CKademlia::Stop();
		// Refresh the status-bar Kad indicator immediately; the symmetric BootstrapKad()
		// path already does this after Start(). Without it the "Disconnect Kad" button in
		// KadDlg leaves a stale "Connected to Kad" indicator until the next periodic refresh
		// in the main timer.
		ShowConnectionState();
	}
}

bool CamuleApp::UPnPDiscoveryPending() const
{
#ifdef ENABLE_UPNP
	return m_upnp && m_upnp->DiscoveryPending();
#else
	return false;
#endif
}

void CamuleApp::BootstrapKad(uint32 ip, uint16 port)
{
	if (!Kademlia::CKademlia::IsRunning()) {
		Kademlia::CKademlia::Start();
		theApp->ShowConnectionState();
	}

	Kademlia::CKademlia::Bootstrap(ip, port);
}

void CamuleApp::UpdateNotesDat(const wxString &url, bool showDialog)
{
	wxString strTempFilename(thePrefs::GetConfigDir() + "nodes.dat.download");

	CHTTPDownloadThread *downloader = new CHTTPDownloadThread(url,
		strTempFilename,
		thePrefs::GetConfigDir() + "nodes.dat",
		HTTP_NodesDat,
		showDialog,
		false);
	downloader->Create();
	downloader->Run();
}

void CamuleApp::DisconnectED2K()
{
	// Stop ED2K if it's running
	if (IsConnectedED2K()) {
		serverconnect->Disconnect();
	}
}

void CamuleApp::ApplyNetworkChange(bool ed2kWasEnabled, bool kadWasEnabled)
{
	const bool ed2kEnabled = thePrefs::GetNetworkED2K();
	const bool kadEnabled = thePrefs::GetNetworkKademlia();
	if (ed2kWasEnabled && !ed2kEnabled) {
		serverconnect->StopConnectionTry();
		DisconnectED2K();
	} else if (!ed2kWasEnabled && ed2kEnabled) {
		amuleIPV4Address address = GetServerUDPAddress();
		serverconnect->InitServerUDPSocket(address);
		// A core started with ED2K disabled has not loaded either server list yet.
		if (!serverlist->IsInitialized()) {
			serverlist->Init();
			if (thePrefs::AutoServerlist()) {
				serverlist->StartAutoUpdate();
			}
		}
	}
	if (kadWasEnabled && !kadEnabled) {
		StopKad();
	}
	if (ed2kWasEnabled != ed2kEnabled || kadWasEnabled != kadEnabled) {
		Notify_NetworkRearrange();
	}
}

bool CamuleApp::CryptoAvailable() const
{
	return clientcredits && clientcredits->CryptoAvailable();
}

uint32 CamuleApp::GetED2KID() const
{
	return serverconnect ? serverconnect->GetClientID() : 0;
}

uint32 CamuleApp::GetID() const
{
	uint32 ID;

	if (Kademlia::CKademlia::IsConnected() && !Kademlia::CKademlia::IsFirewalled()) {
		// We trust Kad above ED2K
		ID = ENDIAN_NTOHL(Kademlia::CKademlia::GetIPAddress());
	} else if (theApp->serverconnect->IsConnected()) {
		ID = theApp->serverconnect->GetClientID();
	} else if (Kademlia::CKademlia::IsConnected() && Kademlia::CKademlia::IsFirewalled()) {
		// A firewalled Kad client gets a "1"
		ID = 1;
	} else {
		ID = 0;
	}

	return ID;
}

wxDEFINE_EVENT(wxEVT_CORE_FINISHED_HTTP_DOWNLOAD, wxEvent);
wxDEFINE_EVENT(wxEVT_CORE_SOURCE_DNS_DONE, wxEvent);
wxDEFINE_EVENT(wxEVT_CORE_UDP_DNS_DONE, wxEvent);
wxDEFINE_EVENT(wxEVT_CORE_SERVER_DNS_DONE, wxEvent); // File_checked_for_headers

const ECSRP::Verifier &CamuleApp::GetEcTokenVerifier()
{
	if (!m_ecDummyTokenVerifier.Valid()) {
		auto random = ECCrypt::RandomBytes(16);
		m_ecDummyTokenVerifier = ECSRP::Verifier::Create(ECSRP::Hex(random));
		ECCrypt::SecureWipe(random);
	}
	if (!m_ecTokenVerifier.Valid())
		m_ecTokenVerifier = m_ecDummyTokenVerifier;
	return m_ecTokenVerifier;
}
