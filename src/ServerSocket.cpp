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

#include "ServerSocket.h" // Interface declarations

#include <protocol/Protocols.h>
#include <common/EventIDs.h>
#include <tags/ServerTags.h>

#include <wx/tokenzr.h>

#include "Packet.h"        // Needed for CPacket
#include "updownclient.h"  // Needed for CUpDownClient
#include "ClientList.h"    // Needed for CClientList
#include "MemFile.h"       // Needed for CMemFile
#include "PartFile.h"      // Needed for CPartFile
#include "SearchList.h"    // Needed for CSearchList
#include "Preferences.h"   // Needed for CPreferences
#include "DownloadQueue.h" // Needed for CDownloadQueue
#include "ServerList.h"    // Needed for CServerList
#include "Server.h"        // Needed for CServer
#include "amule.h"         // Needed for theApp
#include "Statistics.h"    // Needed for theStats
#include "AsyncDNS.h"      // Needed for CAsyncDNS
#include "Logger.h"
#include <common/Format.h>
#include "IPFilter.h"
#include "SharedFileList.h"         // Needed for CSharedFileList
#include "NetworkFunctions.h"       // Needed for IsGoodIP
#include "GuiEvents.h"              // Needed for Notify_*
#include "ServerIdChange.h"         // Needed for ParseIdChangeFields
#include "PeerAddressing.h"         // Needed for IndexKey
#include "ServerCallbackRequests.h" // Needed for ParseServerCallbackRefusal
#include "ServerNatTIPv6.h"         // Needed for ParseGlobalIPv6

#include <optional>
#include <vector>
#ifdef ENABLE_NAT_TRAVERSAL
#include "NatCallback.h"           // Needed for IsNatCallbackActive
#include "NatCallbackLog.h"        // Needed for LogForwardedCallback
#include "NatServerHolePunch.h"    // Needed for ParseInfo, ParseFailure
#include "NatServerHolePunchLog.h" // Needed for LogInfo, LogFailure
#include "ClientUDPSocket.h"       // Needed for DialRendezvousPeer
#endif
#ifdef ENABLE_IPV6
#include "AdvertisedIPv6.h"         // Needed for AdvertisedIPv6ForPeers
#include "AddressFamilyPolicy.h"    // Needed for PermitsIPv6
#include "ServerIPv6Callback.h"     // Needed for ShouldOptInToIPv6Callback
#include "ServerIPv6SourcePolicy.h" // Needed for ShouldContactServerSourceOverIPv6
#endif
#include <boost/system/error_code.hpp>

