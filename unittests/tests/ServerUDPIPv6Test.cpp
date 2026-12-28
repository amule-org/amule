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

#include "ServerEndpoint.h"
#include "ServerNatTIPv6.h"
#include "ServerStatusReply.h"
#include "ServerUDPIPv6.h"

#include <string>
#include <vector>

using namespace muleunit;
using namespace ServerStatusReply;
using namespace ServerUDPIPv6;

namespace
{
const char *const kServer = "2606:4700:4700::1111";

PingFacts Pingable()
{
	PingFacts facts;
	facts.serverIPv6 = CNetworkAddress::FromString(kServer);
	facts.socketIPv6Open = true;
	facts.ownIPv6 = CNetworkAddress::FromString("2a00:1450:4001::2");
	return facts;
}

StatusReplyFacts Acceptable()
{
	StatusReplyFacts facts;
	facts.serverConnected = true;
	facts.announcedIPv6 = CNetworkAddress::FromString(kServer);
	facts.source = facts.announcedIPv6;
	facts.sourcePort = 4665;
	facts.serverUdpPort = 4665;
	facts.protocol = OP_EDONKEYPROT;
	facts.opcode = OP_GLOBSERVSTATRES;
	return facts;
}

// A server-list entry or a connection's copy, as far as the identity rule reads it.
struct FakeEndpoint
{
	std::uint16_t port = 4661;
	std::uint32_t ip = 1;
	bool dyn = false;
	std::string dynIP;
	std::uint16_t GetPort() const { return port; }
	std::uint32_t GetIP() const { return ip; }
	bool HasDynIP() const { return dyn; }
	const std::string &GetDynIP() const { return dynIP; }
};

FakeEndpoint Dynamic(const char *name, std::uint32_t ip)
{
	FakeEndpoint e;
	e.dyn = true;
	e.dynIP = name;
	e.ip = ip;
	return e;
}

// Records every setter: the last value and how many times it was written.
struct FakeServer
{
	std::uint64_t lastPinged = 0;
	std::uint32_t ping = 0, users = 0, files = 0, maxUsers = 0, soft = 0, hard = 0, low = 0;
	std::uint32_t flags = 0, udpKey = 0;
	std::uint16_t tcpPort = 0, udpPort = 0;
	// The /64 key trio, which an IPv6 answer writes and an IPv4 one must not.
	std::uint32_t key64 = 0;
	std::uint16_t udpPort64 = 0;
	CNetworkAddress prefix64;
	int pingW = 0, usersW = 0, filesW = 0, maxW = 0, softW = 0, hardW = 0, lowW = 0;
	int flagsW = 0, knownW = 0, keyW = 0, tcpPortW = 0, udpPortW = 0, key64W = 0;

	std::uint64_t GetLastPinged() const { return lastPinged; }
	void SetPing(std::uint32_t v)
	{
		ping = v;
		++pingW;
	}
	void SetUserCount(std::uint32_t v)
	{
		users = v;
		++usersW;
	}
	void SetFileCount(std::uint32_t v)
	{
		files = v;
		++filesW;
	}
	void SetMaxUsers(std::uint32_t v)
	{
		maxUsers = v;
		++maxW;
	}
	void SetSoftFiles(std::uint32_t v)
	{
		soft = v;
		++softW;
	}
	void SetHardFiles(std::uint32_t v)
	{
		hard = v;
		++hardW;
	}
	void SetLowIDUsers(std::uint32_t v)
	{
		low = v;
		++lowW;
	}
	void SetUDPFlags(std::uint32_t v)
	{
		flags = v;
		++flagsW;
	}
	void SetUDPStatusKnown() { ++knownW; }
	void SetServerKeyUDP(std::uint32_t v)
	{
		udpKey = v;
		++keyW;
	}
	void SetServerKeyUDP64(std::uint32_t v, std::uint16_t obfPort, const CNetworkAddress &prefix)
	{
		key64 = v;
		udpPort64 = obfPort;
		prefix64 = prefix;
		++key64W;
	}
	void SetObfuscationPortTCP(std::uint16_t v)
	{
		tcpPort = v;
		++tcpPortW;
	}
	void SetObfuscationPortUDP(std::uint16_t v)
	{
		udpPort = v;
		++udpPortW;
	}
};

ServerStatus SampleStatus()
{
	ServerStatus s;
	s.users = 11;
	s.files = 22;
	s.maxUsers = 33;
	s.softFiles = 44;
	s.hardFiles = 55;
	s.udpFlags = 0x66;
	s.lowIDUsers = 77;
	s.udpKey = 0x88;
	s.hasObfuscationPorts = true;
	s.tcpObfuscationPort = 99;
	s.udpObfuscationPort = 111;
	return s;
}
} // namespace

DECLARE_SIMPLE(ServerUDPIPv6)

TEST(ServerUDPIPv6, PingsWhenEveryFactHolds)
{
	ASSERT_TRUE(ShouldPingServerOverIPv6(Pingable()));
}

TEST(ServerUDPIPv6, PingNeedsAnAnnouncedServerIPv6)
{
	PingFacts facts = Pingable();
	facts.serverIPv6 = CNetworkAddress::Absent();
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
}

