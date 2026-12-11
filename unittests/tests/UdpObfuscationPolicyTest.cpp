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

#include <muleunit/test.h>

#include "UdpObfuscationPolicy.h"

#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(UdpObfuscationPolicy)

namespace
{
constexpr std::uint32_t kPublicIP = 0x0100007F;
constexpr std::uint32_t kKeyIP = 0x0200A8C0;
constexpr std::uint32_t kReceiverKey = 0x12345678;

bool Is(EUdpSendForm actual, EUdpSendForm expected)
{
	return actual == expected;
}

constexpr int kDatagramLen = 40;
constexpr int kHeaderLen = 8;
constexpr std::uint32_t kChallenge = 777;
constexpr std::uint32_t kServerKey = 42;

// As DecryptReceivedServer(): only the key the server used strips the header.
int Receive(const ServerUdpKeyCandidates &keys, std::uint32_t senderKey, std::vector<std::uint32_t> &tried)
{
	return DecryptWithServerUdpKeys(keys, kDatagramLen, [&](std::uint32_t key) {
		tried.push_back(key);
		return key == senderKey ? kDatagramLen - kHeaderLen : kDatagramLen;
	});
}
} // namespace

TEST(UdpObfuscationPolicy, AKadPacketIsObfuscatedWithTheCryptLayerTurnedOff)
{
	// The receiver key that proves our address to a peer travels in the obfuscation header, so the
	// user preference must not reach the Kad path (issue #2541).
	ASSERT_TRUE(ObfuscateQueuedPacket(true, false, true, kReceiverKey, false));
	ASSERT_TRUE(ObfuscateQueuedPacket(true, true, true, 0, false));
}

TEST(UdpObfuscationPolicy, AnEd2kPacketStillFollowsTheCryptLayerPreference)
{
	ASSERT_TRUE(ObfuscateQueuedPacket(true, true, false, 0, true));
	ASSERT_FALSE(ObfuscateQueuedPacket(true, true, false, 0, false));
}

TEST(UdpObfuscationPolicy, APacketWithNoKeyMaterialIsSentPlain)
{
	ASSERT_FALSE(ObfuscateQueuedPacket(true, false, true, 0, true));
	ASSERT_FALSE(ObfuscateQueuedPacket(true, false, false, kReceiverKey, true));
	ASSERT_FALSE(ObfuscateQueuedPacket(false, true, true, kReceiverKey, true));
}

TEST(UdpObfuscationPolicy, APeerHashKeysOnlyAPeerThatSupportsTheCryptLayer)
{
	std::array<std::uint8_t, 16> hash{};
	ASSERT_FALSE(ClientCryptHash(hash, 0x01).has_value());
	hash[15] = 1;
	ASSERT_TRUE(ClientCryptHash(hash, 0x01) == hash);
	ASSERT_TRUE(ClientCryptHash(hash, 0x07) == hash);
	ASSERT_FALSE(ClientCryptHash(hash, 0x00).has_value());
	ASSERT_FALSE(ClientCryptHash(hash, 0x06).has_value());
}

TEST(UdpObfuscationPolicy, TheClientKeyTakesThePerPeerKeyIPFirst)
{
	ASSERT_EQUALS(kKeyIP, ClientUdpKeyIP(kKeyIP, kPublicIP));
	ASSERT_EQUALS(kKeyIP, ClientUdpKeyIP(kKeyIP, 0));
	ASSERT_EQUALS(kPublicIP, ClientUdpKeyIP(0, kPublicIP));
}

TEST(UdpObfuscationPolicy, AStreamKeyIPIsTheLastResort)
{
	constexpr std::uint32_t kStreamKeyIP = 0x0300A8C0;
	// A pin from before an IP change must not outrank what we know now.
	ASSERT_EQUALS(kKeyIP, ClientUdpKeyIP(kKeyIP, kPublicIP, kStreamKeyIP));
	ASSERT_EQUALS(kPublicIP, ClientUdpKeyIP(0, kPublicIP, kStreamKeyIP));
	ASSERT_EQUALS(kStreamKeyIP, ClientUdpKeyIP(0, 0, kStreamKeyIP));
}