#ifdef AMULE_NAT_TRAVERSAL
namespace
{
void HandleLowIdHolePunchInfo(
	CServerConnect *serverconnect, const NatServerHolePunch::Info &info, std::uint64_t now)
{
	if (theApp->clientudp == nullptr || !theApp->clientudp->Ok() ||
		thePrefs::GetEffectiveUDPPort() == 0) {
		return;
	}
	// ExpectNatTPeer() keeps a native IPv6 only under QUIC.
#if defined(ENABLE_IPV6) && defined(AMULE_QUIC_TRANSPORT)
	constexpr bool kCanExpectIPv6 = true;
#else
	constexpr bool kCanExpectIPv6 = false;
#endif
	const NatServerHolePunch::InfoEndpoints endpoints =
		NatServerHolePunch::PlanInfoEndpoints(info, kCanExpectIPv6);
	// The server may write zero IPv4 ports for an IPv6-only pair; only a frame with a valid IPv6
	// goes on without them.
	if (!endpoints.ipv6.has_value() && (info.udpPort == 0 || info.tcpPort == 0)) {
		return;
	}
	if (info.peerId.has_value()) {
		// The 0x61 a wake was waiting for, even one the guards below keep us from acting on: the
		// requester already has its 0x61, so the wake's NAT callback fallback must not dial it.
		serverconnect->PendingWakes().Resolve(*info.peerId);
	}
	const uint32 peerIP = PeekUInt32(info.peerIP.data());
	// No usable IPv4 endpoint and a usable IPv6: the only frame the IPv4 guard no longer decides.
	const bool ipv6Only = !endpoints.ipv4 && endpoints.ipv6.has_value();
	if (ipv6Only) {
		if (!CClientUDPSocket::IsRendezvousPeerAllowed(*endpoints.ipv6)) {
			AddDebugLogLineN(logServer,
				CFormat("Ignored OP_LOWID_HOLEPUNCH_INFO endpoint %s") %
					AddressWithPort(endpoints.ipv6->ToWxString(), endpoints.udpPort6));
			return;
		}
	} else if (!CClientUDPSocket::IsRendezvousPeerAllowed(peerIP)) {
		AddDebugLogLineN(logServer,
			CFormat("Ignored OP_LOWID_HOLEPUNCH_INFO endpoint %s") % Uint32toStringIP(peerIP));
		return;
	}
	if (serverconnect->LowIdHolePunchDuplicates().Seen(info.userHash, now)) {
		return;
	}
	// Only a 0x61 naming a peer we asked about makes us its requester; any other, including a
	// 25-byte one, leaves us the target, who punches and waits for the peer's stream.
	const bool requester = info.peerId.has_value() &&
			       serverconnect->LowIdHolePunchPendingRequests().Take(*info.peerId, now);
	// Our own 0x60 spent their budget as they went out (LowIdHolePunchRequestLimiter()); any other
	// 0x61 spends the shared one.
	if (!requester) {
		NatPunch::ActionRateLimiter &actions = serverconnect->RendezvousActionLimiter();
		const bool admitted = actions.Admit(now);
		if (const std::optional<std::uint32_t> dropped =
				admitted ? actions.TakeHeldRefusals(now) : actions.TakeRefusalReport(now)) {
			if (admitted) {
				AddDebugLogLineN(logServer,
					CFormat("The server action limit dropped %u OP_LOWID_HOLEPUNCH_INFO "
						"after the last line") %
						*dropped);
			} else {
				AddDebugLogLineN(logServer,
					CFormat("Dropped OP_LOWID_HOLEPUNCH_INFO for %s: the server action "
						"limit is spent (%u dropped since the last line)") %
						(ipv6Only ? AddressWithPort(endpoints.ipv6->ToWxString(),
								    endpoints.udpPort6)
							  : Uint32_16toStringIP_Port(peerIP, info.udpPort)) %
						*dropped);
			}
		}
		if (!admitted) {
			return;
		}
	}
	serverconnect->LowIdHolePunchDuplicates().Record(info.userHash, now);
	// An IPv6-only frame is noted with no IPv4: its stream comes over IPv6 and matches the hash.
	theApp->clientudp->NoteRendezvousAttempt(
		NatPunch::RendezvousPath::ServerPunch, ipv6Only ? 0 : peerIP, &info.userHash);
	// A 0x61 without the field means the server has no fresh view of our UDP, not an unchanged one.
	uint32 ownUdpIP = 0;
	if (info.ownUdpIP) {
		const uint32 seen = PeekUInt32(info.ownUdpIP->data());
		ownUdpIP = IsGoodIP(seen, true) ? seen : 0;
	}
	theApp->clientudp->NoteServerSeenUdpIP(ownUdpIP);
	// For uTP's simultaneous-open tie-break and the port a Kad rendezvous names.
	theApp->clientudp->NoteServerSeenUdpPort(ownUdpIP != 0 ? info.ownUdpPort : 0, now);
	const NatPunch::VouchedPeer peer{ info.userHash, info.peerCrypt };
	if (ipv6Only) {
		// The datagram from this endpoint is recognised, and a burst of punches goes to it.
		theApp->clientudp->ExpectNatTPeer(*endpoints.ipv6, endpoints.udpPort6, &info.userHash);
#ifdef AMULE_NAT_IPV6_PUNCH
		theApp->clientudp->StartIPv6Punch(*endpoints.ipv6,
			endpoints.udpPort6,
			now,
			NatPunch::RendezvousPath::ServerPunch,
			peer);
		// The punch is out first. The dial has no ExpectedEndpoints entry to mark: it is keyed by an
		// IPv4 endpoint this frame does not have. uTP is out: CanStartNatTUtpDial() needs a nonzero
		// GetConnectIP(), and an IPv6 address gives 0, so only QUIC dials. As the IPv4 dial below,
		// only the requester dials; the target's own connection comes with the punch.
		if (requester) {
			theApp->clientudp->DialRendezvousPeerIPv6(*endpoints.ipv6, endpoints.udpPort6, peer);
		}
#endif
		return;
	}
	serverconnect->LowIdHolePunchExpectedEndpoints().Register(
		info.peerIP, info.udpPort, info.tcpPort, now, peer);
	theApp->clientudp->ExpectNatTPeer(peerIP, info.udpPort, &info.userHash);
	const bool ipv6Usable =
		endpoints.ipv6.has_value() && CClientUDPSocket::IsRendezvousPeerAllowed(*endpoints.ipv6);
	if (ipv6Usable) {
		theApp->clientudp->ExpectNatTPeer(*endpoints.ipv6, endpoints.udpPort6, &info.userHash);
#ifdef AMULE_NAT_IPV6_PUNCH
		theApp->clientudp->StartIPv6Punch(*endpoints.ipv6,
			endpoints.udpPort6,
			now,
			NatPunch::RendezvousPath::ServerPunch,
			peer);
#endif
	}
	// The punches and the port sweep that follows are driven from the punch timer. A schedule it
	// replaces, usually a wake's, swept before the requester had our endpoint, which comes with its
	// 0x61, so that admitted sweep carries over, once.
	if (theApp->clientudp->StartPunchSchedule(info.peerIP,
		    info.udpPort,
		    now,
		    NatPunch::RendezvousPath::ServerPunch,
		    peer,
		    {},
		    theApp->clientudp->TransferableLowIdHolePunchSweep(info.peerIP, info.udpPort))) {
		AddDebugLogLineN(logServer,
			CFormat("Client UDP socket: OP_HOLEPUNCH every 100 ms, then the port sweep, to %s") %
				Uint32_16toStringIP_Port(peerIP, info.udpPort));
	}
	if (requester) {
		const bool ipv4Dialled =
			theApp->clientudp->DialRendezvousPeer(peerIP, info.tcpPort, info.udpPort, peer);
		if (ipv4Dialled) {
			serverconnect->LowIdHolePunchExpectedEndpoints().NoteDialled(
				info.peerIP, info.udpPort);
		}
#ifdef AMULE_NAT_IPV6_PUNCH
		switch (NatServerHolePunch::PlanIPv6Dial(ipv6Usable, ipv4Dialled)) {
		case NatServerHolePunch::IPv6DialPlan::Now:
			theApp->clientudp->DialRendezvousPeerIPv6(*endpoints.ipv6, endpoints.udpPort6, peer);
			break;
		case NatServerHolePunch::IPv6DialPlan::AfterIPv4:
			serverconnect->LowIdHolePunchIPv6Fallbacks().Schedule(
				*endpoints.ipv6, endpoints.udpPort6, now, peer, info.peerIP);
			break;
		case NatServerHolePunch::IPv6DialPlan::None:
			break;
		}
#endif
	}
}

// Every reason, an unknown one too, means this punch will not happen.
void HandleLowIdHolePunchFailure(
	CServerConnect *serverconnect, const NatServerHolePunch::Failure &failure, std::uint64_t now)
{
	// ed2k-server repeats its answer at +1.2 and +3 s, and a 0x62 after a 0x61 leaves the dial
	// that 0x61 started to its own timeout.
	if (!serverconnect->LowIdHolePunchPendingRequests().Take(failure.targetId, now)) {
		AddDebugLogLineN(logServer,
			CFormat("Server: OP_LOWID_HOLEPUNCH_FAIL for source %u, which no request of ours "
				"waits for") %
				failure.targetId);
		return;
	}
	const auto range = theApp->clientlist->GetClientList().equal_range(failure.targetId);
	// Copied: the next step may change the list.
	std::vector<CClientRef> clients;
	for (auto it = range.first; it != range.second; ++it) {
		clients.push_back(it->second);
	}
	for (const CClientRef &client : clients) {
		client.GetClient()->LowIdHolePunchRefused();
	}
}
} // namespace
#endif

// CServerSocket

CServerSocket::CServerSocket(CServerConnect *in_serverconnect, const CProxyData *ProxyData)
: CEMSocket(ProxyData)
{
	serverconnect = in_serverconnect;
	connectionstate = 0;
	cur_server = 0;
	info.Clear();
	m_bIsDeleting = false;

	Notify(true);

	m_dwLastTransmission = 0;
	m_IsSolving = false;
	m_bNoCrypt = false;
}

CServerSocket::~CServerSocket()
{
	delete cur_server;
	cur_server = NULL;
}

void CServerSocket::OnConnect(int nErrorCode)
{
	switch (nErrorCode) {
	case boost::system::errc::success:
		if (cur_server->HasDynIP()) {
			uint32 server_ip = GetPeerInt();
			cur_server->SetID(server_ip);
			// GetServerByAddress may return NULL, so it must be tested: this was
			// the reason aMule crashed when connecting under wxWidgets 2.5.2.
			CServer *pServer = theApp->serverlist->GetServerByAddress(
				cur_server->GetAddress(), cur_server->GetPort());
			if (pServer) {
				pServer->SetID(server_ip);
			} else {
				AddDebugLogLineN(
					logServer, "theApp->serverlist->GetServerByAddress() returned NULL");
				return;
			}
		}
		SetConnectionState(CS_WAITFORLOGIN);
		break;

	// Only what the server itself answered counts against it, because CS_SERVERDEAD raises its
	// failed count and a server past the "remove dead servers" threshold is deleted for good. A
	// refused connection is evidence about that server.
	case boost::system::errc::connection_refused:
		m_bIsDeleting = true;
		SetConnectionState(CS_SERVERDEAD);
		serverconnect->DestroySocket(this);
		return;

	// Not counted against the server, but the sweep carries on to the next candidate -- which
	// is what separates these from the CS_FATALERROR default below.
	//
	// host_unreachable is the ambiguous one: a router can report it by ICMP for a remote host
	// that genuinely no longer routes. It is classified here anyway because of how it fails
	// when the fault is ours: with the link down every server answers that way within
	// milliseconds, so the whole list accrued failures and was deleted the moment connectivity
	// returned -- RemoveDeadServers() only runs after a connection succeeds. A server that has
	// really stopped routing is still counted by the UDP status pings, which have their own
	// AddFailedCount().
	//
	// timed_out is silence, which a dead link gives too. aMule's own CONSERVTIMEOUT counts
	// nothing, and whether the OS gives up first depends on the platform (about 21 s on Windows,
	// 75 s on macOS, 127 s on Linux), so counting it emptied the list on Windows alone.
	//
	// The rest are unambiguous local socket faults and were never about the server.
	//
	// Deliberately not CS_FATALERROR: that calls StopConnectionTry() and waits
	// CS_RETRYCONNECTTIME, which is right when the whole network is gone -- network_unreachable
	// and friends still land there via default -- but wrong for one unreachable host, where a
	// stale entry would stall the sweep for 30 s.
	case boost::system::errc::address_in_use:
	case boost::system::errc::address_not_available:
	case boost::system::errc::bad_address:
	case boost::system::errc::host_unreachable:
	case boost::system::errc::invalid_argument:
	case boost::system::errc::timed_out:
		m_bIsDeleting = true;
		SetConnectionState(CS_ERROR);
		serverconnect->DestroySocket(this);
		return;

	default:
		m_bIsDeleting = true;
		SetConnectionState(CS_FATALERROR);
		serverconnect->DestroySocket(this);
		return;
	}
}

