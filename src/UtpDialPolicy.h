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

#ifndef UTP_DIAL_POLICY_H
#define UTP_DIAL_POLICY_H

#include "NatPortMove.h"    // Needed for CNatPortMoveLimiter
#include "PeerAddressing.h" // Needed for kRendezvousEndpointTtlMs, PeerIp

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

// Preserve the TCP/callback/buddy/refusal path unless direct uTP is eligible.
// This policy does not replace security checks or authorize NAT rendezvous.
enum class EUtpDialDecision
{
	PreserveLegacy,
	TryUtp
};

struct SUtpDialFacts
{
	bool peerSupportsUtp = false;
	bool localOutboundService = false;
	bool proxyEnabled = false;
	bool routableEndpoint = false;
	// UtpDialObfuscationSatisfied().
	bool obfuscationSatisfied = false;
	// ed2k-server vouched for this LowID peer's endpoint via OP_LOWID_HOLEPUNCH_INFO. A HighID
	// peer is always dialled over TCP: it can take TCP, and TCP is faster.
	bool serverVouchedLowId = false;
};

inline EUtpDialDecision DecideUtpDial(const SUtpDialFacts &facts)
{
	return facts.peerSupportsUtp && facts.localOutboundService && facts.serverVouchedLowId &&
			       !facts.proxyEnabled && facts.routableEndpoint && facts.obfuscationSatisfied
		       ? EUtpDialDecision::TryUtp
		       : EUtpDialDecision::PreserveLegacy;
}

// The stream handshake never runs over a transport, so only the frames can obfuscate the stream,
// and their key needs the IP the peer sees us at. Without one, the stream goes plain, unless either
// side requires obfuscation.
inline bool UtpDialObfuscationSatisfied(bool framesObfuscated, bool eitherRequires)
{
	return framesObfuscated || !eitherRequires;
}

// Whether a dial address can be reached: a global IPv6 on its own, an IPv4 once @a goodIPv4 (the
// caller's IsGoodIP() with the LAN filter) says so. An IPv4-mapped IPv6 (::ffff:a.b.c.d, as from a
// dual-stack listen socket) is an IPv4 peer and is judged by its IPv4, as GetConnectIP() narrowed
// it before. Anything else, including an absent address, is not dialled.
template <typename GoodIPv4>
inline bool IsRoutableUtpPeer(const CNetworkAddress &address, GoodIPv4 &&goodIPv4)
{
	const CNetworkAddress peer = address.Unmapped();
	if (peer.IsIPv6()) {
		return peer.IsGloballyRoutableIPv6();
	}
	return peer.IsIPv4() && goodIPv4(peer.ToIPv4NetworkOrderOrZero());
}

// Whether a uTP dial may start to this address' family: anything but a native IPv6 always, a native
// IPv6 only when @a utpOverIPv6 (NatRendezvous::NatTTransportsOverIPv6() names uTP). A peer without
// this support refuses uTP frames from IPv6, so the dial would wait out its timeout before QUIC.
inline bool MayDialUtpOverFamily(const CNetworkAddress &address, bool utpOverIPv6)
{
	return utpOverIPv6 || !address.Unmapped().IsIPv6();
}

// A NAT-T rendezvous uTP dial. The dial, the transport order and the CAPS holdoff all decide on
// these facts, so none counts on a uTP dial that the dial refuses. @a routableEndpoint: a UDP port
// and an address the peer can be reached at: a good IPv4, or a globally routable IPv6.
inline SUtpDialFacts NatTUtpDialFacts(
	bool canSend, bool proxyEnabled, bool routableEndpoint, bool framesObfuscated, bool eitherRequires)
{
	SUtpDialFacts facts;
	facts.peerSupportsUtp = true;
	facts.localOutboundService = canSend;
	facts.proxyEnabled = proxyEnabled;
	facts.routableEndpoint = routableEndpoint;
	facts.obfuscationSatisfied = UtpDialObfuscationSatisfied(framesObfuscated, eitherRequires);
	facts.serverVouchedLowId = true;
	return facts;
}

struct SUtpIncomingSynWinner
{
	void Select(std::uint32_t peerToken)
	{
		m_selected = true;
		m_peerToken = peerToken;
	}

	bool Consume(std::uint32_t peerToken)
	{
		const bool matches = m_selected && m_peerToken == peerToken;
		Clear();
		return matches;
	}

