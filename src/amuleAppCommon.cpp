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

// Functions common to all three apps (amule, amuled, amulegui) but preprocessor-dependent (they
// use theApp, thePrefs), so this file is compiled separately for each app.

#include <signal.h> // Needed for raise(), SIGABRT
#if defined(AMULE_DAEMON) && !defined(__WINDOWS__)
#include <cerrno>
#include <cstring>
#include <unistd.h>
#endif

#include <wx/wx.h>
#include <wx/cmdline.h>  // Needed for wxCmdLineParser
#include <wx/evtloop.h>  // Needed for wxEventLoopBase
#include <wx/filename.h> // Needed for wxFileName
#include <wx/filesys.h>  // Needed for wxFileSystem::URLToFileName

#include "InstanceLock.h" // Needed for InstanceLock (replaces wxSingleInstanceChecker on POSIX)
#include <wx/textfile.h>  // Needed for wxTextFile
#include <wx/config.h>    // Do_not_auto_remove (win32)
#include <wx/fileconf.h>

#ifdef __WXGTK__
#include <stdlib.h> // Needed for getenv (IsWaylandSession)
#include <string.h> // Needed for strcmp (IsWaylandSession)
#ifndef AMULE_DAEMON
#include <wx/taskbar.h> // Needed for wxTaskBarIcon::IsAvailable
#endif
#endif

#include "amule.h"                  // Interface declarations.
#include "AutostartManager.h"       // Needed for --configure-autostart handling
#include "ProtocolHandlerManager.h" // Needed for --configure-protocols handling
#include "CamuleFileConfig.h"       // CamuleFileConfig + CCtypeAsciiScope (#852)
#include <common/FileFunctions.h>   // Needed for RestrictToOwner
#include <common/Format.h>          // Needed for CFormat
#include "CFile.h"                  // Needed for CFile
#include "ED2KLink.h"               // Needed for command line passing of links
#include "FileLock.h"               // Needed for CFileLock
#include "GuiEvents.h"              // Needed for Notify_*
#include "KnownFile.h"
#include "Logger.h"
#include "MagnetURI.h"        // Needed for CMagnetURI
#include "MuleCollection.h"   // Needed for expanding .emulecollection arguments
#include <common/MuleDebug.h> // Needed for get_backtrace
#include "Preferences.h"
#include "ScopedPtr.h"
#include "MuleVersion.h" // Needed for GetMuleVersion()
#ifdef CLIENT_GUI
#include "ECClientPassword.h"
#endif

#ifndef CLIENT_GUI
#include "DownloadQueue.h"
#endif

#if defined(AMULE_DAEMON) && !defined(__WINDOWS__)
static int daemonStartupFd = -1;
#endif

void CamuleAppCommon::SetDaemonStartupFd(int fd)
{
#if defined(AMULE_DAEMON) && !defined(__WINDOWS__)
	daemonStartupFd = fd;
#else
	(void)fd;
#endif
}

void CamuleAppCommon::ReportDaemonStartup(bool success, const char *error)
{
#if defined(AMULE_DAEMON) && !defined(__WINDOWS__)
	if (daemonStartupFd < 0) {
		return;
	}
	// One status byte, followed by a diagnostic on failure. Closing the pipe lets
	// the parent finish reading an error without waiting for wx teardown.
	const char status = success ? 'S' : 'E';
	const char *parts[] = { &status, error ? error : "", "\n" };
	const size_t lengths[] = { 1, success || !error ? 0 : strlen(error), success ? 0u : 1u };
	for (size_t part = 0; part < 3; ++part) {
		size_t sent = 0;
		while (sent < lengths[part]) {
			const ssize_t result =
				write(daemonStartupFd, parts[part] + sent, lengths[part] - sent);
			if (result < 0 && errno == EINTR) {
				continue;
			}
			if (result <= 0) {
				close(daemonStartupFd);
				daemonStartupFd = -1;
				return;
			}
			sent += result;
		}
	}
	close(daemonStartupFd);
	daemonStartupFd = -1;
#else
	(void)success;
	(void)error;
#endif
}

static bool LogStartupError(const wxString &message)
{
	fprintf(stderr, "%s\n", (const char *)message.utf8_str());
	CamuleAppCommon::ReportDaemonStartup(false, (const char *)message.utf8_str());
	return false;
}

bool CamuleAppCommon::ReportAssertFailure(const wxChar *file,
	int line,
	const wxChar *func,
	const wxChar *cond,
	const wxChar *msg,
	bool dialogUsable)
{
	wxString errmsg =
		CFormat("Assertion failed: %s:%s:%d: Assertion '%s' failed. %s\nBacktrace follows:\n%s\n") %
		file % func % line % cond % (msg ? wxString(msg) : wxString()) %
		get_backtrace(2); // Skip the function-calls directly related to the assert call.
	theLogger.EmergencyLog(errmsg, false);

	// --disable-fatal: skip the wxApp dialog and abort directly so a supervisor (systemd,
	// watchdog script) sees a non-zero exit and can restart aMule. The errmsg above is already
	// on stderr and in the log; nothing useful is lost by skipping the dialog.
	if (m_disableFatal) {
		SuppressNextAbortBacktrace();
		raise(SIGABRT);
		return false; // unreachable
	}

	if (!dialogUsable) {
#ifdef _MSC_VER
		wxString s = CFormat("%s in %s") % cond % func;
		if (msg) {
			s << " : " << msg;
		}
		_wassert(s.wc_str(), file, line);
#else
		// Abort, allows gdb to catch the assertion
		SuppressNextAbortBacktrace();
		raise(SIGABRT);
#endif
		return false; // unreachable
	}

	return true;
}

CamuleAppCommon::CamuleAppCommon()
{
	m_singleInstance = NULL;
	set_ec_pass_stdin = false;
	m_geometryEnabled = false;
	m_disableFatal = false;
	if (IsRemoteGui()) {
		m_appName = "aMuleGUI";
		m_configFile = "remote.conf";
		m_logFile = "remotelogfile";
	} else {
		m_configFile = "amule.conf";
		m_logFile = "logfile";

		if (IsDaemon()) {
			m_appName = "aMuleD";
		} else {
			m_appName = "aMule";
		}
	}
}

CamuleAppCommon::~CamuleAppCommon()
{
	delete m_singleInstance;
}

