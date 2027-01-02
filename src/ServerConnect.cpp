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

#include "ServerConnect.h" // Interface declarations.

#include <protocol/Protocols.h>
#include <protocol/ed2k/ClientSoftware.h> // Sometimes we reply with TCP packets.
#include <tags/ClientTags.h>
#include <common/ClientVersion.h>
#include <common/EventIDs.h>

#include "kademlia/kademlia/Kademlia.h"

#include "SearchList.h"      // Needed for CSearchList
#include "ServerUDPSocket.h" // Needed for CServerUDPSocket
#include "SharedFileList.h"  // Needed for CSharedFileList
#include "Packet.h"          // Needed for CTag
#include "MemFile.h"         // Needed for CMemFile
#include "ServerSocket.h"    // Needed for CServerSocket
#include "ListenSocket.h"    // Needed for CListenSocket
#include "Server.h"          // Needed for CServer
#include "amule.h"           // Needed for theApp
#include "ServerList.h"      // Needed for CServerList
#include "ServerEndpoint.h"  // Needed for ServerEndpoint::Matches and IsLoginAttemptTo
#include "Preferences.h"     // Needed for CPreferences
#include "Statistics.h"      // Needed for theStats
#include "Logger.h"
#include "GuiEvents.h"               // Needed for Notify_*
#include "IPFilter.h"                // Needed for theApp->ipfilter->IsReady()
#include "PublicIPAnswerPolicy.h"    // Needed for PublicIPAnswerVotes
#include "PublicIPv6Corroboration.h" // Needed for RefreshLocalPublicIPv6Addresses
#include <common/Format.h>
#ifdef ENABLE_IPV6
#include "AdvertisedIPv6.h"   // Needed for AdvertisedIPv6ForPeers
#include "ServerLoginIPv6.h"  // Needed for DecideServerLoginIPv6
#include "ServerIPv6Update.h" // Needed for DecideServerIPv6Update
#include "ServerUDPIPv6.h"    // Needed for ShouldPingServerOverIPv6
#include "LibSocket.h"        // Needed for GetSocketAdvertisedIPv6
#include "PeerAddressing.h"   // Needed for NatTSourceIPv6
#include "RandomFunctions.h"  // Needed for GetRandomUint16, GetRandomUint32
#endif
#ifdef ENABLE_NAT_TRAVERSAL
#include "NatServerHolePunch.h"              // Needed for BuildUdpPortsLoginValue, ShouldSendKeepalive
#include "NatServerKeepaliveProof.h"         // Needed for BuildKeepaliveProof
#include "ClientTCPSocket.h"                 // Needed for GetRemoteAddress
#include "NetworkFunctions.h"                // Needed for Uint32_16toStringIP_Port
#include "ClientUDPSocket.h"                 // Needed for the complete type behind theApp->clientudp
#include "ClientList.h"                      // Needed for FindClientByIP, GetClientsByHash
#include "updownclient.h"                    // Needed for CUpDownClient::IsConnected
#include <algorithm>                         // Needed for std::copy_n, std::any_of
#include <protocol/ed2k/Client2Client/UDP.h> // Needed for OP_HOLEPUNCH
#endif
#ifdef AMULE_NAT_IPV6_PUNCH
#include "LibSocket.h"      // Needed for GetSocketAdvertisedIPv6, GetSocketLocalIPv6
#include "PeerAddressing.h" // Needed for NatTSourceIPv6
#endif

// #define DEBUG_CLIENT_PROTOCOL

void CServerConnect::TryAnotherConnectionrequest()
{
	if (m_recurseTryAnotherConnectionrequest) {
		return;
	}
	if (connectionattemps.size() < (unsigned)((thePrefs::IsSafeServerConnectEnabled()) ? 1 : 2)) {

		CServer *next_server = used_list->GetNextServer(m_bTryObfuscated);

		if (thePrefs::AutoConnectStaticOnly()) {
			while (next_server && !next_server->IsStaticMember()) {
				next_server = used_list->GetNextServer(m_bTryObfuscated);
			}
		}

		if (!next_server) {
			if (connectionattemps.empty()) {
				// In static-only mode only static servers were attempted, so say
				// so rather than implying the whole list failed.
				const bool staticOnly = thePrefs::AutoConnectStaticOnly();
				if (m_bTryObfuscated && !thePrefs::IsClientCryptLayerRequired()) {
					AddLogLineC(staticOnly
							    ? _("Failed to connect to all obfuscated static "
								"servers "
								"listed. Making another pass without "
								"obfuscation.")
							    : _("Failed to connect to all obfuscated servers "
								"listed. "
								"Making another pass without obfuscation."));
					// Try all servers on the non-obfuscated port next. Bounded:
					// one extra pass with different parameters, after which the
					// wrap-around below takes over.
					m_recurseTryAnotherConnectionrequest = true;
					m_bTryObfuscated = false;
					ConnectToAnyServer(false, true);
					m_recurseTryAnotherConnectionrequest = false;
				} else {
					// No "making another pass" here any more: the next one is
					// the timer's, below.
					AddLogWarningC(
						staticOnly ? _("Failed to connect to all static servers "
							       "listed.")
							   : _("Failed to connect to all servers listed."));
					// Wait before starting over rather than restarting the
					// sweep here. Every server having failed says nothing about
					// when one will answer, and with the link down they all
					// fail the moment they are tried -- so the immediate
					// restart this replaces meant a full pass per second for as
					// long as the outage lasted. The same timer the
					// CS_FATALERROR path uses, so a caller that switched auto-
					// reconnect off gets what it asked for. StopConnectionTry()
					// first, since it stops the timer and would undo an earlier
					// arm.
					StopConnectionTry();
					if (thePrefs::Reconnect()) {
						AddLogLineN(
							CFormat(wxPLURAL(
								"Automatic connection to server will retry "
								"in %d second",
								"Automatic connection to server will retry "
								"in %d seconds",
								CS_RETRYCONNECTTIME)) %
							CS_RETRYCONNECTTIME);
						m_idRetryTimer.Start(1000 * CS_RETRYCONNECTTIME);
					}
				}
			}
			return;
		}

		ConnectToServer(next_server, true, !m_bTryObfuscated);
	}
}

void CServerConnect::ConnectToAnyServer(bool prioSort, bool bNoCrypt)
{
	if (!thePrefs::GetNetworkED2K()) {
		AddLogLineC(_("eD2k network disabled on preferences, not connecting."));
		return;
	}
	if (!theApp->ipfilter->IsReady()) {
		// do it later when ipfilter is up
		theApp->ipfilter->ConnectToAnyServerWhenReady();
		return;
	}

	StopConnectionTry();
	Disconnect();
	connecting = true;
	singleconnecting = false;
	m_bTryObfuscated = thePrefs::IsServerCryptLayerTCPRequested() && !bNoCrypt;

	// Barry - Only auto-connect to static server option
	if (thePrefs::AutoConnectStaticOnly()) {
		bool anystatic = false;
		CServer *next_server;
		used_list->ResetServerPos();
		while ((next_server = used_list->GetNextServer(false)) != NULL) {
			if (next_server->IsStaticMember()) {
				anystatic = true;
				break;
			}
		}
		if (!anystatic) {
			connecting = false;
			AddLogWarningC(_("No valid servers to which to connect found in server list"));
			return;
		}
	}

	if (thePrefs::Score() && prioSort) {
		used_list->Sort();
	}

	used_list->ResetServerPos();

	if (used_list->GetServerCount() == 0) {
		connecting = false;
		AddLogWarningC(_("No valid servers to which to connect found in server list"));
		return;
	}

	theApp->listensocket->Process();

	TryAnotherConnectionrequest();
}

void CServerConnect::ConnectToServer(CServer *server, bool multiconnect, bool bNoCrypt)
{
	if (!thePrefs::GetNetworkED2K()) {
		AddLogLineC(_("eD2k network disabled on preferences, not connecting."));
		return;
	}

	if (!multiconnect) {
		StopConnectionTry();
		Disconnect();
	}
	connecting = true;
	singleconnecting = !multiconnect;

	CServerSocket *newsocket = new CServerSocket(this, thePrefs::GetProxyData());
	m_lstOpenSockets.push_back(newsocket);
	// Before the call: it ends the attempt itself when the server is refused.
	connectionattemps.emplace(GetTickCount64(), newsocket);
	newsocket->ConnectToServer(server, bNoCrypt);
}