TEST(UdpObfuscationPolicy, AClientPacketWithNoKeyIPIsPlainOrDropped)
{
	// Our IP is in the key and the peer takes it from the datagram's source: obfuscating with any
	// other address, such as our host name's, sends a packet nobody can read.
	ASSERT_EQUALS((std::uint32_t)0, ClientUdpKeyIP(0, 0));
	ASSERT_TRUE(Is(DecideUdpSendForm(true, false, false, ClientUdpKeyIP(0, 0)), EUdpSendForm::Plain));
	ASSERT_TRUE(Is(DecideUdpSendForm(true, true, false, ClientUdpKeyIP(0, 0)), EUdpSendForm::Drop));
	ASSERT_TRUE(Is(
		DecideUdpSendForm(true, true, false, ClientUdpKeyIP(kKeyIP, 0)), EUdpSendForm::Obfuscated));
}

TEST(UdpObfuscationPolicy, AFrameOfARequiredObfuscatedStreamIsDroppedRatherThanSentPlain)
{
	// After a server disconnect with Kad off we know no IP, and a uTP frame must not go plain.
	const bool required = TransportFrameRequiresObfuscation(true, true, true);
	ASSERT_TRUE(required);
	ASSERT_TRUE(Is(DecideUdpSendForm(true, required, false, ClientUdpKeyIP(0, 0)), EUdpSendForm::Drop));
	// Without "require", or without a key, a frame may go plain, as before.
	ASSERT_FALSE(TransportFrameRequiresObfuscation(true, true, false));
	ASSERT_FALSE(TransportFrameRequiresObfuscation(true, false, true));
	ASSERT_FALSE(TransportFrameRequiresObfuscation(false, true, true));
}

TEST(UdpObfuscationPolicy, AVerifiedStreamKeepsItsKeyIPUntilItsLastStreamIsUnpinned)
{
	constexpr std::uint32_t kPeer = 0x0500000A;
	CVerifiedStreamKeyIPs pins;
	ASSERT_EQUALS((std::uint32_t)0, pins.Lookup(kPeer));
	ASSERT_TRUE(pins.Pin(kPeer, kKeyIP));
	ASSERT_TRUE(pins.Pin(kPeer, kPublicIP));
	// The newest pin wins: a peer sees us at one IP whatever its port.
	ASSERT_EQUALS(kPublicIP, pins.Lookup(kPeer));
	pins.Unpin(kPeer);
	ASSERT_EQUALS(kPublicIP, pins.Lookup(kPeer));
	pins.Unpin(kPeer);
	ASSERT_EQUALS((std::uint32_t)0, pins.Lookup(kPeer));
	// An unknown peer, or one more unpin, changes nothing.
	pins.Unpin(kPeer);
	ASSERT_EQUALS((std::uint32_t)0, pins.Lookup(kPeer));
}

TEST(UdpObfuscationPolicy, NothingIsPinnedWithoutBothAddresses)
{
	CVerifiedStreamKeyIPs pins;
	ASSERT_FALSE(pins.Pin(0x0500000A, 0));
	ASSERT_FALSE(pins.Pin(0, kKeyIP));
	ASSERT_EQUALS((std::uint32_t)0, pins.Lookup(0x0500000A));
	// A pinned stream's key IP keys its frames while we know no IP of ours.
	ASSERT_TRUE(pins.Pin(0x0500000A, kKeyIP));
	ASSERT_TRUE(Is(DecideUdpSendForm(true, true, false, ClientUdpKeyIP(0, 0, pins.Lookup(0x0500000A))),
		EUdpSendForm::Obfuscated));
}

TEST(UdpObfuscationPolicy, AnEncryptedClientPacketIsObfuscatedWhileThePublicIPIsKnown)
{
	ASSERT_TRUE(Is(DecideUdpSendForm(true, false, false, kPublicIP), EUdpSendForm::Obfuscated));
	ASSERT_TRUE(Is(DecideUdpSendForm(true, true, false, kPublicIP), EUdpSendForm::Obfuscated));
}

TEST(UdpObfuscationPolicy, AnOrdinaryClientPacketStillFallsBackToPlainWithoutAPublicIP)
{
	ASSERT_TRUE(Is(DecideUdpSendForm(true, false, false, 0), EUdpSendForm::Plain));
	ASSERT_TRUE(Is(DecideUdpSendForm(false, false, false, kPublicIP), EUdpSendForm::Plain));
}

TEST(UdpObfuscationPolicy, AKadPacketIsObfuscatedWithoutAPublicIP)
{
	ASSERT_TRUE(Is(DecideUdpSendForm(true, false, true, 0), EUdpSendForm::Obfuscated));
}