#ifdef __WXGTK__
bool CamuleAppCommon::IsWaylandSession()
{
	// Explicit GDK_BACKEND=x11 forces the app onto XWayland, where OS minimize events come
	// through reliably, so treat it as X11. This is the documented user workaround for "I want
	// MinToTray on Wayland".
	if (const char *gb = getenv("GDK_BACKEND")) {
		if (strncmp(gb, "x11", 3) == 0) {
			return false;
		}
	}
	// WAYLAND_DISPLAY is set by Wayland servers to the socket name for any client in that
	// session; XDG_SESSION_TYPE is the systemd-logind hint, also set to "wayland" on every
	// common distro. Either non-empty match counts.
	if (const char *wd = getenv("WAYLAND_DISPLAY")) {
		if (wd[0] != '\0') {
			return true;
		}
	}
	if (const char *st = getenv("XDG_SESSION_TYPE")) {
		if (strcmp(st, "wayland") == 0) {
			return true;
		}
	}
	return false;
}
#endif

void CamuleAppCommon::SanitiseTrayPreferences()
{
#if defined(__WXGTK__) && !defined(WITH_LIBAYATANA_APPINDICATOR) && !defined(AMULE_DAEMON)
	// On Linux without libayatana-appindicator3 the tray icon falls back to wxTaskBarIcon: an
	// X11 system tray for GtkStatusIcon, or an SNI watcher when wx (3.2.12+) is built with
	// AppIndicator support. Without that host the icon is silently invisible. Force the pref
	// off there so users do not end up with the window hidden via HideOnClose and no surface
	// to bring it back; the sanity check below cascades MinToTray off too.
	if (!wxTaskBarIcon::IsAvailable()) {
		thePrefs::SetUseTrayIcon(false);
	}
#endif

#ifdef __WXGTK__
	// xdg-shell intentionally does not deliver iconified-state notifications to clients, so on
	// Wayland the system minimize button cannot trigger our Show(false) hide-to-tray path.
	// Force MinToTray off there so the option does not appear to do nothing; the prefs panel
	// also greys the checkbox.
	if (IsWaylandSession()) {
		thePrefs::SetMinToTray(false);
	}
#endif

	// Minimize-to-tray without a tray icon hides the window with nothing
	// left to bring it back.
	if (!thePrefs::UseTrayIcon()) {
		thePrefs::SetMinToTray(false);
	}
}

void CamuleAppCommon::RefreshSingleInstanceChecker()
{
	// Reacquire after the daemonization fork(). POSIX advisory locks are owned by the parent
	// process and not inherited, so the forked daemon must relock the same file. This path used
	// to be disabled on __WXMAC__ + AMULE_DAEMON because wxSingleInstanceChecker pulled Cocoa
	// symbols into a headless binary; InstanceLock is fcntl-only on POSIX, so amuled/Mac now
	// works too.
	delete m_singleInstance;
	m_singleInstance = new InstanceLock();
	// Same self-description as the first acquire: the fork is the daemon, and
	// the file it rewrites is the one a later GUI launch will read.
	m_singleInstance->Acquire("muleLock",
		thePrefs::GetConfigDir(),
		IsDaemon() ? "amuled" : (IsRemoteGui() ? "amulegui" : "amule"));
}

void CamuleAppCommon::ReleaseSingleInstance()
{
	// ~InstanceLock() -> Release() unlinks the lock file and drops the fcntl lock. OnExit()
	// terminates via std::_Exit(), which skips ~CamuleAppCommon and would otherwise leave the
	// file behind.
	delete m_singleInstance;
	m_singleInstance = nullptr;
}

#ifdef AMULE_COVERAGE
// Declared here: GCC's gcov.h declares __gcov_dump() without C linkage.
#ifdef __clang__
extern "C" int __llvm_profile_write_file();
#else
extern "C" void __gcov_dump();
#endif
#endif

void CamuleAppCommon::WriteCoverageCounts()
{
#ifdef AMULE_COVERAGE
#ifdef __clang__
	__llvm_profile_write_file();
#else
	__gcov_dump();
#endif
#endif
}

bool CamuleAppCommon::DeferShutDownToOuterLoop(const std::function<void()> &retry)
{
	wxEventLoopBase *active = wxEventLoopBase::GetActive();
	if (!active || active->IsMain()) {
		return false;
	}

	// Exit() only asks the loop to stop, so the frames between here and the ShowModal() that
	// started it still have to unwind before teardown can safely run -- hence the retry rather
	// than falling through.
	active->Exit();

	if (!m_deferredShutDown) {
		wxTheApp->Bind(wxEVT_IDLE, &CamuleAppCommon::OnDeferredShutDownIdle, this);
	}
	m_deferredShutDown = retry;
	return true;
}

void CamuleAppCommon::OnDeferredShutDownIdle(wxIdleEvent &evt)
{
	evt.Skip();

	wxEventLoopBase *active = wxEventLoopBase::GetActive();
	if (active && !active->IsMain()) {
		// A further loop was entered (or this one has not unwound yet).
		// Keep asking it to stop and look again on the next idle.
		active->Exit();
		evt.RequestMore();
		return;
	}

	wxTheApp->Unbind(wxEVT_IDLE, &CamuleAppCommon::OnDeferredShutDownIdle, this);

	// Clear before running: the teardown re-enters ShutDown(), which must see
	// no outstanding retry or it would bind a second idle handler.
	std::function<void()> retry;
	retry.swap(m_deferredShutDown);
	retry();
}