void CServerConnect::StopConnectionTry()
{
	connectionattemps.clear();
	connecting = false;
	singleconnecting = false;
	// Every sweep ends here, so this is where the DNS evidence expires. Outside a sweep nothing
	// has proved the resolver works, and a manual connect judged on a sweep that ran while the
	// link was up would blame a name that cannot resolve now -- three of those delete the
	// server.
	m_hostnameResolvedThisSweep = false;

	if (m_idRetryTimer.IsRunning()) {
		m_idRetryTimer.Stop();
	}

	// close all currently opened sockets except the one which is connected to our current server
	for (SocketsList::iterator it = m_lstOpenSockets.begin(); it != m_lstOpenSockets.end();) {
		CServerSocket *pSck = *it++;
		if (pSck == connectedsocket) // don't destroy socket which is connected to server
			continue;
		if (pSck->m_bIsDeleting ==
			false) // don't destroy socket if it is going to destroy itself later on
			DestroySocket(pSck);
	}
}

static CServerPortRecheck::SEvidence OpenPortEvidence()
{
	CServerPortRecheck::SEvidence evidence;
	// In LAN mode Kad calls us open without a test.
	evidence.kadOpen = Kademlia::CKademlia::IsConnected() && !Kademlia::CKademlia::IsRunningInLANMode() &&
			   !Kademlia::CKademlia::IsFirewalled();
	evidence.mappings = theApp->TCPPortMappings();
	return evidence;
}

void CServerConnect::ConnectionEstablished(CServerSocket *sender)
{
	if (connecting == false) {
		// we are already connected to another server
		DestroySocket(sender);
		return;
	}

	if (sender->GetConnectionState() == CS_WAITFORLOGIN) {
		AddLogLineN(CFormat(_("Connected to %s (%s:%i), sending login request")) %
			    sender->cur_server->GetListName() % sender->cur_server->GetFullIP() %
			    sender->GetConnectPort());

		// A new server connection is the moment our outward-facing address is most likely
		// to have just changed -- a reconnect after a link came back up lands here. Peers
		// reached through it will start telling us what address they see, and their claims
		// are only believed against the set published here.
		RefreshLocalPublicIPv6Addresses();
		// A router reboot can drop this connection and forget our pinhole without an event.
		theApp->RenewIPv6PinholesNow();

		CServer *update = theApp->serverlist->GetServerByAddress(
			sender->cur_server->GetAddress(), sender->cur_server->GetPort());
		if (update) {
			update->ResetFailedCount();
			Notify_ServerRefresh(update);
		}

		CMemFile data(256);
		data.WriteHash(thePrefs::GetUserHash());
		// Why pass an ID, if we are logging in?
		data.WriteUInt32(GetClientID());
		data.WriteUInt16(thePrefs::GetPort());

		uint32 tagcount = 4;
#ifdef ENABLE_IPV6
		// The login carries what the peers-facing decision allows; a probing server receives the
		// address it has to test at OP_IDCHANGE, so this needs no probe-flag guess from a previous
		// session.
		const SServerLoginIPv6Decision ipv6Login = DecideServerLoginIPv6(AdvertisedIPv6ForPeers());
		if (ipv6Login.advertise) {
			tagcount++;
		}
		sender->SetLoginIPv6(ipv6Login.advertise ? ipv6Login.address : CNetworkAddress::Absent());
#endif
#ifdef ENABLE_NAT_TRAVERSAL
#ifdef AMULE_NAT_TRAVERSAL
		const bool natTraversalOffered =
			NatServerHolePunch::OffersNatTraversal(true, thePrefs::GetEffectiveUDPPort());
#else
		const bool natTraversalOffered = false;
#endif
		// Opt in to ed2k-server's LowID hole punch: advertises our UDP port so another LowID
		// client's OP_LOWID_HOLEPUNCH_REQUEST can target us, even if we never send one ourselves.
		if (natTraversalOffered) {
			tagcount++;
		}
#endif
		const bool requestOfferFilesV1 = thePrefs::GetED2KAcceleratedPublication();
		sender->m_offerFilesPolicy.BeginLogin(requestOfferFilesV1);
		if (requestOfferFilesV1) {
			tagcount++;
		}
		data.WriteUInt32(tagcount);

		// Kry - Server doesn't support VBT tags afaik.
		// Not to mention we don't know its flags yet

		CTagString tagname(CT_NAME, thePrefs::GetUserNick());
		tagname.WriteTagToFile(&data);

		CTagInt32 tagversion(CT_VERSION, EDONKEYVERSION);
		tagversion.WriteTagToFile(&data);

		uint32 dwCryptFlags = 0;

		if (thePrefs::IsClientCryptLayerSupported()) {
			dwCryptFlags |= SRVCAP_SUPPORTCRYPT;
		}

		if (thePrefs::IsClientCryptLayerRequested()) {
			dwCryptFlags |= SRVCAP_REQUESTCRYPT;
		}

		if (thePrefs::IsClientCryptLayerRequired()) {
			dwCryptFlags |= SRVCAP_REQUIRECRYPT;
		}

		uint32 dwNatTraversalFlags = 0;
#ifdef ENABLE_NAT_TRAVERSAL
		// Opt in to the NAT callback, and to the wake keepalive, whose 0x1000 enrols us for 0x37
		// forwards that only the NAT callback path serves.
		m_announcedWakeKeepalive = natTraversalOffered;
		if (natTraversalOffered) {
			dwNatTraversalFlags = SRVCAP_NAT_CALLBACK | SRVCAP_WAKE_KEEPALIVE;
		}
#endif

		// FLAGS for server connection
		CTagInt32 tagflags(CT_SERVER_FLAGS,
			CAPABLE_ZLIB | CAPABLE_AUXPORT | CAPABLE_NEWTAGS | CAPABLE_UNICODE |
				CAPABLE_LARGEFILES | dwCryptFlags | dwNatTraversalFlags);

		tagflags.WriteTagToFile(&data);

		// eMule Version (14-Mar-2004: requested by lugdunummaster (need for LowID clients which have
		// no chance to send an Hello packet to the server during the callback test))
		CTagInt32 tagMuleVersion(CT_EMULE_VERSION,
			(SO_AMULE << 24) | make_full_ed2k_version(VERSION_MJR, VERSION_MIN, VERSION_UPDATE));
		tagMuleVersion.WriteTagToFile(&data);

#ifdef ENABLE_IPV6
		if (ipv6Login.advertise) {
			std::uint8_t ipv6Bytes[16];
			ipv6Login.address.ToIPv6Bytes(ipv6Bytes);
			CTagHash tagIPv6(CT_MOD_IP_V6, CMD4Hash(ipv6Bytes));
			// Not restrictive: that mode silently drops a hash tag.
			tagIPv6.WriteTagToFile(&data, utf8strNone, false);
		}
#endif
#ifdef ENABLE_NAT_TRAVERSAL
		if (natTraversalOffered) {
			// CT_EMULE_UDPPORTS (0xF9): high 16 bits Kad UDP port, low 16 bits client UDP port.
			// aMule shares one UDP socket for both.
			const uint16 udpPort = thePrefs::GetEffectiveUDPPort();
			CTagInt32 tagUdpPorts(CT_EMULE_UDPPORTS,
				NatServerHolePunch::BuildUdpPortsLoginValue(udpPort, udpPort));
			tagUdpPorts.WriteTagToFile(&data);
		}
#endif

		if (requestOfferFilesV1) {
			CTagInt32("offerfiles_v", 1).WriteTagToFile(&data);
		}

		CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_LOGINREQUEST);
#ifdef DEBUG_CLIENT_PROTOCOL
		AddLogLineC("Client: OP_LOGINREQUEST");
		AddLogLineC(wxString("        Hash     : ") << thePrefs::GetUserHash().Encode());
		AddLogLineC(wxString("        ClientID : ") << GetClientID());
		AddLogLineC(wxString("        Port     : ") << thePrefs::GetPort());
		AddLogLineC(wxString("        User Nick: ") << thePrefs::GetUserNick());
		AddLogLineC(wxString("        Edonkey  : ") << EDONKEYVERSION);
#endif
		theStats::AddUpOverheadServer(packet->GetPacketSize());
		sender->m_portRecheck.Login(OpenPortEvidence(), ::GetTickCount64());
		SendPacket(packet, true, sender);
	} else if (sender->GetConnectionState() == CS_CONNECTED) {
		theStats::AddReconnect();
		theStats::GetServerConnectTimer()->ResetTimer();
		connected = true;
		AddLogLineC(CFormat(sender->IsObfusicating()
					    ? _("Obfuscated connection established on: %s (%s:%i)")
					    : _("Connection established on: %s (%s:%i)")) %
			    sender->cur_server->GetListName() % sender->cur_server->GetFullIP() %
			    sender->GetConnectPort());
		connectedsocket = sender;
		theApp->searchlist->ServerConnected();
#ifdef ENABLE_IPV6
		// The IPv6 status challenges belong to the connection that asked: a crypt ping that timed
		// out on the previous server must not force this server's first IPv6 request to the plain
		// route. ConnectionFailed() (CS_DISCONNECTED) leaves them armed; every login clears them
		// here.
		if (serverudpsocket) {
			serverudpsocket->ClearStatusChallengeIPv6();
		}
#endif
#ifdef ENABLE_NAT_TRAVERSAL
		// Target IDs belong to this server session; a reconnect starts with no pending punch.
		ResetLowIdHolePunchState();
		// Send the first keepalive right away instead of waiting for the 60 s timer in
		// CamuleApp::OnCoreTimer: without it the server only has the UDP port from the login
		// tag until that timer first fires, which is wrong behind a NAT that rebinds ports.
		TrySendLowIdHolePunchKeepalive();
#endif

		StopConnectionTry();

		CServer *update = theApp->serverlist->GetServerByAddress(
			connectedsocket->cur_server->GetAddress(), sender->cur_server->GetPort());
		if (update) {
			Notify_ServerHighlight(update, true);
		}

		theApp->sharedfiles->ClearED2KPublishInfo();

		Notify_ServerRemoveDead();

		// tecxx 1609 2002 - serverlist update
		if (thePrefs::AddServersFromServer()) {
			CPacket *packet = new CPacket(OP_GETSERVERLIST, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadServer(packet->GetPacketSize());
			SendPacket(packet, true);
#ifdef DEBUG_CLIENT_PROTOCOL
			AddLogLineC("Client: OP_GETSERVERLIST");
#endif
		}
	}

	theApp->ShowConnectionState();
}

