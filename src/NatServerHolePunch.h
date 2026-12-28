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
// ed2k-server's LowID hole punch: the 0x60/0x61/0x62/0x9F codecs and decisions, and the wake
// keepalive of its extension. The code every rendezvous shares is in NatPunch.h, the NAT callback
// in NatCallback.h. No socket integration.
#ifndef AMULE_NAT_SERVER_HOLE_PUNCH_H
#define AMULE_NAT_SERVER_HOLE_PUNCH_H

#ifdef ENABLE_NAT_TRAVERSAL
#include "ArchSpecific.h"
#include "NatPunch.h"
#include "NetworkAddress.h"
#include "ServerNatTIPv6.h"       // Needed for ParseGlobalIPv6
#include "NetworkFunctions.h"     // Needed for IsLowID
#include "UdpObfuscationPolicy.h" // Needed for ServerWayUdpReady, AwaitsServerKey
#include "include/protocol/Protocols.h"
#include "include/protocol/ed2k/Client2Server/TCP.h" // Needed for SRV_TCPFLG_LOWID_HOLEPUNCH
#include "include/protocol/ed2k/Client2Server/UDP.h" // Needed for SRV_UDPFLG_FOREIGN_NAT_CALLBACK
#include "include/protocol/ed2k/Constants.h"         // Needed for UDPSERVSTATMINREASKTIME

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace NatServerHolePunch
{
using NatPunch::FindOnlyAtAddress;
using NatPunch::Hash;
using NatPunch::IPv4;
using NatPunch::kExpectedEndpointTtlMs;
using NatPunch::VouchedPeer;

struct Request
{
	std::uint32_t targetId;
	std::uint16_t udpPort;
};

struct Info
{
	// Octets in wire order, e.g. {192, 0, 2, 1}, not a host-order integer.
	IPv4 peerIP;
	std::uint16_t tcpPort;
	std::uint16_t udpPort;
	Hash userHash;
	std::uint8_t role; // Opaque: decoding does not authorize a peer action.
	// The server ID of the peer described, present only in a frame of 29 bytes or more.
	std::optional<std::uint32_t> peerId;
	// The peer's crypt-layer options, (CT_SERVER_FLAGS >> 9) & 7, only in a frame of 30 bytes or more.
	std::optional<std::uint8_t> peerCrypt;
	// Our own UDP endpoint as the server saw it, only in a frame of 36 bytes or more.
	std::optional<IPv4> ownUdpIP;
	std::uint16_t ownUdpPort = 0;
	// The peer's IPv6 endpoint, only in a frame of 54 bytes, and only a global unicast address with
	// a nonzero port (see PlanInfoEndpoints). An all-zero peerIP then means the IPv6 is the only one.
	std::optional<CNetworkAddress> peerIPv6;
	std::uint16_t peerUdpPort6 = 0;
};

// Which of a 0x61's endpoints we act on: each is expected and punched. A requester also dials, the IPv6
// one by PlanIPv6Dial() when both are there. Decided per frame from the frame alone: a repeat that
// omits the IPv6 plans none.
struct InfoEndpoints
{
	bool ipv4 = false;
	std::optional<CNetworkAddress> ipv6;
	std::uint16_t udpPort6 = 0;
};

// @a canExpectIPv6: the build does NAT-T over IPv6 (AMULE_NAT_IPV6_PUNCH); without it the IPv6 field
// is ignored.
inline InfoEndpoints PlanInfoEndpoints(const Info &info, bool canExpectIPv6)
{
	InfoEndpoints plan;
	// An IPv4 with a zero port is not an endpoint: the server writes zero ports for an IPv6-only pair.
	plan.ipv4 = info.peerIP != IPv4{} && info.udpPort != 0 && info.tcpPort != 0;
	if (canExpectIPv6 && info.peerIPv6.has_value() && info.peerUdpPort6 != 0 &&
		PeerAddressing::CanKeyEd2kUdpOnIPv6(*info.peerIPv6)) {
		plan.ipv6 = info.peerIPv6;
		plan.udpPort6 = info.peerUdpPort6;
	}
	return plan;
}

// The peer ID of a 0x61 that wakes us for a requester on another server (ed2k-server 0.9.92). No client
// has it, so it never reads as the answer to a 0x60 of ours.
constexpr std::uint32_t kForeignWakePeerId = 0xFFFFFFFF;

// The rendezvous a 0x61 starts: the server's punch, or a cross-server NAT callback's.
inline NatPunch::RendezvousPath InfoPath(const Info &info)
{
	return info.peerId == kForeignWakePeerId ? NatPunch::RendezvousPath::NatCallback
						 : NatPunch::RendezvousPath::ServerPunch;
}

// Whether a 0x61 says where the server sees our IPv4 UDP. Without the endpoint, one that names an IPv4
// peer says that the server has no fresh view, and we forget ours. An IPv6-only one says nothing.
inline bool TellsOurUdpEndpoint(bool ipv6Only, bool hasOwnEndpoint)
{
	return hasOwnEndpoint || !ipv6Only;
}

struct Failure
{
	std::uint32_t targetId;
	std::uint8_t reason; // Preserve unknown reasons; never treat one as success.
};

// Send OP_LOWID_HOLEPUNCH_REQUEST only to a server whose OP_IDCHANGE flags announce it.
inline bool ServerAcceptsHolePunchRequest(std::uint32_t tcpFlags)
{
	return (tcpFlags & SRV_TCPFLG_LOWID_HOLEPUNCH) != 0;
}

inline bool IsServerTcpOpcode(std::uint8_t opcode)
{
	return opcode == NatServerTcp::OP_LOWID_HOLEPUNCH_REQUEST ||
	       opcode == NatServerTcp::OP_LOWID_HOLEPUNCH_INFO ||
	       opcode == NatServerTcp::OP_LOWID_HOLEPUNCH_FAIL;
}

inline bool IsServerUdpOpcode(std::uint8_t opcode)
{
	return opcode == NatServerUdp::OP_NATT_KEEPALIVE;
}

namespace Detail
{
inline void WriteLE(std::uint8_t *out, std::uint32_t value, std::size_t count)
{
	if (count == 2) {
		PokeUInt16(out, static_cast<uint16>(value));
	} else {
		PokeUInt32(out, static_cast<uint32>(value));
	}
}
inline std::uint32_t ReadLE(const std::uint8_t *data, std::size_t count)
{
	return count == 2 ? PeekUInt16(data) : PeekUInt32(data);
}
} // namespace Detail

// Payloads only: callers must supply transport/protocol/opcode framing separately.
inline std::array<std::uint8_t, 6> BuildRequest(const Request &request)
{
	std::array<std::uint8_t, 6> bytes{};
	Detail::WriteLE(bytes.data(), request.targetId, 4);
	Detail::WriteLE(bytes.data() + 4, request.udpPort, 2);
	return bytes;
}

inline std::optional<Request> ParseRequest(const std::uint8_t *data, std::size_t size)
{
	if (!data || size < 6) {
		return std::nullopt;
	}
	return Request{ Detail::ReadLE(data, 4), static_cast<std::uint16_t>(Detail::ReadLE(data + 4, 2)) };
}

inline std::array<std::uint8_t, 25> BuildInfo(const Info &info)
{
	std::array<std::uint8_t, 25> bytes{};
	std::copy(info.peerIP.begin(), info.peerIP.end(), bytes.begin());
	Detail::WriteLE(bytes.data() + 4, info.tcpPort, 2);
	Detail::WriteLE(bytes.data() + 6, info.udpPort, 2);
	std::copy(info.userHash.begin(), info.userHash.end(), bytes.begin() + 8);
	bytes[24] = info.role;
	return bytes;
}

inline std::optional<Info> ParseInfo(const std::uint8_t *data, std::size_t size)
{
	if (!data || size < 25) {
		return std::nullopt;
	}
	Info info{};
	std::copy_n(data, 4, info.peerIP.begin());
	info.tcpPort = static_cast<std::uint16_t>(Detail::ReadLE(data + 4, 2));
	info.udpPort = static_cast<std::uint16_t>(Detail::ReadLE(data + 6, 2));
	std::copy_n(data + 8, 16, info.userHash.begin());
	info.role = data[24];
	if (size >= 29) {
		info.peerId = Detail::ReadLE(data + 25, 4);
	}
	if (size >= 30) {
		info.peerCrypt = data[29];
	}
	if (size >= 36) {
		IPv4 own{};
		std::copy_n(data + 30, 4, own.begin());
		info.ownUdpIP = own;
		info.ownUdpPort = static_cast<std::uint16_t>(Detail::ReadLE(data + 34, 2));
	}
	if (size >= 54) {
		const CNetworkAddress peer6 = ServerNatTIPv6::ParseGlobalIPv6(data + 36);
		const auto port6 = static_cast<std::uint16_t>(Detail::ReadLE(data + 52, 2));
		if (peer6.IsPresent() && port6 != 0) {
			info.peerIPv6 = peer6;
			info.peerUdpPort6 = port6;
		}
	}
	return info;
}

inline std::array<std::uint8_t, 5> BuildFailure(const Failure &failure)
{
	std::array<std::uint8_t, 5> bytes{};
	Detail::WriteLE(bytes.data(), failure.targetId, 4);
	bytes[4] = failure.reason;
	return bytes;
}

inline std::optional<Failure> ParseFailure(const std::uint8_t *data, std::size_t size)
{
	if (!data || size < 5) {
		return std::nullopt;
	}
	return Failure{ Detail::ReadLE(data, 4), data[4] };
}

// Keepalive framing: protocol byte 0xE3, NAT-T payload opcode 0x9F, sent via
// the client's UDP socket to the server TCP port plus 4. The user hash alone counts only from the
// session's own address; BuildKeepaliveProof() is the form taken from any address.
inline std::vector<std::uint8_t> BuildKeepalive(const Hash &ownUserHash)
{
	return std::vector<std::uint8_t>(ownUserHash.begin(), ownUserHash.end());
}

inline std::optional<Hash> ParseKeepalive(const std::uint8_t *data, std::size_t size)
{
	if (!data || size < 16) {
		return std::nullopt;
	}
	Hash hash{};
	std::copy_n(data, 16, hash.begin());
	return hash;
}

// CT_EMULE_UDPPORTS (0xF9) login tag value: high 16 bits Kad UDP port, low 16 bits client UDP
// port. aMule shares one UDP socket for both, so the two arguments are usually equal.
inline std::uint32_t BuildUdpPortsLoginValue(std::uint16_t kadUdpPort, std::uint16_t clientUdpPort)
{
	return (static_cast<std::uint32_t>(kadUdpPort) << 16) | clientUdpPort;
}

struct KeepaliveFacts
{
	bool connected = false;
	bool serverAnnouncesHolePunch = false;
	bool weAreLowId = false;
	std::uint16_t udpPort = 0;
	// This target has a NAT-T transport: without one, advertising support would enrol a client
	// that cannot act on a punch.
	bool canDial = false;
	// The wake keepalive is active (CServerConnect::IsWakeKeepaliveActive()). eNode-go v0.5.40 and
	// older wait for it without SRV_TCPFLG_LOWID_HOLEPUNCH.
	bool wakeKeepaliveActive = false;
};

// Whether our login offers NAT traversal: the CT_EMULE_UDPPORTS tag, the NAT callback's opt-in and
// the wake keepalive. Every rendezvous ends in a dial from our UDP socket, so a build that cannot
// dial, or has UDP off, would only be sent LowID sources it cannot reach.
inline bool OffersNatTraversal(bool canDial, std::uint16_t udpPort) noexcept
{
	return canDial && udpPort != 0;
}

// Whether to send OP_NATT_KEEPALIVE now: connected to a server that announced
// SRV_TCPFLG_LOWID_HOLEPUNCH or waits for our wake keepalive, while we are LowID with UDP enabled
// and the build can act on it.
inline bool ShouldSendKeepalive(const KeepaliveFacts &facts)
{
	return facts.connected && (facts.serverAnnouncesHolePunch || facts.wakeKeepaliveActive) &&
	       facts.weAreLowId && facts.udpPort != 0 && facts.canDial;
}

struct IPv6KeepaliveFacts
{
	// The IPv4 0x9F's own facts: the IPv6 one needs the same conditions.
	KeepaliveFacts keepalive;
	// The 0x9F carries the session proof.
	bool keepaliveProof = false;
	// The server's ST_NATT_IPV6 bits.
	std::uint8_t serverNattIPv6Flags = 0;
	// The server's ST_IPV6, as ParseGlobalIPv6() read it.
	CNetworkAddress serverIPv6;
	// The server IP filter refuses serverIPv6 (the server hands out addresses that may be a third
	// party's).
	bool serverIPv6Filtered = false;
	// PeerAddressing::NatTSourceIPv6(): the source the punches are keyed and pinned over.
	CNetworkAddress source;
	// "Require obfuscation" (thePrefs::IsClientCryptLayerRequired()).
	bool obfuscationRequired = false;
	// CServer::GetServerKeyUDP64(): the /64 key of the IPv6 status answer, or 0 once our /64
	// changed, so "no key" reads off the value and needs no second flag.
	std::uint32_t serverKeyUDP64 = 0;
	// CServer::GetObfuscationPortUDP64(): the UDP obfuscation port of the same answer, where the
	// obfuscated 0x9F goes. 0 when no IPv6 status answer arrived.
	std::uint16_t obfuscationPortUDP64 = 0;
};

// Whether to send OP_NATT_KEEPALIVE over IPv6 to the server's ST_IPV6, so it takes the datagram's
// source as our IPv6 endpoint for the 54-byte 0x61. Only with the proof (a bare hash is taken from
// the session's address alone), with the bit the server announced, an address the server IP filter
// lets through, and the source the punches will use, which must be what the server stores. A proof
// 0x9F is plain unless obfuscation is required, when the IPv4 one is obfuscated (or not sent) and
// the IPv6 one goes obfuscated or not at all (ShouldSendObfuscatedIPv6Keepalive()).
inline bool ShouldSendIPv6Keepalive(const IPv6KeepaliveFacts &facts)
{
	return ShouldSendKeepalive(facts.keepalive) && facts.keepaliveProof &&
	       ServerNatTIPv6::KeepaliveOverIPv6(facts.serverNattIPv6Flags) &&
	       PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.serverIPv6) && !facts.serverIPv6Filtered &&
	       PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.source) && !facts.obfuscationRequired;
}

