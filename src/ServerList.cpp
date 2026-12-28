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

#include <wx/wx.h>

#include "DownloadUrl.h" // Needed for DownloadUrlForLog

#include "ServerList.h" // Interface declarations.
#include "ServerListSources.h"
#include "ServerEndpoint.h" // Needed for ServerEndpoint::Matches
#include "ServerKeyRecovery.h"
#ifdef ENABLE_IPV6
#include "ServerUDPIPv6.h" // Needed for ShouldPingIPv6InFallback
#endif

#include <protocol/Protocols.h>
#include <protocol/ed2k/Constants.h>
#include <common/DataFileVersion.h>
#include <tags/ServerTags.h>

#include <wx/txtstrm.h>
#include <wx/wfstream.h>
#include <wx/uri.h> // Needed for wxURI
#include <wx/tokenzr.h>

#include "DownloadQueue.h" // Needed for CDownloadQueue
#include "ServerConnect.h" // Needed for CServerConnect
#include "Server.h"        // Needed for CServer and SRV_PR_*
#include "ServerMet.h"     // Needed for ReadServerMetRecords
#include "OtherStructs.h"  // Needed for ServerMet_Struct
#include "CFile.h"         // Needed for CFile
#include "MemFile.h"       // Needed for CMemFile
#include "HTTPDownload.h"  // Needed for HTTPThread
#include "Preferences.h"   // Needed for thePrefs
#include "amule.h"         // Needed for theApp
#include "Statistics.h"    // Needed for theStats
#include "Packet.h"        // Needed for CPacket
#include "Logger.h"
#include "ScopedPtr.h"
#include "RandomFunctions.h" // Needed for GetRandomUint32
#include <common/Format.h>
#include "IPFilter.h"
#include <common/FileFunctions.h> // Needed for UnpackArchive
#include <common/TextFile.h>      // Needed for CTextFile

CServerList::CServerList()
{
	m_serverpos = m_servers.end();
	m_statserverpos = m_servers.end();
	m_initialized = false;
}

bool CServerList::Init()
{
	bool bRes = LoadServerMet(CPath(thePrefs::GetConfigDir() + "server.met"));

	// insert static servers from textfile
	m_staticServersConfig = thePrefs::GetConfigDir() + "staticservers.dat";
	LoadStaticServers();

	// The HTTP auto-update of server.met used to be kicked from here, but that fires the
	// libcurl request before the heavy local I/O (partfile load + shared-file scan): the
	// wxWebSession worker then competes with the saturated main thread, the curl state machine
	// advances less, and DNS can time out on slower setups. The kick now lives in
	// CamuleApp::OnInit() after sharedfiles->Reload() finishes (#714).

	m_initialized = true;
	return bRes;
}

void CServerList::StartAutoUpdate()
{
	UpdateServerMetFromURL(wxEmptyString, false, true);
}

bool CServerList::LoadServerMet(const CPath &path, bool allowPartial)
{
	AddLogLineN(CFormat(_("Loading server.met file: %s")) % path);

	bool merge = !m_servers.empty();

	if (!path.FileExists()) {
		AddLogLineN(_("Server.met file not found!"));
		return false;
	}

	const char *mets[] = { "server.met", NULL };
	// Try to unpack the file, might be an archive
	if (UnpackArchive(path, mets).second != EFT_Met) {
		AddLogErrorC(CFormat(_("Failed to load server.met file '%s', unknown format encountered.")) %
			     path);
		return false;
	}

	CFile servermet(path, CFile::read);
	if (!servermet.IsOpened()) {
		AddLogLineN(_("Failed to open server.met!"));
		return false;
	}

	std::vector<ServerMetRecord> records;
	bool readAll = false;
	try {
		uint8_t version = servermet.ReadUInt8();

		if (version != 0xE0 && version != MET_HEADER) {
			AddLogErrorC(
				CFormat(_(
					"Server.met file corrupt, found invalid versiontag: 0x%x, size %i")) %
				version % sizeof(version));
			return false;
		}

		if (ReadServerMetRecords(servermet, records)) {
			AddDebugLogLineN(
				logServer, "server.met has the tag counts older aMule versions wrote");
		}
		readAll = true;
	} catch (const CInvalidPacket &err) {
		AddLogErrorC(_("Error: the file 'server.met' is corrupted: ") + err.what());
	} catch (const CSafeIOException &err) {
		AddLogErrorC(_("IO error while reading 'server.met': ") + err.what());
	}

	if (!readAll && !allowPartial) {
		return false;
	}

	// Startup can still salvage servers from a damaged local file.
	Notify_ServerFreeze();
	uint32 iAddCount = 0;
	for (const ServerMetRecord &record : records) {
		ServerMet_Struct sbuffer;
		sbuffer.ip = record.ip;
		sbuffer.port = record.port;
		sbuffer.tagcount = static_cast<uint32>(record.tags.size());

		CServer *newserver = new CServer(&sbuffer);

		for (const CTag &tag : record.tags) {
			try {
				newserver->AddTagFromFile(tag);
			} catch (const CInvalidPacket &err) {
				// A known tag with a value of the wrong type.
				AddDebugLogLineN(logServer, "Skipping server.met tag: " + err.what());
			}
		}

		// Server priorities are not in sorted order -- High = 1, Low = 2, Normal = 0 -- so the
		// check reads less logically than it might.
		const int priority = static_cast<int>(newserver->GetPreferences());
		if (priority < SRV_PR_MIN || priority > SRV_PR_MAX) {
			newserver->SetPreference(SRV_PR_NORMAL);
		}

		if (newserver->GetListName().IsEmpty()) {
			newserver->SetListName("Server " + newserver->GetAddress());
		}

		if (!theApp->AddServer(newserver)) {
			CServer *update = GetServerByAddress(newserver->GetAddress(), newserver->GetPort());
			if (update) {
				update->SetListName(newserver->GetListName());
				if (!newserver->GetDescription().IsEmpty()) {
					update->SetDescription(newserver->GetDescription());
				}
				Notify_ServerRefresh(update);
			}
			delete newserver;
		} else {
			++iAddCount;
		}
	}
	Notify_ServerThaw();

	if (!readAll) {
		return false;
	}

	const uint32 found = static_cast<uint32>(records.size());
	// cppcheck-suppress duplicateBranch
	if (!merge) {
		AddLogLineC(
			CFormat(wxPLURAL(
				"%i server in server.met found", "%i servers in server.met found", found)) %
			found);
	} else {
		AddLogLineC(CFormat(wxPLURAL("%d server added", "%d servers added", iAddCount)) % iAddCount);
	}

	return true;
}