bool CServerConnect::SendPacket(CPacket *packet, bool delpacket, CServerSocket *to)
{
	if (!to) {
		if (connected) {
			return connectedsocket->TrySendPacket(packet, delpacket, true);
		} else {
			if (delpacket) {
				delete packet;
			}

			return false;
		}
	} else {
		return to->TrySendPacket(packet, delpacket, true);
	}
}

bool CServerConnect::SendUDPPacket(
	CPacket *packet, CServer *host, bool delpacket, bool rawpacket, uint16 port_offset)
{
	if (connected) {
		serverudpsocket->SendPacket(packet, host, delpacket, rawpacket, port_offset);
	} else if (delpacket) {
		delete packet;
	}

	return true;
}

#ifdef ENABLE_IPV6
CNetworkAddress CServerConnect::GetConnectedServerIPv6() const
{
	if (connected && connectedsocket) {
		return connectedsocket->GetServerIPv6();
	}
	return CNetworkAddress::Absent();
}

bool CServerConnect::IPv6ObfuscatedCryptPingTimedOut() const
{
	if (serverudpsocket == nullptr) {
		return false;
	}
	return ServerUDPIPv6::ObfuscatedChallengeInFlightTimedOut(
		serverudpsocket->GetIPv6ObfuscatedChallengeSentMs(), ::GetTickCount64());
}

void CServerConnect::FallbackIPv6CryptPingIfPastWindow()
{
	if (connectedsocket == nullptr || serverudpsocket == nullptr) {
		return;
	}
	// The window reason is stated once at ShouldSendIPv6PlainFallback().
	if (!ServerUDPIPv6::ShouldSendIPv6PlainFallback(serverudpsocket->GetIPv6ObfuscatedChallengeSentMs(),
		    ::GetTickCount64(),
		    serverudpsocket->IPv6PlainRequestInFlight())) {
		return;
	}
	CServer *server = GetCurrentServer();
	CServer *entry = server != nullptr ? theApp->serverlist->GetServerMatching(*server) : nullptr;
	if (entry == nullptr) {
		return;
	}
	// The plain fallback of the IPv6 crypt ping, on the tick's clock: the IPv4 branch's wait is
	// not this request's window, and an answered IPv4 crypt ping reschedules the round for hours.
	PingServerOverIPv6(entry, 0x55AA0000 + GetRandomUint16(), true);
}

bool CServerConnect::CanPingServerIPv6(const CNetworkAddress &serverIPv6) const
{
	const bool canPing = PeerAddressing::CanKeyEd2kUdpOnIPv6(serverIPv6);
	ServerUDPIPv6::PingFacts facts;
	facts.serverIPv6 = serverIPv6;
	// The address comes from the server, so it may be a third party's: the server IP filter,
	// as for the NAT-T keepalive.
	facts.serverIPv6Filtered = canPing && theApp->ipfilter->IsFiltered(serverIPv6, true);
	facts.socketIPv6Open = serverudpsocket->BoundHost() == "[::]";
	// Pinned to the NAT-T source like the 0x9F the answer feeds, so the answer arrives on the
	// source the /64 key is stamped with: a firewalled host advertises none, and the chosen local
	// one is what the obfuscated keepalive leaves from.
	facts.ownIPv6 = PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6());
	return ServerUDPIPv6::ShouldPingServerOverIPv6(facts);
}

namespace
{
// The crypt ping: its reply is keyed with the challenge, so that must not be guessable.
CPacket *NewCryptPing(uint32 &challenge)
{
	challenge = GetRandomUint32();
	if (challenge == 0) {
		challenge++;
	}
	std::vector<uint8_t> padding(rand() % 16);
	for (uint8_t &byte : padding) {
		byte = static_cast<uint8_t>(rand());
	}
	const std::vector<uint8_t> ping = ServerUDPIPv6::BuildCryptPing(challenge, padding);
	// CPacket only carries the raw bytes: they are not read as a protocol and an opcode.
	CPacket *packet = new CPacket(ping[1], ping.size() - 2, ping[0]);
	packet->CopyToDataBuffer(0, ping.data() + 2, ping.size() - 2);
	return packet;
}
} // namespace

void CServerConnect::PingServerOverIPv6(const CServer *server, uint32 challenge, bool plainFallback)
{
	if (server == nullptr || !IsCurrentServer(server) || !serverudpsocket) {
		return;
	}
	const CNetworkAddress serverIPv6 = GetConnectedServerIPv6();
	if (!CanPingServerIPv6(serverIPv6)) {
		// Do not leave an old challenge armed.
		serverudpsocket->ClearStatusChallengeIPv6();
		return;
	}

	ServerUDPIPv6::RouteFacts route;
	route.serverNattIPv6Flags = connectedsocket->GetNattIPv6Flags();
	route.serverCryptLayerUDPEnabled = thePrefs::IsServerCryptLayerUDPEnabled();
	// The obfuscated round of the last status request went unanswered past its window: this
	// request takes the plain fallback to TCP+4, as the IPv4 crypt ping does after its
	// unanswered round. plainFallback forces the same route when the 5 s tick asks it, because the
	// connected server's crypt ping is past its window and unanswered (ShouldSendIPv6PlainFallback).
	route.obfuscatedInFlightTimedOut =
		ServerUDPIPv6::RequestRouteIsPlain(plainFallback, IPv6ObfuscatedCryptPingTimedOut());
	if (ServerUDPIPv6::ChooseStatusRoute(route) == ServerUDPIPv6::StatusRoute::Obfuscated) {
		// The crypt ping of the IPv4 round, to the server's obfuscation port TCP + 12. Its
		// challenge has its own slot: the plain request keeps working beside it.
		uint32 cryptChallenge = 0;
		CPacket *cryptPacket = NewCryptPing(cryptChallenge);
		const uint32 cryptSize = cryptPacket->GetPacketSize();
		const uint16 cryptPort =
			static_cast<uint16>(server->GetPort() + ServerUDPIPv6::kCryptPingPortOffset);
		AddDebugLogLineN(logServerUDP,
			CFormat(">> Sending OP__GlobServStatReq (obfuscated) over IPv6 to %s") %
				AddressWithPort(serverIPv6.ToWxString(), cryptPort));
		if (serverudpsocket->SendCryptPingIPv6(cryptPacket, serverIPv6, cryptPort, cryptChallenge)) {
			theStats::AddUpOverheadServer(cryptSize);
		}
		return;
	}

	CPacket *packet = new CPacket(OP_GLOBSERVSTATREQ, 4, OP_EDONKEYPROT);
	packet->CopyUInt32ToDataBuffer(challenge);
	const uint32 size = packet->GetPacketSize();
	// The server answers from the same UDP port as for IPv4: TCP + 4.
	const uint16 port = static_cast<uint16>(server->GetPort() + 4);
	AddDebugLogLineN(logServerUDP,
		CFormat(">> Sending OP__GlobServStatReq over IPv6 to %s") %
			AddressWithPort(serverIPv6.ToWxString(), port));
	if (serverudpsocket->SendStatusRequestIPv6(packet, serverIPv6, port, challenge)) {
		theStats::AddUpOverheadServer(size);
	}
}

