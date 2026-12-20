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

#include <muleunit/test.h>

#include "NatKeyFrame.h"
#include "NetworkAddress.h"

#include <string>
#include <vector>

using namespace muleunit;
using namespace NatKeyFrame;

DECLARE_SIMPLE(NatKeyFrame)

namespace
{
CNetworkAddress V4(std::uint32_t ip)
{
	return CNetworkAddress::FromIPv4NetworkOrder(ip);
}

CNetworkAddress Global6()
{
	// 2001:4860::1
	const std::uint8_t bytes[16] = { 0x20, 0x01, 0x48, 0x60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	return CNetworkAddress::FromIPv6Bytes(bytes);
}

CNetworkAddress Mapped(std::uint32_t ip)
{
	std::uint8_t bytes[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0, 0, 0 };
	for (int i = 0; i < 4; ++i) {
		bytes[12 + i] = V4(ip).GetOctets()[static_cast<std::size_t>(i)];
	}
	return CNetworkAddress::FromIPv6Bytes(bytes);
}

Hash MakeHash(std::uint8_t seed)
{
	Hash hash{};
	for (std::size_t i = 0; i < hash.size(); ++i) {
		hash[i] = static_cast<std::uint8_t>(seed + i);
	}
	return hash;
}
} // namespace

TEST(NatKeyFrame, BuildsTheSixteenHashBytesAndNothingElse)
{
	const Hash hash = MakeHash(1);
	const auto payload = BuildPayload(hash);
	ASSERT_EQUALS(16, static_cast<int>(payload.size()));
	ASSERT_TRUE(std::equal(payload.begin(), payload.end(), hash.begin()));
}

TEST(NatKeyFrame, ParsesAnExactFrame)
{
	const Hash hash = MakeHash(7);
	const auto parsed = ParsePayload(hash.data(), hash.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(*parsed == hash);
}

TEST(NatKeyFrame, ShorterThanAHashIsRejected)
{
	const Hash hash = MakeHash(7);
	ASSERT_FALSE(ParsePayload(hash.data(), hash.size() - 1).has_value());
	ASSERT_FALSE(ParsePayload(hash.data(), 0).has_value());
	ASSERT_FALSE(ParsePayload(nullptr, 16).has_value());
}

TEST(NatKeyFrame, TrailingBytesAreIgnoredLikeEMuleAI)
{
	std::array<std::uint8_t, 20> padded{};
	const Hash hash = MakeHash(3);
	std::copy(hash.begin(), hash.end(), padded.begin());
	const auto parsed = ParsePayload(padded.data(), padded.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(*parsed == hash);
}

TEST(NatKeyFrame, AnAllZeroHashIsNotAKey)
{
	const Hash zero{};
	ASSERT_FALSE(ParsePayload(zero.data(), zero.size()).has_value());
}

TEST(NatKeyFrame, LearnedHashIsReturnedForItsEndpointOnly)
{
	CPeerKeyCache cache(8, 1000);
	cache.Learn(0x01020304, 4672, MakeHash(1), 0);
	ASSERT_TRUE(cache.Lookup(0x01020304, 4672, 1).has_value());
	ASSERT_FALSE(cache.Lookup(0x01020304, 4673, 1).has_value());
	ASSERT_FALSE(cache.Lookup(0x01020305, 4672, 1).has_value());
}

TEST(NatKeyFrame, LearnedHashExpiresWhenIdle)
{
	CPeerKeyCache cache(8, 1000);
	cache.Learn(1, 1, MakeHash(1), 0);
	ASSERT_TRUE(cache.Lookup(1, 1, 999).has_value());
	ASSERT_FALSE(cache.Lookup(1, 1, 2000).has_value());
}

TEST(NatKeyFrame, UseKeepsAnActiveEndpointAlive)
{
	CPeerKeyCache cache(8, 1000);
	cache.Learn(1, 1, MakeHash(1), 0);
	ASSERT_TRUE(cache.Lookup(1, 1, 900).has_value());
	ASSERT_TRUE(cache.Lookup(1, 1, 1800).has_value());
}

TEST(NatKeyFrame, ANewKeyReplacesTheOldOneForTheSameEndpoint)
{
	CPeerKeyCache cache(8, 1000);
	cache.Learn(1, 1, MakeHash(1), 0);
	cache.Learn(1, 1, MakeHash(9), 10);
	const auto found = cache.Lookup(1, 1, 20);
	ASSERT_TRUE(found.has_value());
	ASSERT_TRUE(*found == MakeHash(9));
}

TEST(NatKeyFrame, TheCacheNeverGrowsPastItsCapacity)
{
	CPeerKeyCache cache(3, 100000);
	for (std::uint32_t ip = 1; ip <= 10; ++ip) {
		cache.Learn(ip, 1, MakeHash(static_cast<std::uint8_t>(ip)), ip);
	}
	ASSERT_TRUE(cache.Size() <= 3);
	ASSERT_TRUE(cache.Lookup(10, 1, 11).has_value());
}

TEST(NatKeyFrame, AZeroCapacityCacheLearnsNothing)
{
	CPeerKeyCache cache(0, 1000);
	cache.Learn(1, 1, MakeHash(1), 0);
	ASSERT_EQUALS(0, static_cast<int>(cache.Size()));
	ASSERT_FALSE(cache.Lookup(1, 1, 0).has_value());
}

TEST(NatKeyFrame, AFollowedPeerKeepsItsHashAndItsAuthorityOnTheNewPort)
{
	CPeerKeyCache cache(8, kPeerKeyIdleMs);
	cache.LearnVouched(0x01020304, 4662, MakeHash(1), 0);
	ASSERT_TRUE(cache.Follow(0x01020304, 4662, 5000, 100));
	const auto followed = cache.Lookup(0x01020304, 5000, 100);
	ASSERT_TRUE(followed.has_value() && *followed == MakeHash(1));
	// Still server-vouched there: a key frame cannot replace it.
	ASSERT_FALSE(cache.LearnAnnounced(0x01020304, 5000, MakeHash(2), 200));
	// Nothing to follow from an unknown or an expired endpoint.
	ASSERT_FALSE(cache.Follow(0x01020304, 4663, 6000, 200));
	ASSERT_FALSE(cache.Follow(0x01020304, 4662, 6000, 100 + kPeerKeyIdleMs));
	ASSERT_FALSE(cache.Lookup(0x01020304, 6000, 100 + kPeerKeyIdleMs).has_value());
}

TEST(NatKeyFrame, ANamedIPMayDialFromAnyPortForTheWholeWindow)
{
	CNatTDialPeers peers(8, kNatTDialWindowMs);
	peers.Note(0x01020304, 1000);
	ASSERT_TRUE(peers.Admits(0x01020304, 1000));
	ASSERT_TRUE(peers.Admits(0x01020304, 1000 + kNatTDialWindowMs - 1));
	ASSERT_FALSE(peers.Admits(0x01020304, 1000 + kNatTDialWindowMs));
	ASSERT_FALSE(peers.Admits(0x01020305, 1000));
}

TEST(NatKeyFrame, ANewRendezvousRestartsTheDialWindow)
{
	CNatTDialPeers peers(8, kNatTDialWindowMs);
	peers.Note(0x01020304, 0);
	peers.Note(0x01020304, kNatTDialWindowMs - 1);
	ASSERT_TRUE(peers.Admits(0x01020304, kNatTDialWindowMs + 1000));
}

TEST(NatKeyFrame, TheDialRecordNeverGrowsPastItsCapacity)
{
	CNatTDialPeers peers(4, kNatTDialWindowMs);
	for (std::uint32_t ip = 1; ip <= 100; ++ip) {
		peers.Note(ip, ip);
	}
	ASSERT_EQUALS(static_cast<std::size_t>(4), peers.Size());
	ASSERT_TRUE(peers.Admits(100, 100));
	ASSERT_FALSE(peers.Admits(1, 100));
	peers.Note(0, 200);
	ASSERT_FALSE(peers.Admits(0, 200));
}

TEST(NatKeyFrame, TheDialRecordEvictsTheOldestIPEvenWhenItIsNotTheLowest)
{
	CNatTDialPeers peers(2, kNatTDialWindowMs);
	peers.Note(5, 0);
	peers.Note(1, 10);
	peers.Note(9, 20);
	ASSERT_EQUALS(static_cast<std::size_t>(2), peers.Size());
	ASSERT_FALSE(peers.Admits(5, 20));
	ASSERT_TRUE(peers.Admits(1, 20));
	ASSERT_TRUE(peers.Admits(9, 20));
}

TEST(NatKeyFrame, AZeroCapacityDialRecordAdmitsNobody)
{
	CNatTDialPeers peers(0, kNatTDialWindowMs);
	peers.Note(0x01020304, 0);
	ASSERT_EQUALS(0, static_cast<int>(peers.Size()));
	ASSERT_FALSE(peers.Admits(0x01020304, 0));
}

TEST(NatKeyFrame, TheDialRecordKeysAMappedIPv6LikeItsIPv4)
{
	CNatTDialPeers peers(8, kNatTDialWindowMs);
	peers.Note(PeerAddressing::PeerIp(Mapped(0x01020304)), 0);
	ASSERT_TRUE(peers.Admits(0x01020304, 0));
	peers.Note(0x01020304, 1);
	ASSERT_EQUALS(1, static_cast<int>(peers.Size()));
}

TEST(NatKeyFrame, TheDialRecordKeysANativeIPv6ApartFromEveryIPv4)
{
	CNatTDialPeers peers(8, kNatTDialWindowMs);
	peers.Note(PeerAddressing::PeerIp(Global6()), 0);
	ASSERT_TRUE(peers.Admits(PeerAddressing::PeerIp(Global6()), 0));
	ASSERT_FALSE(peers.Admits(0, 0));
	ASSERT_FALSE(peers.Admits(0x01020304, 0));
	peers.Note(0x01020304, 0);
	ASSERT_EQUALS(2, static_cast<int>(peers.Size()));
}

TEST(NatKeyFrame, TheDialRecordRejectsTheUnspecifiedIPv6Address)
{
	CNatTDialPeers peers(8, kNatTDialWindowMs);
	peers.Note(PeerAddressing::PeerIp(CNetworkAddress::AnyIPv6()), 0);
	ASSERT_EQUALS(0, static_cast<int>(peers.Size()));
	ASSERT_FALSE(peers.Admits(PeerAddressing::PeerIp(CNetworkAddress::AnyIPv6()), 0));
}

TEST(NatKeyFrame, AHeldKeyIsKeyedByAMappedIPv6LikeItsIPv4)
{
	CHeldKeys held(4, kHeldKeyTtlMs);
	held.Hold(PeerAddressing::PeerIp(Mapped(0x01020304)), 1, MakeHash(5), 0);
	ASSERT_TRUE(held.Take(0x01020304, 1, 10) == MakeHash(5));
	ASSERT_EQUALS(0, static_cast<int>(held.Size()));
}

TEST(NatKeyFrame, AHeldKeyOfANativeIPv6IsApartFromEveryIPv4)
{
	CHeldKeys held(4, kHeldKeyTtlMs);
	held.Hold(PeerAddressing::PeerIp(Global6()), 1, MakeHash(5), 0);
	ASSERT_FALSE(held.Take(0, 1, 10).has_value());
	ASSERT_FALSE(held.Take(0x01020304, 1, 10).has_value());
	ASSERT_TRUE(held.Take(PeerAddressing::PeerIp(Global6()), 1, 10) == MakeHash(5));
}

TEST(NatKeyFrame, SendGateAllowsOnePerEndpointPerWindow)
{
	CSendGate gate(8, 10000);
	ASSERT_TRUE(gate.TryAcquire(1, 1, 0));
	ASSERT_FALSE(gate.TryAcquire(1, 1, 9999));
	ASSERT_TRUE(gate.TryAcquire(1, 1, 10000));
}

TEST(NatKeyFrame, SendGateTreatsEndpointsIndependently)
{
	CSendGate gate(8, 10000);
	ASSERT_TRUE(gate.TryAcquire(1, 1, 0));
	ASSERT_TRUE(gate.TryAcquire(1, 2, 0));
	ASSERT_TRUE(gate.TryAcquire(2, 1, 0));
}

TEST(NatKeyFrame, SendGateStaysBoundedUnderManyEndpoints)
{
	CSendGate gate(4, 10000);
	for (std::uint32_t ip = 1; ip <= 100; ++ip) {
		gate.TryAcquire(ip, 1, ip);
	}
	ASSERT_TRUE(gate.Size() <= 4);
}

TEST(NatKeyFrame, AZeroCapacitySendGateSendsNothing)
{
	CSendGate gate(0, 10000);
	ASSERT_FALSE(gate.TryAcquire(1, 1, 0));
	ASSERT_EQUALS(0, static_cast<int>(gate.Size()));
}

TEST(NatKeyFrame, ALongHeaderHasTheHighBitSet)
{
	const std::uint8_t longHeader[] = { 0xC3, 0x00 };
	const std::uint8_t shortHeader[] = { 0x43, 0x00 };
	ASSERT_TRUE(IsQuicLongHeader(longHeader, sizeof(longHeader)));
	ASSERT_FALSE(IsQuicLongHeader(shortHeader, sizeof(shortHeader)));
	ASSERT_FALSE(IsQuicLongHeader(longHeader, 0));
	ASSERT_FALSE(IsQuicLongHeader(nullptr, 1));
}

TEST(NatKeyFrame, ALongHeaderToAKnownPeerCarriesOurKeyFrameAndIsObfuscated)
{
	CPeerKeyCache cache(8, 120000);
	CSendGate gate(8, 10000);
	cache.Learn(1, 1, MakeHash(5), 0);
	const SendPlan plan = PlanDatagram(cache, gate, 1, 1, true, 10);
	ASSERT_TRUE(plan.sendKeyFrame);
	ASSERT_TRUE(plan.key.has_value());
	ASSERT_TRUE(*plan.key == MakeHash(5));
}

TEST(NatKeyFrame, OurKeyFrameIsNeverSentWhereItCouldNotBeObfuscated)
{
	CPeerKeyCache cache(8, 120000);
	CSendGate gate(8, 10000);
	const SendPlan plan = PlanDatagram(cache, gate, 1, 1, true, 0);
	ASSERT_FALSE(plan.sendKeyFrame);
	ASSERT_FALSE(plan.key.has_value());
}

TEST(NatKeyFrame, AShortHeaderNeverCarriesAKeyFrameButStaysObfuscated)
{
	CPeerKeyCache cache(8, 120000);
	CSendGate gate(8, 10000);
	cache.Learn(1, 1, MakeHash(5), 0);
	const SendPlan plan = PlanDatagram(cache, gate, 1, 1, false, 10);
	ASSERT_FALSE(plan.sendKeyFrame);
	ASSERT_TRUE(plan.key.has_value());
}

TEST(NatKeyFrame, TheKeyFrameGoesOnceAWindowWhileEveryDatagramStaysObfuscated)
{
	CPeerKeyCache cache(8, 120000);
	CSendGate gate(8, 10000);
	cache.Learn(1, 1, MakeHash(5), 0);
	ASSERT_TRUE(PlanDatagram(cache, gate, 1, 1, true, 10).sendKeyFrame);
	const SendPlan second = PlanDatagram(cache, gate, 1, 1, true, 20);
	ASSERT_FALSE(second.sendKeyFrame);
	ASSERT_TRUE(second.key.has_value());
	ASSERT_TRUE(PlanDatagram(cache, gate, 1, 1, true, 10010).sendKeyFrame);
}

TEST(NatKeyFrame, AnAnnouncedKeyIsStoredForAnUnknownEndpoint)
{
	CPeerKeyCache cache(8, 120000);
	ASSERT_TRUE(cache.LearnAnnounced(1, 1, MakeHash(5), 0));
	ASSERT_TRUE(*cache.Lookup(1, 1, 1) == MakeHash(5));
}

TEST(NatKeyFrame, AnAnnouncedKeyReplacesAnEarlierAnnouncedOne)
{
	CPeerKeyCache cache(8, 120000);
	cache.LearnAnnounced(1, 1, MakeHash(5), 0);
	ASSERT_TRUE(cache.LearnAnnounced(1, 1, MakeHash(9), 1));
	ASSERT_TRUE(*cache.Lookup(1, 1, 2) == MakeHash(9));
}

TEST(NatKeyFrame, AnAnnouncedKeyNeverReplacesTheIdentityWeDialled)
{
	CPeerKeyCache cache(8, 120000);
	cache.Learn(1, 1, MakeHash(5), 0);
	ASSERT_FALSE(cache.LearnAnnounced(1, 1, MakeHash(9), 1));
	ASSERT_TRUE(*cache.Lookup(1, 1, 2) == MakeHash(5));
}

TEST(NatKeyFrame, ADialledIdentityThatExpiredNoLongerProtectsTheEndpoint)
{
	CPeerKeyCache cache(8, 1000);
	cache.Learn(1, 1, MakeHash(5), 0);
	ASSERT_TRUE(cache.LearnAnnounced(1, 1, MakeHash(9), 5000));
	ASSERT_TRUE(*cache.Lookup(1, 1, 5001) == MakeHash(9));
}

TEST(NatKeyFrame, AZeroCapacityCacheStoresNoAnnouncedKey)
{
	CPeerKeyCache cache(0, 1000);
	ASSERT_FALSE(cache.LearnAnnounced(1, 1, MakeHash(5), 0));
}

TEST(NatKeyFrame, AnExpectedPeerIsRemembered)
{
	CExpectedPeers expected(8, 1000);
	ASSERT_FALSE(expected.IsExpected(1, 1, 0));
	expected.Expect(1, 1, 0);
	ASSERT_TRUE(expected.IsExpected(1, 1, 999));
	ASSERT_FALSE(expected.IsExpected(1, 2, 999));
}

TEST(NatKeyFrame, AMovedPortMatchesOnlyWhenItsIpHasOneExpectation)
{
	CExpectedPeers expected(8, 1000);
	expected.Expect(1, 1, 0, MakeHash(5));
	// Exact matching stays exact.
	ASSERT_FALSE(expected.IsExpected(1, 2, 1));
	ASSERT_TRUE(expected.IsExpectedAllowingMovedPort(1, 2, 1));
	ASSERT_TRUE(*expected.VouchedHashAllowingMovedPort(1, 2, 1) == MakeHash(5));
	ASSERT_FALSE(expected.IsExpectedAllowingMovedPort(2, 1, 1));
	expected.Expect(1, 3, 2);
	ASSERT_FALSE(expected.IsExpectedAllowingMovedPort(1, 2, 3));
	ASSERT_TRUE(expected.IsExpectedAllowingMovedPort(1, 3, 3));
	ASSERT_FALSE(expected.IsExpectedAllowingMovedPort(1, 3, 1002));
}

// What an accepted QUIC connection binds to: the hash a rendezvous vouched for, or a conflict.
TEST(NatKeyFrame, AVouchIsTheRendezvousHashOrAConflict)
{
	CExpectedPeers expected(8, 1000);
	ASSERT_FALSE(expected.VouchAllowingMovedPort(1, 1, 0).hash.has_value());
	expected.Expect(1, 1, 0, MakeHash(5));
	const auto moved = expected.VouchAllowingMovedPort(1, 2, 1);
	ASSERT_TRUE(moved.hash.has_value() && *moved.hash == MakeHash(5));
	ASSERT_FALSE(moved.conflicted);
	expected.Expect(1, 1, 2, MakeHash(6));
	const auto conflict = expected.VouchAllowingMovedPort(1, 1, 3);
	ASSERT_TRUE(conflict.conflicted);
	ASSERT_FALSE(conflict.hash.has_value());
	ASSERT_FALSE(expected.VouchAllowingMovedPort(1, 1, 1003).conflicted);
}

TEST(NatKeyFrame, AnExpectationLapses)
{
	CExpectedPeers expected(8, 1000);
	expected.Expect(1, 1, 0);
	ASSERT_FALSE(expected.IsExpected(1, 1, 1000));
}

TEST(NatKeyFrame, AZeroCapacityExpectationIsNoConflict)
{
	CExpectedPeers expected(0, 1000);
	ASSERT_TRUE(expected.Expect(1, 1, 0, MakeHash(5)) == CExpectedPeers::Result::Accepted);
	ASSERT_FALSE(expected.IsExpected(1, 1, 0));
}

TEST(NatKeyFrame, ExpectationsStayBounded)
{
	CExpectedPeers expected(3, 100000);
	for (std::uint32_t ip = 1; ip <= 20; ++ip) {
		expected.Expect(ip, 1, ip);
	}
	ASSERT_TRUE(expected.Size() <= 3);
	ASSERT_TRUE(expected.IsExpected(20, 1, 21));
}

namespace
{
//! A service wired to fakes that record what it would have sent.
struct Rig
{
	bool obfuscation = true;
	//! Nonzero: obfuscation is on only toward this IPv4, as for a verified stream while we know no IP.
	std::uint32_t obfuscatedOnlyFor = 0;
	//! Native IPv6 peers are keyed only for this address, as when our advertised IPv6 keys them.
	CNetworkAddress obfuscatedOnlyForIPv6 = Global6();
	bool acceptKeyFrame = true;
	bool acceptDatagram = true;
	std::vector<CNetworkAddress> datagramPeers;
	std::vector<std::string> events;
	std::vector<std::optional<Hash>> datagramKeys;
	CKeyFrameService service;

	Rig()
	: service(MakeCallbacks())
	{
	}

	Callbacks MakeCallbacks()
	{
		Callbacks callbacks;
		callbacks.obfuscationOn = [this](const CNetworkAddress &peer) {
			if (peer.IsIPv6()) {
				return obfuscation && obfuscatedOnlyForIPv6 == peer;
			}
			return obfuscation && (obfuscatedOnlyFor == 0 ||
						      peer.ToIPv4NetworkOrderOrZero() == obfuscatedOnlyFor);
		};
		callbacks.sendKeyFrame = [this](const CNetworkAddress &, std::uint16_t, const Hash &) {
			events.push_back("keyframe");
			return acceptKeyFrame;
		};
		callbacks.sendDatagram = [this](const std::uint8_t *,
						 std::size_t,
						 const CNetworkAddress &peer,
						 std::uint16_t,
						 const Hash *key) {
			datagramPeers.push_back(peer);
			events.push_back("datagram");
			datagramKeys.push_back(key != nullptr ? std::optional<Hash>(*key) : std::nullopt);
			return acceptDatagram;
		};
		return callbacks;
	}
};

const std::uint8_t kLongHeader[] = { 0xC3, 0, 0, 0 };
const std::uint8_t kShortHeader[] = { 0x43, 0, 0, 0 };
} // namespace

TEST(NatKeyFrame, AKeyFrameFromAnUnexpectedEndpointIsIgnored)
{
	Rig rig;
	const Hash hash = MakeHash(5);
	ASSERT_TRUE(rig.service.OnKeyFrame(hash.data(), hash.size(), 1, 1, 0) == KeyFrameResult::Unexpected);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, 1);
	ASSERT_FALSE(rig.datagramKeys.back().has_value());
}

TEST(NatKeyFrame, FailedLongHeaderEnqueueReleasesKeyFrameGate)
{
	Rig rig;
	const Hash hash = MakeHash(5);
	rig.service.NoteDialled(1, 1, hash, 0);
	rig.acceptDatagram = false;
	ASSERT_FALSE(rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 1));
	ASSERT_EQUALS(2, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[0] == "keyframe");
	ASSERT_TRUE(rig.events[1] == "datagram");

	rig.acceptDatagram = true;
	ASSERT_TRUE(rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 2));
	ASSERT_EQUALS(4, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[2] == "keyframe");
	ASSERT_TRUE(rig.events[3] == "datagram");
}