	std::uint32_t Take()
	{
		const std::uint32_t peerToken = m_selected ? m_peerToken : 0;
		Clear();
		return peerToken;
	}

	void Clear()
	{
		m_selected = false;
		m_peerToken = 0;
	}

private:
	bool m_selected = false;
	std::uint32_t m_peerToken = 0;
};

inline bool ConsumeUtpFileRequestRetry(bool &fileRequestLost, bool downloadAsking)
{
	if (!fileRequestLost) {
		return false;
	}
	fileRequestLost = false;
	return downloadAsking;
}

template <typename SendFileRequest>
inline bool RetryFileRequestAfterUtpSocketSwap(
	bool &fileRequestLost, bool downloadAsking, SendFileRequest &&sendFileRequest)
{
	if (!ConsumeUtpFileRequestRetry(fileRequestLost, downloadAsking)) {
		return false;
	}
	sendFileRequest();
	return true;
}

//! The simultaneous-open endpoints stay IPv4 (SUtpEndpoint, UtpOrderAddress, SUtpSynTieBreakFacts): a
//! native IPv6 peer is address 0 here, which orders nothing, so the hashes or the hello decide.
struct SUtpEndpoint
{
	std::array<uint8_t, 4> address;
	uint16_t port;
};

//! A network-order IPv4 as the bytes a simultaneous open compares.
inline std::array<uint8_t, 4> UtpOrderAddress(std::uint32_t ip)
{
	return { static_cast<uint8_t>(ip),
		static_cast<uint8_t>(ip >> 8),
		static_cast<uint8_t>(ip >> 16),
		static_cast<uint8_t>(ip >> 24) };
}

inline std::optional<SUtpEndpoint> MakeUtpEndpointFromNetworkOrder(std::uint32_t ip, std::uint16_t port)
{
	if (ip == 0 || port == 0) {
		return std::nullopt;
	}
	return SUtpEndpoint{ UtpOrderAddress(ip), port };
}

// What Kad and our server, the two observers of our UDP port, say about our NAT.
enum class EUdpMappingEvidence
{
	Unknown,
	OnePort,
	PortPerDestination
};

inline EUdpMappingEvidence CompareUdpPortObservers(
	std::uint16_t kadPort, std::uint16_t serverSeenPort, bool kadPortsDisagree)
{
	if (kadPortsDisagree || (kadPort != 0 && serverSeenPort != 0 && kadPort != serverSeenPort)) {
		return EUdpMappingEvidence::PortPerDestination;
	}
	return kadPort != 0 && serverSeenPort != 0 ? EUdpMappingEvidence::OnePort
						   : EUdpMappingEvidence::Unknown;
}

// Our UDP port as a peer should see it, or 0: Kad's verified one, else the one our server saw.
// eMuleAI's GetBestExternalUdpPort() falls back the same way, to the port its eServer buddy saw. A
// NAT that maps a port per destination shows each peer another port, so the server's is not used:
// two aMule peers behind one such NAT both leave the choice to the hello. Kad's port still counts,
// as in eMuleAI.
inline std::uint16_t ExternalUdpPortForPeers(
	std::uint16_t kadPort, std::uint16_t serverSeenPort, EUdpMappingEvidence evidence)
{
	if (kadPort != 0) {
		return kadPort;
	}
	return evidence == EUdpMappingEvidence::PortPerDestination ? 0 : serverSeenPort;
}

// Our UDP port as our server saw it in a 36-byte 0x61; the next login forgets it. eMuleAI keeps the
// port its eServer buddy saw for 5 min.
constexpr std::uint64_t kServerSeenUdpPortTtlMs = 300'000;

class ServerSeenUdpPort
{
public:
	//! Port 0 forgets it: a 0x61 without the field is no fresh view.
	void Note(std::uint16_t port, std::uint64_t now)
	{
		m_port = port;
		m_seenAt = now;
	}
	std::uint16_t Current(std::uint64_t now) const
	{
		const bool fresh = now >= m_seenAt && now - m_seenAt < kServerSeenUdpPortTtlMs;
		return fresh ? m_port : 0;
	}

private:
	std::uint16_t m_port = 0;
	std::uint64_t m_seenAt = 0;
};

