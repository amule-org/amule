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
// What every rendezvous path shares: the punch schedule and port sweep, the paths, their outcomes,
// and the budgets for what a server or a peer makes us do. See docs/NAT_T_Protocol.md.

#ifndef AMULE_NAT_PUNCH_H
#define AMULE_NAT_PUNCH_H

#ifdef ENABLE_NAT_TRAVERSAL

#include "ArchSpecific.h"
#include "PeerAddressing.h"       // Needed for FindOnlyAtAddress, kRendezvousEndpointTtlMs
#include "SourceRoutePolicy.h"    // Needed for EConnectionOpener
#include "UdpObfuscationPolicy.h" // Needed for ClientCryptHash

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace NatPunch
{

using Hash = std::array<std::uint8_t, 16>;
using IPv4 = std::array<std::uint8_t, 4>;

// A punch reply is accepted, and a punch schedule lasts, as long as the endpoint stays expected.
constexpr std::uint64_t kExpectedEndpointTtlMs = PeerAddressing::kRendezvousEndpointTtlMs;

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
			m_seen.pop_front();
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
	std::deque<Entry> m_seen;
};

// A server can point us at any IP; cap server-directed punches and dials. 20/minute
// accommodates normal multi-source use while bounding the reach of a hostile server.
constexpr std::uint64_t kActionWindowMs = 60'000;
constexpr std::size_t kMaxActionsPerWindow = 20;

// One budget for every punch and dial a rendezvous orders: a 0x61 we did not ask for, a wake, a NAT
// callback forward, a cross-server answer and a punch we answer. They are the same risk: someone
// else chooses our next action. A 0x61 that answers our own 0x60 is not counted here: our 0x60
// spend a budget of their own as they go out (CServerConnect::LowIdHolePunchRequestLimiter()).
class ActionRateLimiter
{
public:
	explicit ActionRateLimiter(std::size_t maxActions = kMaxActionsPerWindow) noexcept
	: m_maxActions(maxActions)
	{
	}

	bool Admit(std::uint64_t now)
	{
		Evict(now);
		if (m_events.size() >= m_maxActions) {
			return false;
		}
		m_events.push_back(now);
		return true;
	}

	//! After a refusal: how many to log now, this one included, at most once a window.
	std::optional<std::uint32_t> TakeRefusalReport(std::uint64_t now)
	{
		++m_refused;
		return TakeHeldRefusals(now);
	}

	//! The refusals not logged yet, once a window after the last line. Also called after an
	//! admitted action, so the last refusals of a burst are logged too.
	std::optional<std::uint32_t> TakeHeldRefusals(std::uint64_t now)
	{
		if (m_refused == 0 ||
			(m_reportedAt && now >= *m_reportedAt && now - *m_reportedAt < kActionWindowMs)) {
			return std::nullopt;
		}
		m_reportedAt = now;
		const std::uint32_t refused = m_refused;
		m_refused = 0;
		return refused;
	}

private:
	void Evict(std::uint64_t now)
	{
		while (!m_events.empty() && now >= m_events.front() &&
			now - m_events.front() >= kActionWindowMs) {
			m_events.pop_front();
		}
	}
	std::size_t m_maxActions;
	std::deque<std::uint64_t> m_events;
	std::uint32_t m_refused = 0;
	std::optional<std::uint64_t> m_reportedAt;
};

//! Why an IPv4 punch schedule does not start, or None.
enum class IPv4PunchRefusal
{
	None,
	//! We require obfuscation, and the rendezvous gave no hash to obfuscate the punches with.
	NoCryptHash,
	//! We require obfuscation, and have no key IP for the peer to obfuscate the punches with.
	NoKey
};