// Every condition of the obfuscated 0x9F that does not read the /64 key and the UDP obfuscation
// port: shared by ShouldSendObfuscatedIPv6Keepalive() and ShouldReaskIPv6ServerStatus(), so the two
// cannot disagree about when the keepalive is due.
inline bool ObfuscatedIPv6KeepaliveExceptKeyAndPort(const IPv6KeepaliveFacts &facts)
{
	return ShouldSendKeepalive(facts.keepalive) && facts.keepaliveProof &&
	       ServerNatTIPv6::ObfuscatedOverIPv6(facts.serverNattIPv6Flags) &&
	       PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.serverIPv6) && !facts.serverIPv6Filtered &&
	       PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.source) && facts.obfuscationRequired;
}

// Whether the obfuscated IPv6 0x9F goes: the plain one's conditions, plus bit 0x02 of ST_NATT_IPV6,
// the /64 key while our /64 still matches, and the UDP obfuscation port the IPv6 status answer
// carried, which is where it goes -- never the server's TCP port + 4. It also requires "require
// obfuscation", which the plain one excludes, so the two never allow a send together: under
// "require" the plain path sends nothing, so a missing ingredient here means no IPv6 0x9F goes out
// at all, exactly as it did before this existed.
inline bool ShouldSendObfuscatedIPv6Keepalive(const IPv6KeepaliveFacts &facts)
{
	return ObfuscatedIPv6KeepaliveExceptKeyAndPort(facts) && facts.serverKeyUDP64 != 0 &&
	       facts.obfuscationPortUDP64 != 0;
}