TEST(ServerUDPIPv6, PingNeedsAGlobalServerIPv6)
{
	PingFacts facts = Pingable();
	facts.serverIPv6 = CNetworkAddress::FromString("fe80::1");
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
	facts.serverIPv6 = CNetworkAddress::FromString("fd00::1");
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
}

TEST(ServerUDPIPv6, PingRefusesAFilteredServerIPv6)
{
	PingFacts facts = Pingable();
	facts.serverIPv6Filtered = true;
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
}

TEST(ServerUDPIPv6, PingNeedsTheSocketOnIPv6)
{
	PingFacts facts = Pingable();
	facts.socketIPv6Open = false;
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
}

TEST(ServerUDPIPv6, PingNeedsAUsableOwnIPv6)
{
	PingFacts facts = Pingable();
	facts.ownIPv6 = CNetworkAddress::Absent();
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
	facts.ownIPv6 = CNetworkAddress::FromString("fe80::2");
	ASSERT_FALSE(ShouldPingServerOverIPv6(facts));
}

// A firewalled host advertises no IPv6: the request leaves from the chosen local one, pinned as a
// NAT-T datagram -- the source the obfuscated 0x9F leaves from and the /64 key is stamped with.
TEST(ServerUDPIPv6, PingGoesFromTheChosenLocalWhenNoneIsAdvertised)
{
	PingFacts facts = Pingable();
	facts.ownIPv6 = PeerAddressing::NatTSourceIPv6(
		CNetworkAddress::Absent(), CNetworkAddress::FromString("2a00:1450:4001::2"));
	ASSERT_TRUE(ShouldPingServerOverIPv6(facts));
}

TEST(ServerUDPIPv6, AcceptsTheConnectedServersStatusReply)
{
	ASSERT_TRUE(AcceptsServerStatusReplyOverIPv6(Acceptable()));
}

