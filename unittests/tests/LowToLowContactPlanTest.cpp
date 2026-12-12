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

#include "LowToLowContactPlan.h"

#include <functional>
#include <set>
#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(LowToLowContactPlan)

namespace
{
// Sends that go out, and the NAT callback request's state after a try of it.
struct SFakeSends
{
	std::set<ELowToLowTry> sent;
	bool natCallbackHeldBack = false;
	bool natCallbackAwaitsServerKey = false;
	std::vector<ELowToLowTry> tried;

	SLowToLowTryResult operator()(ELowToLowTry step)
	{
		tried.push_back(step);
		SLowToLowTryResult result;
		result.sent = sent.count(step) != 0;
		result.natCallbackHeldBack = natCallbackHeldBack;
		result.natCallbackAwaitsServerKey = natCallbackAwaitsServerKey;
		return result;
	}
};

// A request that waited for the server's UDP key, now due to be checked.
SLowToLowFacts AwaitingTheServerKey()
{
	SLowToLowFacts facts;
	facts.natCallbackAwaitsServerKey = true;
	facts.serverKeyCheckDue = true;
	return facts;
}
} // namespace

// The request goes out once the key arrives, and nothing else this tick: before, this round's
// punch went out too, so two server paths worked on the source at once.
TEST(LowToLowContactPlan, ARequestSentOnceTheServerKeyArrivesEndsTheTick)
{
	SLowToLowFacts facts = AwaitingTheServerKey();
	facts.holePunchAllowed = true;
	SFakeSends sends;
	sends.sent = { ELowToLowTry::NatCallbackAfterKey, ELowToLowTry::ServerHolePunch };
	const SLowToLowPlan plan = PlanLowToLowRetry(facts, std::ref(sends));
	ASSERT_EQUALS(1u, plan.steps);
	ASSERT_TRUE(plan.step == EContactRouteReport::NatCallback);
	ASSERT_FALSE(plan.holePunchSent);
	ASSERT_EQUALS(1u, sends.tried.size());
	ASSERT_TRUE(sends.tried[0] == ELowToLowTry::NatCallbackAfterKey);
}

// Before, a punch's fallback due on the same tick sent a second request for the source.
TEST(LowToLowContactPlan, ARequestSentOnceTheServerKeyArrivesIsTheOnlyOne)
{
	SLowToLowFacts facts = AwaitingTheServerKey();
	facts.holePunchSentThisRound = true;
	facts.fallbackDue = true;
	SFakeSends sends;
	sends.sent = { ELowToLowTry::NatCallbackAfterKey, ELowToLowTry::NatCallback };
	const SLowToLowPlan plan = PlanLowToLowRetry(facts, std::ref(sends));
	ASSERT_EQUALS(1u, plan.steps);
	ASSERT_FALSE(plan.fallbackRan);
	ASSERT_EQUALS(1u, sends.tried.size());
}

// While the key is still missing, the tick goes on to the other steps.
TEST(LowToLowContactPlan, AStillMissingServerKeyLetsTheTickGoOn)
{
	SLowToLowFacts facts = AwaitingTheServerKey();
	facts.holePunchAllowed = true;
	SFakeSends sends;
	sends.natCallbackAwaitsServerKey = true;
	sends.sent = { ELowToLowTry::ServerHolePunch };
	const SLowToLowPlan plan = PlanLowToLowRetry(facts, std::ref(sends));
	ASSERT_EQUALS(1u, plan.steps);
	ASSERT_TRUE(plan.step == EContactRouteReport::ServerHolePunch);
	ASSERT_TRUE(plan.holePunchSent);
}