// Whether to ask the connected server for its IPv6 status now, to recover the /64 key and the UDP
// obfuscation port the obfuscated 0x9F waits for: the keepalive is due but for them, one of them is
// missing, and the last ask is at least UDPSERVSTATMINREASKTIME ago, the longest wait of the IPv4
// key recovery (ServerKeyRecovery.h). @a lastAskedMs is when the last ask went, on the monotonic
// clock (GetTickCount64()), so a wall clock set back does not stop the asks; empty when none went
// this login, so the first keepalive after a login asks at once, which also covers the start.
inline bool ShouldReaskIPv6ServerStatus(
	const IPv6KeepaliveFacts &facts, const std::optional<std::uint64_t> &lastAskedMs, std::uint64_t nowMs)
{
	constexpr std::uint64_t kReaskMs = static_cast<std::uint64_t>(UDPSERVSTATMINREASKTIME) * 1000;
	return ObfuscatedIPv6KeepaliveExceptKeyAndPort(facts) &&
	       (facts.serverKeyUDP64 == 0 || facts.obfuscationPortUDP64 == 0) &&
	       (!lastAskedMs || nowMs >= *lastAskedMs + kReaskMs);
}

// ed2k-server keeps one monotonic counter per user hash for both families and rejects a proof whose
// counter is not above the last accepted one. The IPv4 and IPv6 0x9F take different routes, so two
// sent together can arrive reversed and the server would reject the IPv4 one as a replay. A gap of
// seconds, against route differences of milliseconds, keeps the order, in either direction.
constexpr std::uint64_t kIPv6KeepaliveGapMs = 3'000;