bool CServerConnect::PrepareForeignCallbackIPv6(CServer &server)
{
	if (!serverudpsocket || !PeerAddressing::CanKeyEd2kUdpOnIPv6(PeerAddressing::NatTSourceIPv6(
					GetSocketAdvertisedIPv6(), GetSocketLocalIPv6()))) {
		return false;
	}
	if (!server.IsDescribed()) {
		switch (ServerUDPIPv6::NextDescriptionStep(
			server.GetDescriptionAskedAt(), ::GetTickCount64())) {
		case ServerUDPIPv6::DescriptionStep::Ask:
			serverudpsocket->RequestDescription(server);
			return true;
		case ServerUDPIPv6::DescriptionStep::Wait:
			return true;
		case ServerUDPIPv6::DescriptionStep::GiveUp:
			return false;
		}
	}
	if (!ServerNatTIPv6::ForeignCallbackOverIPv6(server.GetDescribedNattIPv6Flags()) ||
		!CanPingServerIPv6(server.GetDescribedIPv6())) {
		return false;
	}
	const bool keyIsGood =
		server.GetDescribedServerKeyUDP64() != 0 &&
		!ServerUDPIPv6::ForeignKeyIsOld(server.GetServerKeyUDP64Time(), ::GetTickCount64());
	if (keyIsGood || !serverudpsocket->MaySendForeignKeyPing(server)) {
		return true;
	}
	uint32 challenge = 0;
	CPacket *ping = NewCryptPing(challenge);
	const uint32 size = ping->GetPacketSize();
	AddDebugLogLineN(logServerUDP,
		"Asking " + server.GetListName() + " for its IPv6 UDP key at " +
			AddressWithPort(server.GetDescribedIPv6().ToWxString(),
				static_cast<uint16>(server.GetPort() + ServerUDPIPv6::kCryptPingPortOffset)));
	if (serverudpsocket->SendForeignKeyPing(ping, server, challenge)) {
		theStats::AddUpOverheadServer(size);
	}
	return true;
}
#endif

void CServerConnect::ConnectionFailed(CServerSocket *sender)
{
	if (connecting == false && sender != connectedsocket) {
		// just return, cleanup is done by the socket itself
		return;
	}
	CServer *pServer = theApp->serverlist->GetServerByAddress(
		sender->cur_server->GetAddress(), sender->cur_server->GetPort());
	switch (sender->GetConnectionState()) {
	case CS_FATALERROR:
		AddLogErrorC(_("Fatal Error while trying to connect. Internet connection might be down"));
		break;
	case CS_DISCONNECTED:
		theApp->sharedfiles->ClearED2KPublishInfo();
		AddLogLineN(CFormat(_("Lost connection to %s (%s:%i)")) % sender->cur_server->GetListName() %
			    sender->cur_server->GetFullIP() % sender->cur_server->GetPort());

		if (pServer) {
			Notify_ServerHighlight(pServer, false);
		}
		break;
	case CS_SERVERDEAD:
		AddLogLineN(CFormat(_("%s (%s:%i) appears to be dead.")) % sender->cur_server->GetListName() %
			    sender->cur_server->GetFullIP() % sender->cur_server->GetPort());

		if (pServer) {
			pServer->AddFailedCount();
			Notify_ServerRefresh(pServer);
		}
		break;
	case CS_ERROR:
		break;
	case CS_SERVERFULL:
		AddLogLineN(CFormat(_("%s (%s:%i) appears to be full.")) % sender->cur_server->GetListName() %
			    sender->cur_server->GetFullIP() % sender->cur_server->GetPort());

		break;
	case CS_NOTCONNECTED:;
		break;
	}

	// IMPORTANT: mark this socket not to be deleted in StopConnectionTry(),
	// because it will delete itself after this function!
	sender->m_bIsDeleting = true;

	switch (sender->GetConnectionState()) {
	case CS_FATALERROR: {
		bool autoretry = !singleconnecting;
		StopConnectionTry();
		if ((thePrefs::Reconnect()) && (autoretry) && (!m_idRetryTimer.IsRunning())) {
			AddLogLineN(CFormat(wxPLURAL("Automatic connection to server will retry in %d second",
					    "Automatic connection to server will retry in %d seconds",
					    CS_RETRYCONNECTTIME)) %
				    CS_RETRYCONNECTTIME);
			m_idRetryTimer.Start(1000 * CS_RETRYCONNECTTIME);
		}
		break;
	}
	case CS_DISCONNECTED: {
		theApp->sharedfiles->ClearED2KPublishInfo();
		connected = false;
		Notify_ServerHighlight(sender->cur_server, false);
		if (connectedsocket) {
			connectedsocket->Close();
		}
		connectedsocket = NULL;
		theApp->searchlist->StopSearch(true);
		Notify_SearchCancel();
		theStats::GetServerConnectTimer()->StopTimer();
		if (thePrefs::Reconnect() && !connecting) {
			ConnectToAnyServer();
		}

		AddLogLineC(_("Connection lost"));
		break;
	}
	case CS_ERROR:
	case CS_NOTCONNECTED: {
		if (!connecting)
			break;
		AddLogLineN(CFormat(_("Connecting to %s (%s:%i) failed.")) % sender->info %
			    sender->cur_server->GetFullIP() % sender->cur_server->GetPort());
	}
	/* fall through */
	case CS_SERVERDEAD:
	case CS_SERVERFULL: {
		if (!connecting) {
			break;
		}
		if (singleconnecting) {
			if (pServer && sender->IsServerCryptEnabledConnection() &&
				!thePrefs::IsClientCryptLayerRequired()) {
				// try reconnecting without obfuscation
				ConnectToServer(pServer, false, true);
				break;
			}

			StopConnectionTry();
			break;
		}

		ServerSocketMap::iterator it = connectionattemps.begin();
		while (it != connectionattemps.end()) {
			if (it->second == sender) {
				connectionattemps.erase(it);
				break;
			}
			++it;
		}
		TryAnotherConnectionrequest();
	}
	}
	theApp->ShowConnectionState();
}

void CServerConnect::CheckForTimeout()
{
	uint64 dwCurTick = GetTickCount64();

	ServerSocketMap::iterator it = connectionattemps.begin();
	while (it != connectionattemps.end()) {
		if (!it->second) {
			AddLogLineN(_("ERROR: Socket invalid at timeout check"));
			connectionattemps.erase(it);
			return;
		}

		// Not the difference: an attempt that this sweep has started is newer than dwCurTick.
		if (dwCurTick > it->first + CONSERVTIMEOUT) {
			const ServerSocketMap::iterator attempt = it++;
			CServerSocket *value = attempt->second;
			if (!value->IsSolving()) {
				// Retry with the server-list entry, not the socket-owned copy
				// which DestroySocket() deletes.
				CServer *retryServer = nullptr;
				if (singleconnecting && value->IsServerCryptEnabledConnection() &&
					!thePrefs::IsClientCryptLayerRequired()) {
					retryServer = theApp->serverlist->GetServerByAddress(
						value->cur_server->GetAddress(),
						value->cur_server->GetPort());
				}

				if (retryServer) {
					AddLogLineN(CFormat(_("Connection attempt to %s (%s:%i) timed out; "
							      "retrying without obfuscation.")) %
						    value->info % retryServer->GetFullIP() %
						    retryServer->GetPort());
				} else {
					AddLogLineN(
						CFormat(_("Connection attempt to %s (%s:%i) timed out.")) %
						value->info % value->cur_server->GetFullIP() %
						value->cur_server->GetPort());
				}

				connectionattemps.erase(attempt);
				if (retryServer) {
					DestroySocket(value);
					ConnectToServer(retryServer, false, true);
					// The retry replaced the whole attempt map, so this sweep is over.
					break;
				}

				TryAnotherConnectionrequest();
				DestroySocket(value);
			}
		} else {
			++it;
		}
	}
}