// A configured UDP port is not evidence of a NAT's public mapping. Before Kad or our server has
// seen our external UDP port, ordering by port risks both peers retaining their outgoing dials based
// on different local tuples; only differing addresses order then (DecideUtpSynTieBreak()).
inline bool CanRejectIncomingUtpSynForSimultaneousOpen(std::uint16_t externalUdpPort)
{
	return externalUdpPort != 0;
}

inline bool CanInstallUtpPortTranslation(bool observedEndpointMapped, bool expectedEndpointMapped)
{
	return !observedEndpointMapped && !expectedEndpointMapped;
}

enum class EUtpSimultaneousOpenDecision
{
	KeepOutgoing,
	KeepIncoming
};

inline EUtpSimultaneousOpenDecision DecideUtpSimultaneousOpen(
	const std::optional<SUtpEndpoint> &localEndpoint,
	const std::optional<SUtpEndpoint> &remoteEndpoint,
	const uint8_t *localHash,
	bool localHashValid,
	const uint8_t *peerHash,
	bool peerHashValid)
{
	if (localEndpoint && remoteEndpoint && localEndpoint->port != 0 && remoteEndpoint->port != 0) {
		if (localEndpoint->address != remoteEndpoint->address) {
			return localEndpoint->address < remoteEndpoint->address
				       ? EUtpSimultaneousOpenDecision::KeepOutgoing
				       : EUtpSimultaneousOpenDecision::KeepIncoming;
		}
		if (localEndpoint->port != remoteEndpoint->port) {
			return localEndpoint->port < remoteEndpoint->port
				       ? EUtpSimultaneousOpenDecision::KeepOutgoing
				       : EUtpSimultaneousOpenDecision::KeepIncoming;
		}
	}

	if (localHashValid && peerHashValid && localHash != nullptr && peerHash != nullptr) {
		const int comparison = std::memcmp(localHash, peerHash, 16);
		if (comparison != 0) {
			return comparison < 0 ? EUtpSimultaneousOpenDecision::KeepOutgoing
					      : EUtpSimultaneousOpenDecision::KeepIncoming;
		}
	}
	return EUtpSimultaneousOpenDecision::KeepOutgoing;
}

struct SUtpSynTieBreakFacts
{
	//! Our address as the peer orders it (NatSourceEcho::LocalUdpIP()), network order, or 0.
	std::uint32_t localIp = 0;
	std::uint16_t externalUdpPort = 0;
	std::uint32_t remoteIp = 0;
	std::uint16_t remotePort = 0;
	const uint8_t *localHash = nullptr;
	bool localHashValid = false;
	const uint8_t *peerHash = nullptr;
	bool peerHashValid = false;
};

//! How an incoming SYN that crosses our own dial is settled at the SYN, as the peer settles it:
//! address, then port, then hash. Without our external port only differing addresses order it, as
//! a peer that knows its port orders them first. Equal addresses would need the port, and an
//! unknown address orders nothing: then nullopt, and the hello decides.
inline std::optional<EUtpSimultaneousOpenDecision> DecideUtpSynTieBreak(const SUtpSynTieBreakFacts &facts)
{
	const std::optional<SUtpEndpoint> remote =
		MakeUtpEndpointFromNetworkOrder(facts.remoteIp, facts.remotePort);
	if (CanRejectIncomingUtpSynForSimultaneousOpen(facts.externalUdpPort)) {
		return DecideUtpSimultaneousOpen(
			MakeUtpEndpointFromNetworkOrder(facts.localIp, facts.externalUdpPort),
			remote,
			facts.localHash,
			facts.localHashValid,
			facts.peerHash,
			facts.peerHashValid);
	}
	if (facts.localIp == 0 || !remote || facts.localIp == facts.remoteIp) {
		return std::nullopt;
	}
	return UtpOrderAddress(facts.localIp) < remote->address ? EUtpSimultaneousOpenDecision::KeepOutgoing
								: EUtpSimultaneousOpenDecision::KeepIncoming;
}

//! Between two resends of a SYN or SYN-ACK of ours. Two sides that both keep their own dial would
//! otherwise answer each other's SYN without end.
constexpr std::uint64_t kUtpSynResendPauseMs = 1'000;

constexpr std::uint64_t kUtpPortRemapExpectedPeerTtlMs = PeerAddressing::kRendezvousEndpointTtlMs;
constexpr std::uint16_t kUtpPortRemapWindow = 512;