void CamuleAppCommon::AddLinksFromFile()
{
	const wxString fullPath = thePrefs::GetConfigDir() + "ED2KLinks";
	if (!wxFile::Exists(fullPath)) {
		return;
	}

	CFileLock lock((const char *)unicode2char(fullPath));

	wxTextFile file(fullPath);
	if (file.Open()) {
		// Group the links by category and hand each group to AddLinks() in one call: a
		// collection expands to hundreds of lines, and the per-link path costs one EC round
		// trip, and possibly one error dialog, each on the remote GUI. Order within a
		// category is preserved.
		std::vector<std::pair<uint32, wxArrayString>> batches;

		for (unsigned int i = 0; i < file.GetLineCount(); i++) {
			wxString line = file.GetLine(i).Strip(wxString::both);

			if (line.IsEmpty()) {
				continue;
			}
			// Special case! used by a secondary running mule to raise this one.
			if (line == "RAISE_DIALOG") {
				Notify_ShowGUI();
				continue;
			}
			unsigned long category = 0;
			if (line.AfterLast(':').ToULong(&category) == true) {
				line = line.BeforeLast(':');
			} else { // If ToULong returns false the category still can have been changed!
				 // This is fixed in wx 2.9
				category = 0;
			}

			const uint32 cat = static_cast<uint32>(category);
			size_t slot = 0;
			while (slot < batches.size() && batches[slot].first != cat) {
				++slot;
			}
			if (slot == batches.size()) {
				batches.emplace_back(cat, wxArrayString());
			}
			batches[slot].second.Add(line);
		}

		file.Close();

		// AddLinks() logs each failure and raises a single aggregated alert
		// for the batch, so there is nothing to count or report here.
		for (const auto &batch : batches) {
			theApp->downloadqueue->AddLinks(batch.second, batch.first);
		}
	} else {
		AddLogLineNS(_("Failed to open ED2KLinks file."));
	}

	wxRemoveFile(thePrefs::GetConfigDir() + "ED2KLinks");
}

wxString CamuleAppCommon::CreateMagnetLink(const CAbstractFile *f)
{
	CMagnetURI uri;

	uri.AddField("dn", f->GetFileName().Cleanup(false).GetPrintable());
	uri.AddField("xt", wxString("urn:ed2k:") + f->GetFileHash().Encode().Lower());
	uri.AddField("xt", wxString("urn:ed2khash:") + f->GetFileHash().Encode().Lower());
	uri.AddField("xl", CFormat("%d") % f->GetFileSize());

	// AICH, when we have one -- same source and condition CreateED2kLink()
	// uses for the ed2k link's "h=" field (amule-org/amule#331).
	const CKnownFile *kf = dynamic_cast<const CKnownFile *>(f);
	if (kf && kf->HasProperAICHHashSet()) {
		uri.AddField("xt", wxString("urn:aich:") + kf->GetAICHMasterHash());
	}

	return uri.GetLink();
}

wxString CamuleAppCommon::CreateED2kLink(
	const CAbstractFile *f, bool add_source, bool use_hostname, bool add_cryptoptions, bool add_AICH)
{
	wxASSERT(!(!add_source && (use_hostname || add_cryptoptions)));
	// Construct URL like this: ed2k://|file|<filename>|<size>|<hash>|/
	wxString strURL = CFormat("ed2k://|file|%s|%i|%s|") % f->GetFileName().Cleanup(false) %
			  f->GetFileSize() % f->GetFileHash().Encode();

	if (add_AICH) {
		const CKnownFile *kf = dynamic_cast<const CKnownFile *>(f);
		if (kf && kf->HasProperAICHHashSet()) {
			strURL << "h=" << kf->GetAICHMasterHash() << "|";
		}
	}

	strURL << "/";

	if (add_source && theApp->IsConnected() && !theApp->IsFirewalled()) {
		strURL << "|sources,";
		if (use_hostname) {
			strURL << thePrefs::GetYourHostname();
		} else {
			uint32 clientID = theApp->GetID();
			strURL = CFormat("%s%u.%u.%u.%u") % strURL % (clientID & 0xff) %
				 ((clientID >> 8) & 0xff) % ((clientID >> 16) & 0xff) %
				 ((clientID >> 24) & 0xff);
		}

		strURL << ":" << thePrefs::GetPort();

		if (add_cryptoptions) {
			uint8 uSupportsCryptLayer = thePrefs::IsClientCryptLayerSupported() ? 1 : 0;
			uint8 uRequestsCryptLayer = thePrefs::IsClientCryptLayerRequested() ? 1 : 0;
			uint8 uRequiresCryptLayer = thePrefs::IsClientCryptLayerRequired() ? 1 : 0;
			uint16 byCryptOptions = (uRequiresCryptLayer << 2) | (uRequestsCryptLayer << 1) |
						(uSupportsCryptLayer << 0) |
						(uSupportsCryptLayer ? 0x80 : 0x00);

			strURL << ":" << byCryptOptions;

			if (byCryptOptions & 0x80) {
				strURL << ":" << thePrefs::GetUserHash().Encode();
			}
		}
		strURL << "|/";
	} else if (add_source) {
		AddLogWarningC(
			_("WARNING: You can't add yourself as a source for an eD2k link while having a "
			  "lowid."));
	}

	// Result is "ed2k://|file|<filename>|<size>|<hash>|[h=<AICH master
	// hash>|]/|sources,[(<ip>|<hostname>):<port>[:cryptoptions[:hash]]]|/"
	return strURL;
}

// A handler macOS will not let go of. Printed after a failed --configure-protocols or
// --configure-file-assoc off.
static void ExplainHandlerDisableFailure()
{
#ifdef __WXMAC__
	fprintf(stderr, "macOS cannot unregister a default handler: make another application the default.\n");
#endif
}

static int s_configureExitCode = -1;

int CamuleAppCommon::ConfigureExitCode()
{
	return s_configureExitCode;
}

// The --configure-* options end the run through a failed OnInit(), whose exit status wx fixes at
// 255 unless told otherwise. wx before 3.2.7 cannot be told; amuled's main() covers it there.
void CamuleAppCommon::SetConfigureResult(bool ok)
{
	s_configureExitCode = ok ? 0 : 1;
#if wxCHECK_VERSION(3, 2, 7) && wxABI_VERSION >= 30207
	wxTheApp->SetErrorExitCode(s_configureExitCode);
#endif
}

// Reads the value of a one-shot on|off switch, also taking yes|no, true|false and 1|0. Expects it
// lowercased. False for anything else, with `enable` untouched.
static bool ParseOnOff(const wxString &value, bool &enable)
{
	if (value == "on" || value == "yes" || value == "true" || value == "1") {
		enable = true;
		return true;
	}
	if (value == "off" || value == "no" || value == "false" || value == "0") {
		enable = false;
		return true;
	}
	return false;
}