TEST(ServerUDPIPv6, RefusesWithoutAConnectedServer)
{
	StatusReplyFacts facts = Acceptable();
	facts.serverConnected = false;
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, RefusesAnotherSourceAddress)
{
	StatusReplyFacts facts = Acceptable();
	facts.source = CNetworkAddress::FromString("2606:4700:4700::1112");
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, RefusesWhenTheServerAnnouncedNoIPv6)
{
	StatusReplyFacts facts = Acceptable();
	facts.announcedIPv6 = CNetworkAddress::Absent();
	facts.source = CNetworkAddress::Absent();
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, RefusesAnotherSourcePort)
{
	StatusReplyFacts facts = Acceptable();
	facts.sourcePort = 4666;
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

// An unknown server UDP port (0) must not match a datagram whose source port is 0 as well.
TEST(ServerUDPIPv6, RefusesWhenTheServerUDPPortIsUnknown)
{
	StatusReplyFacts facts = Acceptable();
	facts.serverUdpPort = 0;
	facts.sourcePort = 0;
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, RefusesEveryOtherOpcode)
{
	StatusReplyFacts facts = Acceptable();
	for (const std::uint8_t opcode : { OP_GLOBSEARCHRES, OP_GLOBFOUNDSOURCES, OP_GLOBSERVSTATREQ }) {
		facts.opcode = opcode;
		ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
	}
}

TEST(ServerUDPIPv6, RefusesAnotherProtocol)
{
	StatusReplyFacts facts = Acceptable();
	facts.protocol = 0xC5;
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, EndpointMatchesSamePortAndStaticIP)
{
	FakeEndpoint entry, copy;
	ASSERT_TRUE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointRefusesAnotherPort)
{
	FakeEndpoint entry, copy;
	copy.port = 4662;
	ASSERT_FALSE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointRefusesAnotherStaticIP)
{
	FakeEndpoint entry, copy;
	copy.ip = 2;
	ASSERT_FALSE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointMatchesSameDynamicAddressWhateverTheIP)
{
	const FakeEndpoint entry = Dynamic("a.example", 1);
	const FakeEndpoint copy = Dynamic("a.example", 2);
	ASSERT_TRUE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointRefusesAnotherDynamicAddress)
{
	const FakeEndpoint entry = Dynamic("a.example", 1);
	const FakeEndpoint copy = Dynamic("b.example", 1);
	ASSERT_FALSE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointWithDynamicAddressIgnoresTheNumericIP)
{
	const FakeEndpoint entry = Dynamic("a.example", 1);
	const FakeEndpoint copy = Dynamic("a.example", 9);
	ASSERT_TRUE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointWithoutDynamicAddressIgnoresTheCopysDynamicAddress)
{
	FakeEndpoint entry;
	FakeEndpoint copy = Dynamic("other.example", entry.ip);
	ASSERT_TRUE(ServerEndpoint::Matches(entry, copy));
}

// The entry took an ST_DYNIP from OP_SERVER_DESC_RES after the connection copied it.
TEST(ServerUDPIPv6, EndpointWithLaterDynamicAddressStillMatchesTheCopysIP)
{
	FakeEndpoint copy;
	const FakeEndpoint entry = Dynamic("192.0.2.10", copy.ip);
	ASSERT_TRUE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointWithLaterDynamicAddressRefusesAnotherIP)
{
	FakeEndpoint copy;
	const FakeEndpoint entry = Dynamic("a.example", copy.ip + 1);
	ASSERT_FALSE(ServerEndpoint::Matches(entry, copy));
}

// The copy inherits the entry's dynamic address and has no IP until its lookup answers.
TEST(ServerUDPIPv6, EndpointMatchesADynamicCopyWithoutAnIPYet)
{
	const FakeEndpoint entry = Dynamic("a.example", 1);
	const FakeEndpoint copy = Dynamic("a.example", 0);
	ASSERT_TRUE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, EndpointWithUnresolvedDynamicAddressRefusesAStaticCopy)
{
	FakeEndpoint copy;
	const FakeEndpoint entry = Dynamic("a.example", 0);
	ASSERT_FALSE(ServerEndpoint::Matches(entry, copy));
}

TEST(ServerUDPIPv6, IPv4AnswerWritesEveryField)
{
	FakeServer server;
	server.lastPinged = 1000;
	ApplyServerStatus(server, SampleStatus(), false, 1250);
	ASSERT_EQUALS(250u, server.ping);
	ASSERT_EQUALS(11u, server.users);
	ASSERT_EQUALS(22u, server.files);
	ASSERT_EQUALS(33u, server.maxUsers);
	ASSERT_EQUALS(44u, server.soft);
	ASSERT_EQUALS(55u, server.hard);
	ASSERT_EQUALS(77u, server.low);
	ASSERT_EQUALS(0x66u, server.flags);
	ASSERT_EQUALS(1, server.knownW);
	ASSERT_EQUALS(0x88u, server.udpKey);
	ASSERT_EQUALS(99u, static_cast<std::uint32_t>(server.tcpPort));
	ASSERT_EQUALS(111u, static_cast<std::uint32_t>(server.udpPort));
}

TEST(ServerUDPIPv6, IPv4AnswerWithoutPortsKeepsThePortsButNotTheKey)
{
	FakeServer server;
	ApplyServerStatus(server, SampleStatus(), false, 0);
	ServerStatus plain;
	plain.users = 12;
	plain.udpFlags = 0x67;
	ApplyServerStatus(server, plain, false, 0);
	ASSERT_EQUALS(12u, server.users);
	ASSERT_EQUALS(0x67u, server.flags);
	ASSERT_EQUALS(0u, server.udpKey);
	ASSERT_EQUALS(99u, static_cast<std::uint32_t>(server.tcpPort));
	ASSERT_EQUALS(111u, static_cast<std::uint32_t>(server.udpPort));

	// An answer that has the ports, both 0, clears them.
	plain.hasObfuscationPorts = true;
	ApplyServerStatus(server, plain, false, 0);
	ASSERT_EQUALS(0u, static_cast<std::uint32_t>(server.tcpPort));
	ASSERT_EQUALS(0u, static_cast<std::uint32_t>(server.udpPort));
}

TEST(ServerUDPIPv6, IPv6AnswerLeavesTheIPv4FieldsAlone)
{
	FakeServer server;
	server.lastPinged = 1000;
	ApplyServerStatus(server, SampleStatus(), true, 1250);
	ASSERT_EQUALS(250u, server.ping);
	ASSERT_EQUALS(11u, server.users);
	ASSERT_EQUALS(22u, server.files);
	ASSERT_EQUALS(0, server.flagsW);
	ASSERT_EQUALS(0, server.knownW);
	ASSERT_EQUALS(0, server.keyW);
	ASSERT_EQUALS(0, server.tcpPortW);
	ASSERT_EQUALS(0, server.udpPortW);
}

// The /64 key and the UDP obfuscation port of the IPv6 answer go to fields of their own, stamped
// with the /64 of the source they arrived on, so the obfuscated 0x9F can be keyed and aimed.
TEST(ServerUDPIPv6, IPv6AnswerWritesThePrefix64KeyApartFromTheIPv4Fields)
{
	FakeServer server;
	server.lastPinged = 1000;
	const CNetworkAddress prefix = CNetworkAddress::FromString("2a00:1450:4001::2");
	ApplyServerStatus(server, SampleStatus(), true, 1250, prefix);
	ASSERT_EQUALS(250u, server.ping);
	ASSERT_EQUALS(0x88u, server.key64);
	ASSERT_EQUALS(111u, static_cast<std::uint32_t>(server.udpPort64));
	ASSERT_EQUALS(1, server.key64W);
	ASSERT_TRUE(server.prefix64 == prefix);
	// The IPv4 key and ports stay with the IPv4 exchange.
	ASSERT_EQUALS(0, server.keyW);
	ASSERT_EQUALS(0, server.udpPortW);
	ASSERT_EQUALS(0, server.tcpPortW);
	ASSERT_EQUALS(0, server.flagsW);
	ASSERT_EQUALS(0, server.knownW);
}

// An IPv4 answer writes no /64 key at all: the stamp it carries is meaningless there.
TEST(ServerUDPIPv6, IPv4AnswerWritesNoPrefix64Key)
{
	FakeServer server;
	ApplyServerStatus(
		server, SampleStatus(), false, 1250, CNetworkAddress::FromString("2a00:1450:4001::2"));
	ASSERT_EQUALS(0, server.key64W);
	ASSERT_EQUALS(0u, server.key64);
	ASSERT_TRUE(server.prefix64.IsAbsent());
	ASSERT_EQUALS(0x88u, server.udpKey);
}

TEST(ServerUDPIPv6, Prefix64KeyLivesWhileThePrefix64Lives)
{
	const CNetworkAddress stamp = CNetworkAddress::FromString("2a00:1450:4001::2");
	// The same /64 with different host bits is still ours.
	ASSERT_TRUE(ServerNatTIPv6::Prefix64IsCurrent(
		stamp, CNetworkAddress::FromString("2a00:1450:4001::abcd")));
	// A different /64 drops the key.
	ASSERT_FALSE(
		ServerNatTIPv6::Prefix64IsCurrent(stamp, CNetworkAddress::FromString("2a00:1450:4002::2")));
	// No stamp drops it, and an absent stamp never matches an absent address either.
	ASSERT_FALSE(ServerNatTIPv6::Prefix64IsCurrent(
		CNetworkAddress::Absent(), CNetworkAddress::FromString("2a00:1450:4001::2")));
	ASSERT_FALSE(ServerNatTIPv6::Prefix64IsCurrent(CNetworkAddress::Absent(), CNetworkAddress::Absent()));
}

TEST(ServerUDPIPv6, BothAnswersWriteLowIDMaximumAndLimitsOnce)
{
	for (const bool overIPv6 : { false, true }) {
		FakeServer server;
		ApplyServerStatus(server, SampleStatus(), overIPv6, 5);
		ASSERT_EQUALS(77u, server.low);
		ASSERT_EQUALS(33u, server.maxUsers);
		ASSERT_EQUALS(44u, server.soft);
		ASSERT_EQUALS(55u, server.hard);
		ASSERT_EQUALS(1, server.lowW);
		ASSERT_EQUALS(1, server.maxW);
		ASSERT_EQUALS(1, server.softW);
		ASSERT_EQUALS(1, server.hardW);
		ASSERT_EQUALS(1, server.pingW);
	}
}

TEST(ServerUDPIPv6, PingIsRelativeToTheReceivingServersLastPing)
{
	FakeServer a, b;
	a.lastPinged = 100;
	b.lastPinged = 400;
	ApplyServerStatus(a, SampleStatus(), true, 1000);
	ApplyServerStatus(b, SampleStatus(), true, 1000);
	ASSERT_EQUALS(900u, a.ping);
	ASSERT_EQUALS(600u, b.ping);
}

namespace
{
RouteFacts ObfuscatedRoute()
{
	RouteFacts facts;
	facts.serverNattIPv6Flags = ServerNatTIPv6::NATT_IPV6_OBFUSCATED;
	facts.serverCryptLayerUDPEnabled = true;
	return facts;
}

StatusReplyFacts AcceptableObfuscatedSource()
{
	StatusReplyFacts facts = Acceptable();
	facts.sourcePort = 4673;
	facts.serverObfuscatedUdpPort = 4673;
	return facts;
}

ObfuscatedReplyFacts AcceptableObfuscatedReply()
{
	ObfuscatedReplyFacts facts;
	facts.protocol = OP_EDONKEYPROT;
	facts.opcode = OP_GLOBSERVSTATRES;
	facts.challenge = 0x12345678;
	facts.armedChallenge = 0x12345678;
	return facts;
}
} // namespace

// The IPv6 /64 key is stamped with our /64, which ShouldPingServerOverIPv6() already requires,
// so RouteFacts carries no condition of its own on our public IPv4: the IPv4 crypt ping's
// publicIPKnown is not copied here.
TEST(ServerUDPIPv6, RouteIsObfuscatedWhenEveryConditionHolds)
{
	ASSERT_TRUE(ChooseStatusRoute(ObfuscatedRoute()) == StatusRoute::Obfuscated);
}

TEST(ServerUDPIPv6, RouteIsPlainWithoutBit02)
{
	RouteFacts facts = ObfuscatedRoute();
	facts.serverNattIPv6Flags = ServerNatTIPv6::NATT_IPV6_KEEPALIVE;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Plain);
	facts.serverNattIPv6Flags = 0;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Plain);
}

