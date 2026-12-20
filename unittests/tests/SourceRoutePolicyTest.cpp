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

#include <muleunit/test.h>

#include "SourceRoutePolicy.h"

#include <functional>
#include <map>
#include <string>

using namespace muleunit;

DECLARE_SIMPLE(SourceRoutePolicy)

namespace
{
// A LowID with every callback route: direct callback, our server, a buddy, a foreign server.
SSourceRouteFacts LowIDWithEveryRoute()
{
	SSourceRouteFacts facts;
	facts.callbackOnly = true;
	facts.directCallback = true;
	facts.onOurServer = true;
	facts.hasBuddyID = true;
	facts.kadConnected = true;
	facts.foreignNatCallback = true;
	return facts;
}

SSourceRouteFacts HighID()
{
	SSourceRouteFacts facts;
	facts.canTakeCallback = true;
	facts.kadConnected = true;
	return facts;
}

void Fail(SSourceRouteFacts &facts, ESourceRoute route)
{
	facts.failed |= SourceRouteBit(route);
}
} // namespace

TEST(SourceRoutePolicy, LowIDTriesEveryRouteInOrder)
{
	SSourceRouteFacts facts = LowIDWithEveryRoute();
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::DirectUdpCallback);
	Fail(facts, ESourceRoute::DirectUdpCallback);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::ServerCallback);
	Fail(facts, ESourceRoute::ServerCallback);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::KadBuddy);
	Fail(facts, ESourceRoute::KadBuddy);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::ForeignNatCallback);
	Fail(facts, ESourceRoute::ForeignNatCallback);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::None);
}

TEST(SourceRoutePolicy, LowIDOffersOnlyTheRoutesItHas)
{
	SSourceRouteFacts facts;
	facts.callbackOnly = true;
	facts.onOurServer = true;
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::ServerCallback);
	Fail(facts, ESourceRoute::ServerCallback);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::None);
}

TEST(SourceRoutePolicy, BuddyNeedsKad)
{
	SSourceRouteFacts facts = LowIDWithEveryRoute();
	facts.directCallback = false;
	facts.onOurServer = false;
	facts.kadConnected = false;
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::ForeignNatCallback);
	facts.foreignNatCallback = false;
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::None);
}

TEST(SourceRoutePolicy, HighIDIsDialled)
{
	SSourceRouteFacts facts = HighID();
	facts.hasBuddyID = true;
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::Dial);
}

TEST(SourceRoutePolicy, FailedHighIDDialMovesToItsBuddy)
{
	SSourceRouteFacts facts = HighID();
	facts.hasBuddyID = true;
	Fail(facts, ESourceRoute::Dial);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::KadBuddy);
	Fail(facts, ESourceRoute::KadBuddy);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::None);
}

TEST(SourceRoutePolicy, HighIDBuddyNeedsUsReachable)
{
	SSourceRouteFacts facts = HighID();
	facts.hasBuddyID = true;
	facts.canTakeCallback = false;
	Fail(facts, ESourceRoute::Dial);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::None);
}

TEST(SourceRoutePolicy, FailedHighIDDialWithoutBuddyGivesUp)
{
	SSourceRouteFacts facts = HighID();
	Fail(facts, ESourceRoute::Dial);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::None);
}

TEST(SourceRoutePolicy, DirectCallbackComesBeforeTheDial)
{
	// A LowID dialled over IPv6 that also takes a direct callback: the callback goes first, as before.
	SSourceRouteFacts facts = HighID();
	facts.directCallback = true;
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::DirectUdpCallback);
	Fail(facts, ESourceRoute::DirectUdpCallback);
	ASSERT_TRUE(NextSourceRoute(facts) == ESourceRoute::Dial);
}

namespace
{
// A Kad buddy client (ID 1, no server, no address) meeting a server copy of the same source.
SSourceRouteMergeFacts KadClientMeetsServerCopy()
{
	SSourceRouteMergeFacts facts;
	facts.existingKadPlaceholderID = true;
	facts.existingLowID = true;
	facts.incomingServerLowID = true;
	return facts;
}
} // namespace

TEST(SourceRoutePolicy, KadClientTakesTheServerRoute)
{
	ASSERT_TRUE(DecideSourceRouteMerge(KadClientMeetsServerCopy()).takeServerRoute);
}

TEST(SourceRoutePolicy, OtherServerRouteIsAFallback)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.existingHasServer = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.takeServerRoute);
	ASSERT_TRUE(merge.storeServerCandidate);
	facts.existingHasServerCandidate = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).storeServerCandidate);
	facts.sameServerRoute = true;
	facts.existingHasServerCandidate = false;
	merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.takeServerRoute || merge.storeServerCandidate);
}

TEST(SourceRoutePolicy, OurServerReplacesTheServerRoute)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.existingHasServer = true;
	facts.incomingTrusted = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.takeServerRoute);
	ASSERT_FALSE(merge.storeServerCandidate);
	// The replaced route stays as a fallback: the server does not check the hash a client claims.
	ASSERT_TRUE(merge.keepOldServerRouteAsCandidate);
	ASSERT_FALSE(merge.keepOldHighIDAsLastResort);
}

TEST(SourceRoutePolicy, OurServerTurnsAHighIDIntoALowID)
{
	SSourceRouteMergeFacts facts;
	facts.existingHasIPv4 = true;
	facts.incomingServerLowID = true;
	facts.incomingTrusted = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.takeServerRoute);
	ASSERT_TRUE(merge.keepOldHighIDAsLastResort);
	ASSERT_FALSE(merge.keepOldServerRouteAsCandidate);
	// A HighID hears a LowID claim from anywhere else as a fallback only.
	facts.incomingTrusted = false;
	merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.takeServerRoute);
	ASSERT_TRUE(merge.storeServerCandidate);
}

