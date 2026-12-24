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
// The server UDP socket over IPv6, for one exchange only: OP_GLOBSERVSTATREQ out to the connected
// server's ST_IPV6, OP_GLOBSERVSTATRES back, plain on TCP+4 or as the obfuscated crypt ping on
// TCP+12. Another server gets the crypt ping only, for the key a cross-server NAT callback over IPv6
// needs (ForeignKeyPings). Pure decisions, no socket. Searches and source requests of every server
// stay on IPv4, and so does the failure counter.

#ifndef AMULE_SERVER_UDP_IPV6_H
#define AMULE_SERVER_UDP_IPV6_H

#include "NetworkAddress.h"
#include "PeerAddressing.h" // Needed for CanKeyEd2kUdpOnIPv6
#include "ServerNatTIPv6.h" // Needed for ObfuscatedOverIPv6
#include "Types.h"          // Needed by Constants.h

#include <common/Macros.h>                   // Needed for SEC2MS
#include <protocol/Protocols.h>              // Needed for OP_EDONKEYPROT
#include <protocol/ed2k/Client2Server/UDP.h> // Needed for OP_GLOBSERVSTATRES
#include <protocol/ed2k/Constants.h>         // Needed for UDPSERVSTATREASKTIME

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace ServerUDPIPv6
{
struct PingFacts
{
	// The connected server's ST_IPV6, as ServerNatTIPv6::ParseGlobalIPv6() read it: Absent unless it
	// announced one. The server's ST_NATT_IPV6 is deliberately not a fact: its bit 0x01 is for the
	// 0x9F keepalive, and the status request needs only that the server announced an address.
	CNetworkAddress serverIPv6;
	// The server IP filter refuses serverIPv6 (the server hands out the address and it may be a
	// third party's, so the filter checks it as it does for the keepalive).
	bool serverIPv6Filtered = false;
	// The server UDP socket is bound to IPv6 (the policy may keep it on IPv4).
	bool socketIPv6Open = false;
	// The IPv6 of ours the request leaves from, pinned as a NAT-T datagram
	// (PeerAddressing::NatTSourceIPv6()): the source the obfuscated 0x9F leaves from and the /64
	// key is stamped with, which is what makes the answer arrive on the key's own /64.
	CNetworkAddress ownIPv6;
};

// Whether to send one plain OP_GLOBSERVSTATREQ to the connected server's IPv6, besides the IPv4
// one. A proxy is not a fact: CMuleUDPSocket::SendTo() already discards every IPv6 datagram of a
// socket that has one, since the SOCKS5 relay carries IPv4 only, and a second check here could
// disagree.
inline bool ShouldPingServerOverIPv6(const PingFacts &facts)
{
	return PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.serverIPv6) && !facts.serverIPv6Filtered &&
	       facts.socketIPv6Open && PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.ownIPv6);
}

// How the status request goes: the plain extended 0x96 to TCP+4, or the raw crypt ping to TCP+12
// whose reply is encrypted with the ping's challenge.
enum class StatusRoute
{
	Plain,
	Obfuscated
};

struct RouteFacts
{
	// The connected server's ST_NATT_IPV6: bit 0x02 is set only when both of its IPv6 obfuscated
	// listeners (TCP+12 and TCP+14) bound.
	std::uint8_t serverNattIPv6Flags = 0;
	// thePrefs::IsServerCryptLayerUDPEnabled().
	bool serverCryptLayerUDPEnabled = false;
	// The previous obfuscated crypt ping went out without an answer within its window (see
	// ObfuscatedChallengeInFlightTimedOut()): the next request falls back to the plain request,
	// as the IPv4 crypt ping does after its unanswered round.
	bool obfuscatedInFlightTimedOut = false;
};

// The answer window the IPv4 obfuscated ping gets before the plain fallback: ServerList.cpp gives
// it 20 s (SetLastPingedTime((currentTime - UDPSERVSTATREASKTIME) + 20)). The IPv6 crypt ping gets
// the same window.
constexpr std::uint64_t kIPv6ObfuscatedRoundWindowMs = 20'000;

// Whether the obfuscated crypt ping sent at @a sentMs (GetTickCount64(); 0 when none is in flight)
// went unanswered past its window. No crypt ping in flight never times out.
inline bool ObfuscatedChallengeInFlightTimedOut(
	std::uint64_t sentMs, std::uint64_t nowMs, std::uint64_t windowMs = kIPv6ObfuscatedRoundWindowMs)
{
	return sentMs != 0 && nowMs >= sentMs + windowMs;
}