TEST(ServerUDPIPv6, RouteIsObfuscatedWithBit02AmongOthers)
{
	RouteFacts facts = ObfuscatedRoute();
	facts.serverNattIPv6Flags = 0x03;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Obfuscated);
}

TEST(ServerUDPIPv6, RouteIsPlainWithTheServerCryptLayerOff)
{
	RouteFacts facts = ObfuscatedRoute();
	facts.serverCryptLayerUDPEnabled = false;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Plain);
}

// The IPv4 obfuscated ping gets a ~20 s window to answer (ServerList.cpp's
// SetLastPingedTime((now - UDPSERVSTATREASKTIME) + 20)) before the plain fallback. The IPv6
// crypt ping gets the same window, and its expiry is what flips the route.
TEST(ServerUDPIPv6, ObfuscatedRoundTimesOutOnlyAfterTheWindow)
{
	// No crypt ping in flight: it never times out.
	ASSERT_FALSE(ObfuscatedChallengeInFlightTimedOut(0, 1'000'000));
	// Sent within the window: still in flight.
	ASSERT_FALSE(ObfuscatedChallengeInFlightTimedOut(1'000'000, 1'000'000 + 19'999));
	// The window's end and beyond: timed out, the same 20 s the IPv4 obfuscated ping gets.
	ASSERT_TRUE(ObfuscatedChallengeInFlightTimedOut(1'000'000, 1'020'000));
	ASSERT_TRUE(ObfuscatedChallengeInFlightTimedOut(1'000'000, 1'050'000));
}

// After an unanswered obfuscated round the next status request falls back to the plain 0x96 on
// TCP+4, exactly as the IPv4 crypt ping does after its unanswered round.
TEST(ServerUDPIPv6, RouteFallsBackToPlainAfterATimedOutObfuscatedRound)
{
	RouteFacts facts = ObfuscatedRoute();
	facts.obfuscatedInFlightTimedOut = true;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Plain);
}

// While the crypt ping is in flight (its window has not elapsed) and once it was answered (the
// slot is clear, so the fact is false again) the route stays obfuscated: the IPv4 crypt ping is
// retried the same way after its plain answer.
TEST(ServerUDPIPv6, RouteStaysObfuscatedWhenTheObfuscatedRoundDidNotTimeOut)
{
	RouteFacts facts = ObfuscatedRoute();
	facts.obfuscatedInFlightTimedOut = false;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Obfuscated);
	// The answered case: an accepted reply empties the slot, so no round is in flight to time
	// out.
	StatusChallenges challenges;
	challenges.obfuscated = 0x12345678;
	ASSERT_TRUE(challenges.TakeObfuscated(0x12345678));
	ASSERT_EQUALS(0u, challenges.obfuscated);
}

