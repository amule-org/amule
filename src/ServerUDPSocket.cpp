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

#include "ServerUDPSocket.h" // Interface declarations.

#include <protocol/Protocols.h>
#include <common/EventIDs.h>
#include <tags/ServerTags.h>

#include "Packet.h"        // Needed for CPacket
#include "PartFile.h"      // Needed for CPartFile
#include "SearchList.h"    // Needed for CSearchList
#include "MemFile.h"       // Needed for CMemFile
#include "DownloadQueue.h" // Needed for CDownloadQueue
#include "ServerList.h"    // Needed for CServerList
#include "Server.h"        // Needed for CServer
#include "amule.h"         // Needed for theApp
#include "AsyncDNS.h"      // Needed for CAsyncDNS
#include "Statistics.h"    // Needed for theStats
#include "Logger.h"
#include <common/Format.h>
#include "updownclient.h" // Needed for SF_REMOTE_SERVER
#include "GuiEvents.h"    // Needed for Notify_*
#include "Preferences.h"
#include "IPFilter.h"         // Needed for CIPFilter
#include "NetworkFunctions.h" // Needed for IsGoodServerIP
#include "EncryptedDatagramSocket.h"
#include "RandomFunctions.h"
#include "ServerConnect.h"
#include "UdpObfuscationPolicy.h" // Needed for ServerUdpReceiveKeys
#include "ServerUDPIPv6.h"        // Needed for AcceptsServerStatusReplyOverIPv6
#include "ServerStatusReply.h"    // Needed for ApplyServerStatus
#include "LibSocket.h"            // Needed for GetSocketAdvertisedIPv6, GetSocketLocalIPv6
#include "PeerAddressing.h"       // Needed for NatTSourceIPv6

// (TCP+3) UDP socket

// With IPv6 the socket takes the dual-stack bind, for status requests only: to the connected server's
// ST_IPV6, and to another server's for the key of a cross-server NAT callback. IPv4 datagrams are
// handled exactly as before; every other IPv6 datagram is dropped in OnIPv6PacketReceived(). Without
// IPv6 the socket stays IPv4-only.
CServerUDPSocket::CServerUDPSocket(amuleIPV4Address &address, const CProxyData *ProxyData)
: CMuleUDPSocket("Server UDP-Socket",
	  ID_SERVERUDPSOCKET_EVENT,
	  address,
	  ProxyData,
#ifdef ENABLE_IPV6
	  true
#else
	  false
#endif
  )
{
	Open();
}

namespace
{
// The fields in the order of the wire, as far as @a size reaches.
ServerStatusReply::ServerStatus ReadServerStatus(CMemFile &packet, unsigned size)
{
	ServerStatusReply::ServerStatus status;
	status.users = packet.ReadUInt32();
	status.files = packet.ReadUInt32();
	if (size >= 16) {
		status.maxUsers = packet.ReadUInt32();
		if (size >= 24) {
			status.softFiles = packet.ReadUInt32();
			status.hardFiles = packet.ReadUInt32();
			if (size >= 28) {
				status.udpFlags = packet.ReadUInt32();
				if (size >= 32) {
					status.lowIDUsers = packet.ReadUInt32();
					if (size >= 40) {
						status.hasObfuscationPorts = true;
						status.udpObfuscationPort = packet.ReadUInt16();
						status.tcpObfuscationPort = packet.ReadUInt16();
						status.udpKey = packet.ReadUInt32();
					}
				}
			}
		}
	}
	return status;
}
} // namespace

