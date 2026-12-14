//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program contributed by third-party developers are copyrighted
// by their respective authors.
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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
//
// The OP_HOLEPUNCH burst to an IPv6 endpoint a 0x61 named, and what admits one from it. Apart from
// NatPunch::PunchScheduleSet on purpose: an IPv6 address has no port remapping to sweep for, so
// there is no sweep, no hold and no budget, only a short burst. See docs/NAT_T_Protocol.md.

#ifndef AMULE_NAT_PUNCH_IPV6_H
#define AMULE_NAT_PUNCH_IPV6_H

#ifdef ENABLE_NAT_TRAVERSAL

#include "NatPunch.h"
#include "NetworkAddress.h"
#include "PeerAddressing.h"
#include "include/protocol/ed2k/Client2Client/UDP.h" // Needed for OP_HOLEPUNCH

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace NatPunch
{

//! What the decision to punch an IPv6 endpoint reads besides the endpoint.
struct IPv6PunchFacts
{
	//! We can key and pin our NAT-T datagrams to this peer (CMuleUDPSocket::CanKeyNatTUdp()).
	bool canKey = false;
	//! We require obfuscation (thePrefs::IsClientCryptLayerRequired()).
	bool cryptRequired = false;
	//! The rendezvous gave a hash to obfuscate the punches with.
	bool hasCryptHash = false;
};

//! Whether to punch @a peer:@a port: a native global IPv6 with a port, whose datagrams we can key,
//! and obfuscated when we require it (the IPv4 schedule refuses the same way).
inline bool ShouldPunchIPv6(const CNetworkAddress &peer, std::uint16_t port, const IPv6PunchFacts &facts)
{
	return PeerAddressing::CanKeyEd2kUdpOnIPv6(peer) && port != 0 && facts.canKey &&
	       (!facts.cryptRequired || facts.hasCryptHash);
}

//! What the requester's QUIC dial to an IPv6 endpoint reads besides the endpoint.
struct IPv6DialFacts
{
	//! The 0x61 answers a request of ours, so the dial is ours to make (the target waits instead).
	bool requester = false;
	//! We can key and pin our UDP to this peer (CMuleUDPSocket::CanKeyNatTUdp()); QUIC needs it.
	bool canKey = false;
	//! The rendezvous peer passed the IP filter and the ban list (IsRendezvousPeerAllowed()).
	bool peerAllowed = false;
	//! QUIC is a transport we serve; it is the only one that reaches an IPv6 peer.
	bool quicServed = false;
	//! The listen socket has room for one more stream (!CListenSocket::TooManySockets()).
	bool socketRoom = false;
	//! The rendezvous gave a valid user hash: without one the client cannot be keyed for QUIC.
	bool hasHash = false;
};

//! The first fact that stops the requester's dial, None when it goes ahead.
enum class IPv6DialRefusal
{
	None,
	NotRequester,
	NoGlobalAddress,
	NoPort,
	CannotKey,
	PeerRefused,
	QuicNotServed,
	NoSocketRoom,
	NoHash
};

//! The single rule of the requester's dial: what stops it, in the order the facts are asked.
inline IPv6DialRefusal IPv6DialRefusalOf(
	const CNetworkAddress &peer, std::uint16_t port, const IPv6DialFacts &facts)
{
	if (!facts.requester) {
		return IPv6DialRefusal::NotRequester;
	}
	if (!PeerAddressing::CanKeyEd2kUdpOnIPv6(peer)) {
		return IPv6DialRefusal::NoGlobalAddress;
	}
	if (port == 0) {
		return IPv6DialRefusal::NoPort;
	}
	if (!facts.canKey) {
		return IPv6DialRefusal::CannotKey;
	}
	if (!facts.peerAllowed) {
		return IPv6DialRefusal::PeerRefused;
	}
	if (!facts.quicServed) {
		return IPv6DialRefusal::QuicNotServed;
	}
	if (!facts.socketRoom) {
		return IPv6DialRefusal::NoSocketRoom;
	}
	if (!facts.hasHash) {
		return IPv6DialRefusal::NoHash;
	}
	return IPv6DialRefusal::None;
}

//! The refusal as a log phrase.
inline const char *IPv6DialRefusalText(IPv6DialRefusal refusal)
{
	switch (refusal) {
	case IPv6DialRefusal::NotRequester:
		return "we are not the requester";
	case IPv6DialRefusal::NoGlobalAddress:
		return "not a global, unscoped IPv6 address we can key";
	case IPv6DialRefusal::NoPort:
		return "the UDP port is 0";
	case IPv6DialRefusal::CannotKey:
		return "we cannot key our UDP to this peer";
	case IPv6DialRefusal::PeerRefused:
		return "the peer is filtered or banned";
	case IPv6DialRefusal::QuicNotServed:
		return "QUIC is not served";
	case IPv6DialRefusal::NoSocketRoom:
		return "the listen socket has no room";
	case IPv6DialRefusal::NoHash:
		return "the rendezvous gave no user hash";
	case IPv6DialRefusal::None:
		break;
	}
	return "no reason";
}

//! Whether the requester dials @a peer:@a port over QUIC: a native global IPv6 with a port (the
//! address rule of ShouldPunchIPv6()), and every fact of @a facts true. No TCP port is needed.
inline bool ShouldDialIPv6Requester(
	const CNetworkAddress &peer, std::uint16_t port, const IPv6DialFacts &facts)
{
	return IPv6DialRefusalOf(peer, port, facts) == IPv6DialRefusal::None;
}

//! Whether an OP_EMULEPROT datagram from a native IPv6 source is an OP_HOLEPUNCH to accept: an
//! empty one, from an endpoint a rendezvous expects. @a expected is asked only for such a frame.
template <typename Expected>
inline bool AdmitsIPv6HolePunch(std::uint8_t opcode, std::size_t size, Expected &&expected)
{
	return opcode == OP_HOLEPUNCH && size == 0 && expected();
}

//! Whether a rendezvous may punch or dial @a peer. An IPv4 one, mapped too, is decided by
//! @a ipv4Allowed alone, the single IPv4 policy. A native IPv6 one needs @a filtered and @a banned
//! both false; neither is asked of an IPv4 one, nor @a ipv4Allowed of an IPv6 one. No address
//! is no peer.
template <typename Ipv4Allowed, typename Filtered, typename Banned>
inline bool AdmitsRendezvousPeer(
	const CNetworkAddress &peer, Ipv4Allowed &&ipv4Allowed, Filtered &&filtered, Banned &&banned)
{
	const CNetworkAddress plain = peer.Unmapped();
	if (plain.IsIPv4()) {
		return ipv4Allowed();
	}
	return plain.IsIPv6() && !filtered() && !banned();
}

//! One punch a burst owes.
struct IPv6PunchDue
{
	CNetworkAddress address;
	std::uint16_t port = 0;
	//! The peer's hash when it takes obfuscated punches; none sends them plain.
	std::optional<Hash> cryptHash;
};

//! The bursts owed to IPv6 endpoints: one punch every kSteadyPunchIntervalMs for
//! kSteadyPunchWindowMs, as the IPv4 steady punches go. One burst per address and port, replaced by
//! a second 0x61 for it. When kMaxIPv6Bursts are owed, the oldest is dropped for a new endpoint:
//! the last 0x61 is the freshest.
class IPv6PunchBursts
{
public:
	static constexpr std::size_t kMaxIPv6Bursts = 8;
	static constexpr std::size_t kPunchesPerBurst = kSteadyPunchWindowMs / kSteadyPunchIntervalMs;

	//! The first punch is due at @a now.
	void Start(const CNetworkAddress &address,
		std::uint16_t port,
		std::uint64_t now,
		const std::optional<Hash> &cryptHash = std::nullopt)
	{
		Evict(now);
		Cancel(address, port);
		if (m_entries.size() >= kMaxIPv6Bursts) {
			m_entries.erase(m_entries.begin());
		}
		m_entries.push_back({ address, port, cryptHash, now, kPunchesPerBurst, now });
	}
	//! The punches due at @a now, one per burst however late the call; a burst that sent its last
	//! punch is gone.
	std::vector<IPv6PunchDue> TakeDue(std::uint64_t now)
	{
		Evict(now);
		std::vector<IPv6PunchDue> due;
		for (Entry &entry : m_entries) {
			if (entry.next > now) {
				continue;
			}
			due.push_back({ entry.address, entry.port, entry.cryptHash });
			--entry.remaining;
			entry.next += kSteadyPunchIntervalMs;
			if (entry.next <= now) {
				entry.next = now + kSteadyPunchIntervalMs;
			}
		}
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[](const Entry &entry) { return entry.remaining == 0; }),
			m_entries.end());
		return due;
	}
	//! The peer's punch came, or its endpoint is no longer wanted. True when it had a burst.
	bool Cancel(const CNetworkAddress &address, std::uint16_t port)
	{
		const auto matches = [&](const Entry &entry) {
			return entry.address == address && entry.port == port;
		};
		const auto end = std::remove_if(m_entries.begin(), m_entries.end(), matches);
		const bool had = end != m_entries.end();
		m_entries.erase(end, m_entries.end());
		return had;
	}
	void Clear() { m_entries.clear(); }
	std::size_t Size() const { return m_entries.size(); }
	//! When the next punch is owed, UINT64_MAX when none is.
	std::uint64_t NextDueAt() const
	{
		std::uint64_t next = UINT64_MAX;
		for (const Entry &entry : m_entries) {
			next = std::min(next, entry.next);
		}
		return next;
	}

private:
	struct Entry
	{
		CNetworkAddress address;
		std::uint16_t port;
		std::optional<Hash> cryptHash;
		std::uint64_t started;
		std::size_t remaining;
		std::uint64_t next;
	};
	//! A burst nobody called for in as long as an expected endpoint lasts is stale.
	void Evict(std::uint64_t now)
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[now](const Entry &entry) {
						// A clock that moves backwards has expired nothing.
						return now >= entry.started &&
						       now - entry.started >= kExpectedEndpointTtlMs;
					}),
			m_entries.end());
	}

	std::vector<Entry> m_entries;
};

} // namespace NatPunch

#endif // ENABLE_NAT_TRAVERSAL

#endif // AMULE_NAT_PUNCH_IPV6_H
