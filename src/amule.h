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

#ifndef AMULE_H
#define AMULE_H

#include "libs/ec/cpp/ECSRP.h"
// AMULE_DAEMON and wxUSE_GUI give CamuleApp a different base class in each binary. A shared
// library unit would see another layout than the binary it links into.
#ifdef AMULE_LIBRARY_UNIT
#error "amule.h depends on per-binary defines; compile this unit in the amule/amuled targets"
#endif

#include <wx/app.h>      // Needed for wxApp
#include <wx/datetime.h> // Needed for wxDateTime (ED2K/Kad "Connected since")
#include <wx/intl.h>     // Needed for wxLocale
#include <wx/timer.h>    // Needed for wxTimer (startup splash poll)

#include "AmuleApiRestart.h"
#include "IPv6PinholePolicy.h" // Needed for PinholeProtocol
#include "MainLoopWakeGate.h"

#include "Types.h"    // Needed for int32, uint16 and uint64
#include <functional> // Needed for std::function (DeferShutDownToOuterLoop)
#include <map>
#include <optional>
#ifndef __WINDOWS__
#include <signal.h>
#endif // __WINDOWS__

#include "config.h" // Needed for ENABLE_UPNP

// GeoIP country DISPLAY + remote-config capability, as opposed to the resolver. True for a
// resolver-owning build (ENABLE_IP2COUNTRY, needs libmaxminddb) or any remote GUI (amulegui, which
// receives country codes over EC and links no library). Gate flag rendering, the country columns
// and the IP2Country prefs page on GEOIP_GUI; keep ENABLE_IP2COUNTRY for the resolver itself.
#if defined(ENABLE_IP2COUNTRY) || defined(CLIENT_GUI)
#define GEOIP_GUI 1
#endif

class CTerminationProcessAmuleApi;
class wxWindow;
class CAbstractFile;
class CKnownFile;
class CSplashScreen;
class ExternalConn;
class CamuleDlg;
class CIP2Country;
class CCountryFlags;
class CPreferences;
class CDownloadQueue;
class CUploadQueue;
class CPartFileWriteThread;
class CPartMetWriter;
class CPartFileHashThread;
class CMediaProbeThread;
class CFreeSpaceThread;
class CPartFileHashResultEvent;
class CServerConnect;
struct SOwnConnections;
class CSharedFileList;
class CServer;
class CFriend;
class CMD4Hash;
class CServerList;
class CListenSocket;
class CClientList;
class CKnownFileList;
class CHashListFile;
class CSearchList;
class CBrowseManager;
class CClientCreditsList;
class CFriendList;
class CChatSessionStore;
class CClientUDPSocket;
class CIPFilter;
class UploadBandwidthThrottler;
class CUploadDiskIOThread;
class CAsioService;
#ifdef ENABLE_IPV6
namespace pcp
{
class PCPManager;
}
#endif
#ifdef ENABLE_UPNP
class CUPnPControlPoint;
class CUPnPPortMapping;
#endif
class CStatistics;
class wxCommandEvent;
class wxCloseEvent;
class wxIdleEvent;
class wxFFileOutputStream;
class CTimer;
class CTimerEvent;
class InstanceLock;
class CHashingEvent;
class CMediaProbeEvent;
class CVerifyLocalDataEvent;
class CMuleInternalEvent;
class CCompletionEvent;
class CAllocFinishedEvent;
class wxExecuteData;
class CLoggingEvent;

namespace MuleNotify
{
class CMuleGUIEvent;
}

using MuleNotify::CMuleGUIEvent;

namespace Kademlia
{
class CUInt128;
}

#ifdef AMULE_DAEMON
#define AMULE_APP_BASE wxAppConsole
#define CORE_TIMER_PERIOD 300
#else
#define AMULE_APP_BASE wxApp
#define CORE_TIMER_PERIOD 100
#endif

// How long the amuleapi EC token file may sit on disk before the core removes it, read or not: long
// enough for a slow exec on a loaded machine, short enough not to leave a secret at rest.
#define EC_TOKEN_FILE_TTL_MS 10000

#define CONNECTED_ED2K (1 << 0)
#define CONNECTED_KAD_NOT (1 << 1)
#define CONNECTED_KAD_OK (1 << 2)
#define CONNECTED_KAD_FIREWALLED (1 << 3)

void OnShutdownSignal(int /* sig */);

// Base class common to amule, aamuled and amulegui
class CamuleAppCommon
{
private:
	// Detects a previous running instance. InstanceLock replaces wxSingleInstanceChecker on
	// POSIX so the check survives PID-namespace boundaries (Flatpak).
	InstanceLock *m_singleInstance;