void CServerUDPSocket::OnPacketReceived(
	const CNetworkAddress &address, uint16 serverport, uint8_t *buffer, size_t length)
{
	wxCHECK_RET(length >= 2, "Invalid packet.");
	uint32 serverip;
#ifdef ENABLE_IPV6
	if (address.ToIPv4NetworkOrderOrZero() == 0) {
		OnIPv6PacketReceived(address, serverport, buffer, length);
		return;
	}
#endif
	if (!GetIPv4PacketAddress(address, serverip, logMuleUDP, "server")) {
		return;
	}

	size_t nPayLoadLen = length;
	uint8_t *pBuffer = buffer;
	CServer *pServer = theApp->serverlist->GetServerByIPUDP(serverip, serverport, true);
	ServerUdpKeyCandidates keys;
	if (pServer != nullptr && thePrefs::IsServerCryptLayerUDPEnabled()) {
		// Unlike eMule, also try the server key while the crypt ping is pending: the challenge keys
		// only the ping reply.
		keys = ServerUdpReceiveKeys(pServer->GetCryptPingReplyPending(),
			pServer->GetChallenge(),
			pServer->SupportsObfuscationUDP() ? pServer->GetServerKeyUDP() : 0);
	}
	if (keys.count != 0) {
		const int bufLen = static_cast<int>(length);
		const int decryptedLen = DecryptWithServerUdpKeys(keys, bufLen, [&](std::uint32_t key) {
			return CEncryptedDatagramSocket::DecryptReceivedServer(
				buffer, bufLen, &pBuffer, key, serverip);
		});
		nPayLoadLen = static_cast<size_t>(decryptedLen);
#ifdef __DEBUG__
		if (nPayLoadLen == length) {
			AddDebugLogLineN(logServerUDP,
				CFormat("Expected encrypted packet, but received unencrytped from server %s, "
					"UDPKey %u, Challenge: %u") %
					pServer->GetListName() % pServer->GetServerKeyUDP() %
					pServer->GetChallenge());
		} else {
			AddDebugLogLineN(logServerUDP,
				CFormat("Received encrypted packet from server %s, UDPKey %u, Challenge: "
					"%u") %
					pServer->GetListName() % pServer->GetServerKeyUDP() %
					pServer->GetChallenge());
		}
#endif
	}

	// Decryption can leave less than protocol + opcode; the check above saw the raw length.
	if (nPayLoadLen < 2) {
		AddDebugLogLineN(logServerUDP, "Received too short packet from server");
		theStats::AddDownOverheadOther(length);
		return;
	}

	uint8 protocol = pBuffer[0];
	uint8 opcode = pBuffer[1];

	if (protocol == OP_EDONKEYPROT) {
		CMemFile data(pBuffer + 2, nPayLoadLen - 2);
		ProcessPacket(data, opcode, serverip, serverport);
	} else {
		AddDebugLogLineN(logServerUDP,
			CFormat("Received invalid packet, protocol (0x%x) and opcode (0x%x)") % protocol %
				opcode);

		theStats::AddDownOverheadOther(length);
	}
}

void CServerUDPSocket::RequestDescription(CServer &server)
{
	// eserver 16.45+ answers OP_SERVER_DESC_REQ with extra info when the request carries a uint32
	// challenge. To tell the old and new OP_SERVER_DESC_RES apart, the challenge has to be chosen
	// carefully: its first 2 bytes, in network byte order, MUST NOT be a valid string-len-int16.
	CPacket *packet = new CPacket(OP_SERVER_DESC_REQ, 4, OP_EDONKEYPROT);
	const uint32 challenge =
		((uint32)GetRandomUint16() << 16) + INV_SERV_DESC_LEN; // 0xF0FF = an 'invalid' string length.
	server.SetDescReqChallenge(challenge);
#ifdef ENABLE_IPV6
	server.SetDescriptionAskedAt(::GetTickCount64());
#endif
	packet->CopyUInt32ToDataBuffer(challenge);
	AddDebugLogLineN(logServerUDP,
		CFormat(">>> Sending OP__ServDescReq     to server %s:%u, challenge %08x\n") %
			server.GetAddress() % server.GetPort() % challenge);
	theApp->serverconnect->SendUDPPacket(packet, &server, true);
}