struct IPv6KeepaliveTimingFacts
{
	// A regular IPv4 proof 0x9F went out and its IPv6 copy has not.
	bool pending = false;
	std::uint64_t now = 0;
	// When the last IPv4 proof 0x9F was sent, if one was this login.
	std::optional<std::uint64_t> lastIPv4SentMs;
	// When the next IPv4 0x9F is known to go (the earliest wake burst one), if any is scheduled.
	std::optional<std::uint64_t> nextIPv4DueMs;
};

// Whether the pending IPv6 0x9F leaves now: at least kIPv6KeepaliveGapMs after the last IPv4 one
// and at least that long before the next scheduled one. It takes its counter when it is sent.
inline bool ShouldSendPendingIPv6Keepalive(const IPv6KeepaliveTimingFacts &facts)
{
	if (!facts.pending || !facts.lastIPv4SentMs || facts.now < *facts.lastIPv4SentMs ||
		facts.now - *facts.lastIPv4SentMs < kIPv6KeepaliveGapMs) {
		return false;
	}
	return !facts.nextIPv4DueMs || *facts.nextIPv4DueMs >= facts.now + kIPv6KeepaliveGapMs;
}

struct RequestFacts
{
	std::uint32_t ourId = 0;
	std::uint32_t sourceId = 0;
	bool sameServer = false;
	bool serverAnnouncesHolePunch = false;
	std::uint16_t ourUdpPort = 0;
	// See KeepaliveFacts::canDial.
	bool canDial = false;
};

// Whether to send OP_LOWID_HOLEPUNCH_REQUEST for a LowID source: both ends must be LowID on the
// same, hole-punch-capable server, our UDP port must be enabled, and the build must be able to act
// on the server's word.
inline bool ShouldRequestLowIdHolePunch(const RequestFacts &facts)
{
	if (!facts.sameServer || !facts.serverAnnouncesHolePunch || facts.ourUdpPort == 0 || !facts.canDial) {
		return false;
	}
	// IsLowID() takes 0, the ID of a HighID known by its IPv6. The server knows no such client.
	return IsLowID(facts.ourId) && IsLowID(facts.sourceId) && facts.sourceId != 0;
}

struct LowIdServerSourceFacts
{
	bool originIsLocalServer = false;
	bool sourceServerIsOurCurrentServer = false;
	bool weAreLowId = false;
	bool serverAnnouncesHolePunch = false;
	// We announce the wake keepalive (OffersNatTraversal()).
	bool wakeKeepaliveAnnounced = false;
	// The source's server is not ours but takes a cross-server request (ServerTakesForeignCallback()).
	bool sourceServerTakesForeignCallback = false;
};