TEST(SourceRoutePolicy, OurServerReplacesTheHighIDAddress)
{
	SSourceRouteMergeFacts facts;
	facts.existingHasIPv4 = true;
	facts.incomingHighIDIPv4 = true;
	facts.incomingTrusted = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.replaceWithHighID);
	ASSERT_TRUE(merge.keepOldHighIDAsLastResort);
	ASSERT_FALSE(merge.takeLastResortIPv4);
	facts.incomingTrusted = false;
	merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.replaceWithHighID);
	ASSERT_TRUE(merge.takeLastResortIPv4);
	facts.sameHighID = true;
	merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.replaceWithHighID || merge.takeLastResortIPv4);
}

TEST(SourceRoutePolicy, OurServerTurnsALowIDIntoAHighID)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.incomingServerLowID = false;
	facts.incomingHighIDIPv4 = true;
	facts.incomingTrusted = true;
	ASSERT_TRUE(DecideSourceRouteMerge(facts).replaceWithHighID);
	// A LowID with a server route keeps it as a fallback.
	facts.existingHasServer = true;
	const SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.replaceWithHighID);
	ASSERT_TRUE(merge.keepOldServerRouteAsCandidate);
	ASSERT_FALSE(merge.keepOldHighIDAsLastResort);
}

TEST(SourceRoutePolicy, IPv6OnlyClientKeepsItsIdentityEvenForOurServer)
{
	SSourceRouteMergeFacts facts;
	facts.existingNativeIPv6 = true;
	facts.existingLowID = true;
	facts.incomingHighIDIPv4 = true;
	facts.incomingTrusted = true;
	const SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.replaceWithHighID);
	ASSERT_TRUE(merge.takeLastResortIPv4);
}

TEST(SourceRoutePolicy, LowIDTakesADirectCallback)
{
	SSourceRouteMergeFacts facts;
	facts.existingLowID = true;
	facts.incomingDirectCallback = true;
	ASSERT_TRUE(DecideSourceRouteMerge(facts).takeDirectCallback);
	facts.existingHasIPv4 = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).takeDirectCallback);
	facts.sameIPv4 = true;
	ASSERT_TRUE(DecideSourceRouteMerge(facts).takeDirectCallback);
	facts.existingDirectCallback = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).takeDirectCallback);
}

TEST(SourceRoutePolicy, HighIDTakesNoDirectCallback)
{
	SSourceRouteMergeFacts facts;
	facts.incomingDirectCallback = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).takeDirectCallback);
}

TEST(SourceRoutePolicy, ClientWithIPv4TakesAnAdvertisedIPv6)
{
	SSourceRouteMergeFacts facts;
	facts.existingHasIPv4 = true;
	facts.incomingRoutableIPv6 = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.takeAdvertisedIPv6);
	ASSERT_FALSE(merge.takeLastResortIPv6);
	facts.existingHasAdvertisedIPv6 = true;
	merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.takeAdvertisedIPv6);
	ASSERT_FALSE(merge.takeLastResortIPv6);
}

TEST(SourceRoutePolicy, IPv4TakenWithADirectCallbackMakesTheIPv6Advertised)
{
	SSourceRouteMergeFacts facts;
	facts.existingLowID = true;
	facts.incomingDirectCallback = true;
	facts.incomingRoutableIPv6 = true;
	ASSERT_TRUE(DecideSourceRouteMerge(facts).takeAdvertisedIPv6);
}

TEST(SourceRoutePolicy, ClientWithoutIPv4KeepsTheIPv6AsALastResort)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.incomingServerLowID = false;
	facts.incomingRoutableIPv6 = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_FALSE(merge.takeAdvertisedIPv6);
	ASSERT_TRUE(merge.takeLastResortIPv6);
	facts.existingHasLastResortIPv6 = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).takeLastResortIPv6);
}

TEST(SourceRoutePolicy, IPv6OnlyClientKeepsAnIPv4CopyAsALastResort)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.incomingDirectCallback = true;
	facts.incomingRoutableIPv6 = true;
	facts.existingNativeIPv6 = true;
	SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.takeServerRoute);
	ASSERT_FALSE(merge.takeDirectCallback);
	ASSERT_FALSE(merge.takeAdvertisedIPv6);
	ASSERT_FALSE(merge.takeLastResortIPv6);
	ASSERT_TRUE(merge.takeLastResortIPv4);

	facts.incomingDirectCallback = false;
	facts.incomingHighIDIPv4 = true;
	ASSERT_TRUE(DecideSourceRouteMerge(facts).takeLastResortIPv4);
	facts.existingHasLastResortIPv4 = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).takeLastResortIPv4);
}

TEST(SourceRoutePolicy, IPv6OnlyClientTakesNoIPv4FromALowIDServerCopy)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.existingNativeIPv6 = true;
	const SSourceRouteMerge merge = DecideSourceRouteMerge(facts);
	ASSERT_TRUE(merge.takeServerRoute);
	ASSERT_FALSE(merge.takeLastResortIPv4);
}

TEST(SourceRoutePolicy, AddresslessLowIDKeepsAHighIDCopyAsALastResort)
{
	SSourceRouteMergeFacts facts = KadClientMeetsServerCopy();
	facts.incomingServerLowID = false;
	facts.incomingHighIDIPv4 = true;
	ASSERT_TRUE(DecideSourceRouteMerge(facts).takeLastResortIPv4);
	facts.existingHasLastResortIPv4 = true;
	ASSERT_FALSE(DecideSourceRouteMerge(facts).takeLastResortIPv4);
}

namespace
{
std::vector<ESourceFallback> TriedFallbacks(
	const SSourceFallbacks &available, ESourceFallback usable, bool &used)
{
	std::vector<ESourceFallback> tried;
	used = UseFirstUsableFallback(available, [&tried, usable](ESourceFallback fallback) {
		tried.push_back(fallback);
		return fallback == usable;
	});
	return tried;
}
} // namespace

TEST(SourceRoutePolicy, FallbacksGoServerRouteThenIPv4ThenIPv6)
{
	SSourceFallbacks available;
	available.serverCandidate = true;
	available.lastResortIPv4 = true;
	available.lastResortIPv6 = true;
	bool used = false;
	const std::vector<ESourceFallback> tried =
		TriedFallbacks(available, ESourceFallback::ServerCandidate, used);
	ASSERT_TRUE(used);
	ASSERT_EQUALS(1u, tried.size());
}

