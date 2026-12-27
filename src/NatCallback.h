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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//
// The NAT callback of Lugdunum's eserver, which ed2k-server runs too (eMule wiki, "NatT protocol", section
// "eServer (Lugdunum)"), and its cross-server form (ed2k-server 0.9.86). Wire codecs plus the pure
// request/routing decisions; the opt-in login bit, the 0xA6 send and the 0xA7/0x37 receive live in
// ServerConnect.cpp, BaseClient.cpp, ClientUDPSocket.cpp and ServerSocket.cpp, all under
// ENABLE_NAT_TRAVERSAL. See docs/NAT_T_Protocol.md.
#ifndef AMULE_NAT_CALLBACK_H
#define AMULE_NAT_CALLBACK_H

#ifdef ENABLE_NAT_TRAVERSAL

#include "ArchSpecific.h"
#include "NetworkFunctions.h"                        // Needed for IsLowID
#include "NatPunch.h"                                // Needed for the rendezvous outcome bounds
#include "NetworkAddress.h"                          // Needed for CNetworkAddress
#include "ServerIdChange.h"                          // Needed for IdChangeFields
#include "ServerNatTIPv6.h"                          // Needed for ParseGlobalIPv6
#include "UdpObfuscationPolicy.h"                    // Needed for ServerWayUdpReady, AwaitsServerKey
#include "include/protocol/ed2k/Client2Server/TCP.h" // Needed for SRV_TCPFLG_NAT_CALLBACK
#include "include/protocol/ed2k/Client2Server/UDP.h" // Needed for SRV_UDPFLG_FOREIGN_NAT_CALLBACK

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <deque>
#include <tuple>
#include <utility>
#include <vector>