struct SUtpRemapCandidate
{
	PeerAddressing::PeerIp ip;
	std::uint16_t port = 0;
	std::uint64_t registeredAtMs = 0;
	bool handshakePending = false;
	bool remapAllowed = false;
	bool outbound = false;
	std::uint32_t clientToken = 0;
};

enum class EUtpSynCandidateStatus
{
	None,
	Unique,
	Ambiguous
};

struct SUtpSynCandidateMatch
{
	EUtpSynCandidateStatus status = EUtpSynCandidateStatus::None;
	std::size_t index = 0;
};

//! Identify one outgoing handshake that could be the peer sending this simultaneous-open SYN.
template <typename Range>
SUtpSynCandidateMatch FindUniqueUtpSynCandidate(const Range &candidates,
	PeerAddressing::PeerIp observedIp,
	std::uint16_t observedPort,
	std::uint64_t nowMs)
{
	std::optional<std::size_t> match;
	std::size_t index = 0;
	for (const auto &candidate : candidates) {
		const std::uint16_t expectedPort = candidate.port;
		const std::uint16_t delta = expectedPort > observedPort ? expectedPort - observedPort
									: observedPort - expectedPort;
		const bool exactEndpoint = expectedPort == observedPort;
		const bool boundedPortChange =
			candidate.remapAllowed && !exactEndpoint && delta <= kUtpPortRemapWindow &&
			nowMs >= candidate.registeredAtMs &&
			nowMs - candidate.registeredAtMs < kUtpPortRemapExpectedPeerTtlMs;
		const bool eligible = candidate.outbound && candidate.handshakePending &&
				      candidate.ip == observedIp && observedIp.IsUsable() &&
				      observedPort != 0 && expectedPort != 0 &&
				      (exactEndpoint || boundedPortChange);
		if (eligible) {
			if (match.has_value()) {
				return { EUtpSynCandidateStatus::Ambiguous, 0 };
			}
			match = index;
		}
		++index;
	}
	return match.has_value() ? SUtpSynCandidateMatch{ EUtpSynCandidateStatus::Unique, *match }
				 : SUtpSynCandidateMatch{};
}

//! Return the only eligible peer whose observed source port is within the bounded remap window.
template <typename Range>
std::optional<std::size_t> FindUniqueUtpPortRemapCandidate(const Range &candidates,
	PeerAddressing::PeerIp observedIp,
	std::uint16_t observedPort,
	std::uint64_t nowMs)
{
	std::optional<std::size_t> match;
	std::size_t index = 0;
	for (const auto &candidate : candidates) {
		const std::uint16_t expectedPort = candidate.port;
		const std::uint16_t delta = expectedPort > observedPort ? expectedPort - observedPort
									: observedPort - expectedPort;
		const bool eligible = candidate.outbound && candidate.remapAllowed &&
				      candidate.handshakePending && candidate.ip == observedIp &&
				      observedPort != 0 && expectedPort != 0 &&
				      expectedPort != observedPort && nowMs >= candidate.registeredAtMs &&
				      nowMs - candidate.registeredAtMs < kUtpPortRemapExpectedPeerTtlMs &&
				      delta <= kUtpPortRemapWindow;
		if (eligible) {
			if (match.has_value()) {
				return std::nullopt;
			}
			match = index;
		}
		++index;
	}
	return match;
}

//! Whether a datagram's source port may be the NAT moving the port this stream already holds. The
//! address is implied: the caller only asks about streams on the source address, and a different
//! address is a different peer rather than a repoint.
inline bool IsUtpPortRepointOf(std::uint16_t observedPort, std::uint16_t heldPort)
{
	if (observedPort == 0 || heldPort == 0 || observedPort == heldPort) {
		return false;
	}
	const std::uint16_t delta =
		observedPort > heldPort ? observedPort - heldPort : heldPort - observedPort;
	return delta <= kUtpPortRemapWindow;
}

//! A connected stream as the repoint decision sees it: the address it holds and whether it is
//! usable at all.
struct SUtpConnectedStream
{
	PeerAddressing::PeerIp ip;
	std::uint16_t port = 0;
	bool connected = false;
};