void CServerUDPSocket::ProcessPacket(CMemFile &packet, uint8 opcode, uint32 ip, uint16 port)
{
	CServer *update = theApp->serverlist->GetServerByIPUDP(ip, port, true);
	unsigned size = packet.GetLength();

	theStats::AddDownOverheadOther(size);
	AddDebugLogLineN(logServerUDP,
		CFormat("Received UDP server packet from %s:%u, opcode (0x%x)") % Uint32toStringIP(ip) %
			port % opcode);

	try {
		// Imported: OP_GLOBSEARCHRES, OP_GLOBFOUNDSOURCES and OP_GLOBSERVSTATRES. This sets
		// the server UDP flags correctly, so less bandwidth is spent asking servers for
		// sources, and search results and found sources are processed as 16.40 does.
		switch (opcode) {
		case OP_GLOBSEARCHRES: {
			if (!theApp->searchlist->WasServerAsked(ip)) {
				throw wxString(CFormat("Unrequested OP_GLOBSEARCHRES packet from %s:%d") %
					       Uint32toStringIP(ip) % port);
			}
			do {
				theApp->searchlist->ProcessUDPSearchAnswer(packet, true, ip, port - 4);

				if (packet.GetPosition() + 2 < size) {
					// An additional packet?
					uint8 protocol = packet.ReadUInt8();
					uint8 new_opcode = packet.ReadUInt8();

					if (protocol != OP_EDONKEYPROT || new_opcode != OP_GLOBSEARCHRES) {
						AddDebugLogLineC(logServerUDP,
							"Server search reply got additional bogus bytes.");
						break;
					} else {
						AddDebugLogLineN(logServerUDP,
							"Got server search reply with additional packet.");
					}
				}

			} while (packet.GetPosition() + 2 < size);

			break;
		}
		case OP_GLOBFOUNDSOURCES: {
			// An obfuscated answer comes from the server's obfuscation port, not its TCP port
			// + 4.
			const CServer *sender = theApp->serverlist->GetServerByIPUDP(ip, port, true);
			if (sender == nullptr && !theApp->serverlist->GetServerByIP(ip)) {
				throw wxString(
					CFormat("OP_GLOBFOUNDSOURCES packet from unknown server %s:%d") %
					Uint32toStringIP(ip) % port);
			}
			const uint16 serverTcpPort = sender != nullptr ? sender->GetPort() : port - 4;
			// process all source packets
			do {
				CMD4Hash fileid = packet.ReadHash();
				if (CPartFile *file = theApp->downloadqueue->GetFileByID(fileid)) {
					file->AddSources(packet, ip, serverTcpPort, SF_REMOTE_SERVER, false);
				} else {
					AddDebugLogLineC(logServerUDP, "Sources received for unknown file");
					// skip sources for that file
					uint8 count = packet.ReadUInt8();
					packet.Seek(count * (4 + 2), wxFromCurrent);
				}

				if (packet.GetPosition() + 2 < size) {
					// An additional packet?
					uint8 protocol = packet.ReadUInt8();
					uint8 new_opcode = packet.ReadUInt8();

					if (protocol != OP_EDONKEYPROT || new_opcode != OP_GLOBFOUNDSOURCES) {
						AddDebugLogLineC(logServerUDP,
							"Server sources reply got additional bogus bytes.");
						break;
					}
				}
			} while ((packet.GetPosition() + 2) < size);
			break;
		}

		case OP_GLOBSERVSTATRES: {
			if (!update) {
				throw wxString(
					CFormat("Unknown server on a OP_GLOBSERVSTATRES packet (%s:%d)") %
					Uint32toStringIP(ip) % (port - 4));
			}
			if (size < 12) {
				throw wxString(CFormat("Invalid OP_GLOBSERVSTATRES packet (size=%u)") % size);
			}
			uint32 challenge = packet.ReadUInt32();
			if (challenge != update->GetChallenge()) {
				throw wxString(CFormat("Invalid challenge on OP_GLOBSERVSTATRES packet (0x%x "
						       "!= 0x%x)") %
					       challenge % update->GetChallenge());
			}

			update->SetChallenge(0);
			// While it is pending, the challenge above is the obfuscated ping's.
			if (update->GetCryptPingReplyPending()) {
				update->NoteCryptPing(true);
			}
			update->SetCryptPingReplyPending(false);
			update->SetKeyRecoveryPing(false);
			time_t currentTime = time(NULL);
			update->SetLastPingedTime(
				currentTime - (rand() % HR2S(1))); // if we used Obfuscated ping, we still
								   // need to reset the time properly

			ServerStatusReply::ApplyServerStatus(
				*update, ReadServerStatus(packet, size), false, ::GetTickCount64());

			Notify_ServerRefresh(update);

			update->SetLastDescPingedCount(false);
			if (update->GetLastDescPingedCount() < 2) {
				RequestDescription(*update);
			} else {
				update->SetLastDescPingedCount(true);
			}

			theApp->ShowUserCount();
			break;
		}
		case OP_SERVER_DESC_RES: {
			if (!update) {
				throw(wxString("Received OP_SERVER_DESC_RES from an unknown server"));
			}

			// old packet: <name_len 2><name name_len><desc_len 2 desc_en>; new packet:
			// <challenge 4><taglist>. Both use the same opcode, so to tell them apart
			// the first two bytes of <challenge>, in network byte order, have to be an
			// invalid <name_len> at least.

			uint16 Len = packet.ReadUInt16();

			packet.Seek(-2, wxFromCurrent); // Step back

			if (size >= 8 && Len == INV_SERV_DESC_LEN) {

				if (update->GetDescReqChallenge() != 0 &&
					packet.ReadUInt32() == update->GetDescReqChallenge()) {

					update->SetDescReqChallenge(0);

					uint32 uTags = packet.ReadUInt32();
#ifdef ENABLE_IPV6
					CNetworkAddress ipv6 = CNetworkAddress::Absent();
					uint8 nattIPv6Flags = 0;
#endif
					for (uint32 i = 0; i < uTags; ++i) {
						// Force Unicode=true rather than relying on the
						// server's SRV_TCPFLG_UNICODE bit: many real-world
						// servers ship UTF-8 strings without advertising
						// the capability, and parsing as non-Unicode
						// mangles them. The OP_SERVERIDENT handler and the
						// .met load-time parse do the same (#831).
						CTag tag(packet, true);
						switch (tag.GetNameID()) {
						case ST_SERVERNAME:
							update->SetListName(tag.GetStr());
							break;
						case ST_DESCRIPTION:
							update->SetDescription(tag.GetStr());
							break;
						case ST_DYNIP:
							update->SetDynIP(tag.GetStr());
							break;
						case ST_VERSION:
							if (tag.IsStr()) {
								update->SetVersion(tag.GetStr());
							} else if (tag.IsInt()) {
								update->SetVersion(CFormat("%u.%u") %
										   (tag.GetInt() >> 16) %
										   (tag.GetInt() & 0xFFFF));
							}
							break;
						case ST_AUXPORTSLIST:
							update->SetAuxPortsList(tag.GetStr());
							break;
#ifdef ENABLE_IPV6
						case ST_IPV6:
							// GetHash() asserts on another type.
							if (tag.IsHash()) {
								ipv6 = ServerNatTIPv6::ParseGlobalIPv6(
									tag.GetHash().GetHash());
							}
							break;
						case ST_NATT_IPV6:
							if (tag.IsInt() && tag.GetInt() <= 0xFF) {
								nattIPv6Flags =
									static_cast<uint8>(tag.GetInt());
							}
							break;
#endif
						default:
							// Unknown tag
							;
						}
					}
#ifdef ENABLE_IPV6
					update->SetDescribedNattIPv6(ipv6, nattIPv6Flags);
#endif
				} else {
					// A server sent a new-style description packet, with a
					// challenge, although we did not ask for one. That happens
					// when several servers run on one machine with multiple
					// IPs: asked for a description, such a server answers twice
					// from the same IP. Ignore this packet.
				}
			} else {
				update->SetDescription(packet.ReadString(update->GetUnicodeSupport()));
				update->SetListName(packet.ReadString(update->GetUnicodeSupport()));
			}
			break;
		}
		default:
			AddDebugLogLineC(logServerUDP, CFormat("Unknown Server UDP opcode %x") % opcode);
		}
	} catch (const wxString &error) {
		AddDebugLogLineN(logServerUDP, "Error while processing incoming UDP Packet: " + error);
	} catch (const CInvalidPacket &error) {
		AddDebugLogLineN(logServerUDP, "Invalid UDP packet encountered: " + error.what());
	} catch (const CEOFException &e) {
		AddDebugLogLineN(logServerUDP, "IO error while processing incoming UDP Packet: " + e.what());
	}

	if (update) {
		update->ResetFailedCount();
		Notify_ServerRefresh(update);
	}
}

