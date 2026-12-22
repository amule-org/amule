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
#include "NatRendezvousProtocol.h" // Needed for NatTTransportsOverIPv6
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

//! What the requester's dial to an IPv6 endpoint reads besides the endpoint.
struct IPv6DialFacts
{
	//! We can key and pin our UDP to this peer (CMuleUDPSocket::CanKeyNatTUdp()); the dial needs it.
	bool canKey = false;
	//! The rendezvous peer passed the IP filter and the ban list (IsRendezvousPeerAllowed()).
	bool peerAllowed = false;
	//! We serve a NAT-T transport that runs over IPv6 (NatRendezvous::NatTTransportsOverIPv6()).
	bool ipv6TransportServed = false;
	//! The peer's transport list names one of those, or there is no list
	//! (NatTTransport::PeerNamesTransport()).
	bool peerNamesTransport = false;
	//! The listen socket has room for one more stream (!CListenSocket::TooManySockets()).
	bool socketRoom = false;
	//! The rendezvous gave a valid user hash: without one the dial cannot be keyed.
	bool hasHash = false;
};

//! The first fact that stops the requester's dial, None when it goes ahead.
enum class IPv6DialRefusal
{
	None,
	NoGlobalAddress,
	NoPort,
	CannotKey,
	PeerRefused,
	NoIPv6Transport,
	PeerNamesNoTransport,
	NoSocketRoom,
	NoHash
};

//! The single rule of the requester's dial: what stops it, in the order the facts are asked.
inline IPv6DialRefusal IPv6DialRefusalOf(
	const CNetworkAddress &peer, std::uint16_t port, const IPv6DialFacts &facts)
{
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
	if (!facts.ipv6TransportServed) {
		return IPv6DialRefusal::NoIPv6Transport;
	}
	if (!facts.peerNamesTransport) {
		return IPv6DialRefusal::PeerNamesNoTransport;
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
	case IPv6DialRefusal::NoGlobalAddress:
		return "not a global, unscoped IPv6 address we can key";
	case IPv6DialRefusal::NoPort:
		return "the UDP port is 0";
	case IPv6DialRefusal::CannotKey:
		return "we cannot key our UDP to this peer";
	case IPv6DialRefusal::PeerRefused:
		return "the peer is filtered or banned";
	case IPv6DialRefusal::NoIPv6Transport:
		return "we serve no NAT-T transport that runs over IPv6";
	case IPv6DialRefusal::PeerNamesNoTransport:
		return "the peer names no NAT-T transport we run over IPv6";
	case IPv6DialRefusal::NoSocketRoom:
		return "the listen socket has no room";
	case IPv6DialRefusal::NoHash:
		return "the rendezvous gave no user hash";
	case IPv6DialRefusal::None:
		break;
	}
	return "no reason";
}

//! What the decision to send the IPv6 handoff reads besides the endpoint.
struct IPv6HandoffFacts
{
	//! The rendezvous peer passed the IP filter and the ban list (IsRendezvousPeerAllowed()).
	bool peerAllowed = false;
	//! We have our own IPv6 to name in the frame: the NatTSourceIPv6() snapshot is not absent.
	bool haveOwnIPv6 = false;
	//! Both sides declared a NAT-T transport that runs over IPv6
	//! (NatRendezvous::NatTTransportsOverIPv6()).
	bool ipv6TransportShared = false;
	//! We require obfuscation (thePrefs::IsClientCryptLayerRequired()).
	bool cryptRequired = false;
	//! The rendezvous gave a hash to obfuscate the frames with.
	bool hasCryptHash = false;
};

//! The first fact that stops the handoff, None when it goes ahead.
enum class IPv6HandoffRefusal
{
	None,
	NoPort,
	NoGlobalAddress,
	PeerRefused,
	NoOwnIPv6,
	NoSharedIPv6Transport,
	NoCryptHash
};

