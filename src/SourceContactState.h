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

#ifndef SOURCE_CONTACT_STATE_H
#define SOURCE_CONTACT_STATE_H

#include "SourceRoutePolicy.h" // Needed for ESourceRoute and EContactRouteReport
#include "StoredSourceRoute.h" // Needed for CSourceRouteChainStart
#ifdef ENABLE_NAT_TRAVERSAL
#include "NatCallback.h"        // Needed for PendingCallbackRequest
#include "NatServerHolePunch.h" // Needed for HolePunchFallback
#endif

#include <cstdint>

//! How we are reaching a source we are not connected to, and what each step is waiting for.
struct SSourceContactState
{
	//! The route of the contact in flight, and the routes that failed since the last hello.
	ESourceRoute route{};
	unsigned failedRoutes = 0;
	//! Routes our server gave new data for during an attempt: that attempt's failure says nothing
	//! about the new data.
	unsigned refreshedRoutes = 0;
	CSourceRouteChainStart chainStart;

	//! The same route, kept after the attempt ends so the source list can show it, plus the NAT-T
	//! steps the chain does not pick, and when such a step went out.
	EContactRouteReport lastStep{};
	std::uint64_t stepAt = 0;
	//! The route is a dial to the peer's IPv6 address.
	bool lastOverIPv6 = false;

	//! When our OP_DIRECTCALLBACKREQ stops being awaited, or 0.
	std::uint64_t directCallbackDeadline = 0;
	//! Our last OP_DIRECTCALLBACKREQ to this peer, from either side.
	std::uint64_t lastDirectCallbackRequest = 0;
	//! An OP_CALLBACKREQUEST for this client may still be in the client list.
	bool serverCallbackPending = false;

#ifdef ENABLE_NAT_TRAVERSAL
	//! This round's 0x60 went out. Each round clears it, so a later round's held-back 0x60 is retried.
	bool holePunchSentThisRound = false;
	NatServerHolePunch::HolePunchFallback holePunchFallback;
	//! The server's pacer held back our NAT callback request; it goes with the next free slot.
	bool natCallbackHeldBack = false;
	//! The request waits for the server's UDP key, which is being recovered.
	bool natCallbackAwaitsServerKey = false;
	std::uint64_t nextServerKeyCheck = 0;
	//! The source's own target dials us, so our request's success is that source's hello.
	NatCallback::PendingCallbackRequest natCallbackRequest;
	std::uint64_t nextForeignRetry = 0;
	//! LowID-to-LowID rounds started since our last connection with this client.
	unsigned lowToLowRounds = 0;
	//! When the last LowID-to-LowID round started: its TCP ask, or its IPv6 callback.
	std::uint64_t lowToLowRoundStart = 0;
#endif
};

#endif // SOURCE_CONTACT_STATE_H
