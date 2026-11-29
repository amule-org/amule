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
// Experimental server-coordinated NAT-T payload codecs. No socket integration.
#ifndef AMULE_NAT_SERVER_HOLE_PUNCH_H
#define AMULE_NAT_SERVER_HOLE_PUNCH_H

#ifdef ENABLE_NATT_SERVER_COORDINATION
#include "ArchSpecific.h"
#include "NatCallback.h"          // Needed for ParseForwardedCallback
#include "SourceRoutePolicy.h"    // Needed for EConnectionOpener
#include "UploadCallbackPolicy.h" // Needed for the shared target budget
#include "NetworkFunctions.h"     // Needed for IsLowID
#include "UdpObfuscationPolicy.h" // Needed for ServerWayUdpReady, AwaitsServerKey
#include "include/protocol/Protocols.h"
#include "include/protocol/ed2k/Client2Server/TCP.h" // Needed for SRV_TCPFLG_LOWID_HOLEPUNCH
#include "include/protocol/ed2k/Client2Server/UDP.h" // Needed for SRV_UDPFLG_FOREIGN_NAT_CALLBACK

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
using Hash = std::array<std::uint8_t, 16>;
using IPv4 = std::array<std::uint8_t, 4>;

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
};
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
inline bool IsPeerUdpOpcode(std::uint8_t opcode)
{
	return opcode == NatPeerUdp::OP_NATT_HOLEPUNCH;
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
	bool settingEnabled = false;
	bool connected = false;
	bool serverAnnouncesHolePunch = false;
	bool weAreLowId = false;
	std::uint16_t udpPort = 0;
	// Without uTP, advertising support would enrol a client that cannot act on a punch.
	bool utpAvailable = false;
	// The wake keepalive is active (CServerConnect::IsWakeKeepaliveActive()). eNode-go waits for
	// it without SRV_TCPFLG_LOWID_HOLEPUNCH.
	bool wakeKeepaliveActive = false;
};

// Whether to send OP_NATT_KEEPALIVE now: connected to a server that announced
// SRV_TCPFLG_LOWID_HOLEPUNCH or waits for our wake keepalive, with the runtime setting on, while we are
// LowID with UDP enabled and the build can act on it.
inline bool ShouldSendKeepalive(const KeepaliveFacts &facts)
{
	return facts.settingEnabled && facts.connected &&
	       (facts.serverAnnouncesHolePunch || facts.wakeKeepaliveActive) && facts.weAreLowId &&
	       facts.udpPort != 0 && facts.utpAvailable;
}

// Do not enrol a build that cannot serve the uTP connection after the punch.
inline bool ShouldAdvertiseUdpPorts(bool settingEnabled, bool utpAvailable) noexcept
{
	return settingEnabled && utpAvailable;
}

struct RequestFacts
{
	std::uint32_t ourId = 0;
	std::uint32_t sourceId = 0;
	bool sameServer = false;
	bool serverAnnouncesHolePunch = false;
	bool settingEnabled = false;
	std::uint16_t ourUdpPort = 0;
	// See KeepaliveFacts::utpAvailable.
	bool utpAvailable = false;
};

// Whether to send OP_LOWID_HOLEPUNCH_REQUEST for a LowID source: both ends must be LowID on the
// same, hole-punch-capable server, the runtime setting must be on, our UDP port
// must be enabled, and the build must be able to act on the server's word.
inline bool ShouldRequestLowIdHolePunch(const RequestFacts &facts)
{
	if (!facts.settingEnabled || !facts.sameServer || !facts.serverAnnouncesHolePunch ||
		facts.ourUdpPort == 0 || !facts.utpAvailable) {
		return false;
	}
	return IsLowID(facts.ourId) && IsLowID(facts.sourceId);
}

struct LowIdServerSourceFacts
{
	bool originIsLocalServer = false;
	bool sourceServerIsOurCurrentServer = false;
	bool weAreLowId = false;
	bool serverAnnouncesHolePunch = false;
	bool settingEnabled = false;
	// We announce the wake keepalive (ShouldAnnounceWakeKeepalive()).
	bool wakeKeepaliveAnnounced = false;
	// The source's server is not ours but takes a cross-server request (ServerTakesForeignCallback()).
	bool sourceServerTakesForeignCallback = false;
};

// What we know of a source's server, to ask it for a cross-server NAT callback (ed2k-server 0.9.86).
struct ForeignServerFacts
{
	bool inServerList = false;
	std::uint32_t udpFlags = 0;
	std::uint32_t serverKeyUdp = 0;
	bool supportsObfuscationUdp = false;
	bool cryptLayerUdpEnabled = false;
};

// Whether one of these login attempts, a map of server sockets, is to the server at ip:port. That
// server is ours before IsLocalServer() knows it, so it takes no cross-server request.
template <typename Attempts, typename ServerOf>
bool IsLoginAttemptTo(const Attempts &attempts, ServerOf serverOf, std::uint32_t ip, std::uint16_t port)
{
	for (const auto &attempt : attempts) {
		const auto *server = attempt.second != nullptr ? serverOf(*attempt.second) : nullptr;
		if (server != nullptr && server->GetIP() == ip && server->GetPort() == port) {
			return true;
		}
	}
	return false;
}

// A source's server address is learnt from a peer, so only a server in our own list is asked. The
// request is server-key obfuscated, so it also needs that server's UDP key for our address.
inline bool ServerTakesForeignCallback(const ForeignServerFacts &facts)
{
	return facts.inServerList && (facts.udpFlags & SRV_UDPFLG_FOREIGN_NAT_CALLBACK) != 0 &&
	       ServerWayUdpReady(
		       facts.cryptLayerUdpEnabled, facts.serverKeyUdp, facts.supportsObfuscationUdp);
}

// The server would take a cross-server request once its missing UDP key is recovered.
inline bool ForeignCallbackServerAwaitsKey(const ForeignServerFacts &facts)
{
	return AwaitsServerKey(facts, ServerTakesForeignCallback);
}

// Whether a LowID source survives CanAddSource's LowID-while-firewalled drop. Since ed2k-server
// 0.9.86 (ed2k-server#49) a LowID requester with NAT traversal gets only LowID sources that have it
// too, and aMule qualifies through the UDP port it sends at login while LowIdHolePunch is on. Kept
// are sources from our own hole-punch-capable server while we are LowID there, and sources of another
// server that takes a cross-server request, which we can ask while we announce the wake keepalive,
// with or without a session of our own.
inline bool ShouldKeepLowIdServerSource(const LowIdServerSourceFacts &facts)
{
	if (facts.sourceServerIsOurCurrentServer) {
		return facts.weAreLowId && facts.settingEnabled && facts.originIsLocalServer &&
		       facts.serverAnnouncesHolePunch;
	}
	return facts.wakeKeepaliveAnnounced && facts.sourceServerTakesForeignCallback;
}

