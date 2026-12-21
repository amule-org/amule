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

#ifndef PEERADDRESSING_H
#define PEERADDRESSING_H

#include "NetworkAddress.h"
#include "include/protocol/Protocols.h" // Needed for the OP_NATT_FRAME_* frame types

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

/**
 * What identifies a peer, once a peer can be IPv6.
 *
 * These value policies support peer-address widening at production call sites.
 * Socket ingress already canonicalizes mapped IPv4; local unmapping here stays defensive.
 *
 * Three separate questions live here, and they deliberately give different answers for the same
 * address:
 *
 *  - **Identity.** Two peers are the same peer iff they have the same index key. Aggregating
 *    distinct hosts here would merge them. Keeping absence separate from 0.0.0.0 is hardening,
 *    not a fix for an observed bug: a client constructed without a socket carries address 0, so
 *    an entry under that key would read back as banned for every such client -- but no path is
 *    known to insert it, since every Ban() call site reaches an address-bearing client. #1314
 *    guards the write side; see CBanRecord::Ban().
 *  - **Rate limiting.** A budget is per *subscriber*, which under IPv6 is not per address.
 *    Aggregating is the point here, and the amount of aggregation is a decision, not a detail.
 *  - **Routing an inbound datagram.** Some subsystems cannot represent an IPv6 peer at all --
 *    Kad by design, the 32-bit ed2k wire fields by protocol. Those boundaries are reported, never
 *    crossed with a fabricated address.
 *
 * Nothing here fabricates an address. Every function that cannot answer for an address says so;
 * an absent address stays absent all the way through.
 */