TEST(NatKeyFrame, RejectedKeyFrameRefusesDatagramAndRetriesOnNextSend)
{
	Rig rig;
	const Hash hash = MakeHash(5);
	rig.service.NoteDialled(1, 1, hash, 0);
	rig.acceptKeyFrame = false;
	ASSERT_FALSE(rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 1));
	ASSERT_EQUALS(1, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[0] == "keyframe");

	rig.acceptKeyFrame = true;
	ASSERT_TRUE(rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 2));
	ASSERT_EQUALS(3, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[1] == "keyframe");
	ASSERT_TRUE(rig.events[2] == "datagram");
}

TEST(NatKeyFrame, AKeyFrameFromAnExpectedEndpointObfuscatesOurReplies)
{
	Rig rig;
	rig.service.ExpectPeer(1, 1, 0);
	const Hash hash = MakeHash(5);
	ASSERT_TRUE(rig.service.OnKeyFrame(hash.data(), hash.size(), 1, 1, 1) == KeyFrameResult::Learned);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, 2);
	ASSERT_TRUE(*rig.datagramKeys.back() == hash);
}

TEST(NatKeyFrame, AnInboundVouchIsNeverAKeyFramesHash)
{
	Rig rig;
	rig.service.ExpectPeer(1, 1, 0);
	const Hash announced = MakeHash(7);
	ASSERT_TRUE(rig.service.OnKeyFrame(announced.data(), announced.size(), 1, 1, 1) ==
		    KeyFrameResult::Learned);
	ASSERT_FALSE(rig.service.InboundVouch(1, 1, 2).hash.has_value());
	rig.service.ExpectPeer(1, 1, 3, MakeHash(5));
	const auto vouch = rig.service.InboundVouch(1, 1, 4);
	ASSERT_TRUE(vouch.hash.has_value() && *vouch.hash == MakeHash(5));
}

