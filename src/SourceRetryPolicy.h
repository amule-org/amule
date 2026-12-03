//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

#ifndef SOURCERETRYPOLICY_H
#define SOURCERETRYPOLICY_H

#include <algorithm>
#include <cstdint>

#include "Constants.h" // Needed for EDownloadState

// Keep retry policy independent of clients, sockets and the application clock.
// Shareaza's source lifecycle inspired this separation; these are aMule's
// existing eD2k intervals, not Shareaza's exponential backoff, except for
// LowToLowRoundDelay().
namespace SourceRetryPolicy
{
inline bool IsDue(uint64_t now, uint64_t lastAsked, uint64_t delay)
{
	// Zero retains the caller's explicit "ask on the next process tick" meaning.
	return lastAsked == 0 || now - lastAsked > delay;
}

constexpr uint64_t kMaxLowToLowRoundDelay = 4 * 60 * 60000;

// How long after a LowID-to-LowID round starts the next may, while none reached the source: the
// reask time, doubled for each further round, up to 4 hours. Some failures pass (a lost punch, a
// busy server), others last (two NATs that change the port).
inline uint64_t LowToLowRoundDelay(uint64_t reask, unsigned rounds)
{
	const unsigned doublings = std::min(rounds > 0 ? rounds - 1 : 0U, 8U);
	return std::min(reask << doublings, kMaxLowToLowRoundDelay);
}

// Whether a source that waits LowID-to-LowID starts its next round: no step of ours is still
// awaited, and LowToLowRoundDelay() has passed since the last round started.
inline bool IsLowToLowRoundDue(
	bool stepAwaited, uint64_t now, uint64_t roundStart, uint64_t reask, unsigned rounds)
{
	return !stepAwaited && IsDue(now, roundStart, LowToLowRoundDelay(reask, rounds));
}

inline uint64_t DeadSourceDelay(bool global, bool lowID)
{
	return static_cast<uint64_t>((global ? 30 : 45) + (lowID ? 15 : 0)) * 60000;
}

inline uint64_t DeadSourceDeadline(uint64_t now, bool global, bool lowID)
{
	return now + DeadSourceDelay(global, lowID);
}

// Whether a client in this download state is kept when its connection closes. A source
// waiting for its next ask (DS_NONE) is kept like a queued one: an idle socket timing out
// while it waits says nothing about the source.
inline bool KeepOnDisconnect(uint8_t downloadState, bool hasRequestFile)
{
	switch (downloadState) {
	case DS_ONQUEUE:
	case DS_TOOMANYCONNS:
	case DS_NONEEDEDPARTS:
	case DS_LOWTOLOWIP:
		return true;
	case DS_NONE:
		return hasRequestFile;
	default:
		return false;
	}
}
} // namespace SourceRetryPolicy
#endif