	bool CheckPassedLink(const wxString &in, wxString &out, int cat);

public:
	// Outcome of trying to read a path as a collection.
	enum CollectionExpansion
	{
		// The path isn't a collection; a command-line caller treats it
		// as a link instead.
		kNotACollection,
		// The path named a collection and its links were emitted.
		kCollectionExpanded,
		// The path named a collection we could not read. Already logged, and not retried as
		// a link -- that would emit a second, misleading "invalid eD2k link" error.
		kCollectionFailed
	};

	/**
	 * Expands a .emulecollection into its eD2k links.
	 *
	 * Reads the file from this host's filesystem, so a caller holding a remote core's path must
	 * resolve it first (FileLaunch::ResolvePath). Accepts a plain path or a file:// URL, since
	 * file managers pass either. Each link goes through CheckPassedLink(), so the caller gets
	 * the same canonicalisation and category suffix as a link typed on the command line.
	 * Missing, malformed and empty collections are reported here; the caller only has to stop.
	 */
	CollectionExpansion ExpandPassedCollection(const wxString &in, wxArrayString &out, int cat);

	/**
	 * Queues every collection among @a fileNames into the ED2KLinks file.
	 *
	 * The macOS "open document" path: the OS hands us the files the user double-clicked or
	 * dropped on the Dock icon, which is why anything that is not a collection is skipped
	 * without complaint. Goes through the ED2KLinks file rather than downloadqueue, which on
	 * amulegui does not exist until the EC connection is up.
	 */
	void OpenCollectionFiles(const wxArrayString &fileNames);

	// Exit status of a one-shot run (--configure-*, --set-ec-pass-stdin): 0 or 1, and -1 when
	// none ran. Static because amuled's main() reads it after wxEntry() has destroyed the app.
	static int ConfigureExitCode();

	// The POSIX daemon launcher waits for a log-open result from its child. Other
	// binaries and Windows leave the descriptor unset, so reporting is a no-op.
	static void SetDaemonStartupFd(int fd);
	static void ReportDaemonStartup(bool success, const char *error = nullptr);

protected:
	// Ends a one-shot run with exit status 0 or 1; the caller then fails OnInit().
	static void SetConfigureResult(bool ok);

	wxString FullMuleVersion;
	wxString OSDescription;
	wxString OSType;
	bool enable_daemon_fork;
	bool set_ec_pass_stdin;
	bool m_skipConnectionDialog;
	bool m_geometryEnabled;
	bool m_disableFatal;
	wxString m_geometryString;
	// Default basename until InitCommon selects the absolute log path.
	wxString m_logFile;
	wxString m_appName;
	wxString m_PidFile;

	bool InitCommon(int argc, wxChar **argv);
	// Backs up and opens the log. Call it once the run is a real start, so a one-shot run
	// keeps the previous session's log.
	bool OpenLogFile();

	/**
	 * Logs an assertion, with a backtrace, and applies --disable-fatal.
	 *
	 * Every app wants this identically -- the log copy is often the only record that survives,
	 * since the wxWidgets dialog dies with the process if nobody presses Continue -- but only
	 * the app itself knows which wxWidgets base to hand the assert on to afterwards, so the
	 * decision is returned rather than acted on here.
	 *
	 * @param dialogUsable whether wxWidgets can still put its assert dialog on screen: false
	 * off the main thread, and false for an app that is not running yet or is already tearing
	 * down.
	 * @return true when the caller should call its base OnAssertFailure(). Does not return at
	 * all when --disable-fatal is set, or when the dialog is unusable: both abort so a
	 * supervisor sees a non-zero exit and a debugger catches the assert in place.
	 */
	bool ReportAssertFailure(const wxChar *file,
		int line,
		const wxChar *func,
		const wxChar *cond,
		const wxChar *msg,
		bool dialogUsable);

	void RefreshSingleInstanceChecker();
	// Drop the single-instance lock and unlink its file. OnExit() calls std::_Exit() to dodge
	// the wxWebSession teardown crash, which bypasses ~CamuleAppCommon, so this must run
	// explicitly or the muleLock / muleLockRGUI file lingers between runs.
	void ReleaseSingleInstance();
	// Write the counts of an ENABLE_COVERAGE build: std::_Exit() in OnExit() skips the exit
	// handler that writes them.
	static void WriteCoverageCounts();