// Whether the 5 s tick sends the plain fallback for the connected server's crypt ping: the crypt
// ping is past its window unanswered and no plain request is in flight (the once-ness; the plain
// answer retires the obfuscated slot, so the tick does not repeat). The window reason is stated
// here once: an armed crypt ping past its window counts as unanswered, on the GetTickCount64 ms
// clock of the socket, not on the whole wall seconds of the IPv4 branch's wait.
inline bool ShouldSendIPv6PlainFallback(std::uint64_t sentMs,
	std::uint64_t nowMs,
	bool plainRequestInFlight,
	std::uint64_t windowMs = kIPv6ObfuscatedRoundWindowMs)
{
	return ObfuscatedChallengeInFlightTimedOut(sentMs, nowMs, windowMs) && !plainRequestInFlight;
}

// The route of one status request, once ShouldPingServerOverIPv6() allowed it. Obfuscated only
// when the server announced it takes the crypt ping over IPv6 and the server UDP crypt layer is
// enabled; otherwise the plain request, as before. Our own public IP is no condition here: the
// /64 key is stamped with our /64, which ShouldPingServerOverIPv6() already requires. The route
// facts of one request (plain fallback or timed out) are RequestRouteIsPlain().
inline StatusRoute ChooseStatusRoute(const RouteFacts &facts)
{
	if (facts.obfuscatedInFlightTimedOut) {
		return StatusRoute::Plain;
	}
	return ServerNatTIPv6::ObfuscatedOverIPv6(facts.serverNattIPv6Flags) &&
			       facts.serverCryptLayerUDPEnabled
		       ? StatusRoute::Obfuscated
		       : StatusRoute::Plain;
}

// The route facts of one status request: the plain fallback (the tick's clock) forces the plain
// route even while the window check still reads false, and a timed-out crypt ping forces it too.
inline bool RequestRouteIsPlain(bool plainFallback, bool timedOut)
{
	return plainFallback || timedOut;
}

// The ServerList fallback branch, the one that runs after an unanswered IPv4 crypt round.
struct FallbackFacts
{
	// The IPv4 crypt ping of this round is still pending: the obfuscated branch ran ~20 s ago and
	// already sent the IPv6 request, in whichever route it chose.
	bool cryptRoundAlreadyAskedIPv6 = false;
};

// Whether the fallback (plain) round asks the connected server's IPv6 for its status besides the
// IPv4 request. One round asks IPv6 once: when the obfuscated branch already asked, that ask
// stands. An armed crypt ping past its window is the tick's own fallback
// (ShouldSendIPv6PlainFallback()), not this branch's: an answered IPv4 crypt ping clears
// CryptPingReplyPending and reschedules the round for hours, so this branch would never run for
// it.
inline bool ShouldPingIPv6InFallback(const FallbackFacts &facts)
{
	return !facts.cryptRoundAlreadyAskedIPv6;
}

// The crypt ping datagram: the nonzero @a challenge as 4 little-endian bytes, then at most 15
// bytes of @a padding (the server takes 4..=19 bytes). It is sent as is: CPacket only carries
// the raw bytes, which are not read as a protocol and an opcode, and nothing is encrypted.
inline std::vector<std::uint8_t> BuildCryptPing(
	std::uint32_t challenge, const std::vector<std::uint8_t> &padding)
{
	std::vector<std::uint8_t> ping;
	for (unsigned i = 0; i < 4; ++i) {
		ping.push_back(static_cast<std::uint8_t>(challenge >> (8 * i)));
	}
	ping.insert(ping.end(),
		padding.begin(),
		padding.begin() + static_cast<std::ptrdiff_t>(padding.size() < 15 ? padding.size() : 15));
	return ping;
}

// The challenges of the two requests in flight. Each has its own slot, so the plain request and the
// crypt ping of one round never invalidate each other; 0 is none.
struct StatusChallenges
{
	std::uint32_t plain = 0;
	std::uint32_t obfuscated = 0;
	// When the obfuscated slot was armed (GetTickCount64(); 0 when none), cleared with it.
	std::uint64_t obfuscatedSentMs = 0;

	// One answer per request.
	bool TakePlain(std::uint32_t challenge)
	{
		if (plain == 0 || challenge != plain) {
			return false;
		}
		plain = 0;
		return true;
	}
	bool TakeObfuscated(std::uint32_t challenge)
	{
		if (obfuscated == 0 || challenge != obfuscated) {
			return false;
		}
		obfuscated = 0;
		obfuscatedSentMs = 0;
		return true;
	}
	void Clear()
	{
		plain = 0;
		obfuscated = 0;
		obfuscatedSentMs = 0;
	}
};