//! The one connected stream this datagram can belong to, or none when two could be it. libutp
//! takes the address it is given at face value, so an ambiguous candidate must fail closed here,
//! exactly as an ambiguous handshake remap does.
template <typename Range>
std::optional<std::size_t> FindUniqueUtpRepointCandidate(
	const Range &streams, PeerAddressing::PeerIp observedIp, std::uint16_t observedPort)
{
	std::optional<std::size_t> match;
	std::size_t index = 0;
	for (const auto &stream : streams) {
		const bool eligible = stream.connected && observedIp.IsUsable() && stream.ip == observedIp &&
				      IsUtpPortRepointOf(observedPort, stream.port);
		if (eligible) {
			if (match.has_value()) {
				return std::nullopt;
			}
			match = index;
		}
		++index;
	}
	return match;
}

//! How far a frame's sequence number may sit from the peer's last one, in either direction, and still
//! be that stream's. Mirrors libutp's own receive bound (REORDER_BUFFER_MAX_SIZE, utp_internal.cpp:55,
//! enforced at :1894-1907): anything further apart is not a packet this connection could have in
//! flight.
constexpr std::uint16_t kUtpMoveSeqWindow = 1024;

//! Half the sequence space. The ack range runs from the peer's last ack minus one up to the last
//! number we sent, so a span that wide means our facts disagree: the peer acknowledged more than we
//! sent. Anything narrower is a legitimate window and is admitted, however wide our sends run ahead.
constexpr std::uint16_t kUtpMoveAckSpanLimit = 32'768;

//! The circular distance between two sequence numbers, counting modulo 2^16 (utp_internal.cpp:79).
//! libutp measures a packet the same way against the one it expects next - `seqnr = (pk_seq_nr -
//! conn->ack_nr - 1) & SEQ_NR_MASK` (:1894) - and admits it while that is below
//! REORDER_BUFFER_MAX_SIZE (:1897).
inline std::uint16_t UtpSeqDistance(std::uint16_t left, std::uint16_t right)
{
	const std::uint16_t forward = static_cast<std::uint16_t>(left - right);
	const std::uint16_t backward = static_cast<std::uint16_t>(right - left);
	return forward < backward ? forward : backward;
}

//! Whether @p value lies in the modular range [@p lowest, @p lowest + @p span], counting modulo
//! 2^16. Comparison has to be modular because a long-lived stream wraps past 65535.
inline bool IsUtpSeqWithin(std::uint16_t value, std::uint16_t lowest, std::uint16_t span)
{
	return static_cast<std::uint16_t>(value - lowest) <= span;
}

//! libutp packet types (utp_internal.cpp:157-163). A data frame is the one that carries payload, and
//! only a reset or a SYN change what a move may do.
constexpr std::uint8_t kUtpTypeData = 0;
constexpr std::uint8_t kUtpTypeState = 2;
constexpr std::uint8_t kUtpTypeReset = 3;
constexpr std::uint8_t kUtpTypeSyn = 4;

//! How long a connected stream may stay silent before we poke libutp into sending an ack, and how
//! stale its last data may be before poking is pointless.
constexpr std::uint64_t kUtpProbeIdleMs = 3'000;
constexpr std::uint64_t kUtpProbeFreshMs = 15'000;

//! How long a connected stream may hear nothing from its peer before we end it. libutp sends a
//! keep-alive after 29 s without sending, so a live peer stays under this even with one keep-alive
//! lost. It is below the 100 s download timeout, so a stream whose path died ends while it is still
//! downloading, and the source is kept and dialled again, as a QUIC connection's idle timeout does.
constexpr std::uint64_t kUtpSilentStreamMs = 75'000;

//! Whether a stream that has heard its peer at @a lastHeardMs is silent at @a nowMs.
inline bool IsUtpStreamSilent(bool heard, std::uint64_t lastHeardMs, std::uint64_t nowMs)
{
	return heard && nowMs >= lastHeardMs && nowMs - lastHeardMs >= kUtpSilentStreamMs;
}

//! What the probe decision needs: when this stream last received data, when it last sent any, and
//! when it was last probed.
struct SUtpProbeFacts
{
	bool receivedData = false;
	std::uint64_t lastDataReceivedMs = 0;
	bool sentData = false;
	std::uint64_t lastDataSentMs = 0;
	bool probed = false;
	std::uint64_t lastProbeMs = 0;
};