// Whether a LowID source survives CanAddSource's LowID-while-firewalled drop. Since ed2k-server
// 0.9.86 (ed2k-server#49) a LowID requester with NAT traversal gets only LowID sources that have it
// too, and aMule qualifies through the UDP port it sends at login. Kept
// are sources from our own hole-punch-capable server while we are LowID there, and sources of another
// server that takes a cross-server request, which we can ask while we announce the wake keepalive,
// with or without a session of our own.
inline bool ShouldKeepLowIdServerSource(const LowIdServerSourceFacts &facts)
{
	if (facts.sourceServerIsOurCurrentServer) {
		return facts.weAreLowId && facts.originIsLocalServer && facts.serverAnnouncesHolePunch;
	}
	return facts.wakeKeepaliveAnnounced && facts.sourceServerTakesForeignCallback;
}

// Server-coordinated punch state.

// A 0x61 names the peer's server ID, so every 0x60 still waiting for its answer can be matched
// exactly. A request that never gets one expires after 30 s.
constexpr std::uint64_t kPendingRequestTimeoutMs = 30'000;
constexpr std::size_t kMaxPendingRequests = 8;
// Our own 0x60 a minute (NatPunch::kActionWindowMs), for every file and the upload queue together.
// The 0x61 that answers one spends no shared action, and a server that answers at once gets the
// next 0x60 at once, so this is what bounds the punches and dials a server's answers order. A
// request held back here only waits for a later pass.
constexpr std::size_t kMaxRequestsPerWindow = 60;

// A hole punch that leaves its source unconnected this long failed: no 0x61 within
// kPendingRequestTimeoutMs, or a dial that never completed its uTP handshake. A 0x62 fails it at once.
constexpr std::uint64_t kHolePunchFallbackMs = 60'000;

// ed2k-server runs the NAT callback beside its hole punch, and the two can succeed on different
// NATs: the callback has the source dial us. So each failed hole punch moves on to it once.
inline bool ShouldFallBackToNatCallback(
	bool holePunchSent, bool fallbackTried, std::uint64_t sentAt, std::uint64_t now)
{
	return holePunchSent && !fallbackTried && now >= sentAt && now - sentAt >= kHolePunchFallbackMs;
}

// One fallback per punch: a new punch re-arms it. A request that never went out does not use it
// up; it waits another interval, so a server without the callback is not asked on every tick.
class HolePunchFallback
{
public:
	void OnPunchSent(std::uint64_t now)
	{
		m_sent = true;
		m_tried = false;
		m_refused = false;
		m_punchRefused = false;
		m_sentAt = now;
	}
	//! The server refused the punch (0x62): the fallback is due now.
	void OnPunchRefused()
	{
		m_refused = m_sent;
		m_punchRefused = m_sent;
	}
	//! The last punch was refused: nothing more comes from it. Kept until the next punch.
	bool PunchRefused() const { return m_punchRefused; }
	void Reset() { *this = HolePunchFallback(); }
	bool IsDue(std::uint64_t now) const
	{
		return (m_refused && !m_tried) || ShouldFallBackToNatCallback(m_sent, m_tried, m_sentAt, now);
	}
	//! @a requested: the callback request went out, or waits for the server's UDP key.
	void OnFallback(bool requested, std::uint64_t now)
	{
		m_refused = false;
		if (requested) {
			m_tried = true;
		} else {
			m_sentAt = now;
		}
	}

private:
	bool m_sent = false;
	bool m_tried = false;
	bool m_refused = false;
	bool m_punchRefused = false;
	std::uint64_t m_sentAt = 0;
};

class PendingRequestSet
{
public:
	bool CanSend(std::uint32_t targetId, std::uint64_t now)
	{
		Evict(now);
		return m_pending.size() < kMaxPendingRequests && Find(targetId) == m_pending.end();
	}
	void OnSent(std::uint32_t targetId, std::uint64_t now)
	{
		Evict(now);
		if (Find(targetId) == m_pending.end()) {
			m_pending.push_back({ targetId, now });
		}
	}
	// True when a request for targetId was pending: a 0x61 for it makes this side the requester,
	// a 0x62 refuses it.
	bool Take(std::uint32_t targetId, std::uint64_t now)
	{
		Evict(now);
		const auto match = Find(targetId);
		if (match == m_pending.end()) {
			return false;
		}
		m_pending.erase(match);
		return true;
	}

private:
	struct Entry
	{
		std::uint32_t targetId;
		std::uint64_t sentAt;
	};
	std::vector<Entry>::iterator Find(std::uint32_t targetId)
	{
		return std::find_if(m_pending.begin(), m_pending.end(), [targetId](const Entry &entry) {
			return entry.targetId == targetId;
		});
	}
	void Evict(std::uint64_t now)
	{
		const auto firstLive =
			std::remove_if(m_pending.begin(), m_pending.end(), [now](const Entry &entry) {
				return now >= entry.sentAt && now - entry.sentAt >= kPendingRequestTimeoutMs;
			});
		m_pending.erase(firstLive, m_pending.end());
	}
	std::vector<Entry> m_pending;
};

// What a peer's punch asks of us.
struct PunchAction
{
	enum Kind
	{
		None,
		DialNow,
		DialLater
	};
	Kind kind = None;
	std::uint16_t tcpPort = 0;
	VouchedPeer peer;
};