namespace NatCallback
{
using Hash = std::array<std::uint8_t, 16>;

// The NAT callback counts as active for this session only when both the 24-byte OP_IDCHANGE
// answering our opt-in and the server's 0x1000 TCP flag are present.
inline bool IsNatCallbackActive(const IdChangeFields &fields)
{
	return fields.hasYourPort && fields.hasTcpFlags && (fields.tcpFlags & SRV_TCPFLG_NAT_CALLBACK) != 0;
}

struct CallbackRequest
{
	std::uint32_t targetId;
	std::uint32_t requesterId;
};

// What became of an OP_NAT_CALLBACKREQUEST we tried to send.
enum class ERequestSend
{
	Sent,
	//! The server's pacer had no slot: it can go with the next free one.
	Paced,
	//! A reverse callback only: the server's UDP key is missing, and it can go once the key is there.
	AwaitsServerKey,
	//! ShouldRequestNatCallback() refused it.
	NotSent
};

// OP_NAT_CALLBACKREQUEST (0xA6) payload: Target ID, Requester ID, each a 4-byte little-endian
// eD2k uint32. Sent from BaseClient.cpp under ENABLE_NAT_TRAVERSAL (S6.3).
inline std::array<std::uint8_t, 8> BuildCallbackRequest(const CallbackRequest &request)
{
	std::array<std::uint8_t, 8> bytes{};
	PokeUInt32(bytes.data(), request.targetId);
	PokeUInt32(bytes.data() + 4, request.requesterId);
	return bytes;
}

struct CallbackRequestFacts
{
	std::uint32_t ourId = 0;
	std::uint32_t sourceId = 0;
	bool sameServer = false;
	bool serverCallbackCapable = false;
	// Mirrors CServerUDPSocket::SendPacket's own gate (ServerUDPSocket.cpp): without all three the
	// server will not accept an obfuscated UDP datagram at all, so sending one would be wasted.
	bool serverCryptLayerUdpEnabled = false;
	std::uint32_t serverKeyUdp = 0;
	bool serverSupportsObfuscationUdp = false;
	//! AwaitsFirstServerStatus(): serverSupportsObfuscationUdp is not known yet.
	bool awaitsFirstStatus = false;
};

// Whether to send OP_NAT_CALLBACKREQUEST for a LowID source: both ends must be LowID on the same,
// callback-capable server, and the server-way crypto preconditions must hold (S6.3).
inline bool ShouldRequestNatCallback(const CallbackRequestFacts &facts)
{
	if (!facts.sameServer || !facts.serverCallbackCapable) {
		return false;
	}
	if (!IsLowID(facts.ourId) || !IsLowID(facts.sourceId)) {
		return false;
	}
	// Every server that runs the callback gives a callback-capable client an odd LowID, so an
	// even one cannot answer and the request would be dropped silently.
	if ((facts.sourceId & 1) == 0) {
		return false;
	}
	return ServerWayUdpReady(
		facts.serverCryptLayerUdpEnabled, facts.serverKeyUdp, facts.serverSupportsObfuscationUdp);
}

// The request was held back only because the server's UDP key is missing, so it is owed once the
// key is recovered. The first status answer brings the key and the flags, so before it a server
// may still take the request.
inline bool NatCallbackAwaitsServerKey(CallbackRequestFacts facts)
{
	facts.serverSupportsObfuscationUdp = facts.serverSupportsObfuscationUdp || facts.awaitsFirstStatus;
	return AwaitsServerKey(facts, ShouldRequestNatCallback);
}

struct ServerWayDatagramFacts
{
	std::uint32_t sourceIp = 0;
	std::uint32_t serverIp = 0;
	bool serverCallbackCapable = false;
};

// Whether an inbound client-UDP-socket datagram is worth a DecryptReceivedServer attempt at all:
// source IP alone never authenticates it (S5), but it does gate whether trying is worthwhile.
inline bool IsServerWayDatagramFromOurServer(const ServerWayDatagramFacts &facts)
{
	return facts.serverCallbackCapable && facts.sourceIp == facts.serverIp;
}

struct LowIdServerSourceFacts
{
	bool originIsLocalServer = false;
	bool sourceServerIsOurCurrentServer = false;
	bool weAreLowId = false;
	bool serverCallbackCapable = false;
};

// Whether a LowID server source survives CanAddSource's LowID-while-firewalled drop. Such a server
// only sends them to a client whose opt-in it answered (NeoMule's CanLow2Low, made per server).
inline bool ShouldKeepLowIdServerSource(const LowIdServerSourceFacts &facts)
{
	return facts.originIsLocalServer && facts.sourceServerIsOurCurrentServer && facts.weAreLowId &&
	       facts.serverCallbackCapable;
}

struct ForwardedCallback
{
	bool ok = false;
	std::uint32_t seenIp = 0;
	std::uint16_t seenUdpPort = 0;
	std::uint32_t requesterId = 0;
	bool hasObfuscation = false;
	std::uint8_t obfuscationSettings = 0;
	Hash userHash{};

	//! The requester as its obfuscation part names it; unnamed without one.
	NatPunch::VouchedPeer Peer() const
	{
		return hasObfuscation ? NatPunch::VouchedPeer{ userHash, obfuscationSettings }
				      : NatPunch::VouchedPeer{};
	}
};

// OP_NAT_CALLBACKREQUESTED{,_UDP} (0x37 / 0xA7) forwarded payload: Seen IP (4), Seen Client UDP
// Port (2), Requester ID (4, may be 0), then an optional 17-byte obfuscation part (1-byte settings
// + 16-byte user hash). The wiki writes the port as "[uint16 4]"; the type is taken over the
// width, which no captured packet has confirmed yet. Trailing bytes are ignored.
inline ForwardedCallback ParseForwardedCallback(const std::uint8_t *data, std::size_t size)
{
	ForwardedCallback result;
	if (data == nullptr || size < 10) {
		return result;
	}
	result.ok = true;
	result.seenIp = PeekUInt32(data);
	result.seenUdpPort = PeekUInt16(data + 4);
	result.requesterId = PeekUInt32(data + 6);
	if (size >= 27) {
		result.hasObfuscation = true;
		result.obfuscationSettings = data[10];
		std::copy_n(data + 11, 16, result.userHash.begin());
	}
	return result;
}

struct CallbackDialTarget
{
	std::uint32_t provisionalUserId = 0;
	std::uint32_t ip = 0;
	std::uint16_t udpPort = 0;
};

// The forwarded IP/UDP tuple selects a route only; a peer ID is established by OP_HELLO.
inline CallbackDialTarget BuildCallbackDialTarget(const ForwardedCallback &callback)
{
	return { 0, callback.seenIp, callback.seenUdpPort };
}

template <typename Dialer> bool DispatchForwardedCallback(const ForwardedCallback &callback, Dialer &&dialer)
{
	if (!callback.ok) {
		return false;
	}
	std::forward<Dialer>(dialer)(callback);
	return true;
}

struct CallbackFailureKey
{
	std::uint32_t serverIp = 0;
	std::uint16_t serverPort = 0;
	std::uint32_t requesterId = 0;
	std::uint32_t endpointIp = 0;
	std::uint16_t endpointUdpPort = 0;