TEST(SourceRoutePolicy, AFallbackWithoutARouteMovesOnToTheNext)
{
	SSourceFallbacks available;
	available.serverCandidate = true;
	available.lastResortIPv4 = true;
	available.lastResortIPv6 = true;
	bool used = false;
	std::vector<ESourceFallback> tried = TriedFallbacks(available, ESourceFallback::LastResortIPv6, used);
	ASSERT_TRUE(used);
	ASSERT_EQUALS(3u, tried.size());
	ASSERT_TRUE(tried[0] == ESourceFallback::ServerCandidate);
	ASSERT_TRUE(tried[1] == ESourceFallback::LastResortIPv4);
	ASSERT_TRUE(tried[2] == ESourceFallback::LastResortIPv6);

	// None usable: every one is spent and the source is given up.
	available.lastResortIPv6 = false;
	tried = TriedFallbacks(available, ESourceFallback::LastResortIPv6, used);
	ASSERT_FALSE(used);
	ASSERT_EQUALS(2u, tried.size());
}

TEST(SourceRoutePolicy, AnIPv6OnlyClientHasNoIPv6Fallback)
{
	SSourceFallbacks available;
	available.lastResortIPv6 = true;
	available.nativeIPv6 = true;
	bool used = true;
	ASSERT_EQUALS(0u, TriedFallbacks(available, ESourceFallback::LastResortIPv6, used).size());
	ASSERT_FALSE(used);
}

TEST(SourceRoutePolicy, AFallbackRetriesOnlyTheRoutesItChanges)
{
	unsigned failed = 0;
	for (ESourceRoute route : { ESourceRoute::Dial,
		     ESourceRoute::DirectUdpCallback,
		     ESourceRoute::ServerCallback,
		     ESourceRoute::KadBuddy }) {
		failed |= SourceRouteBit(route);
	}
	const unsigned addressRoutes =
		SourceRouteBit(ESourceRoute::Dial) | SourceRouteBit(ESourceRoute::DirectUdpCallback);
	ASSERT_EQUALS(failed & ~SourceRouteBit(ESourceRoute::ServerCallback),
		FailedAfterFallback(ESourceFallback::ServerCandidate, failed));
	ASSERT_EQUALS(failed & ~addressRoutes, FailedAfterFallback(ESourceFallback::LastResortIPv4, failed));
	ASSERT_EQUALS(failed & ~addressRoutes, FailedAfterFallback(ESourceFallback::LastResortIPv6, failed));
}

// EC_TAG_CLIENT_CONTACT_ROUTE packs the route and its four flags into one byte.
TEST(SourceRoutePolicy, AContactRouteSurvivesItsPacking)
{
	for (EContactRouteReport route : { EContactRouteReport::None,
		     EContactRouteReport::Dial,
		     EContactRouteReport::DirectUdpCallback,
		     EContactRouteReport::ServerCallback,
		     EContactRouteReport::KadBuddy,
		     EContactRouteReport::ForeignNatCallback,
		     EContactRouteReport::ServerHolePunch,
		     EContactRouteReport::NatCallback,
		     EContactRouteReport::DirectNatT }) {
		for (int flags = 0; flags < 16; ++flags) {
			const bool unproven = (flags & 1) != 0;
			const bool fallback = (flags & 2) != 0;
			const bool overIPv6 = (flags & 4) != 0;
			const bool ended = (flags & 8) != 0;
			const std::uint8_t packed =
				PackContactRoute(route, unproven, fallback, overIPv6, ended);
			ASSERT_TRUE(UnpackContactRoute(packed) == route);
			ASSERT_EQUALS(unproven, ContactRouteIsUnproven(packed));
			ASSERT_EQUALS(fallback, ContactRouteFromFallback(packed));
			ASSERT_EQUALS(overIPv6, ContactRouteOverIPv6(packed));
			ASSERT_EQUALS(ended, ContactRouteEnded(packed));
		}
	}
	// The chain's own routes report under the same numbers.
	ASSERT_TRUE(ReportedRoute(ESourceRoute::KadBuddy) == EContactRouteReport::KadBuddy);
	ASSERT_TRUE(ReportedRoute(ESourceRoute::None) == EContactRouteReport::None);
}

// A route a newer daemon knows and this build does not reads as none, flags and all.
TEST(SourceRoutePolicy, AnUnknownPackedRouteReadsAsNone)
{
	const std::uint8_t packed =
		0x0F | ContactRouteUnprovenBit | ContactRouteFallbackBit | ContactRouteEndedBit;
	ASSERT_TRUE(UnpackContactRoute(packed) == EContactRouteReport::None);
	ASSERT_TRUE(ContactRouteIsUnproven(packed));
	ASSERT_TRUE(ContactRouteFromFallback(packed));
	ASSERT_TRUE(ContactRouteEnded(packed));
}

// EC_TAG_CLIENT_CONNECTION_ROUTE packs the route, the transport and two flags into one byte.
TEST(SourceRoutePolicy, AConnectionRouteSurvivesItsPacking)
{
	for (unsigned r = 0; r <= static_cast<unsigned>(EConnectionRoute::AnsweredKadBuddyRendezvous); ++r) {
		const auto route = static_cast<EConnectionRoute>(r);
		for (EConnectionTransport transport : { EConnectionTransport::TCP,
			     EConnectionTransport::UTP,
			     EConnectionTransport::QUIC }) {
			for (int flags = 0; flags < 4; ++flags) {
				const bool overIPv6 = (flags & 1) != 0;
				const bool viaProxy = (flags & 2) != 0;
				const std::uint8_t packed =
					PackConnectionRoute(route, transport, overIPv6, viaProxy);
				ASSERT_TRUE(UnpackConnectionRoute(packed) == route);
				ASSERT_TRUE(UnpackConnectionTransport(packed) == transport);
				ASSERT_EQUALS(overIPv6, ConnectionOverIPv6(packed));
				ASSERT_EQUALS(viaProxy, ConnectionViaProxy(packed));
			}
		}
	}
	// A route or transport a newer daemon knows reads as none and TCP.
	ASSERT_TRUE(UnpackConnectionRoute(0x0F) == EConnectionRoute::None);
	ASSERT_TRUE(UnpackConnectionTransport(0x30) == EConnectionTransport::TCP);
}

