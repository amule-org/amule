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

#ifndef UPLOADQUEUEKEEPALIVEPOLICY_H
#define UPLOADQUEUEKEEPALIVEPOLICY_H

#include <cstddef>
#include <cstdint>

constexpr uint64_t kUploadKeepAliveTickMs = 5000;
constexpr uint64_t kUploadKeepAliveIntervalMs = 25000;
// eMule disconnects at the third unasked ranking and bans on repetition.
constexpr uint16_t kUploadKeepAliveMaxPings = 2;
constexpr size_t kUploadKeepAliveMaxClients = 20;

struct SUploadKeepAliveFacts
{
	bool hasLowId = false;
	bool connected = false;
	bool extProtocol = false;
	bool inQueue = false;
	uint16_t queuePosition = 0;
	bool hasDirectCallback = false;
	bool onOurServer = false;
	bool hasKadBuddyCallback = false;
	bool hasCallableIPv6 = false;
	// Our choice: only peers that made themselves reachable through a Kad buddy get the extra time.
	bool hasHelloBuddy = false;
	uint16_t unaskedRankings = 0;
};

inline bool IsUploadKeepAliveEligible(const SUploadKeepAliveFacts &facts)
{
	if (!facts.hasLowId || !facts.connected || !facts.extProtocol || !facts.inQueue) {
		return false;
	}
	if (facts.queuePosition == 0 || facts.queuePosition > kUploadKeepAliveMaxClients) {
		return false;
	}
	if (facts.unaskedRankings >= kUploadKeepAliveMaxPings) {
		return false;
	}
	if (facts.hasDirectCallback || facts.onOurServer || facts.hasKadBuddyCallback ||
		facts.hasCallableIPv6) {
		return false;
	}
	if (!facts.hasHelloBuddy) {
		return false;
	}
	return true;
}

inline bool IsUploadKeepAliveDue(uint64_t lastActivity, uint64_t now)
{
	return now >= lastActivity && (now - lastActivity) >= kUploadKeepAliveIntervalMs;
}

#endif // UPLOADQUEUEKEEPALIVEPOLICY_H