//! The single rule of the IPv6 handoff: what stops it, in the order the facts are asked.
inline IPv6HandoffRefusal IPv6HandoffRefusalOf(
	const CNetworkAddress &peer, std::uint16_t port, const IPv6HandoffFacts &facts)
{
	if (port == 0) {
		return IPv6HandoffRefusal::NoPort;
	}
	if (!PeerAddressing::CanKeyEd2kUdpOnIPv6(peer)) {
		return IPv6HandoffRefusal::NoGlobalAddress;
	}
	if (!facts.peerAllowed) {
		return IPv6HandoffRefusal::PeerRefused;
	}
	if (!facts.haveOwnIPv6) {
		return IPv6HandoffRefusal::NoOwnIPv6;
	}
	if (!facts.ipv6TransportShared) {
		return IPv6HandoffRefusal::NoSharedIPv6Transport;
	}
	// Last, as the punch schedules ask it last: with no key there is no frame to send, so nothing
	// is expected, punched or counted for an endpoint whose frames would only be dropped.
	if (facts.cryptRequired && !facts.hasCryptHash) {
		return IPv6HandoffRefusal::NoCryptHash;
	}
	return IPv6HandoffRefusal::None;
}

//! The refusal as a log phrase.
inline const char *IPv6HandoffRefusalText(IPv6HandoffRefusal refusal)
{
	switch (refusal) {
	case IPv6HandoffRefusal::NoPort:
		return "the UDP port is 0";
	case IPv6HandoffRefusal::NoGlobalAddress:
		return "not a global, unscoped IPv6 address we can key";
	case IPv6HandoffRefusal::PeerRefused:
		return "the peer is filtered or banned";
	case IPv6HandoffRefusal::NoOwnIPv6:
		return "we have no IPv6 of our own to name";
	case IPv6HandoffRefusal::NoSharedIPv6Transport:
		return "no NAT-T transport that both sides declared runs over IPv6";
	case IPv6HandoffRefusal::NoCryptHash:
		return "the request takes no obfuscation, which we require";
	case IPv6HandoffRefusal::None:
		break;
	}
	return "no reason";
}

// The 0x11 (OP_NATT_FRAME_IPV6HANDOFF) payload, as eMuleQt's sendHandoff writes it
// (NatRendezvous.cpp): <version 1><flags 1><client id 4 LE><our hash 16><connect options 1>
// <our TCP port 2 LE>[<our IPv6 16>]. We send one only as an answer, and read one as the requester.
constexpr std::uint8_t kIPv6HandoffVersion = 1;
//! The HasIPv6 flag: the frame names our IPv6 at the end, and only then.
constexpr std::uint8_t kIPv6HandoffFlagHasIPv6 = 0x01;
//! The answer flag: the frame answers a handoff request. Ours always has it.
constexpr std::uint8_t kIPv6HandoffFlagAnswer = 0x02;
//! The caps flag: the sender supports the frame's capabilities. With it, the connect options'
//! NAT-T bits are the transports the sender runs over IPv6 (IPv6HandoffTransports()).
constexpr std::uint8_t kIPv6HandoffFlagCaps = 0x04;
//! The payload without our IPv6, and with it.
constexpr std::size_t kIPv6HandoffSize = 25;
constexpr std::size_t kIPv6HandoffSizeWithIPv6 = 41;

//! What the 0x11 frame names: the served node's identity, the transports it arms, and the
//! endpoint to dial it at.
struct IPv6Handoff
{
	//! Our client id as the server gave it, little-endian. 0 without a server connection.
	std::uint32_t clientId = 0;
	//! The hash that names the sender: eMuleQt matches the frame to the requester by it.
	Hash userHash{};
	//! The sender's crypt options and the NAT-T transports it runs over IPv6, as eMuleQt writes the
	//! byte (IPv6HandoffOptions()).
	std::uint8_t connectOptions = 0;
	//! Our TCP listen port, little-endian.
	std::uint16_t tcpPort = 0;
	//! Our public IPv6, the same source our NAT-T datagrams pin to (NatTSourceIPv6()); absent
	//! sends no HasIPv6 flag and no address, the 25-byte payload.
	std::optional<CNetworkAddress> ownIPv6;
	//! Read: the caps flag. What we build always has it.
	bool caps = false;
};