//! Under "require obfuscation" every punch is obfuscated, with the peer's hash and our IP as the
//! peer sees it. Without either, each punch would be dropped as it is sent, after the schedule had
//! spent the address's sweep budget. The IPv6 punch refuses the same way (ShouldPunchIPv6()).
inline IPv4PunchRefusal IPv4PunchRefusalOf(bool cryptRequired, bool hasCryptHash, bool canKey) noexcept
{
	if (!cryptRequired) {
		return IPv4PunchRefusal::None;
	}
	if (!hasCryptHash) {
		return IPv4PunchRefusal::NoCryptHash;
	}
	return canKey ? IPv4PunchRefusal::None : IPv4PunchRefusal::NoKey;
}

//! The refusal as a log phrase.
inline const char *IPv4PunchRefusalText(IPv4PunchRefusal refusal) noexcept
{
	switch (refusal) {
	case IPv4PunchRefusal::NoCryptHash:
		return "it takes no obfuscation, which we require";
	case IPv4PunchRefusal::NoKey:
		return "we have no key IP to obfuscate them with, which we require";
	case IPv4PunchRefusal::None:
		break;
	}
	return "";
}

// What a rendezvous told us about the peer, so a dial or a punch to it can be obfuscated from its
// first frame.
struct VouchedPeer
{
	Hash userHash{};
	std::optional<std::uint8_t> cryptOptions;
	//! The NAT-T transports the peer itself names for a dial to its IPv6, as connect-options bits
	//! (a 0x11 with its caps flag). Absent when the frame carries no transport list (no caps flag);
	//! 0 when the list is empty, and then nothing is dialled.
	std::optional<std::uint8_t> ipv6Transports;

	std::optional<Hash> CryptHash() const { return ClientCryptHash(userHash, cryptOptions.value_or(0)); }
};

// The one entry for this address, or end() when it has none or several.
template <typename Entries> auto FindOnlyAtAddress(Entries &entries, const IPv4 &peerIP)
{
	return PeerAddressing::FindOnlyAtAddress(entries.begin(),
		entries.end(),
		[&peerIP](const auto &entry) { return entry.peerIP == peerIP; });
}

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
// KadRequester is the rendezvous we ask a Kad source's buddy for. DirectUdp is an
// OP_DIRECTCALLBACKREQ (0x95) with a NAT-T bit that we serve: the sender's endpoint is its packet
// source, with no server or buddy involved.
enum class RendezvousPath
{
	ServerPunch,
	NatCallback,
	KadBuddy,
	KadRequester,
	DirectUdp
};

// Only the server paths end with a server session: a server reconnect must not drop what a Kad
// rendezvous or a direct request is still punching.
constexpr bool IsServerPath(RendezvousPath path) noexcept
{
	switch (path) {
	case RendezvousPath::ServerPunch:
	case RendezvousPath::NatCallback:
		return true;
	case RendezvousPath::KadBuddy:
	case RendezvousPath::KadRequester:
	case RendezvousPath::DirectUdp:
		return false;
	}
	return true;
}

// A direct request came from the mapping its sender dials us from: there is no port to guess.
constexpr bool SweepsPorts(RendezvousPath path) noexcept
{
	switch (path) {
	case RendezvousPath::ServerPunch:
	case RendezvousPath::NatCallback:
	case RendezvousPath::KadBuddy:
	case RendezvousPath::KadRequester:
		return true;
	case RendezvousPath::DirectUdp:
		return false;
	}
	return true;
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
	//! The peer's hash when it takes obfuscated punches; none sends them plain.
	std::optional<Hash> cryptHash;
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
	// so this one sweeps without asking the budget again. @a cryptHash keys the punches
	// (PunchDue::cryptHash).
	void Start(const IPv4 &peerIP,
		std::uint16_t udpPort,
		std::uint64_t now,
		RendezvousPath path,
		const std::optional<Hash> &peerHash = std::nullopt,
		const std::vector<std::uint16_t> &knownPorts = {},
		bool inheritedSweep = false,
		const std::optional<Hash> &cryptHash = std::nullopt)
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
		entry.cryptHash = cryptHash;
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
		if (SweepsPorts(path) && !swept.empty()) {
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
					entry.sweep != Sweep::Refused,
					entry.cryptHash });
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
		//! PunchDue::cryptHash.
		std::optional<Hash> cryptHash;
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
// forged, spends its own, and so do the rendezvous we ask for ourselves. A direct request sweeps no
// port (SweepsPorts()), so its budget is never asked.
inline SweepBudget &SweepBudgetFor(
	RendezvousPath path, SweepBudget &serverPaths, SweepBudget &kadBuddy, SweepBudget &kadRequester)
{
	switch (path) {
	case RendezvousPath::ServerPunch:
	case RendezvousPath::NatCallback:
		return serverPaths;
	case RendezvousPath::KadBuddy:
	case RendezvousPath::DirectUdp:
		return kadBuddy;
	case RendezvousPath::KadRequester:
		return kadRequester;
	}
	return serverPaths;
}

