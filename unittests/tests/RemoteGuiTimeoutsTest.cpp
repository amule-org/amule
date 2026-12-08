// This file is part of the aMule Project.
// Copyright (c) 2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include "RemoteGuiTimeouts.h"
#include <wx/fileconf.h>
#include <wx/sstream.h>

using namespace muleunit;

DECLARE_SIMPLE(RemoteGuiTimeouts)

TEST(RemoteGuiTimeouts, MissingSettingsPreserveDefaults)
{
	wxStringInputStream input("[EC]\nHost=example\nPasswordMD5=unchanged\n");
	wxFileConfig config(input);
	std::vector<wxString> invalid;
	const auto values = RemoteGuiTimeouts::Load(config, invalid);
	ASSERT_EQUALS(15000, values.connectMs);
	ASSERT_EQUALS(30000, values.replyMs);
	ASSERT_TRUE(invalid.empty());
	wxString host, password;
	ASSERT_TRUE(config.Read("/EC/Host", &host));
	ASSERT_TRUE(config.Read("/EC/PasswordMD5", &password));
	ASSERT_EQUALS(wxString("example"), host);
	ASSERT_EQUALS(wxString("unchanged"), password);
}

TEST(RemoteGuiTimeouts, LoadsIndependentSettings)
{
	wxStringInputStream input("[EC]\nConnectTimeoutSeconds=120\nReplyTimeoutSeconds=45\n");
	wxFileConfig config(input);
	std::vector<wxString> invalid;
	const auto values = RemoteGuiTimeouts::Load(config, invalid);
	ASSERT_EQUALS(120000, values.connectMs);
	ASSERT_EQUALS(45000, values.replyMs);
	ASSERT_TRUE(invalid.empty());
}

TEST(RemoteGuiTimeouts, InvalidSettingsUseIndividualDefaults)
{
	wxStringInputStream input("[EC]\nConnectTimeoutSeconds=120\nReplyTimeoutSeconds=120\n");
	wxFileConfig config(input);
	for (const auto *text : { "", "0", "-1", "2.5", "junk", "2147484", "999999999999999999" }) {
		config.Write(RemoteGuiTimeouts::ConnectKey, wxString::FromUTF8(text));
		config.Write(RemoteGuiTimeouts::ReplyKey, wxString::FromUTF8(text));
		std::vector<wxString> invalid;
		const auto values = RemoteGuiTimeouts::Load(config, invalid);
		ASSERT_EQUALS(15000, values.connectMs);
		ASSERT_EQUALS(30000, values.replyMs);
		ASSERT_EQUALS(static_cast<size_t>(2), invalid.size());
		ASSERT_EQUALS(wxString(RemoteGuiTimeouts::ConnectKey), invalid[0]);
		ASSERT_EQUALS(wxString(RemoteGuiTimeouts::ReplyKey), invalid[1]);
	}
	config.Write(RemoteGuiTimeouts::ConnectKey, "2147483");
	config.Write(RemoteGuiTimeouts::ReplyKey, "-1");
	std::vector<wxString> invalid;
	auto values = RemoteGuiTimeouts::Load(config, invalid);
	ASSERT_EQUALS(2147483000, values.connectMs);
	ASSERT_EQUALS(30000, values.replyMs);
	ASSERT_EQUALS(static_cast<size_t>(1), invalid.size());
	ASSERT_EQUALS(wxString(RemoteGuiTimeouts::ReplyKey), invalid[0]);
	config.Write(RemoteGuiTimeouts::ReplyKey, "1");
	invalid.clear();
	values = RemoteGuiTimeouts::Load(config, invalid);
	ASSERT_EQUALS(1000, values.replyMs);
	ASSERT_TRUE(invalid.empty());
}