// The NAT traversal data counts rendezvous routes on any transport, and a direct UDP callback only
// over uTP or QUIC. A HighID peer answered through a cross-server callback counts too (#2955).
TEST(SourceRoutePolicy, ANatTraversalConnectionIsARendezvousOrAUdpCallbackStream)
{
	for (unsigned r = 0; r <= static_cast<unsigned>(EConnectionRoute::AnsweredKadBuddyRendezvous); ++r) {
		const auto route = static_cast<EConnectionRoute>(r);
		const bool rendezvous = route == EConnectionRoute::ForeignNatCallback ||
					route == EConnectionRoute::ServerHolePunch ||
					route == EConnectionRoute::NatCallback ||
					route == EConnectionRoute::AnsweredNatCallback ||
					route == EConnectionRoute::KadBuddyRendezvous ||
					route == EConnectionRoute::AnsweredKadBuddyRendezvous;
		const bool udpCallback = route == EConnectionRoute::DirectUdpCallback ||
					 route == EConnectionRoute::AnsweredDirectCallback;
		for (EConnectionTransport transport : { EConnectionTransport::TCP,
			     EConnectionTransport::UTP,
			     EConnectionTransport::QUIC }) {
			const bool expected =
				rendezvous || (udpCallback && transport != EConnectionTransport::TCP);
			ASSERT_EQUALS(expected,
				IsNatTraversalConnection(
					PackConnectionRoute(route, transport, false, false)));
			ASSERT_EQUALS(expected,
				IsNatTraversalConnection(PackConnectionRoute(route, transport, true, true)));
		}
	}
	// The reporter's "Answered NAT callback (QUIC, IPv4)".
	ASSERT_TRUE(IsNatTraversalConnection(44));
	// A route a newer daemon knows reads as none.
	ASSERT_FALSE(IsNatTraversalConnection(0x2F));
}

// A socket we opened names its own reason; a socket we accepted is the answer to the contact in
// flight, or a peer that came on its own.
TEST(SourceRoutePolicy, AConnectionRouteFollowsWhoOpenedIt)
{
	SConnectionRouteFacts facts;
	facts.contactInFlight = true;
	facts.attempt = EContactRouteReport::ServerCallback;

	const std::pair<EConnectionOpener, EConnectionRoute> opened[] = {
		{ EConnectionOpener::Dial, EConnectionRoute::Dial },
		{ EConnectionOpener::AnswerServerCallback, EConnectionRoute::AnsweredServerCallback },
		{ EConnectionOpener::AnswerKadCallback, EConnectionRoute::AnsweredKadCallback },
		{ EConnectionOpener::AnswerDirectCallback, EConnectionRoute::AnsweredDirectCallback },
		{ EConnectionOpener::HolePunchDial, EConnectionRoute::ServerHolePunch },
		{ EConnectionOpener::NatCallbackDial, EConnectionRoute::NatCallback },
		{ EConnectionOpener::AnswerNatCallback, EConnectionRoute::AnsweredNatCallback },
		{ EConnectionOpener::KadRendezvousDial, EConnectionRoute::KadBuddyRendezvous },
	};
	for (const auto &entry : opened) {
		facts.opener = entry.first;
		ASSERT_TRUE(DecideConnectionRoute(facts) == entry.second);
	}

	facts.opener = EConnectionOpener::Accepted;
	const std::pair<EContactRouteReport, EConnectionRoute> answered[] = {
		{ EContactRouteReport::ServerCallback, EConnectionRoute::ServerCallback },
		{ EContactRouteReport::KadBuddy, EConnectionRoute::KadBuddyCallback },
		{ EContactRouteReport::DirectUdpCallback, EConnectionRoute::DirectUdpCallback },
		{ EContactRouteReport::ForeignNatCallback, EConnectionRoute::ForeignNatCallback },
		{ EContactRouteReport::ServerHolePunch, EConnectionRoute::ServerHolePunch },
		{ EContactRouteReport::NatCallback, EConnectionRoute::NatCallback },
		// Our dial was in flight, but the peer reached us first.
		{ EContactRouteReport::Dial, EConnectionRoute::Inbound },
		{ EContactRouteReport::None, EConnectionRoute::Inbound },
	};
	for (const auto &entry : answered) {
		facts.attempt = entry.first;
		ASSERT_TRUE(DecideConnectionRoute(facts) == entry.second);
	}

	// A stream from a peer a rendezvous announced is that NAT-T meeting, named by our own step.
	facts.opener = EConnectionOpener::AcceptedRendezvous;
	facts.attempt = EContactRouteReport::NatCallback;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::NatCallback);
	facts.attempt = EContactRouteReport::ForeignNatCallback;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::ForeignNatCallback);
	facts.attempt = EContactRouteReport::ServerHolePunch;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::ServerHolePunch);
	// The source of our Kad rendezvous dialled us on the punched path.
	facts.attempt = EContactRouteReport::KadBuddy;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::KadBuddyRendezvous);
	// Without a step of ours, we answered the peer's hole punch or NAT callback.
	facts.contactInFlight = false;
	facts.attempt = EContactRouteReport::None;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::ServerHolePunch);
	facts.opener = EConnectionOpener::AcceptedNatCallbackRendezvous;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::AnsweredNatCallback);
	facts.contactInFlight = true;
	facts.attempt = EContactRouteReport::NatCallback;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::NatCallback);
	// Our dial on a path our cross-server request opened is that request.
	facts.opener = EConnectionOpener::HolePunchDial;
	facts.attempt = EContactRouteReport::ForeignNatCallback;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::ForeignNatCallback);
	// Our dial on a Kad rendezvous is ours, whatever server step is out as well.
	facts.opener = EConnectionOpener::KadRendezvousDial;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::KadBuddyRendezvous);
	// A requester our Kad buddy forwarded, unless a server step of ours to it is out.
	facts.opener = EConnectionOpener::AcceptedKadRendezvous;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::ForeignNatCallback);
	facts.contactInFlight = false;
	facts.attempt = EContactRouteReport::None;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::AnsweredKadBuddyRendezvous);
	// The sender of a direct NAT-T request we served, unless a server step of ours to it is out.
	facts.opener = EConnectionOpener::AcceptedDirectRendezvous;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::AnsweredDirectCallback);
	facts.contactInFlight = true;
	facts.attempt = EContactRouteReport::ServerHolePunch;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::ServerHolePunch);
	facts.opener = EConnectionOpener::Accepted;

	// A callback we asked for long ago does not explain a peer that dials us now.
	facts.contactInFlight = false;
	facts.attempt = EContactRouteReport::ServerCallback;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::Inbound);
}