TEST(UdpObfuscationPolicy, APacketThatMustBeObfuscatedIsDroppedRatherThanSentPlain)
{
	ASSERT_TRUE(Is(DecideUdpSendForm(true, true, false, 0), EUdpSendForm::Drop));
	ASSERT_TRUE(Is(DecideUdpSendForm(false, true, false, kPublicIP), EUdpSendForm::Drop));
}

TEST(UdpObfuscationPolicy, AnIPv6PacketIsObfuscatedOnlyWithAKeyAddress)
{
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(true, false, true), EUdpSendForm::Obfuscated));
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(true, true, true), EUdpSendForm::Obfuscated));
	// Not asked to encrypt: plain, or dropped if it was required, whatever the key address.
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(false, false, true), EUdpSendForm::Plain));
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(false, true, true), EUdpSendForm::Drop));
}

TEST(UdpObfuscationPolicy, AnIPv6PacketWithoutAKeyAddressIsPlainUnlessItMustBeObfuscated)
{
	// No advertised IPv6 (absent, not global or scoped): never keyed on an IPv4 or zero.
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(true, false, false), EUdpSendForm::Plain));
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(true, true, false), EUdpSendForm::Drop));
	ASSERT_TRUE(Is(DecideUdpSendFormIPv6(false, false, false), EUdpSendForm::Plain));
}

namespace
{
CNetworkAddress GlobalIPv6()
{
	CNetworkAddress::Octets octets{};
	octets[0] = 0x2a;
	octets[1] = 0x00;
	octets[15] = 0x01;
	return CNetworkAddress::IPv6FromOctets(octets);
}

CNetworkAddress UniqueLocalIPv6()
{
	CNetworkAddress::Octets octets{};
	octets[0] = 0xfd;
	octets[15] = 0x01;
	return CNetworkAddress::IPv6FromOctets(octets);
}
} // namespace

TEST(UdpObfuscationPolicy, AnObfuscatedIPv6DatagramIsKeyedAndPinnedOnOurAdvertisedIPv6)
{
	const CNetworkAddress own = GlobalIPv6();
	const UdpSendPlan plan = DecideUdpSendPlanIPv6(true, false, own);
	ASSERT_TRUE(Is(plan.form, EUdpSendForm::Obfuscated));
	ASSERT_TRUE(plan.keyAddress == own);
	ASSERT_TRUE(plan.pinnedSource == own);
}

TEST(UdpObfuscationPolicy, APlainIPv6DatagramIsPinnedToo)
{
	// TCP leaves from the advertised IPv6, and the peer matches the UDP source against it.
	const CNetworkAddress own = GlobalIPv6();
	const UdpSendPlan plan = DecideUdpSendPlanIPv6(false, false, own);
	ASSERT_TRUE(Is(plan.form, EUdpSendForm::Plain));
	ASSERT_TRUE(plan.keyAddress.IsAbsent());
	ASSERT_TRUE(plan.pinnedSource == own);
}

TEST(UdpObfuscationPolicy, AnIPv6DatagramWithoutAUsableOwnIPv6IsNotPinned)
{
	for (const CNetworkAddress &own :
		{ CNetworkAddress::Absent(), UniqueLocalIPv6(), CNetworkAddress::AnyIPv6() }) {
		const UdpSendPlan plain = DecideUdpSendPlanIPv6(true, false, own);
		ASSERT_TRUE(Is(plain.form, EUdpSendForm::Plain));
		ASSERT_TRUE(plain.keyAddress.IsAbsent());
		ASSERT_TRUE(plain.pinnedSource.IsAbsent());
		const UdpSendPlan required = DecideUdpSendPlanIPv6(true, true, own);
		ASSERT_TRUE(Is(required.form, EUdpSendForm::Drop));
		ASSERT_TRUE(required.keyAddress.IsAbsent());
		ASSERT_TRUE(required.pinnedSource.IsAbsent());
	}
}

TEST(UdpObfuscationPolicy, AnIPv6DatagramNotAskedToEncryptIsPlainUnlessRequired)
{
	const CNetworkAddress own = GlobalIPv6();
	ASSERT_TRUE(Is(DecideUdpSendPlanIPv6(false, false, own).form, EUdpSendForm::Plain));
	ASSERT_TRUE(Is(DecideUdpSendPlanIPv6(false, true, own).form, EUdpSendForm::Drop));
}