void CServerSocket::OnReceive(int nErrorCode)
{
	if (connectionstate != CS_CONNECTED && !serverconnect->IsConnecting()) {
		serverconnect->DestroySocket(this);
		return;
	}
	CEMSocket::OnReceive(nErrorCode);
	m_dwLastTransmission = GetTickCount64();
}

namespace
{
//! The options and user hash that follow the address in a callback request's long form.
struct SServerCallbackCrypt
{
	uint8 options;
	CMD4Hash userHash;
};

//! Dials the peer a server callback request names.
void AnswerServerCallback(
	const CNetworkAddress &address, uint16 port, const std::optional<SServerCallbackCrypt> &crypt)
{
	const CNetworkAddress key = PeerAddressing::IndexKey(address);
	// By the reported hash first: NAT neighbours can share an address and port.
	CUpDownClient *client = nullptr;
	if (crypt) {
		for (const CClientRef &ref : theApp->clientlist->GetClientsByHash(crypt->userHash)) {
			CUpDownClient *known = ref.GetClient();
			if (known != nullptr && known->GetUserAddress() == key &&
				known->GetUserPort() == port) {
				client = known;
				break;
			}
		}
	}
	if (!client) {
		client = theApp->clientlist->FindCallbackClient(address, port);
		// A NAT neighbour's client, known from its hello: dial anew.
		if (client != nullptr && crypt && client->GetCreditsHash() != nullptr &&
			client->HasValidHash() && client->GetUserHash() != crypt->userHash) {
			client = nullptr;
		}
	}

	if (!client) {
		uint32 ipv4 = 0;
		if (address.ToIPv4NetworkOrder(ipv4)) {
			client = new CUpDownClient(port, HybridIDOfIPv4(ipv4), 0, 0, nullptr, false, true);
		} else {
			// The ID of an IPv6 source from a server record.
			client = new CUpDownClient(port, 1, 0, 0, nullptr, false, true);
			client->SetUserAddress(address);
		}
		theApp->clientlist->AddClient(client);
	}
	if (crypt && client->HasValidHash()) {
		if (client->GetUserHash() != crypt->userHash) {
			AddDebugLogLineN(logServer,
				"Reported Userhash from a server callback request differs with our stored "
				"hash");
			// disable crypt support since we dont know which hash is true
			client->SetCryptLayerRequest(false);
			client->SetCryptLayerSupport(false);
			client->SetCryptLayerRequires(false);
		} else {
			client->SetConnectOptions(crypt->options, true, false);
		}
	} else if (crypt) {
		client->SetUserHash(crypt->userHash);
		client->SetConnectOptions(crypt->options, true, false);
	}

	client->NoteCallbackAnswer(EConnectionOpener::AnswerServerCallback);
	client->TryToConnect();
}
} // namespace

