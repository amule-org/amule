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

// Which transport a NAT-T rendezvous dial tries next: the user's preference orders uTP and QUIC,
// what we know of the peer can swap them, and the other one is always tried after the first fails.

#include <muleunit/test.h>

#include "NatTTransportPolicy.h"

using namespace muleunit;
using namespace NatTTransport;

DECLARE_SIMPLE(NatTTransportPolicy)

namespace
{
SDialFacts BothBuilt(bool preferUtp)
{
	SDialFacts facts;
	facts.preferUtp = preferUtp;
	facts.utpUsable = true;
	facts.quicUsable = true;
	return facts;
}

bool Is(const std::optional<ETransport> &next, ETransport expected)
{
	return next.has_value() && *next == expected;
}
} // namespace

TEST(NatTTransportPolicy, ThePreferenceGoesFirstAndTheOtherFollows)
{
	SDialFacts quicFirst = BothBuilt(false);
	ASSERT_TRUE(Is(NextTransport(quicFirst), ETransport::Quic));
	quicFirst.quicTried = true;
	ASSERT_TRUE(Is(NextTransport(quicFirst), ETransport::Utp));
	quicFirst.utpTried = true;
	ASSERT_FALSE(NextTransport(quicFirst).has_value());

	SDialFacts utpFirst = BothBuilt(true);
	ASSERT_TRUE(Is(NextTransport(utpFirst), ETransport::Utp));
	utpFirst.utpTried = true;
	ASSERT_TRUE(Is(NextTransport(utpFirst), ETransport::Quic));
}

TEST(NatTTransportPolicy, APeerKnownToLackThePreferredOneSwapsTheOrderButSkipsNothing)
{
	// eMuleQt declares QUIC only.
	SDialFacts facts = BothBuilt(true);
	TakeDeclared(facts, 0x40);
	ASSERT_TRUE(Is(NextTransport(facts), ETransport::Quic));
	facts.quicTried = true;
	ASSERT_TRUE(Is(NextTransport(facts), ETransport::Utp));

	// A uTP-only peer skips the CAPS wait when QUIC is preferred.
	SDialFacts utpOnly = BothBuilt(false);
	TakeDeclared(utpOnly, 0x80);
	ASSERT_TRUE(Is(NextTransport(utpOnly), ETransport::Utp));
	utpOnly.utpTried = true;
	ASSERT_TRUE(Is(NextTransport(utpOnly), ETransport::Quic));
}

TEST(NatTTransportPolicy, KnowledgeThatRulesOutBothKeepsThePreference)
{
	SDialFacts facts = BothBuilt(true);
	facts.peerUtp = EKnown::Lacks;
	facts.peerQuic = EKnown::Lacks;
	ASSERT_TRUE(Is(NextTransport(facts), ETransport::Utp));
}

TEST(NatTTransportPolicy, NoDeclaredBitsTellNothing)
{
	SDialFacts facts = BothBuilt(true);
	TakeDeclared(facts, 0x0B);
	ASSERT_TRUE(facts.peerUtp == EKnown::Unknown);
	ASSERT_TRUE(facts.peerQuic == EKnown::Unknown);

	TakeDeclared(facts, 0xC0 | 0x0B);
	ASSERT_TRUE(facts.peerUtp == EKnown::Has);
	ASSERT_TRUE(facts.peerQuic == EKnown::Has);
}

TEST(NatTTransportPolicy, ACapsAnswerOverridesDeclaredBits)
{
	SDialFacts facts = BothBuilt(true);
	TakeDeclared(facts, 0xC0);
	TakeCapsAnswer(facts, true, false);
	ASSERT_TRUE(facts.peerUtp == EKnown::Lacks);
	ASSERT_TRUE(Is(NextTransport(facts), ETransport::Quic));
}

TEST(NatTTransportPolicy, ACapsAnswerWithoutQuicPutsUtpFirst)
{
	SDialFacts facts = BothBuilt(false);
	TakeDeclared(facts, 0xC0);
	TakeCapsAnswer(facts, false, true);
	ASSERT_TRUE(facts.peerQuic == EKnown::Lacks);
	ASSERT_TRUE(Is(NextTransport(facts), ETransport::Utp));
	facts.utpTried = true;
	ASSERT_TRUE(Is(NextTransport(facts), ETransport::Quic));
}

TEST(NatTTransportPolicy, ABuildWithOneTransportDialsOnlyThatOne)
{
	SDialFacts utpOnlyBuild;
	utpOnlyBuild.utpUsable = true;
	ASSERT_TRUE(Is(NextTransport(utpOnlyBuild), ETransport::Utp));
	utpOnlyBuild.utpTried = true;
	ASSERT_FALSE(NextTransport(utpOnlyBuild).has_value());

	// Preferring uTP in a build without it still dials QUIC.
	SDialFacts quicOnlyBuild;
	quicOnlyBuild.preferUtp = true;
	quicOnlyBuild.quicUsable = true;
	ASSERT_TRUE(Is(NextTransport(quicOnlyBuild), ETransport::Quic));
}

// Only our own unanswered uTP dial moves on to QUIC: a stream the peer opened never gets a connect
// event, and must not count as one.
TEST(NatTTransportPolicy, OnlyOurOwnUnansweredUtpDialMovesOn)
{
	ASSERT_TRUE(IsUnansweredUtpDial(true, false, false));
	ASSERT_FALSE(IsUnansweredUtpDial(true, false, true));
	ASSERT_FALSE(IsUnansweredUtpDial(true, true, false));
	ASSERT_FALSE(IsUnansweredUtpDial(false, false, false));
}

TEST(NatTTransportPolicy, AHelloOverTcpEndsEveryDial)
{
	for (const bool preferUtp : { false, true }) {
		ASSERT_FALSE(MayFinishAfterPeerHello(std::nullopt, ETransport::Utp, preferUtp));
		ASSERT_FALSE(MayFinishAfterPeerHello(std::nullopt, ETransport::Quic, preferUtp));
	}
}

TEST(NatTTransportPolicy, AHelloOverUtpLetsEveryDialFinish)
{
	for (const bool preferUtp : { false, true }) {
		ASSERT_TRUE(MayFinishAfterPeerHello(ETransport::Utp, ETransport::Utp, preferUtp));
		ASSERT_TRUE(MayFinishAfterPeerHello(ETransport::Utp, ETransport::Quic, preferUtp));
	}
}

// A second QUIC stream brings nothing, whatever the user prefers.
TEST(NatTTransportPolicy, AHelloOverQuicSparesOnlyTheUtpDialOfAUserWhoPrefersUtp)
{
	ASSERT_TRUE(MayFinishAfterPeerHello(ETransport::Quic, ETransport::Utp, true));
	ASSERT_FALSE(MayFinishAfterPeerHello(ETransport::Quic, ETransport::Utp, false));
	ASSERT_FALSE(MayFinishAfterPeerHello(ETransport::Quic, ETransport::Quic, true));
	ASSERT_FALSE(MayFinishAfterPeerHello(ETransport::Quic, ETransport::Quic, false));
}