bool CServerList::AddServer(CServer *in_server, bool fromUser)
{
	if (!in_server->GetPort()) {
		if (fromUser) {
			AddLogLineC(CFormat(_("Server not added: [%s:%d] does not specify a valid port.")) %
				    in_server->GetAddress() % in_server->GetPort());
		}

		return false;
	} else if (!in_server->HasDynIP() &&
		   (!IsGoodIP(in_server->GetIP(), thePrefs::FilterLanIPs()) ||
			   ( // don't test for filtered while ipfilter is still loading,
			     // it will be filtered when filter loading is finished
				   theApp->ipfilter->IsReady() &&
				   theApp->ipfilter->IsFiltered(in_server->GetIP(), true)))) {
		if (fromUser) {
			AddLogLineC(
				CFormat(_("Server not added: The IP of [%s:%d] is filtered or invalid.")) %
				in_server->GetAddress() % in_server->GetPort());
		}

		return false;
	}

	CServer *test_server = GetServerByAddress(in_server->GetAddress(), in_server->GetPort());
	// Avoid duplicate (dynIP) servers: if the server to add is a dynIP server whose DN we do
	// not know yet, search for an already available server with that IP.
	if (test_server == NULL && in_server->GetIP() != 0) {
		test_server = GetServerByIPTCP(in_server->GetIP(), in_server->GetPort());
	}

	if (test_server) {
		if (fromUser) {
			AddLogLineC(CFormat(_("Server not added: Server with matching IP:Port [%s:%d] found "
					      "in list.")) %
				    in_server->GetAddress() % in_server->GetPort());
		}

		test_server->ResetFailedCount();
		Notify_ServerRefresh(test_server);

		return false;
	}

	theStats::AddServer();

	m_servers.push_back(in_server);
	NotifyObservers(EventType(EventType::INSERTED, in_server));

	if (fromUser) {
		AddLogLineC(CFormat(_("Server added: Server at [%s:%d] using the name '%s'.")) %
			    in_server->GetAddress() % in_server->GetPort() % in_server->GetListName());
	}

	return true;
}

// A non-static server that failed as often as "remove dead server after N retries" allows. At
// least once, whatever the setting holds: 0 would remove servers that never failed.
static bool IsPastDeadThreshold(const CServer *server)
{
	return !server->IsStaticMember() &&
	       server->GetFailedCount() >= std::max<uint32>(thePrefs::GetDeadserverRetries(), 1);
}