// A server-announced endpoint may trigger one dial back when its UDP punch arrives. The TCP
// port is kept only for a temporary client; OP_HELLO establishes the peer's actual identity.
//
// Matched by address and UDP port, since a carrier NAT can put two peers behind one address. A
// punch from another port is the peer's NAT remapping it, which only an address with a single
// entry can be credited with.
class ExpectedEndpointRegistry
{
public:
	void Register(const IPv4 &peerIP,
		std::uint16_t udpPort,
		std::uint16_t tcpPort,
		std::uint64_t now,
		const VouchedPeer &peer = {})
	{
		Evict(now);
		if (tcpPort == 0) {
			return;
		}
		m_expected.erase(std::remove_if(m_expected.begin(),
					 m_expected.end(),
					 [&peerIP, udpPort](const Entry &entry) {
						 return entry.peerIP == peerIP && entry.udpPort == udpPort;
					 }),
			m_expected.end());
		m_expected.push_back({ peerIP, udpPort, tcpPort, now, false, peer });
	}
	// A dial already started for this endpoint, so the punch that follows from its port does not
	// start a second one.
	void NoteDialled(const IPv4 &peerIP, std::uint16_t udpPort)
	{
		const auto match = FindExact(peerIP, udpPort);
		if (match != m_expected.end()) {
			match->dialled = true;
		}
	}
	// A punch from an endpoint we dialled needs nothing more from that port and a dial now
	// from another; a peer we did not dial gets a dial back later, if no stream arrives.
	PunchAction Take(const IPv4 &sourceIP, std::uint16_t sourcePort, std::uint64_t now)
	{
		Evict(now);
		const auto match = Find(sourceIP, sourcePort);
		if (match == m_expected.end()) {
			return {};
		}
		const Entry entry = *match;
		m_expected.erase(match);
		if (!entry.dialled) {
			return { PunchAction::DialLater, entry.tcpPort, entry.peer };
		}
		if (entry.udpPort == sourcePort) {
			return {};
		}
		return { PunchAction::DialNow, entry.tcpPort, entry.peer };
	}

private:
	struct Entry
	{
		IPv4 peerIP;
		std::uint16_t udpPort;
		std::uint16_t tcpPort;
		std::uint64_t registeredAt;
		bool dialled;
		VouchedPeer peer;
	};
	std::vector<Entry>::iterator FindExact(const IPv4 &peerIP, std::uint16_t udpPort)
	{
		return std::find_if(m_expected.begin(), m_expected.end(), [&](const Entry &entry) {
			return entry.peerIP == peerIP && entry.udpPort == udpPort;
		});
	}
	std::vector<Entry>::iterator Find(const IPv4 &peerIP, std::uint16_t udpPort)
	{
		const auto exact = FindExact(peerIP, udpPort);
		return exact != m_expected.end() ? exact : FindOnlyAtAddress(m_expected, peerIP);
	}
	void Evict(std::uint64_t now)
	{
		const auto firstLive =
			std::remove_if(m_expected.begin(), m_expected.end(), [now](const Entry &entry) {
				return now >= entry.registeredAt &&
				       now - entry.registeredAt >= kExpectedEndpointTtlMs;
			});
		m_expected.erase(firstLive, m_expected.end());
	}
	std::vector<Entry> m_expected;
};

// The side that did not request the punch dials back only when the peer's own stream has not
// arrived by then, which normally leaves a single connection. Our NAT often drops the peer's
// first packet, sent before our punch opened it, so wait out its resend: libutp resends a SYN
// at 3 s, a QUIC dial its Initial every 250 ms.
constexpr std::uint64_t kDialBackDelayMs = 5'000;
constexpr std::size_t kMaxDialBacks = 16;

class DialBackSchedule
{
public:
	struct Entry
	{
		IPv4 peerIP;
		std::uint16_t tcpPort;
		std::uint16_t udpPort;
		std::uint64_t dueAt;
		VouchedPeer peer;
	};
	void Schedule(const IPv4 &peerIP,
		std::uint16_t tcpPort,
		std::uint16_t udpPort,
		std::uint64_t now,
		const VouchedPeer &peer = {})
	{
		// The vouched hash tells two peers behind one address apart, even on one listen port, and a
		// newer punch from the same peer, whatever its UDP port, replaces its dial-back. Without a
		// hash only the TCP port can.
		const bool hashed = peer.userHash != Hash{};
		const auto same = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry &entry) {
			return entry.peerIP == peerIP &&
			       (hashed ? entry.peer.userHash == peer.userHash : entry.tcpPort == tcpPort);
		});
		if (same != m_entries.end()) {
			m_entries.erase(same);
		} else if (m_entries.size() >= kMaxDialBacks) {
			m_entries.erase(m_entries.begin());
		}
		m_entries.push_back({ peerIP, tcpPort, udpPort, now + kDialBackDelayMs, peer });
	}
	std::vector<Entry> TakeDue(std::uint64_t now)
	{
		std::vector<Entry> due;
		const auto firstPending = std::stable_partition(m_entries.begin(),
			m_entries.end(),
			[now](const Entry &entry) { return now >= entry.dueAt; });
		due.assign(m_entries.begin(), firstPending);
		m_entries.erase(m_entries.begin(), firstPending);
		return due;
	}

private:
	std::vector<Entry> m_entries;
};

