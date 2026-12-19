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

#ifndef QUIC_CAPABILITY_CACHE_H
#define QUIC_CAPABILITY_CACHE_H

#include "PeerAddressing.h" // Needed for PeerIp, the endpoint key
#include "QuicNattProtocol.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <utility>
#include <vector>

// Pure, process-local capability state.  The caller supplies monotonic time;
// this type deliberately has no knowledge of clients, endpoints, or routing.
enum class QuicCapabilityState
{
	Unknown,
	Compatible,
	Incompatible,
	Cooldown
};

struct QuicCapabilityResult
{
	QuicCapabilityState state;
	uint8_t options;
	QuicCapabilityResult(QuicCapabilityState value = QuicCapabilityState::Unknown, uint8_t bits = 0)
	: state(value)
	, options(bits)
	{
	}
};

class CQuicCapabilityCache
{
public:
	explicit CQuicCapabilityCache(std::size_t maximum)
	: m_maximum(maximum)
	{
	}

	QuicCapabilityResult Lookup(const std::array<uint8_t, 16> &peer, uint64_t nowMs)
	{
		Expire(nowMs);
		const auto found = m_records.find(peer);
		if (found == m_records.end())
			return {};
		Touch(found);
		return { found->second.state, found->second.options };
	}

	void Remember(const std::array<uint8_t, 16> &peer, uint8_t options, uint64_t nowMs, uint64_t ttlMs)
	{
		Store(peer,
			options,
			(options & QuicNatt::EAQC_CAP_QUIC) != 0 ? QuicCapabilityState::Compatible
								 : QuicCapabilityState::Incompatible,
			nowMs,
			ttlMs);
	}

	void RememberFailure(const std::array<uint8_t, 16> &peer, uint64_t nowMs, uint64_t cooldownMs)
	{
		Store(peer, 0, QuicCapabilityState::Cooldown, nowMs, cooldownMs);
	}

	std::size_t Size(uint64_t nowMs)
	{
		Expire(nowMs);
		return m_records.size();
	}

private:
	using Peer = std::array<uint8_t, 16>;
	using LruList = std::list<Peer>;
	struct Record
	{
		QuicCapabilityState state;
		uint8_t options;
		uint64_t expiresAt;
		LruList::iterator lru;
	};
	using Map = std::map<Peer, Record>;
	using Iterator = Map::iterator;

	void Expire(uint64_t nowMs)
	{
		for (auto it = m_records.begin(); it != m_records.end();) {
			if (nowMs >= it->second.expiresAt) {
				m_lru.erase(it->second.lru);
				it = m_records.erase(it);
			} else
				++it;
		}
	}

	void Touch(Iterator it)
	{
		m_lru.erase(it->second.lru);
		m_lru.push_front(it->first);
		it->second.lru = m_lru.begin();
	}

	static uint64_t Expiration(uint64_t nowMs, uint64_t ttlMs)
	{
		const auto maximum = UINT64_MAX;
		return ttlMs > maximum - nowMs ? maximum : nowMs + ttlMs;
	}

	void Store(const std::array<uint8_t, 16> &peer,
		uint8_t options,
		QuicCapabilityState state,
		uint64_t nowMs,
		uint64_t ttlMs)
	{
		Expire(nowMs);
		if (m_maximum == 0 || ttlMs == 0)
			return;
		const auto existing = m_records.find(peer);
		if (existing != m_records.end()) {
			m_lru.erase(existing->second.lru);
			m_records.erase(existing);
		}
		m_lru.push_front(peer);
		m_records.emplace(peer, Record{ state, options, Expiration(nowMs, ttlMs), m_lru.begin() });
		while (m_records.size() > m_maximum) {
			const auto old = m_lru.back();
			m_lru.pop_back();
			m_records.erase(old);
		}
	}

	std::size_t m_maximum;
	Map m_records;
	std::list<std::array<uint8_t, 16>> m_lru;
};