bool CServerConnect::Disconnect()
{
#ifdef ENABLE_IPV6
	if (serverudpsocket) {
		serverudpsocket->ClearStatusChallengeIPv6();
	}
#endif
	if (connected && connectedsocket) {
		theApp->sharedfiles->ClearED2KPublishInfo();

		connected = false;

		CServer *update = theApp->serverlist->GetServerByAddress(
			connectedsocket->cur_server->GetAddress(), connectedsocket->cur_server->GetPort());
		Notify_ServerHighlight(update, false);
		theApp->SetPublicIP(0);
#ifdef ENABLE_NAT_TRAVERSAL
		m_ipv6KeepalivePending = false;
#endif
		DestroySocket(connectedsocket);
		connectedsocket = NULL;
		theApp->ShowConnectionState();
		theStats::GetServerConnectTimer()->StopTimer();
		return true;
	} else {
		return false;
	}
}

CServerConnect::CServerConnect(CServerList *in_serverlist, amuleIPV4Address &address)
: m_idRetryTimer(theApp, ID_SERVER_RETRY_TIMER_EVENT)
{
	connectedsocket = NULL;
	used_list = in_serverlist;
	max_simcons = (thePrefs::IsSafeServerConnectEnabled()) ? 1 : 2;
	connecting = false;
	connected = false;
	clientid = 0;
	singleconnecting = false;
	m_recurseTryAnotherConnectionrequest = false;
	m_bTryObfuscated = thePrefs::IsServerCryptLayerTCPRequested();
	m_hostnameResolvedThisSweep = false;

	serverudpsocket = nullptr;
	if (thePrefs::GetNetworkED2K()) {
		InitServerUDPSocket(address);
	}
}

CServerConnect::~CServerConnect()
{
	m_idRetryTimer.Stop();
	StopConnectionTry();
	DestroySocket(connectedsocket);
	connectedsocket = NULL;
	delete serverudpsocket;
}

CServer *CServerConnect::GetConnectingServer() const
{
	if (connecting && connectionattemps.size() == 1) {
		return connectionattemps.begin()->second->cur_server;
	}
	return nullptr;
}

void CServerConnect::InitServerUDPSocket(amuleIPV4Address &address)
{
	if (!serverudpsocket) {
		serverudpsocket = new CServerUDPSocket(address, thePrefs::GetProxyData());
	}
}

wxString CServerConnect::ServerUDPSocketBoundHost()
{
	return serverudpsocket ? serverudpsocket->BoundHost() : wxString();
}

bool CServerConnect::RebindServerUDPSocket(const amuleIPV4Address &address)
{
	return !serverudpsocket || serverudpsocket->Rebind(address);
}

CServer *CServerConnect::GetCurrentServer()
{
	if (IsConnected() && connectedsocket) {
		return connectedsocket->cur_server;
	}
	return NULL;
}

bool CServerConnect::IsCurrentServer(const CServer *server)
{
	// The connection holds a copy of the list entry, so compare addresses, not pointers.
	const CServer *current = GetCurrentServer();
	return current != nullptr && ServerEndpoint::Matches(*server, *current);
}

#ifdef ENABLE_IPV6
void CServerConnect::UpdateAdvertisedIPv6(const std::optional<CNetworkAddress> &advertised)
{
	CServer *server = GetCurrentServer();
	if (!server || !connectedsocket) {
		return;
	}

	const CNetworkAddress &lastSentAddress = connectedsocket->GetLoginIPv6();
	const std::optional<CNetworkAddress> lastSent =
		lastSentAddress.IsPresent() ? std::optional<CNetworkAddress>(lastSentAddress) : std::nullopt;

	SServerIPv6UpdateDecision decision =
		DecideServerIPv6Update(server->SupportsIPv6Updates(), lastSent, advertised);
	if (!decision.send && ShouldRepeatIPv6ForReprobe(connectedsocket->IsIPv6ReprobeWanted(),
				      server->SupportsIPv6Updates(),
				      server->SupportsIPv6Probe(),
				      server->GetIPv6Verdict(),
				      server->GetIPv6VerdictAddress(),
				      lastSent,
				      advertised)) {
		decision.send = true;
		advertised->ToIPv6Bytes(decision.payload);
		AddLogLineN(CFormat("Asking the server to test %s again: an IPv6 pinhole opened after "
				    "its last test failed") %
			    advertised->ToWxString());
	}
	if (!decision.send) {
		return;
	}

	SendIPv6Update(decision);

	connectedsocket->SetLoginIPv6(advertised.value_or(CNetworkAddress::Absent()));
	// Any update answers the pinhole: a new address gets its own dial.
	connectedsocket->SetIPv6ReprobeWanted(false);
	// After the update: an address that follows a withdrawal needs a new opt-in.
	connectedsocket->TrySendIPv6CallbackOptIn();
}

void CServerConnect::SendIPv6Update(const SServerIPv6UpdateDecision &decision)
{
	CMemFile data;
	data.Write(decision.payload, sizeof(decision.payload));
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_IPV6_UPDATE);
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	AddDebugLogLineN(logServer, "Client: OP_IPV6_UPDATE");
	SendPacket(packet, true, connectedsocket);
}

void CServerConnect::NoteIPv6PinholeLost()
{
	CServer *server = GetCurrentServer();
	if (!server || !connectedsocket) {
		return;
	}
	const CNetworkAddress sent = connectedsocket->GetLoginIPv6();
	if (!ShouldReprobeAfterPinholeLoss(server->SupportsIPv6Updates(),
		    server->SupportsIPv6Probe(),
		    server->GetIPv6Verdict(),
		    server->GetIPv6VerdictAddress(),
		    sent)) {
		return;
	}
	AddLogLineN(CFormat("Asking the server to test %s again: our IPv6 pinhole was closed") %
		    sent.ToWxString());
	SServerIPv6UpdateDecision withdrawal;
	withdrawal.send = true;
	SendIPv6Update(withdrawal);
	SServerIPv6UpdateDecision resend;
	resend.send = true;
	sent.ToIPv6Bytes(resend.payload);
	SendIPv6Update(resend);
	// The withdrawal dropped our callback opt-in on the server.
	connectedsocket->SetLoginIPv6(CNetworkAddress::Absent());
	connectedsocket->SetLoginIPv6(sent);
	connectedsocket->SetIPv6ReprobeWanted(false);
	connectedsocket->TrySendIPv6CallbackOptIn();
	// Not advertised to peers until the new verdict arrives.
	server->SetIPv6Verdict(EServerIPv6Verdict::Probing, sent);
}

void CServerConnect::NoteIPv6PinholeOpened()
{
	if (GetCurrentServer() && connectedsocket) {
		connectedsocket->SetIPv6ReprobeWanted(true);
	}
}
#endif

void CServerConnect::SetClientID(uint32 newid)
{
	// A new ID can mean a new route, so peers may now see another IP.
	if (newid != clientid) {
		PublicIPAnswerVotes().Reset();
	}
	clientid = newid;

	if (!::IsLowID(newid)) {
		theApp->SetPublicIP(newid);
	}
}

void CServerConnect::DestroySocket(CServerSocket *pSck)
{
	if (pSck == NULL) {
		return;
	}
	m_lstOpenSockets.remove(pSck);
	pSck->Destroy();
}

bool CServerConnect::IsLocalServer(uint32 dwIP, uint16 nPort)
{
	if (IsConnected()) {
		if (connectedsocket->cur_server->GetIP() == dwIP &&
			connectedsocket->cur_server->GetPort() == nPort)
			return true;
	}
	return false;
}

