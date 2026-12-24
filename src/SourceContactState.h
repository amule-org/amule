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

#ifndef SOURCE_CONTACT_STATE_H
#define SOURCE_CONTACT_STATE_H

#include "SourceRoutePolicy.h" // Needed for ESourceRoute and EContactRouteReport
#include "StoredSourceRoute.h" // Needed for CSourceRouteChainStart
#ifdef ENABLE_NAT_TRAVERSAL
#include "LowToLowContactPlan.h" // Needed for SLowToLowPlan
#include "NatCallback.h"         // Needed for PendingCallbackRequest
#include "NatServerHolePunch.h"  // Needed for HolePunchFallback
#endif

#include <cstdint>
#include <limits>

//! How we are reaching a source we are not connected to, and what each step is waiting for.
struct SSourceContactState
{
	//! The route of the contact in flight, and the routes that failed since the last hello.
	ESourceRoute route{};
	unsigned failedRoutes = 0;
	//! Routes our server gave new data for during an attempt: that attempt's failure says nothing
	//! about the new data.
	unsigned refreshedRoutes = 0;
	CSourceRouteChainStart chainStart;

	//! The same route, kept after the attempt ends so the source list can show it, plus the NAT-T
	//! steps the chain does not pick, and when such a step went out.
	EContactRouteReport lastStep{};
	std::uint64_t stepAt = 0;
	//! The source or its buddy ended the step's attempt: its answer window is over.
	bool stepRefused = false;
	//! The route is a dial to the peer's IPv6 address.
	bool lastOverIPv6 = false;

	//! When our OP_DIRECTCALLBACKREQ stops being awaited, or 0.
	std::uint64_t directCallbackDeadline = 0;
	//! Our last OP_DIRECTCALLBACKREQ to this peer, from either side.
	std::uint64_t lastDirectCallbackRequest = 0;
	//! An OP_CALLBACKREQUEST for this client may still be in the client list.
	bool serverCallbackPending = false;

#ifdef ENABLE_NAT_TRAVERSAL
	//! This round's 0x60 went out. Each round clears it, so a later round's held-back 0x60 is retried.
	bool holePunchSentThisRound = false;
	NatServerHolePunch::HolePunchFallback holePunchFallback;
	//! The server's pacer held back our NAT callback request; it goes with the next free slot.
	bool natCallbackHeldBack = false;
	//! The request waits for the server's UDP key, which is being recovered.
	bool natCallbackAwaitsServerKey = false;
	std::uint64_t nextServerKeyCheck = 0;
	//! The source's own target dials us, so our request's success is that source's hello.
	NatCallback::PendingCallbackRequest natCallbackRequest;
	std::uint64_t nextForeignRetry = 0;
	//! When the cross-server request goes over IPv6 too, or 0: not asked, or it went out.
	std::uint64_t nextForeignIPv6Try = 0;
	//! LowID-to-LowID rounds started since our last connection with this client.
	unsigned lowToLowRounds = 0;
	//! When the last LowID-to-LowID round started: its TCP ask, or its IPv6 callback.
	std::uint64_t lowToLowRoundStart = 0;
#endif
};

// The transitions of the contact state. Each changes what the event changes, and returns what the
// caller does beside it.

//! A route of the chain went out (TryToContact()). It takes no step time: it ends with its
//! connection attempt.
inline void StartSourceRoute(SSourceContactState &state, ESourceRoute route, bool overIPv6)
{
	state.route = route;
	state.lastStep = ReportedRoute(route);
	state.lastOverIPv6 = overIPv6;
	state.stepRefused = false;
}

//! A NAT-T step the chain does not pick went out, or is noted as the round's step.
inline void NoteContactStep(SSourceContactState &state, EContactRouteReport step, std::uint64_t now)
{
	state.lastStep = step;
	state.lastOverIPv6 = false;
	state.stepAt = now;
	state.stepRefused = false;
}

//! How long ago the last step went out: 0 if the clock went back, and past every answer window
//! once the source or its buddy ended it.
inline std::uint64_t StepAgeMs(const SSourceContactState &state, std::uint64_t now)
{
	if (state.stepRefused) {
		return std::numeric_limits<std::uint64_t>::max();
	}
	return now >= state.stepAt ? now - state.stepAt : 0;
}

//! The source or its buddy ended our Kad rendezvous or direct NAT-T request
//! (OP_NATT_FRAME_FAILED). Whether it was the step awaited: its window is over then, so the next
//! step need not wait it out.
inline bool RefuseKadStep(SSourceContactState &state, EContactRouteReport step)
{
	if (!IsKadRequesterStep(step) || state.lastStep != step) {
		return false;
	}
	state.stepRefused = true;
	return true;
}