TEST(UdpObfuscationPolicy, ANatTDatagramWithNothingAdvertisedIsKeyedAndPinnedOnTheChosenIPv6)
{
	const CNetworkAddress chosen = GlobalIPv6();
	const CNetworkAddress source = PeerAddressing::NatTSourceIPv6(CNetworkAddress::Absent(), chosen);
	for (const bool required : { false, true }) {
		const UdpSendPlan plan = DecideUdpSendPlanIPv6(true, required, source);
		ASSERT_TRUE(Is(plan.form, EUdpSendForm::Obfuscated));
		ASSERT_TRUE(plan.keyAddress == chosen);
		ASSERT_TRUE(plan.pinnedSource == chosen);
	}
	// Nothing advertised and nothing chosen: "require" drops it, as for any unkeyable datagram.
	const CNetworkAddress none =
		PeerAddressing::NatTSourceIPv6(CNetworkAddress::Absent(), CNetworkAddress::Absent());
	ASSERT_TRUE(Is(DecideUdpSendPlanIPv6(true, true, none).form, EUdpSendForm::Drop));
	// An ordinary datagram is fed the advertised one alone, so it stays plain and unpinned.
	const UdpSendPlan ordinary = DecideUdpSendPlanIPv6(true, false, CNetworkAddress::Absent());
	ASSERT_TRUE(Is(ordinary.form, EUdpSendForm::Plain));
	ASSERT_TRUE(ordinary.pinnedSource.IsAbsent());
}

TEST(UdpObfuscationPolicy, TheIPv6FormNeverTakesTheKadExemptionOfTheIPv4Form)
{
	// DecideUdpSendForm() obfuscates a Kad packet with no key IP; an IPv6 packet is never Kad.
	for (const bool encrypt : { false, true }) {
		for (const bool required : { false, true }) {
			ASSERT_TRUE(Is(DecideUdpSendFormIPv6(encrypt, required, false),
				DecideUdpSendForm(encrypt, required, false, 0)));
			ASSERT_TRUE(Is(DecideUdpSendFormIPv6(encrypt, required, true),
				DecideUdpSendForm(encrypt, required, false, 1)));
		}
	}
}

TEST(UdpObfuscationPolicy, TriesTheServerKeyAfterAPendingCryptPingChallenge)
{
	const ServerUdpKeyCandidates both = ServerUdpReceiveKeys(true, kChallenge, kServerKey);
	ASSERT_EQUALS((std::size_t)2, both.count);
	ASSERT_TRUE((both.keys == std::array<std::uint32_t, 2>{ kChallenge, kServerKey }));

	// Without a pending ping, or without a usable challenge, there is exactly one established key.
	const ServerUdpKeyCandidates noPending = ServerUdpReceiveKeys(false, kChallenge, kServerKey);
	ASSERT_EQUALS((std::size_t)1, noPending.count);
	ASSERT_EQUALS(kServerKey, noPending.keys[0]);
	const ServerUdpKeyCandidates noChallenge = ServerUdpReceiveKeys(true, 0, kServerKey);
	ASSERT_EQUALS((std::size_t)1, noChallenge.count);
	ASSERT_EQUALS(kServerKey, noChallenge.keys[0]);
	const ServerUdpKeyCandidates noServerKey = ServerUdpReceiveKeys(true, kChallenge, 0);
	ASSERT_EQUALS((std::size_t)1, noServerKey.count);
	ASSERT_EQUALS(kChallenge, noServerKey.keys[0]);
	const ServerUdpKeyCandidates sameKey = ServerUdpReceiveKeys(true, kServerKey, kServerKey);
	ASSERT_EQUALS((std::size_t)1, sameKey.count);
	ASSERT_EQUALS(kServerKey, sameKey.keys[0]);
	ASSERT_EQUALS((std::size_t)0, ServerUdpReceiveKeys(false, kChallenge, 0).count);
}

TEST(UdpObfuscationPolicy, ASourceAnswerWithTheServerKeyIsReadWhileTheCryptPingIsPending)
{
	std::vector<std::uint32_t> tried;
	const int len = Receive(ServerUdpReceiveKeys(true, kChallenge, kServerKey), kServerKey, tried);
	ASSERT_EQUALS(kDatagramLen - kHeaderLen, len);
	ASSERT_TRUE((tried == std::vector<std::uint32_t>{ kChallenge, kServerKey }));
}

TEST(UdpObfuscationPolicy, ThePingReplyStopsAtTheChallenge)
{
	std::vector<std::uint32_t> tried;
	const int len = Receive(ServerUdpReceiveKeys(true, kChallenge, kServerKey), kChallenge, tried);
	ASSERT_EQUALS(kDatagramLen - kHeaderLen, len);
	ASSERT_TRUE((tried == std::vector<std::uint32_t>{ kChallenge }));
}