	/**
	 * Postpone a shutdown requested from inside a nested event loop.
	 *
	 * amuledlg->Destroy() only queues the frame on wxPendingDelete, drained from the idle
	 * handler of whichever event loop is running. A modal dialog runs its own, so a shutdown
	 * started while one is open destroys the main window from under the handlers that opened
	 * the dialog: ~CamuleDlg walks down to the list control, and DestroyChildren() deletes the
	 * stack-allocated dialog those frames still own, aborting on a free of stack memory.
	 *
	 * Ending the nested loop makes its ShowModal() return, so those frames unwind normally; @a
	 * retry then runs the teardown from the loop we land in, and several levels of nesting peel
	 * off one per pass. Driven by idle events rather than CallAfter(), because
	 * wxEvtHandler::ProcessPendingEvents() re-drains whatever is queued while it runs -- a
	 * pending-event retry is picked up by the very loop it is waiting to leave, and Exit/re-
	 * queue live-locks. Idle events come from the loop itself, so it unwinds first.
	 *
	 * @return true if the shutdown was postponed and the caller must return without tearing
	 * anything down.
	 */
	bool DeferShutDownToOuterLoop(const std::function<void()> &retry);

	void OnDeferredShutDownIdle(wxIdleEvent &evt);

	// Teardown queued by DeferShutDownToOuterLoop(), run once the nested
	// event loops have unwound. Non-empty only while one is outstanding.
	std::function<void()> m_deferredShutDown;

	bool CheckMuleDirectory(const wxString &desc,
		const class CPath &directory,
		const wxString &alternative,
		class CPath &outDir);

public:
	wxString m_configFile;

	CamuleAppCommon();
	~CamuleAppCommon();

	// GeoIP country resolver (DB + download + ISO-code lookup). Lives on CamuleApp (amuled +
	// monolithic); amulegui has none and receives country codes over EC, so the base returns
	// nullptr. Shared model code resolves locally where a resolver exists and uses the EC value
	// where it does not.
	virtual class CIP2Country *GetIP2Country() { return nullptr; }

	// Apply the current GeoIP preference at runtime, creating the resolver on first enable and
	// disabling it when turned off. No-op on amulegui, which configures the daemon's GeoIP over
	// EC. startup=true also kicks the auto-update refresh; it is false on a remote prefs-apply
	// so an amulegui OK does not download on every save -- an explicit "Update now" carries
	// that intent. showProgress shows the download dialog, for a local Preferences change.
	virtual void EnableIP2Country(bool startup, bool showProgress) {}

	void AddLinksFromFile();
	// URL functions
	wxString CreateMagnetLink(const CAbstractFile *f);
	wxString CreateED2kLink(const CAbstractFile *f,
		bool add_source = false,
		bool use_hostname = false,
		bool add_cryptoptions = false,
		bool add_AICH = false);
#ifdef AMULE_DAEMON
	bool IsDaemon() const { return true; }
#else
	bool IsDaemon() const { return false; }
#endif

#ifdef CLIENT_GUI
	bool IsRemoteGui() const { return true; }
#else
	bool IsRemoteGui() const { return false; }
#endif

	const wxString &GetMuleAppName() const { return m_appName; }
	const wxString GetFullMuleVersion() const;

#ifdef __WXGTK__
	// True when the process runs under a Wayland session. xdg-shell deliberately does not tell
	// clients about iconify state, so tray features that rely on detecting "user just minimized
	// the window" cannot work there; call sites grey out the relevant prefs.
	static bool IsWaylandSession();
#endif

	/// Forces the tray-dependent preferences off where the tray cannot deliver what they
	/// promise. Both settings hide the main window and leave the tray icon as the only way
	/// back, so each has to be switched off wherever that icon will not be there: no SNI
	/// backend and no tray host for wxTaskBarIcon on Linux, a Wayland
	/// session (no iconify notification to hide on), or the tray icon simply turned off. Called
	/// by every GUI app before it builds its window -- amuled inherits it harmlessly, having no
	/// window to hide.
	static void SanitiseTrayPreferences();

	// Set when a quit was requested out-of-band of the main-window close button (Cmd+Q, Dock
	// right-click Quit, tray-icon Exit). CamuleDlg::OnClose checks it so HideOnClose only hides
	// the window for the actual close gesture and never blocks an explicit quit. On the common
	// base so CamuleApp and CamuleRemoteGuiApp expose the same accessors.
	bool IsQuitting() const { return m_isQuitting; }
	void SetQuitting() { m_isQuitting = true; }
	void ResetQuitting() { m_isQuitting = false; }

private:
	bool m_isQuitting = false;
};