void CServerConnect::KeepConnectionAlive()
{
	uint64 dwServerKeepAliveTimeout = thePrefs::GetServerKeepAliveTimeout();
	if (dwServerKeepAliveTimeout && connected && connectedsocket &&
		connectedsocket->connectionstate == CS_CONNECTED &&
		GetTickCount64() - connectedsocket->GetLastTransmission() >= dwServerKeepAliveTimeout) {
		// "Ping" the server if the TCP connection was not used for the specified interval with
		// an empty publish files packet -> recommended by lugdunummaster himself!

		CMemFile files(4);
		files.WriteUInt32(0); // nFiles

		CPacket *packet = new CPacket(files, OP_EDONKEYPROT, OP_OFFERFILES);
#ifdef DEBUG_CLIENT_PROTOCOL
		AddLogLineC("Client: OP_OFFERFILES");
#endif
		// Always try to compress the packet. This data is highly compressible (N * one MD4,
		// at least 3 string meta tags and 1 integer meta tag), the minimum for one
		// published file is ~100 bytes, and this runs rarely -- once on connecting to a
		// server, and when a file becomes shareable. If the compressed size is still >= the
		// original, the uncompressed packet is sent.
		theStats::AddUpOverheadServer(packet->GetPacketSize());
		connectedsocket->SendPacket(packet, true);

		AddDebugLogLineN(logServer, "Refreshing server connection");
	}
}

// true if the IP is one of a server which we currently try to connect to
bool CServerConnect::AwaitingTestFromIP(uint32 dwIP)
{
	ServerSocketMap::iterator it = connectionattemps.begin();

	while (it != connectionattemps.end()) {
		const CServerSocket *serversocket = it->second;
		if (serversocket && (serversocket->GetConnectionState() == CS_WAITFORLOGIN) &&
			(serversocket->GetServerIP() == dwIP)) {
			return true;
		}
		++it;
	}

	return connected && connectedsocket && connectedsocket->GetServerIP() == dwIP &&
	       connectedsocket->m_portRecheck.IsPending(::GetTickCount64());
}

bool CServerConnect::MayRecheckPort()
{
	if (!connected || !connectedsocket || !IsLowID() ||
		!(connectedsocket->cur_server->GetTCPFlags() & SRV_TCPFLG_FIREWALL_RECHECK)) {
		return false;
	}
	// The server tests the address it sees, which may be a proxy's. An IP that ends in .0 reads as a
	// LowID, so it cannot be a HighID.
	const uint32 publicIP = theApp->GetPublicIP(true);
	return !thePrefs::GetProxyData()->m_proxyEnable && (publicIP == 0 || !::IsLowID(publicIP));
}

void CServerConnect::SendPortRecheck()
{
	AddLogLineN(_("Asking the server to test your TCP port again."));
	CMemFile data(2);
	data.WriteUInt16(thePrefs::GetPort());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_RECHECKFIREWALL);
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	connectedsocket->m_portRecheck.Ask(OpenPortEvidence(), ::GetTickCount64());
	SendPacket(packet, true, connectedsocket);
}

void CServerConnect::ProcessPortRecheck()
{
	if (!connected || !connectedsocket) {
		return;
	}
	const uint64 now = ::GetTickCount64();
	if (connectedsocket->m_portRecheck.IsLoginDue(now)) {
		ConnectToAnyServer();
	} else if (connectedsocket->m_portRecheck.IsDue(OpenPortEvidence(), MayRecheckPort(), now)) {
		SendPortRecheck();
	}
}

bool CServerConnect::RecheckPortInsteadOfLogin()
{
	if (!MayRecheckPort()) {
		return false;
	}
	const uint64 now = ::GetTickCount64();
	if (!connectedsocket->m_portRecheck.IsPending(now)) {
		if (!connectedsocket->m_portRecheck.IsAnswerable(now)) {
			return connectedsocket->m_portRecheck.WasAnswered();
		}
		SendPortRecheck();
	}
	connectedsocket->m_portRecheck.LoginIfSilent();
	return true;
}

bool CServerConnect::IsConnectedObfuscated() const
{
	return connectedsocket != NULL && connectedsocket->IsObfusicating();
}

bool CServerConnect::IsLoggingInTo(uint32 dwIP, uint16 nPort) const
{
	return ServerEndpoint::IsLoginAttemptTo(
		connectionattemps,
		[](const CServerSocket &socket) { return socket.cur_server; },
		dwIP,
		nPort);
}

#ifdef ENABLE_NAT_TRAVERSAL
void CServerConnect::ResetLowIdHolePunchState()
{
	m_lowIdHolePunchPendingRequests = NatServerHolePunch::PendingRequestSet();
	m_lowIdHolePunchDialBacks = NatServerHolePunch::DialBackSchedule();
	m_lowIdHolePunchIPv6Fallbacks = NatServerHolePunch::IPv6FallbackDialSchedule();
	m_lowIdHolePunchExpectedEndpoints = NatServerHolePunch::ExpectedEndpointRegistry();
#ifdef AMULE_NAT_TRAVERSAL
	if (theApp->clientudp != nullptr) {
		theApp->clientudp->ResetServerPunchSchedules();
		theApp->clientudp->NoteServerSeenUdpIP(0);
		theApp->clientudp->NoteServerSeenUdpPort(0, 0);
	}
#endif
	m_pendingWakes = NatServerHolePunch::PendingWakeSet<NatCallback::ForwardedCallback>();
	m_holePunchKeepaliveBurst = NatServerHolePunch::KeepaliveBurst();
	m_lastIPv4ProofKeepaliveMs.reset();
	m_ipv6KeepalivePending = false;
	m_lastIPv6StatusReaskMs.reset();
	m_natCallbackRequestPacer = NatCallback::MakeNatCallbackRequestPacer();
	m_holePunchKeepaliveAwaitsServerKey = false;
	m_nextAwaitedServerKeyCheck = 0;
}

CServer *CServerConnect::ForeignCallbackServer(uint32 serverIp, uint16 serverPort, bool *awaitsKey)
{
	if (awaitsKey != nullptr) {
		*awaitsKey = false;
	}
	// Asked from Disconnected() at shutdown too, after the server list is gone. A login still in
	// progress is to our own server, which IsLocalServer() does not know yet.
	if (theApp->serverlist == nullptr || IsLocalServer(serverIp, serverPort) ||
		IsLoggingInTo(serverIp, serverPort)) {
		return nullptr;
	}
	CServer *server = theApp->serverlist->GetServerByIPTCP(serverIp, serverPort);
	if (server == nullptr) {
		return nullptr;
	}
	NatCallback::ForeignServerFacts facts;
	facts.inServerList = true;
	facts.udpFlags = server->GetUDPFlags();
	facts.serverKeyUdp = server->GetServerKeyUDP();
	facts.supportsObfuscationUdp = server->SupportsObfuscationUDP();
	facts.cryptLayerUdpEnabled = thePrefs::IsServerCryptLayerUDPEnabled();
	if (NatCallback::ForeignCallbackServerAwaitsKey(facts)) {
		theApp->serverlist->RecoverServerKeyUDP(server);
		if (awaitsKey != nullptr) {
			*awaitsKey = true;
		}
	}
	return NatCallback::ServerTakesForeignCallback(facts) ? server : nullptr;
}

bool CServerConnect::IsWakeKeepaliveActive()
{
	CServer *server = GetCurrentServer();
	return m_announcedWakeKeepalive && IsConnected() && server != nullptr &&
	       server->WaitsForWakeKeepalive() && server->IsNatCallbackActive();
}

void CServerConnect::StartWakeKeepalives()
{
	m_holePunchKeepaliveBurst.Start(::GetTickCount64());
}