// A plain answer retires the obfuscated slot: the round's status is learned, and a timed-out
// crypt ping must not keep the route plain forever -- the next round asks obfuscated once more,
// as the IPv4 crypt ping does after its plain answer. A late crypt answer to the retired slot is
// refused. Stated once here; CServerUDPSocket::OnIPv6PacketReceived() calls it, the tests pin it.
inline void RetireObfuscatedOnPlainAnswer(StatusChallenges &challenges)
{
	challenges.obfuscated = 0;
	challenges.obfuscatedSentMs = 0;
}

// A crypt answer retires the plain request in flight the same way. Otherwise a lost plain
// fallback keeps the plain slot armed, and ShouldSendIPv6PlainFallback() skips the next crypt
// ping's fallback.
inline void RetirePlainOnObfuscatedAnswer(StatusChallenges &challenges)
{
	challenges.plain = 0;
}

// Where a server answers the crypt ping, and where the ping goes: its TCP port + 12.
constexpr std::uint16_t kCryptPingPortOffset = 12;

// What a cross-server request over IPv6 does about a server that has not described itself since aMule
// started. Its description, which names its IPv6, follows a status round, and after a restart that can
// be hours away while the IPv4 request already works from server.met.
enum class DescriptionStep
{
	Ask,
	Wait,
	GiveUp
};
constexpr std::uint64_t kDescriptionWaitMs = 15'000;
constexpr std::uint64_t kDescriptionReaskMs = 600'000;
inline DescriptionStep NextDescriptionStep(std::uint64_t askedAtMs, std::uint64_t nowMs)
{
	if (askedAtMs == 0 || (nowMs >= askedAtMs && nowMs - askedAtMs >= kDescriptionReaskMs)) {
		return DescriptionStep::Ask;
	}
	return nowMs < askedAtMs + kDescriptionWaitMs ? DescriptionStep::Wait : DescriptionStep::GiveUp;
}

// Whether the key another server gave us for our /64 is due for a new ping. No status round renews it,
// as one does the IPv4 key, and a restarted server may use another one. The old key is used meanwhile.
inline bool ForeignKeyIsOld(std::uint64_t keyAtMs, std::uint64_t nowMs)
{
	return nowMs >= keyAtMs &&
	       nowMs - keyAtMs >= SEC2MS(static_cast<std::uint64_t>(UDPSERVSTATREASKTIME));
}

// The crypt pings to servers we are not connected to, sent when a source of theirs needs the key for our
// /64. The address comes from the server and may be a third party's, so a few unanswered ones end in a
// pause.
class ForeignKeyPings
{
public:
	struct ServerId
	{
		std::uint32_t ip = 0;
		std::uint16_t port = 0;
		bool operator==(const ServerId &other) const { return ip == other.ip && port == other.port; }
	};

	static constexpr std::uint64_t kRetryMs = 5'000;
	static constexpr unsigned kTries = 3;
	static constexpr std::uint64_t kPauseMs = 600'000;
	static constexpr std::size_t kMaxServers = 64;

	// Whether a ping to @a server may go now.
	bool MaySend(const ServerId &server, std::uint64_t now) const
	{
		const auto entry = Find(server);
		return entry == m_entries.end() ||
		       Elapsed(*entry, now) >= (entry->unanswered < kTries ? kRetryMs : kPauseMs);
	}
	void NoteSent(const ServerId &server,
		const CNetworkAddress &address,
		std::uint32_t challenge,
		std::uint64_t now)
	{
		Entry sent{ server, address, challenge, now, 1 };
		const auto entry = Find(server);
		if (entry != m_entries.end()) {
			sent.unanswered = entry->unanswered < kTries ? entry->unanswered + 1 : 1;
			m_entries.erase(entry);
		} else if (m_entries.size() >= kMaxServers) {
			m_entries.pop_front();
		}
		m_entries.push_back(sent);
	}
	// The challenges that may key a datagram from @a source: listed servers can share an IPv6 address.
	std::vector<std::uint32_t> ChallengesFor(
		const CNetworkAddress &source, std::uint16_t sourcePort) const
	{
		std::vector<std::uint32_t> challenges;
		for (const Entry &entry : m_entries) {
			if (SentTo(entry, source, sourcePort)) {
				challenges.push_back(entry.challenge);
			}
		}
		return challenges;
	}
	// The server whose ping this answers, once.
	std::optional<ServerId> Take(
		const CNetworkAddress &source, std::uint16_t sourcePort, std::uint32_t challenge)
	{
		const auto entry = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry &sent) {
			return SentTo(sent, source, sourcePort) && sent.challenge == challenge;
		});
		if (entry == m_entries.end()) {
			return std::nullopt;
		}
		const ServerId server = entry->server;
		m_entries.erase(entry);
		return server;
	}