bool CServerSocket::ProcessPacket(const uint8_t *packet, uint32 size, int8 opcode)
{
	try {
		AddDebugLogLineN(logServer, "Processing Server Packet: ");

		switch (opcode) {
		case OP_SERVERMESSAGE: {
			/* Kry import of lugdunum 16.40 new features */
			AddDebugLogLineN(logServer, "Server: OP_SERVERMESSAGE");

			if (size < 2) {
				throw wxString("Corrupt or invalid server message received (size too small)");
			}

			theStats::AddDownOverheadServer(size);
			char *buffer = new char[size - 1];
			memcpy(buffer, &packet[2], size - 2);
			buffer[size - 2] = 0;

			wxString strMessages(char2unicode(buffer));

			delete[] buffer;

			// 16.40 servers do not send separate OP_SERVERMESSAGE packets for each line;
			// instead of this they are sending all text lines with one OP_SERVERMESSAGE packet.

			wxStringTokenizer token(strMessages, "\r\n", wxTOKEN_DEFAULT);

			while (token.HasMoreTokens()) {
				wxString message = token.GetNextToken();

				bool bOutputMessage = true;
				if (message.StartsWith("server version")) {
					wxString strVer =
						message.Mid(15, 64); // truncate string to avoid misuse by
								     // servers in showing ads
					strVer.Trim();
					CServer *eserver = theApp->serverlist->GetServerByAddress(
						cur_server->GetAddress(), cur_server->GetPort());
					if (eserver) {
						eserver->SetVersion(strVer);
						Notify_ServerRefresh(eserver);
					}
				} else if (message.StartsWith("ERROR")) {
					CServer *pServer = theApp->serverlist->GetServerByAddress(
						cur_server->GetAddress(), cur_server->GetPort());
					wxString servername;
					if (pServer) {
						servername = pServer->GetListName();
					} else {
						servername = _("Server");
					}
					AddLogLineN(CFormat(_("ERROR: %s (%s) - %s")) % servername %
						    Uint32_16toStringIP_Port(
							    cur_server->GetIP(), cur_server->GetPort()) %
						    message.Mid(5, message.Len()).Trim(" :"));
					bOutputMessage = false;

				} else if (message.StartsWith("WARNING")) {

					CServer *pServer = theApp->serverlist->GetServerByAddress(
						cur_server->GetAddress(), cur_server->GetPort());
					wxString servername;
					if (pServer) {
						servername = pServer->GetListName();
					} else {
						servername = _("Server");
					}
					AddLogLineN(CFormat(_("WARNING: %s (%s) - %s")) % servername %
						    Uint32_16toStringIP_Port(
							    cur_server->GetIP(), cur_server->GetPort()) %
						    message.Mid(5, message.Len()).Trim(" :"));

					bOutputMessage = false;
				}

				if (message.Find("[emDynIP: ") != (-1) && message.Find("]") != (-1) &&
					message.Find("[emDynIP: ") < message.Find("]")) {
					wxString dynip = message.Mid(message.Find("[emDynIP: ") + 10,
						message.Find("]") - (message.Find("[emDynIP: ") + 10));
					dynip.Trim(" ");
					if (dynip.Length() && dynip.Length() < 51) {
						CServer *eserver = theApp->serverlist->GetServerByAddress(
							cur_server->GetAddress(), cur_server->GetPort());
						if (eserver) {
							eserver->SetDynIP(dynip);
							cur_server->SetDynIP(dynip);
							Notify_ServerRefresh(eserver);
						}
					}
				}

				if (bOutputMessage) {
					theApp->AddServerMessageLine(message);
				}
			}
			break;
		}
		case OP_IDCHANGE: {
			AddDebugLogLineN(logServer, "Server: OP_IDCHANGE");

			theStats::AddDownOverheadServer(size);

			if (size < 4 /* uint32 (ID)*/) {
				throw wxString("Corrupt or invalid loginanswer from server received");
			}

			const IdChangeFields idChange = ParseIdChangeFields(packet, size);
			uint32 new_id = idChange.id;

			// save TCP flags in 'cur_server'
			wxASSERT(cur_server);
			CServer *pServer = NULL;
			if (cur_server) {
				uint32 ConnPort = 0;
				uint32 rport = cur_server->GetConnPort();
				pServer = theApp->serverlist->GetServerByAddress(
					cur_server->GetAddress(), rport);
				if (idChange.hasTcpFlags) {
					cur_server->SetTCPFlags(idChange.tcpFlags);
					if (idChange.hasAuxPort) {
						// aux port login : we should use the 'standard' port of this
						// server to advertise to other clients
						ConnPort = idChange.auxPort;
						cur_server->SetPort(ConnPort);
						if (cur_server->GetAuxPortsList().IsEmpty()) {
							cur_server->SetAuxPortsList(CFormat("%u") % rport);
						}
					}
				} else {
					cur_server->SetTCPFlags(0);
				}
#ifdef ENABLE_IPV6
				if (cur_server->SupportsIPv6Sources()) {
					AddDebugLogLineN(logServer,
						"OP_IDCHANGE: server speaks the IPv6 source extension");
				}
#endif
#ifdef ENABLE_NAT_TRAVERSAL
				if (cur_server->AnnouncesNatCallback()) {
					AddDebugLogLineN(logServer,
						"OP_IDCHANGE: server flags include the NAT callback "
						"bit");
				}
				if (cur_server->SupportsLowIdHolePunch()) {
					AddDebugLogLineN(logServer,
						"OP_IDCHANGE: server accepts LowID hole punch requests");
				}
				if (cur_server->WaitsForWakeKeepalive()) {
					AddDebugLogLineN(logServer,
						"OP_IDCHANGE: server waits for our wake keepalive");
				}
#endif
				// copy TCP flags into the server in the server list
				if (pServer) {
					pServer->SetTCPFlags(cur_server->GetTCPFlags());
					if (ConnPort) {
						pServer->SetPort(ConnPort);
						if (pServer->GetAuxPortsList().IsEmpty()) {
							pServer->SetAuxPortsList(
								CFormat("%u") % pServer->GetConnPort());
						}
						Notify_ServerRefresh(pServer);
						Notify_ServerUpdateED2KInfo();
					}
				}
			}

			// An IP, not an ID: one ending in .0 reads as a LowID to IsLowID() but is ours.
			const uint32 dwServerReportedIP = idChange.hasReportedIp ? idChange.reportedIp : 0;
			if (dwServerReportedIP != 0 && !::IsLowID(new_id) && dwServerReportedIP != new_id) {
				AddDebugLogLineN(logServer,
					CFormat(wxT("OP_IDCHANGE: server-reported IP %u doesn't "
						    "match assigned HighID %u; ignoring")) %
						dwServerReportedIP % new_id);
			}
			if (idChange.obfuscationPortTcp != 0) {
				if (cur_server != nullptr) {
					cur_server->SetObfuscationPortTCP(idChange.obfuscationPortTcp);
				}
				if (pServer != nullptr) {
					pServer->SetObfuscationPortTCP(idChange.obfuscationPortTcp);
				}
			}

#ifdef ENABLE_NAT_TRAVERSAL
			if (cur_server != nullptr) {
				const uint16 seenTcpPort =
					idChange.hasYourPort ? static_cast<uint16>(idChange.yourPort) : 0;
				cur_server->SetSeenTcpPort(seenTcpPort);
				cur_server->SetNatCallbackActive(NatCallback::IsNatCallbackActive(idChange));
				if (idChange.hasYourPort) {
					AddDebugLogLineN(logServer,
						CFormat("OP_IDCHANGE: server sees our TCP port as %u") %
							seenTcpPort);
				}
			}
#endif

			if (new_id == 0) {
				uint8 state = thePrefs::GetSmartIdState();
				if (state > 0) {
					state++;
					if (state > 3) {
						thePrefs::SetSmartIdState(0);
					} else {
						thePrefs::SetSmartIdState(state);
					}
				}
				// The server explicitly assigned no client ID: it gave up on its
				// HighID-callback verification before we could complete it. This
				// used to break out of OP_IDCHANGE without ever calling
				// SetConnectionState(CS_CONNECTED), leaving the socket in limbo
				// until the 15 s client-side timeout fired (#778). Disconnect
				// explicitly so the failure is logged and the next retry starts
				// immediately.
				AddLogWarningC(
					CFormat(_("Server %s (%s) rejected our login (no client ID "
						  "assigned). Disconnecting.")) %
					(pServer ? pServer->GetListName() : wxString(_("Server"))) %
					Uint32_16toStringIP_Port(cur_server->GetIP(), cur_server->GetPort()));
				m_bIsDeleting = true;
				SetConnectionState(CS_DISCONNECTED);
				serverconnect->DestroySocket(this);
				return true;
			}
			if (thePrefs::GetSmartIdCheck()) {
				if (!IsLowID(new_id)) {
					thePrefs::SetSmartIdState(1);
				} else {
					uint8 state = thePrefs::GetSmartIdState();
					if (state > 0) {
						state++;
						if (state > 3) {
							thePrefs::SetSmartIdState(0);
						} else {
							thePrefs::SetSmartIdState(state);
						}
						break;
					}
				}
			}

			// we need to know our client when sending our shared files (done indirectly on
			// SetConnectionState)

			serverconnect->SetClientID(new_id);

			// Equal to our LowID, it is the server echoing the ID, not our IP.
			if (::IsLowID(new_id) && dwServerReportedIP != 0 && dwServerReportedIP != new_id) {
				theApp->SetPublicIP(dwServerReportedIP);
			}

			if (connectionstate != CS_CONNECTED) {
				AddDebugLogLineN(logServer, "Connected");

				SetConnectionState(CS_CONNECTED);
				theApp->OnlineSig(); // Added By Bouc7
			}

#ifdef ENABLE_IPV6
			// SetConnectionState(CS_CONNECTED) above is what makes serverconnect's
			// connectedsocket (and so GetCurrentServer()) point at this connection;
			// UpdateAdvertisedIPv6() needs it.
			if (cur_server->SupportsIPv6Updates()) {
				AddDebugLogLineN(logServer, "OP_IDCHANGE: server accepts OP_IPV6_UPDATE");
				serverconnect->UpdateAdvertisedIPv6(
					ServerAddressToSend(CurrentAdvertisedIPv6Facts()));
			}
#endif

			theApp->ShowConnectionState();

			AddLogLineN(CFormat(_("New clientid is %u")) % new_id);
			if (::IsLowID(new_id)) {
				AddLogWarningC(_("WARNING: You have received Low-ID!"));
				AddLogLineN(_(
					"\tMost likely this is because you're behind a firewall or router."));
				AddLogLineN(_("\tFor more information, please refer to "
					      "https://amule-org.github.io/docs"));
			}

			theApp->downloadqueue->ResetLocalServerRequests();
			break;
		}
		case OP_SEARCHRESULT: {
			AddDebugLogLineN(logServer, "Server: OP_SEARCHRESULT");

			theStats::AddDownOverheadServer(size);
			CServer *cur_srv = (serverconnect) ? serverconnect->GetCurrentServer() : NULL;
			theApp->searchlist->ProcessSearchAnswer(packet,
				size,
				true /*(cur_srv && cur_srv->GetUnicodeSupport())*/,
				cur_srv ? cur_srv->GetIP() : 0,
				cur_srv ? cur_srv->GetPort() : 0);
			theApp->searchlist->LocalSearchEnd();
			break;
		}
		case OP_FOUNDSOURCES_OBFU:
		case OP_FOUNDSOURCES: {
			AddDebugLogLineN(
				logServer, CFormat("ServerMsg - OP_FoundSources; sources = %u") % packet[16]);
			theStats::AddDownOverheadServer(size);
			CMemFile sources(packet, size);
			CMD4Hash fileid = sources.ReadHash();
			if (CPartFile *file = theApp->downloadqueue->GetFileByID(fileid)) {
				const std::vector<CNetworkAddress> *ownIPv6 = nullptr;
#ifdef ENABLE_IPV6
				if (IsIPv6SentinelParsingOn()) {
					ownIPv6 = &GetSentIPv6();
				}
#endif
				file->AddSources(sources,
					cur_server->GetIP(),
					cur_server->GetPort(),
					SF_LOCAL_SERVER,
					(opcode == OP_FOUNDSOURCES_OBFU),
					ownIPv6);
			} else {
				AddDebugLogLineN(
					logServer, "Sources received for unknown file: " + fileid.Encode());
			}
			break;
		}
		case OP_SERVERSTATUS: {
			AddDebugLogLineN(logServer, "Server: OP_SERVERSTATUS");
			// FIXME some statuspackets have a different size -> why? structure?
			if (size < 8) {
				throw wxString("Invalid server status packet");
			}
			CServer *update = theApp->serverlist->GetServerByAddress(
				cur_server->GetAddress(), cur_server->GetPort());
			if (update) {
				CMemFile data(packet, size);
				update->SetUserCount(data.ReadUInt32());
				update->SetFileCount(data.ReadUInt32());
				Notify_ServerRefresh(update);
				theApp->ShowUserCount();
			}
			break;
		}
		// Cleaned.
		case OP_SERVERIDENT: {
			AddDebugLogLineN(logServer, "Server: OP_SERVERIDENT");
			const bool firstIdent =
				(connectionstate == CS_CONNECTED || connectionstate == CS_WAITFORLOGIN) &&
				m_offerFilesPolicy.BeginAdvertisement();
			COfferFilesAdvertisement offerFiles;

			theStats::AddDownOverheadServer(size);
			if (size < 38) {
				AddLogLineN(_("Unknown server info received! - too short"));
				if (firstIdent) {
					m_offerFilesPolicy.RejectAdvertisement();
				}
				// throw wxString("Unknown server info received!");
				break;
			}
			CServer *update = theApp->serverlist->GetServerByAddress(
				cur_server->GetAddress(), cur_server->GetPort());
			{
				CMemFile data(packet, size);
				CMD4Hash hash = data.ReadHash();
				if (update && RawPeekUInt32(hash.GetHash()) ==
						      0x2A2A2A2A) { // No endian problem here
					const wxString &rstrVersion = update->GetVersion();
					if (!rstrVersion.IsEmpty()) {
						update->SetVersion("eFarm " + rstrVersion);
					} else {
						update->SetVersion("eFarm");
					}
				}
				// Unused
				/*uint32 nServerIP = */ data.ReadUInt32();
				/*uint16 nServerPort = */ data.ReadUInt16();

				uint32 nTags = data.ReadUInt32();
				// Every ident repeats these, so one that omits them has none: the server
				// can turn IPv6 UDP off at runtime.
				m_serverIPv6 = CNetworkAddress::Absent();
				m_nattIPv6Flags = 0;
#ifdef ENABLE_NAT_TRAVERSAL
				bool nattKeepaliveChanged = false;
				const bool waitedForWakeKeepalive = cur_server->WaitsForWakeKeepalive();
#endif
#ifdef ENABLE_IPV6
				// A server that omits the tag has no verdict for us; the previous answer must
				// not survive into this ident.
				if (cur_server) {
					cur_server->SetIPv6Verdict(
						EServerIPv6Verdict::Unknown, CNetworkAddress::Absent());
				}
				// The same for the callback offer.
				bool ipv6CallbackOffered = false;
#endif
				for (uint32 i = 0; i < nTags; i++) {
					// Force Unicode=true rather than relying on the server's
					// SRV_TCPFLG_UNICODE bit: many real-world servers ship
					// UTF-8 strings without advertising the capability, and
					// parsing those bytes as non-Unicode mangles them. Matches
					// the hardcoded Unicode=true used for search-result parsing
					// and by the .met-file parse path, which is what stops the
					// "name correct on first display, garbled a few seconds
					// later" regression (#831).
					CTag tag(data, true, false);
					offerFiles.AddTag(tag);
					if (update && tag.GetNameID() == ST_SERVERNAME) {
						update->SetListName(tag.GetStr());
					} else if (update && tag.GetNameID() == ST_DESCRIPTION) {
						update->SetDescription(tag.GetStr());
					} else if (tag.GetNameID() == ST_IPV6 && tag.IsHash()) {
						// A mistyped tag is skipped like a missing one: GetHash()
						// asserts on it.
						m_serverIPv6 = ServerNatTIPv6::ParseGlobalIPv6(
							tag.GetHash().GetHash());
					} else if (tag.GetNameID() == ST_NATT_IPV6 && tag.IsInt() &&
						   tag.GetInt() <= 0xFF) {
						m_nattIPv6Flags = static_cast<uint8>(tag.GetInt());
					}
#ifdef ENABLE_IPV6
					else if (tag.GetNameID() == ST_IPV6_CALLBACK && tag.IsInt()) {
						ipv6CallbackOffered =
							(tag.GetInt() & IPV6_CALLBACK_FEATURE) != 0;
					} else if (tag.GetNameID() == ST_IPV6_STATUS && tag.IsInt()) {
						const std::uint64_t rawStatus =
							static_cast<std::uint64_t>(tag.GetInt());
						cur_server->SetIPv6Verdict(
							ParseServerIPv6Verdict(
								rawStatus <= 0xFF
									? std::optional<std::uint8_t>(
										  static_cast<std::uint8_t>(
											  rawStatus))
									: std::nullopt),
							SelectedLocalIPv6().value_or(
								CNetworkAddress::Absent()));
					}
#endif
#ifdef ENABLE_NAT_TRAVERSAL
					else if (tag.GetNameID() == ST_NATT_TOKEN && tag.IsHash()) {
						NatPunch::Hash token{};
						std::copy_n(
							tag.GetHash().GetHash(), token.size(), token.begin());
						if (m_nattSessionToken != token) {
							AddDebugLogLineN(logServer,
								"Server: NAT-T session token received");
							m_nattSessionToken = token;
							nattKeepaliveChanged = true;
						}
					} else if (tag.GetNameID() == ST_NATT_PROOF && tag.IsInt() &&
						   tag.GetInt() == 1 && !m_nattKeepaliveProof) {
						AddDebugLogLineN(
							logServer, "Server: NAT-T keepalive proof offered");
						m_nattKeepaliveProof = true;
						nattKeepaliveChanged = true;
					} else if (tag.GetNameID() == ST_UDPFLAGS && tag.IsInt()) {
						// cur_server is copied before the login, and a status
						// answer updates only the list entry.
						const uint32 udpFlags = static_cast<uint32>(tag.GetInt());
						cur_server->SetUDPFlags(udpFlags);
						if (update) {
							update->SetUDPFlags(udpFlags);
						}
					}
#endif
				}
#ifdef ENABLE_IPV6
				// A failed verdict may be the one an opened pinhole waits for.
				AdvertisedIPv6ForPeers();
				if (cur_server) {
					cur_server->SetIPv6CallbackOffered(ipv6CallbackOffered);
					TrySendIPv6CallbackOptIn();
				}
#endif
#ifdef ENABLE_NAT_TRAVERSAL
				if (!waitedForWakeKeepalive && cur_server->WaitsForWakeKeepalive()) {
					AddDebugLogLineN(logServer,
						"OP_SERVERIDENT: server waits for our wake keepalive");
				}
				// The login keepalive went out before this ident. Sent after the loop, as the
				// proof tag may follow the token.
				if (nattKeepaliveChanged && m_nattSessionToken && m_nattKeepaliveProof) {
					serverconnect->TrySendLowIdHolePunchKeepalive();
				}
#endif

				if (firstIdent) {
					m_offerFilesPolicy.Commit(data.GetPosition() == data.GetLength()
									  ? offerFiles
									  : COfferFilesAdvertisement());
				}
				if (firstIdent && m_offerFilesPolicy.Get()) {
					if (m_offerFilesPublication.EarlyBatchExceeds(
						    offerFiles.AdvertisedBatchLimit())) {
						theApp->sharedfiles->RepublishOffered(
							m_offerFilesPublication);
					}
					// Commit the connection's limits only after the complete
					// advertisement validates. Cached UDP metadata must not hide the
					// login snapshot.
					cur_server->SetSoftFiles(offerFiles.SoftLimit());
					cur_server->SetHardFiles(offerFiles.HardLimit());
					if (update) {
						update->SetSoftFiles(offerFiles.SoftLimit());
						update->SetHardFiles(offerFiles.HardLimit());
					}
					AddDebugLogLineN(logServer,
						CFormat("OFFERFILES v1: soft=%u hard=%u advertised batch=%u "
							"interval=%u ms; "
							"bounded batch=%u interval=%u ms; acceleration "
							"%s") %
							offerFiles.SoftLimit() % offerFiles.HardLimit() %
							offerFiles.AdvertisedBatchLimit() %
							offerFiles.AdvertisedIntervalMs() %
							offerFiles.BatchLimit(
								m_offerFilesPublication.Count()) %
							offerFiles.IntervalMs() %
							(thePrefs::GetED2KAcceleratedPublication()
									? "enabled (experimental)"
									: "disabled"));
				} else if (firstIdent) {
					AddDebugLogLineN(logServer,
						"OFFERFILES: legacy pacing (absent or invalid "
						"advertisement)");
				}
				if (update) {
					theApp->ShowConnectionState();
					Notify_ServerRefresh(update);
				}
			}
			break;
		}
		// tecxx 1609 2002 - add server's serverlist to own serverlist
		case OP_SERVERLIST: {
			AddDebugLogLineN(logServer, "Server: OP_SERVERLIST");
			// Only asked for when this is on (CServerConnect), so anything else is unsolicited.
			if (!thePrefs::AddServersFromServer()) {
				break;
			}

			// Stack-allocated wrapper so a CEOFException out of any of the ReadUInt*
			// calls below -- an empty or truncated payload from a malicious server --
			// cannot leak it on the way out (#885).
			CMemFile servers(packet, size);
			uint8 count = servers.ReadUInt8();
			if (((int32)(count * 6 + 1) > size)) {
				count = 0;
			}
			int addcount = 0;
			while (count) {
				uint32 ip = servers.ReadUInt32();
				uint16 port = servers.ReadUInt16();
				CServer *srv = new CServer(port, // Port
					Uint32toStringIP(ip));   // Ip
				srv->SetListName(srv->GetFullIP());
				if (!theApp->AddServer(srv)) {
					delete srv;
				} else {
					addcount++;
				}
				count--;
			}
			if (addcount) {
				AddLogLineN(CFormat(wxPLURAL("Received %d new server",
						    "Received %d new servers",
						    addcount)) %
					    addcount);
			}
			theApp->serverlist->SaveServerMet();
			AddLogLineN(_("Saving of server-list completed."));
			break;
		}
		case OP_CALLBACKREQUESTED: {
			AddDebugLogLineN(logServer, "Server: OP_CALLBACKREQUESTED");

			theStats::AddDownOverheadServer(size);
			if (size >= 6) {
				CMemFile data(packet, size);
				uint32 dwIP = data.ReadUInt32();
				uint16 nPort = data.ReadUInt16();
				// The same rule as for sources: a server must not aim us at loopback or the
				// LAN.
				if (!IsGoodIP(dwIP, thePrefs::FilterLanIPs())) {
					AddDebugLogLineN(logServer,
						CFormat("Ignored callback request to %s") %
							Uint32toStringIP(dwIP));
					break;
				}

				std::optional<SServerCallbackCrypt> crypt;
				if (size >= 23) {
					const uint8 options = data.ReadUInt8();
					crypt = SServerCallbackCrypt{ options, data.ReadHash() };
				}
				AnswerServerCallback(
					CNetworkAddress::FromIPv4NetworkOrderOrAbsent(dwIP), nPort, crypt);
			}
			break;
		}
#ifdef ENABLE_IPV6
		case OP_IPV6_CALLBACKREQUESTED: {
			AddDebugLogLineN(logServer, "Server: OP_IPV6_CALLBACKREQUESTED");
			theStats::AddDownOverheadServer(size);
			const std::optional<SIPv6CallbackRequested> request =
				ParseIPv6CallbackRequested(packet, size);
			if (!request) {
				break;
			}
			// The gate of an IPv6 source from a server record.
			SServerIPv6SourceFacts facts;
			facts.address = CNetworkAddress::FromIPv6Bytes(request->address.data());
			facts.port = request->port;
			facts.ownAddresses = GetSentIPv6();
			facts.ownPort = thePrefs::GetPort();
			facts.ipv6Built = true;
			facts.familyPermitted = AddressFamilyPolicy::Permits(facts.address);
			facts.proxyEnabled = thePrefs::GetProxyData()->m_proxyEnable;
			if (!ShouldContactServerSourceOverIPv6(facts) ||
				theApp->ipfilter->IsFiltered(facts.address)) {
				AddDebugLogLineN(logServer,
					CFormat("Ignored IPv6 callback request to [%s]:%u") %
						facts.address.ToWxString() % facts.port);
				break;
			}
			std::optional<SServerCallbackCrypt> crypt;
			if (request->cryptOptions && request->userHash) {
				crypt = SServerCallbackCrypt{ *request->cryptOptions,
					CMD4Hash(request->userHash->data()) };
			}
			AnswerServerCallback(facts.address, facts.port, crypt);
			break;
		}
#endif
		case OP_CALLBACK_FAIL: {
			AddDebugLogLineN(logServer, "Server: OP_CALLBACK_FAIL");
			theStats::AddDownOverheadServer(size);
			if (const std::optional<SServerCallbackRefusal> refusal =
					ParseServerCallbackRefusal(packet, size)) {
				AddDebugLogLineN(logServer,
					CFormat("Server: OP_CALLBACK_FAIL for source %u: %s (%u)") %
						refusal->targetId %
						ServerCallbackRefusalText(refusal->reason) %
						static_cast<unsigned>(refusal->reason));
#ifdef ENABLE_IPV6
				// Reasons 1-3 and 6 refuse only OP_IPV6_CALLBACK_REQUEST, so they apply even
				// when the request is no longer out.
				const SIPv6CallbackRefusalAction action =
					ActOnIPv6CallbackRefusal(refusal->reason);
				if (action.serverRefusesUs && cur_server != nullptr) {
					// Until an OP_SERVERIDENT offers it again.
					cur_server->SetIPv6CallbackOffered(false);
				}
				if (action.targetDeclines) {
					NoteIPv6CallbackDeclined(refusal->targetId);
				}
#endif
				theApp->clientlist->ServerCallbackRefused(*refusal);
				break;
			}
			theApp->clientlist->ServerCallbackRefused();
			break;
		}
#ifdef ENABLE_NAT_TRAVERSAL
		case OP_NAT_CALLBACKREQUESTED: {
			AddDebugLogLineN(logServer, "Server: OP_NAT_CALLBACKREQUESTED");
			theStats::AddDownOverheadServer(size);
			// Shares the parser and the dispatch with the UDP 0xA7 path
			// (ClientUDPSocket.cpp), as NeoMule does.
			const NatCallback::ForwardedCallback callback =
				NatCallback::ParseForwardedCallback(packet, size);
			NatCallback::DispatchForwardedCallback(
				callback, [&](const NatCallback::ForwardedCallback &forwarded) {
					NatCallback::LogForwardedCallback(
						logServer, "OP_NAT_CALLBACKREQUESTED", forwarded);
#ifdef AMULE_NAT_TRAVERSAL
					if (theApp->clientudp != nullptr) {
						theApp->clientudp->HandleForwardedCallback(forwarded);
					}
#endif
				});
			break;
		}
		case NatServerTcp::OP_LOWID_HOLEPUNCH_INFO: {
			AddDebugLogLineN(logServer, "Server: OP_LOWID_HOLEPUNCH_INFO");
			theStats::AddDownOverheadServer(size);
			const std::optional<NatServerHolePunch::Info> info =
				NatServerHolePunch::ParseInfo(packet, size);
			if (info.has_value()) {
				NatServerHolePunch::LogInfo(logServer, *info);
#ifdef AMULE_NAT_TRAVERSAL
				if (cur_server != nullptr && cur_server->SupportsLowIdHolePunch() &&
					serverconnect->IsConnected()) {
					HandleLowIdHolePunchInfo(serverconnect, *info, ::GetTickCount64());
				}
#endif
			}
			break;
		}
		case NatServerTcp::OP_LOWID_HOLEPUNCH_FAIL: {
			AddDebugLogLineN(logServer, "Server: OP_LOWID_HOLEPUNCH_FAIL");
			theStats::AddDownOverheadServer(size);
			const std::optional<NatServerHolePunch::Failure> failure =
				NatServerHolePunch::ParseFailure(packet, size);
			if (failure.has_value()) {
				NatServerHolePunch::LogFailure(logServer, *failure);
#ifdef AMULE_NAT_TRAVERSAL
				HandleLowIdHolePunchFailure(serverconnect, *failure, ::GetTickCount64());
#endif
			}
			break;
		}
#endif
		case OP_REJECT: {
			AddDebugLogLineN(logServer, "Server: OP_REJECT");
			AddLogLineN(_("Server rejected last command"));
			break;
		}
		default:
			AddDebugLogLineN(
				logPacketErrors, CFormat("Unknown server packet with OPcode %x") % opcode);
		}
		return true;
	} catch (const CInvalidPacket &e) {
		AddLogLineN(CFormat(_("Bogus packet received from server: %s")) % e.what());
	} catch (const CEOFException &e) {
		AddLogLineN(CFormat(_("Bogus packet received from server: %s")) % e.what());
	} catch (const wxString &error) {
		AddLogLineN(CFormat(_("Unhandled error while processing packet from server: %s")) % error);
	}
	if (opcode == OP_SERVERIDENT) {
		m_offerFilesPolicy.RejectAdvertisement();
		return true;
	}

	// Don't disconnect because of wrong sources.
	if (opcode == OP_SEARCHRESULT || opcode == OP_FOUNDSOURCES) {
		return true;
	}

	SetConnectionState(CS_DISCONNECTED);
	return false;
}