	bool operator<(const CallbackFailureKey &other) const
	{
		return std::tie(serverIp, serverPort, requesterId, endpointIp, endpointUdpPort) <
		       std::tie(other.serverIp,
			       other.serverPort,
			       other.requesterId,
			       other.endpointIp,
			       other.endpointUdpPort);
	}

	bool operator==(const CallbackFailureKey &other) const
	{
		return serverIp == other.serverIp && serverPort == other.serverPort &&
		       requesterId == other.requesterId && endpointIp == other.endpointIp &&
		       endpointUdpPort == other.endpointUdpPort;
	}
};

inline bool ShouldClearCallbackFailureAfterHello(const CallbackFailureKey &key, std::uint32_t actualPeerId)
{
	return key.requesterId == 0 || key.requesterId == actualPeerId;
}

template <typename ClearFailure>
bool ClearCallbackFailureAfterHello(
	const CallbackFailureKey &key, std::uint32_t actualPeerId, ClearFailure &&clearFailure)
{
	if (!ShouldClearCallbackFailureAfterHello(key, actualPeerId)) {
		return false;
	}
	std::forward<ClearFailure>(clearFailure)(key);
	return true;
}

class CallbackFailureMemory
{
public:
	static constexpr std::uint64_t CooldownMs = 10 * 60 * 1000;

	bool IsCoolingDown(const CallbackFailureKey &key, std::uint64_t nowMs)
	{
		PruneExpired(nowMs);
		return m_failures.find(key) != m_failures.end();
	}

	void RecordFailure(const CallbackFailureKey &key, std::uint64_t nowMs)
	{
		PruneExpired(nowMs);
		m_failures[key] = nowMs;
	}

	void Clear(const CallbackFailureKey &key) { m_failures.erase(key); }

private:
	void PruneExpired(std::uint64_t nowMs)
	{
		for (auto entry = m_failures.begin(); entry != m_failures.end();) {
			if (nowMs >= entry->second && nowMs - entry->second >= CooldownMs) {
				entry = m_failures.erase(entry);
			} else {
				++entry;
			}
		}
	}

	std::map<CallbackFailureKey, std::uint64_t> m_failures;
};

// Main-thread callback rendezvous state. The punch schedule, and the dial when it starts, open the
// pinhole; a small peer datagram every three seconds keeps it open, so a port-restricted NAT still
// admits the requester's dial, which comes only after the reverse callback reaches it. State ends
// on our dial's verified HELLO or after one minute; one whose dial could not start runs the minute.
struct CallbackRendezvousAction
{
	CallbackFailureKey key;
	std::uint32_t ip = 0;
	std::uint16_t udpPort = 0;
	//! NatPunch::PunchDue::cryptHash.
	std::optional<Hash> cryptHash;
};

// Whether a callback dial asks the server to forward our endpoint back to its requester. Not for
// a reverse callback (requester ID 0), and not for a forward that answers our own request: its
// requester is the target we asked about, which has our endpoint already.
inline bool ShouldRequestReverseCallback(std::uint32_t requesterId, bool answersOwnRequest)
{
	return requesterId != 0 && !answersOwnRequest;
}

class CCallbackRendezvous
{
public:
	static constexpr std::uint64_t KeepaliveIntervalMs = 3'000;
	static constexpr std::uint64_t LifetimeMs = 60'000;
	static constexpr std::size_t MaxPending = 20;
	//! How often a reverse that waits for the server's UDP key looks for it: each look finds the
	//! server in the list, and the requester's dial has only the rest of the minute.
	static constexpr std::uint64_t ServerKeyCheckMs = 1'000;