// Server-coordinated punch state.

// A 0x61 names the peer's server ID, so every 0x60 still waiting for its answer can be matched
// exactly. A request that never gets one expires after 30 s.
constexpr std::uint64_t kPendingRequestTimeoutMs = 30'000;
constexpr std::size_t kMaxPendingRequests = 8;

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

// ed2k-server resends 0x61 on purpose, up to three times per side, and a server may forward one NAT
// callback both by TCP and by UDP. 10 s spans that without dropping a later, independent rendezvous
// with the same peer.
constexpr std::uint64_t kDuplicateWindowMs = 10'000;
// Mirrors CRequesterLimiter's cap (NatRendezvousPolicy.h): bounds memory from a server that
// never repeats, not just a well-behaved one.
constexpr std::size_t kMaxTrackedDuplicates = 256;

// Suppresses a repeated rendezvous. A 0x61 is keyed by the peer's user hash, which every 0x61
// carries regardless of role, unlike the target ID which only the requester side always has; a NAT
// callback forward by its routing tuple (NatCallback::CallbackFailureKey).
template <typename Key> class RecentDuplicates
{
public:
	// Split from Record() so a rendezvous the action cap refuses is not recorded: the server's
	// resend must still be handled.
	bool Seen(const Key &key, std::uint64_t now)
	{
		Evict(now);
		return std::any_of(m_seen.begin(), m_seen.end(), [&key](const Entry &entry) {
			return entry.key == key;
		});
	}
	void Record(const Key &key, std::uint64_t now)
	{
		if (Seen(key, now)) {
			return;
		}
		if (m_seen.size() >= kMaxTrackedDuplicates) {
			m_seen.erase(m_seen.begin());
		}
		m_seen.push_back({ key, now });
	}

private:
	struct Entry
	{
		Key key;
		std::uint64_t seenAt;
	};
	void Evict(std::uint64_t now)
	{
		const auto firstLive =
			std::remove_if(m_seen.begin(), m_seen.end(), [now](const Entry &entry) {
				return now >= entry.seenAt && now - entry.seenAt >= kDuplicateWindowMs;
			});
		m_seen.erase(firstLive, m_seen.end());
	}
	std::vector<Entry> m_seen;
};

// A server can point us at any IP; cap server-directed punches and dials. 20/minute
// accommodates normal multi-source use while bounding the reach of a hostile server.
constexpr std::uint64_t kActionWindowMs = 60'000;
constexpr std::size_t kMaxActionsPerWindow = 20;

// One budget for every punch and dial a rendezvous orders: a 0x61, a wake, a NAT callback forward,
// a cross-server answer and a punch we answer. They are the same risk: someone else chooses our
// next action.
class ActionRateLimiter
{
public:
	bool Admit(std::uint64_t now)
	{
		Evict(now);
		if (m_events.size() >= kMaxActionsPerWindow) {
			return false;
		}
		m_events.push_back(now);
		return true;
	}

private:
	void Evict(std::uint64_t now)
	{
		while (!m_events.empty() && now >= m_events.front() &&
			now - m_events.front() >= kActionWindowMs) {
			m_events.pop_front();
		}
	}
	std::deque<std::uint64_t> m_events;
};

// What a 0x61 told us about the peer, so a dial to it can be obfuscated from its first frame.
struct VouchedPeer
{
	Hash userHash{};
	std::optional<std::uint8_t> cryptOptions;
};

// A punch reply is accepted for 30 s after the server gives us its peer endpoint.
constexpr std::uint64_t kExpectedEndpointTtlMs = 30'000;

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

// The one entry for this address, or end() when it has none or several. A NAT may move a peer's
// source port, but with two entries at the address another port could be either peer.
template <typename Entries> auto FindOnlyAtAddress(Entries &entries, const IPv4 &peerIP)
{
	auto only = entries.end();
	for (auto it = entries.begin(); it != entries.end(); ++it) {
		if (it->peerIP != peerIP) {
			continue;
		}
		if (only != entries.end()) {
			return entries.end();
		}
		only = it;
	}
	return only;
}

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
// arrived by then, which normally leaves a single connection.
constexpr std::uint64_t kDialBackDelayMs = 3'000;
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

// Punch schedule. Every path punches the endpoint it was given every 100 ms for 0.5 s, so the
// peer's first punch, about one round trip after ours, meets an open mapping.
constexpr std::uint64_t kSteadyPunchIntervalMs = 100;
constexpr std::uint64_t kSteadyPunchWindowMs = 500;
// Some mobile NATs keep one port per remote address: after we send to another port of the peer's
// address, they drop what the peer sends from the first. So the ports after the given one are
// tried one at a time, each last for a step, long enough for the peer's punch to arrive through
// it; each step also punches the given endpoint again, for a peer that sweeps us the same way.
constexpr std::uint64_t kPortSweepOffsetMs = 500;
constexpr std::uint64_t kPortSweepStepMs = 175;
// 16 is eMuleAI's window: it covers a NAT that maps the port statically a few ports up, while a
// NAT that picks a random port per destination is not reachable by scanning at all.
constexpr std::uint16_t kPortSweepHalfWidth = 16;
// Below 1024 no client listens, and 65535 is the last port there is.
constexpr std::uint16_t kPortSweepMinPort = 1024;
constexpr std::uint16_t kPortSweepMaxPort = 65'535;
// How late a step can leave; the punch timer runs only while a schedule owes something.
constexpr std::uint64_t kPunchTimerPeriodMs = 25;
// After we send to a port of the peer's address, its answer must find that port still the last one
// we sent to: the schedules there send to no other port for this long.
constexpr std::uint64_t kPunchHoldMs = 1'000;
constexpr std::size_t kMaxPunchSchedules = 32;

// The ports one sweep tries, nearest first (given + 1, given - 1, given + 2, ...): a NAT that
// shifts a mapping mostly takes one of the next few ports. The given port is the schedule's own,
// and ports outside 1024-65535 are skipped.
inline std::vector<std::uint16_t> SweptPorts(std::uint16_t udpPort)
{
	std::vector<std::uint16_t> ports;
	for (int offset = 1; offset <= kPortSweepHalfWidth; ++offset) {
		for (const int port : { udpPort + offset, udpPort - offset }) {
			if (port >= kPortSweepMinPort && port <= kPortSweepMaxPort) {
				ports.push_back(static_cast<std::uint16_t>(port));
			}
		}
	}
	return ports;
}

// The path a rendezvous took. The extension counts as the ed2k-server punch, and its NAT
// callback fallback dial as the NAT callback; the Kad buddy relays a rendezvous with no server involved.
// KadRequester is the rendezvous we ask a Kad source's buddy for.
enum class RendezvousPath
{
	ServerPunch,
	NatCallback,
	KadBuddy,
	KadRequester
};