#ifdef AMULE_NAT_TRAVERSAL
void CServerConnect::ProcessPunchesAndWakes()
{
	const std::uint64_t now = ::GetTickCount64();
	if (theApp->clientudp != nullptr) {
		theApp->clientudp->SendDuePunches(now);
	}
	for (std::size_t due = m_holePunchKeepaliveBurst.TakeDue(now); due > 0; --due) {
		TrySendLowIdHolePunchKeepalive(false);
	}
	TrySendPendingIPv6Keepalive(now);
	if (m_holePunchKeepaliveAwaitsServerKey && now >= m_nextAwaitedServerKeyCheck) {
		m_nextAwaitedServerKeyCheck = now + NatCallback::kAwaitedServerKeyCheckMs;
		RetryKeepaliveAwaitingServerKey();
	}
	for (const NatCallback::ForwardedCallback &unanswered : m_pendingWakes.TakeExpired(now)) {
		// No 0x61 followed: a NAT callback 0xA6 woke us, so dial as the NAT callback does.
		AddDebugLogLineN(logServer,
			CFormat("No OP_LOWID_HOLEPUNCH_INFO for wake from requester %u; dialling the "
				"NAT callback way") %
				unanswered.requesterId);
		if (theApp->clientudp != nullptr) {
			theApp->clientudp->DialNatCallbackPeer(unanswered);
		}
	}
}

namespace
{
#ifdef AMULE_NAT_IPV6_PUNCH
// Over either family: a stream the IPv4 dial brought up, or any other one from that peer.
bool PeerConnected(const NatPunch::VouchedPeer &peer)
{
	return theApp->clientlist->IsConnectedByHash(CMD4Hash(peer.userHash.data()));
}
#endif

// By the vouched hash when there is one: two peers behind one NAT can share an IP and a listen port.
bool DialBackPeerConnected(uint32 ip, const NatServerHolePunch::DialBackSchedule::Entry &due)
{
	if (due.peer.userHash == NatPunch::Hash{}) {
		const CUpDownClient *arrived = theApp->clientlist->FindClientByIP(ip, due.tcpPort);
		return arrived != nullptr && arrived->IsConnected();
	}
	const CClientList::SourceList clients =
		theApp->clientlist->GetClientsByHash(CMD4Hash(due.peer.userHash.data()));
	return std::any_of(clients.begin(), clients.end(), [ip](const CClientRef &ref) {
		const CUpDownClient *client = ref.GetClient();
		if (client == nullptr || !client->IsConnected()) {
			return false;
		}
		// A stream over IPv6 has no IPv4 to compare: the hash names the peer.
		const CNetworkAddress &remote = client->GetSocket()->GetRemoteAddress();
		return client->GetIP() == ip || (remote.IsIPv6() && !remote.IsIPv4Mapped());
	});
}
} // namespace

void CServerConnect::ProcessLowIdHolePunchDialBacks()
{
	const std::uint64_t now = ::GetTickCount64();
	for (const NatServerHolePunch::DialBackSchedule::Entry &due :
		m_lowIdHolePunchDialBacks.TakeDue(now)) {
		const uint32 ip = PeekUInt32(due.peerIP.data());
		if (DialBackPeerConnected(ip, due)) {
			continue;
		}
		if (m_rendezvousActionLimiter.Admit(now)) {
			theApp->clientudp->DialRendezvousPeer(ip, due.tcpPort, due.udpPort, due.peer);
		}
	}
#ifdef AMULE_NAT_IPV6_PUNCH
	// Our own 0x60 already spent the action budget of these dials.
	for (const NatServerHolePunch::IPv6FallbackDialSchedule::Entry &due :
		m_lowIdHolePunchIPv6Fallbacks.TakeDue(now)) {
		if (PeerConnected(due.peer)) {
			continue;
		}
		AddDebugLogLineN(logServer,
			"No stream from the IPv4 dial of OP_LOWID_HOLEPUNCH_INFO; dialling its IPv6 "
			"endpoint " +
				AddressWithPort(due.address.ToWxString(), due.udpPort));
		theApp->clientudp->DialRendezvousPeerIPv6(due.address, due.udpPort, due.peer);
	}
#endif
}

#endif

#ifdef AMULE_NAT_IPV6_PUNCH
namespace
{
// The proof 0x9F over IPv6, so the server stores the datagram's source as our IPv6 endpoint. It takes
// the counter at this moment, seconds after the IPv4 one (see kIPv6KeepaliveGapMs). The decision is
// taken here, from what the socket holds now: an OP_SERVERIDENT that withdrew the bit or the address
// stops it. Plain unless obfuscation is required, when it goes obfuscated to the UDP obfuscation
// port of the server's IPv6 status answer, or not at all.
void SendIPv6HolePunchKeepalive(const NatServerHolePunch::KeepaliveFacts &keepalive,
	bool keepaliveProof,
	CServerSocket &socket,
	const CServer &server,
	const NatPunch::Hash &ownHash,
	const NatPunch::Hash &sessionToken)
{
	const CNetworkAddress &serverIPv6 = socket.GetServerIPv6();
	const bool canSend = PeerAddressing::CanKeyEd2kUdpOnIPv6(serverIPv6);
	// The /64 key and its port live on the server-list entry, where the IPv6 status answer wrote
	// them through this same resolver, not on the connection's copy; the IPv4 keepalive below
	// resolves its entry by address instead.
	const CServer *const entry = theApp->serverlist->GetServerMatching(server);
	const uint32 keyUDP64 = entry != nullptr ? entry->GetServerKeyUDP64() : 0;
	const uint16 obfuscationPortUDP64 = entry != nullptr ? entry->GetObfuscationPortUDP64() : 0;
	const NatServerHolePunch::IPv6KeepaliveFacts facts{ keepalive,
		keepaliveProof,
		socket.GetNattIPv6Flags(),
		serverIPv6,
		canSend && theApp->ipfilter->IsFiltered(serverIPv6, true),
		PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6()),
		thePrefs::IsClientCryptLayerRequired(),
		keyUDP64,
		obfuscationPortUDP64 };
	// One route or the other, never both: the plain predicate excludes "require obfuscation" and
	// the obfuscated one requires it, so under "require" a missing key or port sends nothing.
	const bool obfuscate = facts.obfuscationRequired;
	if (!(obfuscate ? NatServerHolePunch::ShouldSendObfuscatedIPv6Keepalive(facts)
			: NatServerHolePunch::ShouldSendIPv6Keepalive(facts))) {
		if (obfuscate) {
			// The keepalive was due but for the /64 key or port: ask the connected server
			// for its IPv6 status, at most once per UDPSERVSTATMINREASKTIME.
			theApp->serverconnect->TryReaskIPv6ServerStatus(facts, server);
		}
		return;
	}

	const std::vector<std::uint8_t> payload = NatServerHolePunch::BuildKeepaliveProof(
		ownHash, sessionToken, socket.NextNattKeepaliveCounter());
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, NatServerUdp::OP_NATT_KEEPALIVE);
	if (obfuscate) {
		// The port the IPv6 status answer carried, not the server's TCP port + 4: the server reads
		// the server-way obfuscated datagrams at its obfuscation UDP port. "Require obfuscation"
		// implies the server crypt layer is on and the key is nonzero, so EncryptSendServer() has
		// what it asserts it needs.
		const uint16 obfuscationPort = facts.obfuscationPortUDP64;
		AddDebugLogLineN(logServer,
			CFormat("Client UDP socket: obfuscated OP_NATT_KEEPALIVE with proof to %s") %
				AddressWithPort(serverIPv6.ToWxString(), obfuscationPort));
		theStats::AddUpOverheadServer(theApp->clientudp->SendServerWayObfuscatedIPv6(
			packet, serverIPv6, obfuscationPort, facts.serverKeyUDP64));
		return;
	}
	const uint16 serverUdpPort = static_cast<uint16>(server.GetPort() + 4);
	const uint32 size = packet->GetPacketSize();
	AddDebugLogLineN(logServer,
		CFormat("Client UDP socket: OP_NATT_KEEPALIVE with proof to %s") %
			AddressWithPort(serverIPv6.ToWxString(), serverUdpPort));
	// natT: the source is the one the punches use, which the server hands to our peers.
	if (theApp->clientudp->TrySendPacket(
		    packet, serverIPv6, serverUdpPort, false, nullptr, false, 0, true)) {
		theStats::AddUpOverheadServer(size);
	}
}
} // namespace
#endif

NatServerHolePunch::KeepaliveFacts CServerConnect::CurrentKeepaliveFacts(const CServer &server)
{
#ifdef AMULE_NAT_TRAVERSAL
	const bool canDial = true;
#else
	const bool canDial = false;
#endif
	return { IsConnected(),
		server.SupportsLowIdHolePunch(),
		::IsLowID(GetClientID()),
		thePrefs::GetEffectiveUDPPort(),
		canDial,
		IsWakeKeepaliveActive() };
}