	bool Start(const CallbackFailureKey &key,
		std::uint32_t ip,
		std::uint16_t udpPort,
		std::uint64_t nowMs,
		const std::optional<Hash> &cryptHash = std::nullopt)
	{
		if (ip == 0 || udpPort == 0 || m_pending.find(key) != m_pending.end() ||
			m_pending.size() >= MaxPending) {
			return false;
		}
		Pending pending{ ip, udpPort, nowMs };
		pending.cryptHash = cryptHash;
		m_pending.emplace(key, pending);
		return true;
	}

	bool Complete(const CallbackFailureKey &key) { return m_pending.erase(key) != 0; }
	bool IsActive(const CallbackFailureKey &key) const { return m_pending.find(key) != m_pending.end(); }
	//! The reverse callback of @a key was held back. It is tried again from @a notBeforeMs on.
	void OweReverse(const CallbackFailureKey &key, std::uint64_t notBeforeMs = 0)
	{
		const auto entry = m_pending.find(key);
		if (entry != m_pending.end()) {
			entry->second.reverseOwed = true;
			entry->second.reverseNotBeforeMs = notBeforeMs;
		}
	}
	void SettleReverse(const CallbackFailureKey &key)
	{
		const auto entry = m_pending.find(key);
		if (entry != m_pending.end()) {
			entry->second.reverseOwed = false;
		}
	}
	std::vector<CallbackFailureKey> OwedReverses(std::uint64_t nowMs) const
	{
		std::vector<CallbackFailureKey> owed;
		for (const auto &[key, pending] : m_pending) {
			if (pending.reverseOwed && nowMs >= pending.reverseNotBeforeMs) {
				owed.push_back(key);
			}
		}
		return owed;
	}

	std::vector<CallbackRendezvousAction> Tick(std::uint64_t nowMs)
	{
		return Tick(nowMs, [](std::uint32_t, std::uint16_t) { return false; });
	}
	// @a scheduled(ip, udpPort): a punch schedule still punches that endpoint, so its keepalive is
	// skipped. Each step of a schedule punches the endpoint and then the step's port, which must
	// stay the last one sent to until the next step.
	template <typename Scheduled>
	std::vector<CallbackRendezvousAction> Tick(std::uint64_t nowMs, Scheduled &&scheduled)
	{
		std::vector<CallbackRendezvousAction> actions;
		for (auto entry = m_pending.begin(); entry != m_pending.end();) {
			Pending &pending = entry->second;
			if (nowMs >= pending.startedAtMs && nowMs - pending.startedAtMs >= LifetimeMs) {
				entry = m_pending.erase(entry);
				continue;
			}
			if (nowMs >= pending.nextKeepaliveAtMs) {
				if (!scheduled(pending.ip, pending.udpPort)) {
					actions.push_back({ entry->first,
						pending.ip,
						pending.udpPort,
						pending.cryptHash });
				}
				pending.nextKeepaliveAtMs = nowMs + KeepaliveIntervalMs;
			}
			++entry;
		}
		return actions;
	}

private:
	struct Pending
	{
		std::uint32_t ip;
		std::uint16_t udpPort;
		std::uint64_t startedAtMs;
		std::uint64_t nextKeepaliveAtMs = startedAtMs + KeepaliveIntervalMs;
		bool reverseOwed = false;
		std::uint64_t reverseNotBeforeMs = 0;
		std::optional<Hash> cryptHash;
	};

