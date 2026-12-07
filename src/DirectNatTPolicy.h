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

#include "KadServedBuddyPolicy.h" // Needed for NatTConnectOptions

#include <cstdint>

/**
 * The served side of the direct NAT-T path to a Kad type 6 source (#1177). A requester that finds
 * our type 6 record sends OP_DIRECTCALLBACKREQ (0x95) to our Kad endpoint. Stock eMule answers with
 * a TCP dial-back, which a firewalled requester cannot take; one that sets a NAT-T bit in the
 * options byte asks for a punch and a NAT-T stream instead (eMuleQt "Direct UDP"). eMuleAI sets no
 * NAT-T bit in this request: a firewalled eMuleAI dials a type 6 source directly, over QUIC when the
 * record declares it, else over uTP on its next attempt after its CAPS goes unanswered.
 */
namespace DirectNatT
{
enum class EDirectCallback
{
	Stock,             // No NAT-T bit: the request is handled as before.
	NoSharedTransport, // It declared NAT-T bits, none of them one we serve: handled as before.
	DirectNatT         // Expect the sender, punch it and wait for its stream; no TCP dial-back.
};

struct SDirectCallbackDecision
{
	EDirectCallback outcome = EDirectCallback::Stock;
	std::uint8_t sharedTransports = 0;
};

// Asked only while we take direct callbacks at all (Kad running and firewalled).
inline SDirectCallbackDecision DecideDirectCallback(
	std::uint8_t connectOptions, std::uint8_t servedTransports) noexcept
{
	const std::uint8_t declared = connectOptions & Kademlia::NatTConnectOptions;
	if (declared == 0) {
		return {};
	}
	const std::uint8_t shared = declared & servedTransports & Kademlia::NatTConnectOptions;
	if (shared == 0) {
		return { EDirectCallback::NoSharedTransport, 0 };
	}
	return { EDirectCallback::DirectNatT, shared };
}

// natt.direct.served. received ends as noSharedTransport, accepted, or ignored: the sender is not
// allowed, or the budget holds it back. connected counts accepted ones whose sender completed a
// verified hello.
struct SServedStats
{
	std::uint64_t received = 0;
	std::uint64_t noSharedTransport = 0;
	std::uint64_t accepted = 0;
	std::uint64_t connected = 0;
};

// natt.direct.requested: our own direct requests to type 6 sources. started ends as connected (a
// verified hello), timed_out, or failed (the source sent OP_NATT_FRAME_FAILED); sent counts each
// request, punched the attempts the source punched back, fallback_dials each dial without a punch.
struct SRequestedStats
{
	std::uint64_t started = 0;
	std::uint64_t sent = 0;
	std::uint64_t punched = 0;
	std::uint64_t fallbackDials = 0;
	std::uint64_t connected = 0;
	std::uint64_t timedOut = 0;
	std::uint64_t failed = 0;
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

// The NAT-T transports a type 6 source declares (@a sourceOptions, its record's connect options)
// that we serve: what our OP_DIRECTCALLBACKREQ asks it to arm.
inline std::uint8_t SharedDirectTransports(std::uint8_t sourceOptions, std::uint8_t servedTransports) noexcept
{
	return static_cast<std::uint8_t>(sourceOptions & servedTransports & Kademlia::NatTConnectOptions);
}

// Whether a firewalled requester keeps a type 6 record: it must take direct callbacks (0x08) and
// share a NAT-T transport with us. The stock direct callback would dial our TCP, which nothing reaches.
inline bool KeepsType6WhileFirewalled(std::uint8_t sourceOptions, std::uint8_t servedTransports) noexcept
{
	return (sourceOptions & 0x08) != 0 && SharedDirectTransports(sourceOptions, servedTransports) != 0;
}

// The options byte of our OP_DIRECTCALLBACKREQ: our crypt bits and the shared transports.
inline std::uint8_t DirectRequestOptions(std::uint8_t myCryptOptions, std::uint8_t sharedTransports) noexcept
{
	return static_cast<std::uint8_t>(myCryptOptions | (sharedTransports & Kademlia::NatTConnectOptions));
}

} // namespace DirectNatT

#endif // DIRECT_NATT_POLICY_H
