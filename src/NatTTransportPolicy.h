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

#ifndef NATT_TRANSPORT_POLICY_H
#define NATT_TRANSPORT_POLICY_H

#include <cstdint>
#include <optional>
#include <utility>

// Which transport a NAT-T rendezvous dial tries next. The user's choice only orders uTP and QUIC:
// the other one is tried when the first fails.
namespace NatTTransport
{

enum class ETransport : std::uint8_t
{
	Quic,
	Utp
};

// What we know of a peer's transport.
enum class EKnown : std::uint8_t
{
	Unknown,
	Has,
	Lacks
};

struct SDialFacts
{
	bool preferUtp = false;
	// Built in, and usable for this dial: uTP when its dial would start (CanStartNatTUtpDial()),
	// QUIC with the peer's hash and endpoint.
	bool utpUsable = false;
	bool quicUsable = false;
	EKnown peerUtp = EKnown::Unknown;
	EKnown peerQuic = EKnown::Unknown;
	bool utpTried = false;
	bool quicTried = false;
};

// The NAT-T bits a peer declared (0x80 uTP, 0x40 QUIC). A peer that declared none told us nothing.
inline void TakeDeclared(SDialFacts &facts, std::uint8_t declared) noexcept
{
	if ((declared & 0xC0) == 0) {
		return;
	}
	facts.peerUtp = (declared & 0x80) != 0 ? EKnown::Has : EKnown::Lacks;
	facts.peerQuic = (declared & 0x40) != 0 ? EKnown::Has : EKnown::Lacks;
}

// A CAPS answer, which is newer than any declared bits. @a quic: it named QUIC; @a utp: it named uTP.
inline void TakeCapsAnswer(SDialFacts &facts, bool quic, bool utp) noexcept
{
	facts.peerQuic = quic ? EKnown::Has : EKnown::Lacks;
	facts.peerUtp = utp ? EKnown::Has : EKnown::Lacks;
}

// Whether a dial may use @a transport (a connect-options bit) when the peer itself named the
// transports for it, as a 0x11 does for its IPv6: only a named one. The declared bits only reorder;
// this is the peer's own word for this dial.
inline bool PeerNamesTransport(std::optional<std::uint8_t> named, std::uint8_t transport) noexcept
{
	return !named || (*named & transport) != 0;
}

// The preferred transport first, unless the peer is known to lack it and not the other. Knowledge
// only reorders: it can be stale, so both transports stay in the order.
inline std::optional<ETransport> NextTransport(const SDialFacts &facts) noexcept
{
	ETransport first = facts.preferUtp ? ETransport::Utp : ETransport::Quic;
	ETransport second = facts.preferUtp ? ETransport::Quic : ETransport::Utp;
	const auto lacks = [&facts](ETransport transport) {
		return (transport == ETransport::Utp ? facts.peerUtp : facts.peerQuic) == EKnown::Lacks;
	};
	if (lacks(first) && !lacks(second)) {
		std::swap(first, second);
	}
	const auto usable = [&facts](ETransport transport) {
		return transport == ETransport::Utp ? facts.utpUsable && !facts.utpTried
						    : facts.quicUsable && !facts.quicTried;
	};
	if (usable(first)) {
		return first;
	}
	if (usable(second)) {
		return second;
	}
	return std::nullopt;
}

// Our own uTP dial whose SYN was never answered. An accepted stream never connects the way a dial
// does, so it never counts.
inline bool IsUnansweredUtpDial(bool utp, bool inbound, bool connected) noexcept
{
	return utp && !inbound && !connected;
}

//! Whether our dial to a peer that said hello on a stream of its own may finish the try that is out.
//! @a hello is what that stream runs over, nullopt for TCP. If the dial connects, the tie-break by user
//! hash picks one of the two streams.
//!
//! After a hello over uTP it may, since QUIC copes better with loss and eMuleAI may have moved to our
//! uTP stream. After one over QUIC, only a uTP dial of a user who prefers uTP.
constexpr bool MayFinishAfterPeerHello(
	const std::optional<ETransport> &hello, ETransport dial, bool preferUtp) noexcept
{
	return hello && (*hello == ETransport::Utp || (dial == ETransport::Utp && preferUtp));
}

} // namespace NatTTransport

#endif // NATT_TRANSPORT_POLICY_H
