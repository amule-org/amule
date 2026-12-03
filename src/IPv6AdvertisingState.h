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

#ifndef IPV6_ADVERTISING_STATE_H
#define IPV6_ADVERTISING_STATE_H

#include <cstddef>
#include <cstdint>

// Why our IPv6 address is or is not advertised. The values travel in EC_TAG_IPV6_STATE, so they
// are fixed: add new ones at the end.
enum class EIPv6AdvertisingState : std::uint8_t
{
	IPv4Only,
	ProxyEnabled,
	ListenerIPv4Only,
	NoGlobalIP,
	Never,
	Contradicted,
	ProbeFailed,
	VerifiedByServer,
	VerifiedByInboundConnection,
	WaitingForProbe,
	Unverified,
	AlwaysProbeFailed,
	Always,
	Count
};

inline bool IsKnownIPv6AdvertisingState(std::uint64_t wire)
{
	return wire < static_cast<std::uint64_t>(EIPv6AdvertisingState::Count);
}

inline bool IsIPv6AdvertisingStateAdvertised(EIPv6AdvertisingState state)
{
	switch (state) {
	case EIPv6AdvertisingState::VerifiedByServer:
	case EIPv6AdvertisingState::VerifiedByInboundConnection:
	case EIPv6AdvertisingState::AlwaysProbeFailed:
	case EIPv6AdvertisingState::Always:
		return true;
	default:
		return false;
	}
}

//! The amuleapi token for a state, or nullptr for an unknown value.
inline const char *IPv6AdvertisingStateToken(std::uint64_t wire)
{
	static const char *const tokens[] = {
		"ipv4_only",
		"proxy_enabled",
		"listener_ipv4_only",
		"no_global_ip",
		"never",
		"contradicted",
		"probe_failed",
		"verified_by_server",
		"verified_by_inbound_connection",
		"waiting_for_probe",
		"unverified",
		"always_probe_failed",
		"always",
	};
	static_assert(
		sizeof(tokens) / sizeof(tokens[0]) == static_cast<std::size_t>(EIPv6AdvertisingState::Count),
		"one token per state");
	return IsKnownIPv6AdvertisingState(wire) ? tokens[wire] : nullptr;
}

#endif // IPV6_ADVERTISING_STATE_H