TEST(NatKeyFrame, VouchedRendezvousHashSurvivesConflictingDialledAndAnnouncedHashes)
{
	Rig rig;
	const Hash vouched = MakeHash(5);
	const Hash conflicting = MakeHash(9);
	rig.service.ExpectPeer(1, 1, 0, vouched);
	rig.service.NoteDialled(1, 1, conflicting, 1);
	ASSERT_TRUE(rig.service.OnKeyFrame(conflicting.data(), conflicting.size(), 1, 1, 2) ==
		    KeyFrameResult::Held);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, 2);
	ASSERT_TRUE(*rig.datagramKeys.back() == vouched);
}

TEST(NatKeyFrame, ConflictingLiveVouchersFailClosedUntilTheExpectationExpires)
{
	Rig rig;
	const Hash first = MakeHash(5);
	const Hash conflicting = MakeHash(9);
	ASSERT_FALSE(rig.service.ExpectPeer(1, 1, 0, first));
	ASSERT_TRUE(rig.service.ExpectPeer(1, 1, 1, conflicting));
	ASSERT_TRUE(rig.service.ExpectPeer(1, 1, 2)); // A weaker duplicate cannot clear the collision.
	rig.service.NoteDialled(1, 1, conflicting, 3);
	ASSERT_TRUE(rig.service.OnKeyFrame(conflicting.data(), conflicting.size(), 1, 1, 4) ==
		    KeyFrameResult::Held);
	ASSERT_FALSE(rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 5));
	ASSERT_EQUALS(0, static_cast<int>(rig.events.size()));
	ASSERT_EQUALS(0, static_cast<int>(rig.datagramKeys.size()));

	// A new expectation after the 30 s session window establishes a fresh authoritative hash.
	const std::uint64_t newSession = kExpectedPeerTtlMs + 3;
	ASSERT_FALSE(rig.service.ExpectPeer(1, 1, newSession, conflicting));
	ASSERT_TRUE(rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, newSession + 1));
	ASSERT_EQUALS(2, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[0] == "keyframe");
	ASSERT_TRUE(rig.events[1] == "datagram");
	ASSERT_TRUE(*rig.datagramKeys.back() == conflicting);
}