// Only the Kad paths outlive a server session: a server reconnect must not drop what a Kad
// rendezvous is still punching.
constexpr bool IsServerPath(RendezvousPath path) noexcept
{
	return path != RendezvousPath::KadBuddy && path != RendezvousPath::KadRequester;
}

// One punch the schedule still owes, or the start of its sweep.
struct PunchDue
{
	enum Kind
	{
		//! The schedule's own endpoint.
		Endpoint,
		//! A port an earlier record of the peer named. Not a scan, so no sweep budget applies.
		KnownPort,
		//! Sends nothing: the sweep's budget is asked here, once, before its first port.
		SweepStart,
		SweepPort
	};
	Kind kind = Endpoint;
	IPv4 peerIP{};
	//! The schedule's endpoint, which keys it.
	std::uint16_t udpPort = 0;
	//! Where this punch goes; 0 for SweepStart.
	std::uint16_t port = 0;
	// The path that started the schedule, so each path's sweeps spend a budget of their own.
	RendezvousPath path = RendezvousPath::ServerPunch;
	//! For SweepStart: the budget took the sweep. A refused one returns none of its ports.
	bool admitted = true;
};

// The punches owed to each peer endpoint. One schedule per address and port, restarted by a second
// 0x61 for it. A punch or a hello from the peer drops its schedule, and each one expires with its
// expected endpoint.
class PunchScheduleSet
{
public:
	// Keyed by address and port: two LowID peers can share one public address behind a carrier NAT,
	// and restarting one must not drop the other's remaining punches. The hash the rendezvous
	// vouched for lets the peer's hello find its schedule. @a knownPorts, ports of the same address
	// that earlier records named, are tried first after the steady punches, a step each.
	// @a inheritedSweep: the schedule this one replaces had its sweep admitted (TransferableSweep()),
	// so this one sweeps without asking the budget again.
	void Start(const IPv4 &peerIP,
		std::uint16_t udpPort,
		std::uint64_t now,
		RendezvousPath path,
		const std::optional<Hash> &peerHash = std::nullopt,
		const std::vector<std::uint16_t> &knownPorts = {},
		bool inheritedSweep = false)
	{
		Evict(now);
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[&peerIP, udpPort](const Entry &entry) {
						return entry.peerIP == peerIP && entry.udpPort == udpPort;
					}),
			m_entries.end());
		if (m_entries.size() >= kMaxPunchSchedules) {
			m_entries.erase(m_entries.begin());
		}
		// An all-zero hash names no peer, as in DialBackSchedule: no hello could match it.
		const bool named = peerHash && *peerHash != Hash{};
		Entry entry{ peerIP, udpPort, now, path, named ? peerHash : std::nullopt, {}, {} };
		entry.sweep = inheritedSweep ? Sweep::Inherited : Sweep::Undecided;
		for (std::uint64_t at = 0; at < kSteadyPunchWindowMs; at += kSteadyPunchIntervalMs) {
			entry.due.push_back({ now + at, PunchDue::Endpoint, udpPort, false });
		}
		std::vector<std::uint16_t> tried{ udpPort };
		std::uint64_t at = now + kPortSweepOffsetMs;
		// The endpoint first, so the step's port is the last one sent to while it waits.
		const auto step = [&](PunchDue::Kind kind, std::uint16_t port) {
			entry.due.push_back({ at, PunchDue::Endpoint, udpPort, true });
			entry.due.push_back({ at, kind, port, true });
			tried.push_back(port);
			at += kPortSweepStepMs;
		};
		const auto untried = [&tried](std::uint16_t port) {
			return std::find(tried.begin(), tried.end(), port) == tried.end();
		};
		for (const std::uint16_t port : knownPorts) {
			if (port != 0 && untried(port)) {
				step(PunchDue::KnownPort, port);
				entry.knownPorts.push_back(port);
			}
		}
		std::vector<std::uint16_t> swept = SweptPorts(udpPort);
		swept.erase(std::remove_if(swept.begin(),
				    swept.end(),
				    [&](std::uint16_t port) { return !untried(port); }),
			swept.end());
		// A sweep with no port left would only spend its budget.
		if (!swept.empty()) {
			entry.due.push_back({ at, PunchDue::SweepStart, 0, true });
			for (const std::uint16_t port : swept) {
				step(PunchDue::SweepPort, port);
			}
		}
		// The given endpoint last, so its port is the one left open after the schedule.
		if (at > now + kPortSweepOffsetMs) {
			entry.due.push_back({ at, PunchDue::Endpoint, udpPort, true });
		}
		m_entries.push_back(std::move(entry));
	}
	//! The schedule of this endpoint had its own sweep admitted, so a schedule that replaces it may
	//! sweep on that admission, once: an inherited one is not passed on again.
	bool TransferableSweep(const IPv4 &peerIP, std::uint16_t udpPort) const
	{
		return std::any_of(m_entries.begin(), m_entries.end(), [&](const Entry &entry) {
			return entry.peerIP == peerIP && entry.udpPort == udpPort &&
			       entry.sweep == Sweep::Admitted;
		});
	}
	//! We just sent to @a peerIP:@a port. When that is a schedule's endpoint or known port, no
	//! schedule at the address sends to another port for @a holdMs, so the answer finds it still the
	//! last one we sent to. @a punch: punch @a port now, first, when it is a schedule's endpoint.
	void Hold(const IPv4 &peerIP, std::uint16_t port, std::uint64_t now, std::uint64_t holdMs, bool punch)
	{
		const bool scheduled = std::any_of(m_entries.begin(),
			m_entries.end(),
			[&](const Entry &entry) { return entry.peerIP == peerIP && Names(entry, port); });
		if (!scheduled) {
			return;
		}
		for (Entry &entry : m_entries) {
			if (entry.peerIP != peerIP) {
				continue;
			}
			// The steady punches go to the schedule's endpoint: they wait only when that is
			// another port. The next held item moves to the end of the hold, the rest keep
			// their spacing after it.
			const bool own = entry.udpPort == port;
			const auto held = [own](const Item &item) { return item.step || !own; };
			std::uint64_t next = UINT64_MAX;
			for (const Item &item : entry.due) {
				if (held(item)) {
					next = std::min(next, item.at);
				}
			}
			if (next < now + holdMs) {
				const std::uint64_t delay = now + holdMs - next;
				for (Item &item : entry.due) {
					if (held(item)) {
						item.at += delay;
					}
				}
			}
			if (punch && own) {
				entry.due.insert(entry.due.begin(), { now, PunchDue::Endpoint, port, false });
			}
		}
	}
	//! Ends the schedule of exactly this endpoint, nothing else at the address.
	void DropEndpoint(const IPv4 &peerIP, std::uint16_t udpPort)
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[&](const Entry &entry) {
						return entry.peerIP == peerIP && entry.udpPort == udpPort;
					}),
			m_entries.end());
	}
	//! The schedule of exactly this endpoint still owes punches.
	bool Runs(const IPv4 &peerIP, std::uint16_t udpPort) const
	{
		return std::any_of(m_entries.begin(), m_entries.end(), [&](const Entry &entry) {
			return entry.peerIP == peerIP && entry.udpPort == udpPort;
		});
	}
	//! When the next punch is owed, UINT64_MAX when none is.
	std::uint64_t NextDueAt() const
	{
		std::uint64_t next = UINT64_MAX;
		for (const Entry &entry : m_entries) {
			for (const Item &item : entry.due) {
				next = std::min(next, item.at);
			}
		}
		return next;
	}
	// A punch from the schedule's own port is the peer's. From any other port it may be a neighbour
	// behind the same address, so only a lone schedule there ends.
	void Cancel(const IPv4 &peerIP, std::uint16_t udpPort)
	{
		auto match = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry &entry) {
			return entry.peerIP == peerIP && entry.udpPort == udpPort;
		});
		if (match == m_entries.end()) {
			match = FindOnlyAtAddress(m_entries, peerIP);
		}
		if (match != m_entries.end()) {
			m_entries.erase(match);
		}
	}
	//! A uTP stream, a QUIC CAPS request we answer or a QUIC handshake from @a peerIP:@a port
	//! reached us. It ends the schedules that name that port, or whose current step port it is or
	//! the one open before it: the peer may have come through it, and a later step would close
	//! it. Unlike a punch in Cancel(), any other port ends nothing: an incoming stream is much
	//! more often another user behind the same address.
	void CancelDialIn(const IPv4 &peerIP, std::uint16_t port)
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[&](const Entry &entry) {
						return entry.peerIP == peerIP &&
						       (Names(entry, port) || entry.stepPorts[0] == port ||
							       entry.stepPorts[1] == port);
					}),
			m_entries.end());
	}
	// A hello names its peer, so it ends that peer's schedules at the address. Without one that
	// carries its hash, it ends only a lone schedule that vouched for no hash.
	void CancelPeer(const IPv4 &peerIP, const Hash &peerHash)
	{
		const auto named =
			std::remove_if(m_entries.begin(), m_entries.end(), [&](const Entry &entry) {
				return entry.peerIP == peerIP && entry.peerHash == peerHash;
			});
		if (named != m_entries.end()) {
			m_entries.erase(named, m_entries.end());
			return;
		}
		const auto lone = FindOnlyAtAddress(m_entries, peerIP);
		if (lone != m_entries.end() && !lone->peerHash) {
			m_entries.erase(lone);
		}
	}
	// Everything due now, in the order it was scheduled, each once: a late tick still sends a step's
	// port after its endpoint punch. @a admit(peerIP, path) is the sweep budget, asked once per
	// schedule when its sweep starts; a refusal drops the sweep's ports, this batch's included.
	template <typename Admit> std::vector<PunchDue> TakeDue(std::uint64_t now, Admit &&admit)
	{
		Evict(now);
		std::vector<PunchDue> due;
		for (Entry &entry : m_entries) {
			const auto firstPending = std::stable_partition(entry.due.begin(),
				entry.due.end(),
				[now](const Item &item) { return now >= item.at; });
			std::uint16_t newest = 0;
			for (auto item = entry.due.begin(); item != firstPending; ++item) {
				if (item->kind == PunchDue::SweepStart && entry.sweep == Sweep::Undecided) {
					entry.sweep = admit(entry.peerIP, entry.path) ? Sweep::Admitted
										      : Sweep::Refused;
				}
				if (item->kind == PunchDue::SweepPort && entry.sweep == Sweep::Refused) {
					continue;
				}
				due.push_back({ item->kind,
					entry.peerIP,
					entry.udpPort,
					item->port,
					entry.path,
					entry.sweep != Sweep::Refused });
				if (item->kind == PunchDue::KnownPort || item->kind == PunchDue::SweepPort) {
					newest = item->port;
				}
			}
			if (newest != 0) {
				entry.stepPorts = { newest, entry.stepPorts[0] };
			}
			entry.due.erase(entry.due.begin(), firstPending);
			if (entry.sweep == Sweep::Refused) {
				entry.due.erase(std::remove_if(entry.due.begin(),
							entry.due.end(),
							[](const Item &item) {
								return item.kind == PunchDue::SweepPort;
							}),
					entry.due.end());
			}
		}
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[](const Entry &entry) { return entry.due.empty(); }),
			m_entries.end());
		return due;
	}
	// A server login ends its own paths' schedules; a Kad buddy's keep running.
	void ClearServerPaths()
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[](const Entry &entry) { return IsServerPath(entry.path); }),
			m_entries.end());
	}
	std::size_t Size() const { return m_entries.size(); }

