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
#include "UtpDialPolicy.h"
#include "HelloTieBreak.h"
#include "QuicCapabilityCache.h"
#include "NatRendezvousProtocol.h"
#include "NatTTransportPolicy.h"
#include "Types.h"
#include <protocol/ed2k/Constants.h> // Needed for DOWNLOADTIMEOUT

#include <array>
#include <optional>
#include <utility>
#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(UtpDialPolicy)

namespace
{
SUtpDialFacts EligibleLowIdFacts()
{
	SUtpDialFacts facts;
	facts.peerSupportsUtp = true;
	facts.localOutboundService = true;
	facts.routableEndpoint = true;
	facts.obfuscationSatisfied = true;
	facts.serverVouchedLowId = true;
	return facts;
}
} // namespace

TEST(UtpDialPolicy, DecisionMatrix)
{
	// The one accepting combination: every fact set except the proxy.
	for (unsigned bits = 0; bits < 64; ++bits) {
		SUtpDialFacts facts;
		facts.peerSupportsUtp = (bits & 1) != 0;
		facts.localOutboundService = (bits & 2) != 0;
		facts.proxyEnabled = (bits & 4) != 0;
		facts.routableEndpoint = (bits & 8) != 0;
		facts.obfuscationSatisfied = (bits & 16) != 0;
		facts.serverVouchedLowId = (bits & 32) != 0;
		ASSERT_EQUALS(bits == 59, DecideUtpDial(facts) == EUtpDialDecision::TryUtp);
	}
}

// Without a key IP the frames go plain, which a requested obfuscation allows and a required one does
// not.
TEST(UtpDialPolicy, ADialWithoutAKeyIpGoesPlainUnlessObfuscationIsRequired)
{
	ASSERT_TRUE(UtpDialObfuscationSatisfied(true, false));
	ASSERT_TRUE(UtpDialObfuscationSatisfied(true, true));
	ASSERT_TRUE(UtpDialObfuscationSatisfied(false, false));
	ASSERT_FALSE(UtpDialObfuscationSatisfied(false, true));
}

TEST(UtpDialPolicy, ANatTUtpDialStartsOnlyWhenEveryFactAllowsIt)
{
	const auto decide = [](bool canSend, bool proxy, bool ipv4, bool frames, bool required) {
		return DecideUtpDial(NatTUtpDialFacts(canSend, proxy, ipv4, frames, required));
	};
	ASSERT_TRUE(decide(true, false, true, false, false) == EUtpDialDecision::TryUtp);
	ASSERT_TRUE(decide(true, false, true, true, true) == EUtpDialDecision::TryUtp);
	ASSERT_TRUE(decide(false, false, true, false, false) == EUtpDialDecision::PreserveLegacy);
	ASSERT_TRUE(decide(true, true, true, false, false) == EUtpDialDecision::PreserveLegacy);
	ASSERT_TRUE(decide(true, false, false, false, false) == EUtpDialDecision::PreserveLegacy);
	ASSERT_TRUE(decide(true, false, true, false, true) == EUtpDialDecision::PreserveLegacy);
}

namespace
{
// Built from octets: this test links without the asio-backed FromString().
CNetworkAddress V6(std::uint8_t first, std::uint8_t second, std::uint8_t last)
{
	CNetworkAddress::Octets octets{};
	octets[0] = first;
	octets[1] = second;
	octets[15] = last;
	return CNetworkAddress::IPv6FromOctets(octets);
}
} // namespace

TEST(UtpDialPolicy, ARoutableEndpointIsAGoodIPv4OrAGlobalIPv6)
{
	const auto good = [](std::uint32_t) { return true; };
	const auto bad = [](std::uint32_t) { return false; };
	const auto v4 = CNetworkAddress::FromIPv4NetworkOrder(0x0100007F);
	// A global IPv6 (2400::1) is routable on its own; the IPv4 filter does not apply to it.
	ASSERT_TRUE(IsRoutableUtpPeer(V6(0x24, 0x00, 1), bad));
	ASSERT_TRUE(IsRoutableUtpPeer(v4, good));
	ASSERT_FALSE(IsRoutableUtpPeer(v4, bad));
	ASSERT_FALSE(IsRoutableUtpPeer(V6(0xFE, 0x80, 1), good)); // link-local
	ASSERT_FALSE(IsRoutableUtpPeer(V6(0xFD, 0x00, 1), good)); // unique-local
	ASSERT_FALSE(IsRoutableUtpPeer(V6(0, 0, 1), good));       // loopback
	ASSERT_FALSE(IsRoutableUtpPeer(CNetworkAddress::AnyIPv6(), good));
	ASSERT_FALSE(IsRoutableUtpPeer(CNetworkAddress::Absent(), good));
}

// A peer whose connect address arrives IPv4-mapped (::ffff:a.b.c.d, as from a dual-stack listen
// socket) is an IPv4 peer: it is judged by its IPv4, as GetConnectIP() narrowed it before.
TEST(UtpDialPolicy, AnIPv4MappedIPv6IsJudgedAsItsIPv4)
{
	const auto mapped =
		CNetworkAddress::IPv6FromOctets({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 8, 8, 8, 8 });
	const auto plain = CNetworkAddress::FromIPv4NetworkOrder(0x08080808);
	std::uint32_t seenForMapped = 0;
	std::uint32_t seenForPlain = 0;
	const auto recordMapped = [&seenForMapped](std::uint32_t ip) {
		seenForMapped = ip;
		return true;
	};
	const auto recordPlain = [&seenForPlain](std::uint32_t ip) {
		seenForPlain = ip;
		return true;
	};
	ASSERT_TRUE(IsRoutableUtpPeer(mapped, recordMapped));
	ASSERT_TRUE(IsRoutableUtpPeer(plain, recordPlain));
	// The IPv4 filter saw the same address for both.
	ASSERT_EQUALS(seenForPlain, seenForMapped);
	ASSERT_TRUE(seenForMapped != 0);
	// And its verdict decides: a mapped peer the filter refuses is not dialled.
	ASSERT_FALSE(IsRoutableUtpPeer(mapped, [](std::uint32_t) { return false; }));
}

TEST(UtpDialPolicy, OnlyANativeIPv6NeedsUtpOverIPv6)
{
	const auto mapped =
		CNetworkAddress::IPv6FromOctets({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 8, 8, 8, 8 });
	ASSERT_TRUE(MayDialUtpOverFamily(CNetworkAddress::FromIPv4NetworkOrder(0x08080808), false));
	ASSERT_TRUE(MayDialUtpOverFamily(mapped, false));
	ASSERT_TRUE(MayDialUtpOverFamily(CNetworkAddress::Absent(), false));
	ASSERT_FALSE(MayDialUtpOverFamily(V6(0x24, 0x00, 1), false));
	ASSERT_TRUE(MayDialUtpOverFamily(V6(0x24, 0x00, 1), true));
}