TEST(NatKeyFrame, RepeatedMatchingVouchedHashDoesNotCreateACollision)
{
	Rig rig;
	const Hash vouched = MakeHash(5);
	rig.service.ExpectPeer(1, 1, 0, vouched);
	rig.service.ExpectPeer(1, 1, 1, vouched);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, 2);
	ASSERT_TRUE(*rig.datagramKeys.back() == vouched);
}

TEST(NatKeyFrame, VouchedHashLifetimeTracksActiveUseAndExpiresAfterIdleWindow)
{
	Rig rig;
	const Hash vouched = MakeHash(5);
	const Hash redialled = MakeHash(9);
	rig.service.ExpectPeer(1, 1, 0, vouched);
	// The endpoint expectation expires at 30 s, but active-use key state has a 120 s idle TTL.
	const std::uint64_t firstUse = kExpectedPeerTtlMs;
	const std::uint64_t secondUse = firstUse + kPeerKeyIdleMs - 1;
	const std::uint64_t afterIdleExpiry = secondUse + kPeerKeyIdleMs;
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, firstUse);
	ASSERT_TRUE(*rig.datagramKeys.back() == vouched);
	rig.service.NoteDialled(1, 1, redialled, kPeerKeyIdleMs);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, secondUse);
	ASSERT_TRUE(*rig.datagramKeys.back() == vouched);
	// No use for 120 s expires the vouched entry; a new dial may now establish the key.
	rig.service.NoteDialled(1, 1, redialled, afterIdleExpiry);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, afterIdleExpiry + 1);
	ASSERT_TRUE(*rig.datagramKeys.back() == redialled);
}