// The callback request a socket answers names it; only without one do the NAT-T dial flags.
TEST(SourceRoutePolicy, AnAnsweredCallbackNamesTheSocket)
{
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::Dial, false, false, false) ==
		    EConnectionOpener::Dial);
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::Dial, false, true, false) ==
		    EConnectionOpener::HolePunchDial);
	// A NAT callback dial is a hole-punch dial too; the NAT callback flag is the more specific one.
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::Dial, true, true, false) ==
		    EConnectionOpener::NatCallbackDial);
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::AnswerNatCallback, true, true, false) ==
		    EConnectionOpener::AnswerNatCallback);
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::AnswerServerCallback, false, false, false) ==
		    EConnectionOpener::AnswerServerCallback);
	// The Kad rendezvous names a hole-punch dial, and nothing else.
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::Dial, false, true, true) ==
		    EConnectionOpener::KadRendezvousDial);
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::Dial, false, false, true) ==
		    EConnectionOpener::Dial);
	ASSERT_TRUE(ResolveConnectionOpener(EConnectionOpener::AnswerKadCallback, false, true, true) ==
		    EConnectionOpener::AnswerKadCallback);
}

// A LowID-to-LowID wait is ours only while a NAT-T step is fresh; the other contact states always
// are, and an upload callback of ours names the answer with its own route.
TEST(SourceRoutePolicy, AContactIsInFlightOnlyWhileOursIsAwaited)
{
	const auto inFlight = [](std::uint8_t downloadState,
				      std::uint8_t uploadState,
				      EContactRouteReport attempt,
				      std::uint64_t stepAgeMs = 0) {
		SContactInFlightFacts facts;
		facts.downloadState = downloadState;
		facts.uploadState = uploadState;
		facts.attempt = attempt;
		facts.natStepAgeMs = stepAgeMs;
		return ContactInFlight(facts);
	};
	for (std::uint8_t state : { DS_CONNECTING, DS_WAITCALLBACK, DS_WAITCALLBACKKAD }) {
		ASSERT_TRUE(inFlight(state, US_NONE, EContactRouteReport::None).has_value());
	}
	for (EContactRouteReport step : { EContactRouteReport::ForeignNatCallback,
		     EContactRouteReport::ServerHolePunch,
		     EContactRouteReport::NatCallback }) {
		ASSERT_TRUE(inFlight(DS_LOWTOLOWIP, US_NONE, step) == step);
		// The step was answered or lost long ago: the state outlives it while we stay LowID.
		ASSERT_FALSE(inFlight(DS_LOWTOLOWIP, US_NONE, step, kNatStepAnswerWindowMs).has_value());
	}
	// A Kad rendezvous for as long as its attempt: the source may dial us on the punched path.
	ASSERT_TRUE(
		inFlight(
			DS_LOWTOLOWIP, US_NONE, EContactRouteReport::KadBuddy, kKadRendezvousAttemptMs - 1) ==
		EContactRouteReport::KadBuddy);
	ASSERT_FALSE(inFlight(DS_LOWTOLOWIP, US_NONE, EContactRouteReport::KadBuddy, kKadRendezvousAttemptMs)
			     .has_value());
	// No step was sent this round, or the route is an older attempt's.
	ASSERT_FALSE(inFlight(DS_LOWTOLOWIP, US_NONE, EContactRouteReport::None).has_value());
	ASSERT_FALSE(inFlight(DS_LOWTOLOWIP, US_NONE, EContactRouteReport::ServerCallback).has_value());
	ASSERT_FALSE(inFlight(DS_ONQUEUE, US_NONE, EContactRouteReport::ServerCallback).has_value());
	ASSERT_FALSE(inFlight(DS_NONE, US_NONE, EContactRouteReport::Dial).has_value());
	// An upload connect is a contact of ours as well.
	ASSERT_TRUE(inFlight(DS_NONE, US_CONNECTING, EContactRouteReport::None).has_value());

	// A queued uploader we asked to call us back: its answer is that callback, not a peer that
	// came on its own.
	SContactInFlightFacts facts;
	facts.uploadState = US_ONUPLOADQUEUE;
	facts.uploadCallbackInFlight = true;
	facts.uploadCallbackRoute = EContactRouteReport::ServerHolePunch;
	ASSERT_TRUE(ContactInFlight(facts) == EContactRouteReport::ServerHolePunch);
	// Our download contact, when one is out, comes first.
	facts.downloadState = DS_WAITCALLBACK;
	facts.attempt = EContactRouteReport::KadBuddy;
	ASSERT_TRUE(ContactInFlight(facts) == EContactRouteReport::KadBuddy);
}