// The requester's dial to the IPv6 endpoint of a 0x61 that also names a usable IPv4 one. The IPv4
// endpoint is dialled at once; the IPv6 one when no stream to the peer is up after
// kIPv6FallbackDialDelayMs, as the IPv4 punch may never open (carrier NAT, DS-Lite) while the IPv6
// firewall already has. Not on the peer's IPv6 punch: a target whose 0x61 came first punches before
// our firewall opens, and its burst stops at our first punch, so none may ever reach us.
enum class IPv6DialPlan
{
	None,
	Now,
	AfterIPv4
};

inline IPv6DialPlan PlanIPv6Dial(bool ipv6Usable, bool ipv4Dialled)
{
	if (!ipv6Usable) {
		return IPv6DialPlan::None;
	}
	return ipv4Dialled ? IPv6DialPlan::AfterIPv4 : IPv6DialPlan::Now;
}

// Past the IPv4 QUIC handshake, with its Retry and an Initial resend, on a slow path. With uTP
// first, a lost SYN (libutp resends it at 3 s, see kDialBackDelayMs) also brings the IPv6 dial:
// the first answer ends the other dial, or the second stream stays unused.
constexpr std::uint64_t kIPv6FallbackDialDelayMs = 2'000;

class IPv6FallbackDialSchedule
{
public:
	struct Entry
	{
		CNetworkAddress address;
		std::uint16_t udpPort;
		std::uint64_t dueAt;
		VouchedPeer peer;
		IPv4 peerIPv4;
	};
	// A newer 0x61 for the same peer replaces its entry, by the vouched hash as a dial-back.
	// @a peerIPv4 is the IPv4 endpoint dialled first.
	void Schedule(const CNetworkAddress &address,
		std::uint16_t udpPort,
		std::uint64_t now,
		const VouchedPeer &peer,
		const IPv4 &peerIPv4)
	{
		const auto same = std::find_if(m_entries.begin(),
			m_entries.end(),
			[&peer](const Entry &entry) { return entry.peer.userHash == peer.userHash; });
		if (same != m_entries.end()) {
			m_entries.erase(same);
		} else if (m_entries.size() >= kMaxDialBacks) {
			m_entries.erase(m_entries.begin());
		}
		m_entries.push_back({ address, udpPort, now + kIPv6FallbackDialDelayMs, peer, peerIPv4 });
	}
	// The IPv4 dial brought its stream, even one that ended before the delay. Only a hello from that
	// IPv4 host ends the entry: one that merely names the hash ends nothing.
	void CancelPeer(const IPv4 &peerIPv4, const Hash &peerHash)
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[&](const Entry &entry) {
						return entry.peerIPv4 == peerIPv4 &&
						       entry.peer.userHash == peerHash;
					}),
			m_entries.end());
	}
	std::vector<Entry> TakeDue(std::uint64_t now)
	{
		std::vector<Entry> due;
		const auto firstPending = std::stable_partition(m_entries.begin(),
			m_entries.end(),
			[now](const Entry &entry) { return now >= entry.dueAt; });
		due.assign(m_entries.begin(), firstPending);
		m_entries.erase(m_entries.begin(), firstPending);
		return due;
	}
	std::size_t Size() const { return m_entries.size(); }

private:
	std::vector<Entry> m_entries;
};

// Wake keepalive (ed2k-server's hole-punch extension). The server wakes the target with the NAT callback's
// 0x37 and waits for its fresh 0x9F before it hands out the target's port: in a 30-byte 0x61 after a 0x60
// (ed2k-server 0.9.85), or in a 0xA7 to a requester on another server. ed2k-server sets 0x100000 in both flag
// words; eNode-go v0.5.40 and older set it only in the UDP word and run no 0x60.
inline bool ServerWaitsForWakeKeepalive(std::uint32_t tcpFlags, std::uint32_t udpFlags)
{
	return (tcpFlags & SRV_TCPFLG_PUNCH_WAKE) != 0 || (udpFlags & SRV_UDPFLG_FOREIGN_NAT_CALLBACK) != 0;
}

struct KeepaliveCryptFacts
{
	bool wakeKeepaliveActive = false;
	bool cryptLayerUdpEnabled = false;
	std::uint32_t serverKeyUdp = 0;
	bool serverSupportsObfuscationUdp = false;
	bool keepaliveProof = false;
	// "Require obfuscation": a 0x9F that cannot be obfuscated is not sent.
	bool obfuscationRequired = false;
};

// A wake-keepalive server ignores a session's plain 0x9F once it has sent an obfuscated one, so a
// 0x9F is obfuscated once the key exists: that also keeps the token off the path. A proof needs
// neither, and stays plain so no key derived from our address can fail it, unless obfuscation is
// required. An older server reads only plain ones; a proof server is never older.
inline bool ShouldObfuscateKeepalive(const KeepaliveCryptFacts &facts)
{
	const bool proofStaysPlain = facts.keepaliveProof && !facts.obfuscationRequired;
	const bool serverReadsIt = facts.wakeKeepaliveActive || facts.keepaliveProof;
	return !proofStaysPlain && serverReadsIt &&
	       ServerWayUdpReady(
		       facts.cryptLayerUdpEnabled, facts.serverKeyUdp, facts.serverSupportsObfuscationUdp);
}