bool CamuleAppCommon::InitCommon(int argc, wxChar **argv)
{
	theApp->SetAppName("aMule");
	FullMuleVersion = GetFullMuleVersion();
	OSDescription = wxGetOsDescription();
	OSType = OSDescription.BeforeFirst(' ');
	if (OSType.IsEmpty()) {
		OSType = "Unknown";
	}

	wxCmdLineParser cmdline(argc, argv);

	cmdline.AddSwitch("v", "version", "Displays the current version number.");
	cmdline.AddSwitch("h", "help", "Displays this information.");
	cmdline.AddOption("c", "config-dir", "read config from <dir> instead of home");
	cmdline.AddOption("", "log-file", "Write logs to <file> instead of the default log file.");
	// One-shot autostart toggle, called by the Windows installer's Components page and by the
	// Preferences UI. Lives in AutostartManager so the OS-specific store stays hidden from
	// callers.
	cmdline.AddOption("",
		"configure-autostart",
		"Enable or disable starting this binary on user login (on|off), then exit with status 0, "
		"or 1 on failure.");
	// One-shot ed2k:// + magnet: URL-scheme handler toggle, called by the Windows installer's
	// Components page and by the Preferences UI / first-run wizard. Lives in
	// ProtocolHandlerManager for the same reason.
	cmdline.AddOption("",
		"configure-protocols",
		"Register/unregister aMule as the default handler for URL schemes, then exit with status "
		"0, or 1 on failure. "
		"Values: on|off (both schemes) or ed2k:on|ed2k:off|magnet:on|magnet:off "
		"(per-scheme). The Windows installer invokes the per-scheme form.");
	// Same one-shot shape as the two above; also how a portable or self-built copy
	// registers itself without an installer.
	cmdline.AddOption("",
		"configure-file-assoc",
		"Register/unregister aMule as the handler for .emulecollection files, then exit with "
		"status 0, or 1 on failure. "
		"Values: on|off.");
#ifdef AMULE_DAEMON
	cmdline.AddSwitch("f", "full-daemon", "Fork to background.");
	cmdline.AddOption("p", "pid-file", "After fork, create a pid-file in the given fullname file.");
	cmdline.AddSwitch("",
		"set-ec-pass-stdin",
		"Read the EC password from stdin (hidden and confirmed on a terminal), save it, enable "
		"external connections, then exit.");
#else

#ifdef __WINDOWS__
	// MSW shows help options in a dialog box, and the formatting doesn't fit there
#define HELPTAB "\t"
#else
#define HELPTAB "\t\t\t"
#endif

	cmdline.AddOption("geometry",
		"",
		"Sets the geometry of the app.\n" HELPTAB
		"<str> uses the same format as standard X11 apps:\n" HELPTAB
		"[=][<width>{xX}<height>][{+-}<xoffset>{+-}<yoffset>]");
#endif // !AMULE_DAEMON

	cmdline.AddSwitch("o", "log-stdout", "Print log messages to stdout.");
	cmdline.AddSwitch("r", "reset-config", "Resets config to default values.");

#ifdef CLIENT_GUI
	cmdline.AddSwitch("s", "skip", "Skip connection dialog.");
#endif
#ifndef __WINDOWS__
	cmdline.AddSwitch("d",
		"disable-fatal",
		"Don't catch fatal exceptions or block exit on assertions "
		"(useful under systemd / watchdog scripts).");
	// Keep stdin open to run valgrind --gen_suppressions
	cmdline.AddSwitch("i", "enable-stdin", "Do not disable stdin.");
#endif

	cmdline.AddOption("t", "category", "Set category for passed ED2K links.", wxCMD_LINE_VAL_NUMBER);
	cmdline.AddParam(
		"ED2K link", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL | wxCMD_LINE_PARAM_MULTIPLE);

	// wx asserts in debug mode if there is a check for an option that wasn't added.
	// So we have to wrap around the same #ifdefs as above. >:(

	// Show help on --help or invalid commands
	if (cmdline.Parse()) {
		return false;
	} else if (cmdline.Found("help")) {
		cmdline.Usage();
		return false;
	}

	if (cmdline.Found("version")) {
		// This looks silly with logging macros that add a timestamp.
		printf("%s\n",
			(const char *)unicode2char(
				wxString(CFormat("%s (OS: %s)") % FullMuleVersion % OSType)));
		return false;
	}

	wxString autostart_arg;
	if (cmdline.Found("configure-autostart", &autostart_arg)) {
		autostart_arg.MakeLower();
		bool ok = false;
		bool enable = false;
		if (!ParseOnOff(autostart_arg, enable)) {
			fprintf(stderr,
				"configure-autostart expects 'on' or 'off' (got '%s')\n",
				(const char *)unicode2char(autostart_arg));
		} else if (enable) {
			ok = AutostartManager::Enable();
			printf(ok ? "autostart enabled\n" : "autostart enable FAILED\n");
		} else {
			ok = AutostartManager::Disable();
			printf(ok ? "autostart disabled\n" : "autostart disable FAILED\n");
		}
		// Exit either way: this flag is a one-shot toggle, not a "run aMule WITH autostart
		// enabled" combo. Returning false fails OnInit, so wxApp terminates cleanly; exit()
		// would skip the wx destructors.
		SetConfigureResult(ok);
		return false;
	}

	wxString protocols_arg;
	if (cmdline.Found("configure-protocols", &protocols_arg)) {
		protocols_arg.MakeLower();
		// Both the legacy bare on|off (applying to both schemes) and the
		// per-scheme ed2k:on|magnet:off form the Windows installer now uses.
		bool doEd2k = false, doMagnet = false;
		bool wantEnable = false;
		bool parsed = true;
		if (ParseOnOff(protocols_arg, wantEnable)) {
			doEd2k = doMagnet = true;
		} else if (protocols_arg == wxT("ed2k:on")) {
			doEd2k = true;
			wantEnable = true;
		} else if (protocols_arg == wxT("ed2k:off")) {
			doEd2k = true;
			wantEnable = false;
		} else if (protocols_arg == wxT("magnet:on")) {
			doMagnet = true;
			wantEnable = true;
		} else if (protocols_arg == wxT("magnet:off")) {
			doMagnet = true;
			wantEnable = false;
		} else {
			parsed = false;
		}
		if (!parsed) {
			fprintf(stderr,
				"configure-protocols expects 'on', 'off', 'ed2k:on', 'ed2k:off', "
				"'magnet:on' or 'magnet:off' (got '%s')\n",
				(const char *)unicode2char(protocols_arg));
			SetConfigureResult(false);
			return false;
		}
		bool ok = true;
		if (doEd2k) {
			ok &= (wantEnable ? ProtocolHandlerManager::Enable(HandlerTarget::Ed2kScheme)
					  : ProtocolHandlerManager::Disable(HandlerTarget::Ed2kScheme));
		}
		if (doMagnet) {
			ok &= (wantEnable ? ProtocolHandlerManager::Enable(HandlerTarget::MagnetScheme)
					  : ProtocolHandlerManager::Disable(HandlerTarget::MagnetScheme));
		}
		printf("%s: %s%s\n",
			ok ? (wantEnable ? "protocols enabled" : "protocols disabled")
			   : (wantEnable ? "protocols enable FAILED" : "protocols disable FAILED"),
			doEd2k ? "ed2k" : "",
			doMagnet ? (doEd2k ? ", magnet" : "magnet") : "");
		if (!ok && !wantEnable) {
			ExplainHandlerDisableFailure();
		}
		// Same one-shot exit semantics as --configure-autostart above.
		SetConfigureResult(ok);
		return false;
	}

	wxString fileassoc_arg;
	if (cmdline.Found("configure-file-assoc", &fileassoc_arg)) {
		fileassoc_arg.MakeLower();
		bool ok = false;
		bool enable = false;
		if (!ParseOnOff(fileassoc_arg, enable)) {
			fprintf(stderr,
				"configure-file-assoc expects 'on' or 'off' (got '%s')\n",
				(const char *)unicode2char(fileassoc_arg));
		} else if (enable) {
			ok = ProtocolHandlerManager::Enable(HandlerTarget::CollectionFile);
			printf(ok ? "file association enabled\n" : "file association enable FAILED\n");
		} else {
			ok = ProtocolHandlerManager::Disable(HandlerTarget::CollectionFile);
			printf(ok ? "file association disabled\n" : "file association disable FAILED\n");
			if (!ok) {
				ExplainHandlerDisableFailure();
			}
		}
		// Same one-shot exit semantics as --configure-autostart above.
		SetConfigureResult(ok);
		return false;
	}

	wxString configdir;
	if (cmdline.Found("config-dir", &configdir)) {
		wxFileName fn(configdir);
		fn.MakeAbsolute();
		configdir = fn.GetFullPath();
		if (configdir.Last() != wxFileName::GetPathSeparator()) {
			configdir += wxFileName::GetPathSeparator();
		}
		thePrefs::SetConfigDir(configdir);
	} else {
		thePrefs::SetConfigDir(/*OtherFunctions::*/ GetConfigDir(m_configFile));
	}

	// Left out on MSW: backtraces there are useless, because the context is
	// apparently lost somewhere in the try/catch.
#ifndef __WINDOWS__
	m_disableFatal = cmdline.Found("disable-fatal");
#if wxUSE_ON_FATAL_EXCEPTION
	if (!m_disableFatal) {
		wxHandleFatalExceptions(true);
	}
#endif
	// Armed whether or not wx's handlers are: --disable-fatal turns off the dialog and the
	// wx-caught signals, but a glibc heap abort still kills us silently, and that is the case
	// this exists to report. wx covers SIGSEGV/SIGBUS/SIGILL/SIGFPE and never SIGABRT or SIGTRAP.
	// After wxHandleFatalExceptions() above, so the SIGILL handler has wx's to chain into.
	InstallFatalAbortHandler();
	// The banner is written from a signal handler and cannot format anything, so the build is
	// recorded up front; without it a pasted report does not say which binary produced it.
	SetFatalAbortVersionLine((const char *)unicode2char(CFormat("%s on %s") % FullMuleVersion % OSType));
#endif

	theLogger.SetEnabledStdoutLog(cmdline.Found("log-stdout"));
#ifdef AMULE_DAEMON
	set_ec_pass_stdin = cmdline.Found("set-ec-pass-stdin");
	// main() does not fork for a one-shot run either.
	enable_daemon_fork = cmdline.Found("full-daemon") && !set_ec_pass_stdin;
	if (cmdline.Found("pid-file", &m_PidFile)) {
		if (wxFileExists(m_PidFile))
			wxRemoveFile(m_PidFile);
	}
#else
	enable_daemon_fork = false;

	// Default geometry of the GUI. Can be changed with a cmdline argument...
	if (cmdline.Found("geometry", &m_geometryString)) {
		m_geometryEnabled = true;
	}
#endif

	if (theLogger.IsEnabledStdoutLog()) {
		if (enable_daemon_fork) {
			AddLogLineNS(LOG_PRELOCALE(
				"Daemon will fork to background - log to stdout disabled")); // localization
											     // not active yet
			theLogger.SetEnabledStdoutLog(false);
		} else {
			AddLogLineNS(LOG_PRELOCALE("Logging to stdout enabled"));
		}
	}

	AddLogLineNS(LOG_PRELOCALE("Initialising ") + FullMuleVersion);

	// Ensure that "~/.aMule/" is accessible.
	CPath outDir;
	if (!CheckMuleDirectory("configuration", CPath(thePrefs::GetConfigDir()), "", outDir)) {
		return false;
	}

	if (cmdline.Found("reset-config")) {
		// Make a backup first.
		wxRemoveFile(thePrefs::GetConfigDir() + m_configFile + ".backup");
		wxRenameFile(thePrefs::GetConfigDir() + m_configFile,
			thePrefs::GetConfigDir() + m_configFile + ".backup");
		AddLogLineNS(CFormat(LOG_PRELOCALE("Your settings have been reset to default values.\nThe "
						   "old config file ") "has been saved as %s.backup\n") %
			     m_configFile);
	}

	size_t linksPassed = cmdline.GetParamCount(); // number of links from the command line
	// cppcheck-suppress variableScope
	int linksActuallyPassed = 0; // number of links that pass the syntax check
	if (linksPassed) {
		long catArg = 0;
		if (!cmdline.Found("t", &catArg)) {
			catArg = 0;
		}
		// wxCmdLineParser hands back a long; both consumers take an int.
		const int cat = static_cast<int>(catArg);

		// A browser starts one process per link. Without the lock, their rewrites of the
		// file overwrite each other and links drop silently.
		const wxString linksPath = thePrefs::GetConfigDir() + "ED2KLinks";
		CFileLock lock((const char *)unicode2char(linksPath));
		wxTextFile ed2kFile(linksPath);
		if (!ed2kFile.Exists()) {
			ed2kFile.Create();
		}
		if (ed2kFile.Open()) {
			for (size_t i = 0; i < linksPassed; i++) {
				const wxString param = cmdline.GetParam(i);

				// A .emulecollection argument stands for every link inside it,
				// which is what makes a file-manager double-click work where the
				// path arrives as an ordinary argument.
				wxArrayString expanded;
				const CollectionExpansion expansion =
					ExpandPassedCollection(param, expanded, cat);
				if (expansion == kCollectionFailed) {
					continue;
				}
				if (expansion == kCollectionExpanded) {
					for (size_t e = 0; e < expanded.GetCount(); ++e) {
						ed2kFile.AddLine(expanded[e]);
						linksActuallyPassed++;
					}
					continue;
				}

				wxString link;
				if (CheckPassedLink(param, link, cat)) {
					ed2kFile.AddLine(link);
					linksActuallyPassed++;
				}
			}
			ed2kFile.Write();
		} else {
			AddLogErrorCS(LOG_PRELOCALE("Failed to open 'ED2KLinks', cannot add links."));
		}
	}

	AddLogLineNS(LOG_PRELOCALE("Checking if there is an instance already running..."));

	m_singleInstance = new InstanceLock();
	wxString lockfile = IsRemoteGui() ? "muleLockRGUI" : "muleLock";
	// Recorded in the lock file so a later launch knows whether the holder has a window: amuled
	// shares muleLock with the monolithic GUI, and only one of the two can be brought to the
	// front.
	const wxString selfKind = IsDaemon() ? "amuled" : (IsRemoteGui() ? "amulegui" : "amule");
	InstanceLock::Result lockResult =
		m_singleInstance->Acquire(lockfile, thePrefs::GetConfigDir(), selfKind);
	// A running core would keep its old verifier and write it back on exit.
	if (set_ec_pass_stdin && lockResult == InstanceLock::LOCK_HELD) {
		AddLogErrorCS(CFormat(LOG_PRELOCALE("Cannot set the EC password: another aMule or amuled "
						    "uses %s. Stop it first.")) %
			      thePrefs::GetConfigDir());
		return false;
	}
	if (set_ec_pass_stdin && lockResult == InstanceLock::LOCK_ERROR) {
		AddLogErrorCS(CFormat(LOG_PRELOCALE("Cannot set the EC password: could not access the lock "
						    "file %s%s.")) %
			      thePrefs::GetConfigDir() % lockfile);
		return false;
	}
	if (lockResult == InstanceLock::LOCK_HELD) {
		// Neutral: something holds it, and WHAT holds it is decided below. Saying "an
		// instance is already running" here meant the log asserted it and then contradicted
		// itself two lines later.
		AddLogLineNS(
			CFormat(LOG_PRELOCALE("(lock file: %s%s)")) % thePrefs::GetConfigDir() % lockfile);
		if (linksPassed) {
			AddLogLineNS(CFormat(LOG_PRELOCALE("passed %d %s to it, finished")) %
				     linksActuallyPassed % (linksPassed == 1 ? "link" : "links"));
			// Nothing was handed over, so don't pull the running
			// instance to the front on account of a bad argument.
			if (linksActuallyPassed == 0) {
				return false;
			}
		}

		// The lock is held, but by what? Two holders have nothing to raise, and both used
		// to end the launch in silence.
		//
		// On POSIX any process can take a write lock on the file, so a backup or indexing
		// agent is indistinguishable from here; the pid aMule records tells them apart,
		// because a foreign holder never refreshes it. On Windows that cannot arise: only
		// aMule creates the named mutex, and the OS releases it when its owner dies. What
		// both share is amuled, which uses the same lock as the monolithic GUI and has no
		// window, so the raise below was always a no-op the user could not see.
		//
		// Deliberately conservative: anything not established counts as raisable, so the
		// only new dialog is one we are sure about, and a lock record with no kind line
		// (written by an older aMule) keeps the old behaviour exactly.
		const int holder = m_singleInstance->HolderPid();
		const wxString holderKind = m_singleInstance->HolderKind();
#ifdef __WINDOWS__
		const bool holderAlive = true;
#else
		// EPERM means the pid exists under another user, which is alive.
		const bool holderAlive = (holder <= 0) || (kill(holder, 0) == 0) || (errno == EPERM);
#endif
		const bool holderRaisable = holderKind != "amuled";
		if (holderAlive && !holderRaisable && linksActuallyPassed > 0) {
			// amuled reads ED2KLinks too, so the links are on their way. It has no window to
			// raise, and "aMule cannot start" would report a failure for a link that worked.
			AddLogLineNS(LOG_PRELOCALE("Links passed to the running aMule daemon."));
			return false;
		}
		if (!holderAlive || !holderRaisable) {
			const wxString lockPath = m_singleInstance->Path();
			wxString msg;
			if (!holderAlive) {
				AddLogErrorCS(CFormat(LOG_PRELOCALE(
						      "Lock file %s is held by another program, not "
						      "by a running aMule (recorded pid %d is gone).")) %
					      lockPath % holder);
				msg = CFormat(_("Another program is holding aMule's lock file:\n\n%s\n\nThat "
						"is not a running copy of aMule, so there is nothing to "
						"bring to the front. Close the other program, or delete "
						"the lock file while aMule is not running.")) %
				      lockPath;
			} else {
				AddLogErrorCS(CFormat(LOG_PRELOCALE("The aMule daemon (pid %d) holds %s; it "
								    "has no window to raise.")) %
					      holder % lockPath);
				msg = CFormat(_("The aMule daemon (amuled) is already running as process %d "
						"and is using this configuration.\n\nIt has no window to "
						"bring to the front. Connect to it with amuleGUI, or stop "
						"the daemon before starting aMule.")) %
				      holder;
			}
			theApp->ShowAlert(msg, _("aMule cannot start"), wxOK | wxICON_ERROR);
			// No raise request: nothing would act on it, and the line would sit in
			// ED2KLinks until some later start consumed it and raised itself.
			return false;
		}

		AddLogLineCS(
			CFormat(LOG_PRELOCALE("There is an instance of %s already running")) % m_appName);

		// The ED2K links file is the most secure way to communicate this. Raise the window
		// even when links were handed over: it matters most for a file-manager double-click
		// on a collection, where the links land in the running instance either way but
		// without this there is no visible response.
		const wxString linksPath = thePrefs::GetConfigDir() + "ED2KLinks";
		CFileLock lock((const char *)unicode2char(linksPath));
		wxTextFile ed2kFile(linksPath);
		if (!ed2kFile.Exists()) {
			ed2kFile.Create();
		}

		if (ed2kFile.Open()) {
			ed2kFile.AddLine("RAISE_DIALOG");
			ed2kFile.Write();

			AddLogLineNS(LOG_PRELOCALE("Raising current running instance."));
		} else {
			AddLogErrorCS(
				LOG_PRELOCALE("Failed to open 'ED2KFile', cannot signal running instance."));
		}

		return false;
	} else if (lockResult == InstanceLock::LOCK_ERROR) {
		AddLogWarningCS(CFormat(LOG_PRELOCALE("Could not access lock file (%s%s); continuing without "
						      "single-instance ") "protection.") %
				thePrefs::GetConfigDir() % lockfile);
	} else {
		AddLogLineNS(LOG_PRELOCALE("No other instances are running."));
	}

#ifndef __WINDOWS__
	if (!cmdline.Found("enable-stdin") && !set_ec_pass_stdin) {
		// The full daemon closes all std file-descriptors itself, so closing here
		// would instead close the first open file, which is the logfile below.
		if (!enable_daemon_fork) {
			close(0);
		}
	}
#endif

	// Create the CFG file and set it as the global config. CamuleFileConfig wraps every entry
	// and group lookup in an LC_CTYPE="C" scope so the case-insensitive sorted-array binary
	// searches are locale-deterministic. The initial parse below must run under the same scope
	// so the in-memory sort order matches what later Read / Write calls use -- otherwise a
	// session under a non-C locale silently accumulates duplicate key=value lines in
	// amule.conf.
	{
		CCtypeAsciiScope scope;
		wxConfig::Set(new CamuleFileConfig("", "", thePrefs::GetConfigDir() + m_configFile));
	}

#ifndef AMULE_DAEMON
	CamuleGuiBase::ApplyConfiguredAppearance();
#endif

	// The config holds the EC password, which is the credential itself rather than a verifier
	// -- anything that can read this file can drive the daemon. It is created with whatever the
	// umask allows, group-writable by default on Debian and Ubuntu. Tightened here rather than
	// at creation so existing configs are covered too; the .bak is a full copy and needs the
	// same.
	if (RestrictToOwner(CPath(thePrefs::GetConfigDir() + m_configFile))) {
		AddLogLineN(CFormat(_("Restricted permissions on %s to owner-only.")) % m_configFile);
	}
	RestrictToOwner(CPath(thePrefs::GetConfigDir() + m_configFile + ".bak"));

#ifdef CLIENT_GUI
	{
		const wxString remoteConf = thePrefs::GetConfigDir() + m_configFile;
		wxString error;
		const auto migration = ECClientPassword::MigrateRemoteConf(*wxConfigBase::Get(), error);
		if (migration == ECClientPassword::Migration::Conflict) {
			theApp->ShowAlert(ECClientPassword::RemoteConfConflictMessage(remoteConf, error),
				_("aMule cannot start"),
				wxOK | wxICON_ERROR);
			return false;
		}
		if (migration == ECClientPassword::Migration::Unsaved) {
			AddLogWarningC(ECClientPassword::RemoteConfUnsavedMessage(remoteConf));
		}
	}
#endif

	// The log path is resolved before the general preferences are loaded. Keep this startup-only
	// setting in the local config, including remote.conf for amulegui. A CLI override
	// applies to this run only and must not replace the saved value.
	wxString configuredLogPath;
	wxConfigBase::Get()->Read("/eMule/LogFilePath", &configuredLogPath, wxEmptyString);
	wxConfigBase::Get()->Write("/eMule/LogFilePath", configuredLogPath);
	wxString logPath = configuredLogPath;
	const bool logPathOverride = cmdline.Found("log-file", &logPath);
	if (!logPathOverride && logPath.IsEmpty()) {
		logPath = m_logFile;
	}
	wxFileName logFile(logPath);
	if (logPath.IsEmpty() || logFile.GetFullName().IsEmpty() ||
		!logFile.MakeAbsolute(thePrefs::GetConfigDir()) || wxDirExists(logFile.GetFullPath())) {
		return LogStartupError(
			CFormat("ERROR: invalid log file path '%s': expected a filename") % logPath);
	}
	m_logFile = logFile.GetFullPath();

	CPreferences::BuildItemList(thePrefs::GetConfigDir());
	CPreferences::LoadAllItems(wxConfigBase::Get());

#ifdef CLIENT_GUI
	m_skipConnectionDialog = cmdline.Found("skip");
#endif

	// An autostart entry pointing at a stale path (the AppImage / .app / install dir moved
	// since the toggle was enabled) is silently rewritten to the current canonical path. No-op
	// when no entry exists: disabling autostart is a deliberate choice.
	AutostartManager::SelfHealOnStartup();

	// Same for the link and collection handlers: rewrite a drifted path where
	// we are the current handler, no-op where we are not.
	ProtocolHandlerManager::SelfHealOnStartup();

	return true;
}

