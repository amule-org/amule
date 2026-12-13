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

#include "amule.h" // Interface declarations.
#include "libs/ec/cpp/ECSRP.h"

#include <include/common/EventIDs.h>

#include "config.h" // Needed for HAVE_SYS_RESOURCE_H, etc

// Include the necessary headers for select(2), properly guarded
#if defined HAVE_SYS_SELECT_H && !defined __IRIX__
#include <sys/select.h>
#else
#ifdef HAVE_SYS_TIME_H
#include <sys/time.h>
#endif
#ifdef HAVE_SYS_TYPES_H
#include <sys/types.h>
#endif
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#endif

#ifndef __WINDOWS__
#include <cerrno>
#include <cstdio>  // fprintf() for the pre-wxEntry "forking to background" notice
#include <cstring> // strcmp() for the pre-wxEntry daemon-flag scan
#include <fcntl.h> // open()/O_RDWR for the early daemonize fork
#endif

#include <wx/utils.h>

#include <common/LocaleInit.h>  // Needed for aMuleInitLocale()
#include "Preferences.h"        // Needed for CPreferences
#include "PartFile.h"           // Needed for CPartFile
#include "PartFileHashThread.h" // Needed for EVT_PARTFILE_HASH_RESULT
#include "Logger.h"
#ifdef __APPLE__
#include "MacBackgroundOnly_mac.h"
#endif
#include <common/Format.h>
#include "InternalEvents.h" // Needed for wxEVT_*
#include "ThreadTasks.h"
#include "MuleGUIEvent.h" // Needed for EVT_MULE_NOTIFY
#include "Timer.h"        // Needed for EVT_MULE_TIMER

#include "ClientUDPSocket.h" // Do_not_auto_remove (forward declaration not enough)
#include "ListenSocket.h"    // Do_not_auto_remove (forward declaration not enough)

#ifdef HAVE_SYS_RESOURCE_H
#include <sys/resource.h> // Do_not_auto_remove
#endif

#ifndef __WINDOWS__
#ifdef HAVE_SYS_WAIT_H
#include <sys/wait.h> // Do_not_auto_remove
#endif
#include <wx/ffile.h>
#endif

wxBEGIN_EVENT_TABLE(CamuleDaemonApp, wxAppConsole)

	// Socket timer (TCP)
	EVT_MULE_TIMER(ID_SERVER_RETRY_TIMER_EVENT, CamuleDaemonApp::OnTCPTimer)

	// Core timer
	EVT_MULE_TIMER(ID_CORE_TIMER_EVENT, CamuleDaemonApp::OnCoreTimer)
	EVT_MULE_TIMER(ID_QUIC_TIMER_EVENT, CamuleDaemonApp::OnQuicTimer)
	EVT_MULE_TIMER(ID_PUNCH_TIMER_EVENT, CamuleDaemonApp::OnPunchTimer)

	EVT_MULE_NOTIFY(CamuleDaemonApp::OnNotifyEvent)

	// Async dns handling
	EVT_MULE_INTERNAL(wxEVT_CORE_UDP_DNS_DONE, -1, CamuleDaemonApp::OnUDPDnsDone)

	EVT_MULE_INTERNAL(wxEVT_CORE_SOURCE_DNS_DONE, -1, CamuleDaemonApp::OnSourceDnsDone)

	EVT_MULE_INTERNAL(wxEVT_CORE_SERVER_DNS_DONE, -1, CamuleDaemonApp::OnServerDnsDone)

	// Hash ended notifier
	EVT_MULE_HASHING(CamuleDaemonApp::OnFinishedHashing)
	EVT_MULE_HASHING_DRAINED(CamuleDaemonApp::OnHashingDrained)
	EVT_MULE_AICH_HASHING(CamuleDaemonApp::OnFinishedAICHHashing)

	// MediaProbe (#140) -- attaches media tags on the main thread.
	EVT_MULE_MEDIA_PROBE(CamuleDaemonApp::OnMediaProbeFinished)

	// Verify Local Data -- records the check's result on the main thread.
	EVT_MULE_VERIFY_LOCAL_DATA(CamuleDaemonApp::OnVerifyLocalDataFinished)

	// CPartFileHashThread per-part result
	EVT_PARTFILE_HASH_RESULT(CamuleDaemonApp::OnPartFileHashResult)

	// File completion ended notifier
	EVT_MULE_FILE_COMPLETED(CamuleDaemonApp::OnFinishedCompletion)

	// HTTPDownload finished
	EVT_MULE_INTERNAL(wxEVT_CORE_FINISHED_HTTP_DOWNLOAD, -1, CamuleDaemonApp::OnFinishedHTTPDownload)

	// Disk space preallocation finished
	EVT_MULE_ALLOC_FINISHED(CamuleDaemonApp::OnFinishedAllocation)
