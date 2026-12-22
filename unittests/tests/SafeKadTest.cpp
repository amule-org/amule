//								-*- C++ -*-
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
#include <kademlia/net/SafeKad.h>
#include <protocol/kad2/Constants.h>

using namespace muleunit;
using Kademlia::CSafeKad;
using Kademlia::CUInt128;

// A fixed "now" for every test; the class takes the time as a parameter, so no
// test here waits on a real clock.
static const time_t T0 = 1700000000;

static const uint32_t IP_A = 0x0A000001;
static const uint32_t IP_B = 0x0A000002;
static const uint16_t PORT_A = 4672;
static const uint16_t PORT_B = 4673;

static CUInt128 Id(uint32_t seed)
{
	return CUInt128(seed);
}

DECLARE_SIMPLE(SafeKad)

TEST(SafeKad, FirstSightingOfANodeIsAccepted)
{
	CSafeKad safe;
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, true, T0));
	ASSERT_EQUALS(1u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0));
}

TEST(SafeKad, SameIdentityIsAcceptedRepeatedly)
{
	CSafeKad safe;
	for (unsigned i = 0; i < 20; ++i) {
		ASSERT_FALSE(
			safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, true, T0 + i));
	}
	ASSERT_EQUALS(1u, (unsigned)safe.GetTrackedNodeCount());
}

TEST(SafeKad, RapidIdentityRotationIsRejectedAndMarkedProblematic)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));

	// Same address, new ID, well inside the one-hour minimum interval.
	const time_t soon = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL - 1;
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, soon));

	// The contact must be rejected...
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, soon));
	// ...and the address must be on the problematic list.
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, soon));
}

TEST(SafeKad, IdentityChangeAfterTheIntervalIsAccepted)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));

	const time_t later = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL + 1;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(2), true, later));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, later));
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, later));
}

TEST(SafeKad, RepeatedRotationEscalatesToABan)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));
	// First rotation: problematic.
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, T0 + 10));
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));

	// Second rotation while still problematic: banned.
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(3), true, T0 + 20));
	ASSERT_TRUE(safe.IsBanned(IP_A, T0 + 20));
	// A banned address stops being tracked; there is nothing left to weigh.
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(3), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 20));
}

// A node that changed its ID once keeps using the new one, so every later proof repeats the same
// change. Counting the repeats banned its address, and everyone behind it, for a single change.
TEST(SafeKad, RepeatingOneIdentityChangeNeverBans)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));
	const time_t end = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL;
	for (time_t now = T0 + 600; now < end; now += 60) {
		ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, now));
		ASSERT_FALSE(safe.IsBanned(IP_A, now));
	}
	// The interval ends the wait.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, end));
}

TEST(SafeKad, AnotherIdentityAfterARepeatedOneStillBans)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, T0 + 10));
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, T0 + 20));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 20));
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(3), true, T0 + 30));
	ASSERT_TRUE(safe.IsBanned(IP_A, T0 + 30));
}

TEST(SafeKad, IsBadNodeReportsANewBan)
{
	CSafeKad safe;
	bool banned = true;
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0, &banned));
	ASSERT_FALSE(banned);
	ASSERT_TRUE(
		safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 10, &banned));
	ASSERT_FALSE(banned);
	ASSERT_TRUE(
		safe.IsBadNode(IP_A, PORT_A, Id(3), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 20, &banned));
	ASSERT_TRUE(banned);
	ASSERT_TRUE(
		safe.IsBadNode(IP_A, PORT_A, Id(4), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 30, &banned));
	ASSERT_FALSE(banned);
}

TEST(SafeKad, DisablingLiftsBansAndAcceptsEveryNode)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_B, PORT_A, Id(1), true, T0));
	safe.BanAddress(IP_A, T0);
	safe.SetEnabled(false);
	ASSERT_FALSE(safe.IsBanned(IP_A, T0));
	for (unsigned i = 0; i < 5; ++i) {
		ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(i), true, T0 + i));
		ASSERT_FALSE(
			safe.IsBadNode(IP_A, PORT_A, Id(i), KADEMLIA_VERSION_DEFAULT, true, false, T0 + i));
		ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_B, PORT_A, Id(i), T0 + i));
	}
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());

	safe.SetEnabled(true);
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0 + 10));
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, T0 + 20));
}