bool CamuleAppCommon::OpenLogFile()
{
	CPath logfileName(m_logFile);
	// A failed backup must not truncate the old log or stop the daemon on a
	// nearly full RAM disk. Keep the original and append the current session.
	const bool append = logfileName.FileExists() && !CPath::BackupFile(logfileName, ".bak");
	if (append) {
		const wxString warning =
			CFormat("WARNING: unable to back up log file '%s'; appending to the existing log") %
			m_logFile;
		fprintf(stderr, "%s\n", (const char *)warning.utf8_str());
		AddLogLineN(warning);
	}
	if (!theLogger.OpenLogfile(m_logFile, append)) {
		return LogStartupError(CFormat("ERROR: unable to open log file '%s': ensure its parent "
					       "directory exists and is writable") %
				       m_logFile);
	}
	ReportDaemonStartup(true);

	// Send the abort backtrace to the logfile, which is where EmergencyLog() already puts the
	// SIGSEGV report, so both crash kinds land in the same place. Not conditional on
	// --full-daemon: that mode points fd 0/1/2 at /dev/null, but a desktop-launched amule or
	// amulegui has no useful stderr either. Nothing is given up by arming it: stderrUsable
	// defaults to true, so a terminal still gets its copy.
	if (theLogger.CrashFd() >= 0) {
		SetFatalAbortRedirectFd(theLogger.CrashFd());
	}
	return true;
}

