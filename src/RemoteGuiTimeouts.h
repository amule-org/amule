// This file is part of the aMule Project.
// Copyright (c) 2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#ifndef REMOTE_GUI_TIMEOUTS_H
#define REMOTE_GUI_TIMEOUTS_H

#include <wx/config.h>

#include <limits>
#include <vector>

namespace RemoteGuiTimeouts
{
constexpr int DefaultConnectMs = 15000;
constexpr int DefaultReplyMs = 30000;
constexpr const char *ConnectKey = "/EC/ConnectTimeoutSeconds";
constexpr const char *ReplyKey = "/EC/ReplyTimeoutSeconds";

struct Values
{
	int connectMs = DefaultConnectMs;
	int replyMs = DefaultReplyMs;
};

inline int Read(wxConfigBase &config, const wxString &key, int defaultMs, std::vector<wxString> &invalid)
{
	wxString text;
	if (!config.Read(key, &text)) {
		return defaultMs;
	}

	const int maxSeconds = std::numeric_limits<int>::max() / 1000;
	int seconds = 0;
	bool valid = !text.IsEmpty();
	for (const wxUniChar ch : text) {
		if (ch < '0' || ch > '9') {
			valid = false;
			break;
		}
		const int digit = static_cast<int>(ch.GetValue() - '0');
		if (seconds > (maxSeconds - digit) / 10) {
			valid = false;
			break;
		}
		seconds = seconds * 10 + digit;
	}
	if (!valid || seconds == 0) {
		invalid.push_back(key);
		return defaultMs;
	}
	return seconds * 1000;
}

inline Values Load(wxConfigBase &config, std::vector<wxString> &invalid)
{
	Values result;
	result.connectMs = Read(config, ConnectKey, DefaultConnectMs, invalid);
	result.replyMs = Read(config, ReplyKey, DefaultReplyMs, invalid);
	return result;
}
} // namespace RemoteGuiTimeouts

#endif