// Transports the peer named for a dial bind it: one it did not name is not dialled, and with no
// transport list the declared bits and the preference decide as before.
TEST(UtpDialPolicy, ADialTakesOnlyTheTransportsThePeerNamed)
{
	using NatTTransport::PeerNamesTransport;
	ASSERT_TRUE(PeerNamesTransport(std::nullopt, NatRendezvous::kNatTUtp));
	ASSERT_TRUE(PeerNamesTransport(std::nullopt, NatRendezvous::kNatTQuic));
	ASSERT_TRUE(PeerNamesTransport(NatRendezvous::kNatTQuic, NatRendezvous::kNatTQuic));
	ASSERT_FALSE(PeerNamesTransport(NatRendezvous::kNatTQuic, NatRendezvous::kNatTUtp));
	ASSERT_FALSE(PeerNamesTransport(std::uint8_t(0), NatRendezvous::kNatTQuic));
	ASSERT_TRUE(PeerNamesTransport(NatRendezvous::kNatTTransports, NatRendezvous::kNatTUtp));
	ASSERT_TRUE(PeerNamesTransport(NatRendezvous::kNatTTransports, NatRendezvous::kNatTQuic));

	// A peer that names uTP alone, as a slice that runs uTP over IPv6 may: QUIC is out even when
	// it is the preference, and with uTP out too nothing is left.
	NatTTransport::SDialFacts facts;
	facts.utpUsable = PeerNamesTransport(NatRendezvous::kNatTUtp, NatRendezvous::kNatTUtp);
	facts.quicUsable = PeerNamesTransport(NatRendezvous::kNatTUtp, NatRendezvous::kNatTQuic);
	ASSERT_TRUE(NatTTransport::NextTransport(facts) == NatTTransport::ETransport::Utp);
	facts.utpTried = true;
	ASSERT_FALSE(NatTTransport::NextTransport(facts).has_value());
}

// kNatTTransportsOverIPv6 names uTP, so an IPv6 dial with uTP preferred and usable picks uTP as
// the IPv4 one does; with uTP unusable it picks QUIC.
TEST(UtpDialPolicy, AnIPv6DialWithUtpPreferredPicksUtpWhenUsable)
{
	const bool utpOverIPv6 = NatRendezvous::NatTTransportsOverIPv6(NatRendezvous::kNatTUtp) != 0;
	ASSERT_TRUE(utpOverIPv6);
	const auto good = [](std::uint32_t) { return true; };
	const CNetworkAddress v6 = V6(0x24, 0x00, 1);
	const CNetworkAddress v4 = CNetworkAddress::FromIPv4NetworkOrder(0x08080808);

	NatTTransport::SDialFacts facts;
	facts.preferUtp = true;
	facts.quicUsable = true;
	facts.utpUsable = IsRoutableUtpPeer(v6, good) && MayDialUtpOverFamily(v6, utpOverIPv6);
	ASSERT_TRUE(facts.utpUsable);
	ASSERT_TRUE(NatTTransport::NextTransport(facts) == NatTTransport::ETransport::Utp);

	facts.utpUsable = false;
	ASSERT_TRUE(NatTTransport::NextTransport(facts) == NatTTransport::ETransport::Quic);

	facts.utpUsable = IsRoutableUtpPeer(v4, good) && MayDialUtpOverFamily(v4, utpOverIPv6);
	ASSERT_TRUE(NatTTransport::NextTransport(facts) == NatTTransport::ETransport::Utp);
}

// An IPv6 rendezvous whose address is not routable has no uTP dial, so a CAPS holdoff with no answer
// dials QUIC.
TEST(UtpDialPolicy, AnUnroutableIPv6RendezvousWithNoCapsAnswerDialsQuic)
{
	const bool utpLeft = DecideUtpDial(NatTUtpDialFacts(true,
				     false,
				     IsRoutableUtpPeer(V6(0xFD, 0x00, 1), [](std::uint32_t) { return true; }),
				     false,
				     false)) == EUtpDialDecision::TryUtp;
	const QuicCapsHoldoffDecision decision = DecideQuicCapsHoldoff(
		QuicCapabilityState::Unknown, kQuicCapsHoldoffMaxProbes, kQuicCapsHoldoffDeadlineMs, utpLeft);
	ASSERT_TRUE(decision.resolveQuic);
	ASSERT_FALSE(decision.resolveUtp);
}

TEST(UtpDialPolicy, ServerVouchedLowIdMayDialWithoutPeerHello)
{
	SUtpDialFacts facts = EligibleLowIdFacts();
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::TryUtp);
	facts.routableEndpoint = false;
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::PreserveLegacy);
}

// A HighID peer can take TCP, and TCP is far faster on the same path.
TEST(UtpDialPolicy, AHighIdPeerThatOffersUtpStaysOnTcp)
{
	SUtpDialFacts facts = EligibleLowIdFacts();
	facts.serverVouchedLowId = false;
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::PreserveLegacy);
}

TEST(UtpDialPolicy, EndpointRoutability)
{
	SUtpDialFacts facts = EligibleLowIdFacts();
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::TryUtp);
	facts.routableEndpoint = false;
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::PreserveLegacy);
}

TEST(UtpDialPolicy, SimultaneousConnectionsUseOppositeDirectionDecisions)
{
	const uint8_t lower[16] = { 0 };
	const uint8_t higher[16] = { 1 };

	ASSERT_TRUE(ShouldKeepFoundStream(false, lower, higher));
	ASSERT_TRUE(ShouldKeepFoundStream(true, higher, lower));
	ASSERT_FALSE(ShouldKeepFoundStream(true, lower, higher));
	ASSERT_FALSE(ShouldKeepFoundStream(false, higher, lower));
}