/**
 * A detailed description of the aMule version in use, including application name and wx
 * information.
 */
const wxString CamuleAppCommon::GetFullMuleVersion() const
{
	return GetMuleAppName() + " " + GetMuleVersion();
}

void CamuleAppCommon::OpenCollectionFiles(const wxArrayString &fileNames)
{
	wxArrayString links;

	for (size_t i = 0; i < fileNames.GetCount(); ++i) {
		wxArrayString expanded;
		// Category 0: the OS gives us no way to say which one, same as
		// a link clicked in a browser.
		if (ExpandPassedCollection(fileNames[i], expanded, 0) == kCollectionExpanded) {
			for (size_t e = 0; e < expanded.GetCount(); ++e) {
				links.Add(expanded[e]);
			}
		}
	}

	ProtocolHandler_QueueLinks(links);
}

CamuleAppCommon::CollectionExpansion CamuleAppCommon::ExpandPassedCollection(
	const wxString &in, wxArrayString &out, int cat)
{
	wxString path(in);

	// File managers hand over either a plain path or a file:// URL,
	// depending on the platform and on the .desktop Exec field in use.
	if (path.StartsWith("file://")) {
		const wxFileName fn = wxFileSystem::URLToFileName(path);
		path = fn.GetFullPath();
	}

	if (path.IsEmpty() || !wxFileName(path).GetExt().IsSameAs("emulecollection", false)) {
		return kNotACollection;
	}
	if (!wxFile::Exists(path)) {
		// The extension says collection, so a missing file is a real
		// error rather than something to retry as a link.
		AddLogWarningCS(CFormat(_("Collection file not found: %s")) % path);
		return kCollectionFailed;
	}

	CMuleCollection collection;
	if (!collection.Open(path)) {
		AddLogWarningCS(CFormat(_("Invalid or empty collection file: %s")) % path);
		return kCollectionFailed;
	}

	unsigned skipped = 0;
	for (size_t i = 0; i < collection.size(); ++i) {
		// eMule stores collection strings as UTF-8. Fall back to raw bytes rather
		// than dropping the entry, since FromUTF8 yields empty on invalid input.
		wxString link = wxString::FromUTF8(collection[i].c_str());
		if (link.IsEmpty()) {
			link = wxString::From8BitData(collection[i].c_str());
		}

		// Route through CheckPassedLink so a collection link gets the same
		// validation, canonicalisation and category suffix as a command-line one.
		wxString checked;
		if (CheckPassedLink(link, checked, cat)) {
			out.Add(checked);
		} else {
			++skipped;
		}
	}

	if (out.IsEmpty()) {
		AddLogWarningCS(CFormat(_("No usable links in collection: %s")) % path);
		return kCollectionFailed;
	}
	if (skipped > 0) {
		AddLogWarningCS(CFormat(wxPLURAL("Skipped %u unusable link in collection: %s",
					"Skipped %u unusable links in collection: %s",
					skipped)) %
				skipped % path);
	}

	return kCollectionExpanded;
}