// TryReaskIPv6ServerStatus() sends through PingServerOverIPv6(), which picks the route with
// ChooseStatusRoute(): the reask takes the same plain fallback after a timed-out obfuscated
// round, and keeps the obfuscated route while none timed out. The UDPSERVSTATMINREASKTIME
// pacing of the reask itself is NatServerHolePunch::ShouldReaskIPv6ServerStatus(), tested in
// NatServerIPv6KeepaliveTest.
TEST(ServerUDPIPv6, ReaskAfterATimedOutObfuscatedRoundTakesThePlainFallback)
{
	RouteFacts facts = ObfuscatedRoute();
	facts.obfuscatedInFlightTimedOut = true;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Plain);
	facts.obfuscatedInFlightTimedOut = false;
	ASSERT_TRUE(ChooseStatusRoute(facts) == StatusRoute::Obfuscated);
}

// The ServerList fallback branch asks IPv6 once per round: only when this round did not ask at
// all. An armed crypt ping past its window is the tick's own fallback, not this branch's.
TEST(ServerUDPIPv6, FallbackRoundAsksIPv6OnlyWhenTheRoundDidNotAskIt)
{
	FallbackFacts facts;
	ASSERT_TRUE(ShouldPingIPv6InFallback(facts));
	facts.cryptRoundAlreadyAskedIPv6 = true;
	ASSERT_FALSE(ShouldPingIPv6InFallback(facts));
}

// The IPv6 crypt ping gets its own plain fallback on the 5 s tick, apart from the IPv4 branch:
// an answered IPv4 crypt ping clears CryptPingReplyPending and reschedules the round for hours,
// so the IPv4 fallback branch would never run for it. Past the window unanswered and with no
// plain request in flight, the tick sends the plain request; the once-ness is the plain slot.
TEST(ServerUDPIPv6, TickFallbackSendsOnePlainRequestWhenTheCryptPingIsPastWindow)
{
	// Past the 20 s window, nothing in flight: the tick sends the plain request.
	ASSERT_TRUE(ShouldSendIPv6PlainFallback(1'000'000, 1'020'000, false));
	// The once-ness: while the plain request is in flight the tick does not resend.
	ASSERT_FALSE(ShouldSendIPv6PlainFallback(1'000'000, 1'020'000, true));
	// Inside the window: no fallback yet.
	ASSERT_FALSE(ShouldSendIPv6PlainFallback(1'000'000, 1'019'999, false));
	// No crypt ping in flight never times out.
	ASSERT_FALSE(ShouldSendIPv6PlainFallback(0, 9'999'999, false));
}

