//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2011 Angel Vidal ( kry@amule.org )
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

#include "config.h" // Needed for VERSION
#include "TextClient.h"
#include "LogText.h"

#include "SearchProgressReport.h"

#ifndef __WINDOWS__
#include <unistd.h> // Do_not_auto_remove
#endif

//-------------------------------------------------------------------

//-------------------------------------------------------------------

#include <ec/cpp/ECSpecialTags.h>

#include <wx/tokenzr.h>

#include <limits> // Needed for std::numeric_limits
#include <memory> // Needed for std::unique_ptr

#include <common/Format.h>          // Needed for CFormat
#include <common/StringFunctions.h> // Needed for RestoreEncodedPipes
#include "OtherFunctions.h"
#include "Constants.h"   // Needed for Priority Levels
#include "DataToText.h"  // Needed for PriorityToStr, IPv6AdvertisingStateToText
#include "MuleVersion.h" // Needed for GetMuleVersion()

//-------------------------------------------------------------------

enum
{
	CMD_ID_STATUS,
	CMD_ID_RESUME,
	CMD_ID_PAUSE,
	CMD_ID_PRIORITY_LOW,
	CMD_ID_PRIORITY_NORMAL,
	CMD_ID_PRIORITY_HIGH,
	CMD_ID_PRIORITY_AUTO,
	CMD_ID_CANCEL,
	CMD_ID_CONNECT,
	CMD_ID_CONNECT_ED2K,
	CMD_ID_CONNECT_KAD,
	CMD_ID_DISCONNECT,
	CMD_ID_DISCONNECT_ED2K,
	CMD_ID_DISCONNECT_KAD,
	CMD_ID_RELOAD_SHARED,
	CMD_ID_RELOAD_IPFILTER_LOCAL,
	CMD_ID_RELOAD_IPFILTER_NET,
	CMD_ID_SET_IPFILTER_ON,
	CMD_ID_SET_IPFILTER_OFF,
	CMD_ID_SET_IPFILTER_CLIENTS_ON,
	CMD_ID_SET_IPFILTER_CLIENTS_OFF,
	CMD_ID_SET_IPFILTER_SERVERS_ON,
	CMD_ID_SET_IPFILTER_SERVERS_OFF,
	CMD_ID_SET_IPFILTER_LEVEL,
	CMD_ID_GET_IPFILTER,
	CMD_ID_GET_IPFILTER_STATE,
	CMD_ID_GET_IPFILTER_STATE_CLIENTS,
	CMD_ID_GET_IPFILTER_STATE_SERVERS,
	CMD_ID_GET_IPFILTER_LEVEL,
	CMD_ID_SHOW_UL,
	CMD_ID_SHOW_DL,
	CMD_ID_SHOW_LOG,
	CMD_ID_SHOW_SERVERS,
	CMD_ID_SHOW_SHARED,
	CMD_ID_RESET_LOG,
	CMD_ID_SHUTDOWN,
	CMD_ID_ADDLINK,
	CMD_ID_SET_BWLIMIT_UP,
	CMD_ID_SET_BWLIMIT_DOWN,
	CMD_ID_GET_BWLIMITS,
	CMD_ID_SET_ENDGAME,
	CMD_ID_GET_ENDGAME,
	CMD_ID_STATTREE,
	CMD_ID_SEARCH,
	CMD_ID_SEARCH_ALL,
	CMD_ID_SEARCH_GLOBAL,
	CMD_ID_SEARCH_LOCAL,
	CMD_ID_SEARCH_KAD,
	CMD_ID_SEARCH_RESULTS,
	CMD_ID_SEARCH_PROGRESS,
	CMD_ID_SEARCH_LIST,
	CMD_ID_SEARCH_STOP,
	CMD_ID_SEARCH_MORE,
	CMD_ID_DOWNLOAD,
	// IDs for deprecated commands
	CMD_ID_SET_IPFILTER

};

SearchFile::SearchFile(const CEC_SearchFile_Tag *tag)
: nHash(tag->FileHash())
{
	sHash = nHash.Encode();
	sFileName = tag->FileName();
	lFileSize = tag->SizeFull();
	lSourceCount = tag->SourceCount();
	bPresent = tag->AlreadyHave();
}

// Parse a size string like "100M", "1G", "512K", "12345" (bytes by default). Suffixes are case-
// insensitive and binary (K=1024, M=1024*1024, G=1024*1024*1024). True on success.
static bool ParseSizeWithSuffix(const wxString &s, uint64 &out)
{
	if (s.IsEmpty()) {
		return false;
	}
	wxString digits = s;
	uint64 multiplier = 1;
	const wxUniChar last = s.Last();
	if (!wxIsdigit(last)) {
		switch (static_cast<int>(wxTolower(last))) {
		case 'k':
			multiplier = 1024ULL;
			break;
		case 'm':
			multiplier = 1024ULL * 1024;
			break;
		case 'g':
			multiplier = 1024ULL * 1024 * 1024;
			break;
		case 'b':
			multiplier = 1;
			break;
		default:
			return false;
		}
		digits = s.Left(s.length() - 1);
	}
	unsigned long long n = 0;
	if (!digits.ToULongLong(&n)) {
		return false;
	}
	out = static_cast<uint64>(n) * multiplier;
	return true;
}

// Decimal unsigned values only: signs, fractions and overflow are not search IDs or limits.
static bool ParseSearchNumber(const wxString &text, uint64 maximum, uint64 &value)
{
	unsigned long long parsed = 0;
	if (text.empty() || text.find_first_not_of("0123456789") != wxString::npos ||
		!text.ToULongLong(&parsed) || parsed > maximum) {
		return false;
	}
	value = parsed;
	return true;
}

// Consume a quoted media value from the original text, without normalizing its whitespace.
static bool ReadSearchText(wxStringTokenizer &tokens, wxString &value)
{
	wxString tail = tokens.GetString();
	tail.Trim(false);
	if (tail.empty() || tail.StartsWith("--")) {
		return false;
	}
	if (tail.StartsWith("\"") || tail.StartsWith("'")) {
		const size_t end = tail.find(tail[0], 1);
		if (end == wxString::npos || (end + 1 < tail.size() && !wxIsspace(tail[end + 1]))) {
			return false;
		}
		value = tail.Mid(1, end - 1);
		tokens.SetString(tail.Mid(end + 1), " \t\r\n");
	} else {
		value = tokens.GetNextToken();
	}
	return true;
}

// Strip search filter flags from `args`, leaving the search keywords. Media text values may
// be quoted; other flags take exactly one whitespace-separated value. Unknown
// tokens stay part of the query, joined by single spaces in input order. False if a flag is missing
// its value or a value fails to parse, in which case the outputs are undefined.
static bool ParseSearchFilters(wxString &args,
	wxString &type,
	wxString &extension,
	uint32 &avail,
	uint64 &min_size,
	uint64 &max_size,
	CSearchMetadata &metadata)
{
	type.Clear();
	extension.Clear();
	avail = 0;
	min_size = 0;
	max_size = 0;
	metadata = CSearchMetadata();

	wxString remaining;
	wxStringTokenizer tok(args, wxT(" \t\r\n"));
	bool inPhrase = false;
	while (tok.HasMoreTokens()) {
		wxString t = tok.GetNextToken();
		// The search-expression parser owns double-quoted phrases, including phrases
		// inside parentheses. Their words cannot become command-line filter flags.
		if (inPhrase || t.Find('"') != wxNOT_FOUND) {
			for (const wxUniChar ch : t) {
				if (ch == '"')
					inPhrase = !inPhrase;
			}
			if (!remaining.empty())
				remaining += ' ';
			remaining += t;
			continue;
		}
		if (t == wxT("--type")) {
			if (!tok.HasMoreTokens())
				return false;
			type = tok.GetNextToken();
		} else if (t == wxT("--extension") || t == wxT("--ext")) {
			if (!tok.HasMoreTokens())
				return false;
			extension = tok.GetNextToken();
		} else if (t == wxT("--avail") || t == wxT("--availability")) {
			if (!tok.HasMoreTokens())
				return false;
			unsigned long n = 0;
			if (!tok.GetNextToken().ToULong(&n))
				return false;
			avail = static_cast<uint32>(n);
		} else if (t == wxT("--min-size")) {
			if (!tok.HasMoreTokens())
				return false;
			if (!ParseSizeWithSuffix(tok.GetNextToken(), min_size))
				return false;
		} else if (t == wxT("--max-size")) {
			if (!tok.HasMoreTokens())
				return false;
			if (!ParseSizeWithSuffix(tok.GetNextToken(), max_size))
				return false;
		} else if (t == "--min-bitrate" || t == "--min-duration") {
			if (!tok.HasMoreTokens()) {
				return false;
			}
			const bool bitrate = t == "--min-bitrate";
			if (!ParseSearchNumber(tok.GetNextToken(),
				    bitrate ? SEARCH_MAX_MIN_BITRATE_KBPS : SEARCH_MAX_MIN_DURATION_SECONDS,
				    bitrate ? metadata.minBitrateKbps : metadata.minLength)) {
				return false;
			}
		} else if (t == "--codec" || t == "--title" || t == "--album" || t == "--artist") {
			wxString value;
			if (!ReadSearchText(tok, value)) {
				return false;
			}
			if (t == "--codec")
				metadata.codec = value;
			else if (t == "--title")
				metadata.title = value;
			else if (t == "--album")
				metadata.album = value;
			else
				metadata.artist = value;
		} else {
			if (!remaining.IsEmpty()) {
				remaining += wxT(' ');
			}
			remaining += t;
		}
	}

	args = remaining;
	return true;
}