TEST(UtpDialPolicy, SimultaneousOpenUsesEndpointTupleOrder)
{
	const SUtpEndpoint localLower{ { 192, 0, 2, 1 }, 4672 };
	const SUtpEndpoint remoteHigher{ { 192, 0, 2, 2 }, 4672 };
	const SUtpEndpoint sameAddressHigherPort{ { 192, 0, 2, 1 }, 4673 };

	ASSERT_TRUE(DecideUtpSimultaneousOpen(localLower, remoteHigher, nullptr, false, nullptr, false) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
	ASSERT_TRUE(DecideUtpSimultaneousOpen(remoteHigher, localLower, nullptr, false, nullptr, false) ==
		    EUtpSimultaneousOpenDecision::KeepIncoming);
	ASSERT_TRUE(DecideUtpSimultaneousOpen(
			    localLower, sameAddressHigherPort, nullptr, false, nullptr, false) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
}

TEST(UtpDialPolicy, EndpointFactoryUsesEd2kNetworkOrder)
{
	const auto endpoint = MakeUtpEndpointFromNetworkOrder(0x010200C0, 4672);
	ASSERT_TRUE(endpoint.has_value());
	ASSERT_EQUALS((uint8_t)192, endpoint->address[0]);
	ASSERT_EQUALS((uint8_t)0, endpoint->address[1]);
	ASSERT_EQUALS((uint8_t)2, endpoint->address[2]);
	ASSERT_EQUALS((uint8_t)1, endpoint->address[3]);
	ASSERT_FALSE(MakeUtpEndpointFromNetworkOrder(0, 4672).has_value());
	ASSERT_FALSE(MakeUtpEndpointFromNetworkOrder(0x010200C0, 0).has_value());
}

TEST(UtpDialPolicy, RejectsIncomingSynOnlyWhenExternalUdpPortIsKnown)
{
	ASSERT_TRUE(CanRejectIncomingUtpSynForSimultaneousOpen(4672));
	ASSERT_FALSE(CanRejectIncomingUtpSynForSimultaneousOpen(0));
}

namespace
{
// One end of two crossing uTP dials: the address and port its peer sees, and what it knows of them.
struct SCrossingSide
{
	std::uint32_t ip;
	std::uint16_t port;
	bool knowsIp;
	bool knowsPort;
	std::array<uint8_t, 16> hash;
};

enum class ECrossingDial
{
	None,
	A,
	B
};

std::optional<EUtpSimultaneousOpenDecision> SettleAtSyn(const SCrossingSide &self, const SCrossingSide &peer)
{
	SUtpSynTieBreakFacts facts;
	facts.localIp = self.knowsIp ? self.ip : 0;
	facts.externalUdpPort = self.knowsPort ? self.port : 0;
	facts.remoteIp = peer.ip;
	facts.remotePort = peer.port;
	facts.localHash = self.hash.data();
	facts.localHashValid = true;
	facts.peerHash = peer.hash.data();
	facts.peerHashValid = true;
	return DecideUtpSynTieBreak(facts);
}

// The dial a side keeps: a side that keeps its outgoing dial refuses the peer's SYN, one that keeps
// the incoming dial marks it the winner, and one that cannot order leaves both to the hello.
ECrossingDial Kept(const std::optional<EUtpSimultaneousOpenDecision> &atSyn,
	bool ownDialLives,
	bool peerDialLives,
	const SCrossingSide &self,
	const SCrossingSide &peer,
	ECrossingDial own,
	ECrossingDial theirs)
{
	if (!ownDialLives || !peerDialLives) {
		return ownDialLives ? own : (peerDialLives ? theirs : ECrossingDial::None);
	}
	if (atSyn == EUtpSimultaneousOpenDecision::KeepIncoming) {
		return theirs;
	}
	// Our hello answer meets the peer's dial, which its hello attached first.
	return DecideHelloAttachment(false, true, true, true, self.hash.data(), peer.hash.data()).keepFound
		       ? theirs
		       : own;
}

std::pair<ECrossingDial, ECrossingDial> Cross(const SCrossingSide &a, const SCrossingSide &b)
{
	const std::optional<EUtpSimultaneousOpenDecision> atA = SettleAtSyn(a, b);
	const std::optional<EUtpSimultaneousOpenDecision> atB = SettleAtSyn(b, a);
	const bool aDialLives = atB != EUtpSimultaneousOpenDecision::KeepOutgoing;
	const bool bDialLives = atA != EUtpSimultaneousOpenDecision::KeepOutgoing;
	return { Kept(atA, aDialLives, bDialLives, a, b, ECrossingDial::A, ECrossingDial::B),
		Kept(atB, bDialLives, aDialLives, b, a, ECrossingDial::B, ECrossingDial::A) };
}

// Every hash order, with A's address lower or higher than B's.
void CheckOneSideKnowsItsPort(std::uint32_t aIp, std::uint32_t bIp)
{
	const std::array<uint8_t, 16> low{ 0x10 };
	const std::array<uint8_t, 16> high{ 0x20 };
	for (const bool aHashLower : { true, false }) {
		const SCrossingSide a{ aIp, 4672, true, false, aHashLower ? low : high };
		const SCrossingSide b{ bIp, 51000, true, true, aHashLower ? high : low };
		const auto kept = Cross(a, b);
		ASSERT_TRUE(kept.first != ECrossingDial::None);
		ASSERT_TRUE(kept.first == kept.second);
		const auto mirrored = Cross(b, a);
		ASSERT_TRUE(mirrored.first != ECrossingDial::None);
		ASSERT_TRUE(mirrored.first == mirrored.second);
	}
}
} // namespace

// 192.0.2.1 and 198.51.100.1, network order.
TEST(UtpDialPolicy, ASideWithoutItsPortOrdersByAddressAsThePeerDoes)
{
	CheckOneSideKnowsItsPort(0x010200c0, 0x016433c6);
}

TEST(UtpDialPolicy, ASideWithoutItsPortAndTheHigherAddressStillAgrees)
{
	CheckOneSideKnowsItsPort(0x016433c6, 0x010200c0);
}

TEST(UtpDialPolicy, EqualAddressesWithoutOurPortLeaveItToTheHello)
{
	const std::array<uint8_t, 16> low{ 0x10 };
	const std::array<uint8_t, 16> high{ 0x20 };
	for (const bool aHashLower : { true, false }) {
		const SCrossingSide a{ 0x010200c0, 4672, true, false, aHashLower ? low : high };
		const SCrossingSide b{ 0x010200c0, 4673, true, false, aHashLower ? high : low };
		ASSERT_FALSE(SettleAtSyn(a, b).has_value());
		ASSERT_FALSE(SettleAtSyn(b, a).has_value());
		const auto kept = Cross(a, b);
		ASSERT_TRUE(kept.first != ECrossingDial::None);
		ASSERT_TRUE(kept.first == kept.second);
	}
}

TEST(UtpDialPolicy, AnUnknownAddressLeavesItToTheHello)
{
	const std::array<uint8_t, 16> low{ 0x10 };
	const std::array<uint8_t, 16> high{ 0x20 };
	for (const bool aHashLower : { true, false }) {
		const SCrossingSide a{ 0x010200c0, 4672, false, false, aHashLower ? low : high };
		const SCrossingSide b{ 0x016433c6, 4673, false, false, aHashLower ? high : low };
		ASSERT_FALSE(SettleAtSyn(a, b).has_value());
		ASSERT_FALSE(SettleAtSyn(b, a).has_value());
		const auto kept = Cross(a, b);
		ASSERT_TRUE(kept.first != ECrossingDial::None);
		ASSERT_TRUE(kept.first == kept.second);
	}
}

TEST(UtpDialPolicy, TwoObserversTellHowOurNatMapsUdp)
{
	ASSERT_TRUE(CompareUdpPortObservers(4672, 4672, false) == EUdpMappingEvidence::OnePort);
	ASSERT_TRUE(CompareUdpPortObservers(4672, 51000, false) == EUdpMappingEvidence::PortPerDestination);
	// Kad's own nodes saw different ports: no server report is needed.
	ASSERT_TRUE(CompareUdpPortObservers(0, 0, true) == EUdpMappingEvidence::PortPerDestination);
	ASSERT_TRUE(CompareUdpPortObservers(0, 4672, false) == EUdpMappingEvidence::Unknown);
	ASSERT_TRUE(CompareUdpPortObservers(4672, 0, false) == EUdpMappingEvidence::Unknown);
}

TEST(UtpDialPolicy, TheServerSeenPortStandsInForKad)
{
	ASSERT_EQUALS((int)4672,
		(int)ExternalUdpPortForPeers(4672, 51000, EUdpMappingEvidence::PortPerDestination));
	ASSERT_EQUALS((int)51000, (int)ExternalUdpPortForPeers(0, 51000, EUdpMappingEvidence::Unknown));
	ASSERT_EQUALS(
		(int)0, (int)ExternalUdpPortForPeers(0, 51000, EUdpMappingEvidence::PortPerDestination));
	ASSERT_EQUALS((int)0, (int)ExternalUdpPortForPeers(0, 0, EUdpMappingEvidence::Unknown));
	// So the incoming SYN is decided at once, as eMuleAI decides it.
	ASSERT_TRUE(CanRejectIncomingUtpSynForSimultaneousOpen(
		ExternalUdpPortForPeers(0, 51000, EUdpMappingEvidence::Unknown)));
}

TEST(UtpDialPolicy, TheServerSeenPortExpires)
{
	ServerSeenUdpPort seen;
	ASSERT_EQUALS((int)0, (int)seen.Current(1000));
	seen.Note(51000, 1000);
	ASSERT_EQUALS((int)51000, (int)seen.Current(1000 + kServerSeenUdpPortTtlMs - 1));
	ASSERT_EQUALS((int)0, (int)seen.Current(1000 + kServerSeenUdpPortTtlMs));
	// A clock behind the report gives nothing.
	ASSERT_EQUALS((int)0, (int)seen.Current(999));
	seen.Note(51000, 2000);
	seen.Note(0, 2000);
	ASSERT_EQUALS((int)0, (int)seen.Current(2000));
}

TEST(UtpDialPolicy, TranslationRefusesEndpointCollisions)
{
	ASSERT_TRUE(CanInstallUtpPortTranslation(false, false));
	ASSERT_FALSE(CanInstallUtpPortTranslation(true, false));
	ASSERT_FALSE(CanInstallUtpPortTranslation(false, true));
	ASSERT_FALSE(CanInstallUtpPortTranslation(true, true));
}

TEST(UtpDialPolicy, HelloAttachmentHonorsOnlyTheVerifiedSynWinnerToken)
{
	const uint8_t localHash[16] = { 0 };
	const uint8_t peerHash[16] = { 1 };

	const SHelloAttachmentDecision synWinner =
		DecideHelloAttachment(true, false, true, true, localHash, peerHash);
	ASSERT_FALSE(synWinner.keepFound);
	ASSERT_TRUE(synWinner.socketSwap);

	const SHelloAttachmentDecision differentHelloPeer =
		DecideHelloAttachment(false, false, true, true, localHash, peerHash);
	ASSERT_TRUE(differentHelloPeer.keepFound);
	ASSERT_FALSE(differentHelloPeer.socketSwap);

	const SHelloAttachmentDecision withoutPeerHash =
		DecideHelloAttachment(false, false, true, false, localHash, nullptr);
	ASSERT_TRUE(withoutPeerHash.keepFound);
	ASSERT_FALSE(withoutPeerHash.socketSwap);
}

// Our uTP dial fell back from QUIC and the peer has no uTP; its QUIC stream brings the hello.
TEST(UtpDialPolicy, HelloAttachmentDropsAFoundDialStillInItsHandshake)
{
	const uint8_t localHash[16] = { 0 };
	const uint8_t peerHash[16] = { 1 };

	const SHelloAttachmentDecision unconnected =
		DecideHelloAttachment(false, false, false, true, localHash, peerHash);
	ASSERT_FALSE(unconnected.keepFound);
	ASSERT_TRUE(unconnected.socketSwap);

	const SHelloAttachmentDecision connected =
		DecideHelloAttachment(false, false, true, true, localHash, peerHash);
	ASSERT_TRUE(connected.keepFound);
	ASSERT_FALSE(connected.socketSwap);

	const SHelloAttachmentDecision withoutPeerHash =
		DecideHelloAttachment(false, false, false, false, localHash, nullptr);
	ASSERT_TRUE(withoutPeerHash.keepFound);
	ASSERT_FALSE(withoutPeerHash.socketSwap);
}

// QUIC never sets the incoming-syn winner (its only writer is the uTP libutp callback), so a
// crossed QUIC dial has no SYN arbitration and resolves here, with incomingSynWinnerMatches=false.
// foundInbound=true: the accepted peer stream was found first and our own dial's hello arrives
// second; false: the mirror. The hash order, not the timing, says which stream is kept.
// Every row also runs the peer's mirror call (hashes swapped, foundInbound flipped): with unequal
// hashes both ends must keep the same dial, as Cross() in this file pins for uTP.
TEST(UtpDialPolicy, HelloAttachmentWithoutASynWinnerKeepsByHashOrder)
{
	const uint8_t lowHash[16] = { 0 };
	const uint8_t highHash[16] = { 1 };
	// Which dial this side keeps: its own, or the peer's. One end's own dial is the other end's
	// peer dial, so both ends keep the same physical dial exactly when the two answers differ.
	const auto keepsOwnDial = [](const SHelloAttachmentDecision &decision, bool foundInbound) {
		return decision.keepFound ? !foundInbound : foundInbound;
	};

	// Our own dial found, still connected, and our hash above the peer's: the dial loses.
	const SHelloAttachmentDecision dialLoses =
		DecideHelloAttachment(false, false, true, true, highHash, lowHash);
	ASSERT_FALSE(dialLoses.keepFound);
	ASSERT_TRUE(dialLoses.socketSwap);
	{
		const SHelloAttachmentDecision peer =
			DecideHelloAttachment(false, true, true, true, lowHash, highHash);
		ASSERT_TRUE(keepsOwnDial(dialLoses, false) != keepsOwnDial(peer, true));
	}

	// The accepted peer stream found, still connected, and our hash below the peer's: it loses.
	const SHelloAttachmentDecision acceptedLoses =
		DecideHelloAttachment(false, true, true, true, lowHash, highHash);
	ASSERT_FALSE(acceptedLoses.keepFound);
	ASSERT_TRUE(acceptedLoses.socketSwap);
	{
		const SHelloAttachmentDecision peer =
			DecideHelloAttachment(false, false, true, true, highHash, lowHash);
		ASSERT_TRUE(keepsOwnDial(acceptedLoses, true) != keepsOwnDial(peer, false));
	}

	// The accepted peer stream found, and our hash above the peer's: it is kept.
	const SHelloAttachmentDecision acceptedKept =
		DecideHelloAttachment(false, true, true, true, highHash, lowHash);
	ASSERT_TRUE(acceptedKept.keepFound);
	ASSERT_FALSE(acceptedKept.socketSwap);
	{
		const SHelloAttachmentDecision peer =
			DecideHelloAttachment(false, false, true, true, lowHash, highHash);
		ASSERT_TRUE(keepsOwnDial(acceptedKept, true) != keepsOwnDial(peer, false));
	}

	// Equal hashes: the order cannot break the tie, so the found stream is kept when it is the
	// dial and swapped when it is the accepted stream. The two ends do NOT agree there: each
	// keeps its own dial, so the ends carry different streams. Only a cloned hash or a self-dial
	// reaches it.
	const SHelloAttachmentDecision tiedDial =
		DecideHelloAttachment(false, false, true, true, lowHash, lowHash);
	ASSERT_TRUE(tiedDial.keepFound);
	ASSERT_FALSE(tiedDial.socketSwap);
	{
		const SHelloAttachmentDecision peer =
			DecideHelloAttachment(false, true, true, true, lowHash, lowHash);
		ASSERT_FALSE(keepsOwnDial(tiedDial, false) != keepsOwnDial(peer, true));
	}

	const SHelloAttachmentDecision tiedAccepted =
		DecideHelloAttachment(false, true, true, true, lowHash, lowHash);
	ASSERT_FALSE(tiedAccepted.keepFound);
	ASSERT_TRUE(tiedAccepted.socketSwap);
	{
		const SHelloAttachmentDecision peer =
			DecideHelloAttachment(false, false, true, true, lowHash, lowHash);
		ASSERT_FALSE(keepsOwnDial(tiedAccepted, true) != keepsOwnDial(peer, false));
	}
}

TEST(UtpDialPolicy, HelloAttachmentSwapsToVerifiedWinnerAndRecoversFileRequest)
{
	const uint8_t localHash[16] = { 0 };
	const uint8_t peerHash[16] = { 1 };
	const SHelloAttachmentDecision decision =
		DecideHelloAttachment(true, false, true, true, localHash, peerHash);
	bool fileRequestLost = false;
	bool outgoingAlive = true;
	bool incomingAttached = false;
	int sequence = 0;

	const bool swapped = ApplyHelloSocketSwap(
		decision,
		true,
		[&]() {
			ASSERT_EQUALS(0, sequence);
			sequence = 1;
			fileRequestLost = true;
		},
		[&]() {
			ASSERT_EQUALS(1, sequence);
			sequence = 2;
			outgoingAlive = false;
		},
		[&]() {
			ASSERT_EQUALS(2, sequence);
			sequence = 3;
			incomingAttached = true;
		});

	ASSERT_TRUE(swapped);
	ASSERT_FALSE(outgoingAlive);
	ASSERT_TRUE(incomingAttached);
	ASSERT_TRUE(fileRequestLost);
	ASSERT_EQUALS(3, sequence);
	int requestsSent = 0;
	if (ConsumeUtpFileRequestRetry(fileRequestLost, true)) {
		++requestsSent;
	}
	ASSERT_EQUALS(1, requestsSent);
	ASSERT_FALSE(fileRequestLost);
}

TEST(UtpDialPolicy, IncomingWinnerTokenIsConsumedOnlyByOneVerifiedHello)
{
	SUtpIncomingSynWinner winner;
	winner.Select(91);
	ASSERT_FALSE(winner.Consume(92));
	ASSERT_FALSE(winner.Consume(91));

	winner.Select(91);
	ASSERT_TRUE(winner.Consume(91));
	ASSERT_FALSE(winner.Consume(91));

	winner.Select(91);
	ASSERT_EQUALS((uint32_t)91, winner.Take());
	ASSERT_EQUALS((uint32_t)0, winner.Take());
}

TEST(UtpDialPolicy, HelloSocketSwapRetriesFileRequestOnSurvivingConnection)
{
	bool fileRequestLost = true;
	int requestsSent = 0;
	ASSERT_TRUE(RetryFileRequestAfterUtpSocketSwap(fileRequestLost, true, [&]() { ++requestsSent; }));
	ASSERT_EQUALS(1, requestsSent);
	ASSERT_FALSE(fileRequestLost);
	ASSERT_FALSE(RetryFileRequestAfterUtpSocketSwap(fileRequestLost, true, [&]() { ++requestsSent; }));
	ASSERT_EQUALS(1, requestsSent);
}

TEST(UtpDialPolicy, SimultaneousOpenUsesHashesOnlyWhenEndpointsCannotOrder)
{
	const SUtpEndpoint endpoint{ { 192, 0, 2, 1 }, 4672 };
	const uint8_t lowerHash[16] = { 0 };
	const uint8_t higherHash[16] = { 1 };
	const std::optional<SUtpEndpoint> unavailable;

	ASSERT_TRUE(DecideUtpSimultaneousOpen(unavailable, endpoint, lowerHash, true, higherHash, true) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
	ASSERT_TRUE(DecideUtpSimultaneousOpen(unavailable, endpoint, higherHash, true, lowerHash, true) ==
		    EUtpSimultaneousOpenDecision::KeepIncoming);
	ASSERT_TRUE(DecideUtpSimultaneousOpen(endpoint, endpoint, lowerHash, true, higherHash, true) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
}

TEST(UtpDialPolicy, SimultaneousOpenRejectsWhenNoDeterministicOrderExists)
{
	const uint8_t equalHash[16] = { 1 };
	const std::optional<SUtpEndpoint> unavailable;

	ASSERT_TRUE(DecideUtpSimultaneousOpen(unavailable, unavailable, nullptr, false, nullptr, false) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
	ASSERT_TRUE(DecideUtpSimultaneousOpen(unavailable, unavailable, equalHash, true, equalHash, true) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
	ASSERT_TRUE(DecideUtpSimultaneousOpen(unavailable, unavailable, equalHash, false, equalHash, false) ==
		    EUtpSimultaneousOpenDecision::KeepOutgoing);
}

// A peer owed obfuscation is kept on TCP rather than dialled in the clear: the
// stream handshake does not run over a transport, so the frames are the only
// thing that could carry it.
TEST(UtpDialPolicy, ObfuscationOwedButUnavailableStaysOnTcp)
{
	SUtpDialFacts facts = EligibleLowIdFacts();
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::TryUtp);
	facts.obfuscationSatisfied = false;
	ASSERT_TRUE(DecideUtpDial(facts) == EUtpDialDecision::PreserveLegacy);
}

// Characterisation: both already refused `::` through IsUsable(), before the fixup as after it.
TEST(UtpDialPolicy, TheUnspecifiedIPv6IsNeverASynOrRepointCandidate)
{
	const PeerAddressing::PeerIp unspecified{ CNetworkAddress::AnyIPv6() };
	const std::vector<SUtpRemapCandidate> candidates{ { unspecified, 4672, 100, true, true, true } };
	ASSERT_TRUE(FindUniqueUtpSynCandidate(candidates, unspecified, 4672, 200).status ==
		    EUtpSynCandidateStatus::None);

	const std::vector<SUtpConnectedStream> streams{ { unspecified, 4672, true } };
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, unspecified, 4673).has_value());
}

TEST(UtpDialPolicy, RemapRequiresOneLiveExpectedPeerDuringTheHandshake)
{
	constexpr std::uint32_t ip = 0x0100007F;
	std::vector<SUtpRemapCandidate> candidates{ { ip, 4672, 100, true, true, true } };

	const auto lowerBoundary = FindUniqueUtpPortRemapCandidate(candidates, ip, 4160, 30'099);
	ASSERT_TRUE(lowerBoundary.has_value());
	ASSERT_EQUALS((std::size_t)0, *lowerBoundary);
	const auto upperBoundary = FindUniqueUtpPortRemapCandidate(candidates, ip, 5184, 30'099);
	ASSERT_TRUE(upperBoundary.has_value());
	ASSERT_EQUALS((std::size_t)0, *upperBoundary);
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 5185, 30'099).has_value());
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 4160, 30'100).has_value());
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip + 1, 4160, 30'099).has_value());
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 4672, 30'099).has_value());

	candidates.push_back({ ip, 5000, 100, true, true, true });
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 4800, 30'099).has_value());
	candidates.pop_back();
	candidates[0].handshakePending = false;
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 4160, 30'099).has_value());
	candidates[0].handshakePending = true;
	candidates[0].remapAllowed = false;
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 4160, 30'099).has_value());
	candidates[0].remapAllowed = true;
	candidates[0].registeredAtMs = 30'200;
	ASSERT_FALSE(FindUniqueUtpPortRemapCandidate(candidates, ip, 4160, 30'099).has_value());
}

TEST(UtpDialPolicy, IncomingSynFindsOnlyOneLiveOutboundHandshake)
{
	constexpr std::uint32_t ip = 0x0100007F;
	std::vector<SUtpRemapCandidate> candidates{ { ip, 4672, 100, true, false, true } };

	const auto exact = FindUniqueUtpSynCandidate(candidates, ip, 4672, 100);
	ASSERT_TRUE(exact.status == EUtpSynCandidateStatus::Unique);
	ASSERT_EQUALS((std::size_t)0, exact.index);

	candidates[0].remapAllowed = true;
	const auto changedPort = FindUniqueUtpSynCandidate(candidates, ip, 4160, 30'099);
	ASSERT_TRUE(changedPort.status == EUtpSynCandidateStatus::Unique);
	ASSERT_EQUALS((std::size_t)0, changedPort.index);
	ASSERT_TRUE(FindUniqueUtpSynCandidate(candidates, ip, 4160, 30'100).status ==
		    EUtpSynCandidateStatus::None);
	ASSERT_TRUE(FindUniqueUtpSynCandidate(candidates, ip + 1, 4160, 30'099).status ==
		    EUtpSynCandidateStatus::None);

	candidates[0].outbound = false;
	ASSERT_TRUE(
		FindUniqueUtpSynCandidate(candidates, ip, 4672, 100).status == EUtpSynCandidateStatus::None);
	candidates[0].outbound = true;
	candidates.push_back({ ip, 5000, 100, true, true, true });
	ASSERT_TRUE(FindUniqueUtpSynCandidate(candidates, ip, 4800, 30'099).status ==
		    EUtpSynCandidateStatus::Ambiguous);
}

TEST(UtpDialPolicy, RepointIsABoundedChangeOfAnExistingPort)
{
	// Both edges of the window are inside it, one port past them is not.
	ASSERT_TRUE(IsUtpPortRepointOf(4673, 4672));
	ASSERT_TRUE(IsUtpPortRepointOf(4672 + kUtpPortRemapWindow, 4672));
	ASSERT_TRUE(IsUtpPortRepointOf(4672 - kUtpPortRemapWindow, 4672));
	ASSERT_FALSE(IsUtpPortRepointOf(4672 + kUtpPortRemapWindow + 1, 4672));
	ASSERT_FALSE(IsUtpPortRepointOf(4672 - kUtpPortRemapWindow - 1, 4672));

	// The same port is the tuple we already hold, and a zero port is no endpoint at all.
	ASSERT_FALSE(IsUtpPortRepointOf(4672, 4672));
	ASSERT_FALSE(IsUtpPortRepointOf(0, 4672));
	ASSERT_FALSE(IsUtpPortRepointOf(4672, 0));
	ASSERT_FALSE(IsUtpPortRepointOf(0, 0));
}

TEST(UtpDialPolicy, RepointNeedsExactlyOneConnectedStreamOnThatAddress)
{
	constexpr std::uint32_t ip = 0x0100007F;
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(std::vector<SUtpConnectedStream>{}, ip, 4160).has_value());

	std::vector<SUtpConnectedStream> streams{ { ip, 4672, true } };
	const auto unique = FindUniqueUtpRepointCandidate(streams, ip, 4160);
	ASSERT_TRUE(unique.has_value());
	ASSERT_EQUALS((std::size_t)0, *unique);

	// A stream that is not connected is no candidate, and neither is another address.
	streams[0].connected = false;
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, ip, 4160).has_value());
	streams[0].connected = true;
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, ip + 1, 4160).has_value());
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, ip, 4672).has_value());

	// Two streams within the window are a guess, so they fail closed; 4160 is within reach of
	// 4672 only, which makes that one unique again.
	streams.push_back({ ip, 5000, true });
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, ip, 4800).has_value());
	const auto bounded = FindUniqueUtpRepointCandidate(streams, ip, 4160);
	ASSERT_TRUE(bounded.has_value());
	ASSERT_EQUALS((std::size_t)0, *bounded);
	// The same endpoint twice is ambiguous even before the window is consulted.
	streams[1].port = 4672;
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, ip, 4160).has_value());
}