private:
	struct Entry
	{
		ServerId server;
		CNetworkAddress address;
		std::uint32_t challenge;
		std::uint64_t sentAt;
		unsigned unanswered;
	};
	static std::uint64_t Elapsed(const Entry &entry, std::uint64_t now)
	{
		return now >= entry.sentAt ? now - entry.sentAt : 0;
	}
	static bool SentTo(const Entry &entry, const CNetworkAddress &source, std::uint16_t sourcePort)
	{
		return entry.address == source &&
		       sourcePort == static_cast<std::uint16_t>(entry.server.port + kCryptPingPortOffset);
	}
	std::deque<Entry>::const_iterator Find(const ServerId &server) const
	{
		return std::find_if(m_entries.begin(), m_entries.end(), [&server](const Entry &entry) {
			return entry.server == server;
		});
	}
	std::deque<Entry> m_entries;
};

struct StatusReplyFacts
{
	// A server connection is up; the other fields describe that server.
	bool serverConnected = false;
	// Its ST_IPV6.
	CNetworkAddress announcedIPv6;
	// Where the datagram came from.
	CNetworkAddress source;
	std::uint16_t sourcePort = 0;
	// The server's TCP port + 4, where it answers from.
	std::uint16_t serverUdpPort = 0;
	// The server's TCP port + 12, where it answers the crypt ping from.
	std::uint16_t serverObfuscatedUdpPort = 0;
	// The first two bytes of the datagram, which this branch reads plain.
	std::uint8_t protocol = 0;
	std::uint8_t opcode = 0;
};

// Whether an IPv6 datagram on the server socket is the status answer of the connected server: its
// announced address and UDP port exactly, protocol 0xE3 and opcode 0x97, and nothing else. The
// socket takes IPv6 from anyone once it is dual-stack, so every other sender or opcode (search
// results and found sources included, whose sources are IPv4) is dropped without effect.
inline bool AcceptsServerStatusReplyOverIPv6(const StatusReplyFacts &facts)
{
	return facts.serverConnected && facts.protocol == OP_EDONKEYPROT &&
	       facts.opcode == OP_GLOBSERVSTATRES &&
	       PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.announcedIPv6) &&
	       facts.source == facts.announcedIPv6 && facts.serverUdpPort != 0 &&
	       facts.sourcePort == facts.serverUdpPort;
}

// Whether an IPv6 datagram on the server socket comes from where the connected server answers the
// crypt ping: its announced address at TCP+12, exactly. The datagram is encrypted, so only its
// source is known; AcceptsObfuscatedStatusReplyOverIPv6() judges what it decrypts to.
inline bool AcceptsObfuscatedStatusSourceOverIPv6(const StatusReplyFacts &facts)
{
	return facts.serverConnected && PeerAddressing::CanKeyEd2kUdpOnIPv6(facts.announcedIPv6) &&
	       facts.source == facts.announcedIPv6 && facts.serverObfuscatedUdpPort != 0 &&
	       facts.sourcePort == facts.serverObfuscatedUdpPort;
}

struct ObfuscatedReplyFacts
{
	// The first two bytes of the decrypted datagram.
	std::uint8_t protocol = 0;
	std::uint8_t opcode = 0;
	// The challenge the reply echoes, and the one of the crypt ping in flight (0 if none).
	std::uint32_t challenge = 0;
	std::uint32_t armedChallenge = 0;
};

// Whether a decrypted datagram is the answer to our crypt ping: protocol 0xE3, opcode 0x97 and the
// challenge of the ping in flight.
inline bool AcceptsObfuscatedStatusReplyOverIPv6(const ObfuscatedReplyFacts &facts)
{
	return facts.protocol == OP_EDONKEYPROT && facts.opcode == OP_GLOBSERVSTATRES &&
	       facts.armedChallenge != 0 && facts.challenge == facts.armedChallenge;
}
} // namespace ServerUDPIPv6

#endif // AMULE_SERVER_UDP_IPV6_H