namespace PeerAddressing
{

/**
 * The key a peer is indexed under.
 *
 * IPv4-mapped forms are collapsed to plain IPv4 here, once. A peer that connects as @c 192.0.2.1
 * and later as @c ::ffff:192.0.2.1 is one peer over one family, and giving it two identities would
 * let it hold two queue slots, two ban states and two credit records. CNetworkAddress deliberately
 * does not normalise on comparison -- that keeps its ordering total -- so the normalisation is
 * spelled out at the one place identity is decided.
 *
 * Everything else is returned unchanged, absence included: this never invents a key for a peer that
 * has no address.
 */
inline CNetworkAddress IndexKey(const CNetworkAddress &address)
{
	return address.Unmapped();
}

/** A security key must identify a host; mapped IPv4 zero is unspecified too. */
inline bool IsSecurityKey(const CNetworkAddress &address) noexcept
{
	const auto key = IndexKey(address);
	return key.IsPresent() && !key.IsUnspecified();
}

/**
 * Whether a peer with this address can be recorded in an address index.
 *
 * The same rule as a security key: an index entry has to name a host, and neither absence nor the
 * unspecified address does. Indexing a peer under a key the ban record refuses would let the two
 * disagree about the same peer.
 */
inline bool IsIndexable(const CNetworkAddress &address) noexcept
{
	return IsSecurityKey(address);
}

/**
 * Programmatic filter-prefix matching, independent of the IPv4 filter-file parser.
 * Width is in the canonical family, or IPv6 width for a mapped prefix. Host bits in the
 * prefix are ignored. Prefixes are interface-independent, including at /128.
 * A prefix matches only inside its own family: ::/0 covers every IPv6 address and no IPv4 one.
 * An unspecified network base is valid (e.g. ::/0), but never a matching host.
 */
inline bool MatchesFilterPrefix(
	const CNetworkAddress &address, const CNetworkAddress &prefix, unsigned bits) noexcept
{
	// ::ffff:10.0.0.0/104 is written in IPv6 width; 96 of those bits are the mapping itself.
	if (prefix.IsIPv4Mapped() && bits >= 96) {
		bits -= 96;
	}
	const auto key = IndexKey(address);
	const auto network = IndexKey(prefix);
	if (!IsSecurityKey(key) || network.IsAbsent() || key.IsIPv4() != network.IsIPv4() ||
		bits > (key.IsIPv4() ? 32u : 128u)) {
		return false;
	}
	return key.TruncatedToPrefix(bits) == network.TruncatedToPrefix(bits);
}

/** Inclusive, interface-independent filter range; reversed/mixed-family ranges fail. */
inline bool MatchesFilterRange(
	const CNetworkAddress &address, const CNetworkAddress &first, const CNetworkAddress &last) noexcept
{
	const auto key = IndexKey(address).WithoutScope();
	const auto lower = IndexKey(first).WithoutScope();
	const auto upper = IndexKey(last).WithoutScope();
	if (!IsSecurityKey(key) || lower.IsAbsent() || upper.IsAbsent() || key.IsIPv4() != lower.IsIPv4() ||
		key.IsIPv4() != upper.IsIPv4()) {
		return false;
	}
	return lower <= key && key <= upper;
}

/**
 * Whether this peer can be named in an ed2k wire field or an on-disk record that holds a 32-bit
 * address.
 *
 * The ed2k protocol carries a peer's address as 32 bits: source exchange, the server protocol, the
 * relayed callback, the @c .part.met.seeds file. A native IPv6 peer has no such form, so it cannot
 * be published or persisted through them -- and must be @b omitted rather than written as a zero,
 * which would publish "0.0.0.0" to every peer that asked for sources.
 *
 * The unspecified address is refused for the same reason, whether it arrives as @c 0.0.0.0 or as
 * @c ::ffff:0.0.0.0 : it narrows successfully, to zero, which is the value the paragraph above
 * says must never be written. Having a 32-bit form and being nameable in one are not the same
 * question, and this predicate answers the second.
 *
 * Widening those formats is a protocol change and needs its own capability bit, so this predicate
 * is the boundary until one exists.
 */
inline bool HasEd2kWireForm(const CNetworkAddress &address) noexcept
{
	std::uint32_t narrowed = 0;
	if (!address.ToIPv4NetworkOrder(narrowed)) {
		return false;
	}
	// The narrowing succeeding is not enough. 0.0.0.0 has a 32-bit form and ::ffff:0.0.0.0
	// narrows to the same value, and writing either into these fields is the exact failure
	// this predicate exists to prevent: a zero published as a source to every peer that asks,
	// and persisted for the next start to dial. Absence is the correct answer for a peer we
	// cannot name, so a value that names nobody is refused here rather than written out.
	return narrowed != 0;
}

/**
 * Whether @p address can be the IPv6 an ed2k UDP key is derived from, on either end: a global unicast
 * IPv6, not mapped, with no interface scope. The receiver asks it of the datagram's source and the
 * sender of its own advertised address, so both agree on which addresses have a key at all.
 */
inline bool CanKeyEd2kUdpOnIPv6(const CNetworkAddress &address) noexcept
{
	return address.IsGloballyRoutableIPv6() && address.GetScopeId() == 0;
}

/**
 * Whether an inbound ed2k UDP datagram from this peer can be de-obfuscated.
 *
 * The key is MD5 over the receiver's user hash, the sender's address, MAGICVALUE_UDP and a random
 * pair, and which layout is used is chosen from the source family, never negotiated:
 *
 *  - IPv4: 23 bytes. <user hash 16><IPv4 4><magic 1><random 2>. The IPv4 field is a uint32 written
 *    in little-endian byte order (PokeUInt32), a historical quirk that breaks every existing IPv4
 *    peer if it is "corrected".
 *  - IPv6: 35 bytes. <user hash 16><IPv6 16><magic 1><random 2>, the 16 address bytes in network
 *    order. This is emule-qt's ipv6-spec.md 3.4 layout and leaves IPv4 bit-identical. The magic
 *    byte sits at offset 32, not 20, because it follows the address. eMuleAI v1.6 writes it at 20
 *    and then copies the 16 address bytes over 16 to 31 (EncryptedDatagramSocket.cpp:227 and :338),
 *    so the magic is clobbered and byte 32 is never written at all, putting a byte of stack in the
 *    key: that end cannot reproduce its own key, let alone agree with a conforming one.
 *
 * Decryption implements both: CEncryptedDatagramSocket::DecryptReceivedClient() takes the source
 * address, keys it with the layout of its family, and for IPv6 tries only the ed2k key -- Kad is
 * IPv4 by design. The two layouts cannot be probed for, since both are valid key material and a
 * wrong guess decrypts garbage that fails the magic-value check, so the family decides.
 *
 * The receiver keys on the datagram source. That is only a key the sender can reproduce when the
 * source is an address the sender can name for itself, so only a global unicast IPv6 address
 * qualifies: loopback, link-local, unique-local, documentation, multicast and any scoped address
 * name nobody the sender could have keyed on, and deriving a key from one would fail the
 * magic-value check and be handled as junk with nothing recording why. Ingress normalisation has
 * already turned a mapped IPv4 sender into plain IPv4, and a mapped address is keyed on its IPv4
 * here too, so the receiver never picks the 35-byte layout for a peer that keyed on 4 bytes.
 *
 * This reports what decryption can do. Encrypting towards an IPv6 peer is a separate question the
 * send path answers: it keys on our own advertised address (CanKeyEd2kUdpOnIPv6()), not the peer's.
 */
inline bool SupportsEd2kUdpObfuscation(const CNetworkAddress &address) noexcept
{
	if (HasEd2kWireForm(address)) {
		return true;
	}
	return CanKeyEd2kUdpOnIPv6(address);
}

//! The ed2k UDP key material: MD5 is taken over exactly these many bytes.
inline constexpr std::size_t kEd2kUdpKeyIPv4Size = 23;
inline constexpr std::size_t kEd2kUdpKeyIPv6Size = 35;
//! MAGICVALUE_UDP, the byte that follows the address in both layouts.
inline constexpr std::uint8_t kEd2kUdpKeyMagic = 91;

/**
 * The 23 bytes the ed2k UDP key is derived from for an IPv4 peer: <user hash 16><IPv4 4>
 * <magic 1><random 2>.
 *
 * @param ip The IPv4 in the convention of the datagram's source, written as a little-endian uint32
 *           exactly as PokeUInt32() does on every host.
 * @param randomKeyPart The two bytes as they travel in the datagram header (offsets 1 and 2), copied
 *           raw, never reordered.
 */
inline std::array<std::uint8_t, kEd2kUdpKeyIPv4Size> BuildEd2kUdpKeyDataIPv4(
	const std::uint8_t *userHash, std::uint32_t ip, const std::uint8_t *randomKeyPart) noexcept
{
	std::array<std::uint8_t, kEd2kUdpKeyIPv4Size> keyData{};
	std::memcpy(keyData.data(), userHash, 16);
	for (std::size_t i = 0; i < 4; ++i) {
		keyData[16 + i] = static_cast<std::uint8_t>((ip >> (8 * i)) & 0xFF);
	}
	keyData[20] = kEd2kUdpKeyMagic;
	std::memcpy(keyData.data() + 21, randomKeyPart, 2);
	return keyData;
}

/**
 * The 35 bytes the ed2k UDP key is derived from for an IPv6 peer: <user hash 16><IPv6 16>
 * <magic 1><random 2>, the address in network order. See SupportsEd2kUdpObfuscation().
 *
 * @return False, with @p out untouched, unless @p address is a global unicast IPv6 address with no
 *         interface scope: no key is derived from a link-local, loopback or otherwise unnameable
 *         source, and a mapped IPv4 never takes this layout.
 */
inline bool BuildEd2kUdpKeyDataIPv6(const std::uint8_t *userHash,
	const CNetworkAddress &address,
	const std::uint8_t *randomKeyPart,
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> &out) noexcept
{
	if (!CanKeyEd2kUdpOnIPv6(address)) {
		return false;
	}
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> keyData{};
	std::memcpy(keyData.data(), userHash, 16);
	if (!address.ToIPv6Bytes(keyData.data() + 16)) {
		return false;
	}
	keyData[32] = kEd2kUdpKeyMagic;
	std::memcpy(keyData.data() + 33, randomKeyPart, 2);
	out = keyData;
	return true;
}

/** How far an inbound datagram from a given peer can be routed. */
enum class EUdpRoute
{
	//! Not a usable endpoint: absent/unspecified address, or zero port.
	Reject,
	//! Full service. Everything ed2k and Kad can do for a 32-bit peer.
	Ed2kAndKad,
	//! ed2k only. Kad keeps its documented IPv4 interface.
	Ed2kOnly
};

/** A UDP peer's address and advertised or observed UDP port. */
struct UdpEndpoint
{
	CNetworkAddress address;
	std::uint16_t port = 0;
};

/**
 * Classifies an inbound datagram's endpoint for future call sites.
 *
 * Kad retains its IPv4 conversion boundary; native IPv6 can only select the ed2k route.
 *
 * Reject does not distinguish absent from unspecified: the caller holds the address and can say
 * which in its log, exactly as CMuleUDPSocket already does.
 */
inline EUdpRoute ClassifyUdpPeer(const UdpEndpoint &endpoint) noexcept
{
	const CNetworkAddress address = IndexKey(endpoint.address);
	if (endpoint.port == 0 || address.IsAbsent() || address.IsUnspecified()) {
		return EUdpRoute::Reject;
	}
	// Kad is IPv4 by design, so it is conditioned on the 32-bit wire form itself and not on
	// SupportsEd2kUdpObfuscation(), which now also accepts a global IPv6 source.
	return HasEd2kWireForm(address) ? EUdpRoute::Ed2kAndKad : EUdpRoute::Ed2kOnly;
}

/**
 * Whether a client's advertised UDP port names it as the sender of a datagram that arrived from @p
 * source, comparing both the address and UDP port.
 *
 * A peer advertises two ports and they are not the same number: the ed2k TCP port it accepts
 * connections on, and the UDP port it accepts datagrams on. A lookup that identifies the sender of
 * a datagram by the first of those matches nothing at all in the field, and does so silently -- it
 * looks exactly like "we do not know this peer", which is also the honest answer for a stranger.
 * Naming the port dimension in one predicate is what keeps the two apart at the call sites.
 *
 * Zero on either side is @b unknown, not a port, and never matches. A client we know by address
 * carries a zero UDP port when it never advertised one, and treating that as a value to compare
 * would make every such client a candidate for a datagram whose source port is also zero. Behind a
 * carrier NAT one address is many peers, so that match would name an arbitrary one of them -- and
 * the rendezvous relay vouches for whoever this lookup returns. It fails closed instead, which
 * costs nothing: a peer that advertised no UDP port could not have been matched by an exact
 * comparison either.
 */
inline bool MatchesUdpSource(const UdpEndpoint &advertised, const UdpEndpoint &source) noexcept
{
	return ClassifyUdpPeer(advertised) != EUdpRoute::Reject &&
	       ClassifyUdpPeer(source) != EUdpRoute::Reject && advertised.port == source.port &&
	       IndexKey(advertised.address) == IndexKey(source.address);
}

/**
 * How much of an IPv6 address a rate limit is counted against.
 *
 * A /64 is the smallest prefix an IPv6 subscriber is normally delegated, so it is the smallest unit
 * that behaves like "one customer". Larger aggregation (/56, /48) would put unrelated subscribers
 * of one provider in a single bucket, where one of them could exhaust the budget for the others.
 * The eMuleQt /128 alternative is consciously rejected: rotating addresses within a delegated /64
 * would evade per-host accounting. This /64 policy is accounting only, never identity, index, ban
 * or routing policy.
 *
 * It applies to globally routable addresses only, because those are the ones a subscriber is
 * delegated. See RateLimitScope() for what the rest are counted against and why.
 */
constexpr unsigned kIPv6RateLimitPrefixBits = 64;

//! How long one callback request from a scope throttles the next; also the list's eviction age.
constexpr std::uint64_t kCallbackRequestThrottleMs = 3 * 60 * 1000;

/**
 * The address a per-peer rate limit is counted against.
 *
 * IPv4 counts per address, which is what the 32-bit throttles did, so an IPv4 peer's budget is
 * unchanged. IPv6 counts per /64.
 *
 * That asymmetry is the whole decision. An IPv4 address is roughly a host, so per-address is per-
 * host. An IPv6 /128 is not: a subscriber delegated a /64 can source every request from a fresh
 * address, so a per-/128 limit counts to one forever and throttles nothing at all. Applying the
 * IPv4 shape unchanged would therefore have been the same as removing the limit for IPv6.
 *
 * A mapped IPv4 address shares the IPv4 budget -- a peer must not double its allowance by
 * respelling its address -- and absence has no budget, because it identifies nobody.
 */
// The scope id is dropped: a budget aggregates, where identity (IndexKey) keeps interfaces apart.
/**
 * Whether a /64 of this address names one subscriber.
 *
 * Almost everywhere it does: global unicast, unique-local and 6to4 all subnet at /64 under an
 * allocation one party holds. The exceptions are prefixes whose /64 is shared by construction, and
 * aggregating those would hand a budget meant for one customer to a whole population: every
 * link-local address on every link sits under fe80::/64, every host behind one NAT64 translator
 * under its pool, and every client of one Teredo server under a /64 built from that server's
 * address. Four aMule hosts on an IPv6-only LAN is the concrete case -- the fourth would never get
 * an upload slot. Those are counted per address instead, which is the strictest reading and cannot
 * be evaded, since there is no prefix to rotate within that anyone owns.
 *
 * Deliberately not NetworkAddress::IsGloballyRoutableIPv6(): that answers "may this be published",
 * so it also excludes documentation and unique-local space, where a /64 is a normal delegation.
 */
inline bool AggregatesAtDelegatedPrefix(const CNetworkAddress &address) noexcept
{
	static constexpr NetworkAddressPolicy::IPv6ExcludedPrefix kSharedPrefixes[] = {
		{ {}, 128, "Unspecified" },
		{ { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 }, 128, "Loopback" },
		{ {}, 96, "IPv4-compatible" },
		{ { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff }, 96, "IPv4-mapped" },
		{ { 0x00, 0x64, 0xff, 0x9b }, 96, "Well-known NAT64" },
		{ { 0x00, 0x64, 0xff, 0x9b, 0x00, 0x01 }, 48, "Local-use NAT64" },
		// The first 64 bits carry the Teredo server's address, so one /64 is one
		// server's whole client population.
		{ { 0x20, 0x01, 0x00, 0x00 }, 32, "Teredo" },
		{ { 0xfe, 0x80 }, 10, "Link-local" },
		{ { 0xfe, 0xc0 }, 10, "Deprecated site-local" },
		{ { 0xff }, 8, "Multicast" }
	};
	if (!address.IsIPv6()) {
		return false;
	}
	for (const auto &prefix : kSharedPrefixes) {
		if (NetworkAddressPolicy::MatchesPrefix(address.GetOctets(), prefix)) {
			return false;
		}
	}
	return true;
}

inline CNetworkAddress RateLimitScope(const CNetworkAddress &address)
{
	const CNetworkAddress unmapped = address.Unmapped();
	if (!unmapped.IsIPv6()) {
		// IPv4, or absent. Either way this is already the scope.
		return unmapped;
	}
	if (!AggregatesAtDelegatedPrefix(unmapped)) {
		return unmapped;
	}
	return unmapped.TruncatedToPrefix(kIPv6RateLimitPrefixBits);
}

/**
 * Contact admission supports every present, non-unspecified address family. Absence retains legacy
 * LowID/server-ID handling; it is not fabricated IPv4 zero.
 */
inline bool CanCheckContactAddress(const CNetworkAddress &address) noexcept
{
	return address.IsAbsent() || (address.IsPresent() && !IndexKey(address).IsUnspecified());
}

/**
 * The address an outbound contact is filtered and ban-checked at, from the canonical user
 * address. A HighID peer not yet greeted is reached at its connect address. Absent means no check
 * can run yet (LowID, reached by callback), and the contact must not be treated as filtered.
 */
inline CNetworkAddress ContactCheckAddress(const CNetworkAddress &userAddress,
	const CNetworkAddress &connectAddress,
	bool hasLowID,
	std::uint32_t userIDNetworkOrder) noexcept
{
	if (userAddress.IsPresent() || hasLowID) {
		return userAddress;
	}
	if (connectAddress.IsPresent()) {
		return connectAddress;
	}
	return CNetworkAddress::FromIPv4NetworkOrderOrAbsent(userIDNetworkOrder);
}

/** Callback wire formats remain IPv4-only, independently of contact security support. */
inline bool CanRequestCallback(const CNetworkAddress &address) noexcept
{
	return HasEd2kWireForm(address);
}

/** An unconnected socket can only be opened when the contact has a legacy IPv4 form. */
inline bool CanOpenConnection(const CNetworkAddress &address, bool socketConnected) noexcept
{
	return socketConnected || HasEd2kWireForm(address);
}

/** TCP admission and security keying answer the same question. */
inline bool CanAdmitTcpPeer(const CNetworkAddress &address) noexcept
{
	return IsSecurityKey(address);
}

/**
 * Whether paranoid HELLO validation should reject the claimed address.
 * Native IPv6 has no 32-bit address to compare, so it is skipped; IPv4 and an absent address
 * keep the old rule. Today ProcessHelloPacket() already turns an IPv6 peer's HighID claim into
 * LowID, so this only matters once that rewrite changes.
 */
inline bool ParanoidHelloMismatch(
	const CNetworkAddress &remoteAddress, bool lowId, std::uint32_t claimedIPv4) noexcept
{
	return !lowId && !remoteAddress.IsIPv6() && remoteAddress.ToIPv4NetworkOrderOrZero() != claimedIPv4;
}

/** QUIC takes a peer of either family: an IPv4 with an ed2k wire form, or a global unicast IPv6 with
 * no scope, the same address the UDP receive side can key (CanKeyEd2kUdpOnIPv6()). No QUIC NAT-T frame
 * carries an address, so nothing here needs an IPv6 wire form. */
inline bool CanAdmitQuicPeer(const CNetworkAddress &address) noexcept
{
	return HasEd2kWireForm(address) || CanKeyEd2kUdpOnIPv6(address);
}

/** uTP takes the same peers as QUIC: its frames carry no address either, so a global unicast IPv6
 * needs no wire form, only a source the UDP receive side can key. */
inline bool CanAdmitUtpPeer(const CNetworkAddress &address) noexcept
{
	return CanAdmitQuicPeer(address);
}

/**
 * The IPv6 a NAT-T datagram to an IPv6 peer is keyed on and pinned to: our advertised IPv6 when it can
 * carry an ed2k UDP key (CanKeyEd2kUdpOnIPv6()), so a host that advertises keeps one source for TCP,
 * reasks and NAT-T; else the local IPv6 we chose (a firewalled host advertises none, and NAT-T is for
 * it); else absent. Both arguments are snapshots (GetSocketAdvertisedIPv6(), GetSocketLocalIPv6()).
 */
inline CNetworkAddress NatTSourceIPv6(const CNetworkAddress &advertised, const CNetworkAddress &chosenLocal)
{
	if (CanKeyEd2kUdpOnIPv6(advertised)) {
		return advertised;
	}
	if (CanKeyEd2kUdpOnIPv6(chosenLocal)) {
		return chosenLocal;
	}
	return CNetworkAddress::Absent();
}

/**
 * The IPv6 of ours a datagram to an IPv6 peer is keyed on and pinned to. A NAT-T datagram takes
 * NatTSourceIPv6(); any other takes the advertised IPv6 alone, since the peer matches it (a reask,
 * a queue reply) against the address it saw over TCP.
 */
inline CNetworkAddress OwnIPv6ForDatagram(
	bool natT, const CNetworkAddress &advertised, const CNetworkAddress &chosenLocal)
{
	return natT ? NatTSourceIPv6(advertised, chosenLocal) : advertised;
}

/**
 * Whether we may start a QUIC NAT-T dial (or the capability request ahead of it) to @p peer.
 *
 * One decision for every site that starts one, so they cannot disagree: the peer is one the QUIC
 * sink admits, it has a UDP port, and an IPv6 peer is dialled only while we can key our datagrams to
 * it (@p canKeyIPv6, CMuleUDPSocket::CanKeyNatTUdp()): a datagram needs a source the peer can match,
 * which NatTSourceIPv6() gives it, so with neither an advertised nor a chosen IPv6 it is not dialled.
 * @p canKeyIPv6 is not read for an IPv4 peer.
 */
inline bool CanDialQuic(const CNetworkAddress &peer, std::uint16_t udpPort, bool canKeyIPv6) noexcept
{
	return CanAdmitQuicPeer(peer) && udpPort != 0 && (!peer.Unmapped().IsIPv6() || canKeyIPv6);
}

/** What the admission of a NAT-T dial reads. Only the facts of the peer's own family are set. */
struct NatTDialAdmission
{
	//! IPv6: a transport registry (QUIC or uTP) expects this endpoint, or a moved port of its address.
	bool transportExpectsPeer = false;
	//! IPv4: a rendezvous named this address within the last 3 min.
	bool ipv4Rendezvous = false;
	//! IPv4: our own NAT callback request still waits for its dial.
	bool callbackWindow = false;
	//! IPv4: a type 6 record of ours that invites a direct dial may still be stored.
	bool inviteWindow = false;
};

/**
 * Who may open a uTP or QUIC stream to us.
 *
 * A native IPv6 is admitted only by a live QUIC-registry expectation: the callback and invite windows
 * exist because someone invited a dial to our IPv4, so they must not admit an IPv6 nobody invited.
 * An IPv4 (a mapped one included) is admitted by its rendezvous record, either window, or our own
 * type 6 record, which @p kadType6 answers only when none of the others did.
 */
template <typename Type6Answer>
inline bool AdmitsNatTDialPeer(
	const CNetworkAddress &address, const NatTDialAdmission &facts, Type6Answer &&kadType6)
{
	if (address.Unmapped().IsIPv6()) {
		return facts.transportExpectsPeer;
	}
	return facts.ipv4Rendezvous || facts.callbackWindow || facts.inviteWindow || kadType6();
}

/** Whether an OP_UDPRESERVEDPROT2 frame type may be delivered from a native IPv6 source: the QUIC
 * frames, the uTP frame, the key frame, and the IPv6 handoff (0x11), which names our endpoint back to
 * us. FAILED and any unknown type stay IPv4-only. */
inline bool MayDeliverReservedProt2FromIPv6(std::uint8_t frameType) noexcept
{
	return frameType == OP_NATT_FRAME_QUIC || frameType == OP_NATT_FRAME_UTP ||
	       frameType == OP_NATT_FRAME_CAPS || frameType == OP_NATT_FRAME_CAPS_ACK ||
	       frameType == OP_NATT_FRAME_KEY || frameType == OP_NATT_FRAME_IPV6HANDOFF;
}

/** Production callback throttle seam; the exact three-minute boundary remains allowed. */
inline bool IsCallbackRequestThrottled(
	const CNetworkAddress &address, const CNetworkAddress &previous, std::uint64_t elapsed) noexcept
{
	return IsSecurityKey(address) && IsSecurityKey(previous) &&
	       RateLimitScope(address) == RateLimitScope(previous) && elapsed < kCallbackRequestThrottleMs;
}

/**
 * Whether this address alone establishes that the peer accepts inbound connections.
 *
 * Answers only for native IPv6, and only for globally routable addresses.
 *
 * LowID is an IPv4 concept: it is inferred from the ed2k ID a server issued, and it means "behind
 * something that will not accept an inbound connection". An IPv6 peer has no ed2k ID, so the ID
 * carries no information about it -- and a peer whose ID field is zero would otherwise be read as
 * firewalled and sent down the callback path, which for an IPv6 peer cannot work: the callback goes
 * through an ed2k server or a Kad buddy, both of which speak 32-bit addresses.
 *
 * A link-local, unique-local, loopback or unspecified address proves nothing -- aMule cannot dial
 * it from here -- so those keep the existing rule rather than overriding it.
 */
inline bool IsDirectlyReachable(const CNetworkAddress &address) noexcept
{
	return address.IsGloballyRoutableIPv6();
}

/**
 * Whether an address arriving in a wire tag may be kept as a peer's identity.
 *
 * A tag carries sixteen bytes and no scope id; the same peer seen from a socket carries one. So a
 * link-local peer is fe80::1 here and fe80::1%3 there -- two identities for one peer, with nothing
 * at this edge able to reconcile them. Dropping the scope from IndexKey() is not the alternative:
 * fe80::1%3 and fe80::1%9 are different peers on different interfaces, and merging them would be
 * worse than splitting one.
 *
 * Global routability answers it: loopback, NAT64 and the unspecified address cannot name a peer
 * across hosts either. Unique-local is the one excluded on the other ground -- a ULA is globally
 * unique by construction and names a peer fine, but nothing here can dial one, and whether the
 * dual-stack change serves site-local peers is a decision for it. Absence is honest until then.
 *
 * Same body as IsDirectlyReachable() above by choice rather than coincidence: this adopts the
 * stricter of the two rules. Loosening one is not a reason to loosen the other.
 */
inline bool IsUsableTagIdentity(const CNetworkAddress &address) noexcept
{
	return address.IsGloballyRoutableIPv6();
}

/**
 * Decode eMuleAI's OP_CHANGE_CLIENT_IP payload.
 *
 * The opcode carries exactly sixteen IPv6 octets. A peer may gain IPv6 after its hello, so this
 * can be its first IPv6 announcement. Returning absence on every invalid form lets the caller
 * leave the retained advertised address untouched; it must not turn a malformed update into an
 * IPv4 identity or a new peer record.
 */
inline CNetworkAddress DecodeChangeClientIPv6(const std::uint8_t *bytes, std::size_t size) noexcept
{
	if (bytes == nullptr || size != CNetworkAddress::OCTET_COUNT) {
		return CNetworkAddress::Absent();
	}
	const CNetworkAddress address = CNetworkAddress::FromIPv6Bytes(bytes);
	return IsUsableTagIdentity(address) ? address : CNetworkAddress::Absent();
}

/**
 * The source address for an outbound IPv6 connection to @a target, or absence for the system's
 * choice.
 *
 * The system prefers a temporary address (RFC 6724 rule 7), so while we advertise a stable one a
 * peer would see our hello claim one address and the socket another, which expires within a day.
 * Leaving from the advertised address keeps the two the same. With nothing advertised the temporary
 * address keeps its privacy role, and a peer that is not global is reached in another scope.
 */
inline CNetworkAddress OutboundIPv6Source(
	const CNetworkAddress &advertised, const CNetworkAddress &target) noexcept
{
	if (!advertised.IsGloballyRoutableIPv6() || !target.IsGloballyRoutableIPv6()) {
		return CNetworkAddress::Absent();
	}
	return advertised;
}

/**
 * Whether a hello that arrived over native IPv6 keeps the IPv4 identity a known peer already has.
 *
 * A peer leaves from a temporary IPv6 address (RFC 6724 rule 7), which a firewall usually closes to
 * inbound dials and which expires within a day. Taking it as the peer's address would turn a
 * HighID into ID 0 behind an address nobody can dial, so the source dies although its IPv4 works.
 */
inline bool KeepsIPv4IdentityOnIPv6Hello(const CNetworkAddress &known, const CNetworkAddress &socketPeer)
{
	return known.Unmapped().IsIPv4() && socketPeer.IsIPv6() && !socketPeer.IsIPv4Mapped();
}

/**
 * The native IPv6 a peer said hello from while it keeps another identity: an IPv4 one
 * (KeepsIPv4IdentityOnIPv6Hello()), or the one we dialled its advertised IPv6 for. That peer now
 * answers there, and the hello proved it as the identity was proved. Absent when the hello came
 * from the identity itself or not over native IPv6.
 */
inline CNetworkAddress HelloIPv6Alias(const CNetworkAddress &identity, const CNetworkAddress &socketPeer)
{
	const CNetworkAddress peer = IndexKey(socketPeer);
	if (!peer.IsIPv6() || !IsIndexable(peer) || peer == IndexKey(identity)) {
		return CNetworkAddress::Absent();
	}
	return peer;
}

/**
 * The address of a known peer that a UDP datagram from @p source names: its identity, else its
 * HelloIPv6Alias(), else Absent. The identity is tried first, so an alias never takes a datagram
 * from a peer matched by its own address.
 */
inline CNetworkAddress MatchUdpSource(
	const CNetworkAddress &source, const CNetworkAddress &identity, const CNetworkAddress &alias)
{
	if (!IsIndexable(source)) {
		return CNetworkAddress::Absent();
	}
	if (IsIndexable(identity) && IndexKey(source) == IndexKey(identity)) {
		return identity;
	}
	if (IsIndexable(alias) && IndexKey(source) == IndexKey(alias)) {
		return alias;
	}
	return CNetworkAddress::Absent();
}

/**
 * Whether a UDP reask to this peer can go over either family: a peer with a HelloIPv6Alias(), while we
 * have an IPv6 to send from, whose IPv4 may not take the reask (@p ipv4Doubtful): a LowID, or a peer
 * whose last hello came over IPv6. Another HighID keeps its IPv4 reask.
 */
inline bool HasReaskFamilyChoice(const CNetworkAddress &alias, bool ipv4Doubtful, bool haveLocalIPv6)
{
	return ipv4Doubtful && haveLocalIPv6 && IsIndexable(alias);
}

/**
 * Where a UDP reask goes. A LowID's IPv4 takes unsolicited UDP only behind a full-cone NAT, and its
 * IPv6 only where the firewall lets UDP in (a pinhole may open TCP alone), so a peer with a choice
 * is reasked at its alias unless the last reask there went unanswered.
 */
inline CNetworkAddress UdpReaskTarget(
	const CNetworkAddress &connect, const CNetworkAddress &alias, bool hasChoice, bool preferIPv4)
{
	return hasChoice && !preferIPv4 ? alias : connect;
}

/** Our address on the last hello with a peer, as the peer saw it. No hello yet: both empty. */
struct HelloOwnAddress
{
	bool overIPv6 = false;
	//! Absent when we cannot tell: an IPv6 connection the peer opened, or ours with no pinned source.
	CNetworkAddress own;
};

/**
 * Our address on a hello over @p overIPv6: our public IPv4, or the IPv6 our own dial to @p dialled
 * left from (OutboundIPv6Source()).
 */
inline HelloOwnAddress OwnAddressAtHello(bool overIPv6,
	bool weDialled,
	const CNetworkAddress &publicIPv4,
	const CNetworkAddress &advertised,
	const CNetworkAddress &dialled)
{
	HelloOwnAddress hello;
	hello.overIPv6 = overIPv6;
	if (!overIPv6) {
		hello.own = publicIPv4;
	} else if (weDialled) {
		hello.own = OutboundIPv6Source(advertised, dialled);
	}
	return hello;
}

/**
 * Whether the uploader cannot match a reask from our address @p from over @p overIPv6. It keeps the
 * address of our last hello in that family, as identity over IPv4 and as identity or alias over
 * IPv6, so another address there is unknown to it.
 */
inline bool IsStaleReaskSource(const HelloOwnAddress &hello, bool overIPv6, const CNetworkAddress &from)
{
	return hello.own.IsPresent() && hello.overIPv6 == overIPv6 && from.IsPresent() &&
	       IndexKey(from) != IndexKey(hello.own);
}

/** What PlanUdpReask() decides from. */
struct UdpReaskFacts
{
	//! The source's UDP port is known and no TCP connection is up.
	bool canReaskDirect = true;
	CNetworkAddress connect;
	CNetworkAddress alias;
	bool lowId = false;
	bool haveLocalIPv6 = false;
	//! The last reask with a family choice went unanswered at the alias.
	bool preferIPv4 = false;
	//! CamuleApp::IsFirewalled(): LowID on the server, and Kad firewalled or off.
	bool firewalled = false;
	//! GetSocketAdvertisedIPv6(): our TCP dials and reasks to IPv6 leave from it.
	CNetworkAddress advertised;
	//! Our public IPv4, absent when unknown.
	CNetworkAddress ownIPv4;
	HelloOwnAddress hello;
	//! A LowID source with a valid Kad buddy, which takes OP_REASKCALLBACKUDP for it.
	bool hasBuddy = false;
	//! The source's hello said Kad found its UDP open (SupportsDirectUDPCallback()), at the UDP port
	//! we reask: a NAT that changed the port maps nothing at the one the hello gave.
	bool udpOpen = false;
	//! !CamuleApp::IsFirewalledKadUDP(): Kad found our UDP open. `firewalled` is about TCP.
	bool ourUdpOpen = false;
};

/** Where a reask goes. None and Skip leave the source to its TCP ask. */
enum class EReaskRoute
{
	None,
	Direct,
	//! OP_REASKCALLBACKUDP to the source's Kad buddy.
	Buddy,
	//! It would leave from an address that changed since the last hello.
	Skip,
};

/** Where a reask goes (@p route), and the direct reask that PlanDirectUdpReask() plans. */
struct UdpReaskPlan
{
	EReaskRoute route = EReaskRoute::None;
	bool direct = false;
	CNetworkAddress target;
	//! HasReaskFamilyChoice(): an unanswered reask switches the family.
	bool hadFamilyChoice = false;
	bool toAlias = false;
	//! No direct reask: it would leave from an address that changed since the last hello.
	bool stale = false;
	//! A reask through the buddy, which relays our IPv4, would be stale too.
	bool buddyStale = false;
};

/**
 * Whether a LowID source may be reasked through its Kad buddy. Not one we know over IPv6 (an alias,
 * or an IPv6 identity): it knows us by our IPv6 too, but matches a relayed reask by the IPv4 its
 * buddy saw us at, so it could never answer one.
 */
inline bool MayReaskThroughBuddy(const CNetworkAddress &connect, const CNetworkAddress &alias)
{
	return !IsIndexable(alias) && !connect.Unmapped().IsIPv6();
}

/**
 * Whether the reask goes to the source's Kad buddy and not to the source: a LowID source with a
 * buddy MayReaskThroughBuddy() allows, since its NAT drops a datagram it did not ask for. Not without
 * the source's UDP port or while TCP is connected, as for a direct reask. This is eMule's rule, with
 * two differences. While we are not firewalled, a source whose UDP Kad found open is reasked
 * directly. While we are firewalled, eMule sends no reask; we keep the buddy route when Kad found
 * our UDP open, since the source answers to the address the buddy saw us at, which only an open UDP
 * port takes.
 */
inline bool ReasksLowIdThroughBuddy(const UdpReaskFacts &facts)
{
	return facts.canReaskDirect && facts.lowId && facts.hasBuddy &&
	       MayReaskThroughBuddy(facts.connect, facts.alias) &&
	       (facts.firewalled ? facts.ourUdpOpen : !facts.udpOpen);
}

/**
 * Whether no reask goes, though one would (@p throughBuddy: ReasksLowIdThroughBuddy()): it would
 * leave from an address that changed since the last hello.
 */
inline bool SkipsStaleReask(const UdpReaskPlan &plan, bool throughBuddy)
{
	return !plan.direct && (plan.stale || (throughBuddy && plan.buddyStale));
}

/** Whether a reask goes through the source's Kad buddy: only when none goes direct or is skipped. */
inline bool ReasksThroughBuddy(const UdpReaskPlan &plan, bool throughBuddy)
{
	return !plan.direct && !SkipsStaleReask(plan, throughBuddy) && throughBuddy;
}

/**
 * While we are firewalled, no direct reask goes to a source's IPv4: behind a NAT, CGNAT above all,
 * the uploader may not tell our reask from another user's at our address, since it reads the
 * port only among several clients there. Our advertised IPv6 is ours alone, and the reask opens
 * our firewall for the answer, so the source's IPv6 (its alias, else its identity) is still reasked.
 * Not through its buddy: the source matches a relayed reask by the IPv4 the buddy saw us at, and
 * it knows us by the IPv6 our TCP came from.
 * A source ReasksLowIdThroughBuddy() names gets no direct reask.
 * In every case, no reask leaves from an address the uploader cannot know (IsStaleReaskSource()).
 */
inline UdpReaskPlan PlanDirectUdpReask(const UdpReaskFacts &facts)
{
	UdpReaskPlan plan;
	plan.buddyStale = IsStaleReaskSource(facts.hello, false, facts.ownIPv4);
	if (!facts.canReaskDirect || ReasksLowIdThroughBuddy(facts)) {
		return plan;
	}
	if (!facts.firewalled) {
		const bool ipv4Doubtful = facts.lowId || facts.hello.overIPv6;
		plan.hadFamilyChoice = HasReaskFamilyChoice(facts.alias, ipv4Doubtful, facts.haveLocalIPv6);
		plan.target =
			UdpReaskTarget(facts.connect, facts.alias, plan.hadFamilyChoice, facts.preferIPv4);
		plan.toAlias = plan.hadFamilyChoice && !facts.preferIPv4;
	} else if (CanKeyEd2kUdpOnIPv6(facts.advertised)) {
		if (CanKeyEd2kUdpOnIPv6(facts.alias)) {
			plan.target = facts.alias;
			plan.toAlias = true;
		} else if (CanKeyEd2kUdpOnIPv6(facts.connect.Unmapped())) {
			plan.target = facts.connect.Unmapped();
		}
	}
	if (plan.target.IsPresent()) {
		const bool overIPv6 = !plan.target.Unmapped().IsIPv4();
		if (IsStaleReaskSource(facts.hello, overIPv6, overIPv6 ? facts.advertised : facts.ownIPv4)) {
			UdpReaskPlan stale;
			stale.stale = true;
			stale.buddyStale = plan.buddyStale;
			return stale;
		}
	}
	plan.direct = plan.target.IsPresent();
	return plan;
}

/** The whole reask: PlanDirectUdpReask(), and its route, the buddy included. */
inline UdpReaskPlan PlanUdpReask(const UdpReaskFacts &facts)
{
	UdpReaskPlan plan = PlanDirectUdpReask(facts);
	const bool throughBuddy = ReasksLowIdThroughBuddy(facts);
	if (plan.direct) {
		plan.route = EReaskRoute::Direct;
	} else if (SkipsStaleReask(plan, throughBuddy)) {
		plan.route = EReaskRoute::Skip;
	} else if (ReasksThroughBuddy(plan, throughBuddy)) {
		plan.route = EReaskRoute::Buddy;
	}
	return plan;
}

/** A UDP reask awaiting its answer, and the family the next one prefers. */
struct PendingReask
{
	bool pending = false;
	//! The last reask with a family choice went unanswered at the alias: the next goes to the IPv4.
	bool preferIPv4 = false;
	//! The pending reask could have gone over either family, so a miss switches it.
	bool hadFamilyChoice = false;
	//! The pending reask went to the hello IPv6 alias.
	bool toAlias = false;
};

/** A reply or a TCP ask: the state it leaves, and what the caller does. */
struct ReaskStep
{
	PendingReask state;
	//! The reply answers the reask, which ends.
	bool answer = false;
	//! The next reask goes to the other family.
	bool switchedFamily = false;
};

/**
 * A reask that went as @p plan says (any route but None): it waits for an answer or the TCP ask. A
 * skipped one waits too, so it is not planned again every tick.
 */
inline PendingReask AfterReask(PendingReask state, const UdpReaskPlan &plan)
{
	if (plan.route == EReaskRoute::None) {
		return state;
	}
	const bool direct = plan.route == EReaskRoute::Direct;
	state.pending = true;
	state.hadFamilyChoice = direct && plan.hadFamilyChoice;
	state.toAlias = direct && plan.toAlias;
	return state;
}

/** An OP_REASKACK or an OP_FILENOTFOUND: an answer. */
inline ReaskStep OnReaskAnswer(PendingReask state)
{
	state.pending = false;
	return { state, true, false };
}

/**
 * An OP_QUEUEFULL. An uploader sends it only to a reask it could not match, so it is an answer only
 * when our last ask found the queue full too (@p queueFullAtLastAsk). Else the reask left from an
 * address the uploader does not know us by, or it lost us, and the TCP ask follows. One at the alias
 * did arrive, and that TCP ask goes over IPv6, so the next reask keeps the family.
 */
inline ReaskStep OnReaskQueueFull(PendingReask state, bool queueFullAtLastAsk)
{
	if (queueFullAtLastAsk) {
		return OnReaskAnswer(state);
	}
	if (state.toAlias) {
		state.hadFamilyChoice = false;
	}
	return { state, false, false };
}

/** The TCP ask. A reask still pending went unanswered: with a family choice, the next one switches. */
inline ReaskStep OnTcpAsk(PendingReask state)
{
	const bool switched = state.pending && state.hadFamilyChoice;
	if (switched) {
		state.preferIPv4 = !state.preferIPv4;
	}
	state.pending = false;
	return { state, false, switched };
}

/**
 * The HelloIPv6Alias() a peer keeps when its identity becomes @p identity: kept while the identity
 * names the same host, dropped when the peer comes back from another address, since a new lease
 * often brings a new IPv6 prefix too. The next IPv6 hello sets it again.
 */
inline CNetworkAddress HelloIPv6AliasAfterMove(
	const CNetworkAddress &alias, const CNetworkAddress &previous, const CNetworkAddress &identity)
{
	return IndexKey(previous) == IndexKey(identity) ? alias : CNetworkAddress::Absent();
}

/** What a client knows a peer by: its identity and its HelloIPv6Alias(). */
struct PeerIdentity
{
	CNetworkAddress user;
	CNetworkAddress alias;
};

/** The identity moved to @p address, as CUpDownClient::SetUserAddress() moves it. */
inline PeerIdentity IdentityAfterMove(const PeerIdentity &known, const CNetworkAddress &address)
{
	const CNetworkAddress key = IndexKey(address);
	return { key, HelloIPv6AliasAfterMove(known.alias, known.user, key) };
}

/** IdentityAfterHello(): the identity, and whether it moved to the hello's address. */
struct HelloIdentity
{
	PeerIdentity identity;
	bool moved = false;
};

/**
 * The identity after a hello from @p socketPeer. It moves there unless the hello answers our dial of
 * the peer's advertised IPv6 (@p preserveIdentity) or KeepsIPv4IdentityOnIPv6Hello(). An IPv6 hello
 * then sets the alias, which stays until another IPv6 hello: an IPv4 one says nothing about it.
 */
inline HelloIdentity IdentityAfterHello(
	const PeerIdentity &known, const CNetworkAddress &socketPeer, bool preserveIdentity)
{
	HelloIdentity out{ known, false };
	if (!preserveIdentity && !KeepsIPv4IdentityOnIPv6Hello(known.user, socketPeer)) {
		out.identity = IdentityAfterMove(known, socketPeer);
		out.moved = true;
	}
	const CNetworkAddress alias = HelloIPv6Alias(out.identity.user, socketPeer);
	if (alias.IsPresent()) {
		out.identity.alias = alias;
	}
	return out;
}

/**
 * Where a peer's user hash is tracked and checked for a change.
 *
 * Its identity, unless that is an address no hello has come from: an IPv4 a source took from a
 * fallback route, kept by an IPv6 hello. A hash tracked there could get the host behind that IPv4
 * banned for a hash change it never made, so the live socket's address is used instead.
 */
inline CNetworkAddress TrackingAddress(
	const CNetworkAddress &userAddress, const CNetworkAddress &socketPeer, bool identityUnproven)
{
	if (!identityUnproven) {
		return userAddress;
	}
	// Without a socket nothing is known that a hello proved: nothing is tracked.
	return socketPeer.IsPresent() ? IndexKey(socketPeer) : CNetworkAddress::Absent();
}

/**
 * The address a verdict on a peer's conduct lands on: a ban, a corruption charge, an AICH vote.
 *
 * While connected it is the live socket's peer, because an IPv6 hello can keep an IPv4 identity it
 * never proved, and the blame must not reach the host behind that identity.
 */
inline CNetworkAddress ConductAddress(
	const CNetworkAddress &socketPeer, const CNetworkAddress &userAddress, bool identityUnproven = false)
{
	if (socketPeer.IsPresent()) {
		return IndexKey(socketPeer);
	}
	// A ban must not land on an address no hello came from (TrackingAddress()).
	return identityUnproven ? CNetworkAddress::Absent() : userAddress;
}

/**
 * The IPv6 address a frontend shows for a peer: the live socket's peer when that is native IPv6,
 * else the identity when that is. An IPv6 the peer only advertised is left out, as nothing proved
 * it. The interface scope is dropped: it names an interface of this host, not of the peer.
 */
inline CNetworkAddress DisplayIPv6(const CNetworkAddress &socketPeer, const CNetworkAddress &userAddress)
{
	const auto native = [](const CNetworkAddress &address) {
		return address.IsIPv6() && !address.IsIPv4Mapped();
	};
	if (native(socketPeer)) {
		return socketPeer.WithoutScope();
	}
	return native(userAddress) ? userAddress.WithoutScope() : CNetworkAddress::Absent();
}

//! Whether one address is IPv4 (or mapped) and the other native IPv6.
inline bool IsOtherFamily(const CNetworkAddress &a, const CNetworkAddress &b) noexcept
{
	const auto native = [](const CNetworkAddress &address) {
		return address.IsIPv6() && !address.IsIPv4Mapped();
	};
	return a.IsPresent() && b.IsPresent() && native(a) != native(b);
}

/**
 * Whether @a other, the address a second connection carrying a known user hash came from, belongs to
 * the host already known at @a known: the IPv6 it advertised, or another address in the /64 of a
 * native IPv6 identity or of that advertised IPv6. Windows dials out from a temporary address that
 * differs from the stable one the peer advertises and from any earlier temporary one, so a connection
 * overlapping ours can carry a correct hash from such an address; that is not a forged hash. The
 * advertised /64 matters for a peer known by IPv4 (#1872), whose identity has no /64 to compare.
 */
inline bool IsSameHostAddress(const CNetworkAddress &known,
	const CNetworkAddress &other,
	const CNetworkAddress &advertisedIPv6) noexcept
{
	if (known.IsAbsent() || other.IsAbsent()) {
		return false;
	}
	if (other == known || (advertisedIPv6.IsPresent() && other == advertisedIPv6)) {
		return true;
	}
	const auto sameNative64 = [](const CNetworkAddress &a, const CNetworkAddress &b) {
		const auto isNativeIPv6 = [](const CNetworkAddress &address) {
			return address.IsIPv6() && !address.IsIPv4Mapped();
		};
		return isNativeIPv6(a) && isNativeIPv6(b) &&
		       a.TruncatedToPrefix(64) == b.TruncatedToPrefix(64);
	};
	return sameNative64(known, other) || sameNative64(advertisedIPv6, other);
}

//! What a hello says about the client object it arrived on.
enum class EHelloIdentity
{
	//! Nothing to decide here: the usual hash checks apply, including the hash-change ban.
	Usual,
	//! The client's own hash answered on a route no hello had proved: that route is proven now.
	Proves,
	//! Another hash answered on such a route: another host, not a hash change.
	OtherHost,
};

/**
 * A route that came from a source record, not from a hello, can lead to another host: a stale or
 * forged fallback address, or an advertised IPv6 a record named. So can the address of a client a
 * hello proved, once a NAT neighbour or a new owner of a recycled address answers there. A
 * different hash there is that host's own, so it must not be banned as a hash change, nor take
 * over this client.
 */
inline EHelloIdentity CheckHelloIdentity(bool routeUnproven, bool hadHash, bool sameHash)
{
	if (!routeUnproven || !hadHash) {
		return EHelloIdentity::Usual;
	}
	return sameHash ? EHelloIdentity::Proves : EHelloIdentity::OtherHost;
}

//! Whether a hello is checked against an unproven route. A record IPv6 counts only for the answer
//! on our own dial to it: an incoming hello did not come over that dial.
inline bool HelloRouteUnproven(bool routeUnproven, bool inbound, bool dialingRecordIPv6)
{
	return routeUnproven || (!inbound && dialingRecordIPv6);
}

//! Whether a hello clears the mark that another host answered its route: only the client's own hash
//! on our dial proves that it holds the address again. Behind a NAT it can always dial in.
inline bool ClearsOtherHostMark(EHelloIdentity identity, bool inbound)
{
	return identity == EHelloIdentity::Proves && !inbound;
}

//! Whether the answer on our own dial is checked against the client's hash, as on an unproven route.
//! Only a hash a hello proved counts: one from a source list or Kad may be stale.
inline bool ChecksDialAnswer(bool inbound, bool hashFromHello)
{
	return !inbound && hashFromHello;
}

//! Whether an incoming hello takes over the known client it matched by address or ID.
enum class EHelloAttach
{
	Attach,
	//! Another host answered the known client's unproven route: it stays a client of its own, and
	//! the known client is left as it was.
	KeepApart,
};

inline EHelloAttach DecideHelloAttach(bool knownRouteUnproven, bool bothHashesValid, bool sameHash)
{
	return knownRouteUnproven && bothHashesValid && !sameHash ? EHelloAttach::KeepApart
								  : EHelloAttach::Attach;
}

//! The addresses a ban on a peer is read and lifted under, absent where there is none: the live
//! connection, the kept identity a hello came from, and the IPv6 the peer advertises in its own
//! hello. Ban() records only the first, so a peer that advertises another host's address can get
//! only itself refused.
inline std::array<CNetworkAddress, 3> BanAddresses(const CNetworkAddress &conduct,
	const CNetworkAddress &identity,
	bool identityFromFallback,
	const CNetworkAddress &ownAdvertisedIPv6)
{
	std::array<CNetworkAddress, 3> addresses{
		conduct, CNetworkAddress::Absent(), CNetworkAddress::Absent()
	};
	// A ban on an identity no hello came from belongs to another host.
	if (identity != conduct && !identityFromFallback) {
		addresses[1] = identity;
	}
	if (ownAdvertisedIPv6 != conduct && ownAdvertisedIPv6 != addresses[1]) {
		addresses[2] = ownAdvertisedIPv6;
	}
	return addresses;
}

/**
 * The host part of a NAT-T/QUIC registry key: an ed2k-order IPv4, or a native IPv6 address.
 *
 * An IPv4-mapped IPv6 collapses to the plain IPv4, and an absent address is the old IPv4 zero, so
 * every IPv4 key compares and orders exactly as the bare 32-bit value did. Native IPv6
 * addresses all share v4 == 0 and are told apart, after it, by the address itself. The 32-bit
 * constructor is implicit on purpose: the IPv4-only callers keep passing the value they hold.
 */
class PeerIp
{
public:
	PeerIp() = default;
	PeerIp(std::uint32_t ipv4NetworkOrder) noexcept
	: m_v4(ipv4NetworkOrder)
	{
	}
	PeerIp(const CNetworkAddress &address)
	{
		const CNetworkAddress plain = IndexKey(address);
		if (plain.IsIPv4()) {
			m_v4 = plain.ToIPv4NetworkOrderOrZero();
		} else {
			m_other = plain;
		}
	}