TEST(NatKeyFrame, AMalformedKeyFrameLearnsNothing)
{
	Rig rig;
	rig.service.ExpectPeer(1, 1, 0);
	const std::uint8_t shortPayload[8] = {};
	ASSERT_TRUE(rig.service.OnKeyFrame(shortPayload, sizeof(shortPayload), 1, 1, 1) ==
		    KeyFrameResult::Malformed);
}

TEST(NatKeyFrame, TheIdentityWeDialledSurvivesAKeyFrameFromTheSameEndpoint)
{
	Rig rig;
	rig.service.ExpectPeer(1, 1, 0);
	rig.service.NoteDialled(1, 1, MakeHash(5), 0);
	const Hash other = MakeHash(9);
	ASSERT_TRUE(rig.service.OnKeyFrame(other.data(), other.size(), 1, 1, 1) == KeyFrameResult::Held);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, 2);
	ASSERT_TRUE(*rig.datagramKeys.back() == MakeHash(5));
}

TEST(NatKeyFrame, OurKeyFrameGoesBeforeALongHeaderAndOnlyOncePerWindow)
{
	Rig rig;
	rig.service.NoteDialled(1, 1, MakeHash(5), 0);
	rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 10);
	rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 20);
	ASSERT_EQUALS(3, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[0] == "keyframe");
	ASSERT_TRUE(rig.events[1] == "datagram");
	ASSERT_TRUE(rig.events[2] == "datagram");
}