void CServerUDPSocket::OnReceiveError(int errorCode, uint32 ip, uint16 port)
{
	CMuleUDPSocket::OnReceiveError(errorCode, ip, port);

#ifdef ENABLE_IPV6
	// An IPv6 source has no IPv4 to look up: ip 0 could match a dynamic-IP server not resolved yet.
	// The failure counter belongs to the IPv4 path.
	if (ip == 0) {
		return;
	}
#endif
	// If we are not currently pinging this server, increase the failure counter
	CServer *pServer = theApp->serverlist->GetServerByIPUDP(ip, port, true);
	if (pServer && !pServer->GetCryptPingReplyPending() &&
		GetTickCount64() - pServer->GetLastPinged() >= SEC2MS(30)) {
		pServer->AddFailedCount();
		Notify_ServerRefresh(pServer);
	}
}

#ifdef ENABLE_IPV6
bool CServerUDPSocket::SendStatusRequestIPv6(
	CPacket *packet, const CNetworkAddress &address, uint16 port, uint32 challenge)
{
	m_statusChallengesIPv6.plain = challenge;
	// natT: pinned to NatTSourceIPv6(), the source the obfuscated 0x9F leaves from and the /64 key
	// is stamped with, which ShouldPingServerOverIPv6() gates the request on.
	if (!CMuleUDPSocket::TrySendPacket(packet, address, port, false, nullptr, false, 0, true)) {
		m_statusChallengesIPv6.plain = 0;
		return false;
	}
	return true;
}

