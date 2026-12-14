//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program contributed by third-party developers are copyrighted
// by their respective authors.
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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
//
// The server UDP socket over IPv6, for one exchange only: OP_GLOBSERVSTATREQ out to the connected
// server's ST_IPV6, OP_GLOBSERVSTATRES back. Pure decisions, no socket. Searches and source
// requests of every server stay on IPv4, and so does the failure counter.

#ifndef AMULE_SERVER_UDP_IPV6_H
#define AMULE_SERVER_UDP_IPV6_H

#include "NetworkAddress.h"
#include "PeerAddressing.h" // Needed for CanKeyEd2kUdpOnIPv6

#include <protocol/Protocols.h>              // Needed for OP_EDONKEYPROT
#include <protocol/ed2k/Client2Server/UDP.h> // Needed for OP_GLOBSERVSTATRES

#include <cstdint>

namespace ServerUDPIPv6
{
struct PingFacts
{
	// The connected server's ST_IPV6, as ServerNatTIPv6::ParseGlobalIPv6() read it: Absent unless it
	// announced one. The server's ST_NATT_IPV6 is deliberately not a fact: its bit 0x01 is for the
	// 0x9F keepalive, and the status request needs only that the server announced an address.
	CNetworkAddress serverIPv6;
	// The server IP filter refuses serverIPv6 (the server hands out the address and it may be a
	// third party's, so the filter checks it as it does for the keepalive).
	bool serverIPv6Filtered = false;
	// The server UDP socket is bound to IPv6 (the policy may keep it on IPv4).
	bool socketIPv6Open = false;
	// The IPv6 of ours a plain datagram leaves from (PeerAddressing::OwnIPv6ForDatagram()).
	CNetworkAddress ownIPv6;
};

// Whether to send one plain OP_GLOBSERVSTATREQ to the connected server's IPv6, besides the IPv4
// one. A proxy is not a fact: CMuleUDPSocket::SendTo() already discards every IPv6 datagram of a
// socket that has one, since the SOCKS5 relay carries IPv4 only, and a second check here could
// disagree.
inline bool ShouldPingServerOverIPv6(const PingFacts &facts)
{
	return PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.serverIPv6) && !facts.serverIPv6Filtered &&
	       facts.socketIPv6Open && PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.ownIPv6);
}

struct StatusReplyFacts
{
	// A server connection is up; the other fields describe that server.
	bool serverConnected = false;
	// Its ST_IPV6.
	CNetworkAddress announcedIPv6;
	// Where the datagram came from.
	CNetworkAddress source;
	std::uint16_t sourcePort = 0;
	// The server's TCP port + 4, where it answers from.
	std::uint16_t serverUdpPort = 0;
	// The first two bytes of the datagram, which this branch reads plain.
	std::uint8_t protocol = 0;
	std::uint8_t opcode = 0;
};

// Whether an IPv6 datagram on the server socket is the status answer of the connected server: its
// announced address and UDP port exactly, protocol 0xE3 and opcode 0x97, and nothing else. The
// socket takes IPv6 from anyone once it is dual-stack, so every other sender or opcode (search
// results and found sources included, whose sources are IPv4) is dropped without effect.
inline bool AcceptsServerStatusReplyOverIPv6(const StatusReplyFacts &facts)
{
	return facts.serverConnected && facts.protocol == OP_EDONKEYPROT &&
	       facts.opcode == OP_GLOBSERVSTATRES &&
	       PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.announcedIPv6) &&
	       facts.source == facts.announcedIPv6 && facts.serverUdpPort != 0 &&
	       facts.sourcePort == facts.serverUdpPort;
}

// What an OP_GLOBSERVSTATRES carries, read after the challenge.
struct ServerStatus
{
	std::uint32_t users = 0;
	std::uint32_t files = 0;
	std::uint32_t maxUsers = 0;
	std::uint32_t softFiles = 0;
	std::uint32_t hardFiles = 0;
	std::uint32_t udpFlags = 0;
	std::uint32_t lowIDUsers = 0;
	std::uint32_t udpKey = 0;
	std::uint16_t tcpObfuscationPort = 0;
	std::uint16_t udpObfuscationPort = 0;
};

// What an answer sets, shared by the IPv4 and the IPv6 answer; the key of an IPv6 answer is the
// /64's, so it never lands on the IPv4 fields. An IPv6 answer only updates the counters and the
// ping. @a nowMs is the clock, injected so a test can fix it.
template <class Server>
void ApplyServerStatus(Server &server, const ServerStatus &status, bool overIPv6, std::uint64_t nowMs)
{
	// SetPing takes uint32 as parameter, enough for the ping
	server.SetPing(nowMs - server.GetLastPinged());
	server.SetUserCount(status.users);
	server.SetFileCount(status.files);
	server.SetMaxUsers(status.maxUsers);
	server.SetSoftFiles(status.softFiles);
	server.SetHardFiles(status.hardFiles);
	server.SetLowIDUsers(status.lowIDUsers);
	if (!overIPv6) {
		server.SetUDPFlags(status.udpFlags);
		server.SetUDPStatusKnown();
		server.SetServerKeyUDP(status.udpKey);
		server.SetObfuscationPortTCP(status.tcpObfuscationPort);
		server.SetObfuscationPortUDP(status.udpObfuscationPort);
	}
}
} // namespace ServerUDPIPv6

#endif // AMULE_SERVER_UDP_IPV6_H