TEST(SafeKad, AnUnverifiedClaimCannotOverwriteAVerifiedIdentity)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));

	// Long past the interval, so the rate limit is not what rejects this.
	const time_t later = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL * 2;
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(9), false, later));
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(9), KADEMLIA_VERSION_DEFAULT, false, false, later));
	// The verified identity is still the one we hold.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, later));
}

TEST(SafeKad, PreVersion8NodesGetNoUnverifiedIdentityChangeAtAll)
{
	CSafeKad safe;
	// Tracked unverified, so the "verified beats unverified" rule is not
	// what is doing the work here.
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), false, T0));

	// Keep the entry's last-reference time fresh while its last identity change ages. That is
	// what a node we keep talking to looks like; without it, NODE_MAX_REFERENCE_AGE would
	// reclaim the entry before the identity-change interval had elapsed and there would be
	// nothing left to reject.
	const time_t later = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL * 2;
	safe.TrackNode(IP_A, PORT_A, Id(1), false, later - 1);

	// A 0x07 node could not prove which port it listens on.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), 0x07, false, false, later));
	// The same change from a 0x08 node, past the interval, is fine.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(2), 0x08, true, false, later));
}

TEST(SafeKad, OneNodePerAddressIsEnforcedWhenAsked)
{
	CSafeKad safe;
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, true, T0));

	// A second Kad port on the same address.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_B, Id(2), KADEMLIA_VERSION_DEFAULT, true, true, T0));
	// The first port keeps working.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, true, T0));
	// A different address is unaffected.
	ASSERT_FALSE(safe.IsBadNode(IP_B, PORT_B, Id(3), KADEMLIA_VERSION_DEFAULT, true, true, T0));

	// With the check off (the search-response path, where the contact is
	// already in our routing table), the second port is allowed.
	CSafeKad relaxed;
	ASSERT_FALSE(relaxed.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0));
	ASSERT_FALSE(relaxed.IsBadNode(IP_A, PORT_B, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, T0));
}

TEST(SafeKad, ProblematicEntriesExpireAfterTheirHorizon)
{
	CSafeKad safe;
	safe.TrackProblematicNode(IP_A, PORT_A, T0);
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0));
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0 + CSafeKad::MAX_PROBLEMATIC_TIME));

	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + CSafeKad::MAX_PROBLEMATIC_TIME + 1));
	ASSERT_EQUALS(0u, (unsigned)safe.GetProblematicNodeCount());
}

TEST(SafeKad, BansLapseAfterFourHours)
{
	CSafeKad safe;
	safe.BanAddress(IP_A, T0);
	ASSERT_TRUE(safe.IsBanned(IP_A, T0));
	ASSERT_TRUE(safe.IsBanned(IP_A, T0 + CSafeKad::MAX_BAN_TIME));
	ASSERT_EQUALS((unsigned)(4 * 3600), (unsigned)CSafeKad::MAX_BAN_TIME);

	// Past the ceiling the address is judged on its current behaviour alone.
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + CSafeKad::MAX_BAN_TIME + 1));
	ASSERT_EQUALS(0u, (unsigned)safe.GetBannedAddressCount());
	ASSERT_FALSE(safe.IsBadNode(
		IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, true, T0 + CSafeKad::MAX_BAN_TIME + 1));
}

TEST(SafeKad, ABannedAddressIsProblematicByConstruction)
{
	CSafeKad safe;
	safe.BanAddress(IP_A, T0);
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0));
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_B, T0));
	// And it is not tracked or re-marked while banned.
	safe.TrackProblematicNode(IP_A, PORT_A, T0);
	ASSERT_EQUALS(0u, (unsigned)safe.GetProblematicNodeCount());
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());
}

TEST(SafeKad, TrackedTableStaysBoundedUnderSustainedTraffic)
{
	CSafeKad safe;
	// Every address is distinct and fresh, which is the shape of a flood:
	// nothing is old enough for the age horizon to reclaim.
	for (unsigned i = 0; i < CSafeKad::MAX_TRACKED_NODES + 500; ++i) {
		safe.TrackNode(0x20000000 + i, PORT_A, Id(i), true, T0);
	}
	ASSERT_TRUE(safe.GetTrackedNodeCount() <= CSafeKad::MAX_TRACKED_NODES);
	ASSERT_EQUALS((unsigned)CSafeKad::MAX_TRACKED_NODES, (unsigned)safe.GetTrackedNodeCount());
}