bool CServerUDPSocket::SendCryptPingIPv6(
	CPacket *packet, const CNetworkAddress &address, uint16 port, uint32 challenge)
{
	m_statusChallengesIPv6.obfuscated = challenge;
	// The same NAT-T pinning as the plain request, so the reply arrives on the /64 the key is
	// stamped with. The datagram is raw: the packet only carries its bytes, nothing is encrypted.
	if (!CMuleUDPSocket::TrySendPacket(packet, address, port, false, nullptr, false, 0, true)) {
		m_statusChallengesIPv6.obfuscated = 0;
		return false;
	}
	// The answer window of the IPv4 obfuscated ping starts when it goes out (ServerList.cpp gives
	// it 20 s before the plain fallback); the crypt ping gets the same window from this moment.
	m_statusChallengesIPv6.obfuscatedSentMs = ::GetTickCount64();
	return true;
}

bool CServerUDPSocket::MaySendForeignKeyPing(const CServer &server) const
{
	return m_foreignKeyPings.MaySend({ server.GetIP(), server.GetPort() }, ::GetTickCount64());
}

bool CServerUDPSocket::SendForeignKeyPing(CPacket *packet, const CServer &server, uint32 challenge)
{
	// Pinned as SendCryptPingIPv6(): the key is for the /64 the ping leaves from.
	const CNetworkAddress &address = server.GetDescribedIPv6();
	const uint16 port = static_cast<uint16>(server.GetPort() + ServerUDPIPv6::kCryptPingPortOffset);
	if (!CMuleUDPSocket::TrySendPacket(packet, address, port, false, nullptr, false, 0, true)) {
		return false;
	}
	m_foreignKeyPings.NoteSent(
		{ server.GetIP(), server.GetPort() }, address, challenge, ::GetTickCount64());
	return true;
}

bool CServerUDPSocket::TakeForeignKeyAnswer(
	const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length)
{
	uint8_t *payload = buffer;
	const int bufLen = static_cast<int>(length);
	const int decryptedLen = DecryptWithServerUdpKeys(
		m_foreignKeyPings.ChallengesFor(address, port), bufLen, [&](std::uint32_t challenge) {
			return CEncryptedDatagramSocket::DecryptReceivedServer(
				buffer, bufLen, &payload, challenge, 0);
		});
	if (decryptedLen >= bufLen || decryptedLen < 2) {
		return false;
	}
	theStats::AddDownOverheadOther(length);
	CMemFile packet(payload + 2, decryptedLen - 2);
	const unsigned size = packet.GetLength();
	// The key and the port it goes to are the last fields of the extended answer.
	if (payload[0] != OP_EDONKEYPROT || payload[1] != OP_GLOBSERVSTATRES || size < 40) {
		return true;
	}
	const auto answered = m_foreignKeyPings.Take(address, port, packet.ReadUInt32());
	CServer *server =
		answered ? theApp->serverlist->GetServerByIPTCP(answered->ip, answered->port) : nullptr;
	// The description may have named another address since the ping.
	if (server == nullptr || server->GetDescribedIPv6() != address) {
		return true;
	}
	const ServerStatusReply::ServerStatus status = ReadServerStatus(packet, size);
	server->SetServerKeyUDP64(status.udpKey,
		status.udpObfuscationPort,
		PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6()));
	server->NoteServerKeyUDP64Source(address, ::GetTickCount64());
	AddDebugLogLineN(logServerUDP,
		"IPv6 UDP key of " + server->GetListName() + " from " +
			AddressWithPort(address.ToWxString(), port));
	return true;
}

