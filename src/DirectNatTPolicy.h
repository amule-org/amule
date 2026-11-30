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

#ifndef DIRECT_NATT_POLICY_H
#define DIRECT_NATT_POLICY_H

#include "KadPublishPolicy.h"     // Needed for DecideKadSourcePublish
#include "KadServedBuddyPolicy.h" // Needed for NatTConnectOptions

#include <cstdint>

/**
 * The served side of the direct NAT-T path to a Kad type 6 source (#1177). A requester that finds
 * our type 6 record sends OP_DIRECTCALLBACKREQ (0x95) to our Kad endpoint. Stock eMule answers with
 * a TCP dial-back, which a firewalled requester cannot take; one that sets a NAT-T bit in the
 * options byte asks for a punch and a NAT-T stream instead (eMuleQt "Direct UDP", eMuleAI).
 */
namespace DirectNatT
{
enum class EDirectCallback
{
	Stock,             // No NAT-T bit, or we are not firewalled: the request is handled as before.
	NoSharedTransport, // It declared NAT-T bits, none of them one we serve: handled as before.
	DirectNatT         // Expect the sender, punch it and wait for its stream; no TCP dial-back.
};

struct SDirectCallbackDecision
{
	EDirectCallback outcome = EDirectCallback::Stock;
	std::uint8_t sharedTransports = 0;
};

// @a firewalled is whether we take direct callbacks at all (Kad running and firewalled): the
// stock handler ignores the request otherwise, and so does this path.
inline SDirectCallbackDecision DecideDirectCallback(
	std::uint8_t connectOptions, std::uint8_t servedTransports, bool firewalled) noexcept
{
	const std::uint8_t declared = connectOptions & Kademlia::NatTConnectOptions;
	if (!firewalled || declared == 0) {
		return {};
	}
	const std::uint8_t shared = declared & servedTransports & Kademlia::NatTConnectOptions;
	if (shared == 0) {
		return { EDirectCallback::NoSharedTransport, 0 };
	}
	return { EDirectCallback::DirectNatT, shared };
}

// natt.direct.served. received ends as noSharedTransport, accepted, or held back by the stock
// per-IP limit or the gate; connected counts accepted ones whose sender completed a verified hello.
struct SServedStats
{
	std::uint64_t received = 0;
	std::uint64_t noSharedTransport = 0;
	std::uint64_t accepted = 0;
	std::uint64_t connected = 0;
};

// Counts a request that declared NAT-T bits; a stock one is not part of this path.
inline void NoteDecision(SServedStats &stats, const SDirectCallbackDecision &decision) noexcept
{
	switch (decision.outcome) {
	case EDirectCallback::Stock:
		return;
	case EDirectCallback::NoSharedTransport:
		++stats.received;
		++stats.noSharedTransport;
		return;
	case EDirectCallback::DirectNatT:
		++stats.received;
		return;
	}
}

// A CAPS from a peer no rendezvous announced is answered while we would publish type 6, with the
// same facts the publisher uses: the ACK carries our user hash, which that record already names.
inline bool AnswersCapsFromUnannouncedPeer(const SKadPublishFacts &facts)
{
	return DecideKadSourcePublish(facts) == EKadSourcePublish::DirectCallback;
}
} // namespace DirectNatT

#endif // DIRECT_NATT_POLICY_H