// The GUIs say "Connecting via" only while the attempt is awaited. A LowID-to-LowID wait outlasts
// its step: a server step ends with its answer window or its refused punch, a Kad rendezvous with
// its attempt.
TEST(SourceRoutePolicy, AnAttemptIsAwaitedOnlyWhileItCanBeAnswered)
{
	const auto awaited = [](std::uint8_t downloadState,
				     EContactRouteReport attempt,
				     std::uint64_t stepAgeMs = 0,
				     bool punchRefused = false,
				     std::uint8_t uploadState = US_NONE) {
		SContactAttemptFacts facts;
		facts.downloadState = downloadState;
		facts.uploadState = uploadState;
		facts.attempt = attempt;
		facts.stepAgeMs = stepAgeMs;
		facts.punchRefused = punchRefused;
		return ContactAttemptAwaited(facts);
	};
	for (std::uint8_t state : { DS_CONNECTING, DS_WAITCALLBACK, DS_WAITCALLBACKKAD }) {
		// The state lasts as long as the attempt does, whatever an older step's age.
		ASSERT_TRUE(awaited(state, EContactRouteReport::Dial, kNatStepAnswerWindowMs));
	}
	for (EContactRouteReport step : { EContactRouteReport::ForeignNatCallback,
		     EContactRouteReport::ServerHolePunch,
		     EContactRouteReport::NatCallback }) {
		ASSERT_TRUE(awaited(DS_LOWTOLOWIP, step, kNatStepAnswerWindowMs - 1));
		ASSERT_FALSE(awaited(DS_LOWTOLOWIP, step, kNatStepAnswerWindowMs));
	}
	// A refused punch ends at once; the refusal says nothing about the other steps.
	ASSERT_FALSE(awaited(DS_LOWTOLOWIP, EContactRouteReport::ServerHolePunch, 0, true));
	ASSERT_TRUE(awaited(DS_LOWTOLOWIP, EContactRouteReport::NatCallback, 0, true));
	ASSERT_TRUE(awaited(DS_LOWTOLOWIP, EContactRouteReport::KadBuddy, kKadRendezvousAttemptMs - 1));
	ASSERT_FALSE(awaited(DS_LOWTOLOWIP, EContactRouteReport::KadBuddy, kKadRendezvousAttemptMs));
	// An IPv6 callback that went unanswered sent the source back to the wait.
	ASSERT_FALSE(awaited(DS_LOWTOLOWIP, EContactRouteReport::ServerCallback));
	// Connected, queued or given up: the attempt is over.
	ASSERT_FALSE(awaited(DS_ONQUEUE, EContactRouteReport::ServerCallback));
	ASSERT_FALSE(awaited(DS_NONE, EContactRouteReport::Dial));
	// An upload connect is an attempt as well.
	ASSERT_TRUE(awaited(DS_NONE, EContactRouteReport::Dial, 0, false, US_CONNECTING));
	// No attempt yet: nothing to await.
	ASSERT_FALSE(awaited(DS_CONNECTING, EContactRouteReport::None));
}

// Channels merge into a set; only a set that already had one counts the gain.
TEST(SourceRoutePolicy, SourceOriginsMergeAndCountOnlyLaterChannels)
{
	unsigned mask = 0;
	ASSERT_FALSE(MergeSourceOrigins(mask, SourceFromBit(SF_KADEMLIA)));
	ASSERT_EQUALS(SourceFromBit(SF_KADEMLIA), mask);
	ASSERT_FALSE(MergeSourceOrigins(mask, SourceFromBit(SF_KADEMLIA)));
	ASSERT_TRUE(MergeSourceOrigins(mask, SourceFromBit(SF_LOCAL_SERVER)));
	ASSERT_EQUALS(SourceFromBit(SF_KADEMLIA) | SourceFromBit(SF_LOCAL_SERVER), mask);
	ASSERT_FALSE(MergeSourceOrigins(mask, 0));
}

// A swap takes the target file's own origin and leaves the current one only for a target without.
TEST(SourceRoutePolicy, ASwapTakesTheTargetFilesOrigin)
{
	const SSourceOrigin current{ SF_KADEMLIA, SourceFromBit(SF_KADEMLIA) };
	const SSourceOrigin target{ SF_PASSIVE,
		SourceFromBit(SF_PASSIVE) | SourceFromBit(SF_SOURCE_EXCHANGE) };
	const SSourceOrigin swapped = OriginAfterSwap(current, target);
	ASSERT_TRUE(swapped.from == SF_PASSIVE);
	ASSERT_EQUALS(target.mask, swapped.mask);

	const SSourceOrigin kept = OriginAfterSwap(current, SSourceOrigin{});
	ASSERT_TRUE(kept.from == SF_KADEMLIA);
	ASSERT_EQUALS(current.mask, kept.mask);
}

TEST(SourceRoutePolicy, DirectCallbackThrottleBoundary)
{
	ASSERT_FALSE(IsDirectCallbackThrottled(0, 100, 1000));
	ASSERT_TRUE(IsDirectCallbackThrottled(100, 100, 1000));
	ASSERT_TRUE(IsDirectCallbackThrottled(100, 100 + 999, 1000));
	ASSERT_FALSE(IsDirectCallbackThrottled(100, 100 + 1000, 1000));
	ASSERT_FALSE(IsDirectCallbackThrottled(100, 99, 1000));
}

TEST(SourceRoutePolicy, UnthrottledDirectCallbackIsChosen)
{
	const SSourceRouteChoice choice = ChooseSourceRoute(LowIDWithEveryRoute(), false);
	ASSERT_TRUE(choice.route == ESourceRoute::DirectUdpCallback);
	ASSERT_FALSE(choice.directHeld);
}

// A direct request went out lately, from either side: the download side tries the next route.
TEST(SourceRoutePolicy, ThrottledDirectCallbackMovesOnWithoutFailing)
{
	SSourceRouteFacts facts = LowIDWithEveryRoute();
	SSourceRouteChoice choice = ChooseSourceRoute(facts, true);
	ASSERT_TRUE(choice.route == ESourceRoute::ServerCallback);
	ASSERT_TRUE(choice.directHeld);
	ASSERT_EQUALS(0U, facts.failed);
	facts.onOurServer = false;
	facts.hasBuddyID = false;
	facts.foreignNatCallback = false;
	choice = ChooseSourceRoute(facts, true);
	ASSERT_TRUE(choice.route == ESourceRoute::None);
	ASSERT_TRUE(choice.directHeld);
}