//! How long the route chain waits for the source to answer our direct callback request.
constexpr std::uint64_t kDirectCallbackAnswerMs = 45'000;

//! We asked for a direct callback (OP_DIRECTCALLBACKREQ), from either side.
inline void NoteDirectCallbackRequest(SSourceContactState &state, std::uint64_t now)
{
	state.lastDirectCallbackRequest = now;
}

//! The route chain's direct callback went out: it is awaited until the deadline.
inline void AwaitDirectCallback(SSourceContactState &state, std::uint64_t now)
{
	state.directCallbackDeadline = now + kDirectCallbackAnswerMs;
}

//! The source did not answer our direct callback in time.
inline bool DirectCallbackExpired(const SSourceContactState &state, std::uint64_t now)
{
	return state.directCallbackDeadline < now;
}

//! We asked our server to have the source call us back (OP_CALLBACKREQUEST, or its IPv6 form).
inline void AwaitServerCallback(SSourceContactState &state)
{
	state.serverCallbackPending = true;
}

//! Our server or its NAT-T step could not reach the source (OP_CALLBACK_FAIL). Whether the
//! contact that waits for that callback ends: @a waitingForCallback is that wait.
inline bool RefuseServerCallback(SSourceContactState &state, bool waitingForCallback)
{
	state.serverCallbackPending = false;
	return waitingForCallback && state.route == ESourceRoute::ServerCallback;
}

//! What a contact that ends leaves to clean up: the callbacks still awaited for it.
struct SContactEnded
{
	bool directCallbackAwaited = false;
	bool serverCallbackPending = false;
};

//! The connection closed or failed (Disconnected()): no callback is awaited any more.
inline SContactEnded CloseContact(SSourceContactState &state)
{
	SContactEnded ended;
	ended.directCallbackAwaited = state.directCallbackDeadline != 0;
	ended.serverCallbackPending = state.serverCallbackPending;
	state.directCallbackDeadline = 0;
	state.serverCallbackPending = false;
	return ended;
}

/**
 * The hellos completed: the source answered, so the chain and the round start over. Whether it
 * was reached after a route failed; a fallback starts with its own routes untried, so a saved
 * chain start counts too. The failed routes end with the record (NoteConnectionEstablished()),
 * the callbacks with CloseContact(), and the step last taken stays for the source list.
 */
inline bool AnswerContact(SSourceContactState &state)
{
	const bool afterFailure = state.failedRoutes != 0 || state.chainStart.Routes();
	state.route = ESourceRoute::None;
	state.refreshedRoutes = 0;
	state.chainStart.Reset();
#ifdef ENABLE_NAT_TRAVERSAL
	state.holePunchFallback.Reset();
	state.natCallbackHeldBack = false;
	state.nextForeignIPv6Try = 0;
	state.lowToLowRounds = 0;
#endif
	return afterFailure;
}

#ifdef ENABLE_NAT_TRAVERSAL
//! A LowID-to-LowID round starts, from the ask at @a askedAt.
inline void StartLowToLowRound(SSourceContactState &state, std::uint64_t askedAt)
{
	state.holePunchSentThisRound = false;
	// Each round runs its own steps, in their order. A NAT callback request an earlier round held
	// back would go out beside this round's punch, and that punch's fallback asks for it again.
	state.natCallbackHeldBack = false;
	state.holePunchFallback.Reset();
	state.natCallbackAwaitsServerKey = false;
	state.nextForeignIPv6Try = 0;
	++state.lowToLowRounds;
	state.lowToLowRoundStart = askedAt;
}

//! What a planned step changed (PlanLowToLow()). Whether the punch's fallback asked for the NAT
//! callback.
inline bool ApplyLowToLowPlan(SSourceContactState &state, const SLowToLowPlan &plan, std::uint64_t now)
{
	if (plan.steps != 0) {
		NoteContactStep(state, plan.step, now);
	}
	if (plan.holePunchSent) {
		state.holePunchSentThisRound = true;
	}
	if (plan.fallbackRan) {
		state.holePunchFallback.OnFallback(plan.fallbackRequested, now);
	}
	return plan.fallbackRan && plan.fallbackRequested;
}

//! Our server refused our 0x60 (0x62): the punch's fallback is due at once. Whether the wait
//! (@a inLowToLowWait) goes on to its next step now.
inline bool RefusePunch(SSourceContactState &state, bool inLowToLowWait)
{
	if (!inLowToLowWait || state.lastStep != EContactRouteReport::ServerHolePunch) {
		return false;
	}
	state.holePunchFallback.OnPunchRefused();
	return true;
}
#endif

#endif // SOURCE_CONTACT_STATE_H