TEST(SafeKad, ProblematicTableStaysBoundedUnderSustainedTraffic)
{
	CSafeKad safe;
	for (unsigned i = 0; i < CSafeKad::MAX_PROBLEMATIC_NODES + 500; ++i) {
		safe.TrackProblematicNode(0x30000000 + i, PORT_A, T0);
	}
	ASSERT_EQUALS((unsigned)CSafeKad::MAX_PROBLEMATIC_NODES, (unsigned)safe.GetProblematicNodeCount());
}

TEST(SafeKad, BannedTableStaysBoundedUnderSustainedTraffic)
{
	CSafeKad safe;
	for (unsigned i = 0; i < CSafeKad::MAX_BANNED_ADDRESSES + 500; ++i) {
		safe.BanAddress(0x40000000 + i, T0);
	}
	ASSERT_EQUALS((unsigned)CSafeKad::MAX_BANNED_ADDRESSES, (unsigned)safe.GetBannedAddressCount());
}

TEST(SafeKad, TableCapacitiesMatchTheSpecifiedBounds)
{
	ASSERT_EQUALS(10000u, (unsigned)CSafeKad::MAX_TRACKED_NODES);
	ASSERT_EQUALS(10000u, (unsigned)CSafeKad::MAX_PROBLEMATIC_NODES);
	ASSERT_EQUALS(1000u, (unsigned)CSafeKad::MAX_BANNED_ADDRESSES);
	ASSERT_EQUALS(3600u, (unsigned)CSafeKad::MIN_ID_CHANGE_INTERVAL);
	ASSERT_EQUALS(300u, (unsigned)CSafeKad::MAX_PROBLEMATIC_TIME);
}

TEST(SafeKad, EvictionAtCapacityDropsTheLeastRecentlyReferencedEntry)
{
	CSafeKad safe;
	// One timestamp for the whole fill, so nothing is reclaimable by the age
	// horizon and the capacity path is what has to do the work.
	for (unsigned i = 0; i < CSafeKad::MAX_TRACKED_NODES; ++i) {
		safe.TrackNode(0x50000000 + i, PORT_A, Id(i), true, T0);
	}
	ASSERT_EQUALS((unsigned)CSafeKad::MAX_TRACKED_NODES, (unsigned)safe.GetTrackedNodeCount());

	// Refresh one address so it is strictly the most recently referenced.
	safe.TrackNode(0x50000005, PORT_A, Id(5), true, T0 + 1);

	// A new address has to displace something, and the table must not grow.
	ASSERT_TRUE(safe.TrackNode(0x5FFFFFFF, PORT_A, Id(0xFFFF), true, T0 + 1));
	ASSERT_EQUALS((unsigned)CSafeKad::MAX_TRACKED_NODES, (unsigned)safe.GetTrackedNodeCount());

	// The refreshed address survived: it still remembers its identity, so a
	// rotation inside the one-hour interval is refused.
	ASSERT_TRUE(safe.IsBadNode(
		0x50000005, PORT_A, Id(0xBEEF), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 1));

	// The least recently referenced address is the one that went: a new identity for it is
	// accepted as a first sighting rather than rejected as a rotation, which is only possible
	// if its entry is really gone.
	ASSERT_TRUE(safe.TrackNode(0x50000000, PORT_A, Id(0x1234), true, T0 + 1));
}