//! A peer whose QUIC dial could not start, or ended before its stream opened, waits this long.
constexpr uint64_t kQuicDialFailureCooldownMs = 30000;

// Pure CAPS resend/resolve policy for a peer whose capability was still Unknown when a
// server-vouched LowID dial started: resends CAPS up to twice more and holds the transport
// choice for the same timeout as eMuleAI's DIRECT_NATT_CAPS_LEGACY_TIMEOUT_MS. With no answer by
// then it gives up on QUIC for uTP, unless no uTP dial is left: then it dials QUIC anyway, as
// eMuleQt does. Pure inputs/outputs only: the caller owns the clock, the socket, and the client
// reference.
constexpr uint64_t kQuicCapsHoldoffDeadlineMs = 1500;
constexpr uint64_t kQuicCapsHoldoffResendIntervalMs = 500;
constexpr int kQuicCapsHoldoffMaxProbes = 3;

struct QuicCapsHoldoffDecision
{
	bool resend = false;
	bool resolveQuic = false;
	bool resolveUtp = false;
};

inline QuicCapsHoldoffDecision DecideQuicCapsHoldoff(
	QuicCapabilityState state, int probesSent, uint64_t elapsedMs, bool utpLeft)
{
	if (state == QuicCapabilityState::Compatible)
		return { false, true, false };
	if (state == QuicCapabilityState::Incompatible || state == QuicCapabilityState::Cooldown)
		return { false, false, true };
	if (elapsedMs >= kQuicCapsHoldoffDeadlineMs)
		return { false, !utpLeft, utpLeft };
	// Still Unknown and within the deadline: resend once per 500 ms window, up to three
	// probes total (the first one is already sent before the holdoff is registered).
	const bool resend = probesSent < kQuicCapsHoldoffMaxProbes &&
			    elapsedMs >= static_cast<uint64_t>(probesSent) * kQuicCapsHoldoffResendIntervalMs;
	return { resend, false, false };
}

// A CAPS query sent alongside a uTP dial. An answer that names QUIC but not uTP shows a peer that
// will never answer our SYN; any other answer, or none by the deadline, leaves the uTP dial alone.
struct QuicCapsWatchDecision
{
	bool resend = false;
	bool moveToQuic = false;
	bool done = false;
};

inline QuicCapsWatchDecision DecideQuicCapsWatch(
	const QuicCapabilityResult &result, int probesSent, uint64_t elapsedMs)
{
	if (result.state == QuicCapabilityState::Compatible)
		return { false, (result.options & QuicNatt::EAQC_CAP_UTP) == 0, true };
	if (result.state != QuicCapabilityState::Unknown || elapsedMs >= kQuicCapsHoldoffDeadlineMs)
		return { false, false, true };
	const bool resend = probesSent < kQuicCapsHoldoffMaxProbes &&
			    elapsedMs >= static_cast<uint64_t>(probesSent) * kQuicCapsHoldoffResendIntervalMs;
	return { resend, false, false };
}

//! Whether a dial to a peer of unknown QUIC capability waits for the CAPS answer. Only a rendezvous
//! dial does, and only when its CAPS went out: no answer can come to one that did not, so the dial
//! goes on to its next transport at once.
inline bool HoldsDialForCapsAnswer(bool rendezvousDial, bool capsSent) noexcept
{
	return rendezvousDial && capsSent;
}