// The route facts of one request: the plain fallback (the tick's clock) forces the plain route
// even while the 20,000 ms window check still reads false, and a timed-out crypt ping forces it
// too; the round's first ask keeps whatever ChooseStatusRoute() chose.
TEST(ServerUDPIPv6, PlainFallbackOrTimeoutTakesThePlainRoute)
{
	RouteFacts route = ObfuscatedRoute();
	route.obfuscatedInFlightTimedOut = RequestRouteIsPlain(true, false);
	ASSERT_TRUE(ChooseStatusRoute(route) == StatusRoute::Plain);
	route.obfuscatedInFlightTimedOut = RequestRouteIsPlain(false, true);
	ASSERT_TRUE(ChooseStatusRoute(route) == StatusRoute::Plain);
	route.obfuscatedInFlightTimedOut = RequestRouteIsPlain(false, false);
	ASSERT_TRUE(ChooseStatusRoute(route) == StatusRoute::Obfuscated);
}

// Sending the plain request leaves the obfuscated slot alone: each request has its own slot.
TEST(ServerUDPIPv6, TheFallbackPlainRequestLeavesTheTimedOutObfuscatedSlotAlone)
{
	StatusChallenges challenges;
	challenges.obfuscated = 0x12345678; // Timed out, still armed.
	challenges.obfuscatedSentMs = 1'000'000;
	challenges.plain = 0x55AA0001; // The fallback request's own challenge.
	ASSERT_EQUALS(0x12345678u, challenges.obfuscated);
	ASSERT_EQUALS(1'000'000ull, challenges.obfuscatedSentMs);
}

// A plain answer retires the obfuscated slot: the round's status is learned, and a timed-out
// crypt ping must not keep the route plain forever. The rule is stated once at
// RetireObfuscatedOnPlainAnswer(); a late crypt answer to the retired slot is refused.
TEST(ServerUDPIPv6, PlainAnswerRetiresTheObfuscatedSlot)
{
	StatusChallenges challenges;
	challenges.obfuscated = 0x12345678;
	challenges.obfuscatedSentMs = 1'000'000;
	challenges.plain = 0x55AA0001;
	ASSERT_TRUE(challenges.TakePlain(0x55AA0001));
	RetireObfuscatedOnPlainAnswer(challenges);
	ASSERT_EQUALS(0u, challenges.obfuscated);
	ASSERT_EQUALS(0ull, challenges.obfuscatedSentMs);
	ASSERT_FALSE(challenges.TakeObfuscated(0x12345678));
}

// A crypt answer that arrives after the plain fallback went out retires that plain request, so a
// lost plain answer cannot block the fallback of the next crypt ping.
TEST(ServerUDPIPv6, CryptAnswerRetiresThePlainSlot)
{
	StatusChallenges challenges;
	challenges.obfuscated = 0x12345678;
	challenges.obfuscatedSentMs = 1'000'000;
	challenges.plain = 0x55AA0001;
	ASSERT_TRUE(challenges.TakeObfuscated(0x12345678));
	RetirePlainOnObfuscatedAnswer(challenges);
	ASSERT_EQUALS(0u, challenges.plain);
	ASSERT_FALSE(challenges.TakePlain(0x55AA0001));
	challenges.obfuscated = 0x9ABCDEF0;
	challenges.obfuscatedSentMs = 2'000'000;
	ASSERT_TRUE(
		ShouldSendIPv6PlainFallback(challenges.obfuscatedSentMs, 2'020'000, challenges.plain != 0));
}

TEST(ServerUDPIPv6, CryptPingIsTheChallengeLittleEndianThenPadding)
{
	const std::vector<std::uint8_t> padding{ 0xAA, 0xBB, 0xCC };
	const std::vector<std::uint8_t> ping = BuildCryptPing(0x01020304, padding);
	ASSERT_EQUALS(7u, ping.size());
	ASSERT_EQUALS(0x04, ping[0]);
	ASSERT_EQUALS(0x03, ping[1]);
	ASSERT_EQUALS(0x02, ping[2]);
	ASSERT_EQUALS(0x01, ping[3]);
	ASSERT_EQUALS(0xAA, ping[4]);
	ASSERT_EQUALS(0xCC, ping[6]);
}

TEST(ServerUDPIPv6, CryptPingSizeStaysBetween4And19)
{
	ASSERT_EQUALS(4u, BuildCryptPing(1, {}).size());
	ASSERT_EQUALS(19u, BuildCryptPing(1, std::vector<std::uint8_t>(15, 0)).size());
	// Padding past 15 bytes is cut, the server takes 4..=19.
	ASSERT_EQUALS(19u, BuildCryptPing(1, std::vector<std::uint8_t>(40, 0)).size());
}

TEST(ServerUDPIPv6, ObfuscatedSourceIsTheAnnouncedAddressAtPortPlus12)
{
	ASSERT_TRUE(AcceptsObfuscatedStatusSourceOverIPv6(AcceptableObfuscatedSource()));
}

TEST(ServerUDPIPv6, ObfuscatedSourceRefusesPortPlus4)
{
	StatusReplyFacts facts = AcceptableObfuscatedSource();
	facts.sourcePort = 4665;
	ASSERT_FALSE(AcceptsObfuscatedStatusSourceOverIPv6(facts));
}