//-------------------------------------------------------------------
IMPLEMENT_APP(CamulecmdApp)
//-------------------------------------------------------------------

void CamulecmdApp::OnInitCmdLine(wxCmdLineParser &parser)
{
	CaMuleExternalConnector::OnInitCmdLine(parser, "amulecmd");
	parser.AddOption("c",
		"command",
		_("Execute <str> and exit."),
		wxCMD_LINE_VAL_STRING,
		wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddSwitch("",
		"space-separated",
		_("Separate list fields with spaces, as before, instead of tabs."),
		wxCMD_LINE_PARAM_OPTIONAL);
}

bool CamulecmdApp::OnCmdLineParsed(wxCmdLineParser &parser)
{
	m_spaceSeparated = parser.Found("space-separated");
	m_HasCmdOnCmdLine = parser.Found("command", &m_CmdString);
	if (m_CmdString.Lower().StartsWith("help")) {
		OnInitCommandSet();
		printf("%s %s\n", m_appname, (const char *)unicode2char(GetMuleVersion()));
		Parse_Command(m_CmdString);
		exit(0);
	}
	m_interactive = !m_HasCmdOnCmdLine;
	return CaMuleExternalConnector::OnCmdLineParsed(parser);
}

void CamulecmdApp::TextShell(const wxString &prompt)
{
	if (m_HasCmdOnCmdLine)
		Parse_Command(m_CmdString);
	else
		CaMuleExternalConnector::TextShell(prompt);
}

int CamulecmdApp::ProcessCommand(int CmdId)
{
	wxString args = GetCmdArgs();
	CECPacket *request = 0;
	std::list<CECPacket *> request_list;
	int tmp_int = 0;
	EC_SEARCH_TYPE search_type = EC_SEARCH_KAD;

	// Implementation of the deprecated command 'SetIPFilter'.
	if (CmdId == CMD_ID_SET_IPFILTER) {
		if (!args.IsEmpty()) {
			if (args.IsSameAs("ON", false)) {
				CmdId = CMD_ID_SET_IPFILTER_ON;
			} else if (args.IsSameAs("OFF", false)) {
				CmdId = CMD_ID_SET_IPFILTER_OFF;
			} else {
				return CMD_ERR_INVALID_ARG;
			}
		} else {
			CmdId = CMD_ID_GET_IPFILTER_STATE;
		}
	}

	switch (CmdId) {
	case CMD_ID_STATUS:
		request_list.push_back(new CECPacket(EC_OP_STAT_REQ, EC_DETAIL_CMD));
		break;

	case CMD_ID_SHUTDOWN:
		request_list.push_back(new CECPacket(EC_OP_SHUTDOWN));
		break;

	case CMD_ID_CONNECT:
		if (!args.IsEmpty()) {
			unsigned int ip[4];
			unsigned int port;
			// Not much we can do against this unicode2char.
			int result = sscanf(unicode2char(args),
				"%3d.%3d.%3d.%3d:%5d",
				&ip[0],
				&ip[1],
				&ip[2],
				&ip[3],
				&port);
			if (result != 5) {
				// Try to resolve DNS -- good for dynamic IP servers
				wxString serverName(args.BeforeFirst(':'));
				long lPort;
				bool ok = args.AfterFirst(':').ToLong(&lPort);
				port = (unsigned int)lPort;
				amuleIPV4Address a;
				a.Hostname(serverName);
				a.Service(port);
				result = sscanf(unicode2char(a.IPAddress()),
					"%3d.%3d.%3d.%3d",
					&ip[0],
					&ip[1],
					&ip[2],
					&ip[3]);
				if (serverName.IsEmpty() || !ok || (result != 4)) {
					Show(_("Invalid IP format. Use xxx.xxx.xxx.xxx:xxxx\n"));
					return 0;
				}
			}
			EC_IPv4_t addr;
			addr.m_ip[0] = ip[0];
			addr.m_ip[1] = ip[1];
			addr.m_ip[2] = ip[2];
			addr.m_ip[3] = ip[3];
			addr.m_port = port;
			request = new CECPacket(EC_OP_SERVER_CONNECT);
			request->AddTag(CECTag(EC_TAG_SERVER, addr));
			request_list.push_back(request);
		} else {
			request_list.push_back(new CECPacket(EC_OP_CONNECT));
		}
		break;

	case CMD_ID_CONNECT_ED2K:
		request_list.push_back(new CECPacket(EC_OP_SERVER_CONNECT));
		break;

	case CMD_ID_CONNECT_KAD:
		request_list.push_back(new CECPacket(EC_OP_KAD_START));
		break;

	case CMD_ID_DISCONNECT:
		request_list.push_back(new CECPacket(EC_OP_DISCONNECT));
		break;

	case CMD_ID_DISCONNECT_ED2K:
		request_list.push_back(new CECPacket(EC_OP_SERVER_DISCONNECT));
		break;

	case CMD_ID_DISCONNECT_KAD:
		request_list.push_back(new CECPacket(EC_OP_KAD_STOP));
		break;

	case CMD_ID_RELOAD_SHARED:
		request_list.push_back(new CECPacket(EC_OP_SHAREDFILES_RELOAD));
		break;

	case CMD_ID_RELOAD_IPFILTER_LOCAL:
		request_list.push_back(new CECPacket(EC_OP_IPFILTER_RELOAD));
		break;

	case CMD_ID_RELOAD_IPFILTER_NET:
		request = new CECPacket(EC_OP_IPFILTER_UPDATE);
		request->AddTag(EC_TAG_STRING, args);
		request_list.push_back(request);
		break;

	case CMD_ID_SET_IPFILTER_ON:
	case CMD_ID_SET_IPFILTER_CLIENTS_ON:
	case CMD_ID_SET_IPFILTER_SERVERS_ON:
		tmp_int = 1;
	/* fall through */
	case CMD_ID_SET_IPFILTER_OFF:
	case CMD_ID_SET_IPFILTER_CLIENTS_OFF:
	case CMD_ID_SET_IPFILTER_SERVERS_OFF: {
		if (CmdId == CMD_ID_SET_IPFILTER_CLIENTS_ON || CmdId == CMD_ID_SET_IPFILTER_CLIENTS_OFF) {
			CmdId = CMD_ID_GET_IPFILTER_STATE_CLIENTS;
		} else if (CmdId == CMD_ID_SET_IPFILTER_SERVERS_ON ||
			   CmdId == CMD_ID_SET_IPFILTER_SERVERS_OFF) {
			CmdId = CMD_ID_GET_IPFILTER_STATE_SERVERS;
		} else {
			CmdId = CMD_ID_GET_IPFILTER_STATE;
		}

		request = new CECPacket(EC_OP_SET_PREFERENCES);
		CECEmptyTag prefs(EC_TAG_PREFS_SECURITY);
		if (CmdId != CMD_ID_GET_IPFILTER_STATE_SERVERS) {
			prefs.AddTag(CECTag(EC_TAG_IPFILTER_CLIENTS, (uint8)tmp_int));
		}
		if (CmdId != CMD_ID_GET_IPFILTER_STATE_CLIENTS) {
			prefs.AddTag(CECTag(EC_TAG_IPFILTER_SERVERS, (uint8)tmp_int));
		}
		request->AddTag(prefs);
		request_list.push_back(request);
	}
	/* fall through */
	case CMD_ID_GET_IPFILTER:
	case CMD_ID_GET_IPFILTER_STATE:
	case CMD_ID_GET_IPFILTER_STATE_CLIENTS:
	case CMD_ID_GET_IPFILTER_STATE_SERVERS:
		request = new CECPacket(EC_OP_GET_PREFERENCES);
		request->AddTag(CECTag(EC_TAG_SELECT_PREFS, (uint32)EC_PREFS_SECURITY));
		request_list.push_back(request);
		break;

	case CMD_ID_SET_IPFILTER_LEVEL:
		if (!args.IsEmpty()) // This 'if' must stay as long as we support the deprecated 'IPLevel'
				     // command.
		{
			unsigned long int level = 0;
			if (args.ToULong(&level) == true && level < 256) {
				request = new CECPacket(EC_OP_SET_PREFERENCES);
				CECEmptyTag prefs(EC_TAG_PREFS_SECURITY);
				prefs.AddTag(CECTag(EC_TAG_IPFILTER_LEVEL, (uint8)level));
				request->AddTag(prefs);
				request_list.push_back(request);
			} else {
				return CMD_ERR_INVALID_ARG;
			}
		}
		CmdId = CMD_ID_GET_IPFILTER_LEVEL;
	/* fall through */
	case CMD_ID_GET_IPFILTER_LEVEL:
		request = new CECPacket(EC_OP_GET_PREFERENCES);
		request->AddTag(CECTag(EC_TAG_SELECT_PREFS, (uint32)EC_PREFS_SECURITY));
		request_list.push_back(request);
		break;

	case CMD_ID_PAUSE:
	case CMD_ID_CANCEL:
	case CMD_ID_RESUME: {
		if (args.IsEmpty()) {
			Show(_("This command requires an argument. Valid arguments: 'all', filename, or a "
			       "number.\n"));
			return 0;
		} else {
			wxStringTokenizer argsTokenizer(args);
			wxString token;
			CMD4Hash hash;

			CECPacket request_all(EC_OP_GET_DLOAD_QUEUE, EC_DETAIL_CMD);
			const CECPacket *reply_all = SendRecvMsg_v2(&request_all);

			if (reply_all) {
				switch (CmdId) {
				case CMD_ID_PAUSE:
					request = new CECPacket(EC_OP_PARTFILE_PAUSE);
					break;
				case CMD_ID_CANCEL:
					request = new CECPacket(EC_OP_PARTFILE_DELETE);
					break;
				case CMD_ID_RESUME:
					request = new CECPacket(EC_OP_PARTFILE_RESUME);
					break;
				default:
					wxFAIL;
				}

				while (argsTokenizer.HasMoreTokens()) {
					token = argsTokenizer.GetNextToken();

					// "all" selects every file, so there is nothing more to add and the
					// loop can stop.
					if (token == "all") {
						for (CECPacket::const_iterator it = reply_all->begin();
							it != reply_all->end();
							++it) {
							const CEC_PartFile_Tag *tag =
								static_cast<const CEC_PartFile_Tag *>(&*it);
							request->AddTag(
								CECTag(EC_TAG_PARTFILE, tag->FileHash()));
						}
						break;
					} else if (hash.Decode(token.Trim(false).Trim(true))) {
						if (!hash.IsEmpty()) {
							Show(_("Processing by hash: ") + token + "\n");
							request->AddTag(CECTag(EC_TAG_PARTFILE, hash));
						}
					} else {
						for (CECPacket::const_iterator it = reply_all->begin();
							it != reply_all->end();
							++it) {
							const CEC_PartFile_Tag *tag =
								static_cast<const CEC_PartFile_Tag *>(&*it);
							wxString partmetname = tag->PartMetName();

							// We check for filename, XXX.pat.met, XXX.part, XXX
							if (tag->FileName() == token ||
								partmetname == token ||
								partmetname.Truncate(partmetname.Len() - 4) ==
									token ||
								partmetname.Truncate(partmetname.Len() - 5) ==
									token) {
								Show(_("Processing by filename: ") + token +
									"\n");
								request->AddTag(CECTag(
									EC_TAG_PARTFILE, tag->FileHash()));
							}
						}
					} // End of filename check else
				} // End of argument token loop

				request_list.push_back(request);

				delete reply_all;

			} // End of dl queue processing

		} // end of command processing
		break;
	}

	case CMD_ID_PRIORITY_LOW:
	case CMD_ID_PRIORITY_NORMAL:
	case CMD_ID_PRIORITY_HIGH:
	case CMD_ID_PRIORITY_AUTO:
		if (args.IsEmpty()) {
			Show(_("This command requires an argument. Valid arguments: a file hash.\n"));
			return 0;
		} else {
			CMD4Hash hash;
			if (hash.Decode(args.Trim(false).Trim(true))) {
				if (!hash.IsEmpty()) {
					request = new CECPacket(EC_OP_PARTFILE_PRIO_SET);
					CECTag hashtag(EC_TAG_PARTFILE, hash);
					switch (CmdId) {
					case CMD_ID_PRIORITY_LOW:
						hashtag.AddTag(CECTag(EC_TAG_PARTFILE_PRIO, (uint8)PR_LOW));
						break;
					case CMD_ID_PRIORITY_NORMAL:
						hashtag.AddTag(
							CECTag(EC_TAG_PARTFILE_PRIO, (uint8)PR_NORMAL));
						break;
					case CMD_ID_PRIORITY_HIGH:
						hashtag.AddTag(CECTag(EC_TAG_PARTFILE_PRIO, (uint8)PR_HIGH));
						break;
					case CMD_ID_PRIORITY_AUTO:
						hashtag.AddTag(CECTag(EC_TAG_PARTFILE_PRIO, (uint8)PR_AUTO));
						break;
					default:
						wxFAIL;
					}
					request->AddTag(hashtag);
					request_list.push_back(request);
				} else {
					Show(_("Not a valid number\n"));
					return 0;
				}
			} else {
				Show(_("Not a valid hash (length should be exactly 32 chars)\n"));
				return 0;
			}
		}
		break;

	case CMD_ID_SHOW_UL:
		request_list.push_back(new CECPacket(EC_OP_GET_ULOAD_QUEUE));
		break;

	case CMD_ID_SHOW_DL:
		request_list.push_back(new CECPacket(EC_OP_GET_DLOAD_QUEUE));
		break;

	case CMD_ID_SHOW_LOG:
		request_list.push_back(new CECPacket(EC_OP_GET_LOG));
		break;

	case CMD_ID_SHOW_SERVERS:
		request_list.push_back(new CECPacket(EC_OP_GET_SERVER_LIST, EC_DETAIL_CMD));
		break;

	case CMD_ID_SHOW_SHARED:
		request_list.push_back(new CECPacket(EC_OP_GET_SHARED_FILES));
		break;

	case CMD_ID_RESET_LOG:
		request_list.push_back(new CECPacket(EC_OP_RESET_LOG));
		break;

	case CMD_ID_ADDLINK:
		if (args.Left(7).IsSameAs("ed2k://", false)) {
			// aMule doesn't like AICH links without |/| in front of h=
			if (args.Find("|h=") > -1 && args.Find("|/|h=") == -1) {
				args.Replace("|h=", "|/|h=");
			}
			// The daemon restores these itself, but amulecmd is routinely
			// pointed at an older one over EC, so repair before sending.
			args = RestoreEncodedPipes(args);
		}
		request = new CECPacket(EC_OP_ADD_LINK);
		request->AddTag(CECTag(EC_TAG_STRING, args));
		request_list.push_back(request);
		break;

	case CMD_ID_SET_BWLIMIT_UP:
		tmp_int = EC_TAG_CONN_MAX_UL - EC_TAG_CONN_MAX_DL;
	/* fall through */
	case CMD_ID_SET_BWLIMIT_DOWN:
		tmp_int += EC_TAG_CONN_MAX_DL;
		{
			unsigned long int limit;
			if (args.ToULong(&limit) && limit <= std::numeric_limits<uint32>::max()) {
				request = new CECPacket(EC_OP_SET_PREFERENCES);
				CECEmptyTag prefs(EC_TAG_PREFS_CONNECTIONS);
				prefs.AddTag(CECTag(tmp_int, static_cast<uint32>(limit)));
				request->AddTag(prefs);
				request_list.push_back(request);
			} else {
				return CMD_ERR_INVALID_ARG;
			}
		}
	/* fall through */
	case CMD_ID_GET_BWLIMITS:
		request = new CECPacket(EC_OP_GET_PREFERENCES);
		request->AddTag(CECTag(EC_TAG_SELECT_PREFS, (uint32)EC_PREFS_CONNECTIONS));
		request_list.push_back(request);
		break;
	case CMD_ID_SET_ENDGAME: {
		uint8 val = 2;
		if (args.IsSameAs("ON", false) || args.IsSameAs("1", false)) {
			val = 1;
		} else if (args.IsSameAs("OFF", false) || args.IsSameAs("0", false)) {
			val = 0;
		}
		if (val != 2) {
			request = new CECPacket(EC_OP_SET_PREFERENCES);
			CECEmptyTag prefs(EC_TAG_PREFS_FILES);
			prefs.AddTag(CECTag(EC_TAG_FILES_ENDGAME, val));
			request->AddTag(prefs);
			request_list.push_back(request);
		} else {
			return CMD_ERR_INVALID_ARG;
		}
	} break;
	case CMD_ID_GET_ENDGAME:
		request = new CECPacket(EC_OP_GET_PREFERENCES);
		request->AddTag(CECTag(EC_TAG_SELECT_PREFS, (uint32)EC_PREFS_FILES));
		request_list.push_back(request);
		break;

	case CMD_ID_STATTREE:
		request = new CECPacket(EC_OP_GET_STATSTREE);
		if (!args.IsEmpty()) {
			unsigned long int max_versions;
			if (args.ToULong(&max_versions)) {
				if (max_versions < 256) {
					request->AddTag(CECTag(EC_TAG_STATTREE_CAPPING, (uint8)max_versions));
				} else {
					delete request;
					return CMD_ERR_INVALID_ARG;
				}
			} else {
				delete request;
				return CMD_ERR_INVALID_ARG;
			}
		}
		request_list.push_back(request);
		break;
	case CMD_ID_SEARCH_ALL:
	case CMD_ID_SEARCH_GLOBAL:
	case CMD_ID_SEARCH_LOCAL:
	case CMD_ID_SEARCH_KAD:
		if (CmdId == CMD_ID_SEARCH_ALL) {
			if (!IsServerSearchAllActive()) {
				Show(_("The connected daemon does not support All searches.\n"));
				return CMD_ERR_INVALID_ARG;
			}
			search_type = EC_SEARCH_ALL;
		} else if (CmdId == CMD_ID_SEARCH_GLOBAL) {
			search_type = EC_SEARCH_GLOBAL;
		} else if (CmdId == CMD_ID_SEARCH_LOCAL) {
			search_type = EC_SEARCH_LOCAL;
		}
		if (!args.IsEmpty()) {
			wxString search = GetRawCmdArgs();
			wxString type;
			wxString extension;
			uint32 avail = 0;
			uint64 min_size = 0;
			uint64 max_size = 0;
			CSearchMetadata metadata;

			if (!ParseSearchFilters(
				    search, type, extension, avail, min_size, max_size, metadata)) {
				/* TRANSLATORS:
				   'help search' is a command to the program, do not translate it. */
				Show(_("Invalid search filter syntax.\nType 'help search' to get more "
				       "help.\n"));
				return CMD_ERR_INVALID_ARG;
			}
			if (search.IsEmpty()) {
				/* TRANSLATORS:
				   'help search' is a command to the program, do not translate it. */
				Show(_("No search keyword provided.\nType 'help search' to get more "
				       "help.\n"));
				return CMD_ERR_INVALID_ARG;
			}

			if ((metadata.minBitrateKbps || metadata.minLength || !metadata.codec.empty() ||
				    !metadata.title.empty() || !metadata.album.empty() ||
				    !metadata.artist.empty()) &&
				!IsServerSearchMetadataActive()) {
				Show(_("The connected daemon does not support media search filters.\n"));
				return CMD_ERR_INVALID_ARG;
			}
			request = new CECPacket(EC_OP_SEARCH_START);
			request->AddTag(CEC_Search_Tag(
				search, search_type, type, extension, avail, min_size, max_size, metadata));
			request_list.push_back(request);
		}
		break;
	case CMD_ID_SEARCH:
		/* TRANSLATORS:
		   'help search' is a command to the program, do not translate it. */
		Show(_("No search type defined.\nType 'help search' to get more help.\n"));
		break;

	case CMD_ID_SEARCH_LIST:
	case CMD_ID_SEARCH_STOP:
	case CMD_ID_SEARCH_MORE: {
		if (!IsServerSearchListActive()) {
			Show(_("The connected daemon does not support search management.\n"));
			return CMD_ERR_INVALID_ARG;
		}
		uint64 sid = 0;
		if (CmdId != CMD_ID_SEARCH_LIST &&
			(!ParseSearchNumber(args, std::numeric_limits<uint32>::max(), sid) || sid == 0)) {
			Show(_("A search ID from 'search list' is required.\n"));
			return CMD_ERR_INVALID_ARG;
		}
		request = new CECPacket(CmdId == CMD_ID_SEARCH_LIST
						? EC_OP_SEARCH_LIST
						: (CmdId == CMD_ID_SEARCH_STOP ? EC_OP_SEARCH_STOP
									       : EC_OP_SEARCH_REQUEST_MORE));
		if (CmdId != CMD_ID_SEARCH_LIST) {
			request->AddTag(CECTag(EC_TAG_SEARCH_ID, static_cast<uint32>(sid)));
		}
		request_list.push_back(request);
		break;
	}

	case CMD_ID_SEARCH_RESULTS: {
		CECPacket *req = new CECPacket(EC_OP_SEARCH_RESULTS, EC_DETAIL_FULL);
		// Optional search ID (multi-search). No ID => the daemon's most
		// recently started search.
		unsigned long sid = 0;
		if (!args.Trim().IsEmpty() && args.Trim().ToULong(&sid)) {
			req->AddTag(CECTag(EC_TAG_SEARCH_ID, static_cast<uint32>(sid)));
		}
		request_list.push_back(req);
		break;
	}

	case CMD_ID_SEARCH_PROGRESS: {
		CECPacket *req = new CECPacket(EC_OP_SEARCH_PROGRESS);
		unsigned long sid = 0;
		if (!args.Trim().IsEmpty() && args.Trim().ToULong(&sid)) {
			req->AddTag(CECTag(EC_TAG_SEARCH_ID, static_cast<uint32>(sid)));
		}
		request_list.push_back(req);
		break;
	}

	case CMD_ID_DOWNLOAD: {
		wxStringTokenizer tokens(args);
		unsigned long id = 0;
		unsigned long sid = 0;
		if (!tokens.GetNextToken().ToULong(&id)) {
			return CMD_ERR_INVALID_ARG;
		}
		const bool hasSearchId = tokens.HasMoreTokens();
		if (hasSearchId && !tokens.GetNextToken().ToULong(&sid)) {
			return CMD_ERR_INVALID_ARG;
		}
		// Fetch first: a one-shot run has listed nothing, and an id may name a search not listed.
		if (hasSearchId || m_results.empty()) {
			CECPacket req(EC_OP_SEARCH_RESULTS, EC_DETAIL_FULL);
			if (hasSearchId) {
				req.AddTag(CECTag(EC_TAG_SEARCH_ID, static_cast<uint32>(sid)));
			}
			std::unique_ptr<const CECPacket> reply(SendRecvMsg_v2(&req));
			if (!reply) {
				return CMD_ERR_PROCESS_CMD;
			}
			if (reply->GetTagByName(EC_TAG_SEARCH_EXPIRED)) {
				Show(_("Search expired or unknown ID. Start a new search.\n"));
				return CMD_OK;
			}
			StoreResults(*reply);
		}
		if (id >= m_results.size()) {
			return CMD_ERR_INVALID_ARG;
		}
		const SearchFile &file = m_results[id];
		Show(CFormat(_("Download File: %lu %s\n")) % id % file.sFileName);
		request = new CECPacket(EC_OP_DOWNLOAD_SEARCH_RESULT);
		uint32 category = 0;
		CECTag hashtag(EC_TAG_PARTFILE, file.nHash);
		hashtag.AddTag(CECTag(EC_TAG_PARTFILE_CAT, category));
		request->AddTag(hashtag);
		request_list.push_back(request);
		break;
	}

	default:
		return CMD_ERR_PROCESS_CMD;
	}

	m_last_cmd_id = CmdId;

	if (!request_list.empty()) {
		std::list<CECPacket *>::iterator it = request_list.begin();
		while (it != request_list.end()) {
			CECPacket *curr = *it++;
			if (curr->GetOpCode() == EC_OP_SHUTDOWN) {
				// Keep the connection alive until the core acknowledges shutdown or
				// closes it. Exiting immediately can reset the stream before delivery.
				// The monolithic app closes EC without a reply.
				ExpectClose();
				delete SendRecvMsg_v2(curr);
				delete curr;
				return CMD_ID_QUIT;
			}
			const CECPacket *reply = SendRecvMsg_v2(curr);
			delete curr;
			if (reply) {
				Process_Answer_v2(reply);
				delete reply;
			}
		}
		request_list.resize(0);
	}

	return CMD_OK;
}

/**
 * Shows the results in the console.
 */
void CamulecmdApp::ShowResults(const CResultList &results)
{
	unsigned int name_max = 80;
	unsigned int mb_max = 5;
	unsigned int nr_max = 5;
	wxString output, name, sources, mb, kb;

	printf("Nr.    Filename:                                                                        "
	       "Size(MiB):  Sources: \n");
	printf("---------------------------------------------------------------------------------------------"
	       "--------------\n");

	for (std::size_t id = 0; id < results.size(); ++id) {
		const SearchFile &file = results[id];

		output.Printf("%lu.      ", static_cast<unsigned long>(id));
		output = output.SubString(0, nr_max).Append(file.sFileName).Append(' ', name_max);
		mb.Printf("     %llu", static_cast<unsigned long long>(file.lFileSize / 1024 / 1024));
		kb.Printf(".%03llu", static_cast<unsigned long long>(file.lFileSize / 1024 % 1024));
		output = output.SubString(0, nr_max + name_max + mb_max - mb.Length()).Append(mb).Append(kb);
		printf("%s     %ld\n", (const char *)unicode2char(output), file.lSourceCount);
	}
}

void CamulecmdApp::StoreResults(const CECPacket &reply)
{
	m_results.clear();
	for (const CECTag &tag : reply) {
		m_results.emplace_back(static_cast<const CEC_SearchFile_Tag *>(&tag));
	}
}

// Formats a statistics (sub)tree to text
static wxString StatTree2Text(const CEC_StatTree_Node_Tag *tree, int depth)
{
	if (!tree) {
		return "";
	}
	wxString result = wxString(wxChar(' '), depth) + tree->GetDisplayString() + "\n";
	for (CECTag::const_iterator it = tree->begin(); it != tree->end(); ++it) {
		const CEC_StatTree_Node_Tag *tmp = static_cast<const CEC_StatTree_Node_Tag *>(&*it);
		if (tmp->GetTagName() == EC_TAG_STATTREE_NODE) {
			result += StatTree2Text(tmp, depth + 1);
		}
	}
	return result;
}

/**
 * Formats an EC packet into text for the console.
 */
void CamulecmdApp::Process_Answer_v2(const CECPacket *response)
{
	wxString s;
	wxString msgFailedUnknown(_("Request failed with an unknown error."));
	wxASSERT(response);
	switch (response->GetOpCode()) {
	case EC_OP_NOOP:
		s << _("Operation was successful.");
		break;
	case EC_OP_FAILED: {
		const CECTag *tag = response->GetFirstTagSafe();
		if (tag->IsString()) {
			s << CFormat(_("Request failed with the following error: %s")) %
					wxGetTranslation(tag->GetStringData());
		} else {
			s << msgFailedUnknown;
		}
	} break;
	case EC_OP_SET_PREFERENCES: {
		const CECTag *tab = response->GetTagByNameSafe(EC_TAG_PREFS_SECURITY);
		const CECTag *ipfilterLevel = tab->GetTagByName(EC_TAG_IPFILTER_LEVEL);
		if (ipfilterLevel) {
			if (m_last_cmd_id == CMD_ID_GET_IPFILTER ||
				m_last_cmd_id == CMD_ID_GET_IPFILTER_STATE ||
				m_last_cmd_id == CMD_ID_GET_IPFILTER_STATE_CLIENTS) {
				s += CFormat(_("IP filtering for clients is %s.\n")) %
				     ((tab->GetTagByName(EC_TAG_IPFILTER_CLIENTS) == NULL) ? _("OFF")
											   : _("ON"));
			}
			if (m_last_cmd_id == CMD_ID_GET_IPFILTER ||
				m_last_cmd_id == CMD_ID_GET_IPFILTER_STATE ||
				m_last_cmd_id == CMD_ID_GET_IPFILTER_STATE_SERVERS) {
				s += CFormat(_("IP filtering for servers is %s.\n")) %
				     ((tab->GetTagByName(EC_TAG_IPFILTER_SERVERS) == NULL) ? _("OFF")
											   : _("ON"));
			}
			if (m_last_cmd_id == CMD_ID_GET_IPFILTER ||
				m_last_cmd_id == CMD_ID_GET_IPFILTER_LEVEL) {
				s << CFormat(_("Current IPFilter Level is %d.\n")) % ipfilterLevel->GetInt();
			}
		}
		tab = response->GetTagByNameSafe(EC_TAG_PREFS_CONNECTIONS);
		const CECTag *connMaxUL = tab->GetTagByName(EC_TAG_CONN_MAX_UL);
		const CECTag *connMaxDL = tab->GetTagByName(EC_TAG_CONN_MAX_DL);
		if (connMaxUL && connMaxDL) {
			s << CFormat(_("Bandwidth limits: Up: %u KiB/s, Down: %u KiB/s.\n")) %
					connMaxUL->GetInt() % connMaxDL->GetInt();
		}
		tab = response->GetTagByNameSafe(EC_TAG_PREFS_FILES);
		s << CFormat(_("Endgame source rotation is %s.\n")) %
				((tab->GetTagByName(EC_TAG_FILES_ENDGAME) == nullptr) ? _("OFF") : _("ON"));
	} break;
	case EC_OP_STRINGS:
		for (CECPacket::const_iterator it = response->begin(); it != response->end(); ++it) {
			const CECTag &tag = *it;
			if (tag.GetTagName() == EC_TAG_SEARCH_ID) {
				// Multi-search: the daemon-allocated search ID. Pass it to 'results
				// <id>' / 'progress <id>' to address this search; no-arg acts on
				// the most recent one.
				s << CFormat(_("Search started (id %u).\n")) % tag.GetInt();
			} else if (tag.IsString()) {
				s << tag.GetStringData() << "\n";
			}
		}
		break;
	case EC_OP_STATS: {
		const CEC_ConnState_Tag *connState =
			static_cast<const CEC_ConnState_Tag *>(response->GetTagByName(EC_TAG_CONNSTATE));
		if (connState) {
			s << _("eD2k") << ": ";
			if (connState->IsConnectedED2K()) {
				const CECTag *server = connState->GetTagByName(EC_TAG_SERVER);
				const CECTag *serverName =
					server ? server->GetTagByName(EC_TAG_SERVER_NAME) : NULL;
				if (server && serverName) {
					s << CFormat(_("Connected to %s %s %s")) %
							serverName->GetStringData() %
							server->GetIPv4Data().StringIP() %
							(connState->HasLowID() ? _("with LowID")
									       : _("with HighID"));
				}
			} else if (connState->IsConnectingED2K()) {
				s << _("Now connecting");
			} else {
				s << _("Not connected");
			}
			s << '\n' << _("Kad") << ": ";
			if (connState->IsKadRunning()) {
				if (connState->IsConnectedKademlia()) {
					s << _("Connected") << " (";
					if (connState->IsKadFirewalled()) {
						s << _("firewalled");
					} else {
						s << _("ok");
					}
					s << ')';
				} else {
					s << _("Not connected");
				}
			} else {
				s << _("Not running");
			}
			s << '\n';
			uint8 ipv6State = 0;
			if (connState->GetIPv6State(ipv6State)) {
				wxString ipv6PublicIP;
				connState->GetIPv6PublicIP(ipv6PublicIP);
				s << _("IPv6") << ": ";
				if (!ipv6PublicIP.empty()) {
					s << ipv6PublicIP << " (" << IPv6AdvertisingStateToText(ipv6State)
					  << ')';
				} else {
					s << IPv6AdvertisingStateToText(ipv6State);
				}
				s << '\n';
			}
		}
		const CECTag *tmpTag;
		if ((tmpTag = response->GetTagByName(EC_TAG_STATS_DL_SPEED)) != 0) {
			s << CFormat(_("\nDownload:\t%s")) % CastItoSpeed(tmpTag->GetInt());
		}
		if ((tmpTag = response->GetTagByName(EC_TAG_STATS_UL_SPEED)) != 0) {
			s << CFormat(_("\nUpload:\t%s")) % CastItoSpeed(tmpTag->GetInt());
		}
		if ((tmpTag = response->GetTagByName(EC_TAG_STATS_UL_QUEUE_LEN)) != 0) {
			s << CFormat(_("\nClients in queue:\t%d\n")) % tmpTag->GetInt();
		}
		if ((tmpTag = response->GetTagByName(EC_TAG_STATS_TOTAL_SRC_COUNT)) != 0) {
			s << CFormat(_("\nTotal sources:\t%d\n")) % tmpTag->GetInt();
		}
		break;
	}
	case EC_OP_DLOAD_QUEUE:
		for (CECPacket::const_iterator it = response->begin(); it != response->end(); ++it) {
			const CEC_PartFile_Tag *tag = static_cast<const CEC_PartFile_Tag *>(&*it);
			uint64 filesize, donesize;
			filesize = tag->SizeFull();
			donesize = tag->SizeDone();
			// Still two lines per entry: the newline delimits records and the leading
			// tab marks the continuation, so splitting each line on the separator stays
			// unambiguous.
			s << tag->FileHashString() << Sep(" ") << Field(tag->FileName())
			  << (CFormat("\n\t [%.1f%%]") % ((float)donesize / ((float)filesize) * 100.0))
			  << Sep(" ")
			  << (CFormat("%4i/%4i") %
				     ((int)tag->SourceCount() - (int)tag->SourceNotCurrCount()) %
				     (int)tag->SourceCount())
			  << Sep(" ")
			  // The no-value branches were padding that stood in for the value AND its
			  // separator, so in tab mode each becomes one empty field -- every row keeps the
			  // same field count.
			  << ((int)tag->SourceCountA4AF()
					     ? wxString(CFormat("+%2.2i") % (int)tag->SourceCountA4AF()) +
						       Sep(" ")
					     : Sep("    "))
			  << ((int)tag->SourceXferCount()
					     ? wxString(CFormat("(%2.2i)") % (int)tag->SourceXferCount()) +
						       Sep(" - ")
					     : Sep("     - "))
			  << tag->GetFileStatusString();
			s << Sep(" - ") << tag->PartMetName();
			if (tag->DownPrio() < 10) {
				s << Sep(" - ") << PriorityToStr((int)tag->DownPrio(), 0);
			} else {
				s << Sep(" - ") << PriorityToStr((tag->DownPrio() - 10), 1);
			}
			if (tag->SourceXferCount() > 0) {
				s << Sep(" - ") + CastItoSpeed(tag->Speed());
			}
			s << "\n";
		}
		break;
	case EC_OP_ULOAD_QUEUE:
		for (CECPacket::const_iterator it = response->begin(); it != response->end(); ++it) {
			const CECTag *tag = &*it;
			const CECTag *clientName = tag->GetTagByName(EC_TAG_CLIENT_NAME);
			const CECTag *partfileName = tag->GetTagByName(EC_TAG_PARTFILE_NAME);
			const CECTag *partfileSizeXfer = tag->GetTagByName(EC_TAG_PARTFILE_SIZE_XFER);
			const CECTag *partfileSpeed = tag->GetTagByName(EC_TAG_CLIENT_UP_SPEED);
			if (clientName && partfileName && partfileSizeXfer && partfileSpeed) {
				s << "\n"
				  << CFormat("%10u") % tag->GetInt() << Sep(" ")
				  << Field(clientName->GetStringData()) << Sep(" ")
				  << Field(partfileName->GetStringData()) << Sep(" ")
				  << CastItoXBytes(partfileSizeXfer->GetInt()) << Sep(" ")
				  << CastItoSpeed(partfileSpeed->GetInt());
			}
		}
		break;
	case EC_OP_LOG:
		for (CECPacket::const_iterator it = response->begin(); it != response->end(); ++it) {
			const CECTag &tag = *it;
			Show(ECLogToText(tag.GetStringData()));
		}
		// Log records must start with the timestamp, without the command reply decoration.
		return;
	case EC_OP_SERVER_LIST:
		for (CECPacket::const_iterator it = response->begin(); it != response->end(); ++it) {
			const CECTag &tag = *it;
			const CECTag *serverName = tag.GetTagByName(EC_TAG_SERVER_NAME);
			// Server host country ISO code from the daemon's GeoIP (#440),
			// appended so existing "<ip> <name>" parsing keeps working.
			const CECTag *country = tag.GetTagByName(EC_TAG_SERVER_COUNTRY);
			if (serverName) {
				wxString ip = tag.GetIPv4Data().StringIP();
				if (m_spaceSeparated) {
					// The column padding was the separator.
					ip.Append(' ', 24 - ip.Length());
					s << ip;
				} else {
					s << ip << "\t";
				}
				s << Field(serverName->GetStringData());
				if (country && !country->GetStringData().IsEmpty()) {
					s << Sep(" ") << "[" << country->GetStringData() << "]";
				}
				s << "\n";
			}
		}
		break;

	case EC_OP_SHARED_FILES:
		for (CECPacket::const_iterator it = response->begin(); it != response->end(); ++it) {
			const CEC_SharedFile_Tag *tag = static_cast<const CEC_SharedFile_Tag *>(&*it);
			s << tag->FileHashString() << Sep(" ");
			wxString filePath = tag->FilePath();
			bool ispartfile = true;
			if (filePath.EndsWith(".part")) {
				for (unsigned i = 0; i < filePath.Length() - 5; i++) {
					if (filePath[i] < '0' || filePath[i] > '9') {
						ispartfile = false;
						break;
					}
				}
			} else {
				ispartfile = false;
			}
			if (ispartfile) {
				s << _("[PartFile]") << Sep(" ");
			} else {
				s << Field(filePath)
#ifdef __WINDOWS__
				  << '\\';
#else
				  << '/';
#endif
			}
			s << Field(tag->FileName()) << "\n\t"
			  << PriorityToStr(tag->UpPrio() % 10, tag->UpPrio() >= 10) << Sep(" - ")
			  << CFormat("%i(%i)") % tag->GetRequests() % tag->GetAllRequests() << Sep(" / ")
			  << CFormat("%i(%i)") % tag->GetAccepts() % tag->GetAllAccepts() << Sep(" - ")
			  << CFormat("%s (%s)") % CastItoXBytes(tag->GetXferred()) %
					CastItoXBytes(tag->GetAllXferred())
			  << Sep(" - ")
			  << CFormat("%.2f\n") % (static_cast<float>(tag->GetAllXferred()) /
							 static_cast<float>(tag->SizeFull()));
		}
		break;

	case EC_OP_STATSTREE:
		s << StatTree2Text(static_cast<const CEC_StatTree_Node_Tag *>(
					   response->GetTagByName(EC_TAG_STATTREE_NODE)),
			0);
		break;

	case EC_OP_SEARCH_LIST:
		if (response->GetTagCount() == 0) {
			s += _("No retained searches.\n");
		}
		for (const CECTag &entry : *response) {
			if (entry.GetTagName() == EC_TAG_SEARCH_ID) {
				s += CFormat("%u%s%s\n") % entry.GetInt() % Sep(" ") %
				     Field(entry.GetTagByNameSafe(EC_TAG_SEARCH_NAME)->GetStringData());
			}
		}
		break;
	case EC_OP_MISC_DATA:
		if (m_last_cmd_id == CMD_ID_SEARCH_MORE) {
			const CECTag *more = response->GetTagByName(EC_TAG_SEARCH_MORE_REASKABLE);
			if (!more) {
				s += _("More-results request processed; availability is unknown.\n");
			} else if (more->GetInt()) {
				s += _("More-results request processed; further requests remain possible.\n");
			} else {
				s += _("No further results can be requested for this search.\n");
			}
		} else if (m_last_cmd_id == CMD_ID_SEARCH_STOP) {
			// The daemon also acknowledges unknown IDs; do not claim a search existed.
			s += _("Search stop request processed; retained results were not removed.\n");
		}
		break;
	case EC_OP_SEARCH_RESULTS: {
		if (response->GetTagByName(EC_TAG_SEARCH_EXPIRED)) {
			s += _("Search expired or unknown ID. Start a new search.\n");
			break;
		}
		StoreResults(*response);
		s += CFormat(_("Number of search results: %i\n")) % response->GetTagCount();
		ShowResults(m_results);
		break;
	}
	case EC_OP_SEARCH_PROGRESS:
		// Every shape the daemon may answer with, decoded in one place. This used to read
		// EC_TAG_SEARCH_STATUS off the top level, which the union reply does not carry
		// there -- and since amulecmd advertises the union capability along with multi-
		// search, the union is exactly what it gets, so `progress` reported 0 % whatever
		// the search was doing.
		s += ecprogress::FormatSearchProgress(*response);
		break;
	default:
		s += CFormat(_("Received an unknown reply from the server, OpCode = %#x.")) %
		     response->GetOpCode();
	}
	Process_Answer(s);
}

void CamulecmdApp::OnInitCommandSet()
{
	CCommandTree *tmp;
	CCommandTree *tmp2;
	CCommandTree *tmp3;

	CaMuleExternalConnector::OnInitCommandSet();

	m_commands.AddCommand("Status",
		CMD_ID_STATUS,
		wxTRANSLATE("Show short status information."),
		wxTRANSLATE("Show connection status, current up/download speeds, etc.\n"),
		CMD_PARAM_NEVER);

	m_commands.AddCommand("Statistics",
		CMD_ID_STATTREE,
		wxTRANSLATE("Show full statistics tree."),
		wxTRANSLATE("Optionally, a number in the range 0-255 can be passed as an argument to "
			    "this\ncommand, which tells how many entries of the client version subtrees "
			    "should be\nshown. Passing 0 or omitting it means 'unlimited'.\n\nExample: "
			    "'statistics 5' will show only the top 5 versions for each client type.\n"));

	m_commands.AddCommand("Shutdown",
		CMD_ID_SHUTDOWN,
		wxTRANSLATE("Shut down aMule."),
		wxTRANSLATE("Shut down the remote running core (amule/amuled).\nThis will also shut down the "
			    "text client, since it is unusable without a\nrunning core.\n"),
		CMD_PARAM_NEVER);

	tmp = m_commands.AddCommand(
		"Reload", CMD_ERR_INCOMPLETE, wxTRANSLATE("Reload the given object."), "", CMD_PARAM_NEVER);
	tmp->AddCommand("Shared",
		CMD_ID_RELOAD_SHARED,
		wxTRANSLATE("Reload shared files list."),
		"",
		CMD_PARAM_NEVER);

	tmp2 = tmp->AddCommand("IPFilter",
		CMD_ID_RELOAD_IPFILTER_LOCAL,
		wxTRANSLATE("Reload IP filtering table."),
		"",
		CMD_PARAM_OPTIONAL);
	tmp2->AddCommand("File",
		CMD_ID_RELOAD_IPFILTER_LOCAL,
		wxTRANSLATE("Reload current IP filtering table."),
		"",
		CMD_PARAM_NEVER);
	tmp2->AddCommand("Net",
		CMD_ID_RELOAD_IPFILTER_NET,
		wxTRANSLATE("Update IP filtering table from URL."),
		wxTRANSLATE("If URL is omitted the URL from the preferences is used."),
		CMD_PARAM_OPTIONAL);

	tmp = m_commands.AddCommand("Connect",
		CMD_ID_CONNECT,
		wxTRANSLATE("Connect to the network."),
		wxTRANSLATE(
			"This will connect to all networks that are enabled in Preferences.\nYou may also "
			"optionally specify a server address in IP:Port form, to connect to\nthat server "
			"only. The IP must be a dotted decimal IPv4 address,\nor a resolvable DNS name."),
		CMD_PARAM_OPTIONAL);
	tmp->AddCommand(
		"ED2K", CMD_ID_CONNECT_ED2K, wxTRANSLATE("Connect to eD2k only."), "", CMD_PARAM_NEVER);
	tmp->AddCommand("Kad", CMD_ID_CONNECT_KAD, wxTRANSLATE("Connect to Kad only."), "", CMD_PARAM_NEVER);

	tmp = m_commands.AddCommand("Disconnect",
		CMD_ID_DISCONNECT,
		wxTRANSLATE("Disconnect from the network."),
		wxTRANSLATE("This will disconnect from all networks that are currently connected.\n"),
		CMD_PARAM_NEVER);
	tmp->AddCommand("ED2K",
		CMD_ID_DISCONNECT_ED2K,
		wxTRANSLATE("Disconnect from eD2k only."),
		"",
		CMD_PARAM_NEVER);
	tmp->AddCommand(
		"Kad", CMD_ID_DISCONNECT_KAD, wxTRANSLATE("Disconnect from Kad only."), "", CMD_PARAM_NEVER);

	m_commands.AddCommand("Add",
		CMD_ID_ADDLINK,
		wxTRANSLATE("Add an eD2k or magnet link to core."),
		wxTRANSLATE("The eD2k link to be added can be:\n*) a file link (ed2k://|file|...), it will "
			    "be added to the download queue,\n*) a server link (ed2k://|server|...), it will "
			    "be added to the server list,\n*) or a serverlist link, in which case all "
			    "servers in the list will be added to the\n   server list.\n\nThe magnet link "
			    "must contain the eD2k hash and file length.\n"),
		CMD_PARAM_ALWAYS);

	tmp = m_commands.AddCommand(
		"Set", CMD_ERR_INCOMPLETE, wxTRANSLATE("Set a preference value."), "", CMD_PARAM_NEVER);

	tmp2 = tmp->AddCommand("IPFilter",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Set IP filtering preferences."),
		"",
		CMD_PARAM_NEVER);
	tmp2->AddCommand("On",
		CMD_ID_SET_IPFILTER_ON,
		wxTRANSLATE("Turn IP filtering on for both clients and servers."),
		"",
		CMD_PARAM_NEVER);
	tmp2->AddCommand("Off",
		CMD_ID_SET_IPFILTER_OFF,
		wxTRANSLATE("Turn IP filtering off for both clients and servers."),
		"",
		CMD_PARAM_NEVER);
	tmp3 = tmp2->AddCommand("Clients",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Enable/Disable IP filtering for clients."),
		"",
		CMD_PARAM_NEVER);
	tmp3->AddCommand("On",
		CMD_ID_SET_IPFILTER_CLIENTS_ON,
		wxTRANSLATE("Turn IP filtering on for clients."),
		"",
		CMD_PARAM_NEVER);
	tmp3->AddCommand("Off",
		CMD_ID_SET_IPFILTER_CLIENTS_OFF,
		wxTRANSLATE("Turn IP filtering off for clients."),
		"",
		CMD_PARAM_NEVER);
	tmp3 = tmp2->AddCommand("Servers",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Enable/Disable IP filtering for servers."),
		"",
		CMD_PARAM_NEVER);
	tmp3->AddCommand("On",
		CMD_ID_SET_IPFILTER_SERVERS_ON,
		wxTRANSLATE("Turn IP filtering on for servers."),
		"",
		CMD_PARAM_NEVER);
	tmp3->AddCommand("Off",
		CMD_ID_SET_IPFILTER_SERVERS_OFF,
		wxTRANSLATE("Turn IP filtering off for servers."),
		"",
		CMD_PARAM_NEVER);
	tmp2->AddCommand("Level",
		CMD_ID_SET_IPFILTER_LEVEL,
		wxTRANSLATE("Select IP filtering level."),
		wxTRANSLATE("Valid filtering levels are in the range 0-255, and it's default "
			    "(initial)\nvalue is 127.\n"),
		CMD_PARAM_ALWAYS);

	tmp2 = tmp->AddCommand("BwLimit",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Set bandwidth limits."),
		wxTRANSLATE("The value given to these commands has to be in kilobytes/sec.\n"),
		CMD_PARAM_NEVER);
	tmp2->AddCommand("Up",
		CMD_ID_SET_BWLIMIT_UP,
		wxTRANSLATE("Set upload bandwidth limit."),
		wxTRANSLATE("The given value must be in kilobytes/sec.\n"),
		CMD_PARAM_ALWAYS);
	tmp2->AddCommand("Down",
		CMD_ID_SET_BWLIMIT_DOWN,
		wxTRANSLATE("Set download bandwidth limit."),
		wxTRANSLATE("The given value must be in kilobytes/sec.\n"),
		CMD_PARAM_ALWAYS);
	tmp->AddCommand("Endgame",
		CMD_ID_SET_ENDGAME,
		wxTRANSLATE("Enable or disable endgame source rotation."),
		wxTRANSLATE("The given value must be 1/ON (enable) or 0/OFF (disable).\n"),
		CMD_PARAM_ALWAYS);

	tmp = m_commands.AddCommand("Get",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Get and display a preference value."),
		"",
		CMD_PARAM_NEVER);

	tmp2 = tmp->AddCommand("IPFilter",
		CMD_ID_GET_IPFILTER,
		wxTRANSLATE("Get IP filtering preferences."),
		"",
		CMD_PARAM_NEVER);
	tmp3 = tmp2->AddCommand("State",
		CMD_ID_GET_IPFILTER_STATE,
		wxTRANSLATE("Get IP filtering state for both clients and servers."),
		"",
		CMD_PARAM_NEVER);
	tmp3->AddCommand("Clients",
		CMD_ID_GET_IPFILTER_STATE_CLIENTS,
		wxTRANSLATE("Get IP filtering state for clients only."),
		"",
		CMD_PARAM_NEVER);
	tmp3->AddCommand("Servers",
		CMD_ID_GET_IPFILTER_STATE_SERVERS,
		wxTRANSLATE("Get IP filtering state for servers only."),
		"",
		CMD_PARAM_NEVER);
	tmp2->AddCommand("Level",
		CMD_ID_GET_IPFILTER_LEVEL,
		wxTRANSLATE("Get IP filtering level."),
		"",
		CMD_PARAM_NEVER);

	tmp->AddCommand(
		"BwLimits", CMD_ID_GET_BWLIMITS, wxTRANSLATE("Get bandwidth limits."), "", CMD_PARAM_NEVER);
	tmp->AddCommand("Endgame",
		CMD_ID_GET_ENDGAME,
		wxTRANSLATE("Get endgame source rotation state."),
		"",
		CMD_PARAM_NEVER);

	tmp = m_commands.AddCommand("Search",
		CMD_ID_SEARCH,
		wxTRANSLATE("Execute a search."),
		wxTRANSLATE("A search type has to be specified by giving the type:\n"
			    "    GLOBAL\n"
			    "    LOCAL\n"
			    "    KAD\n"
			    "    ALL: All networks (requires daemon support)\n"
			    "Example: 'search kad file' will execute a kad search for \"file\".\n"
			    "\n"
			    "Optional filters can be added before, after, or interleaved with\n"
			    "the search keyword(s):\n"
			    "    --type <Audio|Video|Image|Doc|Pro|Arc|Iso>\n"
			    "    --extension <ext>      (alias: --ext)\n"
			    "    --avail <N>            minimum number of sources\n"
			    "    --min-size <N[KMG]>    smallest file size; K=1024, M=K*1024, G=M*1024\n"
			    "    --max-size <N[KMG]>    largest file size; same suffixes\n"
			    "    --min-bitrate <kbps>   whole number, 0-1000000\n"
			    "    --min-duration <sec>   whole number, 0-86400\n"
			    "    --codec <text> --title <text> --album <text> --artist <text>\n"
			    "Quote media text values containing spaces.\n"
			    "Kad applies media filters; eD2k servers may ignore them.\n"
			    "Example: 'search global linux iso --type Iso --min-size 100M' returns\n"
			    "results for \"linux iso\" of file-type Iso at least 100 MiB.\n"),
		CMD_PARAM_ALWAYS);
	tmp->AddCommand("global",
		CMD_ID_SEARCH_GLOBAL,
		wxTRANSLATE("Execute a global search."),
		"",
		CMD_PARAM_ALWAYS);
	tmp->AddCommand(
		"local", CMD_ID_SEARCH_LOCAL, wxTRANSLATE("Execute a local search"), "", CMD_PARAM_ALWAYS);
	tmp->AddCommand("kad", CMD_ID_SEARCH_KAD, wxTRANSLATE("Execute a kad search"), "", CMD_PARAM_ALWAYS);
	tmp->AddCommand("all",
		CMD_ID_SEARCH_ALL,
		wxTRANSLATE("Execute an eD2k and Kad search"),
		"",
		CMD_PARAM_ALWAYS);

	tmp->AddCommand("list",
		CMD_ID_SEARCH_LIST,
		wxTRANSLATE("List retained search IDs and queries."),
		"",
		CMD_PARAM_NEVER);
	tmp->AddCommand("stop",
		CMD_ID_SEARCH_STOP,
		wxTRANSLATE("Stop a search, keeping its results."),
		wxTRANSLATE("Requires a search ID from 'search list'."),
		CMD_PARAM_ALWAYS);
	tmp->AddCommand("more",
		CMD_ID_SEARCH_MORE,
		wxTRANSLATE("Request more Kad search results."),
		wxTRANSLATE("Requires a search ID from 'search list'. Further results are not guaranteed."),
		CMD_PARAM_ALWAYS);

	m_commands.AddCommand("Results",
		CMD_ID_SEARCH_RESULTS,
		wxTRANSLATE("Show the results of a search."),
		wxTRANSLATE("Return the results of a search.\n"
			    "Optionally takes a search id (from 'search ...'); with no id, "
			    "returns the results of the most recently started search.\n"),
		CMD_PARAM_OPTIONAL);

	m_commands.AddCommand("Progress",
		CMD_ID_SEARCH_PROGRESS,
		wxTRANSLATE("Show the progress of a search."),
		wxTRANSLATE("Show the progress of a search.\n"
			    "Optionally takes a search id; with no id, shows the progress of "
			    "the most recently started search.\n"),
		CMD_PARAM_OPTIONAL);

	m_commands.AddCommand("Download",
		CMD_ID_DOWNLOAD,
		wxTRANSLATE("Start downloading a file"),
		wxTRANSLATE("Give the number of a file as listed by 'results', optionally followed by a "
			    "search id.\n"
			    "Without an id, the number refers to the last 'results' output, or to the most "
			    "recently started search if nothing was listed yet.\n"
			    "Example: 'download 12' downloads file 12 of the last results; 'download 12 3' "
			    "downloads file 12 of search 3.\n"),
		CMD_PARAM_ALWAYS);

	// TODO: These commands below need implementation and/or rewrite!

	m_commands.AddCommand("Pause", CMD_ID_PAUSE, wxTRANSLATE("Pause download."), "", CMD_PARAM_ALWAYS);

	m_commands.AddCommand("Resume", CMD_ID_RESUME, wxTRANSLATE("Resume download."), "", CMD_PARAM_ALWAYS);

	m_commands.AddCommand("Cancel", CMD_ID_CANCEL, wxTRANSLATE("Cancel download."), "", CMD_PARAM_ALWAYS);

	tmp = m_commands.AddCommand("Priority",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Set download priority."),
		wxTRANSLATE("Set priority of a download to Low, Normal, High or Auto.\n"),
		CMD_PARAM_ALWAYS);
	tmp->AddCommand(
		"Low", CMD_ID_PRIORITY_LOW, wxTRANSLATE("Set priority to low."), "", CMD_PARAM_ALWAYS);
	tmp->AddCommand("Normal",
		CMD_ID_PRIORITY_NORMAL,
		wxTRANSLATE("Set priority to normal."),
		"",
		CMD_PARAM_ALWAYS);
	tmp->AddCommand(
		"High", CMD_ID_PRIORITY_HIGH, wxTRANSLATE("Set priority to high."), "", CMD_PARAM_ALWAYS);
	tmp->AddCommand(
		"Auto", CMD_ID_PRIORITY_AUTO, wxTRANSLATE("Set priority to auto."), "", CMD_PARAM_ALWAYS);

	tmp = m_commands.AddCommand("Show",
		CMD_ERR_INCOMPLETE,
		wxTRANSLATE("Show queues/lists."),
		wxTRANSLATE("Show upload/download queue, server list or shared files list.\n"),
		CMD_PARAM_ALWAYS);
	tmp->AddCommand("UL", CMD_ID_SHOW_UL, wxTRANSLATE("Show upload queue."), "", CMD_PARAM_NEVER);
	tmp->AddCommand("DL", CMD_ID_SHOW_DL, wxTRANSLATE("Show download queue."), "", CMD_PARAM_NEVER);
	tmp->AddCommand("Log", CMD_ID_SHOW_LOG, wxTRANSLATE("Show log."), "", CMD_PARAM_NEVER);
	tmp->AddCommand(
		"Servers", CMD_ID_SHOW_SERVERS, wxTRANSLATE("Show servers list."), "", CMD_PARAM_NEVER);
	tmp->AddCommand(
		"Shared", CMD_ID_SHOW_SHARED, wxTRANSLATE("Show shared files list."), "", CMD_PARAM_NEVER);

	m_commands.AddCommand("Reset", CMD_ID_RESET_LOG, wxTRANSLATE("Reset log."), "", CMD_PARAM_NEVER);

	// Deprecated commands, kept for backwards compatibility only.

#define DEPRECATED(OLDCMD, ID, NEWCMD, PARAM) \
	m_commands.AddCommand(OLDCMD, \
		CMD_ID_##ID | CMD_DEPRECATED, \
		CFormat(wxTRANSLATE("Deprecated command, use '%s' instead.")) % NEWCMD, \
		CFormat(wxTRANSLATE("This is a deprecated command, and may be removed in the future.\nUse " \
				    "'%s' instead.\n")) % \
			NEWCMD, \
		CMD_PARAM_##PARAM)

	DEPRECATED("Stats", STATUS, "Status", NEVER);
	DEPRECATED("SetIPFilter", SET_IPFILTER, "Set IPFilter", OPTIONAL);
	DEPRECATED("GetIPLevel", GET_IPFILTER_LEVEL, "Get IPFilter Level", NEVER);
	DEPRECATED("SetIPLevel", SET_IPFILTER_LEVEL, "Set IPFilter Level", ALWAYS);
	DEPRECATED("IPLevel", SET_IPFILTER_LEVEL, "Get/Set IPFilter Level", OPTIONAL);
	DEPRECATED("Servers", SHOW_SERVERS, "Show Servers", NEVER);
	DEPRECATED("GetBWLimits", GET_BWLIMITS, "Get BwLimits", NEVER);
	DEPRECATED("SetUpBWLimit", SET_BWLIMIT_UP, "Set BwLimit Up", ALWAYS);
	DEPRECATED("SetDownBWLimit", SET_BWLIMIT_DOWN, "Set BwLimit Down", ALWAYS);
}

int CamulecmdApp::OnRun()
{
	// amulecmd reads EC_TAG_SEARCH_ID back and addresses results/progress by it, so opt into
	// the multi-search protocol: several searches can be kept on the daemon at once and
	// referenced by ID (no-arg commands act on the most recent).
	m_canMultiSearch = true;
	// Without it an id-less `progress` would list every search, not the one `results` shows.
	m_canSearchProgressUnion = false;
	ConnectAndRun("aMulecmd", VERSION);
	return 0;
}

// Stub functions needed by the linker in ASIO builds
namespace MuleNotify
{
void HandleNotification(const class CMuleNotiferBase &);
void HandleNotificationAlways(const class CMuleNotiferBase &);

void HandleNotification(const class CMuleNotiferBase &) {}
void HandleNotificationAlways(const class CMuleNotiferBase &) {}
} // namespace MuleNotify

// File_checked_for_headers