	std::map<CallbackFailureKey, Pending> m_pending;
};

inline bool ShouldDialForwardedCallback(const ForwardedCallback &callback, bool serverCallbackActive)
{
	return callback.ok && serverCallbackActive && callback.seenIp != 0 && callback.seenUdpPort != 0;
}

enum class EForwardedCallbackAction
{
	Dial,
	//! No dial: the reverse callback goes again, and the rendezvous punches on.
	RepeatReverse,
	Ignore
};

// A rendezvous that still runs has its dial in flight, or punches waiting for the requester's: a
// second dial to that endpoint would make the requester's SYN ambiguous, which is refused. Its
// requester asking again means our reverse was lost, so it goes again, failure cooldown or not.
inline EForwardedCallbackAction ChooseForwardedCallbackAction(bool rendezvousRuns, bool coolingDown)
{
	if (rendezvousRuns) {
		return EForwardedCallbackAction::RepeatReverse;
	}
	return coolingDown ? EForwardedCallbackAction::Ignore : EForwardedCallbackAction::Dial;
}

// A failed dial asks for the reverse callback when ShouldRequestReverseCallback() allows it.
template <typename RecordFailure, typename RequestCallback>
bool HandleCallbackDialFailure(const CallbackFailureKey &key,
	RecordFailure &&recordFailure,
	RequestCallback &&requestCallback,
	bool answersOwnRequest = false)
{
	std::forward<RecordFailure>(recordFailure)(key);
	if (!ShouldRequestReverseCallback(key.requesterId, answersOwnRequest)) {
		return false;
	}
	std::forward<RequestCallback>(requestCallback)(key.requesterId);
	return true;
}

template <typename StartDial,
	typename RecordFailure,
	typename RequestCallback,
	typename RemoveTemporaryClient>
bool RunCallbackDialApplication(const CallbackFailureKey &key,
	StartDial &&startDial,
	RecordFailure &&recordFailure,
	RequestCallback &&requestCallback,
	RemoveTemporaryClient &&removeTemporaryClient,
	bool answersOwnRequest = false)
{
	if (std::forward<StartDial>(startDial)()) {
		return true;
	}
	HandleCallbackDialFailure(key,
		std::forward<RecordFailure>(recordFailure),
		std::forward<RequestCallback>(requestCallback),
		answersOwnRequest);
	std::forward<RemoveTemporaryClient>(removeTemporaryClient)();
	return false;
}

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
		if (m_entries.size() >= NatPunch::kMaxPendingRendezvous) {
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
		return now >= entry.notedAt && now - entry.notedAt >= NatPunch::kRendezvousOutcomeTtlMs;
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
		return sentAt && now >= *sentAt && now - *sentAt < NatPunch::kRendezvousOutcomeTtlMs;
	}

private:
	std::optional<std::uint64_t> m_sentAt;
	unsigned m_resends = 0;
};

// Cross-server NAT callback (ed2k-server 0.9.86): a client asks the server of a LowID source on
// another server to wake that source, which then punches towards us and waits to be dialled.

// OP_NAT_CALLBACKREQUEST to a foreign server: <target_id 4><0 4><crypt 1>[<hash 16>]. Requester ID 0
// marks it foreign; crypt is our (CT_SERVER_FLAGS >> 9) & 7. Our user hash follows when we support the
// crypt layer, so the server can pass it on in the wake and the target can key its punches
// (andrey23127/ed2k-server#68). Servers read only the first 9 bytes until they forward it.
inline std::vector<std::uint8_t> BuildForeignCallbackRequest(
	std::uint32_t targetId, std::uint8_t crypt, const Hash &ourHash)
{
	std::vector<std::uint8_t> bytes(9);
	PokeUInt32(bytes.data(), targetId);
	bytes[8] = crypt;
	if ((crypt & 0x01) != 0) {
		bytes.insert(bytes.end(), ourHash.begin(), ourHash.end());
	}
	return bytes;
}

// The request over IPv6 (ed2k-server 0.9.92): the same bytes, always with our hash. The server refuses
// it without, as it names us to the target by that hash and our IPv6 endpoint.
inline std::vector<std::uint8_t> BuildForeignCallbackRequestIPv6(
	std::uint32_t targetId, std::uint8_t crypt, const Hash &ourHash)
{
	std::vector<std::uint8_t> bytes = BuildForeignCallbackRequest(targetId, crypt, ourHash);
	if (bytes.size() == 9) {
		bytes.insert(bytes.end(), ourHash.begin(), ourHash.end());
	}
	return bytes;
}