void CServerSocket::ConnectToServer(CServer *server, bool bNoCrypt)
{
	AddDebugLogLineN(logServer, "Trying to connect");

	if (cur_server) {
		wxFAIL;
		delete cur_server;
		cur_server = NULL;
	}

	cur_server = new CServer(server);

	m_bNoCrypt = bNoCrypt;

	SetConnectionState(CS_CONNECTING);

	info = cur_server->GetListName();

	// This must be used if we want to reverse-check the addr of the server
	if (cur_server->HasDynIP() || !cur_server->GetIP()) {
		m_IsSolving = true;
		// Send it to solving thread.
		CAsyncDNS *dns = new CAsyncDNS(server->GetAddress(), DNS_SERVER_CONNECT, theApp, this);

		if (dns->Create() == wxTHREAD_NO_ERROR) {
			if (dns->Run() != wxTHREAD_NO_ERROR) {
				dns->Delete();
				AddLogLineN(
					CFormat(_("Cannot create DNS solving thread for connecting to %s")) %
					cur_server->GetAddress());
			}
		} else {
			dns->Delete();
			AddLogLineN(CFormat(_("Cannot create DNS solving thread for connecting to %s")) %
				    cur_server->GetAddress());
		}
	} else {
		// Nothing to solve, we already have the IP
		OnHostnameResolved(cur_server->GetIP());
	}
}