/**
 * Whether a silent downloader should be poked so the peer learns where the stream went. A receiver
 * whose NAT dropped the incoming data has nothing to acknowledge, so it stays quiet until its 29 s
 * keepalive, while the sender gives up somewhere around 16.5 s: the keepalive then moves the stream
 * but acknowledges nothing, and the sender's socket is gone before the next one. The probe makes
 * libutp emit an ack of its own - growing the receive buffer raises the window, so utp_read_drained()
 * schedules one (utp_internal.cpp:3232-3239) - and that ack leaves through the new mapping.
 *
 * Only the receiving side probes: a stream that has sent data inside the same idle window is the
 * uploader, whose own traffic already keeps its mapping alive. One probe per idle window is enough.
 */
inline bool ShouldProbeIdleStream(const SUtpProbeFacts &facts, std::uint64_t nowMs)
{
	if (!facts.receivedData || nowMs < facts.lastDataReceivedMs) {
		return false;
	}
	const std::uint64_t sinceData = nowMs - facts.lastDataReceivedMs;
	if (sinceData < kUtpProbeIdleMs || sinceData >= kUtpProbeFreshMs) {
		return false;
	}
	if (facts.sentData && nowMs >= facts.lastDataSentMs &&
		nowMs - facts.lastDataSentMs < kUtpProbeIdleMs) {
		return false;
	}
	if (facts.probed && nowMs >= facts.lastProbeMs && nowMs - facts.lastProbeMs < kUtpProbeIdleMs) {
		return false;
	}
	return true;
}

//! Whether @p candidate is strictly ahead of @p known, counting modulo 2^16. A resend carries an
//! older number, so a high-water mark must never move backwards on one - and an equal number changes
//! nothing.
inline bool IsUtpSeqAhead(std::uint16_t candidate, std::uint16_t known)
{
	const std::uint16_t distance = static_cast<std::uint16_t>(candidate - known);
	return distance != 0 && distance < 32'768;
}

//! Whether @p observedPort is the port this stream has just moved away from, still inside the window
//! that bounds moves. A port-preserving NAT can hand the old port back, so the refusal expires with
//! the same ten seconds as the limiter rather than blocking the stream forever.
inline bool IsUtpAbandonedPort(std::uint16_t observedPort,
	std::uint16_t abandonedPort,
	std::uint64_t abandonedAtMs,
	std::uint64_t nowMs)
{
	if (abandonedPort == 0 || observedPort != abandonedPort) {
		return false;
	}
	return nowMs < abandonedAtMs || nowMs - abandonedAtMs < CNatPortMoveLimiter::WindowMs;
}

//! A value for libutp's random callback whose low 16 bits are never 0xffff. libutp takes a dial's
//! connection ID seed from those bits, and a libutp peer keys a seed of 65535 under 65536
//! (utp_internal.cpp:2978), which no 16-bit frame matches: it resets the stream after the handshake.
inline std::uint32_t UtpAvoidSeed65535(std::uint32_t value)
{
	return (value & 0xffff) == 0xffff ? value ^ 1 : value;
}

//! The base uTP header fields a move decision needs, read off the wire by ReadUtpWireHeader()
//! (src/UtpContext.h); the layout is PacketFormatV1 (utp_internal.cpp:113-136).
struct SUtpMoveHeader
{
	std::uint8_t type = 0;
	std::uint32_t connectionId = 0;
	std::uint16_t sequenceNumber = 0;
	std::uint16_t acknowledgeNumber = 0;
};

//! What the adapter has observed of one stream: its peer's identity and sequence numbers, and the
//! last sequence number we sent. All of it comes from frames, since libutp exposes none of it.
struct SUtpPeerStreamFacts
{
	bool known = false;
	std::uint32_t connectionId = 0;
	std::uint16_t peerSequenceNumber = 0;
	std::uint16_t peerAcknowledgeNumber = 0;
	std::uint16_t lastSentSequenceNumber = 0;
};

enum class EUtpMoveVerdict
{
	Move,
	Refuse
};

//! How far behind our last sent number a reset's ack may be: more packets than any send window holds.
constexpr std::uint16_t kUtpResetAckSpan = 1024;

/**
 * Whether a reset answers a packet we sent. libutp sends one only for a non-SYN frame it cannot
 * match, echoing that frame's seq_nr as its ack_nr (utp_internal.cpp:2941), and acts on any reset
 * from its connection id alone (:2866-2887). Checking the ack makes a blind forgery guess our send
 * position as well.
 */