private:
	struct Item
	{
		std::uint64_t at;
		PunchDue::Kind kind;
		std::uint16_t port;
		//! Part of the steps, not a steady punch.
		bool step;
	};
	enum class Sweep
	{
		Undecided,
		Admitted,
		Refused,
		//! Admitted for the schedule this one replaced; not passed on again.
		Inherited
	};
	struct Entry
	{
		IPv4 peerIP;
		std::uint16_t udpPort;
		std::uint64_t startedAt;
		RendezvousPath path;
		std::optional<Hash> peerHash;
		std::vector<Item> due;
		//! The known ports it has steps for, whether sent yet or not.
		std::vector<std::uint16_t> knownPorts;
		Sweep sweep = Sweep::Undecided;
		//! The newest step port it sent, and the newest one before that batch. Behind a NAT that
		//! keeps one port per address, the peer reaches us from the newest, or from the one before
		//! when we read its packet only after the next batch. A port in the middle of a late batch
		//! was never open.
		std::array<std::uint16_t, 2> stepPorts{};
	};
	//! Its endpoint or one of its known ports.
	static bool Names(const Entry &entry, std::uint16_t port)
	{
		return entry.udpPort == port ||
		       std::find(entry.knownPorts.begin(), entry.knownPorts.end(), port) !=
			       entry.knownPorts.end();
	}
	void Evict(std::uint64_t now)
	{
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[now](const Entry &entry) {
						return now >= entry.startedAt &&
						       now - entry.startedAt >= kExpectedEndpointTtlMs;
					}),
			m_entries.end());
	}
	std::vector<Entry> m_entries;
};

// A sweep aims at one address, so one per destination IP every five minutes is what stops a scan;
// ten a minute overall is what bounds the cost of the feature whatever a server says.
constexpr std::uint64_t kSweepIpIntervalMs = 300'000;
constexpr std::uint64_t kSweepWindowMs = 60'000;
constexpr std::size_t kMaxSweepsPerWindow = 10;
// Ten a minute over five minutes leaves 50 addresses live; the rest is room to evict in order.
constexpr std::size_t kMaxSweptAddresses = 64;