class CamuleApp : public AMULE_APP_BASE, public CamuleAppCommon
{
private:
	enum APPState
	{
		APP_STATE_RUNNING = 0,
		APP_STATE_SHUTTINGDOWN,
		APP_STATE_STARTING
	};

public:
	CamuleApp();
	virtual ~CamuleApp();

	bool OnInit() override;
	int OnExit() override;
	void OnEventLoopExit(wxEventLoopBase *loop) override;
	void WakeUpIdle() override;
#if wxUSE_ON_FATAL_EXCEPTION
	void OnFatalException() override;
#endif
	bool ReinitializeNetwork(wxString *msg);
	// Rebind only the P2P endpoints affected by changed listening ports.
	// The External Connections listener and established peer TCP sockets
	// stay alive.
	bool RebindP2PSockets(bool tcpPortChanged, bool udpPortChanged, uint16 oldTcpPort, wxString *msg);

	// The core owns the GeoIP resolver (created in OnInit, guarded by ENABLE_IP2COUNTRY and
	// thePrefs::IsGeoIPEnabled), serving the daemon's country EC tag and the monolithic build's
	// display.
	CIP2Country *GetIP2Country() override { return m_IP2Country; }
	void EnableIP2Country(bool startup, bool showProgress) override;

	virtual int InitGui(bool geometry_enable, wxString &geometry_string);

	/// Create a search tab for every search restored from StoredSearches.met. Separate from
	/// InitGui() because the two cannot share a slot in startup order: the tabs need the
	/// restored results, and those need the download queue loaded before their status is
	/// computed, well after the GUI is up. Called from OnInit() right after
	/// CSearchList::LoadSearches(); a no-op on builds without a search dialog.
	virtual void RestoreSearchTabs() {}

	/// `parent` keeps the box owned by the window it belongs to; a native box with no owner
	/// does not disable its window on Windows. amuled ignores it.
	virtual int ShowAlert(
		const wxString &msg, const wxString &title, int flags, wxWindow *parent = nullptr) = 0;
	/// For alerts raised in the core tick, which skips nested ticks: a modal there stops the
	/// core until it is closed. The GUI shows it once the tick returns; amuled logs it at once.
	void ShowAlertLater(const wxString &msg, const wxString &title, int flags);

	bool IsRunning() const { return (m_app_state == APP_STATE_RUNNING); }
	// Called where a client, server or friend is removed. EC connections cache the last
	// value sent per object and only an entry's own removal can free it.
	void ForgetECObject(uint32 ecid);
	bool IsOnShutDown() const { return (m_app_state == APP_STATE_SHUTTINGDOWN); }

	// Check ED2K and Kademlia state
	bool IsFirewalled() const;
	bool IsConnected() const;
	bool IsConnectedED2K() const;

	bool IsKadRunning() const;
	bool IsConnectedKad() const;
	// Check Kad state (TCP)
	bool IsFirewalledKad() const;
	// Check Kad state (UDP)
	bool IsFirewalledKadUDP() const;
	// Check Kad state (LAN mode)
	bool IsKadRunningInLanMode() const;
	// Kad stats
	uint32 GetKadUsers() const;
	uint32 GetKadFiles() const;
	uint32 GetKadIndexedSources() const;
	uint32 GetKadIndexedKeywords() const;
	uint32 GetKadIndexedNotes() const;
	uint32 GetKadIndexedLoad() const;
	// The counts above are real only once the saved index is loaded.
	bool IsKadIndexReady() const;
	// True IP of machine
	uint32 GetKadIPAddress() const;
	// Buddy status
	uint8 GetBuddyStatus() const;
	uint32 GetBuddyIP() const;
	uint32 GetBuddyPort() const;
	uint32 GetServedBuddyCount() const;
	uint32 GetServedBuddyLimit() const;
	const Kademlia::CUInt128 &GetKadID() const;

	// Check if we should callback this client
	bool CanDoCallback(uint32 clientServerIP, uint16 clientServerPort);
	//! Our Kad and server connections, as CanDoCallback() reads them.
	SOwnConnections OwnConnections();

	void OnlineSig(bool zero = false);
	void Localize_mule();
	void Trigger_New_version(wxString newMule);

	ExternalConn *ECServerHandler;

	// return current (valid) public IP or 0 if unknown
	// If ignorelocal is true, don't use m_localip
	uint32 GetPublicIP(bool ignorelocal = false) const;
	void SetPublicIP(const uint32 dwIP);