void CServerUDPSocket::OnIPv6PacketReceived(
	const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length)
{
	if (TakeForeignKeyAnswer(address, port, buffer, length)) {
		return;
	}
	CServerConnect *connect = theApp->serverconnect;
	CServer *server = connect->GetCurrentServer();
	ServerUDPIPv6::StatusReplyFacts facts;
	facts.serverConnected = server != nullptr;
	facts.announcedIPv6 = connect->GetConnectedServerIPv6();
	facts.source = address;
	facts.sourcePort = port;
	facts.serverUdpPort = server ? static_cast<uint16>(server->GetPort() + 4) : 0;
	facts.serverObfuscatedUdpPort = server ? static_cast<uint16>(server->GetPort() + 12) : 0;

	// The crypt ping reply comes from TCP+12 and is encrypted; the plain one from TCP+4, in clear.
	const bool obfuscated = ServerUDPIPv6::AcceptsObfuscatedStatusSourceOverIPv6(facts);
	uint8_t *payload = buffer;
	size_t payloadLength = length;
	if (obfuscated) {
		// The crypt ping reply is keyed with our challenge. A datagram that does not decrypt comes
		// back unchanged and is dropped: the server never answers it in clear.
		if (m_statusChallengesIPv6.obfuscated == 0) {
			AddDebugLogLineN(logServerUDP,
				"Ignoring IPv6 UDP packet from " +
					AddressWithPort(address.ToWxString(), port));
			return;
		}
		const int bufLen = static_cast<int>(length);
		const int decryptedLen = CEncryptedDatagramSocket::DecryptReceivedServer(
			buffer, bufLen, &payload, m_statusChallengesIPv6.obfuscated, 0);
		if (decryptedLen == bufLen || decryptedLen < 2) {
			AddDebugLogLineN(logServerUDP,
				"Ignoring undecryptable IPv6 UDP packet from " +
					AddressWithPort(address.ToWxString(), port));
			return;
		}
		payloadLength = static_cast<size_t>(decryptedLen);
	}
	facts.protocol = payload[0];
	facts.opcode = payload[1];
	if (!obfuscated && !ServerUDPIPv6::AcceptsServerStatusReplyOverIPv6(facts)) {
		AddDebugLogLineN(logServerUDP,
			"Ignoring IPv6 UDP packet from " + AddressWithPort(address.ToWxString(), port));
		return;
	}

	// The connection holds a copy of the list entry; the status goes to the entry itself, which
	// the GUI, EC and the ping bookkeeping read. Same rule as IsCurrentServer().
	CServer *entry = theApp->serverlist->GetServerMatching(*server);
	if (entry == nullptr) {
		AddDebugLogLineN(logServerUDP,
			"Ignoring IPv6 status reply: the connected server is no longer in the list");
		return;
	}

	CMemFile packet(payload + 2, payloadLength - 2);
	const unsigned size = packet.GetLength();
	theStats::AddDownOverheadOther(size);
	try {
		// The same checks as the IPv4 answer, against the challenge of the IPv6 request. One answer
		// per request.
		if (size < 12) {
			throw wxString(CFormat("Invalid OP_GLOBSERVSTATRES packet (size=%u)") % size);
		}
		const uint32 challenge = packet.ReadUInt32();
		if (obfuscated) {
			ServerUDPIPv6::ObfuscatedReplyFacts reply;
			reply.protocol = facts.protocol;
			reply.opcode = facts.opcode;
			reply.challenge = challenge;
			reply.armedChallenge = m_statusChallengesIPv6.obfuscated;
			if (!ServerUDPIPv6::AcceptsObfuscatedStatusReplyOverIPv6(reply)) {
				AddDebugLogLineN(logServerUDP,
					"Ignoring IPv6 UDP packet from " +
						AddressWithPort(address.ToWxString(), port));
				return;
			}
			m_statusChallengesIPv6.TakeObfuscated(challenge);
			ServerUDPIPv6::RetirePlainOnObfuscatedAnswer(m_statusChallengesIPv6);
		} else if (!m_statusChallengesIPv6.TakePlain(challenge)) {
			throw wxString(CFormat("Invalid challenge on IPv6 OP_GLOBSERVSTATRES packet (0x%x "
					       "!= 0x%x)") %
				       challenge % m_statusChallengesIPv6.plain);
		} else {
			// The plain answer retires the obfuscated slot with it
			// (RetireObfuscatedOnPlainAnswer): the round's status is learned, and a timed-out
			// crypt ping must not keep the route plain forever.
			ServerUDPIPv6::RetireObfuscatedOnPlainAnswer(m_statusChallengesIPv6);
		}
		// The IPv4 challenge, ping bookkeeping, the IPv4 key, flags, the failure counter and the
		// description request stay with the IPv4 answer. What the IPv6 answer adds is the /64 key
		// with the UDP obfuscation port that answers it, stamped with the /64 of the source our
		// IPv6 datagrams pin to: the snapshot CServerConnect pins the obfuscated 0x9F to as well,
		// so the key lives exactly as long as the sends that use it can. The IPv4 path resets the
		// failure counter at the end of ProcessPacket(), the IPv6 one never does.
		const CNetworkAddress sourceIPv6 =
			PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6());
		ServerStatusReply::ApplyServerStatus(
			*entry, ReadServerStatus(packet, size), true, ::GetTickCount64(), sourceIPv6);
		entry->NoteServerKeyUDP64Source(address, ::GetTickCount64());
		Notify_ServerRefresh(entry);
		theApp->ShowUserCount();
	} catch (const wxString &error) {
		AddDebugLogLineN(logServerUDP, "Error while processing incoming IPv6 UDP Packet: " + error);
	} catch (const CEOFException &e) {
		AddDebugLogLineN(
			logServerUDP, "IO error while processing incoming IPv6 UDP Packet: " + e.what());
	}
}
#endif