TEST(SafeKad, CleanupReclaimsEntriesPastTheirReferenceHorizon)
{
	CSafeKad safe;
	safe.TrackNode(IP_A, PORT_A, Id(1), true, T0);
	safe.TrackProblematicNode(IP_B, PORT_B, T0);
	safe.BanAddress(0x0A000003, T0);
	ASSERT_EQUALS(1u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_EQUALS(1u, (unsigned)safe.GetProblematicNodeCount());
	ASSERT_EQUALS(1u, (unsigned)safe.GetBannedAddressCount());

	// Past the node and problematic horizons, but not the ban one.
	safe.Cleanup(T0 + CSafeKad::NODE_MAX_REFERENCE_AGE + 1);
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_EQUALS(0u, (unsigned)safe.GetProblematicNodeCount());
	ASSERT_EQUALS(1u, (unsigned)safe.GetBannedAddressCount());

	// And past the ban horizon, which is the ban duration itself.
	safe.Cleanup(T0 + CSafeKad::BAN_MAX_REFERENCE_AGE + 1);
	ASSERT_EQUALS(0u, (unsigned)safe.GetBannedAddressCount());
}

// A refused claim must not change what we hold. The remaining refusals are an unverified claim
// against a verified record and a rotation between two verified identities; a verified claim over
// an unproved record is accepted, so promoting on a refusal cannot certify an unproven ID.
TEST(SafeKad, ARefusedRotationLeavesTheRecordAsItWas)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));

	// Verified over verified inside the interval: refused, and escalated one step.
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, T0 + 10));
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));

	// The record still holds Id(1): an unverified Id(1) passes.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 20));
	// And it is still verified. Past the interval only a verified record refuses an unverified
	// Id(2), so keep it referenced until then (through TrackNode, which runs no Cleanup()).
	const time_t later = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL + 10;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), false, later - 60));
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), false, later));

	// Two unverified claims: the second is refused and the record is not marked verified.
	CSafeKad other;
	ASSERT_TRUE(other.TrackNode(IP_B, PORT_A, Id(1), false, T0));
	ASSERT_FALSE(other.TrackNode(IP_B, PORT_A, Id(2), false, T0 + 10));
	ASSERT_TRUE(other.TrackNode(IP_B, PORT_A, Id(3), false, T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL * 2));
}

// An entry holding an unproven ID must not be kept alive by the traffic it is refusing, or an
// attacker who merely spoke first from an address owns it for as long as the honest node keeps
// trying. A verified entry is the opposite: it is the protection, so refused traffic renews it.
TEST(SafeKad, OnlyAVerifiedEntrySurvivesOnRefusedTrafficAlone)
{
	const time_t past = T0 + CSafeKad::NODE_MAX_REFERENCE_AGE + 1;

	CSafeKad unproven;
	ASSERT_TRUE(unproven.TrackNode(IP_A, PORT_A, Id(1), false, T0));
	ASSERT_FALSE(unproven.TrackNode(IP_A, PORT_A, Id(2), false, T0 + 10));
	unproven.Cleanup(past);
	ASSERT_EQUALS(0u, (unsigned)unproven.GetTrackedNodeCount());

	CSafeKad proven;
	ASSERT_TRUE(proven.TrackNode(IP_A, PORT_A, Id(1), true, T0));
	ASSERT_FALSE(proven.TrackNode(IP_A, PORT_A, Id(2), false, T0 + 10));
	proven.Cleanup(past);
	ASSERT_EQUALS(1u, (unsigned)proven.GetTrackedNodeCount());
}

// A ban has to outlive the quiet it causes. Reclaiming banned entries on a horizon shorter than
// MAX_BAN_TIME ended the ban early for precisely the attacker who backs off, since an address
// that stops sending stops being referenced.
TEST(SafeKad, ABanSurvivesAsLongAsItLasts)
{
	CSafeKad safe;
	safe.BanAddress(IP_A, T0);

	// Deliberately no IsBanned() before the sweep. It refreshes m_lastReferenced, which is
	// exactly what the horizon is measured against, so asking whether the address is banned
	// would itself postpone the reclaim and hide the regression this pins.
	//
	// An hour of silence used to be enough to reclaim it.
	safe.Cleanup(T0 + 3600 + 1);
	ASSERT_EQUALS(1u, (unsigned)safe.GetBannedAddressCount());
	ASSERT_TRUE(safe.IsBanned(IP_A, T0 + 3600 + 1));

	// It ends when the ban ends, not before.
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + CSafeKad::MAX_BAN_TIME + 1));
}

TEST(SafeKad, CleanupKeepsRecentlyReferencedEntries)
{
	CSafeKad safe;
	safe.TrackNode(IP_A, PORT_A, Id(1), true, T0);
	safe.Cleanup(T0 + CSafeKad::NODE_MAX_REFERENCE_AGE);
	ASSERT_EQUALS(1u, (unsigned)safe.GetTrackedNodeCount());
}