void CServerSocket::OnError(int nErrorCode)
{
	AddDebugLogLineN(logServer,
		CFormat("Error in serversocket: %s(%s:%i): %u") % cur_server->GetListName() %
			cur_server->GetFullIP() % cur_server->GetPort() % nErrorCode);
	SetConnectionState(CS_DISCONNECTED);
}

bool CServerSocket::PacketReceived(CPacket *packet)
{
	AddDebugLogLineN(logServer,
		CFormat("Server: Packet Received: Prot %x, Opcode %x, Length %u") % packet->GetProtocol() %
			packet->GetOpCode() % packet->GetPacketSize());

	if (packet->GetProtocol() == OP_PACKEDPROT) {
		if (!packet->UnPackPacket(250000)) {
			if (packet->GetOpCode() == OP_SERVERIDENT &&
				(connectionstate == CS_CONNECTED || connectionstate == CS_WAITFORLOGIN)) {
				m_offerFilesPolicy.RejectAdvertisement();
			}
			AddDebugLogLineN(logZLib,
				CFormat("Failed to decompress server TCP packet: protocol=0x%02x  "
					"opcode=0x%02x  size=%u") %
					packet->GetProtocol() % packet->GetOpCode() %
					packet->GetPacketSize());
			theStats::AddDownOverheadServer(packet->GetPacketSize());
			return true;
		}

		packet->SetProtocol(OP_EDONKEYPROT);
	}

	if (packet->GetProtocol() == OP_EDONKEYPROT) {
		ProcessPacket(packet->GetDataBuffer(), packet->GetPacketSize(), packet->GetOpCode());
	} else {
		AddDebugLogLineN(logServer,
			CFormat("Received server TCP packet with unknown protocol: protocol=0x%02x  "
				"opcode=0x%02x  size=%u") %
				packet->GetProtocol() % packet->GetOpCode() % packet->GetPacketSize());
		theStats::AddDownOverheadServer(packet->GetPacketSize());
	}

	return true;
}

