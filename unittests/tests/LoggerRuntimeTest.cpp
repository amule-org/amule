// This file is part of the aMule Project.
// Copyright (c) 2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <common/Macros.h>
#include "Logger.h"

#include <cstdio>
#include <cstdlib>
#include <thread>
#include <wx/init.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>

namespace
{
void Check(bool passed, const char *message)
{
	if (!passed) {
		std::fprintf(stderr, "%s\n", message);
		std::exit(1);
	}
}
} // namespace

int main()
{
	wxInitializer init;
	Check(init.IsOk(), "wx initialization failed");
	int constructed = 0;
	auto message = [&]() {
		++constructed;
		return wxString("runtime-category-test");
	};

	// Exercise the production macros, without MULEUNIT's no-op replacements.
	AddDebugLogLineN(logGeneral, message());
	AddDebugLogLineF(logGeneral, message());
	Check(constructed == 0, "disabled logging evaluated a message");

#ifndef LOGGER_CONSOLE_TEST
	theLogger.SetEnabled(logGeneral, true);
	Check(!theLogger.IsEnabled(logGeneral), "category bypassed the DEBUG level gate");
#endif
	theLogger.SetLogLevel(LogLevel::Debug);
	Check(theLogger.IsEnabled(logGeneral), "DEBUG did not enable the selected category");
	AddDebugLogLineN(logGeneral, message());
	AddDebugLogLineF(logGeneral, message());
	Check(constructed == 2, "enabled logging lost a message");

#ifndef LOGGER_CONSOLE_TEST
	Check(!theLogger.IsEnabled(logHasher), "unselected category was enabled");
	theLogger.SetEnabled(logGeneral, false);
	AddDebugLogLineN(logGeneral, message());
	Check(constructed == 2, "disabled category evaluated a message");
	theLogger.SetEnabled(logGeneral, true);
#endif
	theLogger.SetLogLevel(LogLevel::Info);
	AddDebugLogLineN(logGeneral, message());
	AddDebugLogLineF(logGeneral, message());
	Check(constructed == 2, "INFO evaluated a debug message");
	theLogger.SetLogLevel(LogLevel::Debug);
	Check(theLogger.IsEnabled(logGeneral), "level change lost the category selection");

	// Each macro must be a single statement, including in Release.
	bool outerElse = false;
	if (false)
		AddDebugLogLineN(logGeneral, message());
	else
		outerElse = true;
	Check(outerElse, "normal macro captured an outer else");
	bool fileOuterElse = false;
	if (false)
		AddDebugLogLineF(logGeneral, message());
	else
		fileOuterElse = true;
	Check(fileOuterElse, "file-only macro captured an outer else");

	Check(!theLogger.IsEnabled(logStandard), "standard pseudo-category was enabled");
	Check(!theLogger.IsEnabled(logCategoryCount), "invalid category was enabled");
	theLogger.SetLogLevel(LogLevel::Info);
	AddDebugLogLineC(logGeneral, message());
	AddLogLineN(message());
	Check(constructed == 4, "critical or ordinary logging was suppressed");
	AddLogWarningC("runtime-warning");
	AddLogErrorC("runtime-error");
	AddDebugLogWarningC(logGeneral, "runtime-debug-warning");
	AddDebugLogErrorC(logGeneral, "runtime-debug-error");

#ifndef LOGGER_CONSOLE_TEST
	const wxString log = theLogger.GetUnwrittenLog();
	// Debug builds put the source location between the header fields and the message.
	auto hasRecord = [&log](const wxString &flags, bool general) {
		wxStringTokenizer lines(log, "\n");
		while (lines.HasMoreTokens()) {
			const wxString line = lines.GetNextToken();
			if (line.Contains(flags + (general ? "[General] " : "")) &&
				line.Contains("[General] ") == general &&
				line.EndsWith("runtime-category-test")) {
				return true;
			}
		}
		return false;
	};
	Check(hasRecord("[log status=0 replay=1] ", true), "debug category name was lost");
	Check(hasRecord("[log status=0 replay=0] ", true), "file-only flags were lost");
	Check(hasRecord("[log status=1 replay=1] ", true), "critical flags were lost");
	Check(hasRecord("[log status=0 replay=1] ", false), "normal flags were lost");
	Check(theLogger.GetDebugCategory(logGeneral).IsEnabled(), "INFO cleared the selection");
	// C lines keep the status-bar flag whatever their severity.
	auto hasLevel = [&log](const wxString &header, const wxString &message) {
		wxStringTokenizer lines(log, "\n");
		while (lines.HasMoreTokens()) {
			const wxString line = lines.GetNextToken();
			if (line.Contains(header) && line.EndsWith(message)) {
				return true;
			}
		}
		return false;
	};
	Check(hasLevel(" WARN  [log status=1 replay=1] ", "runtime-warning"), "warning level was lost");
	Check(hasLevel(" ERROR [log status=1 replay=1] ", "runtime-error"), "error level was lost");
	Check(hasLevel(" WARN  [log status=1 replay=1] [General] ", "runtime-debug-warning"),
		"debug warning level was lost");
	Check(hasLevel(" ERROR [log status=1 replay=1] [General] ", "runtime-debug-error"),
		"debug error level was lost");
	Check(hasLevel(" INFO  [log status=1 replay=1] [General] ", "runtime-category-test"),
		"plain critical line is no longer INFO");

	// The threshold drops lower severities, except status-bar lines.
	theLogger.SetLogLevel(LogLevel::Warning);
	Check(!theLogger.IsEnabled(logGeneral), "a category stayed enabled above DEBUG");
	AddLogLineN("threshold-info");
	theLogger.Log(LogLevel::Warning, "", "threshold-warning");
	AddLogLineC("threshold-status-info");
	theLogger.SetLogLevel(LogLevel::Error);
	theLogger.Log(LogLevel::Warning, "", "threshold-error-drops-warning");
	theLogger.Log(LogLevel::Error, "", "threshold-error");
	theLogger.SetLogLevel(LogLevel::Info);
	const wxString filtered = theLogger.GetUnwrittenLog();
	Check(!filtered.Contains("threshold-info"), "WARN wrote an INFO line");
	Check(filtered.Contains("threshold-warning"), "WARN dropped a WARN line");
	Check(filtered.Contains("threshold-status-info"), "WARN dropped a status-bar line");
	Check(!filtered.Contains("threshold-error-drops-warning"), "ERROR wrote a WARN line");
	Check(filtered.Contains("threshold-error"), "ERROR dropped an ERROR line");

	const wxString path = wxFileName::CreateTempFileName("amule-runtime-log");
	Check(theLogger.OpenLogfile(path), "could not open a temporary logfile");
	theLogger.SetLogLevel(LogLevel::Debug);
	AddDebugLogLineN(logGeneral, "runtime-visible");
	AddDebugLogLineF(logGeneral, "runtime-hidden");
	theLogger.SetVerboseLogfile(true);
	AddDebugLogLineN(logGeneral, "runtime-routed");
	{
		CLoggerAccess access;
		wxString replay, line;
		while (access.GetString(line)) {
			replay += line;
		}
		Check(replay.Contains("runtime-visible"), "EC replay lost a visible message");
		Check(!replay.Contains("runtime-hidden"), "EC replay included a file-only message");
		Check(!replay.Contains("runtime-routed"), "logfile preference did not route a message");
	}
	theLogger.CloseLogfile();
	wxRemoveFile(path);

	// Main-thread preference changes may race with workers emitting debug messages.
	theLogger.SetVerboseLogfile(false);
	theLogger.SetEnabled(logGeneral, true);
	theLogger.SetLogLevel(LogLevel::Debug);
	std::atomic<bool> started{ false };
	std::thread reader([&]() {
		AddDebugLogLineF(logGeneral, "runtime-worker");
		started.store(true, std::memory_order_release);
		for (int i = 0; i < 1000; ++i) {
			AddDebugLogLineF(logGeneral, "runtime-worker");
		}
	});
	while (!started.load(std::memory_order_acquire)) {
		std::this_thread::yield();
	}
	for (int i = 0; i < 1000; ++i) {
		theLogger.SetEnabled(logGeneral, (i & 1) != 0);
		theLogger.SetLogLevel((i & 2) != 0 ? LogLevel::Debug : LogLevel::Info);
		theLogger.SetVerboseLogfile((i & 4) != 0);
	}
	reader.join();
	Check(theLogger.GetUnwrittenLog().Contains("runtime-worker"), "worker logging lost its message");
#endif
	std::puts("Runtime logging checks passed");
}