//! Peers whose transport choice waits for a CAPS answer, and uTP dials that asked for one on the
//! side. Owner keeps the dialling client alive.
template <typename Owner> class CQuicCapsHoldoffs
{
public:
	struct STarget
	{
		std::array<uint8_t, 16> peer;
		PeerAddressing::PeerIp ip;
		uint16_t udpPort;
		std::array<uint8_t, 16> fileHash;
	};

	struct SCallbacks
	{
		std::function<bool(Owner &)> isAlive;
		std::function<QuicCapabilityResult(const std::array<uint8_t, 16> &, uint64_t)> lookup;
		std::function<void(const STarget &)> sendCaps;
		//! False when the dial did not start.
		std::function<bool(const STarget &, Owner &, uint64_t)> dialQuic;
		std::function<void(const STarget &, Owner &, uint64_t)> quicDialFailed;
		std::function<void(Owner &)> fallBackToUtp;
		//! A watched uTP dial's peer answered with QUIC but no uTP.
		std::function<void(Owner &)> moveToQuic;
	};

	explicit CQuicCapsHoldoffs(SCallbacks callbacks)
	: m_callbacks(std::move(callbacks))
	{
	}

	//! Call after sending the first CAPS. @a utpLeft: the dial can still go over uTP.
	void Add(const STarget &target, uint64_t nowMs, Owner owner, bool utpLeft)
	{
		m_entries.push_back(SEntry{ target, nowMs, 1, std::move(owner), false, utpLeft });
	}

	//! As Add(), for a uTP dial already out: the answer only decides whether it moves to QUIC.
	void Watch(const STarget &target, uint64_t nowMs, Owner owner)
	{
		m_entries.push_back(SEntry{ target, nowMs, 1, std::move(owner), true, true });
	}

	bool Empty() const { return m_entries.empty(); }

	//! A dial or a watch waits on a CAPS answer for an owner @a match accepts.
	template <typename Match> bool Holds(Match match) const
	{
		return std::any_of(m_entries.begin(), m_entries.end(), [&match](const SEntry &entry) {
			return match(entry.owner);
		});
	}

	void Service(uint64_t nowMs)
	{
		// Indexed, and each entry is removed before its callbacks run: they can call Add().
		for (std::size_t i = 0; i < m_entries.size();) {
			SEntry &entry = m_entries[i];
			if (!m_callbacks.isAlive(entry.owner)) {
				RemoveAt(i);
				continue;
			}
			if (entry.watch) {
				ServiceWatch(i, nowMs);
				continue;
			}
			const auto decision =
				DecideQuicCapsHoldoff(m_callbacks.lookup(entry.target.peer, nowMs).state,
					entry.probesSent,
					nowMs - entry.startedAt,
					entry.utpLeft);
			if (decision.resend) {
				++entry.probesSent;
				const STarget target = entry.target;
				++i;
				m_callbacks.sendCaps(target);
				continue;
			}
			if (!decision.resolveQuic && !decision.resolveUtp) {
				++i;
				continue;
			}
			SEntry resolved = std::move(entry);
			RemoveAt(i);
			if (decision.resolveUtp) {
				m_callbacks.fallBackToUtp(resolved.owner);
			} else if (!m_callbacks.dialQuic(resolved.target, resolved.owner, nowMs)) {
				m_callbacks.quicDialFailed(resolved.target, resolved.owner, nowMs);
			}
		}
	}

private:
	struct SEntry
	{
		STarget target;
		uint64_t startedAt;
		int probesSent;
		Owner owner;
		bool watch;
		bool utpLeft;
	};

	//! Advances i past the entry unless it is removed.
	void ServiceWatch(std::size_t &i, uint64_t nowMs)
	{
		SEntry &entry = m_entries[i];
		const auto decision = DecideQuicCapsWatch(m_callbacks.lookup(entry.target.peer, nowMs),
			entry.probesSent,
			nowMs - entry.startedAt);
		if (decision.resend) {
			++entry.probesSent;
			const STarget target = entry.target;
			++i;
			m_callbacks.sendCaps(target);
			return;
		}
		if (!decision.done) {
			++i;
			return;
		}
		SEntry finished = std::move(entry);
		RemoveAt(i);
		if (decision.moveToQuic) {
			m_callbacks.moveToQuic(finished.owner);
		}
	}

	void RemoveAt(std::size_t i) { m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(i)); }

	SCallbacks m_callbacks;
	std::vector<SEntry> m_entries;
};

#endif