void CServerList::ServerStats()
{
	uint64 tNow = ::GetTickCount64();
	time_t currentTime = time(NULL);

#ifdef ENABLE_IPV6
	// The IPv6 crypt ping gets its own plain fallback on this 5 s tick, apart from the IPv4
	// branch: an answered IPv4 crypt ping clears CryptPingReplyPending and reschedules the round
	// for hours, so the IPv4 fallback branch would never run for it (ShouldSendIPv6PlainFallback).
	theApp->serverconnect->FallbackIPv6CryptPingIfPastWindow();
#endif

	if (theApp->IsConnectedED2K() && !m_servers.empty()) {
		CServer *ping_server = GetNextStatServer();
		CServer *test = ping_server;
		if (!ping_server) {
			return;
		}

		while (ping_server->GetLastPingedTime() &&
			currentTime < (ping_server->GetLastPingedTime() + UDPSERVSTATREASKTIME)) {
			ping_server = GetNextStatServer();
			if (ping_server == test) {
				return;
			}
		}

		if (thePrefs::DeadServer() && IsPastDeadThreshold(ping_server)) {
			RemoveServer(ping_server);
			return;
		}

		ping_server->SetRealLastPingedTime(
			currentTime); // this is not used to calculate the next ping, but only to ensure a
				      // minimum delay for premature pings
		if (!ping_server->GetCryptPingReplyPending() &&
			(!ping_server->GetLastPingedTime() ||
				currentTime >= (ping_server->GetLastPingedTime() + UDPSERVSTATREASKTIME)) &&
			theApp->GetPublicIP() && thePrefs::IsServerCryptLayerUDPEnabled()) {
			// Try an obfuscation ping first and wait 20 seconds for an answer. No
			// answer is not counted as an error; we continue with a normal ping.
			ping_server->SetCryptPingReplyPending(true);
			uint32 nPacketLen = 4 + (uint8)(rand() % 16); // max padding 16 bytes
			CScopedArray<uint8_t> pRawPacket(nPacketLen);
			// The challenge keys the server's encrypted reply, so it must not be guessable.
			uint32 dwChallenge = GetRandomUint32();
			if (dwChallenge == 0) {
				dwChallenge++;
			}

			memcpy(pRawPacket.get(), &dwChallenge, sizeof(uint32));
			for (uint32 i = 4; i < nPacketLen;
				i++) { // fillng up the remaining bytes with random data
				pRawPacket[i] = (uint8)rand();
			}

			ping_server->SetChallenge(dwChallenge);
			ping_server->SetLastPinged(tNow); // in milliseconds, to calculate the ping
			ping_server->SetLastPingedTime((currentTime - UDPSERVSTATREASKTIME) +
						       20); // in seconds, give it 20 extra seconds to respond

			AddDebugLogLineN(logServerUDP,
				CFormat(">> Sending OP__GlobServStatReq (obfuscated) to server %s:%u") %
					ping_server->GetAddress() % ping_server->GetPort());

			CPacket *packet = new CPacket(pRawPacket[1], nPacketLen - 2, pRawPacket[0]);
			packet->CopyToDataBuffer(0, pRawPacket.get() + 2, nPacketLen - 2);

			theStats::AddUpOverheadServer(packet->GetPacketSize());
			theApp->serverconnect->SendUDPPacket(packet,
				ping_server,
				true,
				true /*raw packet*/,
				12 /* Port offset is 12 for obfuscated encryption*/);
#ifdef ENABLE_IPV6
			// The obfuscated ping is the round that runs by default. The IPv6 request picks its
			// own route (the crypt ping when the server announced it, else a plain one whose
			// 0x55AA challenge makes the server answer in the extended form) and keeps its own
			// challenge, never the IPv4 obfuscated one.
			theApp->serverconnect->PingServerOverIPv6(
				ping_server, 0x55AA0000 + GetRandomUint16());
#endif
		} else if (ping_server->GetCryptPingReplyPending() || theApp->GetPublicIP() == 0 ||
			   !thePrefs::IsServerCryptLayerUDPEnabled()) {
			// our obfsucation ping request was not answered, so probably the server doesn'T
			// supports obfuscation continue with a normal request
			if (ping_server->GetCryptPingReplyPending() &&
				thePrefs::IsServerCryptLayerUDPEnabled()) {
				AddDebugLogLineN(logServerUDP,
					"CryptPing failed for server " + ping_server->GetListName());
				ping_server->NoteCryptPing(false);
			} else if (thePrefs::IsServerCryptLayerUDPEnabled()) {
				AddDebugLogLineN(logServerUDP,
					"CryptPing skipped because our public IP is unknown for server " +
						ping_server->GetListName());
			}

			// A pending crypt-ping means the obfuscated branch ran ~20 s ago in this round
			// and already sent the IPv6 request, in whichever route it chose; whether this
			// round asks IPv6 again is the fallback rule below.
			const bool cryptRoundAlreadyAskedIPv6 = ping_server->GetCryptPingReplyPending();
			ping_server->SetCryptPingReplyPending(false);

			CPacket *packet = new CPacket(OP_GLOBSERVSTATREQ, 4, OP_EDONKEYPROT);
			uint32 challenge = 0x55AA0000 + GetRandomUint16();
			ping_server->SetChallenge(challenge);
			packet->CopyUInt32ToDataBuffer(challenge);
			ping_server->SetLastPinged(tNow);
			ping_server->SetLastPingedTime(currentTime - (rand() % HR2S(1)));
			// Only regular rounds count toward removing a dead server.
			if (ping_server->IsKeyRecoveryPing()) {
				ping_server->SetKeyRecoveryPing(false);
			} else {
				ping_server->AddFailedCount();
			}
			Notify_ServerRefresh(ping_server);
			theStats::AddUpOverheadServer(packet->GetPacketSize());
			theApp->serverconnect->SendUDPPacket(packet, ping_server, true);
#ifdef ENABLE_IPV6
			// The IPv4 request above is the one that counts; this only asks the connected
			// server's IPv6 for its status, with the same challenge, when this round did not
			// ask IPv6 at all. An armed crypt ping past its window is the tick's own fallback
			// (ShouldSendIPv6PlainFallback), not this branch's.
			ServerUDPIPv6::FallbackFacts fallback;
			fallback.cryptRoundAlreadyAskedIPv6 = cryptRoundAlreadyAskedIPv6;
			if (ServerUDPIPv6::ShouldPingIPv6InFallback(fallback)) {
				theApp->serverconnect->PingServerOverIPv6(ping_server, challenge);
			}
#endif
		} else {
			wxFAIL;
		}
	}
}