bool CamuleAppCommon::CheckPassedLink(const wxString &in, wxString &out, int cat)
{
	// Percent-encoded '|' delimiters are restored by CreateLinkFromUrl()
	// below, which every other entry point reaches too.
	wxString link(in);

	if (CMagnetURI::IsMagnet(link)) {
		link = CMagnetED2KConverter(link);
		if (link.empty()) {
			AddLogWarningCS(CFormat(_("Cannot convert magnet link to eD2k: %s")) % in);
			return false;
		}
	}

	try {
		CScopedPtr<CED2KLink> uri(CED2KLink::CreateLinkFromUrl(link));
		if (uri.get()->GetKind() == CED2KLink::kFile) {
			// The link as given: GetLink() re-emits only name, size and hash, dropping sources
			// and the part and AICH hashes. The reader takes a trailing ":<number>" as the
			// category, so one is always appended.
			out = link + CFormat(":%d") % cat;
		} else {
			out = uri.get()->GetLink();
		}
	} catch (const wxString &err) {
		AddLogErrorCS(CFormat(_("Invalid eD2k link \"%s\" - ERROR: %s")) % link % err);
		return false;
	}

	// Each link is one line of ED2KLinks: a line break inside one would forge more lines. Checked
	// on what is written, since GetLink() returns decoded text.
	if (out.find_first_of("\r\n") != wxString::npos) {
		AddLogErrorCS(
			CFormat(_("Invalid eD2k link \"%s\" - ERROR: %s")) % link % "line break in link");
		return false;
	}
	return true;
}