class SweepBudget
{
public:
	// True when this sweep may go out; a refused one spends neither budget.
	bool Admit(const IPv4 &peerIP, std::uint64_t now)
	{
		Prune(now);
		if (m_recent.size() >= kMaxSweepsPerWindow) {
			return false;
		}
		const auto seen = std::find_if(m_addresses.begin(),
			m_addresses.end(),
			[&peerIP](const Address &address) { return address.ip == peerIP; });
		if (seen != m_addresses.end() && now >= seen->at && now - seen->at < kSweepIpIntervalMs) {
			return false;
		}
		if (seen != m_addresses.end()) {
			seen->at = now;
		} else {
			if (m_addresses.size() >= kMaxSweptAddresses) {
				m_addresses.erase(m_addresses.begin());
			}
			m_addresses.push_back({ peerIP, now });
		}
		m_recent.push_back(now);
		return true;
	}

private:
	struct Address
	{
		IPv4 ip;
		std::uint64_t at;
	};
	void Prune(std::uint64_t now)
	{
		m_addresses.erase(std::remove_if(m_addresses.begin(),
					  m_addresses.end(),
					  [now](const Address &address) {
						  return now >= address.at &&
							 now - address.at >= kSweepIpIntervalMs;
					  }),
			m_addresses.end());
		while (!m_recent.empty() && now >= m_recent.front() &&
			now - m_recent.front() >= kSweepWindowMs) {
			m_recent.pop_front();
		}
	}
	std::vector<Address> m_addresses;
	std::deque<std::uint64_t> m_recent;
};

// The server paths share one sweep budget; the Kad buddy path, whose requester sources can be
// forged, spends its own, and so do the rendezvous we ask for ourselves.
inline SweepBudget &SweepBudgetFor(
	RendezvousPath path, SweepBudget &serverPaths, SweepBudget &kadBuddy, SweepBudget &kadRequester)
{
	if (path == RendezvousPath::KadBuddy) {
		return kadBuddy;
	}
	if (path == RendezvousPath::KadRequester) {
		return kadRequester;
	}
	return serverPaths;
}

// Wake keepalive (ed2k-server's hole-punch extension). The server wakes the target with the NAT callback's
// 0x37 and waits for its fresh 0x9F before it hands out the target's port: in a 30-byte 0x61 after a 0x60
// (ed2k-server 0.9.85), or in a 0xA7 to a requester on another server. ed2k-server sets 0x100000 in both flag
// words; eNode-go sets it only in the UDP word and runs no 0x60.
inline bool ServerWaitsForWakeKeepalive(std::uint32_t tcpFlags, std::uint32_t udpFlags)
{
	return (tcpFlags & SRV_TCPFLG_PUNCH_WAKE) != 0 || (udpFlags & SRV_UDPFLG_FOREIGN_NAT_CALLBACK) != 0;
}

// The wake keepalive needs the NAT callback's opt-in too: its 0x1000 enrols us for 0x37 forwards, which
// only the NAT callback path serves.
inline bool ShouldAnnounceWakeKeepalive(bool holePunchEnabled, bool natCallbackEnabled, bool utpAvailable)
{
	return holePunchEnabled && natCallbackEnabled && utpAvailable;
}

struct KeepaliveCryptFacts
{
	bool wakeKeepaliveActive = false;
	bool cryptLayerUdpEnabled = false;
	std::uint32_t serverKeyUdp = 0;
	bool serverSupportsObfuscationUdp = false;
	bool keepaliveProof = false;
};

// A wake-keepalive server ignores a session's plain 0x9F once it has sent an obfuscated one, so a
// 0x9F is obfuscated once the key exists: that also keeps the token off the path. A proof needs
// neither, and stays plain so no key derived from our address can fail it. An older server reads
// only plain ones.
inline bool ShouldObfuscateKeepalive(const KeepaliveCryptFacts &facts)
{
	return !facts.keepaliveProof && facts.wakeKeepaliveActive &&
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

private:
	std::vector<std::uint64_t> m_dueAt;
};

// A 0x37 on a server that runs 0x60 may also come from a NAT callback 0xA6, which no 0x61 follows. The
// server sends 0x61 within 3 s of the wake (resends at +1.2 s and +3 s); 5 s covers that.
constexpr std::uint64_t kWakeInfoTimeoutMs = 5'000;
constexpr std::size_t kMaxPendingWakes = 16;