TEST(SourceRoutePolicy, ThrottleHoldsOnlyAnUntriedDirectCallback)
{
	SSourceRouteFacts facts = LowIDWithEveryRoute();
	Fail(facts, ESourceRoute::DirectUdpCallback);
	SSourceRouteChoice choice = ChooseSourceRoute(facts, true);
	ASSERT_TRUE(choice.route == ESourceRoute::ServerCallback);
	ASSERT_FALSE(choice.directHeld);
	choice = ChooseSourceRoute(HighID(), true);
	ASSERT_TRUE(choice.route == ESourceRoute::Dial);
	ASSERT_FALSE(choice.directHeld);
}

// The Kad rendezvous is asked again while no server path works on the source. A step that ended
// leaves its route behind, and that must not stop it.
TEST(SourceRoutePolicy, KadRendezvousRetryWaitsOnlyForAServerPathAtWork)
{
	const auto may = [](EContactRouteReport route,
				 bool callbackPending = false,
				 bool owed = false,
				 bool stepOver = false) {
		SKadRendezvousRetryFacts facts;
		facts.lastRoute = route;
		facts.serverCallbackPending = callbackPending;
		facts.holePunchOwed = owed;
		facts.natStepOver = stepOver;
		return MayRetryKadRendezvous(facts);
	};
	ASSERT_TRUE(may(EContactRouteReport::None));
	ASSERT_TRUE(may(EContactRouteReport::KadBuddy));
	// The direct request to a type 6 source is the same kind of step: asked again once it allows.
	ASSERT_TRUE(may(EContactRouteReport::DirectNatT));
	ASSERT_FALSE(may(EContactRouteReport::DirectNatT, false, true));
	ASSERT_TRUE(may(EContactRouteReport::ServerCallback));
	ASSERT_FALSE(may(EContactRouteReport::ServerCallback, true));
	for (const EContactRouteReport step : { EContactRouteReport::ForeignNatCallback,
		     EContactRouteReport::ServerHolePunch,
		     EContactRouteReport::NatCallback }) {
		// Until nothing can answer it: its window passed, or the server refused the punch.
		ASSERT_FALSE(may(step));
		ASSERT_TRUE(may(step, false, false, true));
	}
	// A 0x60 the request limits held back goes first, whatever the last step was.
	for (const EContactRouteReport route : { EContactRouteReport::None,
		     EContactRouteReport::KadBuddy,
		     EContactRouteReport::ServerCallback,
		     EContactRouteReport::NatCallback }) {
		ASSERT_FALSE(may(route, false, true, true));
	}
	// Only the NAT-T steps of a source waiting LowID-to-LowID.
	ASSERT_FALSE(may(EContactRouteReport::Dial, false, false, true));
	ASSERT_FALSE(may(EContactRouteReport::DirectUdpCallback, false, false, true));
}

// A direct request to a type 6 source waits as long as the Kad rendezvous attempt it shares.
TEST(SourceRoutePolicy, ADirectNatTStepLastsAsLongAsAKadRendezvous)
{
	ASSERT_TRUE(LowToLowStepInWindow(EContactRouteReport::DirectNatT, kKadRendezvousAttemptMs - 1));
	ASSERT_FALSE(LowToLowStepInWindow(EContactRouteReport::DirectNatT, kKadRendezvousAttemptMs));
	ASSERT_TRUE(LowToLowStepInWindow(EContactRouteReport::KadBuddy, kKadRendezvousAttemptMs - 1));
}

// A connection our direct request to a type 6 source led to reads as the direct callback it asked
// for, as the served side reports it (#2679): its uTP or QUIC transport tells it from the stock TCP
// dial-back. Our dial on its punch, its dial on our punch, or its plain dial back.
TEST(SourceRoutePolicy, ADirectNatTConnectionIsNamedAfterIt)
{
	SConnectionRouteFacts facts;
	facts.contactInFlight = true;
	facts.attempt = EContactRouteReport::DirectNatT;
	facts.opener = EConnectionOpener::KadRendezvousDial;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::DirectUdpCallback);
	facts.opener = EConnectionOpener::AcceptedRendezvous;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::DirectUdpCallback);
	facts.opener = EConnectionOpener::Accepted;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::DirectUdpCallback);
	// Our dial on a Kad buddy rendezvous stays that.
	facts.attempt = EContactRouteReport::KadBuddy;
	facts.opener = EConnectionOpener::KadRendezvousDial;
	ASSERT_TRUE(DecideConnectionRoute(facts) == EConnectionRoute::KadBuddyRendezvous);
}

// Our own Kad requests wait for the source's hello without a server path: the buddy rendezvous and
// the direct request to a type 6 source. Its hello then asks for the file even with both server
// paths turned off.
TEST(SourceRoutePolicy, OnlyOurKadRequestsAreKadRequesterSteps)
{
	ASSERT_TRUE(IsKadRequesterStep(EContactRouteReport::KadBuddy));
	ASSERT_TRUE(IsKadRequesterStep(EContactRouteReport::DirectNatT));
	for (EContactRouteReport route : { EContactRouteReport::None,
		     EContactRouteReport::Dial,
		     EContactRouteReport::DirectUdpCallback,
		     EContactRouteReport::ServerCallback,
		     EContactRouteReport::ForeignNatCallback,
		     EContactRouteReport::ServerHolePunch,
		     EContactRouteReport::NatCallback }) {
		ASSERT_FALSE(IsKadRequesterStep(route));
	}
}