TEST(UtpDialPolicy, RepointLimiterAllowsOneMovePerStreamPerWindow)
{
	CNatPortMoveLimiter limiter;
	constexpr std::uint64_t stream = 7;
	ASSERT_TRUE(limiter.TryAdmit(stream, 1'000));
	ASSERT_FALSE(limiter.TryAdmit(stream, 1'000));
	ASSERT_FALSE(limiter.TryAdmit(stream, 1'000 + CNatPortMoveLimiter::WindowMs - 1));

	// The budget is per stream: another one still has its own.
	ASSERT_TRUE(limiter.TryAdmit(8, 1'000));
}

TEST(UtpDialPolicy, RepointLimiterRefillsOnceTheWindowPasses)
{
	CNatPortMoveLimiter limiter;
	constexpr std::uint64_t stream = 3;
	ASSERT_TRUE(limiter.TryAdmit(stream, 1'000));
	ASSERT_FALSE(limiter.TryAdmit(stream, 1'000 + CNatPortMoveLimiter::WindowMs - 1));
	ASSERT_TRUE(limiter.TryAdmit(stream, 1'000 + CNatPortMoveLimiter::WindowMs));
}

TEST(UtpDialPolicy, RepointLimiterFailsClosedWhenItsTableIsFull)
{
	CNatPortMoveLimiter limiter;
	for (std::uint64_t stream = 0; stream < CNatPortMoveLimiter::MaxStreams; ++stream) {
		ASSERT_TRUE(limiter.TryAdmit(stream, 1'000));
	}
	// A stream with budget left is still refused: a live record is never evicted for it.
	ASSERT_FALSE(limiter.TryAdmit(100, 1'000));
	ASSERT_TRUE(limiter.TryAdmit(100, 1'000 + CNatPortMoveLimiter::WindowMs));
}

TEST(UtpDialPolicy, ARandomValueNeverGivesASeedOf65535)
{
	ASSERT_EQUALS(0xfffeu, UtpAvoidSeed65535(0xffff));
	ASSERT_EQUALS(0x1234fffeu, UtpAvoidSeed65535(0x1234ffff));
	ASSERT_EQUALS(0xfffffffeu, UtpAvoidSeed65535(0xffffffff));
	// Every other value is passed through untouched.
	ASSERT_EQUALS(0u, UtpAvoidSeed65535(0));
	ASSERT_EQUALS(0xfffeu, UtpAvoidSeed65535(0xfffe));
	ASSERT_EQUALS(0xffff0000u, UtpAvoidSeed65535(0xffff0000));
}

TEST(UtpDialPolicy, MoveNeedsThePeersConnectionIdAndAWitnessedStream)
{
	// A stream whose peer said connId 0x1234, seq 100, ack 98, and to which we last sent seq 104.
	const SUtpPeerStreamFacts facts{ true, 0x1234, 100, 98, 104 };
	const SUtpMoveHeader matching{ kUtpTypeState, 0x1234, 101, 100 };
	ASSERT_TRUE(DecideUtpMove(matching, facts) == EUtpMoveVerdict::Move);

	SUtpMoveHeader wrongConnection = matching;
	wrongConnection.connectionId = 0x1235;
	ASSERT_TRUE(DecideUtpMove(wrongConnection, facts) == EUtpMoveVerdict::Refuse);
	wrongConnection.connectionId = 0;
	ASSERT_TRUE(DecideUtpMove(wrongConnection, facts) == EUtpMoveVerdict::Refuse);

	// 0 is a real id (a stream we dial with a seed of 0), so a stream that uses it still moves.
	const SUtpPeerStreamFacts zeroFacts{ true, 0, 100, 98, 104 };
	const SUtpMoveHeader zeroMatching{ kUtpTypeState, 0, 101, 100 };
	ASSERT_TRUE(DecideUtpMove(zeroMatching, zeroFacts) == EUtpMoveVerdict::Move);

	// Nothing witnessed on the stream means nothing to hold the frame to.
	SUtpPeerStreamFacts unknown = facts;
	unknown.known = false;
	ASSERT_TRUE(DecideUtpMove(matching, unknown) == EUtpMoveVerdict::Refuse);
}

TEST(UtpDialPolicy, MoveAdmitsAckOnlyKeepaliveAndOutOfOrderResends)
{
	// The peer's last frame used sequence number 1'000, so 1'001 is the number its next data frame
	// will carry and the one an ack-only ST_STATE carries today (utp_internal.cpp:782).
	const SUtpPeerStreamFacts facts{ true, 0x1234, 1'001, 98, 104 };
	SUtpMoveHeader header{ kUtpTypeState, 0x1234, 1'001, 100 };

	// Zero apart is ordinary: a download-only peer only ever sends ST_STATE, so its sequence number
	// never moves. A keepalive repeats the same one.
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);
	header.sequenceNumber = 1'001 + kUtpMoveSeqWindow;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);

	// Behind is admitted too, because that is what recovers a stalled bulk transfer: a peer whose
	// send window is full resends its OLDEST unacked packet, which sits behind the highest number we
	// have seen. libutp measures the same distance and accepts it (:1894-1907).
	header.sequenceNumber = 1'001 - kUtpMoveSeqWindow;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);
	header.sequenceNumber = 1'000;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);

	// One past either end of the window is not in flight and is refused.
	header.sequenceNumber = 1'001 + kUtpMoveSeqWindow + 1;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Refuse);
	header.sequenceNumber = 1'001 - kUtpMoveSeqWindow - 1;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Refuse);

	// Counting is modulo 2^16, so both directions hold across the wrap.
	ASSERT_EQUALS((std::uint16_t)2, UtpSeqDistance(1, 65'535));
	ASSERT_EQUALS((std::uint16_t)2, UtpSeqDistance(65'535, 1));
	ASSERT_EQUALS((std::uint16_t)0, UtpSeqDistance(7, 7));
	const SUtpPeerStreamFacts wrapped{ true, 0x1234, 65'535, 98, 104 };
	const SUtpMoveHeader newer{ kUtpTypeState, 0x1234, 1, 100 };
	ASSERT_TRUE(DecideUtpMove(newer, wrapped) == EUtpMoveVerdict::Move);
	const SUtpMoveHeader sameAcrossTheWrap{ kUtpTypeState, 0x1234, 65'535, 100 };
	ASSERT_TRUE(DecideUtpMove(sameAcrossTheWrap, wrapped) == EUtpMoveVerdict::Move);
	const SUtpMoveHeader olderAcrossTheWrap{ kUtpTypeState, 0x1234, 65'530, 100 };
	ASSERT_TRUE(DecideUtpMove(olderAcrossTheWrap, wrapped) == EUtpMoveVerdict::Move);
	const SUtpMoveHeader tooOldAcrossTheWrap{
		kUtpTypeState, 0x1234, 65'535 - kUtpMoveSeqWindow - 1, 100
	};
	ASSERT_TRUE(DecideUtpMove(tooOldAcrossTheWrap, wrapped) == EUtpMoveVerdict::Refuse);
}

TEST(UtpDialPolicy, MoveNeedsAnAckFromOneBelowThePeersLastUpToOurLastSend)
{
	// The peer last acknowledged 98 and we last sent 104.
	const SUtpPeerStreamFacts facts{ true, 0x1234, 101, 98, 104 };
	SUtpMoveHeader header{ kUtpTypeState, 0x1234, 101, 104 };

	// The upper end, then the peer's own last ack, then the one below it a keepalive carries
	// (utp_internal.cpp:833-843).
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);
	header.acknowledgeNumber = 98;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);
	header.acknowledgeNumber = 97;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);

	// Further back than a keepalive ever goes, and past anything we sent.
	header.acknowledgeNumber = 96;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Refuse);
	header.acknowledgeNumber = 105;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Refuse);

	// Facts that would mean the peer acknowledged more than we sent fail closed.
	SUtpPeerStreamFacts stale = facts;
	stale.peerAcknowledgeNumber = 104 - kUtpMoveAckSpanLimit - 1;
	header.acknowledgeNumber = 104;
	ASSERT_TRUE(DecideUtpMove(header, stale) == EUtpMoveVerdict::Refuse);

	// The range is modular, so a stream can move while its numbers sit either side of the wrap.
	const SUtpPeerStreamFacts wrapped{ true, 0x1234, 101, 0, 3 };
	SUtpMoveHeader aroundTheWrap{ kUtpTypeState, 0x1234, 101, 0 };
	ASSERT_TRUE(DecideUtpMove(aroundTheWrap, wrapped) == EUtpMoveVerdict::Move);
	aroundTheWrap.acknowledgeNumber = 3;
	ASSERT_TRUE(DecideUtpMove(aroundTheWrap, wrapped) == EUtpMoveVerdict::Move);
	// 65'535 is the peer's last ack minus one across the wrap, so it is still admissible.
	aroundTheWrap.acknowledgeNumber = 65'535;
	ASSERT_TRUE(DecideUtpMove(aroundTheWrap, wrapped) == EUtpMoveVerdict::Move);
	aroundTheWrap.acknowledgeNumber = 65'534;
	ASSERT_TRUE(DecideUtpMove(aroundTheWrap, wrapped) == EUtpMoveVerdict::Refuse);
	aroundTheWrap.acknowledgeNumber = 4;
	ASSERT_TRUE(DecideUtpMove(aroundTheWrap, wrapped) == EUtpMoveVerdict::Refuse);
}

TEST(UtpDialPolicy, AMoveNeverReturnsToThePortTheStreamLeftUntilThatRefusalExpires)
{
	const std::uint64_t nowMs = 1'000;
	ASSERT_FALSE(IsUtpAbandonedPort(4672, 0, 0, nowMs));
	ASSERT_TRUE(IsUtpAbandonedPort(4672, 4672, nowMs, nowMs));
	ASSERT_TRUE(IsUtpAbandonedPort(4672, 4672, nowMs, nowMs + CNatPortMoveLimiter::WindowMs - 1));
	ASSERT_FALSE(IsUtpAbandonedPort(4673, 4672, nowMs, nowMs));

	// A port-preserving NAT can hand the old port back, so the refusal ends with the move window.
	ASSERT_FALSE(IsUtpAbandonedPort(4672, 4672, nowMs, nowMs + CNatPortMoveLimiter::WindowMs));
}

TEST(UtpDialPolicy, AResendNeverLowersTheLastSentNumber)
{
	ASSERT_TRUE(IsUtpSeqAhead(101, 100));
	ASSERT_TRUE(IsUtpSeqAhead(1, 65'535)); // across the wrap

	// A resend carries an older number: it must not drag the record backwards, or the ack that
	// arrives for the newer frame would fall outside the range.
	ASSERT_FALSE(IsUtpSeqAhead(99, 100));
	ASSERT_FALSE(IsUtpSeqAhead(100, 100));
	ASSERT_FALSE(IsUtpSeqAhead(65'535, 1));
}

// libutp's keep-alive interval (KEEPALIVE_INTERVAL, utp_internal.cpp).
constexpr std::uint64_t kLibutpKeepAliveMs = 29'000;

TEST(UtpDialPolicy, AStreamEndsOnlyAfterItsPeerWasSilentForTheWholeWindow)
{
	// Never heard: libutp's own handshake timeout owns such a stream.
	ASSERT_FALSE(IsUtpStreamSilent(false, 0, 10 * kUtpSilentStreamMs));
	ASSERT_FALSE(IsUtpStreamSilent(true, 10'000, 10'000 + kUtpSilentStreamMs - 1));
	ASSERT_TRUE(IsUtpStreamSilent(true, 10'000, 10'000 + kUtpSilentStreamMs));
	// A clock that steps back never ends a stream.
	ASSERT_FALSE(IsUtpStreamSilent(true, 10'000, 9'000));
	// One lost keep-alive never ends a live stream, and a dead download ends before its timeout,
	// while the source is still downloading.
	ASSERT_TRUE(kUtpSilentStreamMs > 2 * kLibutpKeepAliveMs);
	ASSERT_TRUE(kUtpSilentStreamMs < static_cast<std::uint64_t>(DOWNLOADTIMEOUT));
}

TEST(UtpDialPolicy, ProbeFiresOnlyForAFreshlySilentReceiver)
{
	SUtpProbeFacts facts;
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 10'000)); // never received data

	facts.receivedData = true;
	facts.lastDataReceivedMs = 10'000;
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 10'000));
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 10'000 + kUtpProbeIdleMs - 1));
	ASSERT_TRUE(ShouldProbeIdleStream(facts, 10'000 + kUtpProbeIdleMs));
	ASSERT_TRUE(ShouldProbeIdleStream(facts, 10'000 + kUtpProbeFreshMs - 1));
	// Too stale: the sender has already given up, so a probe would only talk to itself.
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 10'000 + kUtpProbeFreshMs));

	// The uploader also receives data, and its own sends are what keep it quiet.
	facts.sentData = true;
	facts.lastDataSentMs = 12'000;
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 12'500));
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 12'000 + kUtpProbeIdleMs - 1));
	ASSERT_TRUE(ShouldProbeIdleStream(facts, 12'000 + kUtpProbeIdleMs));

	// One probe per idle window.
	facts.sentData = false;
	facts.probed = true;
	facts.lastProbeMs = 13'000;
	ASSERT_FALSE(ShouldProbeIdleStream(facts, 13'000 + kUtpProbeIdleMs - 1));
	ASSERT_TRUE(ShouldProbeIdleStream(facts, 13'000 + kUtpProbeIdleMs));
}

TEST(UtpDialPolicy, MoveRefusesResetAndSynWhileTheOwnTupleIsNeverAStepCompetitor)
{
	const SUtpPeerStreamFacts facts{ true, 0x1234, 100, 98, 104 };
	SUtpMoveHeader header{ kUtpTypeState, 0x1234, 101, 100 };

	// libutp acts on a reset from its connection id alone (utp_internal.cpp:2866-2887) and a SYN
	// asks for a new connection: neither may be mapped onto a live stream.
	header.type = kUtpTypeReset;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Refuse);
	header.type = kUtpTypeSyn;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Refuse);
	header.type = 0;
	ASSERT_TRUE(DecideUtpMove(header, facts) == EUtpMoveVerdict::Move);

	// A frame on the socket's own tuple is never a move: the port does not change, so the adapter
	// hands it to libutp untouched and libutp's own handling of a reset still applies there.
	constexpr std::uint32_t ip = 0x0100007F;
	std::vector<SUtpConnectedStream> streams{ { ip, 4672, true } };
	ASSERT_FALSE(IsUtpPortRepointOf(4672, 4672));
	ASSERT_FALSE(FindUniqueUtpRepointCandidate(streams, ip, 4672).has_value());
}

TEST(UtpDialPolicy, AResetMustAnswerAPacketWeSent)
{
	SUtpMoveHeader reset;
	reset.type = kUtpTypeReset;
	// libutp echoes the seq_nr of the frame it could not match.
	reset.acknowledgeNumber = 500;
	ASSERT_TRUE(IsPlausibleUtpReset(reset, true, 500));
	ASSERT_TRUE(IsPlausibleUtpReset(reset, true, static_cast<uint16_t>(500 + kUtpResetAckSpan - 1)));
	ASSERT_FALSE(IsPlausibleUtpReset(reset, true, static_cast<uint16_t>(500 + kUtpResetAckSpan)));
	// Ahead of anything we sent.
	ASSERT_FALSE(IsPlausibleUtpReset(reset, true, 499));
	// Modular across the wrap.
	reset.acknowledgeNumber = 65530;
	ASSERT_TRUE(IsPlausibleUtpReset(reset, true, 10));
	// Nothing sent to that endpoint: nothing to answer.
	ASSERT_FALSE(IsPlausibleUtpReset(reset, false, 65530));
}

TEST(UtpDialPolicy, AHalfOpenStreamExpiresAtItsLimit)
{
	ASSERT_FALSE(IsUtpHalfOpenExpired(1000, 1000 + kUtpHalfOpenLimitMs - 1));
	ASSERT_TRUE(IsUtpHalfOpenExpired(1000, 1000 + kUtpHalfOpenLimitMs));
	// A clock behind the accept expires nothing.
	ASSERT_FALSE(IsUtpHalfOpenExpired(1000, 999));
}