	uint32 GetED2KID() const;
	uint32 GetID() const;

	CPreferences *glob_prefs;
	CDownloadQueue *downloadqueue;
	CUploadQueue *uploadqueue;
	CPartFileWriteThread *partFileWriteThread;
	CPartFileHashThread *partFileHashThread;
	CPartMetWriter *partMetWriter;
	CMediaProbeThread *mediaProbeThread;
	CFreeSpaceThread *freeSpaceThread;
	CServerConnect *serverconnect;
	CSharedFileList *sharedfiles;
	CServerList *serverlist;
	CListenSocket *listensocket;
	CClientList *clientlist;
	CKnownFileList *knownfiles;
	CHashListFile *canceledfiles;
	CSearchList *searchlist;
	//! Every "View Files" browse in flight. Owns their whole lifecycle; see
	//! CBrowseManager.
	CBrowseManager *browsemanager;
	CClientCreditsList *clientcredits;
	CFriendList *friendlist;
	// The core's chat transcript, shared by the local GUI and every EC client so
	// all three see one conversation. In-memory; emptied by a restart.
	CChatSessionStore *chatsessions;
	CClientUDPSocket *clientudp;
	CStatistics *m_statistics;
	CIPFilter *ipfilter;
	UploadBandwidthThrottler *uploadBandwidthThrottler;
	CUploadDiskIOThread *uploadDiskIOThread; // eMule ref: emule.h:92
	CAsioService *m_AsioService;
#ifdef ENABLE_IPV6
	// One per pinhole: the ed2k TCP port and the client UDP port.
	struct SIPv6PinholeState
	{
		const PinholeProtocol protocol;
		pcp::PCPManager *pcp = nullptr;
		// LeaseState() at the last CheckIPv6PinholeSignals().
		bool pcpLeaseSeen = false;
		bool pcpFailedSeen = false;
	};
	SIPv6PinholeState m_tcpPinhole{ PinholeProtocol::TCP };
	SIPv6PinholeState m_udpPinhole{ PinholeProtocol::UDP };
	void NoteIPv6PinholeOpened();
#endif
	//! Open the IPv6 pinholes for the ed2k TCP port and the client UDP port through PCP or IGD2,
	//! one owner each. A port whose socket is not on [::] gets none.
	void RequestIPv6Pinholes();
	//! Renew the IGD2 pinholes now rather than at half the lease.
	void RenewIPv6PinholesNow();
	//! Act on pinhole changes made off the main thread: run on every core tick, so a server probe
	//! follows them at once.
	void CheckIPv6PinholeSignals();
#ifdef ENABLE_UPNP
	CUPnPControlPoint *m_upnp;
#ifdef ENABLE_IPV6
	// IPv6PinholeOpenings() and IPv6PinholeLosses() at the last CheckIPv6PinholeSignals().
	unsigned int m_IPv6PinholeOpeningsSeen = 0;
	unsigned int m_IPv6PinholeLossesSeen = 0;
#endif
	std::vector<CUPnPPortMapping> m_upnpMappings;
	// Build the port mappings from the current preferences and start the UPnP
	// control point. A no-op when UPnP is disabled or already running.
	void StartUPnP();
#endif
	wxLocale m_locale;

	void ShutDown();
	void ReportShutdownStatus(const wxString &status);

	wxString GetLog(bool reset = false);
	wxString GetServerLog(bool reset = false);
	wxString GetDebugLog(bool reset = false);

	bool AddServer(CServer *srv, bool fromUser = false);
	void AddServerMessageLine(wxString &msg);
#ifdef __DEBUG__
	void AddSocketDeleteDebug(uint32 socket_pointer, uint32 creation_time);
#endif
	void SetOSFiles(const wxString &new_path);

	const wxString &GetOSType() const { return OSType; }

	void ShowUserCount();

	void ShowConnectionState(bool forceUpdate = false);

	// Wall-clock time of the most recent ed2k/Kad connect, set by ShowConnectionState() on the
	// false->true transition it already detects, invalid while disconnected. Feeds the desktop
	// Info panes' "Connected since" row; not wired over EC, so amulegui lacks it.
	const wxDateTime &GetED2KConnectedSince() const { return m_ed2kConnectedSince; }
	const wxDateTime &GetKadConnectedSince() const { return m_kadConnectedSince; }

	// Why our IPv6 is or is not advertised (an EIPv6AdvertisingState) and the address chosen,
	// empty when none. False in a build without IPv6.
	bool GetIPv6Advertising(uint8 &state, wxString &publicIP) const;