bool CServerList::RemoveServer(CServer *in_server, bool fromUser)
{
	// Only a removal the user asked for is refused, as the server list in the GUI does.
	if (fromUser && theApp->serverconnect->IsCurrentServer(in_server)) {
		return false;
	}

	CInternalList::iterator it = std::find(m_servers.begin(), m_servers.end(), in_server);
	if (it == m_servers.end()) {
		return false;
	}

	NotifyObservers(EventType(EventType::REMOVED, in_server));

	if (m_serverpos == it) {
		++m_serverpos;
	}
	if (m_statserverpos == it) {
		++m_statserverpos;
	}
	m_servers.erase(it);
	theStats::DeleteServer();

	// Rewritten without it, or a static server comes back on the next start.
	if (fromUser && in_server->IsStaticMember()) {
		SaveStaticServers();
	}

	Notify_ServerRemove(in_server);
	theApp->ForgetECObject(in_server->ECID());
	delete in_server;
	return true;
}

void CServerList::RemoveAllServers()
{
	NotifyObservers(EventType(EventType::CLEARED));

	theStats::DeleteAllServers();
	// no connection, safely remove all servers
	while (!m_servers.empty()) {
		theApp->ForgetECObject(m_servers.back()->ECID());
		delete m_servers.back();
		m_servers.pop_back();
	}
	m_serverpos = m_servers.end();
	m_statserverpos = m_servers.end();
}

void CServerList::GetStatus(
	uint32 &failed, uint32 &user, uint32 &file, uint32 &tuser, uint32 &tfile, float &occ)
{
	failed = 0;
	user = 0;
	file = 0;
	tuser = 0;
	tfile = 0;
	occ = 0;
	uint32 maxusers = 0;
	uint32 tuserk = 0;

	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		const CServer *const curr = *it;
		if (curr->GetFailedCount()) {
			++failed;
		} else {
			user += curr->GetUsers();
			file += curr->GetFiles();
		}
		tuser += curr->GetUsers();
		tfile += curr->GetFiles();

		if (curr->GetMaxUsers()) {
			tuserk += curr->GetUsers(); // total users on servers with known maximum
			maxusers += curr->GetMaxUsers();
		}
	}
	if (maxusers > 0) {
		occ = (float)(tuserk * 100) / maxusers;
	}
}

void CServerList::GetUserFileStatus(uint32 &user, uint32 &file)
{
	user = 0;
	file = 0;
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		const CServer *const curr = *it;
		if (!curr->GetFailedCount()) {
			user += curr->GetUsers();
			file += curr->GetFiles();
		}
	}
}

CServerList::~CServerList()
{
	// HTTP shutdown can leave a completed transfer's notification queued.
	const CPath temporary(thePrefs::GetConfigDir() + "server.met.download");
	if (temporary.FileExists())
		CPath::RemoveFile(temporary);
	if (IsInitialized()) {
		SaveServerMet();
	}
	while (!m_servers.empty()) {
		delete m_servers.back();
		m_servers.pop_back();
	}
}