TEST(SafeKad, ClearEmptiesEveryTable)
{
	CSafeKad safe;
	safe.TrackNode(IP_A, PORT_A, Id(1), true, T0);
	safe.TrackProblematicNode(IP_B, PORT_B, T0);
	safe.BanAddress(0x0A000004, T0);

	safe.Clear();
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_EQUALS(0u, (unsigned)safe.GetProblematicNodeCount());
	ASSERT_EQUALS(0u, (unsigned)safe.GetBannedAddressCount());
}

// An unverified identity change against a verified tracked entry is refused outright rather than
// rate-limited -- and refused without escalating.
//
// The refusal is what protects the entry: the identity we verified is still the one we hold, and
// the claim gets nothing. Escalating on top of it would be the mistake, because nothing about an
// unverified claim ties it to the address it names: a spoofed source address can make it, so the
// ladder would climb on somebody else's say-so and ban the node that did nothing.
TEST(SafeKad, AnUnverifiedIdentityChangeAgainstAVerifiedEntryIsRefusedNotEscalated)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));

	// Refused, and nothing recorded against the address.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 10));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));

	// Retrying earns no more than the first attempt did. Free for the sender, and that is the
	// accepted cost: an unverified claim can waste our time, but it must not be able to spend
	// somebody else's reputation.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(3), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 20));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 20));

	// The entry survives intact, and the identity we verified still works.
	ASSERT_EQUALS(1u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 30));
}

// The same refusal for a pre-0x08 node, where it is the version rather than the verification state
// of the tracked entry that refuses the change. Such a node can never verify, so it can never be
// escalated either -- it keeps the refusal and loses nothing else.
TEST(SafeKad, AnUnverifiedPreVersion8IdentityChangeIsRefusedNotEscalated)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), false, T0));

	// Refused, both times, and never escalated. A pre-0x08 node cannot prove which port it
	// listens on, so nothing it says about its identity is verified -- and an unverified claim
	// is the one a third party can fabricate. Refusing costs the sender its rotation; banning
	// would let anyone spoofing this address get the honest node behind it banned.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), 0x07, false, false, T0 + 10));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));

	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(3), 0x07, false, false, T0 + 20));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 20));
}

// One rejected rotation is one step up the ladder, never two. Both refusal paths -- the outright
// one here and TrackNode's rate limit -- share a single escalation, so a single call must leave the
// address problematic and not banned. Double-counting would ban on first contact.
TEST(SafeKad, OneRejectedRotationEscalatesExactlyOneStep)
{
	CSafeKad safe;
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0));

	// Verified, so this goes through TrackNode's rate limit rather than the
	// outright refusal.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 10));
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));
	ASSERT_EQUALS(1u, (unsigned)safe.GetProblematicNodeCount());

	CSafeKad other;
	ASSERT_FALSE(other.IsBadNode(IP_B, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0));
	// Unverified, so this takes the outright refusal -- which refuses without
	// escalating, and so leaves no problematic entry at all.
	ASSERT_TRUE(other.IsBadNode(IP_B, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 10));
	ASSERT_FALSE(other.IsProblematic(IP_B, PORT_A, T0 + 10));
	ASSERT_FALSE(other.IsBanned(IP_B, T0 + 10));
	ASSERT_EQUALS(0u, (unsigned)other.GetProblematicNodeCount());
}

// The attack the verification requirement exists to stop, written out as a test because the code
// reads reasonable without it. A spoofed source address lets anyone make an unverified claim for
// somebody else's address, and m_lastIDChange is stamped when an entry is created, so every freshly
// learned node sits inside the sub-hour window. Two spoofed claims would have marked an honest node
// problematic and then banned it for four hours, without that node ever sending us anything.
TEST(SafeKad, SpoofedUnverifiedClaimsCannotBanAnHonestNode)
{
	CSafeKad safe;

	// An honest node, unverified, and stamped now.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, false, false, T0));

	// Somebody claims the same address twice with identities it made up, well inside the
	// rotation window.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 5));
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(3), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 10));

	// Neither claim counted for anything.
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));

	// And the honest node is still usable under the identity we hold.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 15));
}

