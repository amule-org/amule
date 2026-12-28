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
// An OP_GLOBSERVSTATRES, over IPv4 or IPv6: what it carries and what it sets on the server. Pure and
// templated, so a test can use a fake server: CServer needs the whole application to build.

#ifndef AMULE_SERVER_STATUS_REPLY_H
#define AMULE_SERVER_STATUS_REPLY_H

#include "NetworkAddress.h" // Needed for the /64 the key is stamped with

#include <cstdint>

namespace ServerStatusReply
{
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
	// Lugdunum's answer to a plain ping has neither port.
	bool hasObfuscationPorts = false;
	std::uint16_t tcpObfuscationPort = 0;
	std::uint16_t udpObfuscationPort = 0;
};

// What an answer sets, shared by the IPv4 and the IPv6 answer; the key of an IPv6 answer is the
// /64's, so it never lands on the IPv4 fields and goes to fields of its own instead. An IPv6 answer
// updates the counters and the ping, and the /64 key with the UDP obfuscation port that answers it.
// @a nowMs is the clock, injected so a test can fix it. @a prefix64 is the /64 of our own source
// the IPv6 answer arrived on: the key is stamped with it and dies with it. An IPv4 answer has no
// such /64, hence the default.
template <class Server>
void ApplyServerStatus(Server &server,
	const ServerStatus &status,
	bool overIPv6,
	std::uint64_t nowMs,
	const CNetworkAddress &prefix64 = CNetworkAddress::Absent())
{
	// SetPing takes uint32 as parameter, enough for the ping
	server.SetPing(static_cast<std::uint32_t>(nowMs - server.GetLastPinged()));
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
		if (status.hasObfuscationPorts) {
			server.SetObfuscationPortTCP(status.tcpObfuscationPort);
			server.SetObfuscationPortUDP(status.udpObfuscationPort);
		}
	} else {
		// The /64 key and the IPv6 UDP obfuscation port, apart from the IPv4 key and the IPv4 ports
		// above: an IPv6 answer must not disturb the IPv4 exchange, and the key is the server's for
		// the /64 it answered on, which is ours alone while @a prefix64 still matches.
		server.SetServerKeyUDP64(status.udpKey, status.udpObfuscationPort, prefix64);
	}
}
} // namespace ServerStatusReply

#endif // AMULE_SERVER_STATUS_REPLY_H