struct ForeignCallbackAnswer
{
	std::uint32_t targetIp = 0;
	std::uint16_t targetUdpPort = 0;
	std::uint32_t targetId = 0;
	std::uint8_t crypt = 0;
	Hash targetHash{};
	//! The target's address in an answer over IPv6, whose targetIp is 0.
	CNetworkAddress targetIPv6 = CNetworkAddress::Absent();

	//! The punches and the dial are keyed as for a forward that carries its hash.
	NatPunch::VouchedPeer Peer() const
	{
		return NatPunch::VouchedPeer{ targetHash, static_cast<std::uint8_t>(crypt & 0x07) };
	}
};

// The server's 0xA7 answer is a forward with its obfuscation part: <target_ip 4><target_udp_port 2>
// <target_id 4><crypt 1><hash 16>. It always carries the hash, so any other length is not an answer
// to our request. Nor is one with target UDP port 0, which names nothing to punch or dial.
inline std::optional<ForeignCallbackAnswer> ParseForeignCallbackAnswer(
	const std::uint8_t *data, std::size_t size)
{
	if (data == nullptr || size != 27) {
		return std::nullopt;
	}
	const NatCallback::ForwardedCallback forward = NatCallback::ParseForwardedCallback(data, size);
	if (forward.seenUdpPort == 0) {
		return std::nullopt;
	}
	return ForeignCallbackAnswer{ forward.seenIp,
		forward.seenUdpPort,
		forward.requesterId,
		forward.obfuscationSettings,
		forward.userHash,
		CNetworkAddress::Absent() };
}

// The answer over IPv6: the IPv4 one with address and port zero, then <target_ip6 16><target_udp6 2>.
inline std::optional<ForeignCallbackAnswer> ParseForeignCallbackAnswerIPv6(
	const std::uint8_t *data, std::size_t size)
{
	if (data == nullptr || size != 45) {
		return std::nullopt;
	}
	const NatCallback::ForwardedCallback forward = NatCallback::ParseForwardedCallback(data, 27);
	const CNetworkAddress address = ServerNatTIPv6::ParseGlobalIPv6(data + 27);
	const std::uint16_t udpPort = PeekUInt16(data + 43);
	if (address.IsAbsent() || udpPort == 0) {
		return std::nullopt;
	}
	return ForeignCallbackAnswer{
		0, udpPort, forward.requesterId, forward.obfuscationSettings, forward.userHash, address
	};
}

struct ForeignRequestFacts
{
	std::uint32_t sourceId = 0;
	bool sourceServerIsOurs = false;
	bool serverTakesForeignCallback = false;
	std::uint16_t ourUdpPort = 0;
	bool weSupportCryptLayer = false;
	bool weRequireCryptLayer = false;
	bool sourceSupportsCryptLayer = false;
	bool sourceRequiresCryptLayer = false;
	//! Its crypt options are unknown, as for a source from a server's UDP source answer (0x9B).
	bool sourceCryptUnknown = false;
};

