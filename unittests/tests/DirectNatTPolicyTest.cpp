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

} // namespace

TEST(DirectNatTPolicy, ARequestWithoutANatTBitIsStockWhateverWeServe)
{
	for (const uint8_t served : { uint8_t(0), kUtp, kQuic, uint8_t(kUtp | kQuic) }) {
		const SDirectCallbackDecision decision = DecideDirectCallback(kStockOptions, served);
		ASSERT_TRUE(decision.outcome == EDirectCallback::Stock);
		ASSERT_EQUALS(0, decision.sharedTransports);
	}
}

TEST(DirectNatTPolicy, ASharedBitIsServedOverThatTransport)
{
	SDirectCallbackDecision decision = DecideDirectCallback(kStockOptions | kQuic, kUtp | kQuic);
	ASSERT_TRUE(decision.outcome == EDirectCallback::DirectNatT);
	ASSERT_EQUALS(kQuic, decision.sharedTransports);

	decision = DecideDirectCallback(kUtp | kQuic, kUtp | kQuic);
	ASSERT_TRUE(decision.outcome == EDirectCallback::DirectNatT);
	ASSERT_EQUALS(kUtp | kQuic, decision.sharedTransports);

	decision = DecideDirectCallback(kUtp, kUtp);
	ASSERT_TRUE(decision.outcome == EDirectCallback::DirectNatT);
	ASSERT_EQUALS(kUtp, decision.sharedTransports);
}

TEST(DirectNatTPolicy, ADeclaredBitWeDoNotServeFallsBackToStock)
{
	SDirectCallbackDecision decision = DecideDirectCallback(kUtp, kQuic);
	ASSERT_TRUE(decision.outcome == EDirectCallback::NoSharedTransport);
	ASSERT_EQUALS(0, decision.sharedTransports);

	// A build without uTP serves nothing: a NAT-T requester gets the stock answer, as before.
	decision = DecideDirectCallback(kUtp | kQuic, 0);
	ASSERT_TRUE(decision.outcome == EDirectCallback::NoSharedTransport);
}

TEST(DirectNatTPolicy, OnlyNatTBitsCountAsTransports)
{
	// 0x3F carries no transport: the connect options of a stock client are not a NAT-T declaration.
	ASSERT_TRUE(DecideDirectCallback(0x3F, kUtp | kQuic).outcome == EDirectCallback::Stock);
}

TEST(DirectNatTPolicy, TheCountersFollowTheDecision)
{
	SServedStats stats;
	NoteDecision(stats, DecideDirectCallback(kStockOptions, kUtp));
	ASSERT_EQUALS(0, stats.received);

	NoteDecision(stats, DecideDirectCallback(kQuic, kUtp));
	ASSERT_EQUALS(1, stats.received);
	ASSERT_EQUALS(1, stats.noSharedTransport);

	NoteDecision(stats, DecideDirectCallback(kUtp, kUtp));
	ASSERT_EQUALS(2, stats.received);
	ASSERT_EQUALS(1, stats.noSharedTransport);
	ASSERT_EQUALS(0, stats.accepted);
	ASSERT_EQUALS(0, stats.connected);
}

// A firewalled requester keeps a type 6 record only when the source declares a NAT-T transport we
// serve: the stock direct callback would make it dial our TCP, which nothing reaches.
TEST(DirectNatTPolicy, AFirewalledRequesterKeepsAType6SourceOnlyWithASharedTransport)
{
	const uint8_t callback = 0x08;
	ASSERT_TRUE(KeepsType6WhileFirewalled(callback | kQuic, kUtp | kQuic));
	ASSERT_TRUE(KeepsType6WhileFirewalled(0x03 | callback | kUtp, kUtp));
	ASSERT_FALSE(KeepsType6WhileFirewalled(callback | kUtp, kQuic));
	ASSERT_FALSE(KeepsType6WhileFirewalled(callback, kUtp | kQuic));
	ASSERT_FALSE(KeepsType6WhileFirewalled(callback | kQuic, 0));
	// No direct callback flag: not a usable type 6 record at all.
	ASSERT_FALSE(KeepsType6WhileFirewalled(kUtp | kQuic, kUtp | kQuic));
}

// Our OP_DIRECTCALLBACKREQ declares only the transports we share with the source, next to our
// crypt bits: the source arms exactly what it reads there.
TEST(DirectNatTPolicy, OurDirectRequestDeclaresTheSharedTransports)
{
	ASSERT_EQUALS(0x40, SharedDirectTransports(0x08 | kQuic, kUtp | kQuic));
	ASSERT_EQUALS(0xC0, SharedDirectTransports(kUtp | kQuic | 0x0B, kUtp | kQuic));
	ASSERT_EQUALS(0x00, SharedDirectTransports(kUtp, kQuic));
	ASSERT_EQUALS(0x0B | 0x40, DirectRequestOptions(0x0B, 0x40));
	// Only the transport bits are taken from the shared set.
	ASSERT_EQUALS(0x03 | 0x80, DirectRequestOptions(0x03, 0x80 | 0x0C));
}
