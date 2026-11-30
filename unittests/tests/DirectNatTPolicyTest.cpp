//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

// The served side of the direct NAT-T path to a Kad type 6 source: what an OP_DIRECTCALLBACKREQ
// (0x95) asks of us, and when we answer a CAPS from a peer no rendezvous announced.

#include <muleunit/test.h>

#include "DirectNatTPolicy.h"

using namespace muleunit;
using namespace DirectNatT;

DECLARE_SIMPLE(DirectNatTPolicy)

namespace
{
constexpr uint8_t kUtp = 0x80;
constexpr uint8_t kQuic = 0x40;
// Crypt-layer and direct-callback bits stock eMule sets; none of them is a NAT-T transport.
constexpr uint8_t kStockOptions = 0x03 | 0x08;

SKadPublishFacts VerifiedOpenUdp()
{
	SKadPublishFacts facts;
	facts.firewalled = true;
	facts.directCallback = true;
	return facts;
}
} // namespace

TEST(DirectNatTPolicy, ARequestWithoutANatTBitIsStockWhateverWeServe)
{
	for (const uint8_t served : { uint8_t(0), kUtp, kQuic, uint8_t(kUtp | kQuic) }) {
		const SDirectCallbackDecision decision = DecideDirectCallback(kStockOptions, served, true);
		ASSERT_TRUE(decision.outcome == EDirectCallback::Stock);
		ASSERT_EQUALS(0, decision.sharedTransports);
	}
}

TEST(DirectNatTPolicy, ASharedBitIsServedOverThatTransport)
{
	SDirectCallbackDecision decision = DecideDirectCallback(kStockOptions | kQuic, kUtp | kQuic, true);
	ASSERT_TRUE(decision.outcome == EDirectCallback::DirectNatT);
	ASSERT_EQUALS(kQuic, decision.sharedTransports);

	decision = DecideDirectCallback(kUtp | kQuic, kUtp | kQuic, true);
	ASSERT_TRUE(decision.outcome == EDirectCallback::DirectNatT);
	ASSERT_EQUALS(kUtp | kQuic, decision.sharedTransports);

	decision = DecideDirectCallback(kUtp, kUtp, true);
	ASSERT_TRUE(decision.outcome == EDirectCallback::DirectNatT);
	ASSERT_EQUALS(kUtp, decision.sharedTransports);
}

TEST(DirectNatTPolicy, ADeclaredBitWeDoNotServeFallsBackToStock)
{
	SDirectCallbackDecision decision = DecideDirectCallback(kUtp, kQuic, true);
	ASSERT_TRUE(decision.outcome == EDirectCallback::NoSharedTransport);
	ASSERT_EQUALS(0, decision.sharedTransports);

	// A build without uTP serves nothing: a NAT-T requester gets the stock answer, as before.
	decision = DecideDirectCallback(kUtp | kQuic, 0, true);
	ASSERT_TRUE(decision.outcome == EDirectCallback::NoSharedTransport);
}

TEST(DirectNatTPolicy, WhileWeAreNotFirewalledEveryRequestIsStock)
{
	const SDirectCallbackDecision decision = DecideDirectCallback(kUtp | kQuic, kUtp | kQuic, false);
	ASSERT_TRUE(decision.outcome == EDirectCallback::Stock);
	ASSERT_EQUALS(0, decision.sharedTransports);
}

TEST(DirectNatTPolicy, OnlyNatTBitsCountAsTransports)
{
	// 0x3F carries no transport: the connect options of a stock client are not a NAT-T declaration.
	ASSERT_TRUE(DecideDirectCallback(0x3F, kUtp | kQuic, true).outcome == EDirectCallback::Stock);
}

TEST(DirectNatTPolicy, TheCountersFollowTheDecision)
{
	SServedStats stats;
	NoteDecision(stats, DecideDirectCallback(kStockOptions, kUtp, true));
	ASSERT_EQUALS(0, stats.received);

	NoteDecision(stats, DecideDirectCallback(kQuic, kUtp, true));
	ASSERT_EQUALS(1, stats.received);
	ASSERT_EQUALS(1, stats.noSharedTransport);

	NoteDecision(stats, DecideDirectCallback(kUtp, kUtp, true));
	ASSERT_EQUALS(2, stats.received);
	ASSERT_EQUALS(1, stats.noSharedTransport);
	ASSERT_EQUALS(0, stats.accepted);
	ASSERT_EQUALS(0, stats.connected);
}

TEST(DirectNatTPolicy, AnUnannouncedCapsIsAnsweredOnlyWhereWeWouldPublishType6)
{
	ASSERT_TRUE(AnswersCapsFromUnannouncedPeer(VerifiedOpenUdp()));

	// UDP not verified open: no type 6 record, so no reason to reveal our hash.
	SKadPublishFacts unverified = VerifiedOpenUdp();
	unverified.directCallback = false;
	ASSERT_FALSE(AnswersCapsFromUnannouncedPeer(unverified));

	// Not firewalled: peers dial us.
	SKadPublishFacts highId = VerifiedOpenUdp();
	highId.firewalled = false;
	ASSERT_FALSE(AnswersCapsFromUnannouncedPeer(highId));

	// A buddy and an IPv6 route publish other record types; type 6 wins whenever it applies.
	SKadPublishFacts withBuddy = VerifiedOpenUdp();
	withBuddy.hasBuddy = true;
	withBuddy.advertisesIPv6 = true;
	ASSERT_TRUE(AnswersCapsFromUnannouncedPeer(withBuddy));

	SKadPublishFacts buddyOnly;
	buddyOnly.firewalled = true;
	buddyOnly.hasBuddy = true;
	ASSERT_FALSE(AnswersCapsFromUnannouncedPeer(buddyOnly));
}