void CServerSocket::OnClose(int WXUNUSED(nErrorCode))
{
	CEMSocket::OnClose(0);

	switch (connectionstate) {
	case CS_WAITFORLOGIN:
		SetConnectionState(CS_SERVERFULL);
		break;
	case CS_CONNECTED:
		SetConnectionState(CS_DISCONNECTED);
		break;
	default:
		SetConnectionState(CS_NOTCONNECTED);
	}

	serverconnect->DestroySocket(this);
}

void CServerSocket::SetConnectionState(sint8 newstate)
{
	if (newstate != CS_CONNECTED) {
		m_offerFilesPolicy.Reset();
		m_offerFilesPublication.Reset();
	} else {
		m_offerFilesPolicy.IdAssigned(GetTickCount64());
	}
	connectionstate = newstate;
	if (newstate < CS_CONNECTING) {
		serverconnect->ConnectionFailed(this);
	} else if (newstate == CS_CONNECTED || newstate == CS_WAITFORLOGIN) {
		if (serverconnect) {
			serverconnect->ConnectionEstablished(this);
		}
	}
}

#ifdef ENABLE_IPV6
void CServerSocket::TrySendIPv6CallbackOptIn()
{
	if (cur_server == nullptr) {
		return;
	}
	const bool canDialIPv6 = AddressFamilyPolicy::PermitsIPv6() &&
				 !thePrefs::GetProxyData()->m_proxyEnable && SelectedLocalIPv6().has_value();
	if (!ShouldOptInToIPv6Callback(cur_server->OffersIPv6Callback(),
		    m_ipv6CallbackOptedIn,
		    m_loginIPv6.IsPresent(),
		    canDialIPv6)) {
		return;
	}
	CPacket *packet = new CPacket(OP_IPV6_CALLBACK_OPTIN, 0, OP_EDONKEYPROT);
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	AddDebugLogLineN(logServer, "Client: OP_IPV6_CALLBACK_OPTIN");
	SendPacket(packet, true);
	m_ipv6CallbackOptedIn = true;
}
#endif