wxEND_EVENT_TABLE()

CamuleDaemonApp::CamuleDaemonApp()
{
	theApp = this;
}

IMPLEMENT_APP_NO_MAIN(CamuleDaemonApp)

#ifndef __WINDOWS__
// amuled's `-f`/`--full-daemon` must daemonize BEFORE wxEntry() initialises wxWidgets. On macOS wx
// links the Cocoa core, which spins up framework threads during app init; forking AFTER that and
// then calling into ObjC from the child -- the FSEvents run-loop pump, the version-check HTTP
// fetch, Kad startup -- trips the ObjC fork-safety guard and aborts or spins at 100% CPU. Forking
// first lets Cocoa initialise fresh in the child, and is harmless on Linux/*BSD. Everything then
// runs in the child, so the worker threads constructed during OnInit() land in the daemon instead
// of being orphaned by a mid-init fork (#849). Windows never forks.
static bool AmuledWantsDaemonFork(int argc, char **argv)
{
	bool fork = false;
	for (int i = 1; i < argc; ++i) {
		if (strcmp(argv[i], "--") == 0) {
			break; // end-of-options marker
		}
		if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--full-daemon") == 0) {
			fork = true;
		}
		// The fork detaches stdin, which this one-shot run reads.
		if (strcmp(argv[i], "--set-ec-pass-stdin") == 0) {
			return false;
		}
	}
	return fork;
}

static void AmuledDaemonizeEarly()
{
	fprintf(stdout, "amuled: forking to background - see you\n");
	fflush(stdout);

	int startup[2];
	if (pipe(startup) != 0) {
		perror("amuled: cannot create startup pipe");
		_exit(1);
	}
	// Keep the writer outside stdio even if the launcher started with a closed
	// standard descriptor. An exec'd helper must not inherit this pipe end.
	if (startup[1] < 3) {
		const int moved = fcntl(startup[1], F_DUPFD, 3);
		if (moved < 0) {
			perror("amuled: cannot reserve startup descriptor");
			_exit(1);
		}
		close(startup[1]);
		startup[1] = moved;
	}
	if (fcntl(startup[1], F_SETFD, FD_CLOEXEC) < 0) {
		perror("amuled: cannot protect startup descriptor");
		_exit(1);
	}

	const pid_t pid = fork();
	if (pid < 0) {
		perror("amuled: cannot fork");
		_exit(1);
	}
	if (pid > 0) {
		close(startup[1]);
		char status;
		ssize_t count;
		do {
			count = read(startup[0], &status, 1);
		} while (count < 0 && errno == EINTR);
		if (count == 1 && status == 'S') {
			close(startup[0]);
			_exit(0);
		}
		if (count == 1 && status == 'E') {
			char message[512];
			while ((count = read(startup[0], message, sizeof(message))) != 0) {
				if (count < 0) {
					if (errno == EINTR) {
						continue;
					}
					break;
				}
				fwrite(message, 1, count, stderr);
			}
		} else {
			fputs("ERROR: daemon exited before reporting its log file startup result\n", stderr);
		}
		fflush(stderr);
		close(startup[0]);
		_exit(1);
	}

	close(startup[0]);
	CamuleAppCommon::SetDaemonStartupFd(startup[1]);
	signal(SIGPIPE, SIG_IGN);
	if (setsid() < 0) {
		CamuleAppCommon::ReportDaemonStartup(false, "ERROR: unable to detach daemon session");
		_exit(1);
	}
	const int fd = open("/dev/null", O_RDWR);
	if (fd < 0) {
		CamuleAppCommon::ReportDaemonStartup(false, "ERROR: unable to open /dev/null");
		_exit(1);
	}
	for (int i_fd = 0; i_fd < 3; ++i_fd) {
		if (dup2(fd, i_fd) < 0) {
			CamuleAppCommon::ReportDaemonStartup(false, "ERROR: unable to detach daemon stdio");
			_exit(1);
		}
	}
	if (fd > 2) {
		close(fd);
	}
}