	void StartKad();
	void StopKad();
	bool UPnPDiscoveryPending() const;
	//! CUPnPControlPoint::TCPPortMappings(), 0 without UPnP.
	unsigned int TCPPortMappings() const;

	/** Bootstraps kad from the specified IP (must be in hostorder). */
	void BootstrapKad(uint32 ip, uint16 port);
	/** Updates the nodes.dat file from the specified url, with the progress dialog if @a showDialog. */
	void UpdateNotesDat(const wxString &str, bool showDialog = false);

	void DisconnectED2K();
	void ApplyNetworkChange(bool ed2kWasEnabled, bool kadWasEnabled);

	bool CryptoAvailable() const;

protected:
	/// Handles asserts in a thread-safe manner. Compiled unconditionally, not just in
	/// __WXDEBUG__, so the --disable-fatal short-circuit also covers wxWidgets' own release-
	/// build assertions: Debian/Ubuntu's libwx packages leave wxDEBUG_LEVEL=1, which keeps
	/// wxASSERT live in release builds and otherwise routes here through wxApp's default
	/// dialog.
	void OnAssertFailure(const wxChar *file,
		int line,
		const wxChar *func,
		const wxChar *cond,
		const wxChar *msg) override;

	void OnUDPDnsDone(CMuleInternalEvent &evt);
	void OnSourceDnsDone(CMuleInternalEvent &evt);
	void OnServerDnsDone(CMuleInternalEvent &evt);

	void OnTCPTimer(CTimerEvent &evt);
	void OnCoreTimer(CTimerEvent &evt);
	//! The fine tick for QUIC's timers (CClientUDPSocket::TickQuicFine()).
	void OnQuicTimer(CTimerEvent &evt);
	//! The fine tick for the punch schedule (CClientUDPSocket::TickPunchFine()).
	void OnPunchTimer(CTimerEvent &evt);

	void OnFinishedHashing(CHashingEvent &evt);
	void OnHashingDrained(wxThreadEvent &evt);
	void OnPartFileHashResult(CPartFileHashResultEvent &evt);
	void OnFinishedAICHHashing(CHashingEvent &evt);

#if !defined(CLIENT_GUI) && !defined(AMULE_DAEMON)
	// Monolithic only: the daemon has no window to put a splash on, and amulegui is a separate
	// process that does not run this startup at all.
	//
	// Kept alive past OnInit because the slowest part of a first run is hashing everything the
	// scan found unknown, which drains asynchronously. Null once the window is up and the
	// splash has closed -- the end of the scan, not the end of hashing (#853).
	CSplashScreen *m_splash = nullptr;
	// Drives the hashing drain: refreshes the count on the shared-files label and sorts the
	// rows that arrived since the last tick. Polled rather than driven from the completion
	// handlers, because the worker clears its current task after posting the completion event,
	// so a handler-driven update can see the last task still pending and then never run again.
	// Polling also covers tasks that finish without reaching a handler.
	wxTimer m_splashPollTimer;

	// One tick of the drain: label, sort, and finish when the queue empties.
	void UpdateStartupHashProgress();
	void OnSplashPollTimer(wxTimerEvent &evt);
	// Ends the download list's batch, sorts and thaws the shared list, shows the main window
	// and closes the splash. Called when the scan finishes, with hashing still running.
	void ShowMainWindowAfterScan();
	// Ends the shared list's batch with its final sort and stops the poll
	// timer. Safe to call when nothing needed hashing.
	void FinishStartupHashing();
#endif // monolithic only

	// CMediaProbeTask marshals results back here so FT_MEDIA_* tags are attached
	// on the main thread -- the worker never touches CKnownFile state.
	void OnMediaProbeFinished(CMediaProbeEvent &evt);
	// CVerifyLocalDataTask likewise hands its result back here, to be recorded on the file.
	void OnVerifyLocalDataFinished(CVerifyLocalDataEvent &evt);
	void OnFinishedCompletion(CCompletionEvent &evt);
	void OnFinishedAllocation(CAllocFinishedEvent &evt);
	void OnFinishedHTTPDownload(CMuleInternalEvent &evt);
	void OnHashingShutdown(CMuleInternalEvent &);
	void OnNotifyEvent(CMuleGUIEvent &evt);

	void SetTimeOnTransfer();

	APPState m_app_state;

