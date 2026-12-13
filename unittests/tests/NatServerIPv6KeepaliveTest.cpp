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

#include <muleunit/test.h>

#include "NatServerHolePunch.h"

using namespace muleunit;
using namespace NatServerHolePunch;

namespace
{
// Everything that lets the IPv6 0x9F go: each test breaks one thing.
IPv6KeepaliveFacts Sendable()
{
	IPv6KeepaliveFacts facts;
	facts.keepalive.connected = true;
	facts.keepalive.serverAnnouncesHolePunch = true;
	facts.keepalive.weAreLowId = true;
	facts.keepalive.udpPort = 4672;
	facts.keepalive.canDial = true;
	facts.keepaliveProof = true;
	facts.serverNattIPv6Flags = 0x01;
	facts.serverIPv6 = CNetworkAddress::FromString("2606:4700:4700::1111");
	facts.source = CNetworkAddress::FromString("2a00:1450:4001::2");
	return facts;
}
} // namespace

DECLARE_SIMPLE(NatServerIPv6Keepalive)

TEST(NatServerIPv6Keepalive, SendsWhenEveryConditionHolds)
{
	ASSERT_TRUE(ShouldSendIPv6Keepalive(Sendable()));
}

TEST(NatServerIPv6Keepalive, FollowsTheIPv4KeepaliveDecision)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.keepalive.weAreLowId = false;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
	facts = Sendable();
	facts.keepalive.canDial = false;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NeedsTheProof)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.keepaliveProof = false;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NeedsTheServersKeepaliveBit)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.serverNattIPv6Flags = 0x02;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
	facts.serverNattIPv6Flags = 0;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
	facts.serverNattIPv6Flags = 0x03;
	ASSERT_TRUE(ShouldSendIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NeedsAServerAddressThatCanBeKeyed)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.serverIPv6 = CNetworkAddress::Absent();
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
	facts.serverIPv6 = CNetworkAddress::FromString("fd12::1");
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NeverGoesToAnAddressTheServerIPFilterRefuses)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.serverIPv6Filtered = true;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NeedsTheSourceThePunchesUse)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.source = CNetworkAddress::Absent();
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
	facts.source = CNetworkAddress::FromString("fe80::1");
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NothingGoesOverIPv6UnderRequiredObfuscation)
{
	IPv6KeepaliveFacts facts = Sendable();
	facts.obfuscationRequired = true;
	ASSERT_FALSE(ShouldSendIPv6Keepalive(facts));
}

namespace
{
// A pending IPv6 0x9F whose last IPv4 one went out 5 s ago, with nothing else scheduled.
IPv6KeepaliveTimingFacts DueToSend()
{
	IPv6KeepaliveTimingFacts facts;
	facts.pending = true;
	facts.now = 100'000;
	facts.lastIPv4SentMs = 95'000;
	return facts;
}
} // namespace

TEST(NatServerIPv6Keepalive, PendingOneLeavesOnceTheGapSinceTheIPv4OneHasPassed)
{
	ASSERT_TRUE(ShouldSendPendingIPv6Keepalive(DueToSend()));
	IPv6KeepaliveTimingFacts facts = DueToSend();
	facts.lastIPv4SentMs = facts.now - kIPv6KeepaliveGapMs;
	ASSERT_TRUE(ShouldSendPendingIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NothingPendingSendsNothing)
{
	IPv6KeepaliveTimingFacts facts = DueToSend();
	facts.pending = false;
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, WaitsTheGapAfterTheLastIPv4One)
{
	IPv6KeepaliveTimingFacts facts = DueToSend();
	facts.lastIPv4SentMs = facts.now - kIPv6KeepaliveGapMs + 1;
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
	facts.lastIPv4SentMs = facts.now;
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, NeedsAnIPv4OneSentThisLogin)
{
	IPv6KeepaliveTimingFacts facts = DueToSend();
	facts.lastIPv4SentMs.reset();
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
	facts.lastIPv4SentMs = facts.now + 1;
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, WaitsWhenTheNextIPv4OneIsWithinTheGap)
{
	IPv6KeepaliveTimingFacts facts = DueToSend();
	facts.nextIPv4DueMs = facts.now + kIPv6KeepaliveGapMs - 1;
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
	facts.nextIPv4DueMs = facts.now;
	ASSERT_FALSE(ShouldSendPendingIPv6Keepalive(facts));
	facts.nextIPv4DueMs = facts.now + kIPv6KeepaliveGapMs;
	ASSERT_TRUE(ShouldSendPendingIPv6Keepalive(facts));
}

TEST(NatServerIPv6Keepalive, BurstReportsItsEarliestPendingKeepalive)
{
	KeepaliveBurst burst;
	ASSERT_FALSE(burst.NextDue().has_value());
	burst.Start(1'000);
	ASSERT_EQUALS(1'000u, *burst.NextDue());
	ASSERT_EQUALS(1u, burst.TakeDue(1'000));
	ASSERT_EQUALS(1'500u, *burst.NextDue());
	ASSERT_EQUALS(2u, burst.TakeDue(2'000));
	ASSERT_FALSE(burst.NextDue().has_value());
}
