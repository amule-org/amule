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
#ifndef AMULE_SERVER_KEY_RECOVERY_H
#define AMULE_SERVER_KEY_RECOVERY_H

#include "Types.h"                   // Needed for the uint32 that Constants.h uses
#include <protocol/ed2k/Constants.h> // Needed for UDPSERVSTATREASKTIME and UDPSERVSTATMINREASKTIME

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <optional>

// A server's UDP key comes from the answer to its status ping: always the obfuscated one, the plain
// one only on some servers (ed2k-server, not Lugdunum). When the round brings no key the next one
// is due 3.5 to 4.5 h later, so a user of the key brings it forward instead.
namespace ServerKeyRecovery
{
struct Facts
{
	bool cryptLayerUdpEnabled = false;
	// Without it ServerStats() sends no obfuscated status ping.
	bool publicIpKnown = false;
	bool serverSupportsObfuscationUdp = false;
	// CServer::GetServerKeyUDP(): also 0 when the key was given to an earlier public IP.
	std::uint32_t serverKeyUdp = 0;
	bool cryptPingReplyPending = false;
	time_t lastPingedTime = 0;
	time_t realLastPingedTime = 0;
	// CServer::GetUnansweredCryptPings().
	unsigned unansweredCryptPings = 0;
	// The server gave us a key, but it is bound to another IP than our public one.
	bool keyOfOtherIp = false;
};

// Soon after one unanswered obfuscated ping, since it may only have been lost: a NAT callback waits
// 60 s for the key. Then twice as long each time, for a server that never answers one.
constexpr time_t kFirstReaskWait = 15;

// How long after the last status ping recovery may send the next one.
inline time_t RecoveryReaskWait(unsigned unansweredCryptPings)
{
	if (unansweredCryptPings == 0) {
		return UDPSERVSTATMINREASKTIME;
	}
	return std::min<time_t>(
		kFirstReaskWait << std::min(unansweredCryptPings - 1, 7u), UDPSERVSTATMINREASKTIME);
}

// The LastPingedTime that makes CServerList::ServerStats() send the server its next status ping,
// obfuscated first, as soon as RecoveryReaskWait() allows. No value when the key is there, cannot be
// had, is already being asked for, or the ping is no later.
inline std::optional<time_t> RecoveryLastPingedTime(const Facts &facts, time_t now)
{
	if (!facts.cryptLayerUdpEnabled || !facts.publicIpKnown || !facts.serverSupportsObfuscationUdp ||
		facts.serverKeyUdp != 0 || facts.cryptPingReplyPending || facts.lastPingedTime == 0) {
		return std::nullopt;
	}
	// HR2S(4.5) is a double.
	constexpr time_t reaskTime = static_cast<time_t>(UDPSERVSTATREASKTIME);
	time_t earliest = now;
	// No ping has asked for the key of a new IP yet, so the last one is no reason to wait long.
	const time_t reaskWait =
		RecoveryReaskWait(std::max(facts.unansweredCryptPings, facts.keyOfOtherIp ? 1u : 0u));
	if (facts.realLastPingedTime != 0 && facts.realLastPingedTime + reaskWait > now) {
		earliest = facts.realLastPingedTime + reaskWait;
	}
	if (facts.lastPingedTime + reaskTime <= earliest) {
		return std::nullopt;
	}
	return earliest - reaskTime;
}
} // namespace ServerKeyRecovery

#endif // AMULE_SERVER_KEY_RECOVERY_H