	// Media-probe tag and Verify Local Data writes coalesce into one known.met save: every
	// OnMediaProbeFinished / OnVerifyLocalDataFinished stamps this (uptime ms) and OnCoreTimer
	// flushes a single Save() once they have been idle for 30 s, avoiding the O(N^2) full-file
	// rewrite when the whole library is probed at startup. 0 = nothing pending.
	uint64 m_knownMetDirtiedMs = 0;

	// Headless GeoIP resolver, owned by the core (created in OnInit under
	// ENABLE_IP2COUNTRY). NULL when GeoIP is disabled/unsupported.
	CIP2Country *m_IP2Country;

	wxString m_emulesig_path;
	wxString m_amulesig_path;

	uint32 m_dwPublicIP;

	// PID type: `int` fits any OS pid we run on -- POSIX pid_t is typically int, and Windows
	// process IDs are 32-bit DWORDs. `long` was right on LLP64 only by accident.
	int amuleapi_pid;
	CTerminationProcessAmuleApi *m_amuleApiProcess = nullptr;
	AmuleApiRestart m_amuleApiRestart;
	bool m_amuleApiStopping = false;
	// wxExecute reports a child that has already exited before it returns the pid.
	bool m_amuleApiLaunching = false;
	std::optional<int> m_amuleApiEarlyExit;
	void StartAmuleApi(bool startup);
	void ScheduleAmuleApiRestart();
	bool ClearAmuleApiToken();

	// Verifier-only credential for the amuleapi we spawn. The raw token exists only
	// during the owner-only file handoff and in the child that consumes it. A dummy
	// verifier makes an absent/revoked token follow the same handshake.
	ECSRP::Verifier m_ecTokenVerifier;
	ECSRP::Verifier m_ecDummyTokenVerifier;

	// Uptime-ms deadline after which the token file is removed whether or not the child read
	// it: a child that dies before reading would leave a live secret at rest. 0 = nothing
	// pending.
	uint64 m_ecTokenFileExpiryMs = 0;

	wxString server_msg;

	CTimer *core_timer;

public:
	void OnAmuleApiTerminated(int pid, int status);

	// The amuleapi child verifier, or the dummy when revoked.
	const ECSRP::Verifier &GetEcTokenVerifier();

#ifdef ENABLE_VERSION_CHECK
	// Result of the last completed version check, relayed over EC to
	// amuleapi (the /version "update" object) and read by the UIs.
	bool IsVersionCheckDone() const { return m_versionCheckDone; }
	bool IsVersionCheckOutdated() const { return m_versionCheckOutdated; }
	const wxString &GetVersionCheckLatest() const { return m_versionCheckLatest; }
	// Unix time the last check completed (0 if never). Relayed so clients
	// can show how stale the result is (checks are startup-only).
	time_t GetVersionCheckTimestamp() const { return m_versionCheckTimestamp; }

	// Kick off an async GitHub /releases/latest fetch; CheckNewVersion() stores the outcome.
	// Used by OnInit and the EC_OP_VERSION_CHECK trigger. False when throttled, so the trigger
	// caller can report "try again later" rather than hammering the rate limit.
	bool StartVersionCheck();
#endif

private:
	void OnUnhandledException() override;

#ifdef ENABLE_VERSION_CHECK
	void CheckNewVersion(uint32 result);

	bool m_versionCheckDone = false;
	bool m_versionCheckOutdated = false;
	wxString m_versionCheckLatest;
	// Unix time the last check completed (0 = never).
	time_t m_versionCheckTimestamp = 0;
	// Wall-clock of the last StartVersionCheck() attempt, for throttling
	// the EC trigger against GitHub's unauthenticated rate limit.
	time_t m_versionCheckLastAttempt = 0;
#endif

	uint32 m_localip;

	// Set by ShowConnectionState(); see the GetED2KConnectedSince() /
	// GetKadConnectedSince() accessors above.
	wxDateTime m_ed2kConnectedSince;
	wxDateTime m_kadConnectedSince;

	CMainLoopWakeGate m_mainLoopWake;
};

#ifndef AMULE_DAEMON

class CShutdownStatus;

class CamuleGuiBase
{
public:
	CamuleGuiBase();
	virtual ~CamuleGuiBase();

	wxString m_FrameTitle;
	CamuleDlg *amuledlg;

#ifdef GEOIP_GUI
	// Country flag images (ISO code -> wxImage) for both GUIs; the code itself comes from the
	// core resolver or the EC tag. Held by pointer to keep <wx/image.h> out of the core header.
	CCountryFlags *GetCountryFlags() { return m_countryFlags; }
#endif

	bool CopyTextToClipboard(wxString strText);
	void ResetTitle();