void CServerList::LoadStaticServers()
{
	if (!CPath::FileExists(m_staticServersConfig)) {
		return;
	}

	wxFileInputStream stream(m_staticServersConfig);
	wxTextInputStream f(stream);

	while (!stream.Eof()) {
		wxString line = f.ReadLine();

		// Skip comments
		if (line.IsEmpty() || line.GetChar(0) == '#' || line.GetChar(0) == '/') {
			continue;
		}

		wxStringTokenizer tokens(line, ",");

		if (tokens.CountTokens() != 3) {
			continue;
		}

		// format is host:port,priority,Name
		wxString addy = tokens.GetNextToken().Strip(wxString::both);
		wxString prio = tokens.GetNextToken().Strip(wxString::both);
		wxString name = tokens.GetNextToken().Strip(wxString::both);

		wxString host = addy.BeforeFirst(':');
		wxString port = addy.AfterFirst(':');

		int priority = StrToLong(prio);
		if (priority < SRV_PR_MIN || priority > SRV_PR_MAX) {
			priority = SRV_PR_NORMAL;
		}

		// We need a valid name for the list
		if (name.IsEmpty()) {
			name = addy;
		}

		CServer *server = new CServer(StrToLong(port), host);

		server->SetListName(name);
		server->SetIsStaticMember(true);
		server->SetPreference(priority);

		if (!theApp->AddServer(server)) {
			delete server;
			CServer *existing = GetServerByAddress(host, StrToULong(port));
			if (existing) {
				existing->SetListName(name);
				existing->SetIsStaticMember(true);
				existing->SetPreference(priority);

				Notify_ServerRefresh(existing);
			}
		}
	}
}

void CServerList::SaveStaticServers()
{
	CTextFile file;
	if (!file.Open(m_staticServersConfig, CTextFile::write)) {
		AddLogLineN(CFormat(_("Failed to open '%s'")) % m_staticServersConfig);
		return;
	}

	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		const CServer *server = *it;

		if (server->IsStaticMember()) {
			file.WriteLine(CFormat("%s:%u,%u,%s") % server->GetAddress() % server->GetPort() %
				       server->GetPreferences() % server->GetListName());
		}
	}

	file.Close();
}

struct ServerPriorityComparator
{
	// Return true iff lhs should strictly appear earlier in the list than rhs.
	// In this case, we want higher priority servers to appear earlier.
	bool operator()(const CServer *lhs, const CServer *rhs)
	{
		wxASSERT(rhs->GetPreferences() == SRV_PR_LOW || rhs->GetPreferences() == SRV_PR_NORMAL ||
			 rhs->GetPreferences() == SRV_PR_HIGH);
		switch (lhs->GetPreferences()) {
		case SRV_PR_LOW:
			return false;
		case SRV_PR_NORMAL:
			return rhs->GetPreferences() == SRV_PR_LOW;
		case SRV_PR_HIGH:
			return rhs->GetPreferences() != SRV_PR_HIGH;
		default:
			wxFAIL;
			return false;
		}
	}
};

void CServerList::Sort()
{
	m_servers.sort(ServerPriorityComparator());
	// Once the list has been sorted, continuing to traverse the new order from the old position
	// makes no sense -- and in libstdc++ before gcc4, iterators equal to end() were left
	// dangling.
	m_serverpos = m_servers.begin();
	m_statserverpos = m_servers.begin();
}

CServer *CServerList::GetNextServer(bool bOnlyObfuscated)
{
	while (bOnlyObfuscated && (m_serverpos != m_servers.end()) &&
		!((*m_serverpos)->SupportsObfuscationTCP() || (*m_serverpos)->SupportsObfuscationUDP())) {
		wxASSERT(*m_serverpos != NULL);
		++m_serverpos;
	}

	if (m_serverpos == m_servers.end()) {
		return 0;
	} else {
		if (*m_serverpos) {
			return *m_serverpos++;
		} else {
			return 0;
		}
	}
}

CServer *CServerList::GetNextStatServer()
{
	if (m_statserverpos == m_servers.end()) {
		m_statserverpos = m_servers.begin();
	}

	if (m_statserverpos == m_servers.end()) {
		return 0;
	} else {
		wxASSERT(*m_statserverpos != NULL);
		return *m_statserverpos++;
	}
}

CServer *CServerList::GetServerByAddress(const wxString &address, uint16 port) const
{
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		CServer *const s = *it;
		if (port == s->GetPort() && s->GetAddress() == address) {
			return s;
		}
	}
	return NULL;
}

CServer *CServerList::GetServerMatching(const CServer &connected) const
{
	for (CServer *entry : m_servers) {
		if (ServerEndpoint::Matches(*entry, connected)) {
			return entry;
		}
	}
	return nullptr;
}

CServer *CServerList::GetServerByIP(uint32 nIP) const
{
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		CServer *const s = *it;
		if (s->GetIP() == nIP)
			return s;
	}
	return NULL;
}

CServer *CServerList::GetServerByIPTCP(uint32 nIP, uint16 nPort) const
{
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		CServer *const s = *it;
		if (s->GetIP() == nIP && s->GetPort() == nPort)
			return s;
	}
	return NULL;
}

