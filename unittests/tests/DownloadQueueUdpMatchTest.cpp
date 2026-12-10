//
// This file is part of the aMule Project.
//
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

// Peer identity: what identifies a peer once a peer can be IPv6.
//
// Before this change a peer was a 32-bit address, so an inbound IPv6 peer was accepted by the
// socket and then dropped -- there was nothing to index it under. Widening that identity has three
// failure modes worth pinning, and only one of them is about IPv6:
//
//   1. Merging two peers that are not the same peer. Keeping absence separate from 0.0.0.0 is
// hardening rather than a bug observed in #1314. Any new address-keyed container must preserve this
// invariant.
//   2. Silently changing IPv4 behaviour. The characterisation half of this file records what an
// IPv4 peer's identity does today, at the value level the unit tests can reach, so a regression in
// the widening is loud.
//   3. Handing a subsystem an address it cannot represent. Kad is IPv4 behind a documented
// conversion boundary, and ed2k UDP obfuscation derives its key from a 32-bit address, so an
// inbound datagram has to be routed by what its peer address can actually reach.

// Which queued download source a UDP reply belongs to, decided by address and not by a 32-bit host.
//
// The reply handlers (OP_REASKACK, OP_QUEUEFULL, OP_FILENOTFOUND) used to find the asking source by
// the uint32 form of the datagram's address. An IPv6 source has none, so it was a 0, which matched
// any source whose own IPv4 was 0. The decision is the pure DownloadQueueUdpMatch::Matches().

#include <muleunit/test.h>

#include <DownloadQueue.h>

using namespace muleunit;

DECLARE_SIMPLE(DownloadQueueUdpMatch)

namespace
{
const CNetworkAddress kV6 = CNetworkAddress::FromString("2001:db8::1");
const CNetworkAddress kOtherV6 = CNetworkAddress::FromString("2001:db8::2");
const CNetworkAddress kV4 = CNetworkAddress::FromIPv4NetworkOrder(0x0100000Au);      // 10.0.0.1
const CNetworkAddress kOtherV4 = CNetworkAddress::FromIPv4NetworkOrder(0x0200000Au); // 10.0.0.2
} // namespace

TEST(DownloadQueueUdpMatch, IPv6SourceMatchesItsClient)
{
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(kV6, 4672, kV6, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, kOtherV6, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, kV6, 4673));
}

TEST(DownloadQueueUdpMatch, IPv6SourceNeverMatchesAClientWithoutIPv6)
{
	// A client with no address at all, with 0.0.0.0, and with another IPv4: what a 0 used to match.
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, CNetworkAddress::Absent(), 4672));
	ASSERT_FALSE(
		DownloadQueueUdpMatch::Matches(kV6, 4672, CNetworkAddress::FromIPv4NetworkOrder(0), 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, kV4, 4672));
	// And the reverse: an IPv4 source never lands on an IPv6 client.
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV4, 4672, kV6, 4672));
}

TEST(DownloadQueueUdpMatch, AbsentOrUnspecifiedSourceMatchesNothing)
{
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::Absent(), 4672, CNetworkAddress::Absent(), 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::AnyIPv6(), 4672, CNetworkAddress::AnyIPv6(), 4672));
	const CNetworkAddress zero = CNetworkAddress::FromIPv4NetworkOrder(0);
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(zero, 4672, zero, 4672));
}

TEST(DownloadQueueUdpMatch, IPv4StillMatchesAsBefore)
{
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(kV4, 4672, kV4, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV4, 4672, kOtherV4, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV4, 4672, kV4, 4673));
	// The same value as the 32-bit overload builds it.
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(0x0100000Au), 4672, kV4, 4672));
	// The 32-bit overload's zero names nobody.
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(0), 4672, CNetworkAddress::Absent(), 4672));
}

TEST(DownloadQueueUdpMatch, MappedIPv4MatchesTheIPv4Client)
{
	const CNetworkAddress mapped = CNetworkAddress::FromString("::ffff:10.0.0.1");
	ASSERT_TRUE(mapped.IsIPv4Mapped());
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(mapped, 4672, kV4, 4672));
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(kV4, 4672, mapped, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(mapped, 4672, kOtherV4, 4672));
}