namespace
{
using BrokenRouteRules = std::map<std::string, std::pair<int, wxString>>;

const ESourceRoute kRoutes[] = { ESourceRoute::Dial,
	ESourceRoute::DirectUdpCallback,
	ESourceRoute::ServerCallback,
	ESourceRoute::KadBuddy,
	ESourceRoute::ForeignNatCallback };

// The routes a source offers, as the rules state them, apart from NextSourceRoute(): a dial unless
// only a callback reaches it; a direct callback when offered; our server's callback and a foreign
// server's NAT callback for a callback-only source on them; its Kad buddy with Kad up, which a
// HighID gets only once its dial failed and only when we can be called back.
bool Allowed(const SSourceRouteFacts &facts, ESourceRoute route)
{
	const bool dialFailed = (facts.failed & SourceRouteBit(ESourceRoute::Dial)) != 0;
	switch (route) {
	case ESourceRoute::Dial:
		return !facts.callbackOnly;
	case ESourceRoute::DirectUdpCallback:
		return facts.directCallback;
	case ESourceRoute::ServerCallback:
		return facts.callbackOnly && facts.onOurServer;
	case ESourceRoute::KadBuddy:
		return facts.hasBuddyID && facts.kadConnected &&
		       (facts.callbackOnly || (dialFailed && facts.canTakeCallback));
	case ESourceRoute::ForeignNatCallback:
		return facts.callbackOnly && facts.foreignNatCallback;
	case ESourceRoute::None:
		break;
	}
	return false;
}

bool Untried(const SSourceRouteFacts &facts, ESourceRoute route)
{
	return (facts.failed & SourceRouteBit(route)) == 0;
}

// eMule 0.70b's order (TryToConnect(), BaseClient.cpp:1399-1460): a HighID is dialled; a LowID gets
// the direct UDP callback, then our server's callback, then the Kad callback. The foreign server's
// NAT callback, which eMule does not have, comes last.
ESourceRoute FirstInEmuleOrder(const SSourceRouteFacts &facts)
{
	for (ESourceRoute route : { ESourceRoute::DirectUdpCallback,
		     ESourceRoute::Dial,
		     ESourceRoute::ServerCallback,
		     ESourceRoute::KadBuddy,
		     ESourceRoute::ForeignNatCallback }) {
		if (Allowed(facts, route) && Untried(facts, route)) {
			return route;
		}
	}
	return ESourceRoute::None;
}

void CheckRouteRules(const SSourceRouteFacts &facts,
	bool directThrottled,
	const std::function<wxString()> &describe,
	BrokenRouteRules &broken)
{
	const auto rule = [&](bool kept, const char *name) {
		if (!kept && broken[name].first++ == 0) {
			broken[name].second = describe();
		}
	};
	const ESourceRoute next = NextSourceRoute(facts);
	const SSourceRouteChoice choice = ChooseSourceRoute(facts, directThrottled);
	bool anyOpen = false;
	for (ESourceRoute route : kRoutes) {
		anyOpen = anyOpen || (Allowed(facts, route) && Untried(facts, route));
	}

	for (const ESourceRoute picked : { next, choice.route }) {
		rule(picked == ESourceRoute::None || Untried(facts, picked), "never a route that failed");
		rule(picked == ESourceRoute::None || Allowed(facts, picked),
			"only a route the source offers");
		rule(!(facts.callbackOnly && picked == ESourceRoute::Dial), "callback only: never a dial");
		rule(picked != ESourceRoute::ServerCallback || facts.onOurServer,
			"the server callback only on our server");
		rule(picked != ESourceRoute::ForeignNatCallback || facts.foreignNatCallback,
			"the foreign NAT callback only when offered");
		rule(picked != ESourceRoute::KadBuddy || (facts.hasBuddyID && facts.kadConnected),
			"the Kad buddy only with a buddy ID and Kad up");
		rule(picked != ESourceRoute::KadBuddy || facts.callbackOnly ||
				(!Untried(facts, ESourceRoute::Dial) && facts.canTakeCallback),
			"a HighID's buddy only after its dial failed, and only if we can be called back");
	}
	rule(next != ESourceRoute::None || !anyOpen, "never None while an offered route has not failed");
	rule(!(facts.directCallback && Untried(facts, ESourceRoute::DirectUdpCallback)) ||
			next == ESourceRoute::DirectUdpCallback,
		"the direct UDP callback first whenever offered and not failed");
	rule(next == FirstInEmuleOrder(facts), "the order is eMule's");
	rule(choice.directHeld == (directThrottled && next == ESourceRoute::DirectUdpCallback),
		"held only when the direct callback would be next");
	if (choice.directHeld) {
		// A held callback is skipped, not failed: the choice is the next route with it still untried.
		SSourceRouteFacts without = facts;
		without.directCallback = false;
		rule(choice.route == NextSourceRoute(without),
			"a held direct callback moves on to the next route");
	} else {
		rule(choice.route == next, "not held: the choice is the next route");
	}
}
} // namespace

// Every SSourceRouteFacts, every mask of failed routes, throttled or not, against the rules.
TEST(SourceRoutePolicy, EveryRouteChoiceKeepsTheRouteRules)
{
	constexpr int kFlags = 1 << 7;
	constexpr unsigned kMasks = 1u << 5;
	BrokenRouteRules broken;
	int cases = 0;
	for (int bits = 0; bits < kFlags; ++bits) {
		for (unsigned mask = 0; mask < kMasks; ++mask) {
			SSourceRouteFacts facts;
			facts.callbackOnly = (bits & 1) != 0;
			facts.directCallback = (bits & 2) != 0;
			facts.onOurServer = (bits & 4) != 0;
			facts.hasBuddyID = (bits & 8) != 0;
			facts.kadConnected = (bits & 16) != 0;
			facts.canTakeCallback = (bits & 32) != 0;
			facts.foreignNatCallback = (bits & 64) != 0;
			for (unsigned i = 0; i < 5; ++i) {
				if ((mask & (1u << i)) != 0) {
					facts.failed |= SourceRouteBit(kRoutes[i]);
				}
			}
			for (bool throttled : { false, true }) {
				++cases;
				const auto describe = [&] {
					return wxString::Format("flags %d, failed %u, throttled %d",
						bits,
						facts.failed,
						throttled);
				};
				CheckRouteRules(facts, throttled, describe, broken);
			}
		}
	}
	ASSERT_EQUALS(8192, cases);
	wxString report;
	for (const auto &entry : broken) {
		report += wxString::Format(
			"\n  %s: %d cases, first: %s", entry.first, entry.second.first, entry.second.second);
	}
	ASSERT_TRUE_M(broken.empty(), "Broken route rules:" + report);
}