void CServerUDPSocket::SendPacket(
	CPacket *packet, CServer *host, bool delPacket, bool rawpacket, uint16 port_offset)
{
	ServerUDPPacket item;

	if (host->HasDynIP()) {
		item.addr = host->GetDynIP();
		item.serverPort = host->GetPort();
	} else {
		item.ip = host->GetIP();
	}

	// 4 (default) for standard sending, 12 for obfuscated ping, that's all for now.
	// Might be changed if encrypted below, so don't move it.
	item.port = host->GetPort() + port_offset;

	// We might need to encrypt the packet for this server.
	if (!rawpacket && ServerWayUdpReady(thePrefs::IsServerCryptLayerUDPEnabled(),
				  host->GetServerKeyUDP(),
				  host->SupportsObfuscationUDP())) {
		uint16 uRawPacketSize = packet->GetPacketSize() + 2;
		uint8_t *pRawPacket = new uint8_t[uRawPacketSize];
		memcpy(pRawPacket, packet->GetUDPHeader(), 2);
		memcpy(pRawPacket + 2, packet->GetDataBuffer(), packet->GetPacketSize());

		uRawPacketSize = CEncryptedDatagramSocket::EncryptSendServer(
			&pRawPacket, uRawPacketSize, host->GetServerKeyUDP());
		AddDebugLogLineN(logServerUDP,
			CFormat("Sending encrypted packet to server %s, UDPKey %u, port %u, original OPCode "
				"0x%02x") %
				host->GetListName() % host->GetServerKeyUDP() %
				host->GetObfuscationPortUDP() % packet->GetOpCode());
		item.port = host->GetObfuscationPortUDP();

		CMemFile encryptedpacket(pRawPacket + 2, uRawPacketSize - 2);
		item.packet = std::make_unique<CPacket>(encryptedpacket, pRawPacket[0], pRawPacket[1]);
		delete[] pRawPacket;

		if (delPacket) {
			delete packet;
		}

	} else {
		AddDebugLogLineN(logServerUDP,
			CFormat("Sending regular packet to server %s, port %u (raw = %s), OPCode 0x%02x") %
				host->GetListName() % host->GetObfuscationPortUDP() %
				(rawpacket ? "True" : "False") % packet->GetOpCode());
		if (delPacket) {
			item.packet.reset(packet);
		} else {
			item.packet = std::make_unique<CPacket>(*packet);
		}
	}

	if (!m_queue.Push(std::move(item))) {
		AddDebugLogLineN(logServerUDP, "Dropping server UDP packet: pending DNS queue is full.");
		return;
	}

	// If there is more than one item in the queue,
	// then we are already waiting for a dns query.
	if (m_queue.Size() == 1) {
		SendQueue();
	}
}