TEST(NatKeyFrame, NothingIsObfuscatedAndNoKeyFrameSentWhenTheUserTurnedObfuscationOff)
{
	Rig rig;
	rig.obfuscation = false;
	rig.service.NoteDialled(1, 1, MakeHash(5), 0);
	rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 10);
	ASSERT_EQUALS(1, static_cast<int>(rig.events.size()));
	ASSERT_TRUE(rig.events[0] == "datagram");
	ASSERT_FALSE(rig.datagramKeys.back().has_value());
}

TEST(NatKeyFrame, ObfuscationIsDecidedPerPeerSoAVerifiedStreamKeepsItsKey)
{
	Rig rig;
	rig.obfuscatedOnlyFor = 1;
	rig.service.NoteDialled(1, 1, MakeHash(5), 0);
	rig.service.NoteDialled(2, 1, MakeHash(6), 0);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 1, 10);
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 2, 1, 10);
	ASSERT_EQUALS(2, static_cast<int>(rig.datagramKeys.size()));
	ASSERT_TRUE(rig.datagramKeys[0] == std::optional<Hash>(MakeHash(5)));
	ASSERT_FALSE(rig.datagramKeys[1].has_value());
}

TEST(NatKeyFrame, AnEndpointHasAPeerKeyWhileItsKeyLives)
{
	Rig rig;
	ASSERT_FALSE(rig.service.HasPeerKey(1, 1, 0));
	rig.service.NoteDialled(1, 1, MakeHash(5), 0);
	ASSERT_TRUE(rig.service.HasPeerKey(1, 1, 10));
	ASSERT_FALSE(rig.service.HasPeerKey(1, 2, 10));
	ASSERT_FALSE(rig.service.HasPeerKey(1, 1, 10 + kPeerKeyIdleMs));
}

TEST(NatKeyFrame, ADatagramToAnUnknownPeerGoesPlainWithoutOurKeyFrame)
{
	Rig rig;
	rig.service.SendDatagram(kLongHeader, sizeof(kLongHeader), 1, 1, 10);
	ASSERT_EQUALS(1, static_cast<int>(rig.events.size()));
	ASSERT_FALSE(rig.datagramKeys.back().has_value());
}

TEST(NatKeyFrame, AVouchedHashIsReadBackForItsEndpointWhileLive)
{
	CExpectedPeers expected(4, 100);
	expected.Expect(1, 1, 0, MakeHash(3));
	ASSERT_TRUE(expected.VouchedHash(1, 1, 50) == MakeHash(3));
	ASSERT_FALSE(expected.VouchedHash(1, 2, 50).has_value());
	ASSERT_FALSE(expected.VouchedHash(1, 1, 100).has_value());
}

TEST(NatKeyFrame, ConflictingVouchersLeaveNoVouchedHash)
{
	CExpectedPeers expected(4, 100);
	expected.Expect(1, 1, 0, MakeHash(3));
	expected.Expect(1, 1, 10, MakeHash(4));
	ASSERT_FALSE(expected.VouchedHash(1, 1, 20).has_value());
}

TEST(NatKeyFrame, AHeldKeyIsTakenOnceForItsEndpoint)
{
	CHeldKeys held(4, kHeldKeyTtlMs);
	held.Hold(1, 1, MakeHash(5), 0);
	ASSERT_FALSE(held.Take(1, 2, 10).has_value());
	ASSERT_TRUE(held.Take(1, 1, 10) == MakeHash(5));
	ASSERT_FALSE(held.Take(1, 1, 20).has_value());
}

TEST(NatKeyFrame, AHeldKeyExpires)
{
	CHeldKeys held(4, 5000);
	held.Hold(1, 1, MakeHash(5), 0);
	ASSERT_FALSE(held.Take(1, 1, 5000).has_value());
}

TEST(NatKeyFrame, HeldKeysStayBoundedUnderManyEndpoints)
{
	CHeldKeys held(3, 5000);
	for (std::uint16_t port = 1; port <= 10; ++port) {
		held.Hold(1, port, MakeHash(static_cast<std::uint8_t>(port)), port);
	}
	ASSERT_EQUALS(3, static_cast<int>(held.Size()));
	ASSERT_TRUE(held.Take(1, 10, 11) == MakeHash(10));
}

TEST(NatKeyFrame, AZeroCapacityHoldsNoKey)
{
	CHeldKeys held(0, 5000);
	held.Hold(1, 1, MakeHash(5), 0);
	ASSERT_FALSE(held.Take(1, 1, 1).has_value());
}

namespace
{
struct SynRig
{
	CExpectedPeers expected{ 8, kExpectedPeerTtlMs };
	CHeldKeys held{ 8, kHeldKeyTtlMs };
	CSendGate gate{ 8, kKeyFrameIntervalMs };

	UtpSynPlan
	Plan(bool synObfuscated, bool canObfuscate = true, std::uint64_t nowMs = 10, std::uint16_t port = 1)
	{
		return PlanUtpSyn(expected, held, gate, 1, port, synObfuscated, canObfuscate, nowMs);
	}
};
} // namespace

TEST(NatKeyFrame, ASynWithNoKnownKeyStaysPlainAndIsNotAnswered)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0);
	const UtpSynPlan plan = rig.Plan(false);
	ASSERT_FALSE(plan.key.has_value());
	ASSERT_FALSE(plan.sendKeyFrame);
}