void CServerConnect::TrySendPendingIPv6Keepalive(uint64 now)
{
#ifdef AMULE_NAT_IPV6_PUNCH
	if (!m_ipv6KeepalivePending) {
		return;
	}
	CServer *server = GetCurrentServer();
	if (server == nullptr || connectedsocket == nullptr || !IsConnected() ||
		theApp->clientudp == nullptr) {
		m_ipv6KeepalivePending = false;
		return;
	}
	const NatServerHolePunch::IPv6KeepaliveTimingFacts timing{
		m_ipv6KeepalivePending, now, m_lastIPv4ProofKeepaliveMs, m_holePunchKeepaliveBurst.NextDue()
	};
	if (!NatServerHolePunch::ShouldSendPendingIPv6Keepalive(timing)) {
		return;
	}
	m_ipv6KeepalivePending = false;
	const std::optional<NatPunch::Hash> &sessionToken = connectedsocket->GetNattSessionToken();
	if (!sessionToken || !connectedsocket->UsesNattKeepaliveProof()) {
		return;
	}
	NatPunch::Hash ownHash{};
	std::copy_n(thePrefs::GetUserHash().GetHash(), ownHash.size(), ownHash.begin());
	SendIPv6HolePunchKeepalive(
		CurrentKeepaliveFacts(*server), true, *connectedsocket, *server, ownHash, *sessionToken);
#else
	(void)now;
#endif
}

#ifdef AMULE_NAT_IPV6_PUNCH
void CServerConnect::TryReaskIPv6ServerStatus(
	const NatServerHolePunch::IPv6KeepaliveFacts &facts, const CServer &server)
{
	const uint64 now = ::GetTickCount64();
	if (!NatServerHolePunch::ShouldReaskIPv6ServerStatus(facts, m_lastIPv6StatusReaskMs, now)) {
		return;
	}
	m_lastIPv6StatusReaskMs = now;
	// The route is the one of a status ping round (PingServerOverIPv6() chooses it with
	// ChooseStatusRoute(), the plain fallback after a timed-out crypt ping included). The plain
	// request carries the same challenge shape: the 0x55AA bytes make the server answer in the
	// extended form, and the answer carries the /64 key and port this waits for.
	PingServerOverIPv6(&server, 0x55AA0000 + GetRandomUint16());
}
#endif

void CServerConnect::TrySendLowIdHolePunchKeepalive(bool regular)
{
	if (theApp->clientudp == nullptr) {
		return;
	}
	// The flag words live on cur_server; the keepalive needs no other server-UDP fields.
	CServer *server = GetCurrentServer();
	if (server == nullptr) {
		return;
	}
	const NatServerHolePunch::KeepaliveFacts facts = CurrentKeepaliveFacts(*server);
	if (!NatServerHolePunch::ShouldSendKeepalive(facts)) {
		return;
	}

	NatPunch::Hash ownHash{};
	std::copy_n(thePrefs::GetUserHash().GetHash(), ownHash.size(), ownHash.begin());
	const std::optional<NatPunch::Hash> &sessionToken = connectedsocket->GetNattSessionToken();
	const bool keepaliveProof = sessionToken && connectedsocket->UsesNattKeepaliveProof();
	const std::vector<std::uint8_t> payload =
		keepaliveProof ? NatServerHolePunch::BuildKeepaliveProof(
					 ownHash, *sessionToken, connectedsocket->NextNattKeepaliveCounter())
			       : NatServerHolePunch::BuildKeepalive(ownHash);
	if (keepaliveProof) {
		m_lastIPv4ProofKeepaliveMs = ::GetTickCount64();
	}
	const char *const form = keepaliveProof ? " with proof" : "";
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, NatServerUdp::OP_NATT_KEEPALIVE);

	// The server UDP fields are updated on the server-list entry, not on cur_server's snapshot.
	CServer *serverListEntry =
		theApp->serverlist->GetServerByAddress(server->GetAddress(), server->GetPort());
	const NatServerHolePunch::KeepaliveCryptFacts cryptFacts{ IsWakeKeepaliveActive(),
		thePrefs::IsServerCryptLayerUDPEnabled(),
		serverListEntry != nullptr ? serverListEntry->GetServerKeyUDP() : 0,
		serverListEntry != nullptr && serverListEntry->SupportsObfuscationUDP(),
		keepaliveProof,
		thePrefs::IsClientCryptLayerRequired() };
	m_holePunchKeepaliveAwaitsServerKey = NatServerHolePunch::KeepaliveAwaitsServerKey(cryptFacts);
	if (m_holePunchKeepaliveAwaitsServerKey) {
		theApp->serverlist->RecoverServerKeyUDP(serverListEntry);
	}
	if (NatServerHolePunch::ShouldObfuscateKeepalive(cryptFacts)) {
		const uint16 obfuscationPort = serverListEntry->GetObfuscationPortUDP();
		AddDebugLogLineN(logServer,
			CFormat("Client UDP socket: obfuscated OP_NATT_KEEPALIVE%s to %s") % form %
				Uint32_16toStringIP_Port(server->GetIP(), obfuscationPort));
		theStats::AddUpOverheadServer(theApp->clientudp->SendServerWayObfuscated(
			packet, server->GetIP(), obfuscationPort, cryptFacts.serverKeyUdp));
#ifdef AMULE_NAT_IPV6_PUNCH
		// This proof went out obfuscated, so under "require obfuscation" the IPv6 copy is owed
		// through the same gap: the tick sends it obfuscated when the server announced bit 0x02
		// and the /64 key and port arrived (ShouldSendObfuscatedIPv6Keepalive()). Without
		// "require" nothing arms here, exactly as before this step: the plain IPv6 copy rides a
		// plain IPv4 send only.
		if (cryptFacts.obfuscationRequired && keepaliveProof && regular) {
			m_ipv6KeepalivePending = true;
		}
#endif
		return;
	}
	if (cryptFacts.obfuscationRequired) {
		// One that awaits only the key goes once it arrives (RetryKeepaliveAwaitingServerKey()).
		AddDebugLogLineN(logServer,
			CFormat("Client UDP socket: OP_NATT_KEEPALIVE%s not sent, it cannot be obfuscated") %
				form);
		delete packet;
		return;
	}

	const uint16 serverUdpPort = static_cast<uint16>(server->GetPort() + 4);
	AddDebugLogLineN(logServer,
		CFormat("Client UDP socket: OP_NATT_KEEPALIVE%s to %s") % form %
			Uint32_16toStringIP_Port(server->GetIP(), serverUdpPort));
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	theApp->clientudp->SendPacket(packet, server->GetIP(), serverUdpPort, false, nullptr, false, 0);
#ifdef AMULE_NAT_IPV6_PUNCH
	// The plain route arms its own IPv6 copy, seconds later (TrySendPendingIPv6Keepalive()), and
	// only a regular keepalive leaves one pending; the obfuscated branch above arms the copy that
	// "require obfuscation" owes.
	if (keepaliveProof && regular) {
		m_ipv6KeepalivePending = true;
	}
#endif
}

void CServerConnect::RetryKeepaliveAwaitingServerKey()
{
	CServer *server = GetCurrentServer();
	CServer *serverListEntry = server != nullptr ? theApp->serverlist->GetServerByAddress(
							       server->GetAddress(), server->GetPort())
						     : nullptr;
	if (serverListEntry != nullptr && serverListEntry->GetServerKeyUDP() == 0) {
		theApp->serverlist->RecoverServerKeyUDP(serverListEntry);
		return;
	}
	m_holePunchKeepaliveAwaitsServerKey = false;
	if (serverListEntry != nullptr) {
		TrySendLowIdHolePunchKeepalive();
	}
}
#endif

void CServerConnect::OnServerHostnameResolved(void *socket, uint32 ip)
{
	// The socket object might have been deleted while we waited for the hostname
	// to be resolved, so we check if it's still among the open sockets.
	SocketsList::iterator it = std::find(m_lstOpenSockets.begin(), m_lstOpenSockets.end(), socket);
	if (it != m_lstOpenSockets.end()) {
		(*it)->OnHostnameResolved(ip);
	} else {
		AddLogLineNS(_("Received late result of DNS lookup, discarding."));
	}
}

// File_checked_for_headers