// The same attack through a Kad response: the peer answering our request picks the (IP, port, ID)
// triples it lists. A mention records nothing, so it cannot climb the ladder at all.
TEST(SafeKad, FabricatedMentionsCannotBanAnHonestNode)
{
	CSafeKad safe;
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(1), T0));
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(2), T0 + 5));
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(3), T0 + 10));
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));
	// The node's own proof then starts its record cleanly.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 15));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + 15));
}

// The other half: a peer that has proved which port it listens on and then cycles identities faster
// than once an hour is escalated exactly as before. Requiring verification narrows who can be
// banned, not what a ban is for.
TEST(SafeKad, AVerifiedRotationStillEscalatesToABan)
{
	CSafeKad safe;
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0));

	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(2), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 10));
	ASSERT_TRUE(safe.IsProblematic(IP_A, PORT_A, T0 + 10));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));

	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(3), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 20));
	ASSERT_TRUE(safe.IsBanned(IP_A, T0 + 20));
}

// The reporting the integration layer logs and counts from. A ban that is merely refreshed must not
// read as a new one, or the figure counts calls rather than addresses -- the drift CBanRecord was
// extracted to stop on the client-side ban list.
TEST(SafeKad, BanAddressReportsOnlyTheFirstBanOfAnAddress)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.BanAddress(IP_A, T0));
	ASSERT_FALSE(safe.BanAddress(IP_A, T0 + 1));
	ASSERT_EQUALS(1u, (unsigned)safe.GetBannedAddressCount());

	// A different address is a new ban again.
	ASSERT_TRUE(safe.BanAddress(IP_B, T0 + 2));
	ASSERT_EQUALS(2u, (unsigned)safe.GetBannedAddressCount());
}

// A ban that has lapsed and is imposed again is a new ban: the address left the set in between, so
// counting it again is what keeps the figure equal to the size of the set.
TEST(SafeKad, ALapsedBanReimposedReportsAsNew)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.BanAddress(IP_A, T0));

	const time_t afterExpiry = T0 + CSafeKad::MAX_BAN_TIME + 1;
	ASSERT_FALSE(safe.IsBanned(IP_A, afterExpiry));
	ASSERT_TRUE(safe.BanAddress(IP_A, afterExpiry));
}

// TrackNode's out-param is how the ban reaches a caller that can log it.
// It must stay false on every path that does not ban, including the refusals.
TEST(SafeKad, TrackNodeReportsANewBanOnlyWhenItEscalatesToOne)
{
	CSafeKad safe;
	bool banned = true; // deliberately wrong, so a missed write shows

	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0, &banned));
	ASSERT_FALSE(banned);

	// First rapid rotation: refused, marked problematic, not yet banned.
	banned = true;
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), true, T0 + 10, &banned));
	ASSERT_FALSE(banned);

	// Second: the escalation lands, and this is the event worth reporting.
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(3), true, T0 + 20, &banned));
	ASSERT_TRUE(banned);

	// Already banned, so a further attempt reports nothing new.
	banned = true;
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(4), true, T0 + 30, &banned));
	ASSERT_FALSE(banned);
}

// An unverified claim is refused without escalating, so it must not report a ban either -- this is
// the path that would let fabricated mentions ban an honest node if the report were wired to the
// refusal instead of the ban.
TEST(SafeKad, TrackNodeReportsNoBanForARefusalThatDoesNotEscalate)
{
	CSafeKad safe;
	bool banned = true;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0, &banned));

	banned = true;
	ASSERT_FALSE(safe.TrackNode(IP_A, PORT_A, Id(2), false, T0 + 10, &banned));
	ASSERT_FALSE(banned);
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 10));
}

// A change refused only because it could not be verified, long past the interval, is not rapid
// rotation and must not escalate: a legacy client that legitimately reinstalled once a year is not
// a sybil, and banning it for four hours over a single refused change would be the protection
// misfiring.
TEST(SafeKad, ARefusedChangePastTheIntervalIsNotEscalated)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));

	// Keep the entry referenced while its last identity change ages, so the reference horizon
	// does not reclaim it before the interval elapses. The refresh goes through TrackNode on
	// purpose: IsBadNode() runs Cleanup() before it looks the entry up, so refreshing through
	// it would reclaim the entry first and turn the next call into a first sighting.
	const time_t later = T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL * 2;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, later - 1));

	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(9), KADEMLIA_VERSION_DEFAULT, false, false, later));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, later));
	ASSERT_FALSE(safe.IsBanned(IP_A, later));
	// The verified identity we hold is untouched and still usable.
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, later));
}