// A keepalive that went plain only for want of the key is sent again, obfuscated, once it arrives.
inline bool KeepaliveAwaitsServerKey(const KeepaliveCryptFacts &facts)
{
	return AwaitsServerKey(facts, ShouldObfuscateKeepalive);
}

// A woken target sends 0x9F at 0, 0.5 and 1 s: the server takes the first that arrives.
constexpr std::array<std::uint64_t, 3> kWakeKeepaliveOffsetsMs{ 0, 500, 1'000 };
constexpr std::size_t kMaxPendingBurstKeepalives = 3 * kWakeKeepaliveOffsetsMs.size();

class KeepaliveBurst
{
public:
	void Start(std::uint64_t now)
	{
		for (const std::uint64_t offset : kWakeKeepaliveOffsetsMs) {
			if (m_dueAt.size() >= kMaxPendingBurstKeepalives) {
				m_dueAt.erase(m_dueAt.begin());
			}
			m_dueAt.push_back(now + offset);
		}
	}
	// How many keepalives are due now; each is returned once.
	std::size_t TakeDue(std::uint64_t now)
	{
		const auto firstPending = std::stable_partition(
			m_dueAt.begin(), m_dueAt.end(), [now](std::uint64_t dueAt) { return now >= dueAt; });
		const auto due = static_cast<std::size_t>(firstPending - m_dueAt.begin());
		m_dueAt.erase(m_dueAt.begin(), firstPending);
		return due;
	}
	// When the earliest keepalive still pending is due.
	std::optional<std::uint64_t> NextDue() const
	{
		if (m_dueAt.empty()) {
			return std::nullopt;
		}
		return *std::min_element(m_dueAt.begin(), m_dueAt.end());
	}

private:
	std::vector<std::uint64_t> m_dueAt;
};

// A 0x37 on a server that runs 0x60 may also come from a NAT callback 0xA6, which no 0x61 follows. The
// server sends 0x61 within 3 s of the wake (resends at +1.2 s and +3 s); 5 s covers that.
constexpr std::uint64_t kWakeInfoTimeoutMs = 5'000;
constexpr std::size_t kMaxPendingWakes = 16;

// The channel a forwarded NAT callback came in on: a TCP 0x37 or a UDP 0xA7.
enum class EWakeChannel : std::uint8_t
{
	Tcp,
	Udp
};

// Whether a forwarded NAT callback is a wake to answer with our 0x9F. Requester ID 0 is a
// cross-server wake on every wake-keepalive server, on either channel. Any other ID can be a 0x60
// wake only in a TCP 0x37 from a server that runs 0x60: on another server it is a plain NAT
// callback, and a UDP 0xA7 with one answers our own 0xA6. Both are dialled at once.
// @a serverAcceptsHolePunchRequest is read for TCP only.
inline bool ShouldAnswerWakeWithKeepalive(EWakeChannel channel,
	bool wakeKeepaliveActive,
	std::uint32_t requesterId,
	bool serverAcceptsHolePunchRequest)
{
	if (!wakeKeepaliveActive) {
		return false;
	}
	return requesterId == 0 || (channel == EWakeChannel::Tcp && serverAcceptsHolePunchRequest);
}

// Wakes waiting for the 0x61 that names their requester; an unanswered one is handed back.
// Requester ID 0 is a cross-server request: no 0x61 follows, and the target waits to be dialled.
template <typename Wake> class PendingWakeSet
{
public:
	void Add(std::uint32_t requesterId, Wake wake, std::uint64_t now)
	{
		if (requesterId == 0) {
			return;
		}
		Resolve(requesterId);
		if (m_pending.size() >= kMaxPendingWakes) {
			m_pending.pop_front();
		}
		m_pending.push_back({ requesterId, std::move(wake), now });
	}
	bool Contains(std::uint32_t requesterId) const
	{
		return std::any_of(m_pending.begin(), m_pending.end(), [requesterId](const Entry &entry) {
			return entry.requesterId == requesterId;
		});
	}
	bool Resolve(std::uint32_t requesterId)
	{
		const auto match = std::find_if(m_pending.begin(),
			m_pending.end(),
			[requesterId](const Entry &entry) { return entry.requesterId == requesterId; });
		if (match == m_pending.end()) {
			return false;
		}
		m_pending.erase(match);
		return true;
	}
	std::vector<Wake> TakeExpired(std::uint64_t now)
	{
		const auto firstLive =
			std::stable_partition(m_pending.begin(), m_pending.end(), [now](const Entry &entry) {
				return now >= entry.wokenAt && now - entry.wokenAt >= kWakeInfoTimeoutMs;
			});
		std::vector<Wake> expired;
		for (auto it = m_pending.begin(); it != firstLive; ++it) {
			expired.push_back(std::move(it->wake));
		}
		m_pending.erase(m_pending.begin(), firstLive);
		return expired;
	}

private:
	struct Entry
	{
		std::uint32_t requesterId;
		Wake wake;
		std::uint64_t wokenAt;
	};
	std::deque<Entry> m_pending;
};

} // namespace NatServerHolePunch
#endif // ENABLE_NAT_TRAVERSAL
#endif // AMULE_NAT_SERVER_HOLE_PUNCH_H