#endif // !__WINDOWS__

#ifdef __WINDOWS__
int main()
#else
int main(int argc, char **argv)
#endif
{
#ifdef __WINDOWS__
	// Read the wide process command line: the CRT's narrow argv has already lost characters
	// outside the ANSI code page (#1910). wxWidgets handles parsing and argument lifetime.
	const int rc = wxEntry();
#else
	if (AmuledWantsDaemonFork(argc, argv)) {
		AmuledDaemonizeEarly();
	}
#ifdef __APPLE__
	// Transform only in the daemon process: the process transform starts framework threads,
	// and Cocoa cannot be initialized in a child forked from a multithreaded parent.
	MacDeclareBackgroundOnly();
#endif
	const int rc = wxEntry(argc, argv);
#endif
	// Startup stopped before InitCommon reported, for example because another instance holds
	// the config. Nothing reached a log file, so hand the launcher what was logged: it is what
	// a foreground run prints, reason included. A no-op once InitCommon has reported.
	const wxString unwritten = theLogger.GetUnwrittenLog().Strip(wxString::trailing);
	CamuleAppCommon::ReportDaemonStartup(false,
		unwritten.IsEmpty() ? "ERROR: amuled stopped during startup; run it without -f to see why"
				    : (const char *)unwritten.utf8_str());
	// wx before 3.2.7 cannot set the status of a --configure-* run, so it is applied here.
	const int configured = CamuleAppCommon::ConfigureExitCode();
	return configured >= 0 ? configured : rc;
}

#ifdef __WINDOWS__
// CTRL-C-Handler
// see http://msdn.microsoft.com/en-us/library/windows/desktop/ms685049%28v=vs.85%29.aspx
static BOOL CtrlHandler(DWORD fdwCtrlType)
{
	switch (fdwCtrlType) {
	case CTRL_C_EVENT:
	case CTRL_CLOSE_EVENT:
	case CTRL_BREAK_EVENT:
		AddDebugLogLineN(logStandard, "Received break event, exit main loop");
		theApp->ExitMainLoop();
		return TRUE;
		break;
	case CTRL_LOGOFF_EVENT:
	case CTRL_SHUTDOWN_EVENT:
	default:
		return FALSE;
		break;
	}
}

#endif // __WINDOWS__

int CamuleDaemonApp::OnRun()
{
	if (!thePrefs::AcceptExternalConnections()) {
		AddLogErrorCS(_(
			"ERROR: aMule daemon cannot be used when external connections are disabled. "
			"To enable External Connections, use either a normal aMule, run amuled once with "
			"the option --set-ec-pass-stdin or set the key \"AcceptExternalConnections\" to 1 in "
			"the file ~/.aMule/amule.conf"));
		return 0;
	} else if (!thePrefs::ECPasswordLoadError().IsEmpty()) {
		AddLogErrorCS(thePrefs::ECPasswordLoadError());
		return 1;
	} else if (thePrefs::ECPasswordVerifier().IsEmpty()) {
		AddLogErrorCS(
			_("ERROR: An EC password is required. Run amuled --set-ec-pass-stdin to set it."));
		return 0;
	}
	try {
		ECSRP::Verifier::Decode(std::string(thePrefs::ECPasswordVerifier().utf8_str()));
	} catch (const std::exception &) {
		AddLogErrorCS(_(
			"ERROR: Invalid ECPasswordVerifier in amule.conf. Run amuled --set-ec-pass-stdin to "
			"set a new EC password."));
		return 1;
	}

#ifdef __WINDOWS__
	SetConsoleCtrlHandler((PHANDLER_ROUTINE)CtrlHandler, TRUE);
#endif // __WINDOWS__

	return wxApp::OnRun();
}