CServer *CServerList::GetServerByIPUDP(uint32 nIP, uint16 nUDPPort, bool bObfuscationPorts) const
{
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		CServer *const s = *it;
		if (s->GetIP() == nIP &&
			(s->GetPort() == nUDPPort - 4 ||
				(bObfuscationPorts && s->GetObfuscationPortUDP() == nUDPPort) ||
				s->GetPort() == nUDPPort - 12))
			return s;
	}
	return NULL;
}

CServer *CServerList::GetServerByECID(uint32 ecid) const
{
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		CServer *const s = *it;
		if (s->ECID() == ecid) {
			return s;
		}
	}
	return NULL;
}

void CServerList::SetStaticServer(CServer *server, bool isStatic)
{
	server->SetIsStaticMember(isStatic);
	Notify_ServerRefresh(server);
	SaveStaticServers();
}

void CServerList::SetServerPrio(CServer *server, uint32 prio)
{
	server->SetPreference(prio);
	Notify_ServerRefresh(server);
}

bool CServerList::SaveServerMet()
{
	CPath curservermet = CPath(thePrefs::GetConfigDir() + "server.met");

	CFile servermet(curservermet, CFile::write_safe);
	if (!servermet.IsOpened()) {
		AddLogLineN(_("Failed to save server.met!"));
		return false;
	}

	try {
		servermet.WriteUInt8(0xE0);
		servermet.WriteUInt32(m_servers.size());

		for (const CServer *server : m_servers) {
			// Counted as written: a count kept apart from the writes was one too high for a
			// server without a version.
			CMemFile tags;
			uint32 tagcount = 0;
			auto write = [&tags, &tagcount](const CTag &tag, EUtf8Str encoding = utf8strNone) {
				tag.WriteTagToFile(&tags, encoding);
				++tagcount;
			};

			if (!server->GetListName().IsEmpty()) {
				// This is BOM to keep eMule compatibility
				write(CTagString(ST_SERVERNAME, server->GetListName()), utf8strOptBOM);
				write(CTagString(ST_SERVERNAME, server->GetListName()));
			}

			if (!server->GetDynIP().IsEmpty()) {
				// This is BOM to keep eMule compatibility
				write(CTagString(ST_DYNIP, server->GetDynIP()), utf8strOptBOM);
				write(CTagString(ST_DYNIP, server->GetDynIP()));
			}

			if (!server->GetDescription().IsEmpty()) {
				// This is BOM to keep eMule compatibility
				write(CTagString(ST_DESCRIPTION, server->GetDescription()), utf8strOptBOM);
				write(CTagString(ST_DESCRIPTION, server->GetDescription()));
			}

			if (server->GetConnPort() != server->GetPort()) {
				write(CTagString(ST_AUXPORTSLIST, server->GetAuxPortsList()));
			}

			write(CTagInt32(ST_FAIL, server->GetFailedCount()));
			write(CTagInt32(ST_PREFERENCE, server->GetPreferences()));
			write(CTagInt32("users", server->GetUsers()));
			write(CTagInt32("files", server->GetFiles()));
			write(CTagInt32(ST_PING, server->GetPing()));
			// CTagInt32 will actually save an uint32 - safe until Y2106
			write(CTagInt32(ST_LASTPING, (uint32)server->GetLastPingedTime()));
			write(CTagInt32(ST_MAXUSERS, server->GetMaxUsers()));
			write(CTagInt32(ST_SOFTFILES, server->GetSoftFiles()));
			write(CTagInt32(ST_HARDFILES, server->GetHardFiles()));
			if (!server->GetVersion().IsEmpty()) {
				write(CTagString(ST_VERSION, server->GetVersion()), utf8strOptBOM);
				write(CTagString(ST_VERSION, server->GetVersion()));
			}
			write(CTagInt32(ST_UDPFLAGS, server->GetUDPFlags()));
			write(CTagInt32(ST_LOWIDUSERS, server->GetLowIDUsers()));

			if (server->GetServerKeyUDP(true)) {
				write(CTagInt32(ST_UDPKEY, server->GetServerKeyUDP(true)));
			}

			if (server->GetServerKeyUDPIP()) {
				write(CTagInt32(ST_UDPKEYIP, server->GetServerKeyUDPIP()));
			}

			if (server->GetObfuscationPortTCP()) {
				write(CTagInt16(ST_TCPPORTOBFUSCATION, server->GetObfuscationPortTCP()));
			}

			if (server->GetObfuscationPortUDP()) {
				write(CTagInt16(ST_UDPPORTOBFUSCATION, server->GetObfuscationPortUDP()));
			}

			servermet.WriteUInt32(server->GetIP());
			servermet.WriteUInt16(server->GetPort());
			servermet.WriteUInt32(tagcount);
			servermet.Write(tags.GetRawBuffer(), static_cast<size_t>(tags.GetLength()));
		}
		// Keep the live entry until the staged writer has drained and committed.
		// Moving it to .bak first would leave no server.met after a failed Close().
		if (curservermet.FileExists() && !CPath::BackupFile(curservermet, ".bak")) {
			throw CIOFailureException("Cannot back up 'server.met'");
		}

		if (!servermet.Close()) {
			throw CIOFailureException("Cannot commit 'server.met'");
		}

	} catch (const CIOFailureException &e) {
		AddLogErrorC(CFormat(_("IO failure while writing 'server.met': %s")) % e.what());
		return false;
	}

	return true;
}

