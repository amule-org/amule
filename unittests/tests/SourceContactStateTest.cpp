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

#include <muleunit/test.h>

#include "PeerAddressing.h" // Needed for kCallbackRequestThrottleMs
#include "SourceContactState.h"

using namespace muleunit;

DECLARE_SIMPLE(SourceContactState)

// A route of the chain takes no step time: it ends with its connection attempt.
TEST(SourceContactState, ARouteOfTheChainTakesNoStepTime)
{
	SSourceContactState state;
	NoteContactStep(state, EContactRouteReport::NatCallback, 1'000);
	StartSourceRoute(state, ESourceRoute::ServerCallback, false);
	ASSERT_TRUE(state.route == ESourceRoute::ServerCallback);
	ASSERT_TRUE(state.lastStep == EContactRouteReport::ServerCallback);
	ASSERT_EQUALS(std::uint64_t{ 1'000 }, state.stepAt);
}

TEST(SourceContactState, AStepIsAgedFromWhenItWentOut)
{
	SSourceContactState state;
	NoteContactStep(state, EContactRouteReport::ServerHolePunch, 10'000);
	ASSERT_EQUALS(std::uint64_t{ 5'000 }, StepAgeMs(state, 15'000));
	// The clock went back.
	ASSERT_EQUALS(std::uint64_t{ 0 }, StepAgeMs(state, 9'000));
}

// A failure frame ends the Kad step it answers, and only that one.
TEST(SourceContactState, AFailureFrameEndsTheKadStepsWindow)
{
	SSourceContactState state;
	NoteContactStep(state, EContactRouteReport::KadBuddy, 10'000);
	ASSERT_TRUE(LowToLowStepInWindow(state.lastStep, StepAgeMs(state, 11'000)));
	ASSERT_FALSE(RefuseKadStep(state, EContactRouteReport::DirectNatT));
	ASSERT_TRUE(RefuseKadStep(state, EContactRouteReport::KadBuddy));
	ASSERT_FALSE(LowToLowStepInWindow(state.lastStep, StepAgeMs(state, 11'000)));
	// The next step has its own window.
	NoteContactStep(state, EContactRouteReport::DirectNatT, 12'000);
	ASSERT_TRUE(LowToLowStepInWindow(state.lastStep, StepAgeMs(state, 13'000)));
}

TEST(SourceContactState, AFailureFrameEndsNoServerStep)
{
	SSourceContactState state;
	NoteContactStep(state, EContactRouteReport::NatCallback, 10'000);
	ASSERT_FALSE(RefuseKadStep(state, EContactRouteReport::NatCallback));
	ASSERT_EQUALS(std::uint64_t{ 1'000 }, StepAgeMs(state, 11'000));
}

// A refused server callback ends the contact only while the chain waits for it.
TEST(SourceContactState, ARefusedServerCallbackEndsOnlyItsOwnWait)
{
	SSourceContactState state;
	AwaitServerCallback(state);
	StartSourceRoute(state, ESourceRoute::ServerCallback, false);
	ASSERT_TRUE(RefuseServerCallback(state, true));
	ASSERT_FALSE(state.serverCallbackPending);

	AwaitServerCallback(state);
	ASSERT_FALSE(RefuseServerCallback(state, false));
	StartSourceRoute(state, ESourceRoute::KadBuddy, false);
	AwaitServerCallback(state);
	ASSERT_FALSE(RefuseServerCallback(state, true));
}

TEST(SourceContactState, AClosedContactAwaitsNoCallback)
{
	SSourceContactState state;
	AwaitDirectCallback(state, 1'000);
	AwaitServerCallback(state);
	SContactEnded ended = CloseContact(state);
	ASSERT_TRUE(ended.directCallbackAwaited);
	ASSERT_TRUE(ended.serverCallbackPending);
	ended = CloseContact(state);
	ASSERT_FALSE(ended.directCallbackAwaited);
	ASSERT_FALSE(ended.serverCallbackPending);
}

// The hellos start the chain and the round over; the step stays for the source list.
TEST(SourceContactState, AnAnswerStartsTheChainOver)
{
	SSourceContactState state;
	StartSourceRoute(state, ESourceRoute::Dial, false);
	state.refreshedRoutes = SourceRouteBit(ESourceRoute::Dial);
	StartLowToLowRound(state, 5'000);
	state.nextForeignIPv6Try = 6'000;
	ASSERT_FALSE(AnswerContact(state));
	ASSERT_EQUALS(std::uint64_t{ 0 }, state.nextForeignIPv6Try);
	ASSERT_TRUE(state.route == ESourceRoute::None);
	ASSERT_EQUALS(0u, state.refreshedRoutes);
	ASSERT_EQUALS(0u, state.lowToLowRounds);
	ASSERT_TRUE(state.lastStep == EContactRouteReport::Dial);

	state.failedRoutes = SourceRouteBit(ESourceRoute::Dial);
	ASSERT_TRUE(AnswerContact(state));
	// The record clears them (NoteConnectionEstablished()).
	ASSERT_EQUALS(SourceRouteBit(ESourceRoute::Dial), state.failedRoutes);
}

// A fallback starts with its own routes untried: its saved chain start says a route failed.
TEST(SourceContactState, AnAnswerAfterAFallbackCountsAsAfterAFailure)
{
	SSourceContactState state;
	state.chainStart.Save(SSourceRoutes(), 0);
	ASSERT_TRUE(AnswerContact(state));
	ASSERT_FALSE(state.chainStart.Routes().has_value());
}

TEST(SourceContactState, ARoundStartsWithNothingOut)
{
	SSourceContactState state;
	state.holePunchSentThisRound = true;
	state.natCallbackHeldBack = true;
	state.natCallbackAwaitsServerKey = true;
	state.nextForeignIPv6Try = 6'000;
	state.holePunchFallback.OnPunchSent(1'000);
	StartLowToLowRound(state, 7'000);
	ASSERT_EQUALS(std::uint64_t{ 0 }, state.nextForeignIPv6Try);
	ASSERT_FALSE(state.holePunchSentThisRound);
	ASSERT_FALSE(state.natCallbackHeldBack);
	ASSERT_FALSE(state.natCallbackAwaitsServerKey);
	ASSERT_FALSE(state.holePunchFallback.IsDue(1'000 + NatServerHolePunch::kHolePunchFallbackMs));
	ASSERT_EQUALS(1u, state.lowToLowRounds);
	ASSERT_EQUALS(std::uint64_t{ 7'000 }, state.lowToLowRoundStart);
}

TEST(SourceContactState, APlanNotesItsStepAndThePunch)
{
	SSourceContactState state;
	SLowToLowPlan plan;
	plan.Note(EContactRouteReport::ServerHolePunch);
	plan.holePunchSent = true;
	ASSERT_FALSE(ApplyLowToLowPlan(state, plan, 2'000));
	ASSERT_TRUE(state.lastStep == EContactRouteReport::ServerHolePunch);
	ASSERT_EQUALS(std::uint64_t{ 2'000 }, state.stepAt);
	ASSERT_TRUE(state.holePunchSentThisRound);
}

// A fallback that asked for the NAT callback is done; one that asked for nothing is due again a
// fallback time later.
TEST(SourceContactState, APlanTellsThePunchFallbackItRan)
{
	const std::uint64_t due = 1'000 + NatServerHolePunch::kHolePunchFallbackMs;
	SLowToLowPlan fallback;
	fallback.Note(EContactRouteReport::NatCallback);
	fallback.fallbackRan = true;
	fallback.fallbackRequested = true;
	SSourceContactState state;
	state.holePunchFallback.OnPunchSent(1'000);
	ASSERT_TRUE(state.holePunchFallback.IsDue(due));
	ASSERT_TRUE(ApplyLowToLowPlan(state, fallback, due));
	ASSERT_FALSE(state.holePunchFallback.IsDue(due));
	ASSERT_FALSE(state.holePunchFallback.IsDue(due + NatServerHolePunch::kHolePunchFallbackMs));

	SLowToLowPlan nothing;
	nothing.fallbackRan = true;
	SSourceContactState idle;
	idle.holePunchFallback.OnPunchSent(1'000);
	ASSERT_FALSE(ApplyLowToLowPlan(idle, nothing, due));
	ASSERT_FALSE(idle.holePunchFallback.IsDue(due));
	ASSERT_TRUE(idle.holePunchFallback.IsDue(due + NatServerHolePunch::kHolePunchFallbackMs));
}

// A refused 0x60 makes the punch's fallback due at once, while its round waits on it.
TEST(SourceContactState, ARefusedPunchMovesOnAtOnce)
{
	SSourceContactState state;
	state.holePunchFallback.OnPunchSent(1'000);
	NoteContactStep(state, EContactRouteReport::ServerHolePunch, 1'000);
	ASSERT_FALSE(RefusePunch(state, false));
	ASSERT_FALSE(state.holePunchFallback.IsDue(1'500));
	ASSERT_TRUE(RefusePunch(state, true));
	ASSERT_TRUE(state.holePunchFallback.IsDue(1'500));

	NoteContactStep(state, EContactRouteReport::NatCallback, 2'000);
	ASSERT_FALSE(RefusePunch(state, true));
}

// The source has 45 s to answer our direct callback.
TEST(SourceContactState, ADirectCallbackIsAwaited45Seconds)
{
	SSourceContactState state;
	AwaitDirectCallback(state, 1'000);
	ASSERT_FALSE(DirectCallbackExpired(state, 46'000));
	ASSERT_TRUE(DirectCallbackExpired(state, 46'001));
}

// The peer drops a direct callback request that comes too soon after our last one.
TEST(SourceContactState, ADirectCallbackRequestHoldsTheNextOneBack)
{
	SSourceContactState state;
	NoteDirectCallbackRequest(state, 4'000);
	const std::uint64_t throttle = PeerAddressing::kCallbackRequestThrottleMs;
	ASSERT_TRUE(IsDirectCallbackThrottled(state.lastDirectCallbackRequest, 4'000, throttle));
	ASSERT_FALSE(IsDirectCallbackThrottled(state.lastDirectCallbackRequest, 4'000 + throttle, throttle));
}