bool CamuleDaemonApp::OnInit()
{
	if (!CamuleApp::OnInit()) {
		return false;
	}
	AddLogLineNS(_("amuled: OnInit - starting timer"));
	core_timer = new CTimer(this, ID_CORE_TIMER_EVENT);
	core_timer->Start(CORE_TIMER_PERIOD);
	glob_prefs->GetCategory(0)->title = GetCatTitle(thePrefs::GetAllcatFilter());
	glob_prefs->GetCategory(0)->path = thePrefs::GetIncomingDir();

	return true;
}

int CamuleDaemonApp::InitGui(bool, wxString &)
{
#ifndef __WINDOWS__
	if (!enable_daemon_fork) {
		return 0;
	}
	// The fork+setsid+stdio detach happens before wxEntry() now (see main() above), so this
	// runs in the daemon child. Silence the stdout log and drop the pid file with our own post-
	// setsid pid.
	theLogger.SetEnabledStdoutLog(false);
	if (!m_PidFile.IsEmpty()) {
		// A pid file with the daemon's pid, so any daemon-manager can manage the
		// process.
		wxString temp = CFormat("%d\n") % (int)getpid();
		wxFFile ff(m_PidFile, "w");
		if (!ff.Error()) {
			ff.Write(temp);
			ff.Close();
		} else {
			AddLogLineNS(_("Cannot Create Pid File"));
		}
	}
#endif
	return 0;
}

bool CamuleDaemonApp::Initialize(int &argc_, wxChar **argv_)
{
	if (!wxAppConsole::Initialize(argc_, argv_)) {
		return false;
	}

	// Pull LC_CTYPE etc. from the environment so unicode2char() emits real UTF-8 instead of
	// mangling non-ASCII bytes under the default "C" locale (see #203).
	aMuleInitLocale();

#ifdef __UNIX__
	wxString encName;
#if wxUSE_INTL
	// A non-default locale is taken to mean the user wants filenames in that locale too.
	encName = wxLocale::GetSystemEncodingName().Upper();

	// But don't consider ASCII in this case.
	if (!encName.empty()) {
		if (encName == "US-ASCII") {
			// This means US-ASCII when returned
			// from GetEncodingFromName().
			encName.clear();
		}
	}
#endif // wxUSE_INTL

	// in this case, UTF-8 is used by default.
	if (encName.empty()) {
		encName = "UTF-8";
	}

#ifdef __WXOSX__
	// macOS reports "Mac OS Roman" from GetSystemEncodingName() regardless of the user's
	// locale, but HFS+/APFS file names are always UTF-8. Encoding with Mac Roman turns U+00AA
	// into the single byte 0xAA, which the kernel rejects as invalid UTF-8 when the completed
	// file is opened, leaving non-ASCII downloads stuck in PS_ERROR. The GUI keeps wx's UTF-8
	// converter; force UTF-8 to match.
	encName = "UTF-8";
#endif

	static wxConvBrokenFileNames fileconv(encName);
	wxConvFileName = &fileconv;
#endif // __UNIX__

	return true;
}

int CamuleDaemonApp::OnExit()
{
	ShutDown();
	delete core_timer;
	return CamuleApp::OnExit();
}

int CamuleDaemonApp::ShowAlert(
	const wxString &msg, const wxString &title, int flags, wxWindow *WXUNUSED(parent))
{
	if (flags & wxICON_ERROR) {
		AddLogErrorCS(wxString(CFormat(_("ERROR: %s")) % title) + " " + msg);
	} else {
		AddLogLineCS(title + " " + msg);
	}

	return 0; // That's neither yes nor no, ok, cancel
}

// File_checked_for_headers