// Covers the 30 s punch window, the 5 s dial back and the stream's handshake.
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
			if (!same->completed) {
				return false;
			}
			m_pending.erase(same);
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
				return !entry.completed && entry.ip == ip && entry.peerHash == peerHash;
			});
		if (match == m_pending.end()) {
			match = std::find_if(m_pending.begin(), m_pending.end(), [ip](const Entry &entry) {
				return !entry.completed && entry.ip == ip && !entry.peerHash;
			});
		}
		if (match == m_pending.end()) {
			return std::nullopt;
		}
		match->completed = true;
		return match->path;
	}
	//! As TakeSuccess() for a stream over IPv6, which has no IPv4 to match: only a rendezvous that
	//! named the peer's hash.
	std::optional<RendezvousPath> TakeSuccessByHash(const Hash &peerHash, std::uint64_t now)
	{
		Evict(now);
		const auto match =
			std::find_if(m_pending.begin(), m_pending.end(), [&peerHash](const Entry &entry) {
				return !entry.completed && entry.peerHash == peerHash;
			});
		if (match == m_pending.end()) {
			return std::nullopt;
		}
		match->completed = true;
		return match->path;
	}
	//! The IPv6 address the peer named in a rendezvous already noted, for LatestPath().
	void NoteIPv6(RendezvousPath path, const Hash &peerHash, const CNetworkAddress &ipv6)
	{
		const auto match = std::find_if(m_pending.rbegin(),
			m_pending.rend(),
			[&](const Entry &entry) { return entry.path == path && entry.peerHash == peerHash; });
		if (match != m_pending.rend()) {
			match->ipv6 = ipv6;
		}
	}
	//! The path of the latest live rendezvous with @a address, completed or not: when both sides
	//! dial, a second stream may follow the one that completed it.
	std::optional<RendezvousPath> LatestPath(const CNetworkAddress &address, std::uint64_t now) const
	{
		const CNetworkAddress peer = address.Unmapped();
		const std::uint32_t ip = peer.ToIPv4NetworkOrderOrZero();
		const auto match =
			std::find_if(m_pending.rbegin(), m_pending.rend(), [&](const Entry &entry) {
				const bool same = peer.IsIPv6() ? entry.ipv6 == peer : entry.ip == ip;
				return same && !(now >= entry.notedAt &&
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
		CNetworkAddress ipv6 = CNetworkAddress::Absent();
		bool completed = false;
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
	if (!path) {
		return EConnectionOpener::AcceptedRendezvous;
	}
	switch (*path) {
	case RendezvousPath::NatCallback:
		return EConnectionOpener::AcceptedNatCallbackRendezvous;
	case RendezvousPath::KadBuddy:
		return EConnectionOpener::AcceptedKadRendezvous;
	case RendezvousPath::DirectUdp:
		return EConnectionOpener::AcceptedDirectRendezvous;
	case RendezvousPath::ServerPunch:
	case RendezvousPath::KadRequester:
		return EConnectionOpener::AcceptedRendezvous;
	}
	return EConnectionOpener::AcceptedRendezvous;
}

} // namespace NatPunch

#endif // ENABLE_NAT_TRAVERSAL

#endif // AMULE_NAT_PUNCH_H