TEST(ServerUDPIPv6, ObfuscatedSourceRefusesAnotherPortOrAddressOrNoServer)
{
	StatusReplyFacts facts = AcceptableObfuscatedSource();
	facts.sourcePort = 4674;
	ASSERT_FALSE(AcceptsObfuscatedStatusSourceOverIPv6(facts));
	facts = AcceptableObfuscatedSource();
	facts.source = CNetworkAddress::FromString("2606:4700:4700::1112");
	ASSERT_FALSE(AcceptsObfuscatedStatusSourceOverIPv6(facts));
	facts = AcceptableObfuscatedSource();
	facts.serverConnected = false;
	ASSERT_FALSE(AcceptsObfuscatedStatusSourceOverIPv6(facts));
	facts = AcceptableObfuscatedSource();
	facts.announcedIPv6 = CNetworkAddress::Absent();
	ASSERT_FALSE(AcceptsObfuscatedStatusSourceOverIPv6(facts));
	facts = AcceptableObfuscatedSource();
	facts.serverObfuscatedUdpPort = 0;
	facts.sourcePort = 0;
	ASSERT_FALSE(AcceptsObfuscatedStatusSourceOverIPv6(facts));
}

TEST(ServerUDPIPv6, PlainReplyRefusesPortPlus12)
{
	StatusReplyFacts facts = AcceptableObfuscatedSource();
	facts.serverUdpPort = 4665;
	ASSERT_FALSE(AcceptsServerStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, ObfuscatedReplyIsE3Opcode97WithTheArmedChallenge)
{
	ASSERT_TRUE(AcceptsObfuscatedStatusReplyOverIPv6(AcceptableObfuscatedReply()));
}

TEST(ServerUDPIPv6, ObfuscatedReplyRefusesAWrongProtocolOrOpcode)
{
	ObfuscatedReplyFacts facts = AcceptableObfuscatedReply();
	facts.opcode = OP_GLOBSERVSTATREQ;
	ASSERT_FALSE(AcceptsObfuscatedStatusReplyOverIPv6(facts));
	facts = AcceptableObfuscatedReply();
	facts.protocol = OP_EMULEPROT;
	ASSERT_FALSE(AcceptsObfuscatedStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, ObfuscatedReplyRefusesAWrongOrUnarmedChallenge)
{
	ObfuscatedReplyFacts facts = AcceptableObfuscatedReply();
	facts.challenge = 0x12345679;
	ASSERT_FALSE(AcceptsObfuscatedStatusReplyOverIPv6(facts));
	facts = AcceptableObfuscatedReply();
	facts.challenge = 0;
	facts.armedChallenge = 0;
	ASSERT_FALSE(AcceptsObfuscatedStatusReplyOverIPv6(facts));
}

TEST(ServerUDPIPv6, TheTwoChallengesDoNotClobberEachOther)
{
	StatusChallenges challenges;
	challenges.plain = 0x55AA0001;
	challenges.obfuscated = 0x12345678;
	ASSERT_TRUE(challenges.TakePlain(0x55AA0001));
	ASSERT_EQUALS(0x12345678u, challenges.obfuscated);
	ASSERT_EQUALS(0u, challenges.plain);
	challenges.plain = 0x55AA0002;
	ASSERT_TRUE(challenges.TakeObfuscated(0x12345678));
	ASSERT_EQUALS(0x55AA0002u, challenges.plain);
	ASSERT_EQUALS(0u, challenges.obfuscated);
}

TEST(ServerUDPIPv6, AChallengeAnswersOnceAndOnlyItsOwnSlot)
{
	StatusChallenges challenges;
	challenges.plain = 0x55AA0001;
	challenges.obfuscated = 0x12345678;
	ASSERT_FALSE(challenges.TakePlain(0x12345678));
	ASSERT_FALSE(challenges.TakeObfuscated(0x55AA0001));
	ASSERT_TRUE(challenges.TakePlain(0x55AA0001));
	ASSERT_FALSE(challenges.TakePlain(0x55AA0001));
	ASSERT_FALSE(challenges.TakeObfuscated(0));
	challenges.Clear();
	ASSERT_EQUALS(0u, challenges.obfuscated);
	ASSERT_FALSE(challenges.TakeObfuscated(0x12345678));
}

namespace
{
const ForeignKeyPings::ServerId kListed{ 0x0A000001, 4661 };
const ForeignKeyPings::ServerId kListedToo{ 0x0A000002, 4661 };
constexpr std::uint16_t kListedCryptPort = 4673;

CNetworkAddress ListedIPv6()
{
	return CNetworkAddress::FromString("2606:4700:4700::1111");
}
} // namespace

TEST(ServerUDPIPv6, AForeignKeyPingIsAnsweredOnceFromWhereItWent)
{
	ForeignKeyPings pings;
	pings.NoteSent(kListed, ListedIPv6(), 42, 0);
	const CNetworkAddress other = CNetworkAddress::FromString("2606:4700:4700::1112");
	ASSERT_TRUE(pings.ChallengesFor(other, kListedCryptPort).empty());
	ASSERT_TRUE(pings.ChallengesFor(ListedIPv6(), kListedCryptPort - 8).empty());
	ASSERT_EQUALS(1u, pings.ChallengesFor(ListedIPv6(), kListedCryptPort).size());
	ASSERT_FALSE(pings.Take(ListedIPv6(), kListedCryptPort, 43).has_value());
	ASSERT_FALSE(pings.Take(other, kListedCryptPort, 42).has_value());
	const auto server = pings.Take(ListedIPv6(), kListedCryptPort, 42);
	ASSERT_TRUE(server.has_value());
	ASSERT_TRUE(*server == kListed);
	ASSERT_FALSE(pings.Take(ListedIPv6(), kListedCryptPort, 42).has_value());
}

// The same server listed under two IPv4 addresses, or two servers behind one IPv6.
TEST(ServerUDPIPv6, TwoServersThatShareAnIPv6AreToldApartByTheirChallenge)
{
	ForeignKeyPings pings;
	pings.NoteSent(kListed, ListedIPv6(), 42, 0);
	pings.NoteSent(kListedToo, ListedIPv6(), 43, 0);
	ASSERT_EQUALS(2u, pings.ChallengesFor(ListedIPv6(), kListedCryptPort).size());
	const auto server = pings.Take(ListedIPv6(), kListedCryptPort, 43);
	ASSERT_TRUE(server.has_value());
	ASSERT_TRUE(*server == kListedToo);
	ASSERT_EQUALS(1u, pings.ChallengesFor(ListedIPv6(), kListedCryptPort).size());
}

// A server can name any address, so one that never answers is not pinged for long.
TEST(ServerUDPIPv6, UnansweredForeignKeyPingsEndInAPause)
{
	ForeignKeyPings pings;
	std::uint64_t now = 0;
	for (unsigned sent = 0; sent < ForeignKeyPings::kTries; ++sent) {
		ASSERT_TRUE(pings.MaySend(kListed, now));
		pings.NoteSent(kListed, ListedIPv6(), 42 + sent, now);
		ASSERT_FALSE(pings.MaySend(kListed, now + ForeignKeyPings::kRetryMs - 1));
		// Another server has its own count.
		ASSERT_TRUE(pings.MaySend(kListedToo, now));
		now += ForeignKeyPings::kRetryMs;
	}
	ASSERT_FALSE(pings.MaySend(kListed, now));
	const std::uint64_t lastSent = now - ForeignKeyPings::kRetryMs;
	ASSERT_FALSE(pings.MaySend(kListed, lastSent + ForeignKeyPings::kPauseMs - 1));
	ASSERT_TRUE(pings.MaySend(kListed, lastSent + ForeignKeyPings::kPauseMs));
	// Then it starts over.
	pings.NoteSent(kListed, ListedIPv6(), 50, lastSent + ForeignKeyPings::kPauseMs);
	ASSERT_TRUE(pings.MaySend(kListed, lastSent + ForeignKeyPings::kPauseMs + ForeignKeyPings::kRetryMs));
}

TEST(ServerUDPIPv6, ForeignKeyPingsStayBounded)
{
	ForeignKeyPings pings;
	for (std::uint32_t ip = 1; ip <= 1'000; ++ip) {
		pings.NoteSent({ ip, 4661 }, ListedIPv6(), ip, 0);
	}
	ASSERT_EQUALS(
		ForeignKeyPings::kMaxServers, pings.ChallengesFor(ListedIPv6(), kListedCryptPort).size());
}

// Asked for again as often as a status round renews an IPv4 key.
TEST(ServerUDPIPv6, AForeignKeyIsRenewedAfterAStatusRound)
{
	const std::uint64_t round = static_cast<std::uint64_t>(UDPSERVSTATREASKTIME) * 1'000;
	ASSERT_FALSE(ForeignKeyIsOld(5'000, 5'000));
	ASSERT_FALSE(ForeignKeyIsOld(5'000, 5'000 + round - 1));
	ASSERT_TRUE(ForeignKeyIsOld(5'000, 5'000 + round));
	ASSERT_FALSE(ForeignKeyIsOld(5'000, 4'000));
}

// After a restart the description can be hours away: it is asked for at once, waited for, and not asked
// for again soon when the server gives none.
TEST(ServerUDPIPv6, AMissingDescriptionIsAskedForAndWaitedFor)
{
	ASSERT_TRUE(NextDescriptionStep(0, 5'000) == DescriptionStep::Ask);
	ASSERT_TRUE(NextDescriptionStep(5'000, 5'000) == DescriptionStep::Wait);
	ASSERT_TRUE(NextDescriptionStep(5'000, 5'000 + kDescriptionWaitMs - 1) == DescriptionStep::Wait);
	ASSERT_TRUE(NextDescriptionStep(5'000, 5'000 + kDescriptionWaitMs) == DescriptionStep::GiveUp);
	ASSERT_TRUE(NextDescriptionStep(5'000, 5'000 + kDescriptionReaskMs - 1) == DescriptionStep::GiveUp);
	ASSERT_TRUE(NextDescriptionStep(5'000, 5'000 + kDescriptionReaskMs) == DescriptionStep::Ask);
}