// A LowID source on another server that takes the request, and odd: on both server families only a
// client that set 0x1000, which a cross-server wake needs, is odd. Our own ID does not matter: the
// server answers the address the request came from.
inline bool ShouldRequestForeignCallback(const ForeignRequestFacts &facts)
{
	// The server answers nothing when one side requires the crypt layer and the other lacks it. With
	// the source's crypt options unknown, its answer (0xA7) is the verdict and brings them.
	const bool cryptMismatch =
		(facts.weRequireCryptLayer && !facts.sourceSupportsCryptLayer && !facts.sourceCryptUnknown) ||
		(facts.sourceRequiresCryptLayer && !facts.weSupportCryptLayer);
	return !facts.sourceServerIsOurs && facts.serverTakesForeignCallback && facts.ourUdpPort != 0 &&
	       !cryptMismatch && IsLowID(facts.sourceId) && (facts.sourceId & 1) != 0;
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
// A request over IPv6 follows the IPv4 one that brought no stream by then: the server waits up to 3 s
// for the target's 0x9F, and the dial after its answer gets NatServerHolePunch::kIPv6FallbackDialDelayMs,
// with a second for the round trips.
constexpr std::uint64_t kForeignIPv6DelayMs = 6'000;
// It is tried again this long after, while the server's key for our /64 is still missing or the request
// limits hold it back.
constexpr std::uint64_t kForeignIPv6RetryMs = 5'000;
constexpr std::size_t kMaxForeignPending = 32;
constexpr std::size_t kMaxForeignServers = 64;
constexpr std::size_t kMaxForeignCooldowns = 256;

// Cross-server requests in flight, their per-server limits, and the cooldown of unanswered targets. A
// server limits the requests of our IPv4 and of our IPv6 apart, so each family has its own instance.
template <typename ServerAddress> class BasicForeignCallbackRequests
{
public:
	struct Pending
	{
		std::uint16_t sourceTcpPort = 0;
	};

	// True when the request may go out now; it is then pending for its answer.
	bool TryStart(const ServerAddress &serverIp,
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
	std::optional<Pending> TakeAnswer(const ServerAddress &serverIp,
		std::uint32_t targetId,
		const Hash &targetHash,
		std::uint64_t now)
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
	bool AnswersPending(const ServerAddress &serverIp,
		std::uint32_t targetId,
		const Hash &targetHash,
		std::uint64_t now)
	{
		Expire(now);
		const auto match = FindPending(serverIp, targetId);
		return match != m_pending.end() && (!match->knownHash || *match->knownHash == targetHash);
	}

	// The UDP keys our pending or just-answered requests to that server IP were sent with, each
	// once. Two listed servers can share an IP with different ports, and so different keys.
	std::vector<std::uint32_t> PendingKeysFrom(const ServerAddress &serverIp, std::uint64_t now)
	{
		Expire(now);
		std::vector<std::uint32_t> keys;
		const auto add = [&keys, &serverIp](const ServerAddress &ip, std::uint32_t key) {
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
		ServerAddress serverIp;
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
		ServerAddress serverIp;
		ServerRequestPacer pacer;
		std::deque<TargetSeen> targets;
	};
	struct Cooldown
	{
		ServerAddress serverIp;
		std::uint32_t targetId;
		std::uint64_t until;
	};
	struct AnsweredKey
	{
		ServerAddress serverIp;
		std::uint32_t serverKeyUdp;
		std::uint64_t until;
	};

	typename std::vector<PendingEntry>::iterator FindPending(
		const ServerAddress &serverIp, std::uint32_t targetId)
	{
		return std::find_if(
			m_pending.begin(), m_pending.end(), [&serverIp, targetId](const PendingEntry &entry) {
				return entry.serverIp == serverIp && entry.targetId == targetId;
			});
	}

	bool IsCoolingDown(const ServerAddress &serverIp, std::uint32_t targetId, std::uint64_t now) const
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

	void AddCooldown(const ServerAddress &serverIp, std::uint32_t targetId, std::uint64_t until)
	{
		if (m_cooldowns.size() >= kMaxForeignCooldowns) {
			m_cooldowns.pop_front();
		}
		m_cooldowns.push_back({ serverIp, targetId, until });
	}

	ServerBudget &BudgetFor(const ServerAddress &serverIp, std::uint64_t now)
	{
		const auto found = std::find_if(m_budgets.begin(),
			m_budgets.end(),
			[&serverIp](const ServerBudget &budget) { return budget.serverIp == serverIp; });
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

using ForeignCallbackRequests = BasicForeignCallbackRequests<std::uint32_t>;
using ForeignCallbackRequestsIPv6 = BasicForeignCallbackRequests<CNetworkAddress>;

} // namespace NatCallback

#endif // ENABLE_NAT_TRAVERSAL

#endif // AMULE_NAT_CALLBACK_H