TEST(NatKeyFrame, AHeldKeyKeysTheSynReplyWithoutAnAnswerFromAnUnexpectedEndpoint)
{
	SynRig rig;
	rig.held.Hold(1, 1, MakeHash(6), 0);
	const UtpSynPlan plan = rig.Plan(false);
	ASSERT_TRUE(plan.key == MakeHash(6));
	ASSERT_FALSE(plan.sendKeyFrame);
}

TEST(NatKeyFrame, AVouchedHashOutranksAHeldKeyForTheSynReply)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	rig.held.Hold(1, 1, MakeHash(6), 0);
	ASSERT_TRUE(rig.Plan(true).key == MakeHash(3));
}

TEST(NatKeyFrame, APlainSynFromAnExpectedKeyedPeerIsAnsweredOnceAWindow)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	ASSERT_TRUE(rig.Plan(false, true, 10).sendKeyFrame);
	ASSERT_FALSE(rig.Plan(false, true, 20).sendKeyFrame);
	ASSERT_TRUE(rig.Plan(false, true, 20).key == MakeHash(3));
	ASSERT_TRUE(rig.Plan(false, true, 10 + kKeyFrameIntervalMs).sendKeyFrame);
}

// A NAT may move the dialler's port: a SYN from the address's only expected entry, at another port,
// is keyed and answered as from the announced one, as an inbound QUIC Initial is vouched.
TEST(NatKeyFrame, ASynFromAMovedPortIsKeyedWithTheVouchedHash)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	const UtpSynPlan plan = rig.Plan(false, true, 10, 2);
	ASSERT_TRUE(plan.key == MakeHash(3));
	ASSERT_TRUE(plan.sendKeyFrame);
}

TEST(NatKeyFrame, ASynFromAMovedPortIsNotKeyedWhenTheAddressHasTwoEntries)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	rig.expected.Expect(1, 3, 0, MakeHash(4));
	const UtpSynPlan plan = rig.Plan(false, true, 10, 2);
	ASSERT_FALSE(plan.key.has_value());
	ASSERT_FALSE(plan.sendKeyFrame);
}

// Another dialler behind the same NAT, which no rendezvous named, announced its key from its port.
TEST(NatKeyFrame, AKeyAnnouncedFromAnUnnamedPortOutranksTheMovedPortVouch)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	rig.held.Hold(1, 2, MakeHash(6), 0);
	ASSERT_TRUE(rig.Plan(false, true, 10, 2).key == MakeHash(6));
}

TEST(NatKeyFrame, AKeyAnnouncedFromAnUnnamedPortIsUsedWhenTheMovedPortVouchConflicts)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	rig.expected.Expect(1, 1, 1, MakeHash(4));
	rig.held.Hold(1, 2, MakeHash(6), 0);
	ASSERT_TRUE(rig.Plan(false, true, 10, 2).key == MakeHash(6));
}

TEST(NatKeyFrame, AnObfuscatedSynIsNotAnsweredBecauseTheDiallerKnowsOurKey)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	const UtpSynPlan plan = rig.Plan(true);
	ASSERT_TRUE(plan.key == MakeHash(3));
	ASSERT_FALSE(plan.sendKeyFrame);
}

TEST(NatKeyFrame, ConflictingVouchersKeyNothingEvenWithAHeldKey)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	rig.expected.Expect(1, 1, 1, MakeHash(4));
	rig.held.Hold(1, 1, MakeHash(6), 0);
	const UtpSynPlan plan = rig.Plan(false);
	ASSERT_FALSE(plan.key.has_value());
	ASSERT_FALSE(plan.sendKeyFrame);
}

TEST(NatKeyFrame, NoSynReplyIsKeyedWhereObfuscationIsUnavailable)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	const UtpSynPlan plan = rig.Plan(false, false);
	ASSERT_FALSE(plan.key.has_value());
	ASSERT_FALSE(plan.sendKeyFrame);
}

TEST(NatKeyFrame, AVouchedHashOutranksAnAnnouncedKeyForTheSwitch)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	ASSERT_TRUE(AcceptUtpKeyFrame(rig.expected, rig.held, 1, 1, MakeHash(6), 10) == MakeHash(3));
	ASSERT_EQUALS(0, static_cast<int>(rig.held.Size()));
}

TEST(NatKeyFrame, AnAnnouncedKeyWithoutAVoucherIsHeldAndSwitches)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0);
	ASSERT_TRUE(AcceptUtpKeyFrame(rig.expected, rig.held, 1, 1, MakeHash(6), 10) == MakeHash(6));
	ASSERT_TRUE(rig.held.Take(1, 1, 20) == MakeHash(6));
}

TEST(NatKeyFrame, AKeyFrameFromAnEndpointNoRendezvousAnnouncedIsHeldButSwitchesNothing)
{
	// Nothing authenticates the frame, so a forged one must not re-key a dial; its next SYN may
	// still use it.
	SynRig rig;
	ASSERT_FALSE(AcceptUtpKeyFrame(rig.expected, rig.held, 1, 1, MakeHash(6), 10).has_value());
	ASSERT_TRUE(rig.held.Take(1, 1, 20) == MakeHash(6));
}

TEST(NatKeyFrame, ConflictingVouchersSwitchNothing)
{
	SynRig rig;
	rig.expected.Expect(1, 1, 0, MakeHash(3));
	rig.expected.Expect(1, 1, 1, MakeHash(4));
	ASSERT_FALSE(AcceptUtpKeyFrame(rig.expected, rig.held, 1, 1, MakeHash(6), 10).has_value());
	ASSERT_EQUALS(0, static_cast<int>(rig.held.Size()));
}

// Gates the CAPS answer, which carries our user hash.
TEST(NatKeyFrame, OnlyAnAnnouncedPeerIsExpectedAndItsPortMayMove)
{
	Rig rig;
	ASSERT_FALSE(rig.service.IsExpectedPeer(1, 4672, 0));
	rig.service.ExpectPeer(1, 4672, 0);
	ASSERT_TRUE(rig.service.IsExpectedPeer(1, 4672, 1));
	ASSERT_TRUE(rig.service.IsExpectedPeer(1, 5000, 1));
	ASSERT_FALSE(rig.service.IsExpectedPeer(2, 4672, 1));
	ASSERT_FALSE(rig.service.IsExpectedPeer(1, 4672, kExpectedPeerTtlMs + 1));
}

