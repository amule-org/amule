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
#include "NatCallback.h" // Needed for kForeignRequestTimeoutMs, kForeignTargetCooldownMs

#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>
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

// A round with no punch allowed asks for the NAT callback as its first server step: no punch failed.
TEST(LowToLowContactPlan, ARoundWithoutAPunchRunsNoPunchFallback)
{
	SFakeSends sends;
	sends.sent = { ELowToLowTry::NatCallback };
	const SLowToLowPlan plan = PlanLowToLowRound(SLowToLowFacts(), std::ref(sends));
	ASSERT_TRUE(plan.step == EContactRouteReport::NatCallback);
	ASSERT_FALSE(plan.fallbackRan);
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

namespace
{
SLowToLowFacts AwaitingTheCrossServerAnswer()
{
	SLowToLowFacts facts;
	facts.lastStep = EContactRouteReport::ForeignNatCallback;
	facts.lastStepAgeMs = NatCallback::kForeignIPv6DelayMs;
	facts.foreignIPv6Due = true;
	return facts;
}
} // namespace

// The IPv4 request brought no stream: the same step goes on over IPv6, before any Kad rendezvous.
TEST(LowToLowContactPlan, AnUnansweredCrossServerRequestGoesOverIPv6Too)
{
	SFakeSends sends;
	sends.sent = { ELowToLowTry::ForeignNatCallbackIPv6, ELowToLowTry::KadBuddyRendezvous };
	const SLowToLowPlan plan = PlanLowToLowRetry(AwaitingTheCrossServerAnswer(), std::ref(sends));
	ASSERT_EQUALS(1u, plan.steps);
	ASSERT_TRUE(plan.step == EContactRouteReport::ForeignNatCallback);
	ASSERT_EQUALS(1u, sends.tried.size());
}

// While the server's key is missing it does not go, and the Kad rendezvous still waits its turn.
TEST(LowToLowContactPlan, AHeldBackRequestOverIPv6LeavesTheStepAsItWas)
{
	SFakeSends sends;
	sends.sent = { ELowToLowTry::KadBuddyRendezvous };
	const SLowToLowPlan plan = PlanLowToLowRetry(AwaitingTheCrossServerAnswer(), std::ref(sends));
	ASSERT_EQUALS(0u, plan.steps);
	ASSERT_EQUALS(1u, sends.tried.size());
	ASSERT_TRUE(sends.tried[0] == ELowToLowTry::ForeignNatCallbackIPv6);
}

// Not before it is due, not once the step's window is over, and not for another step.
TEST(LowToLowContactPlan, TheRequestOverIPv6GoesOnlyInItsStep)
{
	SLowToLowFacts early = AwaitingTheCrossServerAnswer();
	early.foreignIPv6Due = false;
	SLowToLowFacts late = AwaitingTheCrossServerAnswer();
	late.lastStepAgeMs = kNatStepAnswerWindowMs;
	SLowToLowFacts other = AwaitingTheCrossServerAnswer();
	other.lastStep = EContactRouteReport::NatCallback;
	for (const SLowToLowFacts &facts : { early, late, other }) {
		SFakeSends sends;
		sends.sent = { ELowToLowTry::ForeignNatCallbackIPv6 };
		ASSERT_EQUALS(0u, PlanLowToLowRetry(facts, std::ref(sends)).steps);
	}
	SFakeSends sends;
	sends.sent = { ELowToLowTry::ForeignNatCallbackIPv6 };
	ASSERT_EQUALS(0u, PlanLowToLowRound(AwaitingTheCrossServerAnswer(), std::ref(sends)).steps);
}

// Every state of a LowID-to-LowID wait, and every answer its sends can get, against the rules of
// the step chain.
namespace
{
// What TrySendNatCallbackRequest() gets from the server's pacer and its UDP key.
enum class ENatCallbackOutcome
{
	Sent,
	Paced,
	AwaitsKey,
	NotSent,
};

// Which Kad step the source takes: a buddy (types 3 and 5), or none, the direct request (type 6).
// TrySendDirectNatTRequest() needs no buddy address and TrySendKadBuddyRendezvous() one, so a
// source takes one of them at most.
enum class EKadSource
{
	None,
	Buddy,
	Type6,
};

// What each send would do now, beside the guards the send functions keep themselves.
struct SOutcomes
{
	bool foreign = false;
	//! The same over IPv6: the server's key is there and the request limits let it out.
	bool foreignIPv6 = false;
	//! The hole punch's request limits let it out (it also needs ShouldRequestLowIdHolePunch()).
	bool punchAdmitted = false;
	ENatCallbackOutcome natCallback = ENatCallbackOutcome::NotSent;
	//! RetryNatCallbackAwaitingServerKey(): the key is still missing.
	bool keyStillMissing = false;
	//! NatCallbackRequestSlotReady() for a held-back request.
	bool slotReady = false;
	//! PendingCallbackRequest::ResendDue() and the other checks of ResendNatCallbackRequest().
	bool resendDue = false;
	EKadSource kad = EKadSource::None;
};

struct SCall
{
	SLowToLowPlan plan;
	bool natCallbackSent = false;
	bool natCallbackResent = false;
	bool foreignIPv6Sent = false;
};

// The sends as the production calls behave, with the guards they keep themselves.
SCall Run(bool round, const SLowToLowFacts &facts, const SOutcomes &outcomes)
{
	SCall call;
	bool heldBack = facts.natCallbackHeldBack;
	bool awaitsKey = facts.natCallbackAwaitsServerKey;
	const auto natCallbackTry = [&]() {
		heldBack = outcomes.natCallback == ENatCallbackOutcome::Paced;
		awaitsKey = outcomes.natCallback == ENatCallbackOutcome::AwaitsKey;
		const bool sent = outcomes.natCallback == ENatCallbackOutcome::Sent;
		call.natCallbackSent = call.natCallbackSent || sent;
		return sent;
	};
	// ForeignCallbackRequests::TryStart(): a request is pending kForeignRequestTimeoutMs, then its
	// target cools down kForeignTargetCooldownMs (Expire()).
	const bool foreignHeld = facts.lastStep == EContactRouteReport::ForeignNatCallback &&
				 facts.lastStepAgeMs < NatCallback::kForeignRequestTimeoutMs +
							       NatCallback::kForeignTargetCooldownMs;
	// NatRendezvous: StartKadRendezvous() refuses a second attempt while one is in flight.
	const bool kadInFlight =
		IsKadRequesterStep(facts.lastStep) && facts.lastStepAgeMs < kKadRendezvousAttemptMs;
	const auto tryStep = [&](ELowToLowTry step) {
		SLowToLowTryResult result;
		switch (step) {
		case ELowToLowTry::ForeignNatCallback:
			result.sent = outcomes.foreign && !foreignHeld;
			break;
		case ELowToLowTry::ForeignNatCallbackIPv6:
			result.sent = call.foreignIPv6Sent = outcomes.foreignIPv6;
			break;
		case ELowToLowTry::ServerHolePunch:
			result.sent = facts.holePunchAllowed && outcomes.punchAdmitted;
			break;
		case ELowToLowTry::NatCallback:
			result.sent = natCallbackTry();
			break;
		case ELowToLowTry::NatCallbackHeldBack:
			result.sent = outcomes.slotReady && natCallbackTry();
			break;
		case ELowToLowTry::NatCallbackAfterKey:
			result.sent = !outcomes.keyStillMissing && natCallbackTry();
			break;
		case ELowToLowTry::NatCallbackResend:
			// A request that just went out is not due for a copy.
			result.sent = outcomes.resendDue && !call.natCallbackSent;
			call.natCallbackResent = call.natCallbackResent || result.sent;
			break;
		case ELowToLowTry::KadBuddyRendezvous:
			result.sent = outcomes.kad == EKadSource::Buddy && !kadInFlight;
			break;
		case ELowToLowTry::DirectNatT:
			result.sent = outcomes.kad == EKadSource::Type6 && !kadInFlight;
			break;
		}
		result.natCallbackHeldBack = heldBack;
		result.natCallbackAwaitsServerKey = awaitsKey;
		return result;
	};
	call.plan = round ? PlanLowToLowRound(facts, tryStep) : PlanLowToLowRetry(facts, tryStep);
	return call;
}

using BrokenRules = std::map<std::string, std::pair<int, wxString>>;

bool IsKadStep(EContactRouteReport step)
{
	return step == EContactRouteReport::KadBuddy || step == EContactRouteReport::DirectNatT;
}

// A server path that can still answer the source, as the rules state it apart from
// MayRetryKadRendezvous(): a punch owed this round, our IPv6 callback awaited, or a server NAT-T
// step in its answer window that the server did not refuse.
bool ServerPathCanAnswer(const SLowToLowFacts &facts)
{
	if (facts.holePunchAllowed && !facts.holePunchSentThisRound) {
		return true;
	}
	if (facts.lastStep == EContactRouteReport::ServerCallback) {
		return facts.serverCallbackPending;
	}
	return IsServerNatStep(facts.lastStep) && facts.lastStepAgeMs < kNatStepAnswerWindowMs &&
	       !(facts.lastStep == EContactRouteReport::ServerHolePunch && facts.punchRefused);
}

void CheckChainRules(bool round,
	const SLowToLowFacts &facts,
	const SOutcomes &outcomes,
	const std::function<wxString()> &describe,
	BrokenRules &broken)
{
	const auto rule = [&](bool kept, const char *name) {
		if (!kept && broken[name].first++ == 0) {
			broken[name].second = describe();
		}
	};
	const SCall call = Run(round, facts, outcomes);
	const SLowToLowPlan &plan = call.plan;
	rule(plan.steps <= 1, "at most one new step per call");
	rule(!call.natCallbackResent || facts.lastStep == EContactRouteReport::NatCallback,
		"copies of the NAT callback request only while it is the step");
	rule(!call.foreignIPv6Sent || (facts.lastStep == EContactRouteReport::ForeignNatCallback &&
					      LowToLowStepInWindow(facts.lastStep, facts.lastStepAgeMs)),
		"the cross-server request over IPv6 only while the IPv4 one is awaited");
	// Nothing in flight on the Kad side: the punch was the last step.
	if (!round && facts.lastStep == EContactRouteReport::ServerHolePunch && facts.punchRefused &&
		outcomes.kad != EKadSource::None) {
		rule(plan.steps != 0, "a refused punch lets the Kad step go at once");
	}
	if (plan.steps == 0) {
		return;
	}
	const EContactRouteReport step = plan.step;
	rule(!(IsKadStep(step) && ServerPathCanAnswer(facts)),
		"no Kad step while a server path can still answer");
	rule(!(IsServerNatStep(step) && IsKadStep(facts.lastStep) &&
		     LowToLowStepInWindow(facts.lastStep, facts.lastStepAgeMs)),
		"no server step while a Kad rendezvous is awaited");
	rule(step != EContactRouteReport::KadBuddy || outcomes.kad == EKadSource::Buddy,
		"the buddy rendezvous only for a source with a buddy");
	rule(step != EContactRouteReport::DirectNatT || outcomes.kad == EKadSource::Type6,
		"the direct NAT-T request only for a type 6 source");
	rule(step == EContactRouteReport::NatCallback || call.foreignIPv6Sent || step != facts.lastStep ||
			!LowToLowStepInWindow(facts.lastStep, facts.lastStepAgeMs),
		"no step again inside its answer window, but the NAT callback and the request over IPv6");
	if (!round && facts.fallbackDue && outcomes.natCallback != ENatCallbackOutcome::NotSent) {
		rule(!IsKadStep(step), "a refused or unanswered punch moves to the NAT callback");
	}
}

// The states a wait can be in. A punch is the last step only in the round that sent it: a round
// starts with no step, and the punch is noted when it goes out. A request is held back by the pacer
// or waits for the key, not both (TrySendNatCallbackRequest()).
bool Reachable(const SLowToLowFacts &facts)
{
	if (facts.lastStep == EContactRouteReport::ServerHolePunch && !facts.holePunchSentThisRound) {
		return false;
	}
	return !(facts.natCallbackHeldBack && facts.natCallbackAwaitsServerKey);
}

const EContactRouteReport kLastSteps[] = { EContactRouteReport::None,
	EContactRouteReport::ServerCallback,
	EContactRouteReport::ForeignNatCallback,
	EContactRouteReport::ServerHolePunch,
	EContactRouteReport::NatCallback,
	EContactRouteReport::KadBuddy,
	EContactRouteReport::DirectNatT };
// In the Kad attempt, past it but in a server step's window, and past both.
const std::uint64_t kAges[] = { 0, 30'000, 50'000, kNatStepAnswerWindowMs };
const ENatCallbackOutcome kNatOutcomes[] = { ENatCallbackOutcome::Sent,
	ENatCallbackOutcome::Paced,
	ENatCallbackOutcome::AwaitsKey,
	ENatCallbackOutcome::NotSent };
const EKadSource kKadSources[] = { EKadSource::None, EKadSource::Buddy, EKadSource::Type6 };

template <typename Visit> void ForEachOutcome(Visit visit)
{
	for (int bits = 0; bits < 64; ++bits) {
		for (ENatCallbackOutcome natCallback : kNatOutcomes) {
			for (EKadSource kad : kKadSources) {
				SOutcomes outcomes;
				outcomes.foreign = (bits & 1) != 0;
				outcomes.punchAdmitted = (bits & 2) != 0;
				outcomes.keyStillMissing = (bits & 4) != 0;
				outcomes.slotReady = (bits & 8) != 0;
				outcomes.resendDue = (bits & 16) != 0;
				outcomes.foreignIPv6 = (bits & 32) != 0;
				outcomes.natCallback = natCallback;
				outcomes.kad = kad;
				visit(outcomes, bits);
			}
		}
	}
}

wxString Report(const BrokenRules &broken)
{
	wxString report;
	for (const auto &entry : broken) {
		report += wxString::Format(
			"\n  %s: %d cases, first: %s", entry.first, entry.second.first, entry.second.second);
	}
	return report;
}
} // namespace

// Every state of the wait, and every answer its sends can get, through the retry.
TEST(LowToLowContactPlan, EveryRetryKeepsTheChainRules)
{
	BrokenRules broken;
	long cases = 0;
	for (int bits = 0; bits < (1 << 10); ++bits) {
		for (EContactRouteReport last : kLastSteps) {
			for (std::uint64_t age : kAges) {
				SLowToLowFacts facts;
				facts.holePunchAllowed = (bits & 1) != 0;
				facts.holePunchSentThisRound = (bits & 2) != 0;
				facts.foreignRetryDue = (bits & 4) != 0;
				facts.natCallbackHeldBack = (bits & 8) != 0;
				facts.natCallbackAwaitsServerKey = (bits & 16) != 0;
				facts.serverKeyCheckDue = (bits & 32) != 0;
				facts.fallbackDue = (bits & 64) != 0;
				facts.punchRefused = (bits & 128) != 0;
				facts.serverCallbackPending = (bits & 256) != 0;
				facts.foreignIPv6Due = (bits & 512) != 0;
				facts.lastStep = last;
				facts.lastStepAgeMs = age;
				if (!Reachable(facts)) {
					continue;
				}
				ForEachOutcome([&](const SOutcomes &outcomes, int outcomeBits) {
					++cases;
					const auto describe = [&] {
						return wxString::Format(
							"facts %d, last step %d, age %llu ms, outcomes %d, "
							"NAT callback %d, Kad source %d",
							bits,
							static_cast<int>(last),
							static_cast<unsigned long long>(age),
							outcomeBits,
							static_cast<int>(outcomes.natCallback),
							static_cast<int>(outcomes.kad));
					};
					CheckChainRules(false, facts, outcomes, describe, broken);
				});
			}
		}
	}
	// To stderr: muleunit's wxPuts() makes stdout wide-oriented, and glibc then drops printf().
	std::fprintf(stderr, "%ld retry states checked\n", cases);
	ASSERT_TRUE(cases > 1'000'000);
	ASSERT_TRUE_M(broken.empty(), "Broken chain rules in the retry:" + Report(broken));
}

// The round's first step, from no step, as StartLowToLowContact() gives it. Also from a failed IPv6
// callback's ServerCallback, the last step the source then holds, which the round is not given.
TEST(LowToLowContactPlan, EveryRoundStartKeepsTheChainRules)
{
	BrokenRules broken;
	for (EContactRouteReport last : { EContactRouteReport::None, EContactRouteReport::ServerCallback }) {
		for (bool punchAllowed : { false, true }) {
			SLowToLowFacts facts;
			facts.lastStep = last;
			facts.holePunchAllowed = punchAllowed;
			ForEachOutcome([&](const SOutcomes &outcomes, int outcomeBits) {
				const auto describe = [&] {
					return wxString::Format(
						"last step %d, punch allowed %d, outcomes %d, NAT "
						"callback %d, Kad source %d",
						static_cast<int>(last),
						punchAllowed,
						outcomeBits,
						static_cast<int>(outcomes.natCallback),
						static_cast<int>(outcomes.kad));
				};
				CheckChainRules(true, facts, outcomes, describe, broken);
			});
		}
	}
	ASSERT_TRUE_M(broken.empty(), "Broken chain rules in the round:" + Report(broken));
}