	//! The address this key names: the IPv4 (absent for zero) or the native IPv6.
	CNetworkAddress ToNetworkAddress() const
	{
		return m_v4 != 0 ? CNetworkAddress::FromIPv4NetworkOrderOrAbsent(m_v4) : m_other;
	}

	//! The 32-bit value, zero for a native IPv6 address.
	std::uint32_t IPv4NetworkOrderOrZero() const noexcept { return m_v4; }

	//! False for what the 32-bit key called zero, and for the unspecified IPv6 address.
	bool IsUsable() const noexcept
	{
		return m_v4 != 0 || (m_other.IsPresent() && !m_other.IsUnspecified());
	}

	bool operator==(const PeerIp &other) const noexcept
	{
		return m_v4 == other.m_v4 && m_other == other.m_other;
	}
	bool operator!=(const PeerIp &other) const noexcept { return !(*this == other); }
	bool operator<(const PeerIp &other) const noexcept
	{
		return m_v4 != other.m_v4 ? m_v4 < other.m_v4 : m_other < other.m_other;
	}

private:
	std::uint32_t m_v4 = 0;
	CNetworkAddress m_other;
};

//! How long an endpoint a rendezvous named stays expected: its punch schedule and the key frames it
//! may announce end then. A uTP dial takes a moved port for as long, from its own start.
constexpr std::uint64_t kRendezvousEndpointTtlMs = 30'000;

//! The one element of [@a first, @a last) that @a atAddress picks, or @a last when it picks none or
//! several. A NAT may move a peer's source port, but with two entries at the address another port
//! could be either peer.
template <typename Iterator, typename AtAddress>
Iterator FindOnlyAtAddress(Iterator first, Iterator last, AtAddress atAddress)
{
	Iterator only = last;
	for (; first != last; ++first) {
		if (!atAddress(*first)) {
			continue;
		}
		if (only != last) {
			return last;
		}
		only = first;
	}
	return only;
}

} // namespace PeerAddressing

#endif // PEERADDRESSING_H
// File_checked_for_headers