TEST(NatKeyFrame, ANativeIPv6EndpointHasItsOwnExpectedEntry)
{
	CExpectedPeers expected{ 8, kExpectedPeerTtlMs };
	expected.Expect(Global6(), 4672, 0, MakeHash(1));
	ASSERT_TRUE(expected.IsExpected(Global6(), 4672, 1));
	ASSERT_TRUE(expected.VouchedHash(Global6(), 4672, 1).has_value());
	ASSERT_FALSE(expected.IsExpected(Global6(), 4673, 1));
	ASSERT_FALSE(expected.IsExpected(V4(1), 4672, 1));
	ASSERT_FALSE(expected.IsExpected(0u, 4672, 1));
	ASSERT_TRUE(expected.IsExpectedAllowingMovedPort(Global6(), 5000, 1));
	expected.Expect(V4(0x01020304), 4672, 0);
	ASSERT_FALSE(expected.HasVouchedHash(V4(0x01020304), 4672, 1));
	ASSERT_EQUALS(2, static_cast<int>(expected.Size()));
}

TEST(NatKeyFrame, AMappedIPv6IsTheSameEntryAsItsIPv4)
{
	CExpectedPeers expected{ 8, kExpectedPeerTtlMs };
	expected.Expect(0x01020304u, 4672, 0, MakeHash(2));
	ASSERT_TRUE(expected.IsExpected(Mapped(0x01020304u), 4672, 1));
	expected.Expect(Mapped(0x01020304u), 4672, 1, MakeHash(3));
	ASSERT_TRUE(expected.HasConflictingVoucher(0x01020304u, 4672, 2));
	ASSERT_EQUALS(1, static_cast<int>(expected.Size()));
}

TEST(NatKeyFrame, AnAbsentAddressIsTheOldIPv4Zero)
{
	CExpectedPeers expected{ 8, kExpectedPeerTtlMs };
	expected.Expect(CNetworkAddress::Absent(), 4672, 0);
	ASSERT_TRUE(expected.IsExpected(0u, 4672, 1));
	ASSERT_FALSE(expected.IsExpected(Global6(), 4672, 1));
}

TEST(NatKeyFrame, PeerKeyCacheAndSendGateKeyANativeIPv6Separately)
{
	CPeerKeyCache keys{ 8, kPeerKeyIdleMs };
	keys.Learn(Global6(), 4672, MakeHash(4), 0);
	ASSERT_TRUE(keys.Lookup(Global6(), 4672, 1).has_value());
	ASSERT_FALSE(keys.Lookup(Global6(), 4673, 1).has_value());
	ASSERT_FALSE(keys.Lookup(0u, 4672, 1).has_value());
	ASSERT_TRUE(keys.Follow(Global6(), 4672, 4700, 2));
	ASSERT_TRUE(keys.Lookup(Global6(), 4700, 3).has_value());
	keys.Learn(Mapped(1), 4672, MakeHash(5), 0);
	ASSERT_TRUE(keys.Lookup(1u, 4672, 1).has_value());
	CSendGate gate{ 8, kKeyFrameIntervalMs };
	ASSERT_TRUE(gate.TryAcquire(Global6(), 4672, 0));
	ASSERT_FALSE(gate.TryAcquire(Global6(), 4672, 1));
	ASSERT_TRUE(gate.TryAcquire(1u, 4672, 0));
	ASSERT_FALSE(gate.TryAcquire(Mapped(1), 4672, 1));
}

TEST(NatKeyFrame, TheServiceExpectsAndVouchesANativeIPv6)
{
	Rig rig;
	rig.service.ExpectPeer(Global6(), 4672, 0, MakeHash(6));
	ASSERT_TRUE(rig.service.IsExpectedPeer(Global6(), 4672, 1));
	ASSERT_TRUE(rig.service.InboundVouch(Global6(), 4672, 1).hash.has_value());
	ASSERT_FALSE(rig.service.IsExpectedPeer(1u, 4672, 1));
	ASSERT_TRUE(rig.service.HasPeerKey(Global6(), 4672, 1));
	ASSERT_FALSE(rig.service.HasPeerKey(Mapped(1), 4672, 1));
}

TEST(NatKeyFrame, ANativeIPv6PeerIsSentToAsItself)
{
	Rig rig;
	const Hash hash = MakeHash(7);
	rig.service.NoteDialled(Global6(), 9, hash, 0);
	ASSERT_TRUE(rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), Global6(), 9, 1));
	ASSERT_EQUALS(1, static_cast<int>(rig.datagramPeers.size()));
	ASSERT_TRUE(rig.datagramPeers[0] == Global6());
	ASSERT_TRUE(rig.datagramKeys.back().has_value());
	ASSERT_TRUE(*rig.datagramKeys.back() == hash);
}

TEST(NatKeyFrame, IPv6ObfuscationFollowsItsOwnPredicateAndIPv4IsUnchanged)
{
	Rig rig;
	const Hash hash = MakeHash(7);
	rig.service.NoteDialled(Global6(), 9, hash, 0);
	rig.service.NoteDialled(1, 9, hash, 0);
	rig.obfuscation = false;
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), Global6(), 9, 1);
	ASSERT_FALSE(rig.datagramKeys.back().has_value());
	rig.obfuscation = true;
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 9, 1);
	ASSERT_TRUE(rig.datagramKeys.back().has_value());
	// An IPv6 peer the predicate does not key goes plain, and an IPv4 one is not keyed by it.
	rig.obfuscatedOnlyForIPv6 = CNetworkAddress::Absent();
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), Global6(), 9, 2);
	ASSERT_FALSE(rig.datagramKeys.back().has_value());
	rig.service.SendDatagram(kShortHeader, sizeof(kShortHeader), 1, 9, 2);
	ASSERT_TRUE(rig.datagramKeys.back().has_value());
}
