// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#ifndef IPV6_PINHOLE_POLICY_H
#define IPV6_PINHOLE_POLICY_H

#include <algorithm>
#include <cstdint>
#include <string>

//! A pinhole's protocol, as the IANA number that both PCP's MAP opcode and IGD2's AddPinhole take.
//! Each protocol is a gateway entry of its own.
enum class PinholeProtocol : std::uint8_t
{
	TCP = 6,
	UDP = 17,
};

inline const char *PinholeProtocolName(PinholeProtocol protocol)
{
	return protocol == PinholeProtocol::UDP ? "UDP" : "TCP";
}

//! Whether opening or losing this pinhole can change what a server's dial-back finds: the probe
//! connects to the ed2k TCP port, so the client UDP pinhole says nothing about it.
inline bool IsServerProbedPinhole(int protocol)
{
	return protocol == static_cast<int>(PinholeProtocol::TCP);
}

//! Whether to record a pinhole request. Deliberately not gated on a discovered gateway: discovery
//! is asynchronous, so gating on it would never record a request at startup, and a request recorded
//! before the gateway registers is replayed when the service appears.
inline bool ShouldRequestIPv6Pinhole(bool ipv6Built, bool listenerBoundToAllIPv6)
{
	return ipv6Built && listenerBoundToAllIPv6;
}

inline bool ShouldRenewIPv6Pinhole(unsigned int remainingLease, unsigned int renewalMargin)
{
	return remainingLease <= renewalMargin;
}

inline bool IsIPv6PinholeStale(const std::string &currentAddress, const std::string &pinholeAddress)
{
	return currentAddress != pinholeAddress;
}

//! Seconds to wait after the gateway refused a pinhole @a refusals times in a row: a minute, doubling,
//! up to ten minutes or half the lease. A refusal often ends when the user turns on port sharing,
//! and a gateway need not send an event for that.
inline unsigned int IPv6PinholeRetryDelay(unsigned int refusals, unsigned int lease)
{
	const unsigned int cap = std::max(std::min(lease / 2, 600U), 1U);
	unsigned int delay = 60;
	for (unsigned int i = 1; i < refusals && delay < cap; ++i) {
		delay *= 2;
	}
	return std::min(delay, cap);
}

//! The gateway variables whose change may mean our pinhole was closed or can now be opened. Others,
//! such as SystemUpdateID, change on every renewal and would make each one trigger the next.
inline bool IsGatewayPortSharingVariable(const std::string &name)
{
	return name == "PortMappingNumberOfEntries" || name == "FirewallEnabled" ||
	       name == "InboundPinholeAllowed";
}

//! Gateway events come in bursts, one per changed mapping: act once the gateway has been quiet
//! this long.
constexpr std::uint64_t kGatewayEventQuietMs = 5000;

//! @param lastEventMs When the last change arrived; 0 when none is pending.
inline bool IsGatewayChangeSettled(std::uint64_t lastEventMs, std::uint64_t nowMs)
{
	return lastEventMs != 0 && nowMs >= lastEventMs && nowMs - lastEventMs >= kGatewayEventQuietMs;
}

#endif // IPV6_PINHOLE_POLICY_H