TEST(UdpObfuscationPolicy, ADatagramNoKeyDecryptsKeepsItsLength)
{
	// A plain datagram, or one obfuscated with another key, goes on to the protocol check as it is.
	std::vector<std::uint32_t> tried;
	const int len = Receive(ServerUdpReceiveKeys(true, kChallenge, kServerKey), 0, tried);
	ASSERT_EQUALS(kDatagramLen, len);
	ASSERT_EQUALS((std::size_t)2, tried.size());

	tried.clear();
	ASSERT_EQUALS(kDatagramLen, Receive(ServerUdpKeyCandidates{}, kServerKey, tried));
	ASSERT_TRUE(tried.empty());
}

TEST(UdpObfuscationPolicy, AListOfKeysIsTriedInOrderAsTheCandidatesAre)
{
	// The keys of the cross-server requests still waiting for their answer.
	const std::vector<std::uint32_t> keys{ 7, kServerKey, 9 };
	std::vector<std::uint32_t> tried;
	const int result = DecryptWithServerUdpKeys(keys, kDatagramLen, [&](std::uint32_t key) {
		tried.push_back(key);
		return key == kServerKey ? kDatagramLen - kHeaderLen : kDatagramLen;
	});
	ASSERT_EQUALS(kDatagramLen - kHeaderLen, result);
	ASSERT_TRUE(tried == (std::vector<std::uint32_t>{ 7, kServerKey }));
}

TEST(UdpObfuscationPolicy, TheServerWayNeedsTheCryptLayerTheKeyAndTheServersSupport)
{
	ASSERT_TRUE(ServerWayUdpReady(true, kServerKey, true));
	ASSERT_FALSE(ServerWayUdpReady(false, kServerKey, true));
	ASSERT_FALSE(ServerWayUdpReady(true, 0, true));
	ASSERT_FALSE(ServerWayUdpReady(true, kServerKey, false));
}

namespace
{
struct KeyFacts
{
	bool cryptLayerUdpEnabled = true;
	std::uint32_t serverKeyUdp = 0;
	bool serverSupportsObfuscationUdp = true;
};

bool Sends(const KeyFacts &facts)
{
	return ServerWayUdpReady(
		facts.cryptLayerUdpEnabled, facts.serverKeyUdp, facts.serverSupportsObfuscationUdp);
}
} // namespace

TEST(UdpObfuscationPolicy, OnlyAMissingKeyMakesADecisionAwaitTheKey)
{
	KeyFacts facts;
	ASSERT_TRUE(AwaitsServerKey(facts, Sends));
	// With the key in hand nothing is owed: the decision is made now.
	facts.serverKeyUdp = kServerKey;
	ASSERT_FALSE(AwaitsServerKey(facts, Sends));
	// Refused for another reason, the key would not change it.
	facts.serverKeyUdp = 0;
	facts.serverSupportsObfuscationUdp = false;
	ASSERT_FALSE(AwaitsServerKey(facts, Sends));
}

TEST(UdpObfuscationPolicy, AClientPacketIsAlwaysSendableUnlessObfuscationIsRequired)
{
	// Not required: whatever we lack, it leaves (plain if need be).
	ASSERT_TRUE(ClientPacketSendable(false, false, false, true, false, 0));
	ASSERT_TRUE(ClientPacketSendable(false, false, false, false, false, 0));
}

TEST(UdpObfuscationPolicy, ARequiredClientPacketNeedsTheHashTheLayerAndAKey)
{
	// IPv6: our keyable IPv6 is the key; an IPv4 key IP does not count.
	ASSERT_TRUE(ClientPacketSendable(true, true, true, true, true, 0));
	ASSERT_FALSE(ClientPacketSendable(true, true, true, true, false, 0x01020304u));
	// IPv4: the IP the peer sees us at is the key; a keyable IPv6 does not count.
	ASSERT_TRUE(ClientPacketSendable(true, true, true, false, false, 0x01020304u));
	ASSERT_FALSE(ClientPacketSendable(true, true, true, false, true, 0));
	// Without the peer's hash or with the crypt layer off, nothing obfuscates, so nothing leaves.
	ASSERT_FALSE(ClientPacketSendable(true, false, true, true, true, 0x01020304u));
	ASSERT_FALSE(ClientPacketSendable(true, true, false, true, true, 0x01020304u));
	ASSERT_FALSE(ClientPacketSendable(true, false, true, false, false, 0x01020304u));
}
