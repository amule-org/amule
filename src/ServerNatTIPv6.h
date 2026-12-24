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
// What an ed2k server announces for NAT traversal over IPv6, in OP_SERVERIDENT to its own clients and
// in OP_SERVER_DESC_RES to those of other servers: its own IPv6 (ST_IPV6) and the ST_NATT_IPV6 bit
// mask, and the /64 the IPv6 status answer's key is keyed to. Pure decoding and comparison, no socket.
#ifndef AMULE_SERVER_NATT_IPV6_H
#define AMULE_SERVER_NATT_IPV6_H

#include "NetworkAddress.h"
#include "PeerAddressing.h" // Needed for CanKeyEd2kUdpOnIPv6

#include <cstdint>

namespace ServerNatTIPv6
{
// ST_NATT_IPV6 bits.
// The server takes the proof-form 0x9F over IPv6 into a separate slot and appends the peer's
// IPv6 endpoint to 0x61.
constexpr std::uint8_t NATT_IPV6_KEEPALIVE = 0x01;
// IPv6 obfuscated UDP: the server-way obfuscated datagrams, answered to the UDP obfuscation port of
// the IPv6 status answer. ed2k-server 0.9.91 announces it once both of its IPv6 listeners bind.
constexpr std::uint8_t NATT_IPV6_OBFUSCATED = 0x02;

// The server takes the cross-server NAT callback request over IPv6 (ed2k-server 0.9.92).
constexpr std::uint8_t NATT_IPV6_FOREIGN = 0x04;

inline bool KeepaliveOverIPv6(std::uint8_t flags) noexcept
{
	return (flags & NATT_IPV6_KEEPALIVE) != 0;
}

inline bool ObfuscatedOverIPv6(std::uint8_t flags) noexcept
{
	return (flags & NATT_IPV6_OBFUSCATED) != 0;
}

// The request goes obfuscated, so the server's obfuscated IPv6 listeners are needed too.
inline bool ForeignCallbackOverIPv6(std::uint8_t flags) noexcept
{
	return (flags & NATT_IPV6_FOREIGN) != 0 && ObfuscatedOverIPv6(flags);
}

// Whether the /64 key an IPv6 status answer carried is still ours. The server keys it to the /64 it
// answered on, so it is kept only while that /64 is the one our datagrams leave from now: when our
// /64 changes, the key dies with it and the obfuscated 0x9F goes nowhere. An absent stamp is never
// current -- with no IPv6 of ours there is nothing to compare, and two absent addresses would
// otherwise match.
inline bool Prefix64IsCurrent(const CNetworkAddress &stamp, const CNetworkAddress &current)
{
	return !stamp.IsAbsent() && stamp.TruncatedToPrefix(64) == current.TruncatedToPrefix(64);
}

// 16 network-order bytes as an address, or Absent: the server's ST_IPV6 tag and the peer's IPv6
// in a 54-byte 0x61. CanKeyEd2kUdpOnIPv6() is the predicate: a global unicast IPv6 with no scope
// is the only kind a peer can reach and the only kind the ed2k UDP code keys, so zero-filled,
// private, documentation or loopback bytes never read as an address.
inline CNetworkAddress ParseGlobalIPv6(const std::uint8_t *bytes) noexcept
{
	const CNetworkAddress address = CNetworkAddress::FromIPv6Bytes(bytes);
	return PeerAddressing::CanKeyEd2kUdpOnIPv6(address) ? address : CNetworkAddress::Absent();
}
} // namespace ServerNatTIPv6

#endif // AMULE_SERVER_NATT_IPV6_H