void CServerSocket::SendPacket(CPacket *packet, bool delpacket, bool controlpacket, uint32 actualPayloadSize)
{
	TrySendPacket(packet, delpacket, controlpacket, actualPayloadSize);
}

bool CServerSocket::TrySendPacket(
	CPacket *packet, bool delpacket, bool controlpacket, uint32 actualPayloadSize)
{
	m_dwLastTransmission = GetTickCount64();
	return CEMSocket::TrySendPacket(packet, delpacket, controlpacket, actualPayloadSize);
}

void CServerSocket::OnHostnameResolved(uint32 ip)
{

	// ConnectToServer() calls straight in here with the address it already had whenever no
	// lookup was needed, which is most of server.met, and that path succeeds just as well with
	// the link down. Only a resolver that actually answered is evidence about DNS, so record
	// what got us here.
	const bool didLookup = m_IsSolving;
	m_IsSolving = false;
	if (ip) {
		if (didLookup) {
			// DNS answered, so a *different* server failing to resolve during this
			// sweep is about that server rather than about our link -- see
			// CServerConnect::HostnameResolvedThisSweep().
			serverconnect->NoteHostnameResolved();
		}

		// A hostname skipped the address checks AddServer() makes, and a server can set its own
		// with [emDynIP: ...], so check what it resolved to.
		if (!IsGoodServerIP(ip, thePrefs::FilterLanIPs()) || theApp->ipfilter->IsFiltered(ip, true)) {
			AddLogLineC(CFormat(_("Server IP %s (%s) is filtered.  Not connecting.")) %
				    Uint32toStringIP(ip) % cur_server->GetAddress());
			OnConnect(boost::system::errc::invalid_argument);
		} else {
			amuleIPV4Address addr;
			addr.Hostname(ip);
			uint16 nPort = 0;
			wxString useObfuscation;
			if (!m_bNoCrypt && thePrefs::IsServerCryptLayerTCPRequested() &&
				cur_server->GetObfuscationPortTCP() != 0 &&
				cur_server->SupportsObfuscationTCP()) {
				nPort = cur_server->GetObfuscationPortTCP();
				useObfuscation = _("using protocol obfuscation.");
				SetConnectionEncryption(true, NULL, true);
			} else {
				nPort = cur_server->GetConnPort();
				SetConnectionEncryption(false, NULL, true);
			}

			addr.Service(nPort);
			m_connectPort = nPort;

			AddLogLineN(CFormat(_("Connecting to %s (%s - %s:%i) %s")) %
				    cur_server->GetListName() % cur_server->GetAddress() %
				    cur_server->GetFullIP() % nPort % useObfuscation);

			AddDebugLogLineN(logServer,
				CFormat("Server %s(%s) Port %i") % cur_server->GetAddress() %
					Uint32toStringIP(ip) % cur_server->GetConnPort());
			Connect(addr, false);
		}
	} else {
		AddLogWarningC(CFormat(_("Could not solve dns for server %s: Unable to connect!")) %
			       cur_server->GetAddress());

		// Decided here rather than by handing OnConnect() a synthesised host_unreachable,
		// which is what this used to do: a name that does not resolve is not a socket
		// error, and the two want opposite answers.
		//
		// An unresolvable hostname is the commonest way an eD2k server actually dies, so it
		// is the main thing "remove dead servers" prunes on. But with the link down nothing
		// resolves, and counting that against every server in turn is what emptied the list
		// (issue #887). Blame it only once DNS has answered for something else this sweep.
		//
		// The first server in a sweep therefore cannot be blamed; a genuinely dead entry is
		// caught on a later one. Erring that way costs a delay, while erring the other way
		// costs the server list.
		m_bIsDeleting = true;
		SetConnectionState(serverconnect->HostnameResolvedThisSweep() ? CS_SERVERDEAD : CS_ERROR);
		serverconnect->DestroySocket(this);
	}
}
uint32 CServerSocket::GetServerIP() const
{
	return cur_server ? cur_server->GetIP() : 0;
}
// File_checked_for_headers