void CServerList::RemoveDeadServers()
{
	if (thePrefs::DeadServer()) {
		for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end();) {
			CServer *server = *it++;
			if (IsPastDeadThreshold(server)) {
				RemoveServer(server);
			}
		}
	}
}

bool CServerList::UpdateServerMetFromURL(
	const wxString &strURL, bool showDialog, bool automatic, wxString *error)
{
	auto refuse = [error](const wxString &reason) {
		if (error)
			*error = reason;
		AddLogLineN(reason);
		return false;
	};
	if (m_serverMetDownloading) {
		return refuse(_("A server list download is already in progress."));
	}
	m_serverMetAutomatic = automatic;
	m_serverMetSources.clear();
	if (strURL.empty()) {
		m_serverMetSources = thePrefs::GetServerListURLs();
	} else if (ServerListSources::IsValid(strURL)) {
		m_serverMetSources.Add(strURL);
	} else {
		return refuse(_("Invalid URL"));
	}
	if (m_serverMetSources.empty()) {
		return refuse(_("No server list sources configured"));
	}
	m_serverMetSourceIndex = 0;
	m_serverMetLoaded = false;
	m_serverMetShowDialog = showDialog;
	StartNextServerMetDownload();
	return true;
}

void CServerList::StartNextServerMetDownload()
{
	if (m_serverMetSourceIndex < m_serverMetSources.size()) {
		const wxString source = m_serverMetSources[m_serverMetSourceIndex++];
		AddLogLineN(CFormat(_("Start downloading server list from %s")) % DownloadUrlForLog(source));
		StartServerMetDownload(source, m_serverMetShowDialog);
	} else {
		m_serverMetSources.clear();
	}
}

void CServerList::StartServerMetDownload(const wxString &url, bool showDialog)
{
	m_serverMetURL = url;
	m_serverMetDownloading = true;
	m_serverMetShowDialog = showDialog;
	auto *downloader = new CHTTPDownloadThread(url,
		thePrefs::GetConfigDir() + "server.met.download",
		thePrefs::GetConfigDir() + "server.met",
		m_serverMetAutomatic ? HTTP_ServerMetAuto : HTTP_ServerMet,
		showDialog,
		false);
	downloader->Create();
	downloader->Run();
}

bool CServerList::DownloadFinished(uint32 result)
{
	m_serverMetDownloading = false;
	const CPath temporary(thePrefs::GetConfigDir() + "server.met.download");
	if (theApp->IsOnShutDown()) {
		if (temporary.FileExists())
			CPath::RemoveFile(temporary);
		m_serverMetSources.clear();
		return false;
	}
	bool loaded = false;
	if (result == HTTP_Success) {
		loaded = LoadServerMet(temporary, false);
		if (loaded) {
			m_serverMetLoaded = true;
			SaveServerMet();
			AddLogLineN(CFormat(_("Finished downloading the server list from %s")) %
				    DownloadUrlForLog(m_serverMetURL));
		}
	}
	if (temporary.FileExists())
		CPath::RemoveFile(temporary);
	if (result == HTTP_Skipped) {
		AddLogLineN(CFormat(_("Skipped download of %s, because requested file is not newer.")) %
			    "server.met");
	}
	if (result == HTTP_Cancelled) {
		m_serverMetSources.clear();
		return false;
	}
	if (!loaded && result != HTTP_Skipped) {
		AddLogWarningC(CFormat(_("Failed to download %s from %s")) % "server.met" %
			       DownloadUrlForLog(m_serverMetURL));
	}
	StartNextServerMetDownload();
	return !m_serverMetDownloading && m_serverMetLoaded;
}

void CServerList::AutoDownloadFinished(uint32 result)
{
	// Automatic updates merge the same sources without the manual connect action.
	DownloadFinished(result);
}

void CServerList::ObserverAdded(ObserverType *o)
{
	CObservableQueue<CServer *>::ObserverAdded(o);

	EventType::ValueList ilist(m_servers.begin(), m_servers.end());

	NotifyObservers(EventType(EventType::INITIAL, &ilist), o);
}

