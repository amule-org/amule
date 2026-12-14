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

#include <muleunit/test.h>

#include "NatPunchIPv6.h"

using namespace muleunit;
using namespace NatPunch;

namespace
{
constexpr std::uint16_t kPort = 4672;

CNetworkAddress Global()
{
	return CNetworkAddress::FromString("2a00:1450:4001::2");
}

IPv6DialFacts Ready()
{
	IPv6DialFacts facts;
	facts.requester = true;
	facts.canKey = true;
	facts.peerAllowed = true;
	facts.quicServed = true;
	facts.socketRoom = true;
	facts.hasHash = true;
	return facts;
}
} // namespace

DECLARE_SIMPLE(IPv6RequesterDial)

TEST(IPv6RequesterDial, DialsWhenEveryRuleHolds)
{
	ASSERT_TRUE(ShouldDialIPv6Requester(Global(), kPort, Ready()));
}

TEST(IPv6RequesterDial, TheTargetDoesNotDial)
{
	IPv6DialFacts facts = Ready();
	facts.requester = false;
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), kPort, facts));
}

TEST(IPv6RequesterDial, NeedsAGlobalUnscopedAddress)
{
	const char *const refused[] = {
		"fe80::1", "fd00::1", "2001:db8::1", "::ffff:192.0.2.1", "fe80::1%2"
	};
	for (const char *text : refused) {
		ASSERT_FALSE(ShouldDialIPv6Requester(CNetworkAddress::FromString(text), kPort, Ready()));
	}
	// Global, but with an interface scope: only the scope refuses it.
	const CNetworkAddress scoped = CNetworkAddress::IPv6FromOctets(
		{ 0x2a, 0x00, 0x14, 0x50, 0x40, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 }, 2);
	ASSERT_TRUE(scoped.IsGloballyRoutableIPv6());
	ASSERT_FALSE(ShouldDialIPv6Requester(scoped, kPort, Ready()));
	ASSERT_FALSE(ShouldDialIPv6Requester(CNetworkAddress::Absent(), kPort, Ready()));
}

TEST(IPv6RequesterDial, NeedsAUdpPort)
{
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), 0, Ready()));
}

TEST(IPv6RequesterDial, NeedsToKeyOurUdp)
{
	IPv6DialFacts facts = Ready();
	facts.canKey = false;
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), kPort, facts));
}

TEST(IPv6RequesterDial, RefusesAFilteredOrBannedPeer)
{
	IPv6DialFacts facts = Ready();
	facts.peerAllowed = false;
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), kPort, facts));
}

TEST(IPv6RequesterDial, NeedsQuicServed)
{
	IPv6DialFacts facts = Ready();
	facts.quicServed = false;
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), kPort, facts));
}

TEST(IPv6RequesterDial, NeedsRoomForAnotherSocket)
{
	IPv6DialFacts facts = Ready();
	facts.socketRoom = false;
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), kPort, facts));
}

TEST(IPv6RequesterDial, NeedsAHash)
{
	IPv6DialFacts facts = Ready();
	facts.hasHash = false;
	ASSERT_FALSE(ShouldDialIPv6Requester(Global(), kPort, facts));
}

TEST(IPv6RequesterDial, NamesTheFactThatRefused)
{
	IPv6DialFacts facts = Ready();
	ASSERT_TRUE(IPv6DialRefusalOf(Global(), kPort, facts) == IPv6DialRefusal::None);
	ASSERT_TRUE(IPv6DialRefusalOf(Global(), 0, facts) == IPv6DialRefusal::NoPort);
	facts.hasHash = false;
	ASSERT_TRUE(IPv6DialRefusalOf(Global(), kPort, facts) == IPv6DialRefusal::NoHash);
	facts.requester = false;
	ASSERT_TRUE(IPv6DialRefusalOf(Global(), kPort, facts) == IPv6DialRefusal::NotRequester);
}