void CServerUDPSocket::SendQueue()
{
	while (!m_queue.Empty()) {
		ServerUDPPacket &item = m_queue.Front();

		// Do we need to do a DNS lookup before sending?
		wxASSERT(item.ip || !item.addr.IsEmpty());
		if (!item.addr.IsEmpty()) {
			// This not an ip but a hostname. Resolve it.
			CServer *update = theApp->serverlist->GetServerByAddress(item.addr, item.serverPort);
			if (update) {
				const uint64 now = ::GetTickCount64();
				// Ticks count from boot: 0 means never resolved, not checked recently.
				if (update->GetLastDNSSolve() == 0 ||
					update->GetLastDNSSolve() + DNS_SOLVE_TIME < now) {
					// Its time for a new check.
					CAsyncDNS *dns = new CAsyncDNS(item.addr, DNS_UDP, theApp, this);
					if ((dns->Create() != wxTHREAD_NO_ERROR) ||
						(dns->Run() != wxTHREAD_NO_ERROR)) {
						// Not much we can do here, just drop the packet.
						dns->Delete();
						DropQueuedPacket();
						continue;
					}
					update->SetDNSError(false);
					update->SetLastDNSSolve(now);
					// Wait for the DNS query to be resolved
					return;
				} else {
					// It has been checked recently, don't re-check yet.
					if (update->GetDNSError()) {
						// Drop the packet, dns failed last time
						AddDebugLogLineN(logServerUDP,
							"Trying to send a UDP packet to a server host that "
							"failed DNS: " +
								item.addr);
						DropQueuedPacket();
						continue;
					} else {
						// It has been solved or is solving.
						if (update->GetIP()) {
							// It has been solved and ok
							AddDebugLogLineN(logServerUDP,
								"Sending a UDP packet to a resolved DNS "
								"server host: " +
									item.addr);
							// Update the item IP
							item.ip = update->GetIP();
							// It'll fallback to the sending.
						} else {
							AddDebugLogLineN(logServerUDP,
								"Trying to send a UDP packet to a server "
								"host that is checking DNS: " +
									item.addr);
							// Let the packet queued, and wait for resolution
							// Meanwhile, send other packets.
							m_queue.RotateFront();
							return;
						}
					}
				}
			} else {
				AddDebugLogLineN(logServerUDP,
					"Trying to send a UDP packet to a server host that is not on "
					"serverlist");
				// Not much we can do here, just drop the packet.
				DropQueuedPacket();
				continue;
			}
		}

		CServer *update = theApp->serverlist->GetServerByIPUDP(item.ip, item.port, true);
		if (update) {
			AddDebugLogLineN(
				logServerUDP, "Sending a UDP packet to a server: " + update->GetAddress());
			// Don't encrypt, as this is already either encrypted or refused to encrypt.
			ServerUDPPacket outgoing = m_queue.Pop();
			CMuleUDPSocket::SendPacket(outgoing.packet.release(),
				outgoing.ip,
				outgoing.port,
				false,
				nullptr,
				false,
				0);
		} else {
			AddDebugLogLineN(logServerUDP,
				"Sending a UDP packet to a server no in serverlist: " +
					Uint32_16toStringIP_Port(item.ip, item.port));
			DropQueuedPacket();
		}
	}
}

void CServerUDPSocket::DropQueuedPacket()
{
	m_queue.Pop();
}

void CServerUDPSocket::OnHostnameResolved(uint32 ip)
{
	wxCHECK_RET(m_queue.Size(), "DNS query returned, but no packets are queued.");

	const ServerUDPPacket &item = m_queue.Front();
	wxCHECK_RET(!item.ip && !item.addr.IsEmpty(), "DNS resolution not expected.");

	/* An asynchronous database routine completed. */
	CServer *update = theApp->serverlist->GetServerByAddress(item.addr, item.serverPort);
	if (ip == 0) {
		// The server may have been removed while its name was being resolved.
		if (update) {
			update->SetDNSError(true);
		}
		DropQueuedPacket();
	} else if (!IsGoodServerIP(ip, thePrefs::FilterLanIPs()) || theApp->ipfilter->IsFiltered(ip, true)) {
		// The checks the TCP connect makes: the name may point anywhere. Marked as a DNS error so
		// later packets are dropped until the next lookup; with neither that nor an IP set,
		// SendQueue() would wait for a lookup that is not running, and stall the queue.
		if (update) {
			update->SetDNSError(true);
		}
		AddDebugLogLineN(logServerUDP,
			CFormat("Not sending to %s (%s): filtered") % item.addr % Uint32toStringIP(ip));
		DropQueuedPacket();
	} else {
		if (update) {
			update->SetID(ip);
		}
	}

	SendQueue();
}
// File_checked_for_headers