// A round asks the source's own server first, then ours to punch, then ours for the NAT callback,
// then the Kad steps.
TEST(LowToLowContactPlan, ARoundTriesItsFirstStepInOrder)
{
	SLowToLowFacts facts;
	SFakeSends sends;
	sends.sent = { ELowToLowTry::DirectNatT };
	SLowToLowPlan plan = PlanLowToLowRound(facts, std::ref(sends));
	ASSERT_TRUE(plan.step == EContactRouteReport::DirectNatT);
	const std::vector<ELowToLowTry> order{ ELowToLowTry::ForeignNatCallback,
		ELowToLowTry::NatCallback,
		ELowToLowTry::KadBuddyRendezvous,
		ELowToLowTry::DirectNatT };
	ASSERT_TRUE(sends.tried == order);

	// A request the pacer held back is the round's step: the retry sends it.
	sends = SFakeSends();
	sends.natCallbackHeldBack = true;
	plan = PlanLowToLowRound(facts, std::ref(sends));
	ASSERT_TRUE(plan.step == EContactRouteReport::NatCallback);
	ASSERT_EQUALS(2u, sends.tried.size());
}

// With the punch allowed, a punch the request limits hold back ends the round's first step.
TEST(LowToLowContactPlan, AHeldBackPunchIsTheRoundsOnlyTry)
{
	SLowToLowFacts facts;
	facts.holePunchAllowed = true;
	SFakeSends sends;
	sends.sent = { ELowToLowTry::NatCallback, ELowToLowTry::KadBuddyRendezvous };
	const SLowToLowPlan plan = PlanLowToLowRound(facts, std::ref(sends));
	ASSERT_EQUALS(0u, plan.steps);
	const std::vector<ELowToLowTry> order{ ELowToLowTry::ForeignNatCallback,
		ELowToLowTry::ServerHolePunch };
	ASSERT_TRUE(sends.tried == order);
}

// A refused or unanswered punch moves to the NAT callback, also when that waits for the key.
TEST(LowToLowContactPlan, AFailedPunchMovesToTheNatCallback)
{
	SLowToLowFacts facts;
	facts.holePunchAllowed = true;
	facts.holePunchSentThisRound = true;
	facts.fallbackDue = true;
	facts.lastStep = EContactRouteReport::ServerHolePunch;
	SFakeSends sends;
	sends.natCallbackAwaitsServerKey = true;
	const SLowToLowPlan plan = PlanLowToLowRetry(facts, std::ref(sends));
	ASSERT_TRUE(plan.fallbackRan);
	ASSERT_TRUE(plan.fallbackRequested);
	ASSERT_TRUE(plan.step == EContactRouteReport::NatCallback);
}

// A request that waits for the server's UDP key is the round's step too. Before, the round went on
// to the Kad rendezvous, and the request went out beside it once the key arrived.
TEST(LowToLowContactPlan, ARequestWaitingForTheKeyIsTheRoundsStep)
{
	SFakeSends sends;
	sends.natCallbackAwaitsServerKey = true;
	sends.sent = { ELowToLowTry::KadBuddyRendezvous };
	const SLowToLowPlan plan = PlanLowToLowRound(SLowToLowFacts(), std::ref(sends));
	ASSERT_TRUE(plan.step == EContactRouteReport::NatCallback);
	const std::vector<ELowToLowTry> order{ ELowToLowTry::ForeignNatCallback, ELowToLowTry::NatCallback };
	ASSERT_TRUE(sends.tried == order);
}

// While a Kad rendezvous is awaited, no server step goes out: not the request once the key arrives,
// nor the source's own server again.
TEST(LowToLowContactPlan, NoServerStepWhileAKadRendezvousIsAwaited)
{
	SLowToLowFacts facts = AwaitingTheServerKey();
	facts.foreignRetryDue = true;
	facts.lastStep = EContactRouteReport::KadBuddy;
	facts.lastStepAgeMs = kKadRendezvousAttemptMs - 1;
	SFakeSends sends;
	sends.sent = { ELowToLowTry::ForeignNatCallback, ELowToLowTry::NatCallbackAfterKey };
	ASSERT_EQUALS(0u, PlanLowToLowRetry(facts, std::ref(sends)).steps);
	ASSERT_TRUE(sends.tried.empty());
	// Once it is over, they go out again.
	facts.lastStepAgeMs = kKadRendezvousAttemptMs;
	ASSERT_EQUALS(1u, PlanLowToLowRetry(facts, std::ref(sends)).steps);
}