//! Our 0x11 connect options: our crypt bits and the NAT-T transports we serve over IPv6. A
//! requester reads the crypt bits as ours, so they cannot be left out.
inline std::uint8_t IPv6HandoffOptions(std::uint8_t ourConnectOptions, std::uint8_t servedTransports) noexcept
{
	return std::uint8_t(
		(ourConnectOptions & 0x07) | NatRendezvous::NatTTransportsOverIPv6(servedTransports));
}

//! The 0x11 payload: the version, the flags, and the frame's fields in wire order. The HasIPv6
//! flag and the sixteen address bytes go together, so an address that will not write out sends
//! neither, the 25-byte payload.
inline std::vector<std::uint8_t> BuildIPv6Handoff(const IPv6Handoff &handoff) noexcept
{
	std::array<std::uint8_t, 16> ipv6{};
	const bool withIPv6 = handoff.ownIPv6 && handoff.ownIPv6->ToIPv6Bytes(ipv6.data());
	std::vector<std::uint8_t> out;
	out.reserve(withIPv6 ? kIPv6HandoffSizeWithIPv6 : kIPv6HandoffSize);
	std::uint8_t flags = kIPv6HandoffFlagCaps | kIPv6HandoffFlagAnswer;
	if (withIPv6) {
		flags |= kIPv6HandoffFlagHasIPv6;
	}
	out.push_back(kIPv6HandoffVersion);
	out.push_back(flags);
	for (int shift = 0; shift < 32; shift += 8) {
		out.push_back(std::uint8_t(handoff.clientId >> shift));
	}
	out.insert(out.end(), handoff.userHash.begin(), handoff.userHash.end());
	out.push_back(handoff.connectOptions);
	out.push_back(std::uint8_t(handoff.tcpPort));
	out.push_back(std::uint8_t(handoff.tcpPort >> 8));
	if (withIPv6) {
		out.insert(out.end(), ipv6.begin(), ipv6.end());
	}
	return out;
}

//! Reads the 0x11 payload back: the version, the exact size, and a non-zero sender hash. The
//! HasIPv6 flag and the sixteen address bytes travel together, so a size without the flag, or the
//! flag without the size, does not parse. The caps flag is optional on what we read: eMuleQt up to
//! 0.8.9 sends handoffs without it, and such a frame carries no transport list.
//! The answer flag is optional too: eMuleQt sends its own handoffs with it off, and an aMule
//! requester never sends one for it to answer.
inline std::optional<IPv6Handoff> ParseIPv6Handoff(const std::uint8_t *data, std::size_t size) noexcept
{
	if (!data || (size != kIPv6HandoffSize && size != kIPv6HandoffSizeWithIPv6)) {
		return std::nullopt;
	}
	if (data[0] != kIPv6HandoffVersion) {
		return std::nullopt;
	}
	const std::uint8_t flags = data[1];
	const bool hasIPv6 = (flags & kIPv6HandoffFlagHasIPv6) != 0;
	if (hasIPv6 != (size == kIPv6HandoffSizeWithIPv6)) {
		return std::nullopt;
	}
	IPv6Handoff handoff;
	handoff.clientId = std::uint32_t(data[2]) | (std::uint32_t(data[3]) << 8) |
			   (std::uint32_t(data[4]) << 16) | (std::uint32_t(data[5]) << 24);
	std::copy_n(data + 6, handoff.userHash.size(), handoff.userHash.begin());
	if (std::none_of(handoff.userHash.begin(), handoff.userHash.end(), [](std::uint8_t byte) {
		    return byte != 0;
	    })) {
		return std::nullopt;
	}
	const std::size_t optionsAt = 6 + handoff.userHash.size();
	handoff.connectOptions = data[optionsAt];
	handoff.tcpPort = std::uint16_t(data[optionsAt + 1]) | (std::uint16_t(data[optionsAt + 2]) << 8);
	if (hasIPv6) {
		handoff.ownIPv6 = CNetworkAddress::FromIPv6Bytes(data + optionsAt + 3);
	}
	handoff.caps = (flags & kIPv6HandoffFlagCaps) != 0;
	return handoff;
}