// Whether a TCP 0x37 is a wake to answer with our 0x9F. Requester ID 0 is a cross-server wake on
// every wake-keepalive server. Any other ID can be a 0x60 wake only on a server that runs 0x60; on
// eNode-go it is a plain NAT callback, dialled at once.
inline bool ShouldAnswerWakeWithKeepalive(
	bool wakeKeepaliveActive, std::uint32_t requesterId, bool serverAcceptsHolePunchRequest)
{
	return wakeKeepaliveActive && (requesterId == 0 || serverAcceptsHolePunchRequest);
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
// Covers the 30 s punch window, the 3 s dial back and the stream's handshake.
constexpr std::uint64_t kRendezvousOutcomeTtlMs = 60'000;
constexpr std::size_t kMaxPendingRendezvous = 64;

// Rendezvous we acted on, each waiting for a verified hello from its peer, on either side: the
// target of a punch usually waits for the requester's stream rather than dialling.
class RendezvousOutcomes
{
public:
	// True for a new rendezvous, the attempt to count; a resend or a second notice is the same one.
	bool NoteAttempt(
		RendezvousPath path, std::uint32_t ip, std::optional<Hash> peerHash, std::uint64_t now)
	{
		Evict(now);
		// Peers behind one address are told apart by the hash the rendezvous named.
		const auto same = std::find_if(m_pending.begin(), m_pending.end(), [&](const Entry &entry) {
			return entry.path == path && entry.ip == ip && entry.peerHash == peerHash;
		});
		if (same != m_pending.end()) {
			return false;
		}
		if (m_pending.size() >= kMaxPendingRendezvous) {
			m_pending.erase(m_pending.begin());
		}
		m_pending.push_back({ path, ip, peerHash, now });
		return true;
	}
	// The path of the rendezvous a verified hello completes, taken once. A rendezvous that named the
	// peer's hash matches only that hash; one that did not matches by address.
	std::optional<RendezvousPath> TakeSuccess(std::uint32_t ip, const Hash &peerHash, std::uint64_t now)
	{
		Evict(now);
		auto match =
			std::find_if(m_pending.begin(), m_pending.end(), [ip, &peerHash](const Entry &entry) {
				return entry.ip == ip && entry.peerHash == peerHash;
			});
		if (match == m_pending.end()) {
			match = std::find_if(m_pending.begin(), m_pending.end(), [ip](const Entry &entry) {
				return entry.ip == ip && !entry.peerHash;
			});
		}
		if (match == m_pending.end()) {
			return std::nullopt;
		}
		const RendezvousPath path = match->path;
		m_pending.erase(match);
		return path;
	}
	//! The path of the latest live rendezvous with @a ip, left in place for its hello.
	std::optional<RendezvousPath> LatestPath(std::uint32_t ip, std::uint64_t now) const
	{
		const auto match =
			std::find_if(m_pending.rbegin(), m_pending.rend(), [ip, now](const Entry &entry) {
				return entry.ip == ip &&
				       !(now >= entry.notedAt &&
					       now - entry.notedAt >= kRendezvousOutcomeTtlMs);
			});
		if (match == m_pending.rend()) {
			return std::nullopt;
		}
		return match->path;
	}
	std::size_t Size() const { return m_pending.size(); }

private:
	struct Entry
	{
		RendezvousPath path;
		std::uint32_t ip;
		std::optional<Hash> peerHash;
		std::uint64_t notedAt;
	};
	void Evict(std::uint64_t now)
	{
		const auto firstLive =
			std::remove_if(m_pending.begin(), m_pending.end(), [now](const Entry &entry) {
				return now >= entry.notedAt && now - entry.notedAt >= kRendezvousOutcomeTtlMs;
			});
		m_pending.erase(firstLive, m_pending.end());
	}
	std::vector<Entry> m_pending;
};
// Who opened a stream accepted from an expected peer, by its latest live rendezvous. A server
// punch reads as AcceptedRendezvous, and so does our own Kad rendezvous, which is never noted as
// an outcome: our step in flight names it.
inline EConnectionOpener AcceptedRendezvousOpener(std::optional<RendezvousPath> path)
{
	if (path == RendezvousPath::NatCallback) {
		return EConnectionOpener::AcceptedNatCallbackRendezvous;
	}
	if (path == RendezvousPath::KadBuddy) {
		return EConnectionOpener::AcceptedKadRendezvous;
	}
	return EConnectionOpener::AcceptedRendezvous;
}
// Targets we sent a NAT callback request for. A callback naming one as its requester is the
// reverse of our own request, whose attempt is already counted. Every one within the window is: a
// target may send its reverse again, as eMuleQt does every 5 s and an aMule target that dials again
// on our copy does.
class RequestedCallbackTargets
{
public:
	void Note(std::uint32_t targetId, std::uint64_t now)
	{
		Evict(now);
		const auto same = Find(targetId);
		if (same != m_entries.end()) {
			same->notedAt = now;
			same->answered = false;
			return;
		}
		if (m_entries.size() >= kMaxPendingRendezvous) {
			m_entries.erase(m_entries.begin());
		}
		m_entries.push_back({ targetId, now });
	}
	//! A callback from @a targetId is the reverse of our request: true for each one in the window.
	bool Take(std::uint32_t targetId, std::uint64_t now)
	{
		Evict(now);
		const auto match = Find(targetId);
		if (match == m_entries.end()) {
			return false;
		}
		match->answered = true;
		return true;
	}
	//! No reverse forward from @a targetId has answered our latest request for it yet.
	bool Awaits(std::uint32_t targetId, std::uint64_t now) const
	{
		return std::any_of(m_entries.begin(), m_entries.end(), [targetId, now](const Entry &entry) {
			return entry.targetId == targetId && !entry.answered && !Expired(entry, now);
		});
	}
	std::size_t Size() const { return m_entries.size(); }

private:
	struct Entry
	{
		std::uint32_t targetId;
		std::uint64_t notedAt;
		bool answered = false;
	};
	static bool Expired(const Entry &entry, std::uint64_t now)
	{
		return now >= entry.notedAt && now - entry.notedAt >= kRendezvousOutcomeTtlMs;
	}
	std::vector<Entry>::iterator Find(std::uint32_t targetId)
	{
		return std::find_if(m_entries.begin(), m_entries.end(), [targetId](const Entry &entry) {
			return entry.targetId == targetId;
		});
	}
	void Evict(std::uint64_t now)
	{
		const auto firstLive = std::remove_if(m_entries.begin(),
			m_entries.end(),
			[now](const Entry &entry) { return Expired(entry, now); });
		m_entries.erase(firstLive, m_entries.end());
	}
	std::vector<Entry> m_entries;
};
// Lugdunum answers no request with a failure, and the request is one UDP datagram. So one that
// brought neither the source's hello nor its reverse forward this long after it went out is taken
// as lost and sent again, as eMuleQt does. The copies also keep the reverse on the quick UDP 0xA7,
// which a server sends only while our last 0xA6 is recent: 15 to 23 s on eserver 17.15.
constexpr std::uint64_t kCallbackResendAfterMs = 5'000;
constexpr unsigned kMaxCallbackResends = 4;
// Every 0xA6 to our server shares one MakeNatCallbackRequestPacer(). Our own requests leave this many
// slots to the reverse callbacks, which a requester's short UDP window waits on.
constexpr std::uint32_t kNatCallbackReverseReserve = 1;
// A copy leaves one more, so a held-back request to a source not asked yet goes first.
constexpr std::uint32_t kNatCallbackResendReserve = kNatCallbackReverseReserve + 1;

// A NAT callback we requested for one source: the target dials us, so the requester sees the
// success only as that source's hello. Kept on the source, which the hello attaches to.
class PendingCallbackRequest
{
public:
	void NoteSent(std::uint64_t now)
	{
		m_sentAt = now;
		m_resends = 0;
	}
	//! The last copy went out kCallbackResendAfterMs ago, with no hello since, and copies are left.
	bool ResendDue(std::uint64_t now) const
	{
		return m_sentAt && m_resends < kMaxCallbackResends && now >= *m_sentAt &&
		       now - *m_sentAt >= kCallbackResendAfterMs;
	}
	void NoteResent(std::uint64_t now)
	{
		m_sentAt = now;
		++m_resends;
	}
	// True once for a hello within the window of the last copy.
	bool TakeAnswered(std::uint64_t now)
	{
		const std::optional<std::uint64_t> sentAt = std::exchange(m_sentAt, std::nullopt);
		return sentAt && now >= *sentAt && now - *sentAt < kRendezvousOutcomeTtlMs;
	}

private:
	std::optional<std::uint64_t> m_sentAt;
	unsigned m_resends = 0;
};

// Cross-server NAT callback (ed2k-server 0.9.86): a client asks the server of a LowID source on
// another server to wake that source, which then punches towards us and waits to be dialled.

// OP_NAT_CALLBACKREQUEST to a foreign server: <target_id 4><0 4><crypt 1>. Requester ID 0 marks it
// foreign; crypt is our (CT_SERVER_FLAGS >> 9) & 7.
inline std::array<std::uint8_t, 9> BuildForeignCallbackRequest(std::uint32_t targetId, std::uint8_t crypt)
{
	std::array<std::uint8_t, 9> bytes{};
	Detail::WriteLE(bytes.data(), targetId, 4);
	bytes[8] = crypt;
	return bytes;
}

struct ForeignCallbackAnswer
{
	std::uint32_t targetIp = 0;
	std::uint16_t targetUdpPort = 0;
	std::uint32_t targetId = 0;
	std::uint8_t crypt = 0;
	Hash targetHash{};
};

// The server's 0xA7 answer is a forward with its obfuscation part: <target_ip 4><target_udp_port 2>
// <target_id 4><crypt 1><hash 16>. It always carries the hash, so any other length is not an answer
// to our request.
inline std::optional<ForeignCallbackAnswer> ParseForeignCallbackAnswer(
	const std::uint8_t *data, std::size_t size)
{
	if (data == nullptr || size != 27) {
		return std::nullopt;
	}
	const NatCallback::ForwardedCallback forward = NatCallback::ParseForwardedCallback(data, size);
	return ForeignCallbackAnswer{ forward.seenIp,
		forward.seenUdpPort,
		forward.requesterId,
		forward.obfuscationSettings,
		forward.userHash };
}

struct ForeignRequestFacts
{
	std::uint32_t sourceId = 0;
	bool sourceServerIsOurs = false;
	bool serverTakesForeignCallback = false;
	// We announce the wake keepalive (ShouldAnnounceWakeKeepalive()).
	bool wakeKeepaliveAnnounced = false;
	std::uint16_t ourUdpPort = 0;
	bool weSupportCryptLayer = false;
	bool weRequireCryptLayer = false;
	bool sourceSupportsCryptLayer = false;
	bool sourceRequiresCryptLayer = false;
};

// A LowID source on another server that takes the request, and odd: on both server families only a
// client that set 0x1000, which a cross-server wake needs, is odd. Our own ID does not matter: the
// server answers the address the request came from.
inline bool ShouldRequestForeignCallback(const ForeignRequestFacts &facts)
{
	// The server answers nothing when one side requires the crypt layer and the other lacks it.
	const bool cryptMismatch = (facts.weRequireCryptLayer && !facts.sourceSupportsCryptLayer) ||
				   (facts.sourceRequiresCryptLayer && !facts.weSupportCryptLayer);
	return facts.wakeKeepaliveAnnounced && !facts.sourceServerIsOurs &&
	       facts.serverTakesForeignCallback && facts.ourUdpPort != 0 && !cryptMismatch &&
	       IsLowID(facts.sourceId) && (facts.sourceId & 1) != 0;
}

// Each server allows a burst of 10, then 1/s per source IP, and 60 targets per IP in 10 min; we stay
// below that on each server we ask.
constexpr std::uint32_t kForeignRequestBurst = 5;
constexpr std::uint64_t kForeignRequestRefillMs = 2'000;

// Requests to one server: a burst, then one per refill; kForeignRequestBurst and
// kForeignRequestRefillMs by default.
class ServerRequestPacer
{
public:
	ServerRequestPacer() = default;
	ServerRequestPacer(std::uint32_t burst, std::uint64_t refillMs)
	: m_burst(burst)
	, m_refillMs(refillMs)
	, m_tokens(burst)
	{
	}
	//! Takes a slot, and leaves @a keep for requests that must not wait.
	bool TryTake(std::uint64_t now, std::uint32_t keep = 0)
	{
		if (!Ready(now, keep)) {
			return false;
		}
		--m_tokens;
		return true;
	}
	//! TryTake() would take a slot; none is taken.
	bool Ready(std::uint64_t now, std::uint32_t keep = 0)
	{
		Refill(now);
		return m_tokens > keep;
	}

private:
	void Refill(std::uint64_t now)
	{
		if (!m_started) {
			m_started = true;
			m_refilledAt = now;
			return;
		}
		if (now < m_refilledAt) {
			return;
		}
		const std::uint64_t earned = (now - m_refilledAt) / m_refillMs;
		if (earned == 0) {
			return;
		}
		m_tokens = static_cast<std::uint32_t>(std::min<std::uint64_t>(m_burst, m_tokens + earned));
		m_refilledAt += earned * m_refillMs;
	}

	std::uint32_t m_burst = kForeignRequestBurst;
	std::uint64_t m_refillMs = kForeignRequestRefillMs;
	bool m_started = false;
	std::uint32_t m_tokens = kForeignRequestBurst;
	std::uint64_t m_refilledAt = 0;
};
// Every server counts a requester's 0xA6: ed2k-server and JEmuleServer allow a burst of 10, then
// one a second, eNode-go 60, then one a second. eserver 17.15 forwarded 40 at once and 5 a second.
// One below the smallest burst leaves room for jitter.
constexpr std::uint32_t kNatCallbackRequestBurst = 9;
constexpr std::uint64_t kNatCallbackRequestRefillMs = 1'000;
static_assert(kNatCallbackResendReserve < kNatCallbackRequestBurst, "a copy can go at all");
inline ServerRequestPacer MakeNatCallbackRequestPacer()
{
	return { kNatCallbackRequestBurst, kNatCallbackRequestRefillMs };
}
constexpr std::size_t kForeignTargetsPerWindow = 30;
constexpr std::uint64_t kForeignTargetWindowMs = 600'000;
// The server answers within 3 s and resends at +1.2 s and +3 s.
constexpr std::uint64_t kForeignRequestTimeoutMs = 30'000;
// How often a request waiting for a server's missing UDP key checks for it: each check looks the
// server up in the list, as a cross-server retry does.
constexpr std::uint64_t kAwaitedServerKeyCheckMs = kForeignRequestTimeoutMs;
// An answered request's key outlives the +3 s resend, so the copies decrypt and are dropped here.
constexpr std::uint64_t kForeignAnswerResendMs = 5'000;
// A target that never answered (Lugdunum-only, gone) is not asked again for a while, so source
// re-asks do not use up the server's per-IP target budget.
constexpr std::uint64_t kForeignTargetCooldownMs = 600'000;
constexpr std::size_t kMaxForeignPending = 32;
constexpr std::size_t kMaxForeignServers = 64;
constexpr std::size_t kMaxForeignCooldowns = 256;

// Cross-server requests in flight, their per-server limits, and the cooldown of unanswered targets.
class ForeignCallbackRequests
{
public:
	struct Pending
	{
		std::uint16_t sourceTcpPort = 0;
	};

	// True when the request may go out now; it is then pending for its answer.
	bool TryStart(std::uint32_t serverIp,
		std::uint32_t serverKeyUdp,
		std::uint32_t targetId,
		std::uint16_t sourceTcpPort,
		std::optional<Hash> knownHash,
		std::uint64_t now,
		unsigned maxTargets = kForeignTargetsPerWindow)
	{
		Expire(now);
		if (FindPending(serverIp, targetId) != m_pending.end() ||
			IsCoolingDown(serverIp, targetId, now) || m_pending.size() >= kMaxForeignPending) {
			return false;
		}
		ServerBudget &budget = BudgetFor(serverIp, now);
		PruneTargets(budget, now);
		const bool knownTarget = std::any_of(budget.targets.begin(),
			budget.targets.end(),
			[targetId](const TargetSeen &seen) { return seen.targetId == targetId; });
		if ((!knownTarget && budget.targets.size() >= maxTargets) || !budget.pacer.TryTake(now)) {
			return false;
		}
		if (!knownTarget) {
			budget.targets.push_back({ targetId, now });
		}
		m_pending.push_back({ serverIp, serverKeyUdp, targetId, sourceTcpPort, knownHash, now });
		return true;
	}

	// The pending request an answer completes, taken once: a resent copy finds nothing. An answer
	// whose hash differs from the source's known one is dropped and the request stays pending. The
	// target then cools down, so a dial that fails is not asked again on the next retry.
	std::optional<Pending> TakeAnswer(
		std::uint32_t serverIp, std::uint32_t targetId, const Hash &targetHash, std::uint64_t now)
	{
		Expire(now);
		const auto match = FindPending(serverIp, targetId);
		if (match == m_pending.end() || (match->knownHash && *match->knownHash != targetHash)) {
			return std::nullopt;
		}
		const Pending taken{ match->sourceTcpPort };
		AddCooldown(serverIp, targetId, now + kForeignTargetCooldownMs);
		if (m_answeredKeys.size() >= kMaxForeignPending) {
			m_answeredKeys.pop_front();
		}
		m_answeredKeys.push_back({ serverIp, match->serverKeyUdp, now + kForeignAnswerResendMs });
		m_pending.erase(match);
		return taken;
	}

	// Whether TakeAnswer() would take this answer, without taking it.
	bool AnswersPending(
		std::uint32_t serverIp, std::uint32_t targetId, const Hash &targetHash, std::uint64_t now)
	{
		Expire(now);
		const auto match = FindPending(serverIp, targetId);
		return match != m_pending.end() && (!match->knownHash || *match->knownHash == targetHash);
	}

	// The UDP keys our pending or just-answered requests to that server IP were sent with, each
	// once. Two listed servers can share an IP with different ports, and so different keys.
	std::vector<std::uint32_t> PendingKeysFrom(std::uint32_t serverIp, std::uint64_t now)
	{
		Expire(now);
		std::vector<std::uint32_t> keys;
		const auto add = [&keys, serverIp](std::uint32_t ip, std::uint32_t key) {
			if (ip == serverIp && std::find(keys.begin(), keys.end(), key) == keys.end()) {
				keys.push_back(key);
			}
		};
		for (const PendingEntry &entry : m_pending) {
			add(entry.serverIp, entry.serverKeyUdp);
		}
		for (const AnsweredKey &answered : m_answeredKeys) {
			add(answered.serverIp, answered.serverKeyUdp);
		}
		return keys;
	}

private:
	struct PendingEntry
	{
		std::uint32_t serverIp;
		std::uint32_t serverKeyUdp;
		std::uint32_t targetId;
		std::uint16_t sourceTcpPort;
		std::optional<Hash> knownHash;
		std::uint64_t sentAt;
	};
	struct TargetSeen
	{
		std::uint32_t targetId;
		std::uint64_t at;
	};
	struct ServerBudget
	{
		std::uint32_t serverIp;
		ServerRequestPacer pacer;
		std::deque<TargetSeen> targets;
	};
	struct Cooldown
	{
		std::uint32_t serverIp;
		std::uint32_t targetId;
		std::uint64_t until;
	};
	struct AnsweredKey
	{
		std::uint32_t serverIp;
		std::uint32_t serverKeyUdp;
		std::uint64_t until;
	};

	std::vector<PendingEntry>::iterator FindPending(std::uint32_t serverIp, std::uint32_t targetId)
	{
		return std::find_if(
			m_pending.begin(), m_pending.end(), [serverIp, targetId](const PendingEntry &entry) {
				return entry.serverIp == serverIp && entry.targetId == targetId;
			});
	}

	bool IsCoolingDown(std::uint32_t serverIp, std::uint32_t targetId, std::uint64_t now) const
	{
		return std::any_of(m_cooldowns.begin(), m_cooldowns.end(), [&](const Cooldown &cooldown) {
			return cooldown.serverIp == serverIp && cooldown.targetId == targetId &&
			       now < cooldown.until;
		});
	}

	// Unanswered requests expire into a cooldown for their target.
	void Expire(std::uint64_t now)
	{
		m_cooldowns.erase(std::remove_if(m_cooldowns.begin(),
					  m_cooldowns.end(),
					  [now](const Cooldown &cooldown) { return now >= cooldown.until; }),
			m_cooldowns.end());
		while (!m_answeredKeys.empty() && now >= m_answeredKeys.front().until) {
			m_answeredKeys.pop_front();
		}
		for (auto it = m_pending.begin(); it != m_pending.end();) {
			if (now >= it->sentAt && now - it->sentAt >= kForeignRequestTimeoutMs) {
				AddCooldown(it->serverIp,
					it->targetId,
					it->sentAt + kForeignRequestTimeoutMs + kForeignTargetCooldownMs);
				it = m_pending.erase(it);
			} else {
				++it;
			}
		}
	}

	void AddCooldown(std::uint32_t serverIp, std::uint32_t targetId, std::uint64_t until)
	{
		if (m_cooldowns.size() >= kMaxForeignCooldowns) {
			m_cooldowns.pop_front();
		}
		m_cooldowns.push_back({ serverIp, targetId, until });
	}

	ServerBudget &BudgetFor(std::uint32_t serverIp, std::uint64_t now)
	{
		const auto found = std::find_if(m_budgets.begin(),
			m_budgets.end(),
			[serverIp](const ServerBudget &budget) { return budget.serverIp == serverIp; });
		if (found != m_budgets.end()) {
			return *found;
		}
		if (m_budgets.size() >= kMaxForeignServers) {
			m_budgets.pop_front();
		}
		m_budgets.push_back({ serverIp, {}, {} });
		return m_budgets.back();
	}

	static void PruneTargets(ServerBudget &budget, std::uint64_t now)
	{
		while (!budget.targets.empty() && now >= budget.targets.front().at &&
			now - budget.targets.front().at >= kForeignTargetWindowMs) {
			budget.targets.pop_front();
		}
	}

	std::vector<PendingEntry> m_pending;
	std::deque<ServerBudget> m_budgets;
	std::deque<Cooldown> m_cooldowns;
	std::deque<AnsweredKey> m_answeredKeys;
};
} // namespace NatServerHolePunch
#endif // ENABLE_NATT_SERVER_COORDINATION
#endif // AMULE_NAT_SERVER_HOLE_PUNCH_H