// A mention is a third party's word: a Kad response, a bootstrap list or nodes.dat. One answer may
// list 255 of them, so recording each would fill the table and evict proved entries.
TEST(SafeKad, AMentionIsNeverRecorded)
{
	CSafeKad safe;
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(1), T0));
	ASSERT_EQUALS(0u, (unsigned)safe.GetTrackedNodeCount());
}

TEST(SafeKad, OnlyAVerifiedRecordRefusesAMention)
{
	CSafeKad safe;
	// An unproved record may be a spoofer's, so a mention of another identity is not refused.
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), false, T0));
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(2), T0 + 5));
	// A verified one refuses it, and counts nothing against the address.
	ASSERT_TRUE(safe.TrackNode(IP_B, PORT_A, Id(1), true, T0));
	ASSERT_TRUE(safe.ContradictsProvedIdentity(IP_B, PORT_A, Id(2), T0 + 5));
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_B, PORT_A, Id(1), T0 + 6));
	ASSERT_FALSE(safe.IsProblematic(IP_B, PORT_A, T0 + 6));
	// A banned address refuses every mention.
	safe.BanAddress(IP_A, T0 + 7);
	ASSERT_TRUE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(1), T0 + 8));
}

// We re-hello a long-known contact every 90 to 120 min, longer than a record's reference horizon.
// Mentions keep a verified record alive in between; otherwise it lapses, and a spoofed unverified
// claim then plants the identity the node's real one is refused against.
TEST(SafeKad, AMentionKeepsOnlyAVerifiedRecordAlive)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), true, T0));
	ASSERT_TRUE(safe.TrackNode(IP_B, PORT_A, Id(1), false, T0));
	const time_t mentioned = T0 + CSafeKad::NODE_MAX_REFERENCE_AGE - 60;
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(1), mentioned));
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_B, PORT_A, Id(1), mentioned));
	safe.Cleanup(T0 + CSafeKad::NODE_MAX_REFERENCE_AGE + 60);
	ASSERT_EQUALS(1u, (unsigned)safe.GetTrackedNodeCount());
	// The verified record survived, so a spoofed claim of another identity is still refused.
	ASSERT_TRUE(safe.IsBadNode(IP_A,
		PORT_A,
		Id(9),
		KADEMLIA_VERSION_DEFAULT,
		false,
		false,
		T0 + CSafeKad::NODE_MAX_REFERENCE_AGE + 90));
}

// A mention never makes a record verified, even when the caller thought its contact was: that flag
// is assumed while bootstrapping and read back from nodes.dat.
TEST(SafeKad, AMentionNeverUpgradesARecord)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(1), false, T0));
	ASSERT_FALSE(safe.ContradictsProvedIdentity(IP_A, PORT_A, Id(1), T0 + 5));
	// Still unproved: past the interval an unverified rotation is accepted, which a verified
	// record would refuse.
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(2), false, T0 + CSafeKad::MIN_ID_CHANGE_INTERVAL + 10));
}

// A record nobody proved may hold an identity a third party made up for the address. The node's
// own proof replaces it at once, and two such proofs inside the interval are not two rotations.
TEST(SafeKad, AProofReplacesAnIdentityNobodyProved)
{
	CSafeKad safe;
	ASSERT_TRUE(safe.TrackNode(IP_A, PORT_A, Id(66), false, T0));
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 60));
	ASSERT_FALSE(safe.IsBadNode(IP_A, PORT_A, Id(1), KADEMLIA_VERSION_DEFAULT, true, false, T0 + 180));
	ASSERT_FALSE(safe.IsProblematic(IP_A, PORT_A, T0 + 180));
	ASSERT_FALSE(safe.IsBanned(IP_A, T0 + 180));
	// Now proved, it is protected like any verified identity.
	ASSERT_TRUE(safe.IsBadNode(IP_A, PORT_A, Id(66), KADEMLIA_VERSION_DEFAULT, false, false, T0 + 200));
}