//! The transports the sender of @a handoff runs over IPv6, as connect-options bits: only with the
//! caps flag, since an older frame's byte holds crypt bits alone.
inline std::optional<std::uint8_t> IPv6HandoffTransports(const IPv6Handoff &handoff) noexcept
{
	if (!handoff.caps) {
		return std::nullopt;
	}
	return std::uint8_t(handoff.connectOptions & NatRendezvous::kNatTTransports);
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

//! Whether two addresses lie in the same /64, native IPv6 only: one target per /64 in the
//! Kad-path registries, so a second forward in one /64 replaces the old entry instead of the
//! registry collecting the repeats of many forwards.
inline bool SharesIPv6Prefix64(const CNetworkAddress &a, const CNetworkAddress &b)
{
	const auto nativeIPv6 = [](const CNetworkAddress &address) {
		return address.IsIPv6() && !address.IsIPv4Mapped();
	};
	return nativeIPv6(a) && nativeIPv6(b) && a.TruncatedToPrefix(64) == b.TruncatedToPrefix(64);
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
//! a second 0x61 for it; on the Kad path, one per /64, replaced by a second forward in it. When
//! kMaxIPv6Bursts are owed, the oldest is dropped for a new endpoint: the last 0x61 is the freshest.
class IPv6PunchBursts
{
public:
	static constexpr std::size_t kMaxIPv6Bursts = 8;
	static constexpr std::size_t kPunchesPerBurst = kSteadyPunchWindowMs / kSteadyPunchIntervalMs;

	//! The first punch is due at @a now. @a path is the rendezvous path that started the burst, so
	//! a server login clears the server-path ones and leaves a Kad rendezvous' running.
	void Start(const CNetworkAddress &address,
		std::uint16_t port,
		std::uint64_t now,
		const std::optional<Hash> &cryptHash = std::nullopt,
		RendezvousPath path = RendezvousPath::ServerPunch)
	{
		Evict(now);
		Cancel(address, port);
		if (!IsServerPath(path)) {
			// One Kad entry per /64, as IPv6HandoffRepeats keeps: a second forward in the same
			// /64 replaces the old burst. The server path keeps the per-endpoint behavior a 0x61
			// asks for.
			m_entries.erase(std::remove_if(m_entries.begin(),
						m_entries.end(),
						[&address](const Entry &entry) {
							return !IsServerPath(entry.path) &&
							       SharesIPv6Prefix64(entry.address, address);
						}),
				m_entries.end());
		}
		if (m_entries.size() >= kMaxIPv6Bursts) {
			m_entries.erase(m_entries.begin());
		}
		m_entries.push_back({ address, port, path, cryptHash, now, kPunchesPerBurst, now });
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
	// A server login ends its own paths' bursts; a Kad rendezvous' keep running.
	void ClearServerPaths()
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[](const Entry &entry) { return IsServerPath(entry.path); }),
			m_entries.end());
	}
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
		RendezvousPath path;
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

//! One 0x11 a handoff repeat owes.
struct IPv6HandoffDue
{
	CNetworkAddress address;
	std::uint16_t port = 0;
	//! The peer's hash when it takes obfuscated frames; none sends them plain.
	std::optional<Hash> cryptHash;
};

//! The 0x11 (OP_NATT_FRAME_IPV6HANDOFF) repeats owed to IPv6 endpoints: one every
//! kHandoffIntervalMs until the requester's link, QUIC or uTP, comes up or the punch window ends, as an
//! eMuleQt target sends them to a requester whose forwarded 0xA0 carried its IPv6 endpoint. One
//! repeat per address and port, replaced by a second forwarded rendezvous for it or for another
//! endpoint in its /64. When kMaxIPv6Handoffs are owed, the oldest is dropped for a new endpoint:
//! the last 0xA0 is the freshest. A repeat nobody called for in as long as an expected endpoint
//! lasts is stale, as the punch bursts are: the punch window it rides has ended.
class IPv6HandoffRepeats
{
public:
	static constexpr std::size_t kMaxIPv6Handoffs = 8;
	static constexpr std::uint64_t kHandoffIntervalMs = 2000;

	//! The first handoff is due at @a now. @a requesterIPv4 is the network order the buddy saw the
	//! requester at, so its own IPv4 hello stops the repeats too.
	void Start(const CNetworkAddress &address,
		std::uint16_t port,
		std::uint64_t now,
		const Hash &userHash,
		const IPv4 &requesterIPv4,
		const std::optional<Hash> &cryptHash = std::nullopt)
	{
		Evict(now);
		Cancel(address, port);
		// One entry per /64, as the Kad-path punch bursts keep: a second forward in the same /64
		// replaces the old entry, as a second forward for the same endpoint does.
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[&address](const Entry &entry) {
						return SharesIPv6Prefix64(entry.address, address);
					}),
			m_entries.end());
		if (m_entries.size() >= kMaxIPv6Handoffs) {
			m_entries.erase(m_entries.begin());
		}
		m_entries.push_back({ address, port, userHash, requesterIPv4, cryptHash, now, now, false });
	}
	//! The handoffs due at @a now, one per endpoint however late the call.
	std::vector<IPv6HandoffDue> TakeDue(std::uint64_t now)
	{
		Evict(now);
		std::vector<IPv6HandoffDue> due;
		for (Entry &entry : m_entries) {
			if (entry.next > now) {
				continue;
			}
			due.push_back({ entry.address, entry.port, entry.cryptHash });
			entry.next += kHandoffIntervalMs;
			if (entry.next <= now) {
				entry.next = now + kHandoffIntervalMs;
			}
		}
		return due;
	}
	//! The endpoint punched us, so its firewall lets us in now: a handoff is due at once. Only once
	//! per entry, since forged punches from the endpoint a requester named would aim our frames
	//! there. True when it had a repeat and this was its first punch.
	bool Hurry(const CNetworkAddress &address, std::uint16_t port, std::uint64_t now)
	{
		for (Entry &entry : m_entries) {
			if (entry.address == address && entry.port == port && !entry.punched) {
				entry.punched = true;
				entry.next = now;
				return true;
			}
		}
		return false;
	}
	//! The endpoint's repeats stop: its punch window ended, or a second forward replaced it. True
	//! when it had a repeat.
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
	//! Every repeat owed to an endpoint vouched for @a peerHash stops when a verified hello arrives
	//! from the requester's own IPv4 (@a requesterIPv4, the address the buddy saw) or from the
	//! vouched endpoint's own host (@a streamPeer): the hello is the link the handoffs waited for.
	//! The hello names its own hash, so keying by the hash alone would let any peer claiming a
	//! vouched requester's hash stop that requester's handoffs. A native IPv6 stream is QUIC or uTP;
	//! an IPv4 one from another address, or one from another host, is another
	//! peer and cancels nothing. True when at least one repeat went.
	bool CancelPeer(const Hash &peerHash, const IPv4 &requesterIPv4, const CNetworkAddress &streamPeer)
	{
		const auto matches = [&](const Entry &entry) {
			return entry.userHash == peerHash &&
			       (entry.requesterIPv4 == requesterIPv4 ||
				       PeerAddressing::IsSameHostAddress(
					       entry.address, streamPeer, entry.address));
		};
		const auto end = std::remove_if(m_entries.begin(), m_entries.end(), matches);
		const bool had = end != m_entries.end();
		m_entries.erase(end, m_entries.end());
		return had;
	}
	std::size_t Size() const { return m_entries.size(); }
	//! When the next handoff is owed, UINT64_MAX when none is.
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
		Hash userHash;
		//! The requester's IPv4 the buddy saw, network order: its own hello stops the repeats.
		IPv4 requesterIPv4;
		std::optional<Hash> cryptHash;
		std::uint64_t started;
		std::uint64_t next;
		bool punched = false;
	};
	//! A repeat nobody called for in as long as an expected endpoint lasts is stale, as the punch
	//! bursts are: the punch window it rides has ended.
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