uint32 CServerList::GetAvgFile() const
{
	// There is no real way to know how many files are in the Kad network, so use the ED2K
	// network stats to find how many files the average user shares.
	uint32 totaluser = 0;
	uint32 totalfile = 0;
	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		const CServer *const curr = *it;
		// If this server has reported Users/Files and doesn't limit it's files too much
		// use this in the calculation..
		if (curr->GetUsers() && curr->GetFiles() && curr->GetSoftFiles() > 1000) {
			totaluser += curr->GetUsers();
			totalfile += curr->GetFiles();
		}
	}
	// If the user count is a little low, do not send back an average. 50 is added to the count
	// because many servers do not allow a large number of files to be shared, so the estimate
	// is lower than the actual.
	if (totaluser > 500000) {
		return (totalfile / totaluser) + 50;
	} else {
		return 0;
	}
}

std::vector<const CServer *> CServerList::CopySnapshot() const
{
	return std::vector<const CServer *>(m_servers.begin(), m_servers.end());
}

void CServerList::FilterServers()
{
	if (!theApp->ipfilter->IsReady()) {
		return; // It would filter them all. Once loaded, it calls this itself.
	}

	bool reconnect = false;
	CInternalList::iterator it = m_servers.begin();
	while (it != m_servers.end()) {
		CServer *server = *it++;

		if (server->HasDynIP()) {
			continue;
		}

		if (theApp->ipfilter->IsFiltered(server->GetIP(), true)) {
			if (theApp->serverconnect->IsCurrentServer(server) ||
				theApp->serverconnect->IsLoggingInTo(server->GetIP(), server->GetPort())) {
				AddLogWarningC(
					_("Local server is filtered by the IPFilters, reconnecting to a "
					  "different server!"));
				theApp->serverconnect->StopConnectionTry();
				theApp->serverconnect->Disconnect();
				reconnect = true;
			}
			RemoveServer(server);
		}
	}
	// Last: it sorts the list, and must not pick a server that is about to go.
	if (reconnect) {
		theApp->serverconnect->ConnectToAnyServer();
	}
}

void CServerList::RecoverServerKeyUDP(CServer *server)
{
	if (server == nullptr) {
		return;
	}
	ServerKeyRecovery::Facts facts;
	facts.cryptLayerUdpEnabled = thePrefs::IsServerCryptLayerUDPEnabled();
	facts.publicIpKnown = theApp->GetPublicIP() != 0;
	facts.serverSupportsObfuscationUdp = server->SupportsObfuscationUDP();
	facts.serverKeyUdp = server->GetServerKeyUDP();
	facts.cryptPingReplyPending = server->GetCryptPingReplyPending();
	facts.lastPingedTime = server->GetLastPingedTime();
	facts.realLastPingedTime = server->GetRealLastPingedTime();
	facts.unansweredCryptPings = server->GetUnansweredCryptPings();
	facts.keyOfOtherIp = server->GetServerKeyUDP() == 0 && server->GetServerKeyUDP(true) != 0;
	const time_t now = time(nullptr);
	if (const std::optional<time_t> lastPinged = ServerKeyRecovery::RecoveryLastPingedTime(facts, now)) {
		AddDebugLogLineN(logServerUDP,
			CFormat("Status ping of %s brought forward %us to recover its UDP key") %
				server->GetListName() %
				static_cast<unsigned>(*lastPinged + UDPSERVSTATREASKTIME - now));
		server->SetLastPingedTime(*lastPinged);
		server->SetKeyRecoveryPing(true);
	}
}

void CServerList::CheckForExpiredUDPKeys()
{

	if (!thePrefs::IsServerCryptLayerUDPEnabled()) {
		return;
	}

	uint32 cKeysTotal = 0;
	uint32 cKeysExpired = 0;
	uint32 cPingDelayed = 0;
	const uint32 dwIP = theApp->GetPublicIP();
	const time_t currentTime = time(NULL);
	wxASSERT(dwIP != 0);

	for (CInternalList::const_iterator it = m_servers.begin(); it != m_servers.end(); ++it) {
		CServer *pServer = *it;
		if (pServer->SupportsObfuscationUDP() && pServer->GetServerKeyUDP(true) != 0 &&
			pServer->GetServerKeyUDPIP() != dwIP) {
			cKeysTotal++;
			cKeysExpired++;
			// ServerStats() is due 20 s after the obfuscated ping, to send the plain one.
			if (pServer->GetCryptPingReplyPending()) {
				continue;
			}
			if (currentTime < pServer->GetRealLastPingedTime() + UDPSERVSTATMINREASKTIME) {
				cPingDelayed++;
				// next ping: Now + (MinimumDelay - already elapsed time)
				pServer->SetLastPingedTime(
					(currentTime - UDPSERVSTATREASKTIME) +
					(UDPSERVSTATMINREASKTIME -
						(currentTime - pServer->GetRealLastPingedTime())));
			} else {
				pServer->SetLastPingedTime(0);
			}
		} else if (pServer->SupportsObfuscationUDP() && pServer->GetServerKeyUDP(false) != 0) {
			cKeysTotal++;
		}
	}
}
// File_checked_for_headers
