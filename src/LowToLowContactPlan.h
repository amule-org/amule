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

#ifndef LOW_TO_LOW_CONTACT_PLAN_H
#define LOW_TO_LOW_CONTACT_PLAN_H

#include "SourceRoutePolicy.h"

#include <cstdint>

//! A NAT-T step of a LowID-to-LowID contact, as the call that tries to send it.
enum class ELowToLowTry : std::uint8_t
{
	ForeignNatCallback,
	//! The same request over IPv6, when the IPv4 one brought no stream.
	ForeignNatCallbackIPv6,
	ServerHolePunch,
	NatCallback,
	//! The NAT callback request the server's pacer held back, once a slot is free.
	NatCallbackHeldBack,
	//! The NAT callback request that waited for the server's UDP key, once the key is there.
	NatCallbackAfterKey,
	NatCallbackResend,
	KadBuddyRendezvous,
	DirectNatT,
};

//! What a try did, and the NAT callback request's state after it, which a later step reads.
struct SLowToLowTryResult
{
	bool sent = false;
	bool natCallbackHeldBack = false;
	bool natCallbackAwaitsServerKey = false;
};

struct SLowToLowFacts
{
	//! NatServerHolePunch::ShouldRequestLowIdHolePunch(): our server punches between us and it.
	bool holePunchAllowed = false;
	//! This round's 0x60 went out.
	bool holePunchSentThisRound = false;
	//! The cross-server NAT callback request may be asked again.
	bool foreignRetryDue = false;
	//! The cross-server request went out over IPv4 long enough ago to go over IPv6 too.
	bool foreignIPv6Due = false;
	bool natCallbackHeldBack = false;
	bool natCallbackAwaitsServerKey = false;
	//! Whether the server's UDP key has arrived may be checked again.
	bool serverKeyCheckDue = false;
	//! NatServerHolePunch::HolePunchFallback::IsDue(): the punch was refused, or went unanswered.
	bool fallbackDue = false;
	//! The round starts: nothing of it is out, held back or waiting yet.
	bool roundStart = false;
	bool punchRefused = false;
	//! Our IPv6 callback request for it waits for its answer.
	bool serverCallbackPending = false;
	//! The last step, and how long ago it went out (0 if the clock went back).
	EContactRouteReport lastStep = EContactRouteReport::None;
	std::uint64_t lastStepAgeMs = 0;
};

//! What one call does: the step it notes (NoteContactStep()), and the state it changes.
struct SLowToLowPlan
{
	EContactRouteReport step = EContactRouteReport::None;
	//! How many steps the call noted: one at most.
	unsigned steps = 0;
	//! The 0x60 went out: no other one this round.
	bool holePunchSent = false;
	//! The punch's fallback ran: whether the NAT callback request went out or waits for the key.
	bool fallbackRan = false;
	bool fallbackRequested = false;

	void Note(EContactRouteReport sent)
	{
		step = sent;
		++steps;
	}
};

namespace LowToLowDetail
{
// The facts a step of this call changes for the next one.
struct SState
{
	EContactRouteReport last;
	std::uint64_t ageMs;
	bool heldBack;
	bool awaitsKey;
};

template <typename Try> SLowToLowTryResult Take(SState &state, Try &tryStep, ELowToLowTry step)
{
	const SLowToLowTryResult result = tryStep(step);
	state.heldBack = result.natCallbackHeldBack;
	state.awaitsKey = result.natCallbackAwaitsServerKey;
	return result;
}

inline void Note(SLowToLowPlan &plan, SState &state, EContactRouteReport step)
{
	plan.Note(step);
	state.last = step;
	state.ageMs = 0;
}
} // namespace LowToLowDetail

/**
 * The next step of a LowID-to-LowID round, at its start or on a tick of its wait: the cross-server
 * request when due, then over IPv6 while the IPv4 one has brought no stream; the NAT callback request once
 * the server's key or a pacer slot lets it, or a copy when its answer is late; this round's punch while it is
 * allowed and not out; the NAT callback once the punch is refused or unanswered, or at once when no punch is
 * allowed; the Kad rendezvous while no server path works on the source (MayRetryKadRendezvous()). Nothing
 * goes out while a Kad rendezvous is awaited.
 */