inline bool IsPlausibleUtpReset(const SUtpMoveHeader &header, bool hasSent, std::uint16_t lastSent)
{
	return hasSent && static_cast<std::uint16_t>(lastSent - header.acknowledgeNumber) < kUtpResetAckSpan;
}

/**
 * How long an accepted stream may wait for its peer's first data. An honest dialer sends its hello
 * one round trip after our SYN-ACK. libutp arms no timer for a socket in CS_SYN_RECV
 * (utp_internal.cpp:2593, :1181). The adapter resends the SYN-ACK on a copy of the SYN, which does
 * not extend this limit: waiting longer only lets forged SYNs hold the half-open budget. A stream
 * ended too early costs little, as the dialer's next SYN opens a new one.
 */
constexpr std::uint64_t kUtpHalfOpenLimitMs = 5'000;

inline bool IsUtpHalfOpenExpired(std::uint64_t acceptedAtMs, std::uint64_t nowMs)
{
	return nowMs >= acceptedAtMs && nowMs - acceptedAtMs >= kUtpHalfOpenLimitMs;
}

/**
 * Whether a frame from a new source port can be the same stream. utp_process_udp() returns 1 for
 * every non-SYN frame it is given -- processed, stale or unmatched alike (utp_internal.cpp:2909,
 * :2925, :2933, :2940) -- so its answer is no evidence and the decision has to come from the
 * header, before the frame is handed over.
 *
 * Deliberately stricter than libutp's own admission, which window-checks the ack against our last
 * send (utp_internal.cpp:1799-1815) but never against what the peer already acknowledged, and which
 * accepts a far wider sequence range. It is not stricter than ordinary traffic, though: an ack-only
 * ST_STATE carries the peer's next sequence number, the same one its next data frame will use, and a
 * keepalive repeats both numbers with the ack one lower (:782, :1085-1086, :833-843); and a peer with
 * a full send window resends its OLDEST unacked packet, whose number sits BEHIND the highest one we
 * have seen. Refusing either would refuse a download-only stream, every idle one, and the frame that
 * recovers a bulk transfer after its port changes. What keeps a replay from dragging a stream back to
 * a port it left is the abandoned-port refusal and the ten-second move limit, not this window.
 */
inline EUtpMoveVerdict DecideUtpMove(const SUtpMoveHeader &header, const SUtpPeerStreamFacts &facts)
{
	// A reset is acted on from its connection id alone (utp_internal.cpp:2866-2887 through
	// LookupAdjacent at :2809-2823) and a SYN asks for a new connection: neither may ever be
	// mapped onto a live stream.
	if (header.type == kUtpTypeReset || header.type == kUtpTypeSyn) {
		return EUtpMoveVerdict::Refuse;
	}
	// 0 is a real id: a stream we dial with libutp's 16-bit seed of 0 reads it on every frame.
	if (!facts.known || header.connectionId != facts.connectionId) {
		return EUtpMoveVerdict::Refuse;
	}
	// From one below the peer's last ack (a keepalive sends exactly that: :835) up to the last number
	// we sent, which is libutp's own upper bound (:1799-1815). Modular at both ends: only a span that
	// would mean the peer acknowledged more than we sent is refused, so a wide send window with slow
	// acks still moves.
	const std::uint16_t lowestAck = static_cast<std::uint16_t>(facts.peerAcknowledgeNumber - 1);
	const std::uint16_t allowedAcks =
		static_cast<std::uint16_t>(facts.lastSentSequenceNumber - lowestAck);
	if (allowedAcks > kUtpMoveAckSpanLimit ||
		!IsUtpSeqWithin(header.acknowledgeNumber, lowestAck, allowedAcks)) {
		return EUtpMoveVerdict::Refuse;
	}
	// Both directions, exactly as libutp measures it against the packet it expects next (:1894-1897):
	// the resend of a full window's oldest unacked packet is behind the highest number we have seen and
	// must still be admitted, or a bulk transfer could never recover after a port change.
	if (UtpSeqDistance(header.sequenceNumber, facts.peerSequenceNumber) > kUtpMoveSeqWindow) {
		return EUtpMoveVerdict::Refuse;
	}
	return EUtpMoveVerdict::Move;
}

#endif // UTP_DIAL_POLICY_H