/**
 * Checks permissions on an aMule directory, creating it if needed.
 *
 * @param desc A description of the directory, used for error messages.
 * @param directory The directory in question.
 * @param alternative Tried instead if `directory` could not be created.
 * @param outDir Returns the used path.
 * @return False on error.
 */
bool CamuleAppCommon::CheckMuleDirectory(
	const wxString &desc, const CPath &directory, const wxString &alternative, CPath &outDir)
{
	wxString msg;

	if (directory.IsDir(CPath::readwritable)) {
		outDir = directory;
		return true;
	} else if (directory.DirExists()) {
		// Strings are not translated here because translation isn't up yet.
		msg = CFormat("Permissions on the %s directory too strict!\n"
			      "aMule cannot proceed. To fix this, you must set read/write/exec\n"
			      "permissions for the folder '%s'") %
		      desc % directory;
	} else if (CPath::MakeDir(directory)) {
		outDir = directory;
		return true;
	} else {
		msg << CFormat("Could not create the %s directory at '%s'.") % desc % directory;
	}

	const CPath fallback(alternative);
	if (fallback.IsOk() && (directory != fallback)) {
		msg << "\nAttempting to use default directory at location \n'" << alternative << "'.";
		if (theApp->ShowAlert(msg, "Error accessing directory.", wxICON_ERROR | wxOK | wxCANCEL) ==
			wxCANCEL) {
			outDir = CPath("");
			return false;
		}

		return CheckMuleDirectory(desc, fallback, "", outDir);
	}

	theApp->ShowAlert(msg, "Fatal error.", wxICON_ERROR | wxOK);
	outDir = CPath("");
	return false;
}