template <typename Try> SLowToLowPlan PlanLowToLow(const SLowToLowFacts &facts, Try tryStep)
{
	using namespace LowToLowDetail;
	SLowToLowPlan plan;
	SState state{ facts.lastStep,
		facts.lastStepAgeMs,
		facts.natCallbackHeldBack,
		facts.natCallbackAwaitsServerKey };
	// A server step now would work on the source beside the Kad rendezvous.
	if (IsKadRequesterStep(state.last) && LowToLowStepInWindow(state.last, state.ageMs)) {
		return plan;
	}
	if (facts.foreignRetryDue && Take(state, tryStep, ELowToLowTry::ForeignNatCallback).sent) {
		Note(plan, state, EContactRouteReport::ForeignNatCallback);
		return plan;
	}
	if (facts.foreignIPv6Due && state.last == EContactRouteReport::ForeignNatCallback &&
		LowToLowStepInWindow(state.last, state.ageMs) &&
		Take(state, tryStep, ELowToLowTry::ForeignNatCallbackIPv6).sent) {
		Note(plan, state, EContactRouteReport::ForeignNatCallback);
		return plan;
	}
	if (!facts.roundStart) {
		if (state.awaitsKey && facts.serverKeyCheckDue &&
			Take(state, tryStep, ELowToLowTry::NatCallbackAfterKey).sent) {
			Note(plan, state, EContactRouteReport::NatCallback);
			return plan;
		}
		if (state.heldBack) {
			if (Take(state, tryStep, ELowToLowTry::NatCallbackHeldBack).sent) {
				Note(plan, state, EContactRouteReport::NatCallback);
				return plan;
			}
		} else if (state.last == EContactRouteReport::NatCallback &&
			   Take(state, tryStep, ELowToLowTry::NatCallbackResend).sent) {
			Note(plan, state, EContactRouteReport::NatCallback);
			return plan;
		}
	}
	if (facts.holePunchAllowed && !facts.holePunchSentThisRound &&
		Take(state, tryStep, ELowToLowTry::ServerHolePunch).sent) {
		plan.holePunchSent = true;
		Note(plan, state, EContactRouteReport::ServerHolePunch);
		return plan;
	}
	if (facts.fallbackDue || (facts.roundStart && !facts.holePunchAllowed)) {
		const SLowToLowTryResult callback = Take(state, tryStep, ELowToLowTry::NatCallback);
		plan.fallbackRan = facts.fallbackDue;
		plan.fallbackRequested =
			callback.sent || callback.natCallbackAwaitsServerKey || callback.natCallbackHeldBack;
		if (plan.fallbackRequested) {
			Note(plan, state, EContactRouteReport::NatCallback);
			return plan;
		}
	}
	SKadRendezvousRetryFacts kadFacts;
	kadFacts.lastRoute = state.last;
	kadFacts.serverCallbackPending = facts.serverCallbackPending;
	kadFacts.holePunchOwed = !facts.holePunchSentThisRound && facts.holePunchAllowed;
	kadFacts.natStepOver = state.ageMs >= kNatStepAnswerWindowMs ||
			       (state.last == EContactRouteReport::ServerHolePunch && facts.punchRefused);
	if (MayRetryKadRendezvous(kadFacts)) {
		// A type 6 source has no buddy, so at most one of the two applies to a source.
		if (Take(state, tryStep, ELowToLowTry::KadBuddyRendezvous).sent) {
			Note(plan, state, EContactRouteReport::KadBuddy);
		} else if (Take(state, tryStep, ELowToLowTry::DirectNatT).sent) {
			Note(plan, state, EContactRouteReport::DirectNatT);
		}
	}
	return plan;
}

//! The retry of a LowID-to-LowID wait, on its tick.
template <typename Try> SLowToLowPlan PlanLowToLowRetry(const SLowToLowFacts &facts, Try tryStep)
{
	return PlanLowToLow(facts, tryStep);
}

/**
 * The first step of a LowID-to-LowID round: the same planner, from a round's start. The source's
 * own server wakes it if it is on another server, else our server punches between us, else it
 * forwards our NAT callback request, else the source's Kad buddy or, for a type 6 source, the
 * source itself is asked for a rendezvous. A punch the request limits hold back ends the round's
 * first step, as does a NAT callback request the pacer holds back or that waits for the server's
 * key; the retry sends it. StartLowToLowContact() gives the round only whether the punch is
 * allowed; the rest starts with nothing sent, held back or due.
 */
template <typename Try> SLowToLowPlan PlanLowToLowRound(const SLowToLowFacts &facts, Try tryStep)
{
	SLowToLowFacts start = facts;
	start.foreignRetryDue = true;
	start.foreignIPv6Due = false;
	start.holePunchSentThisRound = false;
	start.natCallbackHeldBack = false;
	start.natCallbackAwaitsServerKey = false;
	start.fallbackDue = false;
	start.punchRefused = false;
	start.roundStart = true;
	return PlanLowToLow(start, tryStep);
}

#endif // LOW_TO_LOW_CONTACT_PLAN_H