	// Values persisted in /GUI/Appearance. Keep these stable for existing configs.
	enum class AppearanceChoice
	{
		System = 0,
		Light = 1,
		Dark = 2
	};

	/// Apply the GUI-local appearance preference after opening the configuration and
	/// before creating any windows (required by wxMSW).
	static void ApplyConfiguredAppearance();

	/// Applies the stored tooltip delay, which wx keeps process-wide.
	static void ApplyToolTipDelay();

	virtual int InitGui(bool geometry_enable, wxString &geometry_string);
	//! See CamuleApp::RestoreSearchTabs().
	void CreateRestoredSearchTabs();
	virtual int ShowAlert(
		const wxString &msg, const wxString &title, int flags, wxWindow *parent = nullptr);

	void AddGuiLogLine(const wxString &line);

protected:
	/// Log messages queued for the GUI while it cannot display them yet, i.e. until the dialog
	/// exists.
	std::list<wxString> m_logLines;

#ifdef GEOIP_GUI
	CCountryFlags *m_countryFlags;
#endif
};

#ifndef CLIENT_GUI

class CamuleGuiApp : public CamuleApp, public CamuleGuiBase
{

	virtual int InitGui(bool geometry_enable, wxString &geometry_string);
	// No `override`: this class declares none, and adding the first one
	// turns -Winconsistent-missing-override into errors on every sibling.
	virtual void RestoreSearchTabs() { CreateRestoredSearchTabs(); }

	int OnExit();
	bool OnInit();

	// Catch alternate quit paths (macOS Dock right-click → Quit)
	// so we can run ShutDown cleanup even when wxApp skips OnExit.
	void OnEndSession(wxCloseEvent &evt);
	void OnQueryEndSession(wxCloseEvent &evt);

#ifdef __WXMAC__
	// Restore the main window on a Dock-icon click while no aMule window is visible.
	// wxApp::MacReopenApp does nothing for a hidden frame, so HideOnClose would hide it for
	// good.
	virtual void MacReopenApp();

	// Finder "Open With" / double-click on a .emulecollection, and Dock drops. wx defers the
	// launch event until after OnInit returns, so the config dir is always set by then.
	virtual void MacOpenFiles(const wxArrayString &fileNames);

	// ed2k:// and magnet: clicks. A safety net, not the usual path: in practice the kAEGetURL
	// handler in ProtocolHandlerManager_mac.mm receives these. wxNSAppController registers for
	// the same event and -setEventHandler: replaces per (class, id), so which one is live
	// depends on load order; either way the URL is queued exactly once.
	virtual void MacOpenURL(const wxString &url);
#endif

	void BeginShutdownStatus();
	CShutdownStatus *m_shutdownStatus = nullptr;

public:
	CamuleGuiApp();

	void UpdateShutdownStatus(const wxString &status);
	void FinishShutdownStatus();

	virtual int ShowAlert(
		const wxString &msg, const wxString &title, int flags, wxWindow *parent = nullptr);

	void ShutDown(wxCloseEvent &evt);

	wxString GetLog(bool reset = false);
	wxString GetServerLog(bool reset = false);
	void AddServerMessageLine(wxString &msg);
	wxDECLARE_EVENT_TABLE();
};

DECLARE_APP(CamuleGuiApp)
extern CamuleGuiApp *theApp;

#else /* !CLIENT_GUI */

#include "amule-remote-gui.h"

#endif // CLIENT_GUI

#define CALL_APP_DATA_LOCK

#else /* ! AMULE_DAEMON */

class CamuleDaemonApp : public CamuleApp
{
private:
	bool OnInit();
	int OnRun();
	int OnExit();

	virtual int InitGui(bool geometry_enable, wxString &geometry_string);
	// wxApp::Initialize() sets the file name conversion properly, but
	// wxAppConsole::Initialize() leaves wxConvFileName as wxConvLibc, on which amuled aborts
	// for the non-ASCII file names monolithic amule handles. This override sets it.
	virtual bool Initialize(int &argc_, wxChar **argv_);

public:
	CamuleDaemonApp();

	bool CopyTextToClipboard(wxString strText);

	virtual int ShowAlert(
		const wxString &msg, const wxString &title, int flags, wxWindow *parent = nullptr);

	wxDECLARE_EVENT_TABLE();
};

DECLARE_APP(CamuleDaemonApp)
extern CamuleDaemonApp *theApp;

#endif /* ! AMULE_DAEMON */

#endif // AMULE_H
// File_checked_for_headers
