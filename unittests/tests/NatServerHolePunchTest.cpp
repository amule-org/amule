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

#include "NatCallback.h"
#include "NatPunchIPv6.h"
#include "NatServerHolePunch.h"
#include "ServerEndpoint.h"
#include "UploadCallbackPolicy.h" // Needed for kUploadCallbackForeignTargetShare

#include <algorithm>
#include <map>
#include <string>

using namespace muleunit;
using namespace NatServerHolePunch;
using namespace NatPunch;

namespace
{
// Every sweep admitted: production code passes its budget, so only the tests skip it.
std::vector<PunchDue> TakeDue(PunchScheduleSet &schedules, std::uint64_t now)
{
	return schedules.TakeDue(now, [](const IPv4 &, RendezvousPath) { return true; });
}
} // namespace

DECLARE_SIMPLE(NatServerHolePunch)

TEST(NatServerHolePunch, BuildsExactPayloadsAndParsesFields)
{
	const Request request{ 0x12345678, 0xABCD };
	const std::array<std::uint8_t, 6> requestBytes{ { 0x78, 0x56, 0x34, 0x12, 0xCD, 0xAB } };
	ASSERT_TRUE(BuildRequest(request) == requestBytes);
	const auto parsedRequest = ParseRequest(requestBytes.data(), requestBytes.size());
	ASSERT_TRUE(parsedRequest.has_value());
	ASSERT_EQUALS(request.targetId, parsedRequest->targetId);
	ASSERT_EQUALS(request.udpPort, parsedRequest->udpPort);

	const Hash hash{ { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } };
	const Info info{ { { 192, 0, 2, 1 } }, 0x1236, 0x5678, hash, 0xFE };
	const std::array<std::uint8_t, 25> infoBytes{ { 192,
		0,
		2,
		1,
		0x36,
		0x12,
		0x78,
		0x56,
		0,
		1,
		2,
		3,
		4,
		5,
		6,
		7,
		8,
		9,
		10,
		11,
		12,
		13,
		14,
		15,
		0xFE } };
	ASSERT_TRUE(BuildInfo(info) == infoBytes);
	const auto parsedInfo = ParseInfo(infoBytes.data(), infoBytes.size());
	ASSERT_TRUE(parsedInfo.has_value());
	ASSERT_TRUE(parsedInfo->peerIP == info.peerIP && parsedInfo->userHash == hash);
	ASSERT_EQUALS(info.tcpPort, parsedInfo->tcpPort);
	ASSERT_EQUALS(info.udpPort, parsedInfo->udpPort);
	ASSERT_EQUALS(info.role, parsedInfo->role);

	const Failure failure{ 0x89ABCDEF, 0xFF };
	const std::array<std::uint8_t, 5> failureBytes{ { 0xEF, 0xCD, 0xAB, 0x89, 0xFF } };
	ASSERT_TRUE(BuildFailure(failure) == failureBytes);
	const auto parsedFailure = ParseFailure(failureBytes.data(), failureBytes.size());
	ASSERT_TRUE(parsedFailure.has_value());
	ASSERT_EQUALS(failure.targetId, parsedFailure->targetId);
	ASSERT_EQUALS(failure.reason, parsedFailure->reason);
	const std::vector<std::uint8_t> keepalive = BuildKeepalive(hash);
	ASSERT_TRUE(keepalive == std::vector<std::uint8_t>(hash.begin(), hash.end()));
	ASSERT_TRUE(ParseKeepalive(keepalive.data(), keepalive.size()).value() == hash);
}

TEST(NatServerHolePunch, AcceptsMinimumPayloadAndIgnoresTrailingBytes)
{
	const Request request{ 1, 2 };
	const auto requestBytes = BuildRequest(request);
	std::array<std::uint8_t, 7> requestExtended{};
	std::copy(requestBytes.begin(), requestBytes.end(), requestExtended.begin());
	ASSERT_TRUE(ParseRequest(requestExtended.data(), requestExtended.size()).has_value());
	ASSERT_FALSE(ParseRequest(requestBytes.data(), requestBytes.size() - 1).has_value());
	ASSERT_FALSE(ParseRequest(nullptr, requestBytes.size()).has_value());

	const Info info{ { { 192, 0, 2, 1 } }, 3, 4, {}, 0 };
	const auto infoBytes = BuildInfo(info);
	std::array<std::uint8_t, 26> infoExtended{};
	std::copy(infoBytes.begin(), infoBytes.end(), infoExtended.begin());
	ASSERT_TRUE(ParseInfo(infoExtended.data(), infoExtended.size()).has_value());
	ASSERT_FALSE(ParseInfo(infoBytes.data(), infoBytes.size() - 1).has_value());
	ASSERT_FALSE(ParseInfo(nullptr, infoBytes.size()).has_value());

	const auto failureBytes = BuildFailure({ 5, 0xA7 });
	std::array<std::uint8_t, 6> failureExtended{};
	std::copy(failureBytes.begin(), failureBytes.end(), failureExtended.begin());
	ASSERT_TRUE(ParseFailure(failureExtended.data(), failureExtended.size()).has_value());
	ASSERT_FALSE(ParseFailure(failureBytes.data(), failureBytes.size() - 1).has_value());
	ASSERT_FALSE(ParseFailure(nullptr, failureBytes.size()).has_value());

	const Hash hash{ { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } };
	std::array<std::uint8_t, 17> keepaliveExtended{};
	std::copy(hash.begin(), hash.end(), keepaliveExtended.begin());
	ASSERT_TRUE(ParseKeepalive(keepaliveExtended.data(), keepaliveExtended.size()).has_value());
	ASSERT_FALSE(ParseKeepalive(hash.data(), hash.size() - 1).has_value());
	ASSERT_FALSE(ParseKeepalive(nullptr, hash.size()).has_value());
}

TEST(NatServerHolePunch, PreservesUnknownReasonsAndOpcodeNamespaces)
{
	for (unsigned reason = 0; reason < 256; ++reason) {
		const auto bytes = BuildFailure({ 0, static_cast<std::uint8_t>(reason) });
		const auto parsed = ParseFailure(bytes.data(), bytes.size());
		ASSERT_TRUE(parsed.has_value());
		ASSERT_EQUALS(reason, parsed->reason);
	}
	ASSERT_TRUE(IsServerTcpOpcode(0x60));
	ASSERT_TRUE(IsServerUdpOpcode(0x9F));
	ASSERT_FALSE(IsServerUdpOpcode(0xE3));
	ASSERT_FALSE(IsServerTcpOpcode(0xB3));
}

// ed2k-server 0.9.84 announces OP_LOWID_HOLEPUNCH_REQUEST with 0x20000 and always sets it
// (flags 0x205DD). The NAT callback's 0x1000 and the IPv6 bits must not be read as that support.
TEST(NatServerHolePunch, OnlyAServerWithTheHolePunchFlagAcceptsRequests)
{
	ASSERT_TRUE(ServerAcceptsHolePunchRequest(0x000205DDu));
	ASSERT_TRUE(ServerAcceptsHolePunchRequest(0x00020000u));
	ASSERT_FALSE(ServerAcceptsHolePunchRequest(0x000005DDu));
	ASSERT_FALSE(ServerAcceptsHolePunchRequest(0x000017F9u));
	ASSERT_FALSE(ServerAcceptsHolePunchRequest(0x0000C5DDu));
	ASSERT_FALSE(ServerAcceptsHolePunchRequest(0));
}

TEST(NatServerHolePunch, BuildsTheUdpPortsLoginValueFromBothPorts)
{
	ASSERT_EQUALS((std::uint32_t)0x04D20539, BuildUdpPortsLoginValue(0x04D2, 0x0539));
	ASSERT_EQUALS((std::uint32_t)0, BuildUdpPortsLoginValue(0, 0));
	// aMule shares one UDP socket for Kad and the client protocol: both arguments are usually
	// equal in practice, which must not collapse the two fields into one.
	ASSERT_EQUALS((std::uint32_t)0x12340000, BuildUdpPortsLoginValue(0x1234, 0));
	ASSERT_EQUALS((std::uint32_t)0x00005678, BuildUdpPortsLoginValue(0, 0x5678));
}

// The login offers NAT traversal only when a punch can end in our dial: with UDP off, a server would
// send LowID sources no request of ours can reach.
TEST(NatServerHolePunch, OffersNatTraversalOnlyWithADialAndUdp)
{
	ASSERT_TRUE(OffersNatTraversal(true, 4672));
	ASSERT_FALSE(OffersNatTraversal(true, 0));
	ASSERT_FALSE(OffersNatTraversal(false, 4672));
}

TEST(NatServerHolePunch, SendsKeepaliveOnlyWhileConnectedToACapableServer)
{
	KeepaliveFacts facts;
	facts.connected = true;
	facts.serverAnnouncesHolePunch = true;
	facts.weAreLowId = true;
	facts.udpPort = 4672;
	facts.canDial = true;
	ASSERT_TRUE(ShouldSendKeepalive(facts));

	KeepaliveFacts cannotDial = facts;
	cannotDial.canDial = false;
	ASSERT_FALSE(ShouldSendKeepalive(cannotDial));

	KeepaliveFacts notConnected = facts;
	notConnected.connected = false;
	ASSERT_FALSE(ShouldSendKeepalive(notConnected));

	KeepaliveFacts notCapable = facts;
	notCapable.serverAnnouncesHolePunch = false;
	ASSERT_FALSE(ShouldSendKeepalive(notCapable));

	// eNode-go v0.5.40 and older: no LowID hole punch, but the extension waits for our 0x9F after a wake.
	KeepaliveFacts wakeKeepaliveOnly = notCapable;
	wakeKeepaliveOnly.wakeKeepaliveActive = true;
	ASSERT_TRUE(ShouldSendKeepalive(wakeKeepaliveOnly));

	// ed2k-server refuses a HighID target (FAIL_TARGET_IS_HIGHID): a HighID client gains
	// nothing from sending the keepalive.
	KeepaliveFacts highId = facts;
	highId.weAreLowId = false;
	ASSERT_FALSE(ShouldSendKeepalive(highId));

	// GetEffectiveUDPPort() returns 0 while UDP is disabled: the keepalive would go out from
	// a disabled socket.
	KeepaliveFacts udpDisabled = facts;
	udpDisabled.udpPort = 0;
	ASSERT_FALSE(ShouldSendKeepalive(udpDisabled));
}

TEST(NatServerHolePunch, RequestsHolePunchOnlyWhenEveryPreconditionHolds)
{
	RequestFacts facts;
	facts.ourId = 100;    // LowID
	facts.sourceId = 200; // LowID
	facts.sameServer = true;
	facts.serverAnnouncesHolePunch = true;
	facts.ourUdpPort = 4672;
	facts.canDial = true;
	ASSERT_TRUE(ShouldRequestLowIdHolePunch(facts));

	RequestFacts cannotDial = facts;
	cannotDial.canDial = false;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(cannotDial));

	// GetEffectiveUDPPort() returns 0 while UDP is disabled: ed2k-server would refuse a
	// target with no known UDP port.
	RequestFacts udpDisabled = facts;
	udpDisabled.ourUdpPort = 0;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(udpDisabled));

	RequestFacts differentServer = facts;
	differentServer.sameServer = false;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(differentServer));

	RequestFacts notCapable = facts;
	notCapable.serverAnnouncesHolePunch = false;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(notCapable));

	RequestFacts highIdSource = facts;
	highIdSource.sourceId = 20000000;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(highIdSource));

	// A HighID source known by its IPv6.
	RequestFacts noIdSource = facts;
	noIdSource.sourceId = 0;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(noIdSource));

	RequestFacts highIdUs = facts;
	highIdUs.ourId = 20000000;
	ASSERT_FALSE(ShouldRequestLowIdHolePunch(highIdUs));
}

TEST(NatServerHolePunch, ReadsThePeerIdOnlyFromAnInfoOf29BytesOrMore)
{
	std::array<std::uint8_t, 29> bytes{};
	const Info info{ { { 192, 0, 2, 1 } }, 3, 4, {}, 0 };
	const auto base = BuildInfo(info);
	std::copy(base.begin(), base.end(), bytes.begin());
	bytes[25] = 0x78;
	bytes[26] = 0x56;
	bytes[27] = 0x34;
	bytes[28] = 0x12;
	const auto withId = ParseInfo(bytes.data(), bytes.size());
	ASSERT_TRUE(withId.has_value());
	ASSERT_TRUE(withId->peerId.has_value());
	ASSERT_EQUALS((std::uint32_t)0x12345678, *withId->peerId);

	std::array<std::uint8_t, 30> longer{};
	std::copy(bytes.begin(), bytes.end(), longer.begin());
	ASSERT_EQUALS((std::uint32_t)0x12345678, *ParseInfo(longer.data(), longer.size())->peerId);

	// A 25-byte frame is a valid INFO that simply has no peer ID.
	const auto withoutId = ParseInfo(bytes.data(), 25);
	ASSERT_TRUE(withoutId.has_value());
	ASSERT_FALSE(withoutId->peerId.has_value());
	ASSERT_FALSE(ParseInfo(bytes.data(), 28)->peerId.has_value());
}

namespace
{
// A 54-byte 0x61: IPv4 192.0.2.1, then own endpoint 9.8.7.6:0x1234, then the IPv6 endpoint
// 2606:4700:4700::1111 and port 0x1234 (LE: 34 12), asymmetric on purpose.
std::array<std::uint8_t, 54> Info54()
{
	std::array<std::uint8_t, 54> bytes{};
	const Info info{ { { 192, 0, 2, 1 } }, 3, 4, {}, 0 };
	const auto base = BuildInfo(info);
	std::copy(base.begin(), base.end(), bytes.begin());
	const std::uint8_t tail[18] = {
		0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11, 0x34, 0x12
	};
	std::copy(tail, tail + 18, bytes.begin() + 36);
	return bytes;
}
} // namespace

TEST(NatServerHolePunch, ReadsThePeerIPv6EndpointOnlyFromAnInfoOf54Bytes)
{
	auto bytes = Info54();
	const auto parsed = ParseInfo(bytes.data(), bytes.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(parsed->peerIPv6.has_value());
	// Network order address, little endian port.
	const std::uint8_t expected[16] = {
		0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11
	};
	ASSERT_TRUE(*parsed->peerIPv6 == CNetworkAddress::FromIPv6Bytes(expected));
	ASSERT_EQUALS(0x1234, static_cast<int>(parsed->peerUdpPort6));
	// The IPv4 part parses as in a 36-byte frame.
	ASSERT_TRUE((parsed->peerIP == IPv4{ { 192, 0, 2, 1 } }));

	// 36 and 53 bytes carry no IPv6 endpoint, whatever follows offset 36.
	for (const std::size_t size : { std::size_t(36), std::size_t(53) }) {
		const auto shorter = ParseInfo(bytes.data(), size);
		ASSERT_TRUE(shorter.has_value());
		ASSERT_FALSE(shorter->peerIPv6.has_value());
		ASSERT_EQUALS(0, static_cast<int>(shorter->peerUdpPort6));
		ASSERT_TRUE((shorter->peerIP == IPv4{ { 192, 0, 2, 1 } }));
	}
	// Trailing bytes after the endpoint change nothing.
	std::array<std::uint8_t, 60> longer{};
	std::copy(bytes.begin(), bytes.end(), longer.begin());
	ASSERT_TRUE(ParseInfo(longer.data(), longer.size())->peerIPv6.has_value());
}

TEST(NatServerHolePunch, IgnoresAPeerIPv6EndpointThatCannotBeDialedButKeepsTheRest)
{
	const auto good = Info54();
	auto setAddress = [&](const std::vector<std::uint8_t> &address) {
		auto bytes = good;
		std::copy(address.begin(), address.end(), bytes.begin() + 36);
		return bytes;
	};
	auto head = [](std::uint8_t first, std::uint8_t second) {
		std::vector<std::uint8_t> a(16, 0);
		a[0] = first;
		a[1] = second;
		a[15] = 1;
		return a;
	};
	const std::vector<std::vector<std::uint8_t>> refused{
		std::vector<std::uint8_t>(16, 0), // zero-filled
		head(0xFD, 0x00),                 // unique local
		head(0xFE, 0x80),                 // link-local
		head(0x20, 0x01),                 // 2001:db8::1 below
	};
	for (std::size_t i = 0; i < refused.size(); ++i) {
		auto address = refused[i];
		if (i == 3) {
			address[2] = 0x0D;
			address[3] = 0xB8;
		}
		const auto bytes = setAddress(address);
		const auto parsed = ParseInfo(bytes.data(), bytes.size());
		ASSERT_TRUE(parsed.has_value());
		ASSERT_FALSE(parsed->peerIPv6.has_value());
		ASSERT_EQUALS(0, static_cast<int>(parsed->peerUdpPort6));
		ASSERT_TRUE((parsed->peerIP == IPv4{ { 192, 0, 2, 1 } }));
	}

	// A good address with port 0 is not an endpoint.
	auto noPort = good;
	noPort[52] = 0;
	noPort[53] = 0;
	const auto parsedNoPort = ParseInfo(noPort.data(), noPort.size());
	ASSERT_TRUE(parsedNoPort.has_value());
	ASSERT_FALSE(parsedNoPort->peerIPv6.has_value());
	ASSERT_TRUE((parsedNoPort->peerIP == IPv4{ { 192, 0, 2, 1 } }));
}

TEST(NatServerHolePunch, KeepsAZeroPeerIPv4AsNoIPv4WhenTheIPv6IsPresent)
{
	auto bytes = Info54();
	std::fill(bytes.begin(), bytes.begin() + 4, std::uint8_t(0));
	const auto parsed = ParseInfo(bytes.data(), bytes.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE((parsed->peerIP == IPv4{ { 0, 0, 0, 0 } }));
	ASSERT_TRUE(parsed->peerIPv6.has_value());
	ASSERT_EQUALS(0x1234, static_cast<int>(parsed->peerUdpPort6));
}

TEST(NatServerHolePunch, ReadsThePeerCryptOptionsOnlyFromAnInfoOf30BytesOrMore)
{
	std::array<std::uint8_t, 31> bytes{};
	const Info info{ { { 192, 0, 2, 1 } }, 3, 4, {}, 0 };
	const auto base = BuildInfo(info);
	std::copy(base.begin(), base.end(), bytes.begin());
	bytes[29] = 0x05; // support | require

	const auto withCrypt = ParseInfo(bytes.data(), 30);
	ASSERT_TRUE(withCrypt.has_value());
	ASSERT_TRUE(withCrypt->peerCrypt.has_value());
	ASSERT_EQUALS(0x05, static_cast<int>(*withCrypt->peerCrypt));
	ASSERT_EQUALS(0x05, static_cast<int>(*ParseInfo(bytes.data(), bytes.size())->peerCrypt));

	// Today's 29-byte INFO, and the legacy 25-byte one, carry no crypt options.
	ASSERT_FALSE(ParseInfo(bytes.data(), 29)->peerCrypt.has_value());
	ASSERT_FALSE(ParseInfo(bytes.data(), 25)->peerCrypt.has_value());
}

TEST(NatServerHolePunch, ReadsOurOwnUdpEndpointOnlyFromAnInfoOf36BytesOrMore)
{
	// ed2k-server's own test vector: own_ip 9.8.7.6, own_udp_port 0x1234.
	std::array<std::uint8_t, 37> bytes{};
	const Info info{ { { 192, 0, 2, 1 } }, 3, 4, {}, 0 };
	const auto base = BuildInfo(info);
	std::copy(base.begin(), base.end(), bytes.begin());
	bytes[29] = 0x03;
	bytes[30] = 9;
	bytes[31] = 8;
	bytes[32] = 7;
	bytes[33] = 6;
	bytes[34] = 0x34;
	bytes[35] = 0x12;

	const auto withOwn = ParseInfo(bytes.data(), 36);
	ASSERT_TRUE(withOwn.has_value());
	ASSERT_TRUE(withOwn->ownUdpIP.has_value());
	const NatPunch::IPv4 expected{ { 9, 8, 7, 6 } };
	ASSERT_TRUE(*withOwn->ownUdpIP == expected);
	ASSERT_EQUALS(0x1234, static_cast<int>(withOwn->ownUdpPort));
	ASSERT_EQUALS(0x03, static_cast<int>(*withOwn->peerCrypt));
	ASSERT_TRUE(ParseInfo(bytes.data(), bytes.size())->ownUdpIP.has_value());

	// No accepted 0x9F at the server: 30 bytes, and up to 35 is still no endpoint.
	ASSERT_FALSE(ParseInfo(bytes.data(), 30)->ownUdpIP.has_value());
	ASSERT_FALSE(ParseInfo(bytes.data(), 35)->ownUdpIP.has_value());
}

TEST(NatServerHolePunch, SeveralRequestsCanBePendingAndEachIsTakenOnce)
{
	PendingRequestSet requests;
	ASSERT_TRUE(requests.CanSend(42, 100));
	requests.OnSent(42, 100);
	ASSERT_TRUE(requests.CanSend(43, 100));
	requests.OnSent(43, 100);
	// The same target is not asked twice while its request is pending.
	ASSERT_FALSE(requests.CanSend(42, 101));

	ASSERT_FALSE(requests.Take(44, 101));
	ASSERT_TRUE(requests.Take(42, 101));
	ASSERT_FALSE(requests.Take(42, 101));
	ASSERT_TRUE(requests.CanSend(42, 101));
	ASSERT_TRUE(requests.Take(43, 101));

	// A 0x62 is matched the same way: one for another target leaves the request pending.
	requests.OnSent(50, 200);
	ASSERT_FALSE(requests.Take(51, 200));
	ASSERT_FALSE(requests.CanSend(50, 200));
	ASSERT_TRUE(requests.Take(50, 200));
	ASSERT_TRUE(requests.CanSend(50, 200));
}

TEST(NatServerHolePunch, PendingRequestsAreBoundedAndExpire)
{
	PendingRequestSet requests;
	for (std::uint32_t id = 1; id <= kMaxPendingRequests; ++id) {
		ASSERT_TRUE(requests.CanSend(id, 0));
		requests.OnSent(id, 0);
	}
	ASSERT_FALSE(requests.CanSend(1000, kPendingRequestTimeoutMs - 1));
	ASSERT_FALSE(requests.Take(1, kPendingRequestTimeoutMs));
	ASSERT_TRUE(requests.CanSend(1000, kPendingRequestTimeoutMs));
}

TEST(NatServerHolePunch, AnExpectedEndpointHandsItsVouchedPeerToTheDial)
{
	ExpectedEndpointRegistry endpoints;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	VouchedPeer vouched;
	vouched.userHash.fill(0x11);
	vouched.cryptOptions = 0x03;

	endpoints.Register(peer, 5000, 4662, 1, vouched);
	const PunchAction later = endpoints.Take(peer, 5000, 2);
	ASSERT_TRUE(later.kind == PunchAction::DialLater);
	ASSERT_TRUE(later.peer.userHash == vouched.userHash);
	ASSERT_TRUE(later.peer.cryptOptions == vouched.cryptOptions);

	endpoints.Register(peer, 5000, 4662, 3, vouched);
	endpoints.NoteDialled(peer, 5000);
	const PunchAction now = endpoints.Take(peer, 5001, 4);
	ASSERT_TRUE(now.kind == PunchAction::DialNow);
	ASSERT_TRUE(now.peer.userHash == vouched.userHash);
	ASSERT_TRUE(now.peer.cryptOptions == vouched.cryptOptions);

	// Without a vouched peer the dial stays as before: no hash, no crypt options.
	endpoints.Register(peer, 5000, 4662, 5);
	const PunchAction bare = endpoints.Take(peer, 5000, 6);
	ASSERT_TRUE(bare.peer.userHash == Hash{});
	ASSERT_FALSE(bare.peer.cryptOptions.has_value());
}

TEST(NatServerHolePunch, ADialBackKeepsItsVouchedPeer)
{
	DialBackSchedule dialBacks;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	VouchedPeer vouched;
	vouched.userHash.fill(0x22);
	vouched.cryptOptions = 0x01;
	dialBacks.Schedule(peer, 4662, 5000, 10, vouched);
	const auto due = dialBacks.TakeDue(10 + kDialBackDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_TRUE(due[0].peer.userHash == vouched.userHash);
	ASSERT_TRUE(due[0].peer.cryptOptions == vouched.cryptOptions);
}

TEST(NatServerHolePunch, DuplicateInfoAndActionCapBoundServerDirectedTraffic)
{
	RecentDuplicates<Hash> duplicates;
	const Hash hash{ { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } };
	ASSERT_FALSE(duplicates.Seen(hash, 0));
	// Not recorded yet, as when the action cap refused it: the resend is still new.
	ASSERT_FALSE(duplicates.Seen(hash, 1));
	duplicates.Record(hash, 1);
	ASSERT_TRUE(duplicates.Seen(hash, kDuplicateWindowMs));
	ASSERT_FALSE(duplicates.Seen(hash, 1 + kDuplicateWindowMs));
	ActionRateLimiter actions;
	for (std::size_t i = 0; i < kMaxActionsPerWindow; ++i) {
		ASSERT_TRUE(actions.Admit(0));
	}
	ASSERT_FALSE(actions.Admit(kActionWindowMs - 1));
	ASSERT_TRUE(actions.Admit(kActionWindowMs));
}

// A refusal is logged at most once a window, with the refusals since the last line. The last ones
// of a burst go out with the next admitted action a window after that line.
TEST(NatServerHolePunch, ActionCapRefusalsAreReportedOnceAWindow)
{
	ActionRateLimiter actions;
	ASSERT_EQUALS(std::uint32_t(1), actions.TakeRefusalReport(100).value_or(0));
	ASSERT_FALSE(actions.TakeRefusalReport(200).has_value());
	ASSERT_FALSE(actions.TakeRefusalReport(100 + kActionWindowMs - 1).has_value());
	ASSERT_EQUALS(std::uint32_t(3), actions.TakeRefusalReport(100 + kActionWindowMs).value_or(0));

	ASSERT_FALSE(actions.TakeRefusalReport(200 + kActionWindowMs).has_value());
	ASSERT_FALSE(actions.TakeHeldRefusals(100 + 2 * kActionWindowMs - 1).has_value());
	ASSERT_EQUALS(std::uint32_t(1), actions.TakeHeldRefusals(100 + 2 * kActionWindowMs).value_or(0));
	ASSERT_FALSE(actions.TakeHeldRefusals(100 + 4 * kActionWindowMs).has_value());
}

// The 0x61 that answers our own 0x60 spends no shared action, so the 0x60 spend 60 a minute of
// their own.
TEST(NatServerHolePunch, OurOwnRequestsHaveABudgetOfTheirOwn)
{
	ASSERT_EQUALS(std::size_t(60), kMaxRequestsPerWindow);
	ActionRateLimiter requests{ kMaxRequestsPerWindow };
	for (std::size_t i = 0; i < kMaxRequestsPerWindow; ++i) {
		ASSERT_TRUE(requests.Admit(0));
	}
	ASSERT_FALSE(requests.Admit(kActionWindowMs - 1));
	ASSERT_TRUE(requests.Admit(kActionWindowMs));
}

TEST(NatServerHolePunch, ANatCallbackForwardIsADuplicateOnlyWithTheSameRoutingTuple)
{
	RecentDuplicates<NatCallback::CallbackFailureKey> duplicates;
	const NatCallback::CallbackFailureKey key{ 0x0A000001, 4661, 0x12345678, 0xC0000201, 4662 };
	duplicates.Record(key, 100);
	// The same forward by TCP 0x37 and by UDP 0xA7.
	ASSERT_TRUE(duplicates.Seen(key, 100 + kDuplicateWindowMs - 1));
	ASSERT_FALSE(duplicates.Seen(key, 100 + kDuplicateWindowMs));
	NatCallback::CallbackFailureKey other = key;
	other.requesterId = 0x12345679;
	ASSERT_FALSE(duplicates.Seen(other, 200));
	other = key;
	other.endpointUdpPort = 4663;
	ASSERT_FALSE(duplicates.Seen(other, 200));
}

TEST(NatServerHolePunch, DuplicateTrackingDropsTheOldestPastItsCap)
{
	RecentDuplicates<std::size_t> duplicates;
	for (std::size_t key = 0; key <= kMaxTrackedDuplicates; ++key) {
		duplicates.Record(key, 0);
	}
	ASSERT_FALSE(duplicates.Seen(0, 0));
	ASSERT_TRUE(duplicates.Seen(1, 0));
	ASSERT_TRUE(duplicates.Seen(kMaxTrackedDuplicates, 0));
}

TEST(NatServerHolePunch, ExpectsOnlyRegisteredPunchAddressesWithinTtl)
{
	ExpectedEndpointRegistry endpoints;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	const IPv4 other{ { 192, 0, 2, 2 } };
	ASSERT_TRUE(endpoints.Take(peer, 5000, 0).kind == PunchAction::None);
	endpoints.Register(peer, 5000, 4662, 1);
	ASSERT_TRUE(endpoints.Take(other, 5000, 1).kind == PunchAction::None);
	const PunchAction first = endpoints.Take(peer, 5000, 1);
	ASSERT_TRUE(first.kind == PunchAction::DialLater);
	ASSERT_EQUALS((std::uint16_t)4662, first.tcpPort);
	ASSERT_TRUE(endpoints.Take(peer, 5000, 1).kind == PunchAction::None);
	endpoints.Register(peer, 5000, 4662, 2);
	ASSERT_TRUE(endpoints.Take(peer, 5000, 2 + kExpectedEndpointTtlMs).kind == PunchAction::None);
	endpoints.Register(peer, 5000, 0, 3 + kExpectedEndpointTtlMs);
	ASSERT_TRUE(endpoints.Take(peer, 5000, 3 + kExpectedEndpointTtlMs).kind == PunchAction::None);
}

TEST(NatServerHolePunch, ADialInFlightToThePunchSourceIsNotRepeated)
{
	ExpectedEndpointRegistry endpoints;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	endpoints.Register(peer, 5000, 4662, 1);
	endpoints.NoteDialled(peer, 5000);
	ASSERT_TRUE(endpoints.Take(peer, 5000, 2).kind == PunchAction::None);
	// The punch consumed the entry: a later one from the same address is unexpected.
	ASSERT_TRUE(endpoints.Take(peer, 5001, 2).kind == PunchAction::None);

	// A punch from another port is a different NAT mapping, so it earns its own dial now.
	endpoints.Register(peer, 5000, 4662, 3);
	endpoints.NoteDialled(peer, 5000);
	const PunchAction other = endpoints.Take(peer, 5001, 4);
	ASSERT_TRUE(other.kind == PunchAction::DialNow);
	ASSERT_EQUALS((std::uint16_t)4662, other.tcpPort);

	// An endpoint nobody dialled waits for a stream from the peer before dialling back.
	endpoints.Register(peer, 5000, 4662, 5);
	ASSERT_TRUE(endpoints.Take(peer, 5000, 6).kind == PunchAction::DialLater);

	// Noting a dial for an address that was never registered changes nothing.
	endpoints.NoteDialled(peer, 5000);
	ASSERT_TRUE(endpoints.Take(peer, 5000, 7).kind == PunchAction::None);
}

TEST(NatServerHolePunch, DialBacksWaitForTheirDelayAndAreTakenOnce)
{
	DialBackSchedule dialBacks;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	const IPv4 other{ { 192, 0, 2, 2 } };
	ASSERT_TRUE(dialBacks.TakeDue(0).empty());
	dialBacks.Schedule(peer, 4662, 5000, 10);
	dialBacks.Schedule(other, 4663, 5001, 11);
	ASSERT_TRUE(dialBacks.TakeDue(10 + kDialBackDelayMs - 1).empty());
	auto due = dialBacks.TakeDue(10 + kDialBackDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_TRUE(due[0].peerIP == peer);
	ASSERT_EQUALS((std::uint16_t)4662, due[0].tcpPort);
	ASSERT_EQUALS((std::uint16_t)5000, due[0].udpPort);
	due = dialBacks.TakeDue(11 + kDialBackDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_TRUE(due[0].peerIP == other);
	ASSERT_TRUE(dialBacks.TakeDue(100000).empty());

	// A newer punch from the same address replaces the one still waiting.
	dialBacks.Schedule(peer, 4662, 5000, 200);
	dialBacks.Schedule(peer, 4662, 5002, 201);
	due = dialBacks.TakeDue(201 + kDialBackDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_EQUALS((std::uint16_t)5002, due[0].udpPort);

	for (std::size_t i = 0; i <= kMaxDialBacks; ++i) {
		dialBacks.Schedule({ { 198, 51, 100, static_cast<std::uint8_t>(i) } }, 4662, 5000, 300);
	}
	ASSERT_EQUALS(kMaxDialBacks, dialBacks.TakeDue(300 + kDialBackDelayMs).size());
}

TEST(NatServerHolePunch, KeepsLowIdServerSourcesOnlyFromOurOwnCapableServer)
{
	LowIdServerSourceFacts facts;
	facts.originIsLocalServer = true;
	facts.sourceServerIsOurCurrentServer = true;
	facts.weAreLowId = true;
	facts.serverAnnouncesHolePunch = true;
	ASSERT_TRUE(ShouldKeepLowIdServerSource(facts));

	LowIdServerSourceFacts notLocalServer = facts;
	notLocalServer.originIsLocalServer = false;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(notLocalServer));

	LowIdServerSourceFacts notOurServer = facts;
	notOurServer.sourceServerIsOurCurrentServer = false;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(notOurServer));

	LowIdServerSourceFacts notLowId = facts;
	notLowId.weAreLowId = false;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(notLowId));

	LowIdServerSourceFacts notCapable = facts;
	notCapable.serverAnnouncesHolePunch = false;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(notCapable));
}

TEST(NatServerHolePunch, KeepsALowIdSourceOfAnotherServerThatTakesCrossServerRequests)
{
	LowIdServerSourceFacts facts;
	facts.weAreLowId = true;
	facts.wakeKeepaliveAnnounced = true;
	facts.sourceServerTakesForeignCallback = true;
	// From source exchange or another server's answer: neither origin nor server is ours.
	ASSERT_TRUE(ShouldKeepLowIdServerSource(facts));

	LowIdServerSourceFacts notAnnounced = facts;
	notAnnounced.wakeKeepaliveAnnounced = false;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(notAnnounced));

	LowIdServerSourceFacts serverDoesNotTakeThem = facts;
	serverDoesNotTakeThem.sourceServerTakesForeignCallback = false;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(serverDoesNotTakeThem));

	// The request needs no LowID of ours, nor a session: our ID is stale while we are logged out.
	LowIdServerSourceFacts noLowId = facts;
	noLowId.weAreLowId = false;
	ASSERT_TRUE(ShouldKeepLowIdServerSource(noLowId));

	// A source on our own server is the same-server rule's alone.
	LowIdServerSourceFacts ourServer = facts;
	ourServer.sourceServerIsOurCurrentServer = true;
	ASSERT_FALSE(ShouldKeepLowIdServerSource(ourServer));
}

namespace
{
struct FakeServer
{
	std::uint32_t ip;
	std::uint16_t port;
	std::uint32_t GetIP() const { return ip; }
	std::uint16_t GetPort() const { return port; }
};
struct FakeServerSocket
{
	FakeServer *cur_server;
};
} // namespace

TEST(NatServerHolePunch, AServerWeAreLoggingInToIsNotAskedAcrossServers)
{
	FakeServer target{ 0x0a000001, 4661 };
	FakeServer other{ 0x0a000002, 4661 };
	FakeServerSocket toOther{ &other };
	FakeServerSocket toTarget{ &target };
	FakeServerSocket unresolved{ nullptr };
	std::map<std::uint64_t, FakeServerSocket *> attempts;
	const auto serverOf = [](const FakeServerSocket &socket) { return socket.cur_server; };
	ASSERT_FALSE(ServerEndpoint::IsLoginAttemptTo(attempts, serverOf, target.ip, target.port));

	attempts[1] = &toOther;
	attempts[2] = &unresolved;
	attempts[3] = nullptr;
	ASSERT_FALSE(ServerEndpoint::IsLoginAttemptTo(attempts, serverOf, target.ip, target.port));
	// The same address on another port is another server.
	ASSERT_FALSE(ServerEndpoint::IsLoginAttemptTo(attempts, serverOf, other.ip, 4242));

	attempts[4] = &toTarget;
	ASSERT_TRUE(ServerEndpoint::IsLoginAttemptTo(attempts, serverOf, target.ip, target.port));
}

TEST(NatServerHolePunch, AServerTakesCrossServerRequestsOnlyWithItsFlagAndAKey)
{
	NatCallback::ForeignServerFacts facts;
	facts.inServerList = true;
	facts.udpFlags = 0x100000 | 0x200;
	facts.serverKeyUdp = 42;
	facts.supportsObfuscationUdp = true;
	facts.cryptLayerUdpEnabled = true;
	ASSERT_TRUE(NatCallback::ServerTakesForeignCallback(facts));

	// A source's server address is learnt from a peer: only one we list ourselves is asked.
	NatCallback::ForeignServerFacts notListed = facts;
	notListed.inServerList = false;
	ASSERT_FALSE(NatCallback::ServerTakesForeignCallback(notListed));

	NatCallback::ForeignServerFacts noFlag = facts;
	noFlag.udpFlags = 0x200;
	ASSERT_FALSE(NatCallback::ServerTakesForeignCallback(noFlag));

	NatCallback::ForeignServerFacts noKey = facts;
	noKey.serverKeyUdp = 0;
	ASSERT_FALSE(NatCallback::ServerTakesForeignCallback(noKey));

	NatCallback::ForeignServerFacts noObfuscation = facts;
	noObfuscation.supportsObfuscationUdp = false;
	ASSERT_FALSE(NatCallback::ServerTakesForeignCallback(noObfuscation));

	NatCallback::ForeignServerFacts cryptOff = facts;
	cryptOff.cryptLayerUdpEnabled = false;
	ASSERT_FALSE(NatCallback::ServerTakesForeignCallback(cryptOff));
}

TEST(NatServerHolePunch, OnlyAServerWithThePunchWakeFlagWaitsForTheWakeKeepalive)
{
	ASSERT_TRUE(ServerWaitsForWakeKeepalive(0x100000, 0));
	ASSERT_TRUE(ServerWaitsForWakeKeepalive(0x100000 | 0x20000 | 0x1000, 0x100000));
	ASSERT_FALSE(ServerWaitsForWakeKeepalive(0x20000 | 0x1000, 0));
	ASSERT_FALSE(ServerWaitsForWakeKeepalive(0, 0));
}

TEST(NatServerHolePunch, AnEnodeServerWaitsForTheWakeKeepaliveInItsUdpWordOnly)
{
	// eNode-go v0.5.40 and older: the NAT callback in both words, the extension in the UDP word only.
	ASSERT_TRUE(ServerWaitsForWakeKeepalive(0x1000, 0x1000 | 0x100000));
	// Lugdunum's UDP word has no 0x100000.
	ASSERT_FALSE(ServerWaitsForWakeKeepalive(0x1000, 0x17FB));
}

TEST(NatServerHolePunch, ObfuscatesTheKeepaliveOnlyWithAWakeKeepaliveAndAUdpKey)
{
	KeepaliveCryptFacts facts;
	facts.wakeKeepaliveActive = true;
	facts.cryptLayerUdpEnabled = true;
	facts.serverKeyUdp = 42;
	facts.serverSupportsObfuscationUdp = true;
	ASSERT_TRUE(ShouldObfuscateKeepalive(facts));

	// An older ed2k-server reads only a plain 0x9F.
	KeepaliveCryptFacts noWakeKeepalive = facts;
	noWakeKeepalive.wakeKeepaliveActive = false;
	ASSERT_FALSE(ShouldObfuscateKeepalive(noWakeKeepalive));

	// Without the key it stays plain, which the server still accepts until a first obfuscated one.
	KeepaliveCryptFacts noKey = facts;
	noKey.serverKeyUdp = 0;
	ASSERT_FALSE(ShouldObfuscateKeepalive(noKey));
	KeepaliveCryptFacts noCryptLayer = facts;
	noCryptLayer.cryptLayerUdpEnabled = false;
	ASSERT_FALSE(ShouldObfuscateKeepalive(noCryptLayer));
	KeepaliveCryptFacts noServerObfuscation = facts;
	noServerObfuscation.serverSupportsObfuscationUdp = false;
	ASSERT_FALSE(ShouldObfuscateKeepalive(noServerObfuscation));
}

TEST(NatServerHolePunch, AProofKeepaliveStaysPlainAndAwaitsNoKey)
{
	KeepaliveCryptFacts facts;
	facts.wakeKeepaliveActive = true;
	facts.cryptLayerUdpEnabled = true;
	facts.serverKeyUdp = 42;
	facts.serverSupportsObfuscationUdp = true;
	facts.keepaliveProof = true;
	ASSERT_FALSE(ShouldObfuscateKeepalive(facts));

	KeepaliveCryptFacts noKey = facts;
	noKey.serverKeyUdp = 0;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(noKey));
}

TEST(NatServerHolePunch, UnderRequireTheKeepaliveIsObfuscatedOrWaitsForTheKey)
{
	KeepaliveCryptFacts facts;
	facts.wakeKeepaliveActive = true;
	facts.cryptLayerUdpEnabled = true;
	facts.serverKeyUdp = 42;
	facts.serverSupportsObfuscationUdp = true;
	facts.obfuscationRequired = true;
	ASSERT_TRUE(ShouldObfuscateKeepalive(facts));

	// A proof goes obfuscated too, also to a proof server that has no wake keepalive on.
	KeepaliveCryptFacts proof = facts;
	proof.keepaliveProof = true;
	ASSERT_TRUE(ShouldObfuscateKeepalive(proof));
	proof.wakeKeepaliveActive = false;
	ASSERT_TRUE(ShouldObfuscateKeepalive(proof));

	// Without the key none goes, and the key is recovered so the next one can.
	KeepaliveCryptFacts noKey = facts;
	noKey.serverKeyUdp = 0;
	ASSERT_FALSE(ShouldObfuscateKeepalive(noKey));
	ASSERT_TRUE(KeepaliveAwaitsServerKey(noKey));
	proof.serverKeyUdp = 0;
	ASSERT_TRUE(KeepaliveAwaitsServerKey(proof));

	// An older server, or one without UDP obfuscation, never gets one, and no key changes that.
	KeepaliveCryptFacts older = noKey;
	older.wakeKeepaliveActive = false;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(older));
	KeepaliveCryptFacts noServerObfuscation = noKey;
	noServerObfuscation.serverSupportsObfuscationUdp = false;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(noServerObfuscation));
}

TEST(NatServerHolePunch, AWakeSendsThreeKeepalivesHalfASecondApart)
{
	KeepaliveBurst burst;
	ASSERT_EQUALS((std::size_t)0, burst.TakeDue(0));
	burst.Start(100);
	ASSERT_EQUALS((std::size_t)1, burst.TakeDue(100));
	ASSERT_EQUALS((std::size_t)0, burst.TakeDue(599));
	ASSERT_EQUALS((std::size_t)1, burst.TakeDue(600));
	ASSERT_EQUALS((std::size_t)1, burst.TakeDue(1100));
	ASSERT_EQUALS((std::size_t)0, burst.TakeDue(5000));

	// A late tick sends whatever is due at once, never more than was scheduled.
	burst.Start(10000);
	ASSERT_EQUALS((std::size_t)3, burst.TakeDue(20000));
}

TEST(NatServerHolePunch, KeepaliveBurstsStayBounded)
{
	KeepaliveBurst burst;
	for (int i = 0; i < 100; ++i) {
		burst.Start(0);
	}
	ASSERT_TRUE(burst.TakeDue(10000) <= kMaxPendingBurstKeepalives);
}

TEST(NatServerHolePunch, OnlyAServerThatRunsTheLowIdPunchWakesWithARequesterId)
{
	const auto tcp = EWakeChannel::Tcp;
	// Requester ID 0 is a cross-server wake on every wake-keepalive server.
	ASSERT_TRUE(ShouldAnswerWakeWithKeepalive(tcp, true, 0, true));
	ASSERT_TRUE(ShouldAnswerWakeWithKeepalive(tcp, true, 0, false));
	// A 0x37 with a requester ID can be a 0x60 wake, so it waits for the 0x61.
	ASSERT_TRUE(ShouldAnswerWakeWithKeepalive(tcp, true, 6204633, true));
	// A server that runs no 0x60: the same 0x37 is a NAT callback, dialled at once.
	ASSERT_FALSE(ShouldAnswerWakeWithKeepalive(tcp, true, 6204633, false));
	// Without an active wake keepalive every 0x37 is dialled.
	ASSERT_FALSE(ShouldAnswerWakeWithKeepalive(tcp, false, 0, true));
}

// A UDP 0xA7 is a wake only with requester ID 0; with an ID it answers our own 0xA6.
TEST(NatServerHolePunch, AUdpCallbackIsAWakeOnlyWithRequesterIdZero)
{
	const auto udp = EWakeChannel::Udp;
	for (const bool runsLowIdPunch : { true, false }) {
		ASSERT_TRUE(ShouldAnswerWakeWithKeepalive(udp, true, 0, runsLowIdPunch));
		ASSERT_FALSE(ShouldAnswerWakeWithKeepalive(udp, true, 6204633, runsLowIdPunch));
		ASSERT_FALSE(ShouldAnswerWakeWithKeepalive(udp, false, 0, runsLowIdPunch));
	}
}

TEST(NatServerHolePunch, AForeignWakeWaitsToBeDialledAndIsNeverHandedBack)
{
	// Requester ID 0 on an extension server is a cross-server request: no 0x61 follows, and the
	// target waits for the requester's dial instead of falling back to its own.
	PendingWakeSet<int> wakes;
	wakes.Add(0, 1, 0);
	ASSERT_TRUE(wakes.TakeExpired(kWakeInfoTimeoutMs).empty());
	ASSERT_FALSE(wakes.Resolve(0));
}

TEST(NatServerHolePunch, AWakeIsResolvedByTheInfoThatNamesItsRequester)
{
	PendingWakeSet<int> wakes;
	wakes.Add(41, 1, 0);
	wakes.Add(43, 3, 0);
	ASSERT_TRUE(wakes.Resolve(41));
	ASSERT_FALSE(wakes.Resolve(41));
	ASSERT_FALSE(wakes.Resolve(45));
	const std::vector<int> expired = wakes.TakeExpired(kWakeInfoTimeoutMs);
	ASSERT_EQUALS((std::size_t)1, expired.size());
	ASSERT_EQUALS(3, expired[0]);
}

TEST(NatServerHolePunch, AnUnansweredWakeExpiresOnceAfterItsTimeout)
{
	PendingWakeSet<int> wakes;
	wakes.Add(41, 1, 10);
	ASSERT_TRUE(wakes.TakeExpired(10 + kWakeInfoTimeoutMs - 1).empty());
	ASSERT_EQUALS((std::size_t)1, wakes.TakeExpired(10 + kWakeInfoTimeoutMs).size());
	ASSERT_TRUE(wakes.TakeExpired(10 + 2 * kWakeInfoTimeoutMs).empty());

	// A repeated wake for the same requester replaces the earlier one and restarts its wait.
	wakes.Add(41, 1, 100);
	wakes.Add(41, 2, 200);
	ASSERT_TRUE(wakes.TakeExpired(100 + kWakeInfoTimeoutMs).empty());
	const std::vector<int> latest = wakes.TakeExpired(200 + kWakeInfoTimeoutMs);
	ASSERT_EQUALS((std::size_t)1, latest.size());
	ASSERT_EQUALS(2, latest[0]);
}

TEST(NatServerHolePunch, PendingWakesStayBounded)
{
	PendingWakeSet<int> wakes;
	for (std::uint32_t id = 1; id <= 100; ++id) {
		wakes.Add(id, static_cast<int>(id), 0);
	}
	ASSERT_TRUE(wakes.TakeExpired(kWakeInfoTimeoutMs).size() <= kMaxPendingWakes);
}

namespace
{
Hash FilledHash(std::uint8_t value)
{
	Hash hash;
	hash.fill(value);
	return hash;
}
} // namespace

TEST(NatServerHolePunch, EachRendezvousCountsOneAttemptPerPathAndPeer)
{
	RendezvousOutcomes outcomes;
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 0));
	// A resend or a second notice for the same peer is the same rendezvous.
	ASSERT_FALSE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 10));
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 2, FilledHash(2), 10));
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::NatCallback, 1, std::nullopt, 10));
}

TEST(NatServerHolePunch, AHelloFromTheRendezvousPeerIsOneSuccessOnItsPath)
{
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 0);
	ASSERT_FALSE(outcomes.TakeSuccess(2, FilledHash(1), 10).has_value());
	const std::optional<RendezvousPath> path = outcomes.TakeSuccess(1, FilledHash(1), 10);
	ASSERT_TRUE(path == RendezvousPath::ServerPunch);
	// A second stream to the same peer is not another success.
	ASSERT_FALSE(outcomes.TakeSuccess(1, FilledHash(1), 20).has_value());
	// And the next rendezvous with it counts again.
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 30));
}

TEST(NatServerHolePunch, AHelloWithAnotherHashIsNotTheRendezvousPeer)
{
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 0);
	ASSERT_FALSE(outcomes.TakeSuccess(1, FilledHash(9), 10).has_value());
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(1), 10) == RendezvousPath::ServerPunch);
}

TEST(NatServerHolePunch, ARendezvousWithoutAHashMatchesByAddress)
{
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::NatCallback, 1, std::nullopt, 0);
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(7), 10) == RendezvousPath::NatCallback);
}

TEST(NatServerHolePunch, AStreamOverIPv6MatchesItsRendezvousByTheHashAlone)
{
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 0);
	outcomes.NoteAttempt(RendezvousPath::NatCallback, 2, std::nullopt, 0);
	ASSERT_FALSE(outcomes.TakeSuccessByHash(FilledHash(9), 10).has_value());
	ASSERT_TRUE(outcomes.TakeSuccessByHash(FilledHash(1), 10) == RendezvousPath::ServerPunch);
	ASSERT_FALSE(outcomes.TakeSuccessByHash(FilledHash(1), 20).has_value());
	// A rendezvous that named no hash has only an address, which an IPv6 stream cannot match.
	ASSERT_FALSE(outcomes.TakeSuccessByHash(FilledHash(7), 20).has_value());
	ASSERT_TRUE(outcomes.TakeSuccess(2, FilledHash(7), 20) == RendezvousPath::NatCallback);
}

TEST(NatServerHolePunch, AnIPv6OnlyInfoIsNotedWithNoIPv4AndItsStreamCompletesIt)
{
	RendezvousOutcomes outcomes;
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 0, FilledHash(3), 0));
	// The record holds no address, and a stream without a record reads as a server punch too.
	ASSERT_FALSE(outcomes.LatestPath(CNetworkAddress::FromString("2001:4860::1"), 10).has_value());
	ASSERT_TRUE(AcceptedRendezvousOpener(std::nullopt) == EConnectionOpener::AcceptedRendezvous);
	ASSERT_TRUE(outcomes.TakeSuccessByHash(FilledHash(3), 10) == RendezvousPath::ServerPunch);
}

TEST(NatServerHolePunch, AnUnansweredRendezvousExpires)
{
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 0);
	ASSERT_FALSE(outcomes.TakeSuccess(1, FilledHash(1), kRendezvousOutcomeTtlMs).has_value());
	ASSERT_TRUE(
		outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), kRendezvousOutcomeTtlMs));
}

// A stream accepted from an expected peer takes the path of its latest live rendezvous.
TEST(NatServerHolePunch, AnAcceptedStreamIsNamedByItsLatestRendezvous)
{
	RendezvousOutcomes outcomes;
	const auto opener = [&outcomes](std::uint32_t ip, std::uint64_t now) {
		return AcceptedRendezvousOpener(
			outcomes.LatestPath(CNetworkAddress::FromIPv4NetworkOrder(ip), now));
	};
	ASSERT_TRUE(opener(1, 0) == EConnectionOpener::AcceptedRendezvous);
	outcomes.NoteAttempt(RendezvousPath::KadBuddy, 1, FilledHash(1), 0);
	ASSERT_TRUE(opener(1, 10) == EConnectionOpener::AcceptedKadRendezvous);
	outcomes.NoteAttempt(RendezvousPath::NatCallback, 1, std::nullopt, 20);
	ASSERT_TRUE(opener(1, 30) == EConnectionOpener::AcceptedNatCallbackRendezvous);
	outcomes.NoteAttempt(RendezvousPath::ServerPunch, 2, FilledHash(2), 20);
	ASSERT_TRUE(opener(2, 30) == EConnectionOpener::AcceptedRendezvous);
	// Once the rendezvous is over, it no longer explains a stream.
	ASSERT_TRUE(opener(1, 20 + kRendezvousOutcomeTtlMs) == EConnectionOpener::AcceptedRendezvous);
}

// The Kad rendezvous whose IPv6 handoff brought the stream names it, not a server punch.
TEST(NatServerHolePunch, AnAcceptedIPv6StreamIsNamedByTheRendezvousThatNamedItsAddress)
{
	const auto requester = CNetworkAddress::FromString("2001:4860::1");
	const auto stranger = CNetworkAddress::FromString("2001:4860::2");
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::KadBuddy, 1, FilledHash(1), 0);
	ASSERT_FALSE(outcomes.LatestPath(requester, 10).has_value());
	outcomes.NoteIPv6(RendezvousPath::KadBuddy, FilledHash(1), requester);
	ASSERT_TRUE(AcceptedRendezvousOpener(outcomes.LatestPath(requester, 10)) ==
		    EConnectionOpener::AcceptedKadRendezvous);
	ASSERT_FALSE(outcomes.LatestPath(stranger, 10).has_value());
	// Its IPv4 still names it too.
	ASSERT_TRUE(outcomes.LatestPath(CNetworkAddress::FromIPv4NetworkOrder(1), 10) ==
		    RendezvousPath::KadBuddy);
	// Another path or hash leaves the record alone.
	outcomes.NoteIPv6(RendezvousPath::DirectUdp, FilledHash(1), stranger);
	outcomes.NoteIPv6(RendezvousPath::KadBuddy, FilledHash(2), stranger);
	ASSERT_FALSE(outcomes.LatestPath(stranger, 10).has_value());
	ASSERT_FALSE(outcomes.LatestPath(requester, kRendezvousOutcomeTtlMs).has_value());
}

// Both sides of a NAT callback dial, so a second stream may come after the hello that completed it.
TEST(NatServerHolePunch, ASecondStreamKeepsTheNameOfItsCompletedRendezvous)
{
	const auto peer = CNetworkAddress::FromIPv4NetworkOrder(1);
	RendezvousOutcomes outcomes;
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::NatCallback, 1, FilledHash(1), 0));
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(1), 10) == RendezvousPath::NatCallback);
	ASSERT_TRUE(outcomes.LatestPath(peer, 20) == RendezvousPath::NatCallback);
	// It is no second success, and it does not hide the next rendezvous.
	ASSERT_FALSE(outcomes.TakeSuccess(1, FilledHash(1), 20).has_value());
	ASSERT_FALSE(outcomes.TakeSuccessByHash(FilledHash(1), 20).has_value());
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::NatCallback, 1, FilledHash(1), 30));
	ASSERT_EQUALS(std::size_t(1), outcomes.Size());
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(1), 40) == RendezvousPath::NatCallback);
	ASSERT_FALSE(outcomes.LatestPath(peer, 30 + kRendezvousOutcomeTtlMs).has_value());
}

TEST(NatServerHolePunch, PendingRendezvousStayBounded)
{
	RendezvousOutcomes outcomes;
	for (std::uint32_t ip = 1; ip <= 1000; ++ip) {
		outcomes.NoteAttempt(RendezvousPath::ServerPunch, ip, std::nullopt, 0);
	}
	ASSERT_TRUE(outcomes.Size() <= kMaxPendingRendezvous);
	ASSERT_TRUE(outcomes.TakeSuccess(1000, FilledHash(1), 1) == RendezvousPath::ServerPunch);
}

TEST(NatServerHolePunch, TwoPeersBehindOneAddressAreTwoRendezvous)
{
	RendezvousOutcomes outcomes;
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(1), 0));
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(2), 0));
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(2), 10) == RendezvousPath::ServerPunch);
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(1), 10) == RendezvousPath::ServerPunch);
	ASSERT_FALSE(outcomes.TakeSuccess(1, FilledHash(1), 10).has_value());
}

TEST(NatServerHolePunch, AHelloPrefersTheRendezvousThatNamedItsHash)
{
	RendezvousOutcomes outcomes;
	outcomes.NoteAttempt(RendezvousPath::NatCallback, 1, std::nullopt, 0);
	outcomes.NoteAttempt(RendezvousPath::ServerPunch, 1, FilledHash(2), 0);
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(2), 10) == RendezvousPath::ServerPunch);
	ASSERT_TRUE(outcomes.TakeSuccess(1, FilledHash(3), 10) == RendezvousPath::NatCallback);
}

TEST(NatServerHolePunch, ACallbackRequestIsAnsweredOnceWithinItsWindow)
{
	NatCallback::PendingCallbackRequest request;
	ASSERT_FALSE(request.TakeAnswered(0));
	request.NoteSent(100);
	ASSERT_TRUE(request.TakeAnswered(100 + kRendezvousOutcomeTtlMs - 1));
	ASSERT_FALSE(request.TakeAnswered(100 + kRendezvousOutcomeTtlMs - 1));

	request.NoteSent(1000);
	ASSERT_FALSE(request.TakeAnswered(1000 + kRendezvousOutcomeTtlMs));
}

TEST(NatServerHolePunch, AnUnansweredCallbackRequestIsSentAgainEvery5sFourTimesAtMost)
{
	NatCallback::PendingCallbackRequest request;
	ASSERT_FALSE(request.ResendDue(NatCallback::kCallbackResendAfterMs));
	request.NoteSent(100);
	ASSERT_EQUALS((std::uint64_t)5'000, NatCallback::kCallbackResendAfterMs);
	ASSERT_EQUALS(4u, NatCallback::kMaxCallbackResends);
	std::uint64_t last = 100;
	for (unsigned copy = 0; copy < NatCallback::kMaxCallbackResends; ++copy) {
		// Each copy waits as long again, from the one before.
		ASSERT_FALSE(request.ResendDue(last + NatCallback::kCallbackResendAfterMs - 1));
		ASSERT_TRUE(request.ResendDue(last + NatCallback::kCallbackResendAfterMs));
		last += NatCallback::kCallbackResendAfterMs;
		request.NoteResent(last);
	}
	ASSERT_EQUALS((std::uint64_t)20'100, last);
	ASSERT_FALSE(request.ResendDue(1'000'000));
	// A new request starts its own copies.
	request.NoteSent(2'000'000);
	ASSERT_TRUE(request.ResendDue(2'000'000 + NatCallback::kCallbackResendAfterMs));
}

TEST(NatServerHolePunch, TheSourcesHelloEndsTheResends)
{
	NatCallback::PendingCallbackRequest request;
	request.NoteSent(0);
	request.NoteResent(NatCallback::kCallbackResendAfterMs);
	// The answer window runs from the last copy.
	ASSERT_TRUE(request.TakeAnswered(NatCallback::kCallbackResendAfterMs + kRendezvousOutcomeTtlMs - 1));
	ASSERT_FALSE(request.ResendDue(NatCallback::kCallbackResendAfterMs * 3));
}

TEST(NatServerHolePunch, AReverseForwardEndsTheWaitForIt)
{
	NatCallback::RequestedCallbackTargets targets;
	ASSERT_FALSE(targets.Awaits(7, 0));
	targets.Note(7, 0);
	ASSERT_TRUE(targets.Awaits(7, 10));
	ASSERT_FALSE(targets.Awaits(8, 10));
	ASSERT_TRUE(targets.Take(7, 10));
	ASSERT_FALSE(targets.Awaits(7, 10));
	// A new request waits for its own reverse.
	targets.Note(7, 20);
	ASSERT_TRUE(targets.Awaits(7, 30));
	targets.Note(9, 0);
	ASSERT_TRUE(targets.Awaits(9, kRendezvousOutcomeTtlMs - 1));
	ASSERT_FALSE(targets.Awaits(9, kRendezvousOutcomeTtlMs));
}

TEST(NatServerHolePunch, ACallbackFromATargetWeAskedAboutIsTheReverseOfOurRequest)
{
	NatCallback::RequestedCallbackTargets targets;
	targets.Note(7, 0);
	ASSERT_FALSE(targets.Take(8, 10));
	ASSERT_TRUE(targets.Take(7, 10));
	// The target sends its reverse again: that copy is ours too, not a new requester's.
	ASSERT_TRUE(targets.Take(7, 5'000));
	ASSERT_FALSE(targets.Awaits(7, 5'000));
	ASSERT_FALSE(targets.Take(7, kRendezvousOutcomeTtlMs));
}

TEST(NatServerHolePunch, ARequestedTargetExpires)
{
	NatCallback::RequestedCallbackTargets targets;
	targets.Note(7, 0);
	ASSERT_FALSE(targets.Take(7, kRendezvousOutcomeTtlMs));
}

TEST(NatServerHolePunch, RequestedTargetsStayBounded)
{
	NatCallback::RequestedCallbackTargets targets;
	for (std::uint32_t id = 1; id <= 1000; ++id) {
		targets.Note(id, 0);
	}
	ASSERT_TRUE(targets.Size() <= kMaxPendingRendezvous);
	ASSERT_TRUE(targets.Take(1000, 1));
}

namespace
{
constexpr std::uint32_t kForeignServer = 0x0A000001;
constexpr std::uint32_t kOtherServer = 0x0A000002;

Hash ForeignHash(std::uint8_t value)
{
	Hash hash;
	hash.fill(value);
	return hash;
}
} // namespace

TEST(NatServerHolePunch, BuildsTheCrossServerRequestWithRequesterIdZeroAndOurHash)
{
	const auto ours = ForeignHash(0x5A);
	const auto bytes = NatCallback::BuildForeignCallbackRequest(0x01020305, 0x03, ours);
	ASSERT_EQUALS(25, static_cast<int>(bytes.size()));
	ASSERT_EQUALS(0x05, static_cast<int>(bytes[0]));
	ASSERT_EQUALS(0x01, static_cast<int>(bytes[3]));
	for (int i = 4; i < 8; ++i) {
		ASSERT_EQUALS(0, static_cast<int>(bytes[i]));
	}
	ASSERT_EQUALS(0x03, static_cast<int>(bytes[8]));
	ASSERT_TRUE(std::equal(ours.begin(), ours.end(), bytes.begin() + 9));
}

// The hash only keys obfuscated punches, so it is not given away without the crypt layer.
TEST(NatServerHolePunch, LeavesOurHashOutOfTheCrossServerRequestWithoutTheCryptLayer)
{
	const auto bytes = NatCallback::BuildForeignCallbackRequest(0x01020305, 0x00, ForeignHash(0x5A));
	ASSERT_EQUALS(9, static_cast<int>(bytes.size()));
	ASSERT_EQUALS(0, static_cast<int>(bytes[8]));
}

TEST(NatServerHolePunch, ParsesOnlyAnAnswerOfExactly27Bytes)
{
	std::array<std::uint8_t, 28> bytes{};
	PokeUInt32(bytes.data(), 0x0B000001);
	PokeUInt16(bytes.data() + 4, 4672);
	PokeUInt32(bytes.data() + 6, 0x01020305);
	bytes[10] = 0x81;
	std::fill(bytes.begin() + 11, bytes.begin() + 27, 0x44);

	const auto answer = NatCallback::ParseForeignCallbackAnswer(bytes.data(), 27);
	ASSERT_TRUE(answer.has_value());
	ASSERT_EQUALS((std::uint32_t)0x0B000001, answer->targetIp);
	ASSERT_EQUALS((std::uint16_t)4672, answer->targetUdpPort);
	ASSERT_EQUALS((std::uint32_t)0x01020305, answer->targetId);
	ASSERT_EQUALS(0x81, static_cast<int>(answer->crypt));
	ASSERT_TRUE(answer->targetHash == ForeignHash(0x44));
	// Punched and dialled with the answer's hash and its crypt bits, masked to 0x07.
	const NatPunch::VouchedPeer peer = answer->Peer();
	ASSERT_TRUE(peer.userHash == ForeignHash(0x44));
	ASSERT_TRUE(peer.cryptOptions == std::optional<std::uint8_t>(0x01));
	ASSERT_TRUE(peer.CryptHash() == std::optional<NatPunch::Hash>(ForeignHash(0x44)));

	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswer(bytes.data(), 26).has_value());
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswer(bytes.data(), 28).has_value());
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswer(nullptr, 27).has_value());
}

TEST(NatServerHolePunch, RefusesACrossServerAnswerWithoutATargetPort)
{
	std::array<std::uint8_t, 27> bytes{};
	PokeUInt32(bytes.data(), 0x0B000001);
	PokeUInt32(bytes.data() + 6, 0x01020305);
	std::fill(bytes.begin() + 11, bytes.end(), 0x44);

	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswer(bytes.data(), bytes.size()).has_value());
	PokeUInt16(bytes.data() + 4, 4672);
	ASSERT_TRUE(NatCallback::ParseForeignCallbackAnswer(bytes.data(), bytes.size()).has_value());
}

TEST(NatServerHolePunch, RequestsACrossServerCallbackOnlyForAnOddLowIdOnAServerThatTakesIt)
{
	NatCallback::ForeignRequestFacts facts;
	facts.sourceId = 201;
	facts.sourceServerIsOurs = false;
	facts.serverTakesForeignCallback = true;
	facts.ourUdpPort = 4672;
	ASSERT_TRUE(NatCallback::ShouldRequestForeignCallback(facts));

	NatCallback::ForeignRequestFacts sameServer = facts;
	sameServer.sourceServerIsOurs = true;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(sameServer));

	NatCallback::ForeignRequestFacts serverDoesNotTakeIt = facts;
	serverDoesNotTakeIt.serverTakesForeignCallback = false;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(serverDoesNotTakeIt));

	NatCallback::ForeignRequestFacts evenTarget = facts;
	evenTarget.sourceId = 200;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(evenTarget));

	NatCallback::ForeignRequestFacts highIdSource = facts;
	highIdSource.sourceId = 20000001;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(highIdSource));

	NatCallback::ForeignRequestFacts noUdpPort = facts;
	noUdpPort.ourUdpPort = 0;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(noUdpPort));
}

TEST(NatServerHolePunch, UnderRequireASourceWithUnknownCryptOptionsIsStillAsked)
{
	NatCallback::ForeignRequestFacts facts;
	facts.sourceId = 201;
	facts.serverTakesForeignCallback = true;
	facts.ourUdpPort = 4672;
	facts.weSupportCryptLayer = true;
	facts.weRequireCryptLayer = true;
	// Known to lack the crypt layer: the server would answer nothing.
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(facts));
	// From a server's UDP source answer (0x9B), with no crypt options: the server's answer decides.
	facts.sourceCryptUnknown = true;
	ASSERT_TRUE(NatCallback::ShouldRequestForeignCallback(facts));
	// A source that requires the crypt layer still needs ours.
	NatCallback::ForeignRequestFacts weLackIt;
	weLackIt.sourceId = 201;
	weLackIt.serverTakesForeignCallback = true;
	weLackIt.ourUdpPort = 4672;
	weLackIt.sourceSupportsCryptLayer = true;
	weLackIt.sourceRequiresCryptLayer = true;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(weLackIt));
}

TEST(NatServerHolePunch, ACrossServerAnswerIsTakenOnceForItsPendingTarget)
{
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 0));
	// The same target is not asked twice while its answer is pending.
	ASSERT_FALSE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 10));

	ASSERT_FALSE(requests.TakeAnswer(kOtherServer, 201, ForeignHash(1), 100).has_value());
	ASSERT_FALSE(requests.TakeAnswer(kForeignServer, 203, ForeignHash(1), 100).has_value());
	const auto taken = requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), 100);
	ASSERT_TRUE(taken.has_value());
	ASSERT_EQUALS((std::uint16_t)4662, taken->sourceTcpPort);
	// The server resends its answer; only the first copy is used.
	ASSERT_FALSE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), 1300).has_value());
}

TEST(NatServerHolePunch, ACrossServerAnswerMustCarryTheSourceHashWhenWeKnowIt)
{
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, ForeignHash(7), 0));
	ASSERT_FALSE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(8), 100).has_value());
	ASSERT_TRUE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(7), 200).has_value());
}

TEST(NatServerHolePunch, AnUnansweredCrossServerTargetCoolsDown)
{
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 0));
	const std::uint64_t timedOut = NatCallback::kForeignRequestTimeoutMs;
	ASSERT_FALSE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), timedOut).has_value());
	ASSERT_FALSE(requests.TryStart(
		kForeignServer, 42, 201, 4662, std::nullopt, NatCallback::kForeignRequestTimeoutMs + 1));
	ASSERT_FALSE(requests.TryStart(kForeignServer,
		42,
		201,
		4662,
		std::nullopt,
		NatCallback::kForeignRequestTimeoutMs + NatCallback::kForeignTargetCooldownMs - 1));
	ASSERT_TRUE(requests.TryStart(kForeignServer,
		42,
		201,
		4662,
		std::nullopt,
		NatCallback::kForeignRequestTimeoutMs + NatCallback::kForeignTargetCooldownMs));
}

TEST(NatServerHolePunch, CrossServerRequestsStayBelowTheServerRateLimit)
{
	NatCallback::ForeignCallbackRequests requests;
	for (std::uint32_t target = 1; target <= NatCallback::kForeignRequestBurst; ++target) {
		ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 2 * target + 1, 4662, std::nullopt, 0));
	}
	ASSERT_FALSE(requests.TryStart(kForeignServer, 42, 1001, 4662, std::nullopt, 0));
	// The limit is per server.
	ASSERT_TRUE(requests.TryStart(kOtherServer, 42, 1001, 4662, std::nullopt, 0));
	ASSERT_FALSE(requests.TryStart(
		kForeignServer, 42, 1001, 4662, std::nullopt, NatCallback::kForeignRequestRefillMs - 1));
	ASSERT_TRUE(requests.TryStart(
		kForeignServer, 42, 1001, 4662, std::nullopt, NatCallback::kForeignRequestRefillMs));
}

TEST(NatServerHolePunch, CrossServerTargetsPerServerStayBelowTheServerWindow)
{
	NatCallback::ForeignCallbackRequests requests;
	std::uint64_t now = 0;
	for (std::uint32_t target = 0; target < NatCallback::kForeignTargetsPerWindow; ++target) {
		ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 2 * target + 1, 4662, std::nullopt, now));
		requests.TakeAnswer(kForeignServer, 2 * target + 1, ForeignHash(1), now);
		now += NatCallback::kForeignRequestRefillMs;
	}
	ASSERT_FALSE(requests.TryStart(kForeignServer, 42, 9001, 4662, std::nullopt, now));
	ASSERT_TRUE(requests.TryStart(kForeignServer,
		42,
		9001,
		4662,
		std::nullopt,
		NatCallback::kForeignTargetWindowMs + NatCallback::kForeignRequestRefillMs));
}

TEST(NatServerHolePunch, CrossServerTargetLimitCanBeSharedWithUploads)
{
	NatCallback::ForeignCallbackRequests limited;
	std::uint64_t now = 0;
	for (std::uint32_t target = 1; target <= kUploadCallbackForeignTargetShare; ++target) {
		ASSERT_TRUE(limited.TryStart(kForeignServer,
			42,
			target,
			4662,
			std::nullopt,
			now,
			kUploadCallbackForeignTargetShare));
		now += NatCallback::kForeignRequestRefillMs;
	}
	ASSERT_FALSE(limited.TryStart(
		kForeignServer, 42, 16, 4662, std::nullopt, now, kUploadCallbackForeignTargetShare));

	NatCallback::ForeignCallbackRequests defaultLimit;
	now = 0;
	for (std::uint32_t target = 1; target <= NatCallback::kForeignTargetsPerWindow; ++target) {
		ASSERT_TRUE(defaultLimit.TryStart(kForeignServer, 42, target, 4662, std::nullopt, now));
		now += NatCallback::kForeignRequestRefillMs;
	}
	ASSERT_FALSE(defaultLimit.TryStart(kForeignServer, 42, 31, 4662, std::nullopt, now));
}

TEST(NatServerHolePunch, ACrossServerAnswerIsDecryptedWithTheKeyItsRequestWasSentWith)
{
	// Two listed servers can share an IP with different ports, and so different UDP keys.
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 0));
	ASSERT_TRUE(requests.TryStart(kForeignServer, 43, 203, 4662, std::nullopt, 0));
	const std::vector<std::uint32_t> keys = requests.PendingKeysFrom(kForeignServer, 10);
	ASSERT_EQUALS(2, static_cast<int>(keys.size()));
	ASSERT_TRUE(std::find(keys.begin(), keys.end(), 42u) != keys.end());
	ASSERT_TRUE(std::find(keys.begin(), keys.end(), 43u) != keys.end());
	ASSERT_TRUE(requests.PendingKeysFrom(kOtherServer, 10).empty());

	requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), 20);
	ASSERT_EQUALS(2, static_cast<int>(requests.PendingKeysFrom(kForeignServer, 20).size()));
	ASSERT_EQUALS(1,
		static_cast<int>(
			requests.PendingKeysFrom(kForeignServer, 20 + NatCallback::kForeignAnswerResendMs)
				.size()));
}

TEST(NatServerHolePunch, AnAnsweredRequestKeepsItsKeyForTheServerResends)
{
	// The server resends its answer at +1.2 s and +3 s: the copies must still decrypt, then find
	// nothing to take, rather than reach the client path as an unknown packet.
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 0));
	ASSERT_TRUE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), 100).has_value());
	const std::vector<std::uint32_t> keys = requests.PendingKeysFrom(kForeignServer, 3100);
	ASSERT_EQUALS(1, static_cast<int>(keys.size()));
	ASSERT_EQUALS(42u, keys.front());
	ASSERT_FALSE(requests.AnswersPending(kForeignServer, 201, ForeignHash(1), 3100));
	ASSERT_FALSE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), 3100).has_value());
	ASSERT_TRUE(
		requests.PendingKeysFrom(kForeignServer, 100 + NatCallback::kForeignAnswerResendMs).empty());
}

TEST(NatServerHolePunch, NoCrossServerRequestWhenOneSideRequiresTheCryptLayerTheOtherLacks)
{
	// The server sends nothing then, so the request would only spend its budget.
	NatCallback::ForeignRequestFacts facts;
	facts.sourceId = 201;
	facts.serverTakesForeignCallback = true;
	facts.ourUdpPort = 4672;
	ASSERT_TRUE(NatCallback::ShouldRequestForeignCallback(facts));

	NatCallback::ForeignRequestFacts weRequire = facts;
	weRequire.weSupportCryptLayer = true;
	weRequire.weRequireCryptLayer = true;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(weRequire));
	weRequire.sourceSupportsCryptLayer = true;
	ASSERT_TRUE(NatCallback::ShouldRequestForeignCallback(weRequire));

	NatCallback::ForeignRequestFacts sourceRequires = facts;
	sourceRequires.sourceSupportsCryptLayer = true;
	sourceRequires.sourceRequiresCryptLayer = true;
	ASSERT_FALSE(NatCallback::ShouldRequestForeignCallback(sourceRequires));
	sourceRequires.weSupportCryptLayer = true;
	ASSERT_TRUE(NatCallback::ShouldRequestForeignCallback(sourceRequires));

	NatCallback::ForeignRequestFacts bothRequire = facts;
	bothRequire.weSupportCryptLayer = bothRequire.weRequireCryptLayer = true;
	bothRequire.sourceSupportsCryptLayer = bothRequire.sourceRequiresCryptLayer = true;
	ASSERT_TRUE(NatCallback::ShouldRequestForeignCallback(bothRequire));
}

TEST(NatServerHolePunch, AnAnsweredCrossServerTargetCoolsDownToo)
{
	// A dial that fails after the answer must not ask again on the next retry.
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 0));
	ASSERT_TRUE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(1), 100).has_value());
	ASSERT_FALSE(requests.TryStart(kForeignServer, 42, 201, 4662, std::nullopt, 101));
	ASSERT_FALSE(requests.TryStart(kForeignServer,
		42,
		201,
		4662,
		std::nullopt,
		100 + NatCallback::kForeignTargetCooldownMs - 1));
	ASSERT_TRUE(requests.TryStart(
		kForeignServer, 42, 201, 4662, std::nullopt, 100 + NatCallback::kForeignTargetCooldownMs));
}

TEST(NatServerHolePunch, ACrossServerAnswerCanBeCheckedWithoutTakingIt)
{
	// Checked before the action limit, so a refusal there leaves the request for the server's resend.
	NatCallback::ForeignCallbackRequests requests;
	ASSERT_TRUE(requests.TryStart(kForeignServer, 42, 201, 4662, ForeignHash(7), 0));
	ASSERT_FALSE(requests.AnswersPending(kForeignServer, 201, ForeignHash(8), 10));
	ASSERT_FALSE(requests.AnswersPending(kForeignServer, 203, ForeignHash(7), 10));
	ASSERT_TRUE(requests.AnswersPending(kForeignServer, 201, ForeignHash(7), 10));
	ASSERT_TRUE(requests.AnswersPending(kForeignServer, 201, ForeignHash(7), 20));
	ASSERT_TRUE(requests.TakeAnswer(kForeignServer, 201, ForeignHash(7), 30).has_value());
	ASSERT_FALSE(requests.AnswersPending(kForeignServer, 201, ForeignHash(7), 40));
}

TEST(NatServerHolePunch, TheCrossServerRequestOverIPv6AlwaysCarriesOurHash)
{
	const auto ours = ForeignHash(0x5A);
	for (const std::uint8_t crypt : { 0x00, 0x03 }) {
		const auto bytes = NatCallback::BuildForeignCallbackRequestIPv6(0x01020305, crypt, ours);
		ASSERT_EQUALS(25, static_cast<int>(bytes.size()));
		ASSERT_EQUALS(static_cast<int>(crypt), static_cast<int>(bytes[8]));
		ASSERT_TRUE(std::equal(ours.begin(), ours.end(), bytes.begin() + 9));
	}
}

namespace
{
// ed2k-server's own test vector: LowID 13 at 2001:db8:cafe::42, here with a global address.
std::array<std::uint8_t, 46> IPv6Answer()
{
	std::array<std::uint8_t, 46> bytes{};
	PokeUInt32(bytes.data() + 6, 13);
	bytes[10] = 0x87;
	std::fill(bytes.begin() + 11, bytes.begin() + 27, 0x44);
	const std::array<std::uint8_t, 16> address{
		0x26, 0x06, 0x47, 0, 0x47, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x42
	};
	std::copy(address.begin(), address.end(), bytes.begin() + 27);
	PokeUInt16(bytes.data() + 43, 51234);
	return bytes;
}
} // namespace

TEST(NatServerHolePunch, ParsesACrossServerAnswerOverIPv6)
{
	const auto bytes = IPv6Answer();
	const auto answer = NatCallback::ParseForeignCallbackAnswerIPv6(bytes.data(), 45);
	ASSERT_TRUE(answer.has_value());
	ASSERT_TRUE(answer->targetIPv6 == CNetworkAddress::FromString("2606:4700:4700::42"));
	ASSERT_EQUALS((std::uint16_t)51234, answer->targetUdpPort);
	ASSERT_EQUALS(13u, answer->targetId);
	ASSERT_EQUALS(0u, answer->targetIp);
	ASSERT_TRUE(answer->Peer().cryptOptions == std::optional<std::uint8_t>(0x07));
	ASSERT_TRUE(answer->Peer().userHash == ForeignHash(0x44));
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswerIPv6(bytes.data(), 44).has_value());
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswerIPv6(bytes.data(), 46).has_value());
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswerIPv6(nullptr, 45).has_value());
}

TEST(NatServerHolePunch, RefusesACrossServerAnswerOverIPv6WithoutAUsableEndpoint)
{
	auto noPort = IPv6Answer();
	PokeUInt16(noPort.data() + 43, 0);
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswerIPv6(noPort.data(), 45).has_value());
	auto linkLocal = IPv6Answer();
	linkLocal[27] = 0xFE;
	linkLocal[28] = 0x80;
	ASSERT_FALSE(NatCallback::ParseForeignCallbackAnswerIPv6(linkLocal.data(), 45).has_value());
}

TEST(NatServerHolePunch, CrossServerRequestsOverIPv6AreKeyedByTheServersAddress)
{
	const CNetworkAddress server = CNetworkAddress::FromString("2606:4700:4700::1");
	const CNetworkAddress other = CNetworkAddress::FromString("2606:4700:4700::2");
	NatCallback::ForeignCallbackRequestsIPv6 requests;
	ASSERT_TRUE(requests.TryStart(server, 42, 201, 0, ForeignHash(7), 0));
	ASSERT_FALSE(requests.TryStart(server, 42, 201, 0, ForeignHash(7), 10));
	ASSERT_TRUE(requests.PendingKeysFrom(other, 10).empty());
	ASSERT_EQUALS(42u, requests.PendingKeysFrom(server, 10).front());
	ASSERT_FALSE(requests.TakeAnswer(other, 201, ForeignHash(7), 20).has_value());
	ASSERT_FALSE(requests.TakeAnswer(server, 201, ForeignHash(8), 20).has_value());
	ASSERT_TRUE(requests.TakeAnswer(server, 201, ForeignHash(7), 20).has_value());
}

// The IPv6 request waits out the IPv4 answer and its dial, and still fits the step's window.
TEST(NatServerHolePunch, TheRequestOverIPv6WaitsForTheIPv4DialToEnd)
{
	ASSERT_TRUE(NatCallback::kForeignIPv6DelayMs >= 3'000 + kIPv6FallbackDialDelayMs);
	ASSERT_TRUE(NatCallback::kForeignIPv6DelayMs + NatCallback::kForeignIPv6RetryMs <
		    NatCallback::kForeignRequestTimeoutMs);
}

TEST(NatServerHolePunch, AWakeForACrossServerRequesterIsANatCallback)
{
	Info info{};
	ASSERT_TRUE(InfoPath(info) == RendezvousPath::ServerPunch);
	info.peerId = 0x1001;
	ASSERT_TRUE(InfoPath(info) == RendezvousPath::ServerPunch);
	info.peerId = kForeignWakePeerId;
	ASSERT_TRUE(InfoPath(info) == RendezvousPath::NatCallback);
}

// Before, an IPv6-only 0x61, whose own endpoint is zero, made us forget the IPv4 one we knew.
TEST(NatServerHolePunch, AnIPv6OnlyInfoWithoutOurEndpointLeavesOursAlone)
{
	ASSERT_FALSE(TellsOurUdpEndpoint(true, false));
	ASSERT_TRUE(TellsOurUdpEndpoint(true, true));
	// One that names an IPv4 peer: the server has no fresh view of us.
	ASSERT_TRUE(TellsOurUdpEndpoint(false, false));
	ASSERT_TRUE(TellsOurUdpEndpoint(false, true));
}

TEST(NatServerHolePunch, AListedFlaggedServerWithoutAKeyNeedsOnlyItsKey)
{
	NatCallback::ForeignServerFacts facts;
	facts.inServerList = true;
	facts.udpFlags = 0x100000;
	facts.serverKeyUdp = 0;
	facts.supportsObfuscationUdp = true;
	facts.cryptLayerUdpEnabled = true;
	ASSERT_TRUE(NatCallback::ForeignCallbackServerAwaitsKey(facts));

	NatCallback::ForeignServerFacts keyed = facts;
	keyed.serverKeyUdp = 42;
	ASSERT_FALSE(NatCallback::ForeignCallbackServerAwaitsKey(keyed));

	NatCallback::ForeignServerFacts noFlag = facts;
	noFlag.udpFlags = 0;
	ASSERT_FALSE(NatCallback::ForeignCallbackServerAwaitsKey(noFlag));

	NatCallback::ForeignServerFacts notListed = facts;
	notListed.inServerList = false;
	ASSERT_FALSE(NatCallback::ForeignCallbackServerAwaitsKey(notListed));

	NatCallback::ForeignServerFacts noObfuscation = facts;
	noObfuscation.supportsObfuscationUdp = false;
	ASSERT_FALSE(NatCallback::ForeignCallbackServerAwaitsKey(noObfuscation));

	NatCallback::ForeignServerFacts cryptOff = facts;
	cryptOff.cryptLayerUdpEnabled = false;
	ASSERT_FALSE(NatCallback::ForeignCallbackServerAwaitsKey(cryptOff));
}

TEST(NatServerHolePunch, AWakeKeepaliveWithoutTheKeyAwaitsIt)
{
	KeepaliveCryptFacts facts;
	facts.wakeKeepaliveActive = true;
	facts.cryptLayerUdpEnabled = true;
	facts.serverKeyUdp = 0;
	facts.serverSupportsObfuscationUdp = true;
	ASSERT_TRUE(KeepaliveAwaitsServerKey(facts));

	KeepaliveCryptFacts keyed = facts;
	keyed.serverKeyUdp = 42;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(keyed));

	KeepaliveCryptFacts noWakeKeepalive = facts;
	noWakeKeepalive.wakeKeepaliveActive = false;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(noWakeKeepalive));

	KeepaliveCryptFacts cryptOff = facts;
	cryptOff.cryptLayerUdpEnabled = false;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(cryptOff));

	KeepaliveCryptFacts noObfuscation = facts;
	noObfuscation.serverSupportsObfuscationUdp = false;
	ASSERT_FALSE(KeepaliveAwaitsServerKey(noObfuscation));
}

TEST(NatServerHolePunch, ServerRequestPacerAllowsABurstThenOnePerRefill)
{
	NatCallback::ServerRequestPacer pacer;
	for (std::uint32_t sent = 0; sent < NatCallback::kForeignRequestBurst; ++sent) {
		ASSERT_TRUE(pacer.TryTake(1'000));
	}
	ASSERT_FALSE(pacer.TryTake(1'000));
	ASSERT_FALSE(pacer.TryTake(1'000 + NatCallback::kForeignRequestRefillMs - 1));
	ASSERT_TRUE(pacer.TryTake(1'000 + NatCallback::kForeignRequestRefillMs));
	ASSERT_FALSE(pacer.TryTake(1'000 + NatCallback::kForeignRequestRefillMs));

	// A long idle refills only up to the burst.
	const std::uint64_t later = 1'000 + 100 * NatCallback::kForeignRequestRefillMs;
	for (std::uint32_t sent = 0; sent < NatCallback::kForeignRequestBurst; ++sent) {
		ASSERT_TRUE(pacer.TryTake(later));
	}
	ASSERT_FALSE(pacer.TryTake(later));
}

// Our own NAT callback requests leave the last slot to a reverse callback.
TEST(NatServerHolePunch, ServerRequestPacerKeepsItsReserveForReverseCallbacks)
{
	const std::uint32_t reserve = NatCallback::kNatCallbackReverseReserve;
	NatCallback::ServerRequestPacer pacer = NatCallback::MakeNatCallbackRequestPacer();
	// Asking takes nothing.
	for (int asked = 0; asked < 10; ++asked) {
		ASSERT_TRUE(pacer.Ready(1'000, reserve));
	}
	for (std::uint32_t sent = 0; sent < NatCallback::kNatCallbackRequestBurst - reserve; ++sent) {
		ASSERT_TRUE(pacer.TryTake(1'000, reserve));
	}
	ASSERT_FALSE(pacer.Ready(1'000, reserve));
	ASSERT_FALSE(pacer.TryTake(1'000, reserve));
	ASSERT_TRUE(pacer.Ready(1'000));
	ASSERT_TRUE(pacer.TryTake(1'000));
	ASSERT_FALSE(pacer.TryTake(1'000));

	// One refill goes to the reserve, the next to our own requests.
	ASSERT_FALSE(pacer.TryTake(1'000 + NatCallback::kNatCallbackRequestRefillMs, reserve));
	ASSERT_TRUE(pacer.Ready(1'000 + NatCallback::kNatCallbackRequestRefillMs));
	ASSERT_TRUE(pacer.TryTake(1'000 + 2 * NatCallback::kNatCallbackRequestRefillMs, reserve));
	ASSERT_FALSE(pacer.TryTake(1'000 + 2 * NatCallback::kNatCallbackRequestRefillMs, reserve));
	ASSERT_TRUE(pacer.TryTake(1'000 + 2 * NatCallback::kNatCallbackRequestRefillMs));
}

// A copy leaves one more slot than a first request, so a source not asked yet goes first.
TEST(NatServerHolePunch, ServerRequestPacerServesFirstRequestsBeforeCopies)
{
	NatCallback::ServerRequestPacer pacer = NatCallback::MakeNatCallbackRequestPacer();
	while (pacer.TryTake(1'000, NatCallback::kNatCallbackReverseReserve)) {
	}
	std::uint64_t now = 1'000 + NatCallback::kNatCallbackRequestRefillMs;
	ASSERT_FALSE(pacer.Ready(now, NatCallback::kNatCallbackResendReserve));
	ASSERT_TRUE(pacer.TryTake(now, NatCallback::kNatCallbackReverseReserve));

	// With no first request waiting, the second refill lets the copy go.
	now += NatCallback::kNatCallbackRequestRefillMs;
	ASSERT_FALSE(pacer.Ready(now, NatCallback::kNatCallbackResendReserve));
	now += NatCallback::kNatCallbackRequestRefillMs;
	ASSERT_TRUE(pacer.TryTake(now, NatCallback::kNatCallbackResendReserve));
	ASSERT_FALSE(pacer.Ready(now, NatCallback::kNatCallbackResendReserve));
	ASSERT_TRUE(pacer.Ready(now, NatCallback::kNatCallbackReverseReserve));
}

// ed2k-server's and JEmuleServer's bucket per requester: a burst of 10, then one a second. Taking
// every slot, our pace leaves it a request to spare, for jitter.
TEST(NatServerHolePunch, NatCallbackRequestPacerStaysWithinTheStrictestServerLimit)
{
	NatCallback::ServerRequestPacer pacer = NatCallback::MakeNatCallbackRequestPacer();
	// In thousandths of a request, refilled each millisecond.
	std::uint64_t serverLevel = 10'000;
	unsigned sent = 0;
	for (std::uint64_t now = 1'000; now < 61'000; now += 10) {
		if (now > 1'000) {
			serverLevel = std::min<std::uint64_t>(10'000, serverLevel + 10);
		}
		while (pacer.TryTake(now)) {
			ASSERT_TRUE(serverLevel >= 2'000);
			serverLevel -= 1'000;
			++sent;
		}
	}
	ASSERT_EQUALS(NatCallback::kNatCallbackRequestBurst + 59, sent);
}

TEST(NatServerHolePunch, EachPunchDueNamesThePathThatStartedItsSchedule)
{
	PunchScheduleSet schedules;
	const IPv4 server{ { 192, 0, 2, 1 } };
	const IPv4 buddy{ { 192, 0, 2, 2 } };
	schedules.Start(server, 4'662, 1'000, RendezvousPath::ServerPunch);
	schedules.Start(buddy, 4'662, 1'000, RendezvousPath::KadBuddy);
	// Five steady punches, the sweep's start and its first step each.
	const std::vector<PunchDue> due = TakeDue(schedules, 1'500);
	ASSERT_EQUALS((std::size_t)16, due.size());
	for (const PunchDue &one : due) {
		const RendezvousPath expected =
			one.peerIP == buddy ? RendezvousPath::KadBuddy : RendezvousPath::ServerPunch;
		ASSERT_TRUE(one.path == expected);
	}
}

TEST(NatServerHolePunch, EachPunchDueCarriesTheCryptHashItsScheduleStartedWith)
{
	PunchScheduleSet schedules;
	const IPv4 keyed{ { 192, 0, 2, 1 } };
	const IPv4 plain{ { 192, 0, 2, 2 } };
	Hash hash{};
	hash[0] = 0x42;
	schedules.Start(keyed, 4'662, 1'000, RendezvousPath::ServerPunch, hash, {}, false, hash);
	schedules.Start(plain, 4'662, 1'000, RendezvousPath::ServerPunch, hash);
	const std::vector<PunchDue> due = TakeDue(schedules, 1'500);
	ASSERT_FALSE(due.empty());
	for (const PunchDue &one : due) {
		ASSERT_TRUE(
			one.cryptHash == (one.peerIP == keyed ? std::optional<Hash>(hash) : std::nullopt));
	}
}

TEST(NatServerHolePunch, AVouchedPeerKeysPacketsOnlyWithItsCryptSupportBit)
{
	Hash hash{};
	hash[15] = 1;
	ASSERT_TRUE((VouchedPeer{ hash, 0x01 }.CryptHash() == hash));
	ASSERT_FALSE((VouchedPeer{ hash, 0x06 }.CryptHash().has_value()));
	ASSERT_FALSE((VouchedPeer{ hash, std::nullopt }.CryptHash().has_value()));
	ASSERT_FALSE((VouchedPeer{ Hash{}, 0x01 }.CryptHash().has_value()));
}

TEST(NatServerHolePunch, SeparateSweepBudgetsDoNotSpendEachOther)
{
	SweepBudget server;
	SweepBudget kad;
	SweepBudget requester;
	for (std::uint8_t i = 0; i < kMaxSweepsPerWindow; ++i) {
		ASSERT_TRUE(SweepBudgetFor(RendezvousPath::KadBuddy, server, kad, requester)
				    .Admit(IPv4{ { 198, 51, 100, i } }, 1'000));
	}
	const IPv4 next{ { 203, 0, 113, 1 } };
	ASSERT_FALSE(SweepBudgetFor(RendezvousPath::KadBuddy, server, kad, requester).Admit(next, 1'001));
	for (const RendezvousPath path : { RendezvousPath::ServerPunch, RendezvousPath::NatCallback }) {
		ASSERT_TRUE(&SweepBudgetFor(path, server, kad, requester) == &server);
	}
	ASSERT_TRUE(&SweepBudgetFor(RendezvousPath::KadRequester, server, kad, requester) == &requester);
	ASSERT_TRUE(SweepBudgetFor(RendezvousPath::KadRequester, server, kad, requester).Admit(next, 1'001));
	ASSERT_TRUE(SweepBudgetFor(RendezvousPath::ServerPunch, server, kad, requester).Admit(next, 1'001));
}

// A direct request came from the mapping its sender dials us from: its schedule punches that one
// endpoint and sweeps no port, so a forged request costs the victim only those punches.
TEST(NatServerHolePunch, ADirectUdpScheduleHoldsOnlyItsEndpointPunches)
{
	ASSERT_FALSE(SweepsPorts(RendezvousPath::DirectUdp));
	for (const RendezvousPath path : { RendezvousPath::ServerPunch,
		     RendezvousPath::NatCallback,
		     RendezvousPath::KadBuddy,
		     RendezvousPath::KadRequester }) {
		ASSERT_TRUE(SweepsPorts(path));
	}
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 4 } };
	schedules.Start(peer, 4'672, 0, RendezvousPath::DirectUdp);
	std::size_t punches = 0;
	for (std::uint64_t at = 0; at <= kExpectedEndpointTtlMs; at += kSteadyPunchIntervalMs) {
		for (const PunchDue &one : TakeDue(schedules, at)) {
			ASSERT_TRUE(one.kind == PunchDue::Endpoint);
			ASSERT_EQUALS(4'672, one.udpPort);
			++punches;
		}
	}
	ASSERT_EQUALS(kSteadyPunchWindowMs / kSteadyPunchIntervalMs, punches);
}

// A served direct request outlives a server session, like the Kad paths.
TEST(NatServerHolePunch, AServerLoginKeepsTheDirectUdpSchedule)
{
	PunchScheduleSet schedules;
	schedules.Start({ { 192, 0, 2, 1 } }, 4'662, 0, RendezvousPath::ServerPunch);
	schedules.Start({ { 192, 0, 2, 4 } }, 4'672, 0, RendezvousPath::DirectUdp);
	ASSERT_FALSE(IsServerPath(RendezvousPath::DirectUdp));
	schedules.ClearServerPaths();
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	const std::vector<PunchDue> due = TakeDue(schedules, 0);
	ASSERT_FALSE(due.empty());
	for (const PunchDue &one : due) {
		ASSERT_TRUE(one.path == RendezvousPath::DirectUdp);
	}
}

// A hello from a direct request's sender completes that path, and its stream reads as the answer to
// that request, not as a server hole punch.
TEST(NatServerHolePunch, ADirectUdpRendezvousIsCompletedByItsPeersHello)
{
	RendezvousOutcomes outcomes;
	ASSERT_TRUE(outcomes.NoteAttempt(RendezvousPath::DirectUdp, 7, FilledHash(7), 0));
	ASSERT_TRUE(AcceptedRendezvousOpener(outcomes.LatestPath(CNetworkAddress::FromIPv4NetworkOrder(7),
			    10)) == EConnectionOpener::AcceptedDirectRendezvous);
	ASSERT_TRUE(outcomes.TakeSuccess(7, FilledHash(7), 20) == RendezvousPath::DirectUdp);
}

// Our own Kad rendezvous outlive a server session too: a server login must not drop their punches.
TEST(NatServerHolePunch, AServerLoginKeepsOurKadRendezvousSchedule)
{
	PunchScheduleSet schedules;
	schedules.Start({ { 192, 0, 2, 1 } }, 4'662, 0, RendezvousPath::ServerPunch);
	schedules.Start({ { 192, 0, 2, 3 } }, 4'662, 0, RendezvousPath::KadRequester);
	schedules.ClearServerPaths();
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
}

TEST(NatServerHolePunch, TheEndpointIsPunchedEvery100msThenTheSweepTakesOnePortPerStep)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	schedules.Start(peer, 4'662, 1'000, RendezvousPath::ServerPunch);
	for (std::uint64_t at = 1'000; at < 1'500; at += kSteadyPunchIntervalMs) {
		ASSERT_TRUE(TakeDue(schedules, at - 1).empty());
		const std::vector<PunchDue> steady = TakeDue(schedules, at);
		ASSERT_EQUALS((std::size_t)1, steady.size());
		ASSERT_TRUE(steady[0].kind == PunchDue::Endpoint && steady[0].port == 4'662);
	}
	ASSERT_TRUE(TakeDue(schedules, 1'499).empty());
	// The sweep's start, then its first step: the endpoint, then the step's port, sent last so it
	// is the one open until the next step.
	const std::vector<PunchDue> first = TakeDue(schedules, 1'500);
	ASSERT_EQUALS((std::size_t)3, first.size());
	ASSERT_TRUE(first[0].kind == PunchDue::SweepStart && first[0].udpPort == 4'662);
	ASSERT_TRUE(first[1].kind == PunchDue::Endpoint && first[1].port == 4'662);
	ASSERT_TRUE(first[2].kind == PunchDue::SweepPort && first[2].port == 4'663);
	ASSERT_TRUE(first[2].peerIP == peer && first[2].udpPort == 4'662);
	ASSERT_TRUE(TakeDue(schedules, 1'500 + kPortSweepStepMs - 1).empty());
	const std::vector<PunchDue> second = TakeDue(schedules, 1'500 + kPortSweepStepMs);
	ASSERT_EQUALS((std::size_t)2, second.size());
	ASSERT_TRUE(second[0].kind == PunchDue::Endpoint && second[0].port == 4'662);
	ASSERT_TRUE(second[1].kind == PunchDue::SweepPort && second[1].port == 4'661);
	// 32 ports, the last one 31 steps after the first: steps 3 to 31 come before it.
	const std::uint64_t last = 1'500 + 31 * kPortSweepStepMs;
	ASSERT_EQUALS((std::size_t)58, TakeDue(schedules, last - 1).size());
	const std::vector<PunchDue> lastStep = TakeDue(schedules, last);
	ASSERT_EQUALS((std::size_t)2, lastStep.size());
	ASSERT_TRUE(lastStep[1].port == 4'662 - kPortSweepHalfWidth);
	// The schedule ends on the endpoint, so its port is the one left open.
	const std::vector<PunchDue> end = TakeDue(schedules, last + kPortSweepStepMs);
	ASSERT_EQUALS((std::size_t)1, end.size());
	ASSERT_TRUE(end[0].kind == PunchDue::Endpoint && end[0].port == 4'662);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, ALateTickSendsEverythingOwedInOrder)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 198, 51, 100, 7 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	const std::vector<PunchDue> owed = TakeDue(schedules, 10'000);
	// Five steady punches, the sweep's start, 32 steps of two and the closing punch.
	ASSERT_EQUALS((std::size_t)71, owed.size());
	for (std::size_t i = 0; i < 5; ++i) {
		ASSERT_TRUE(owed[i].kind == PunchDue::Endpoint);
	}
	ASSERT_TRUE(owed[5].kind == PunchDue::SweepStart);
	for (std::size_t i = 6; i + 1 < owed.size(); i += 2) {
		ASSERT_TRUE(owed[i].kind == PunchDue::Endpoint && owed[i].port == 4'000);
		ASSERT_TRUE(owed[i + 1].kind == PunchDue::SweepPort);
	}
	ASSERT_TRUE(owed[owed.size() - 2].port == 4'000 - kPortSweepHalfWidth);
	ASSERT_TRUE(owed.back().kind == PunchDue::Endpoint && owed.back().port == 4'000);
}

TEST(NatServerHolePunch, TwoPeersBehindOneAddressKeepTheirOwnSchedules)
{
	// A carrier NAT can put two LowID peers behind one public address, so a second 0x61 for that
	// address must not restart the first peer's schedule.
	PunchScheduleSet schedules;
	const IPv4 shared{ { 192, 0, 2, 9 } };
	schedules.Start(shared, 4'000, 1'000, RendezvousPath::ServerPunch);
	ASSERT_EQUALS((std::size_t)1, TakeDue(schedules, 1'000).size());
	schedules.Start(shared, 5'000, 1'050, RendezvousPath::ServerPunch);
	ASSERT_EQUALS((std::size_t)2, schedules.Size());
	// The later peer's own first punch, owed from its own start.
	const std::vector<PunchDue> later = TakeDue(schedules, 1'050);
	ASSERT_EQUALS((std::size_t)1, later.size());
	ASSERT_TRUE(later[0].udpPort == 5'000 && later[0].port == 5'000);
	// Each keeps its own steps: the first peer's 1.1 s punch, not the second's.
	const std::vector<PunchDue> next = TakeDue(schedules, 1'100);
	ASSERT_EQUALS((std::size_t)1, next.size());
	ASSERT_TRUE(next[0].udpPort == 4'000);

	// Restarting one port's schedule does not touch the other's.
	schedules.Start(shared, 4'000, 2'000, RendezvousPath::ServerPunch);
	ASSERT_EQUALS((std::size_t)2, schedules.Size());

	// A punch from one peer's port ends only that peer's schedule; from a third port it could be
	// either peer, or a neighbour, so it ends neither.
	schedules.Cancel(shared, 6'000);
	ASSERT_EQUALS((std::size_t)2, schedules.Size());
	schedules.Cancel(shared, 4'000);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	// The lone schedule left is the peer's whatever port it punches from.
	schedules.Cancel(shared, 6'000);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, TwoPeersBehindOneAddressKeepTheirOwnExpectedEndpoints)
{
	// P is the target and Q, on the same carrier NAT address, the peer we dialled. Each punch must
	// meet its own entry, with its own TCP port and vouched hash.
	ExpectedEndpointRegistry endpoints;
	const IPv4 shared{ { 192, 0, 2, 9 } };
	VouchedPeer p;
	p.userHash.fill(0x01);
	VouchedPeer q;
	q.userHash.fill(0x02);
	endpoints.Register(shared, 4'000, 4'661, 1, p);
	endpoints.Register(shared, 5'000, 4'662, 1, q);
	endpoints.NoteDialled(shared, 5'000);

	// A third port could be either of them.
	ASSERT_TRUE(endpoints.Take(shared, 6'000, 2).kind == PunchAction::None);
	ASSERT_TRUE(endpoints.Take(shared, 5'000, 2).kind == PunchAction::None);
	const PunchAction fromP = endpoints.Take(shared, 4'000, 2);
	ASSERT_TRUE(fromP.kind == PunchAction::DialLater);
	ASSERT_EQUALS((std::uint16_t)4'661, fromP.tcpPort);
	ASSERT_TRUE(fromP.peer.userHash == p.userHash);
}

TEST(NatServerHolePunch, AMovedPortMeetsALoneExpectedEndpoint)
{
	ExpectedEndpointRegistry endpoints;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	endpoints.Register(peer, 4'000, 4'662, 1);
	const PunchAction moved = endpoints.Take(peer, 4'100, 2);
	ASSERT_TRUE(moved.kind == PunchAction::DialLater);
	ASSERT_EQUALS((std::uint16_t)4'662, moved.tcpPort);
	// A second 0x61 for one endpoint replaces its entry rather than adding one.
	endpoints.Register(peer, 4'000, 4'662, 3);
	endpoints.Register(peer, 4'000, 4'663, 3);
	const PunchAction replaced = endpoints.Take(peer, 4'100, 4);
	ASSERT_EQUALS((std::uint16_t)4'663, replaced.tcpPort);
	ASSERT_TRUE(endpoints.Take(peer, 4'000, 4).kind == PunchAction::None);
}

TEST(NatServerHolePunch, DialBacksToTwoPeersOfOneAddressAreKeptApart)
{
	// Both peers behind the carrier NAT may listen on the default port: their hashes tell them apart.
	DialBackSchedule dialBacks;
	const IPv4 shared{ { 192, 0, 2, 9 } };
	VouchedPeer p;
	p.userHash.fill(0x01);
	VouchedPeer q;
	q.userHash.fill(0x02);
	dialBacks.Schedule(shared, 4'662, 4'000, 0, p);
	dialBacks.Schedule(shared, 4'662, 5'000, 0, q);
	// A newer punch from Q, from a moved port, replaces only Q's dial-back.
	dialBacks.Schedule(shared, 4'662, 5'001, 1, q);
	const auto due = dialBacks.TakeDue(1 + kDialBackDelayMs);
	ASSERT_EQUALS((std::size_t)2, due.size());
	ASSERT_TRUE(due[0].udpPort == 4'000 && due[0].peer.userHash == p.userHash);
	ASSERT_TRUE(due[1].udpPort == 5'001 && due[1].peer.userHash == q.userHash);

	// Without a vouched hash only the TCP port can.
	dialBacks.Schedule(shared, 4'661, 4'000, 2);
	dialBacks.Schedule(shared, 4'662, 5'000, 2);
	dialBacks.Schedule(shared, 4'662, 5'001, 3);
	const auto bare = dialBacks.TakeDue(3 + kDialBackDelayMs);
	ASSERT_EQUALS((std::size_t)2, bare.size());
	ASSERT_TRUE(bare[0].udpPort == 4'000 && bare[0].tcpPort == 4'661);
	ASSERT_TRUE(bare[1].udpPort == 5'001 && bare[1].tcpPort == 4'662);
}

TEST(NatServerHolePunch, APendingWakeIsFoundByItsRequester)
{
	PendingWakeSet<int> wakes;
	ASSERT_FALSE(wakes.Contains(7));
	wakes.Add(7, 1, 0);
	ASSERT_TRUE(wakes.Contains(7));
	ASSERT_FALSE(wakes.Contains(8));
	// Requester 0 is never held, so it is never found.
	wakes.Add(0, 2, 0);
	ASSERT_FALSE(wakes.Contains(0));
	ASSERT_TRUE(wakes.Resolve(7));
	ASSERT_FALSE(wakes.Contains(7));
}

TEST(NatServerHolePunch, APunchOrAHelloFromThePeerEndsItsSchedule)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	const IPv4 other{ { 192, 0, 2, 2 } };
	Hash anyone{};
	anyone.fill(0x05);
	schedules.Start(peer, 4'662, 0, RendezvousPath::ServerPunch);
	schedules.Start(other, 4'662, 0, RendezvousPath::ServerPunch);
	// A second 0x61 for the same peer restarts its schedule; it never runs two.
	schedules.Start(peer, 4'662, 0, RendezvousPath::ServerPunch);
	ASSERT_EQUALS((std::size_t)2, schedules.Size());

	schedules.Cancel(peer, 4'662);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	const std::vector<PunchDue> owed = TakeDue(schedules, 0);
	ASSERT_EQUALS((std::size_t)1, owed.size());
	ASSERT_TRUE(owed[0].peerIP == other);
	// A lone schedule that vouched for no hash ends with any hello from its address.
	schedules.CancelPeer(other, anyone);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());

	// Cancelling an address nobody scheduled, or twice, is not an error.
	schedules.Cancel(peer, 4'662);
	schedules.CancelPeer(other, anyone);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, AHelloEndsOnlyItsOwnPeersSchedule)
{
	// P and Q share one carrier NAT address, and each schedule keeps the hash its 0x61 vouched for.
	PunchScheduleSet schedules;
	const IPv4 shared{ { 192, 0, 2, 9 } };
	Hash p{};
	p.fill(0x01);
	Hash q{};
	q.fill(0x02);
	Hash stranger{};
	stranger.fill(0x03);
	schedules.Start(shared, 4'000, 0, RendezvousPath::ServerPunch, p);
	schedules.Start(shared, 5'000, 0, RendezvousPath::ServerPunch, q);

	schedules.CancelPeer(shared, q);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	const std::vector<PunchDue> owed = TakeDue(schedules, 0);
	ASSERT_EQUALS((std::size_t)1, owed.size());
	ASSERT_TRUE(owed[0].udpPort == 4'000);
	// The schedule left names P, so a hello from anyone else does not end it, even alone.
	schedules.CancelPeer(shared, stranger);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	schedules.CancelPeer(shared, p);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());

	// A server that vouched for an all-zero hash named no peer, so any hello ends a lone schedule.
	schedules.Start(shared, 6'000, 1, RendezvousPath::ServerPunch, Hash{});
	schedules.CancelPeer(shared, stranger);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, AScheduleExpiresWithTheExpectedEndpoint)
{
	PunchScheduleSet schedules;
	schedules.Start({ { 192, 0, 2, 1 } }, 4'662, 0, RendezvousPath::ServerPunch);
	// A tick that never came leaves nothing to punch 30 s later.
	ASSERT_TRUE(TakeDue(schedules, kExpectedEndpointTtlMs).empty());
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, PunchSchedulesStayBoundedByEvictingTheOldest)
{
	PunchScheduleSet schedules;
	for (std::uint8_t last = 0; last < 100; ++last) {
		schedules.Start({ { 10, 0, 0, last } }, 4'662, 0, RendezvousPath::ServerPunch);
	}
	ASSERT_EQUALS(kMaxPunchSchedules, schedules.Size());
	// The hundredth address stands and the first one went.
	const IPv4 newest{ { 10, 0, 0, 99 } };
	const IPv4 oldest{ { 10, 0, 0, 0 } };
	const std::vector<PunchDue> owed = TakeDue(schedules, 2'000);
	ASSERT_TRUE(owed.back().peerIP == newest);
	ASSERT_FALSE(std::any_of(
		owed.begin(), owed.end(), [&oldest](const PunchDue &due) { return due.peerIP == oldest; }));
}

TEST(NatServerHolePunch, ASweepCoversTheWindowAroundTheGivenPortNearestFirst)
{
	const std::vector<std::uint16_t> ports = SweptPorts(4'000);
	ASSERT_EQUALS((std::size_t)(2 * kPortSweepHalfWidth), ports.size());
	ASSERT_EQUALS((std::uint32_t)4'001, (std::uint32_t)ports[0]);
	ASSERT_EQUALS((std::uint32_t)3'999, (std::uint32_t)ports[1]);
	ASSERT_EQUALS((std::uint32_t)4'002, (std::uint32_t)ports[2]);
	ASSERT_EQUALS((std::uint32_t)(4'000 + kPortSweepHalfWidth), (std::uint32_t)ports[ports.size() - 2]);
	ASSERT_EQUALS((std::uint32_t)(4'000 - kPortSweepHalfWidth), (std::uint32_t)ports.back());
	// The given port is the schedule's, so the sweep does not punch it again.
	ASSERT_TRUE(std::find(ports.begin(), ports.end(), (std::uint16_t)4'000) == ports.end());
}

TEST(NatServerHolePunch, ASweepSkipsPortsOutside1024To65535)
{
	// A window that would start below 1024 is clipped to it, never wrapped around.
	const std::vector<std::uint16_t> low = SweptPorts(1'030);
	ASSERT_EQUALS((std::size_t)22, low.size());
	ASSERT_EQUALS((std::uint32_t)1'031, (std::uint32_t)low.front());
	ASSERT_EQUALS((std::uint32_t)1'046, (std::uint32_t)low.back());
	ASSERT_TRUE(std::find(low.begin(), low.end(), (std::uint16_t)kPortSweepMinPort) != low.end());
	ASSERT_TRUE(SweptPorts(1'000).empty());

	const std::vector<std::uint16_t> high = SweptPorts(65'530);
	ASSERT_EQUALS((std::size_t)21, high.size());
	ASSERT_EQUALS((std::uint32_t)65'531, (std::uint32_t)high.front());
	ASSERT_EQUALS((std::uint32_t)65'514, (std::uint32_t)high.back());
	ASSERT_TRUE(std::find(high.begin(), high.end(), (std::uint16_t)kPortSweepMaxPort) != high.end());
}

TEST(NatServerHolePunch, PortsEarlierRecordsNamedComeFirstAndAreNotSweptAgain)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 4 } };
	// A repeat, the endpoint itself and no port are dropped; 4'002 is inside the window.
	schedules.Start(peer,
		4'000,
		0,
		RendezvousPath::KadRequester,
		std::nullopt,
		{ 4'100, 4'000, 4'100, 0, 4'002 });
	const std::vector<PunchDue> owed = TakeDue(schedules, 10'000);
	ASSERT_TRUE(owed[5].kind == PunchDue::Endpoint && owed[6].kind == PunchDue::KnownPort);
	ASSERT_TRUE(owed[6].port == 4'100);
	ASSERT_TRUE(owed[8].kind == PunchDue::KnownPort && owed[8].port == 4'002);
	// The sweep starts after them, so a refused one still leaves them punched.
	ASSERT_TRUE(owed[9].kind == PunchDue::SweepStart);
	const std::size_t swept = std::count_if(owed.begin(), owed.end(), [](const PunchDue &due) {
		return due.kind == PunchDue::SweepPort;
	});
	ASSERT_EQUALS((std::size_t)(2 * kPortSweepHalfWidth - 1), swept);
	ASSERT_FALSE(std::any_of(owed.begin(), owed.end(), [](const PunchDue &due) {
		return due.kind == PunchDue::SweepPort && due.port == 4'002;
	}));
}

TEST(NatServerHolePunch, ARefusedSweepSendsNoPortNotEvenInTheBatchThatRefusedIt)
{
	const auto refuse = [](const IPv4 &, RendezvousPath) { return false; };
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 5 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	// The first step's port comes in the same batch as the sweep's start.
	const std::vector<PunchDue> first = schedules.TakeDue(kPortSweepOffsetMs, refuse);
	ASSERT_TRUE(first[5].kind == PunchDue::SweepStart && !first[5].admitted);
	ASSERT_FALSE(std::any_of(first.begin(), first.end(), [](const PunchDue &due) {
		return due.kind == PunchDue::SweepPort;
	}));
	// The endpoint's punch in each step goes on, the schedule's last one too.
	const std::vector<PunchDue> rest = schedules.TakeDue(10'000, refuse);
	ASSERT_EQUALS((std::size_t)(2 * kPortSweepHalfWidth), rest.size());
	ASSERT_TRUE(std::all_of(rest.begin(), rest.end(), [](const PunchDue &due) {
		return due.kind == PunchDue::Endpoint && due.port == 4'000;
	}));
}

TEST(NatServerHolePunch, ALateTickThatRefusesTheSweepSendsNoneOfItsPorts)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 7 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester, std::nullopt, { 4'100 });
	std::size_t asked = 0;
	const std::vector<PunchDue> owed = schedules.TakeDue(10'000, [&asked](const IPv4 &, RendezvousPath) {
		++asked;
		return false;
	});
	ASSERT_EQUALS((std::size_t)1, asked);
	ASSERT_FALSE(std::any_of(owed.begin(), owed.end(), [](const PunchDue &due) {
		return due.kind == PunchDue::SweepPort;
	}));
	// A known port is not a scan, so the refusal does not take it.
	ASSERT_TRUE(std::any_of(owed.begin(), owed.end(), [](const PunchDue &due) {
		return due.kind == PunchDue::KnownPort && due.port == 4'100;
	}));
	ASSERT_TRUE(owed.back().kind == PunchDue::Endpoint && owed.back().port == 4'000);
}

TEST(NatServerHolePunch, AHoldKeepsTheStepsBackWithTheEndpointLast)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 8 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester);
	// Up to the second step: its port, 3'999, is the last one sent.
	ASSERT_TRUE(TakeDue(schedules, kPortSweepOffsetMs + kPortSweepStepMs).back().port == 3'999);
	const std::uint64_t now = kPortSweepOffsetMs + kPortSweepStepMs + 50;
	schedules.Hold(peer, 4'000, now, kPunchHoldMs, true);
	// The endpoint now, then nothing for the hold, then the third step as it was.
	const std::vector<PunchDue> held = TakeDue(schedules, now);
	ASSERT_EQUALS((std::size_t)1, held.size());
	ASSERT_TRUE(held[0].kind == PunchDue::Endpoint && held[0].port == 4'000);
	ASSERT_TRUE(TakeDue(schedules, now + kPunchHoldMs - 1).empty());
	const std::vector<PunchDue> resumed = TakeDue(schedules, now + kPunchHoldMs);
	ASSERT_EQUALS((std::size_t)2, resumed.size());
	ASSERT_TRUE(resumed[1].kind == PunchDue::SweepPort && resumed[1].port == 4'002);
	ASSERT_EQUALS(now + kPunchHoldMs + kPortSweepStepMs, schedules.NextDueAt());

	// Without the endpoint punch, what the caller just sent stays the last one: nothing goes now.
	const std::uint64_t later = now + kPunchHoldMs + 10;
	schedules.Hold(peer, 4'000, later, kPunchHoldMs, false);
	ASSERT_TRUE(TakeDue(schedules, later + kPunchHoldMs - 1).empty());
	ASSERT_EQUALS((std::size_t)2, TakeDue(schedules, later + kPunchHoldMs).size());
}

TEST(NatServerHolePunch, AHoldInTheSteadyPunchesKeepsThemAndMovesOnlyTheSteps)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 10 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	TakeDue(schedules, 0);
	// A dial at 50 ms goes to the endpoint the steady punches go to, so they go on.
	schedules.Hold(peer, 4'000, 50, kPunchHoldMs, false);
	for (std::uint64_t at = kSteadyPunchIntervalMs; at < kSteadyPunchWindowMs;
		at += kSteadyPunchIntervalMs) {
		const std::vector<PunchDue> steady = TakeDue(schedules, at);
		ASSERT_EQUALS((std::size_t)1, steady.size());
		ASSERT_TRUE(steady[0].kind == PunchDue::Endpoint);
	}
	// The sweep starts when the hold ends, not at 0.5 s.
	ASSERT_TRUE(TakeDue(schedules, 50 + kPunchHoldMs - 1).empty());
	ASSERT_TRUE(TakeDue(schedules, 50 + kPunchHoldMs)[0].kind == PunchDue::SweepStart);
}

TEST(NatServerHolePunch, AHoldOfAKnownPortHoldsTheSteadyPunchesToo)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 11 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester, std::nullopt, { 4'100 });
	TakeDue(schedules, 0);
	// A dial to the earlier port at 50 ms: a punch to the endpoint would close it.
	schedules.Hold(peer, 4'100, 50, kPunchHoldMs, false);
	ASSERT_TRUE(TakeDue(schedules, 50 + kPunchHoldMs - 1).empty());
	const std::vector<PunchDue> resumed = TakeDue(schedules, 50 + kPunchHoldMs);
	ASSERT_EQUALS((std::size_t)1, resumed.size());
	ASSERT_TRUE(resumed[0].kind == PunchDue::Endpoint && resumed[0].port == 4'000);
	ASSERT_EQUALS(50 + kPunchHoldMs + kSteadyPunchIntervalMs, schedules.NextDueAt());
}

TEST(NatServerHolePunch, AHoldOfANeighboursEndpointHoldsOurSteadyPunches)
{
	PunchScheduleSet schedules;
	const IPv4 shared{ { 192, 0, 2, 12 } };
	schedules.Start(shared, 4'000, 0, RendezvousPath::KadRequester);
	schedules.Start(shared, 5'000, 0, RendezvousPath::ServerPunch);
	TakeDue(schedules, 0);
	schedules.Hold(shared, 5'000, 50, kPunchHoldMs, false);
	// The neighbour's steady punches go to the port just dialled; ours wait.
	const std::vector<PunchDue> steady = TakeDue(schedules, kSteadyPunchIntervalMs);
	ASSERT_EQUALS((std::size_t)1, steady.size());
	ASSERT_TRUE(steady[0].port == 5'000);
	const std::vector<PunchDue> ours = TakeDue(schedules, 50 + kPunchHoldMs);
	ASSERT_TRUE(
		std::any_of(ours.begin(), ours.end(), [](const PunchDue &due) { return due.port == 4'000; }));
}

TEST(NatServerHolePunch, ASendToAPortNoScheduleNamesHoldsNothing)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 13 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	TakeDue(schedules, 0);
	// 4'001 is only a swept port: traffic there is not this schedule's dial.
	schedules.Hold(peer, 4'001, 50, kPunchHoldMs, true);
	// No punch now, the steady punches go on, and the sweep starts on time.
	ASSERT_TRUE(TakeDue(schedules, 50).empty());
	ASSERT_EQUALS(
		(std::size_t)4, TakeDue(schedules, kSteadyPunchWindowMs - kSteadyPunchIntervalMs).size());
	ASSERT_TRUE(TakeDue(schedules, kPortSweepOffsetMs)[0].kind == PunchDue::SweepStart);
}

TEST(NatServerHolePunch, ADialInEndsOnlyTheScheduleItCameThrough)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 14 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester, std::nullopt, { 4'100 });
	// Up to the sweep's first step, after the known port's: its port, 4'001, was punched last.
	TakeDue(schedules, kPortSweepOffsetMs + kPortSweepStepMs);
	// Unlike a punch, a stream from another port of the address ends nothing.
	schedules.CancelDialIn(peer, 5'000);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	schedules.CancelDialIn(peer, 4'001);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());

	// Its endpoint and its known ports end it at any time.
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester, std::nullopt, { 4'100 });
	schedules.CancelDialIn(peer, 4'100);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester, std::nullopt, { 4'100 });
	schedules.CancelDialIn(peer, 4'000);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, ADialInThroughThePreviousStepEndsTheSchedule)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 15 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	// Its packet passed our NAT on 4'001, and the punch timer sent the next step, 3'999, before
	// we read it.
	TakeDue(schedules, kPortSweepOffsetMs);
	TakeDue(schedules, kPortSweepOffsetMs + kPortSweepStepMs);
	schedules.CancelDialIn(peer, 4'001);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, ADialInThroughThePortOpenBeforeALateTickEndsTheSchedule)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 16 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	TakeDue(schedules, kPortSweepOffsetMs);
	// One step late: 3'999 and 4'002 go out together, so 3'999 was never open.
	TakeDue(schedules, kPortSweepOffsetMs + 2 * kPortSweepStepMs);
	schedules.CancelDialIn(peer, 3'999);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	schedules.CancelDialIn(peer, 4'001);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, ADialInFromAPortSweptEarlierEndsNothing)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 17 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::ServerPunch);
	// One tick for each of three steps: 4'001, 3'999, then 4'002.
	for (std::uint64_t step = 0; step < 3; ++step) {
		TakeDue(schedules, kPortSweepOffsetMs + step * kPortSweepStepMs);
	}
	schedules.CancelDialIn(peer, 4'001);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	schedules.CancelDialIn(peer, 4'002);
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

TEST(NatServerHolePunch, AReplacingScheduleSweepsOnTheAdmissionItTakesOverOnce)
{
	const auto refuse = [](const IPv4 &, RendezvousPath) { return false; };
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 9 } };
	schedules.Start(peer, 4'000, 0, RendezvousPath::KadRequester);
	ASSERT_FALSE(schedules.TransferableSweep(peer, 4'000));
	TakeDue(schedules, kPortSweepOffsetMs);
	ASSERT_TRUE(schedules.TransferableSweep(peer, 4'000));

	// The hinted endpoint's schedule sweeps without asking the budget again.
	schedules.DropEndpoint(peer, 4'000);
	schedules.Start(peer, 6'000, 1'000, RendezvousPath::KadRequester, std::nullopt, { 4'000 }, true);
	const std::vector<PunchDue> owed = schedules.TakeDue(20'000, refuse);
	ASSERT_EQUALS((std::size_t)(2 * kPortSweepHalfWidth),
		(std::size_t)std::count_if(owed.begin(), owed.end(), [](const PunchDue &due) {
			return due.kind == PunchDue::SweepPort;
		}));

	// Taken over once: a schedule that replaces that one asks the budget itself.
	schedules.Start(peer, 7'000, 30'000, RendezvousPath::KadRequester, std::nullopt, {}, true);
	TakeDue(schedules, 30'000 + kPortSweepOffsetMs);
	ASSERT_FALSE(schedules.TransferableSweep(peer, 7'000));
}

TEST(NatServerHolePunch, DroppingAnEndpointLeavesTheOtherSchedulesAtTheAddress)
{
	PunchScheduleSet schedules;
	const IPv4 shared{ { 192, 0, 2, 9 } };
	schedules.Start(shared, 4'000, 0, RendezvousPath::KadRequester);
	// Unlike a punch from an unknown port, which ends the lone schedule there.
	schedules.DropEndpoint(shared, 6'000);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	schedules.Start(shared, 5'000, 0, RendezvousPath::KadRequester);
	schedules.DropEndpoint(shared, 4'000);
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	ASSERT_TRUE(TakeDue(schedules, 0)[0].udpPort == 5'000);
}

// The NAT callback keepalive asks this, so it never lands in the middle of a step.
TEST(NatServerHolePunch, AScheduleRunsUntilItsLastPunch)
{
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 4 } };
	schedules.Start(peer, 4'662, 0, RendezvousPath::NatCallback);
	ASSERT_TRUE(schedules.Runs(peer, 4'662));
	ASSERT_FALSE(schedules.Runs(peer, 4'663));
	ASSERT_FALSE(schedules.Runs({ { 192, 0, 2, 5 } }, 4'662));
	ASSERT_FALSE(TakeDue(schedules, 10'000).empty());
	ASSERT_FALSE(schedules.Runs(peer, 4'662));

	schedules.Start(peer, 4'662, 20'000, RendezvousPath::NatCallback);
	schedules.DropEndpoint(peer, 4'662);
	ASSERT_FALSE(schedules.Runs(peer, 4'662));
}

// A NAT callback dial 5 s into a wake's sweep: the requester could punch only after the dial's
// reverse, so the dial sweeps on the wake's admission.
TEST(NatServerHolePunch, ANatCallbackDialSweepsOnTheAdmissionOfTheScheduleItReplaces)
{
	const auto refuse = [](const IPv4 &, RendezvousPath) { return false; };
	const auto sweptPorts = [](const std::vector<PunchDue> &owed) {
		return std::count_if(owed.begin(), owed.end(), [](const PunchDue &due) {
			return due.kind == PunchDue::SweepPort;
		});
	};
	PunchScheduleSet schedules;
	const IPv4 peer{ { 192, 0, 2, 6 } };
	schedules.Start(peer, 4'662, 0, RendezvousPath::ServerPunch);
	TakeDue(schedules, kPortSweepOffsetMs);
	schedules.Start(peer,
		4'662,
		5'000,
		RendezvousPath::NatCallback,
		std::nullopt,
		{},
		schedules.TransferableSweep(peer, 4'662));
	ASSERT_EQUALS((long)(2 * kPortSweepHalfWidth), (long)sweptPorts(schedules.TakeDue(15'000, refuse)));

	// Passed on no further: a dial that replaces the inheriting schedule asks the budget itself.
	schedules.Start(peer, 4'662, 20'000, RendezvousPath::ServerPunch);
	TakeDue(schedules, 20'000 + kPortSweepOffsetMs);
	schedules.Start(peer,
		4'662,
		21'000,
		RendezvousPath::NatCallback,
		std::nullopt,
		{},
		schedules.TransferableSweep(peer, 4'662));
	ASSERT_FALSE(schedules.TransferableSweep(peer, 4'662));
	schedules.Start(peer,
		4'662,
		21'100,
		RendezvousPath::NatCallback,
		std::nullopt,
		{},
		schedules.TransferableSweep(peer, 4'662));
	ASSERT_EQUALS(0L, (long)sweptPorts(schedules.TakeDue(35'000, refuse)));
}

TEST(NatServerHolePunch, TheNextDueTimeDrivesThePunchTimer)
{
	PunchScheduleSet schedules;
	ASSERT_EQUALS((std::uint64_t)UINT64_MAX, schedules.NextDueAt());
	schedules.Start({ { 192, 0, 2, 6 } }, 4'000, 1'000, RendezvousPath::ServerPunch);
	ASSERT_EQUALS((std::uint64_t)1'000, schedules.NextDueAt());
	TakeDue(schedules, 1'000);
	ASSERT_EQUALS((std::uint64_t)1'100, schedules.NextDueAt());
	TakeDue(schedules, 60'000);
	ASSERT_EQUALS((std::uint64_t)UINT64_MAX, schedules.NextDueAt());
}

TEST(NatServerHolePunch, OneSweepPerAddressEveryFiveMinutes)
{
	SweepBudget budget;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	ASSERT_TRUE(budget.Admit(peer, 1'000));
	ASSERT_FALSE(budget.Admit(peer, 1'000 + kSweepIpIntervalMs - 1));
	ASSERT_TRUE(budget.Admit(peer, 1'000 + kSweepIpIntervalMs));
	// Another address has a budget of its own.
	ASSERT_TRUE(budget.Admit({ { 192, 0, 2, 2 } }, 1'000 + kSweepIpIntervalMs));
}

TEST(NatServerHolePunch, AtMostTenSweepsInAnyMinute)
{
	SweepBudget budget;
	for (std::size_t i = 0; i < kMaxSweepsPerWindow; ++i) {
		ASSERT_TRUE(budget.Admit({ { 10, 0, 0, static_cast<std::uint8_t>(i) } }, 0));
	}
	ASSERT_FALSE(budget.Admit({ { 10, 0, 0, 100 } }, 0));
	ASSERT_FALSE(budget.Admit({ { 10, 0, 0, 100 } }, kSweepWindowMs - 1));
	ASSERT_TRUE(budget.Admit({ { 10, 0, 0, 100 } }, kSweepWindowMs));
}

TEST(NatServerHolePunch, ARefusedSweepSpendsNeitherBudget)
{
	SweepBudget budget;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	ASSERT_TRUE(budget.Admit(peer, 0));
	ASSERT_FALSE(budget.Admit(peer, 10));
	// Had the refusal spent the minute's budget, one of these would already be over it.
	for (std::size_t i = 0; i + 1 < kMaxSweepsPerWindow; ++i) {
		ASSERT_TRUE(budget.Admit({ { 10, 0, 1, static_cast<std::uint8_t>(i) } }, 20));
	}
	ASSERT_FALSE(budget.Admit({ { 10, 0, 1, 200 } }, 20));
}

TEST(NatServerHolePunch, AClockGoingBackDoesNotHoldAnAddressBack)
{
	SweepBudget budget;
	const IPv4 peer{ { 192, 0, 2, 1 } };
	ASSERT_TRUE(budget.Admit(peer, 1'000'000));
	ASSERT_TRUE(budget.Admit(peer, 0));
	ASSERT_FALSE(budget.Admit(peer, 1));
}

// Ten sweeps a minute, each address kept five minutes, leave at most 50 live addresses. Only a
// clock that went back fills all 64: the addresses swept at the later time stay live.
TEST(NatServerHolePunch, TheSweptAddressListDropsTheOldestPastItsCap)
{
	SweepBudget budget;
	const auto address = [](std::size_t n) {
		return IPv4{ { 10, 2, static_cast<std::uint8_t>(n >> 8), static_cast<std::uint8_t>(n) } };
	};
	std::size_t swept = 0;
	const auto sweep = [&](std::size_t count, std::uint64_t now) {
		for (std::size_t i = 0; i < count; ++i) {
			ASSERT_TRUE(budget.Admit(address(swept++), now));
		}
	};
	for (std::uint64_t minute = 0; minute < 4; ++minute) {
		sweep(kMaxSweepsPerWindow, minute * kSweepWindowMs);
	}
	// Address 0 is still within its five minutes, but this call empties the minute window: once the
	// clock goes back, Prune() keeps every record later than now.
	ASSERT_FALSE(budget.Admit(address(0), 4 * kSweepWindowMs));
	const std::uint64_t back = 500;
	sweep(kMaxSweepsPerWindow, back);
	sweep(kMaxSweepsPerWindow, back + kSweepWindowMs);
	const std::uint64_t now = back + 2 * kSweepWindowMs;
	ASSERT_FALSE(budget.Admit(address(0), now));
	sweep(kMaxSweptAddresses - swept, now);
	sweep(1, now);
	// The first address made room, so it may be swept again within its five minutes.
	ASSERT_TRUE(budget.Admit(address(0), now));
	ASSERT_FALSE(budget.Admit(address(2), now));
}

TEST(NatServerHolePunch, AFailedHolePunchFallsBackToTheNatCallbackOnce)
{
	using NatServerHolePunch::kHolePunchFallbackMs;
	using NatServerHolePunch::ShouldFallBackToNatCallback;
	const std::uint64_t sentAt = 1'000'000;
	ASSERT_FALSE(ShouldFallBackToNatCallback(true, false, sentAt, sentAt + kHolePunchFallbackMs - 1));
	ASSERT_TRUE(ShouldFallBackToNatCallback(true, false, sentAt, sentAt + kHolePunchFallbackMs));
	ASSERT_FALSE(ShouldFallBackToNatCallback(true, true, sentAt, sentAt + kHolePunchFallbackMs));
	ASSERT_FALSE(ShouldFallBackToNatCallback(false, false, sentAt, sentAt + kHolePunchFallbackMs));
	// A clock before the send, as after a wrap, waits rather than firing.
	ASSERT_FALSE(ShouldFallBackToNatCallback(true, false, sentAt, sentAt - 1));
}

TEST(NatServerHolePunch, TheNatCallbackFallbackIsReArmedByANewPunch)
{
	HolePunchFallback fallback;
	ASSERT_FALSE(fallback.IsDue(1'000'000));
	fallback.OnPunchSent(0);
	ASSERT_FALSE(fallback.IsDue(kHolePunchFallbackMs - 1));
	ASSERT_TRUE(fallback.IsDue(kHolePunchFallbackMs));
	fallback.OnFallback(true, kHolePunchFallbackMs);
	ASSERT_FALSE(fallback.IsDue(10 * kHolePunchFallbackMs));
	fallback.OnPunchSent(10 * kHolePunchFallbackMs);
	ASSERT_TRUE(fallback.IsDue(11 * kHolePunchFallbackMs));
	fallback.Reset();
	ASSERT_FALSE(fallback.IsDue(100 * kHolePunchFallbackMs));
}

TEST(NatServerHolePunch, ARequestThatNeverWentOutLeavesTheFallbackForLater)
{
	HolePunchFallback fallback;
	fallback.OnPunchSent(0);
	fallback.OnFallback(false, kHolePunchFallbackMs);
	// Not spent, but not asked again on the next tick either.
	ASSERT_FALSE(fallback.IsDue(kHolePunchFallbackMs + 1));
	ASSERT_TRUE(fallback.IsDue(2 * kHolePunchFallbackMs));
}

TEST(NatServerHolePunch, ARefusedHolePunchFallsBackAtOnceAndOnlyOnce)
{
	HolePunchFallback fallback;
	// No punch out: a refusal has nothing to fail.
	fallback.OnPunchRefused();
	ASSERT_FALSE(fallback.IsDue(10 * kHolePunchFallbackMs));
	fallback.OnPunchSent(1'000);
	ASSERT_FALSE(fallback.IsDue(1'001));
	fallback.OnPunchRefused();
	ASSERT_TRUE(fallback.IsDue(1'001));
	fallback.OnFallback(true, 1'001);
	ASSERT_FALSE(fallback.IsDue(1'002));
	// A repeated refusal, or the interval passing, does not use the callback a second time.
	fallback.OnPunchRefused();
	ASSERT_FALSE(fallback.IsDue(1'000 + kHolePunchFallbackMs));
	// A new punch is not refused until its own 0x62.
	fallback.OnPunchSent(2 * kHolePunchFallbackMs);
	ASSERT_FALSE(fallback.IsDue(2 * kHolePunchFallbackMs + 1));
}

TEST(NatServerHolePunch, ARefusedPunchStaysRefusedUntilTheNextOne)
{
	HolePunchFallback fallback;
	fallback.OnPunchRefused();
	ASSERT_FALSE(fallback.PunchRefused()); // No punch went out.
	fallback.OnPunchSent(0);
	ASSERT_FALSE(fallback.PunchRefused());
	fallback.OnPunchRefused();
	ASSERT_TRUE(fallback.PunchRefused());
	// Whatever the fallback did, the refused punch gives nothing more.
	fallback.OnFallback(false, 10);
	ASSERT_TRUE(fallback.PunchRefused());
	fallback.OnFallback(true, 20);
	ASSERT_TRUE(fallback.PunchRefused());
	fallback.OnPunchSent(30);
	ASSERT_FALSE(fallback.PunchRefused());
	fallback.OnPunchRefused();
	fallback.Reset();
	ASSERT_FALSE(fallback.PunchRefused());
}

TEST(NatServerHolePunch, ARefusalWhoseFallbackCannotGoOutWaitsTheUsualInterval)
{
	HolePunchFallback fallback;
	fallback.OnPunchSent(0);
	fallback.OnPunchRefused();
	ASSERT_TRUE(fallback.IsDue(10));
	fallback.OnFallback(false, 10);
	// Not asked again on every tick.
	ASSERT_FALSE(fallback.IsDue(11));
	ASSERT_FALSE(fallback.IsDue(10 + kHolePunchFallbackMs - 1));
	ASSERT_TRUE(fallback.IsDue(10 + kHolePunchFallbackMs));
}

TEST(NatServerHolePunch, AServerLoginEndsTheServerSchedulesButNotTheKadBuddys)
{
	PunchScheduleSet schedules;
	const IPv4 server{ { 192, 0, 2, 1 } };
	const IPv4 callback{ { 192, 0, 2, 2 } };
	const IPv4 kad{ { 192, 0, 2, 3 } };
	schedules.Start(server, 4'662, 0, RendezvousPath::ServerPunch);
	schedules.Start(callback, 4'662, 0, RendezvousPath::NatCallback);
	schedules.Start(kad, 4'662, 0, RendezvousPath::KadBuddy);
	schedules.ClearServerPaths();
	ASSERT_EQUALS((std::size_t)1, schedules.Size());
	// The schedule left is the Kad peer's, with all its punches and its sweep.
	const std::vector<PunchDue> first = TakeDue(schedules, 0);
	ASSERT_EQUALS((std::size_t)1, first.size());
	ASSERT_TRUE(first[0].peerIP == kad);
	ASSERT_EQUALS((std::size_t)70, TakeDue(schedules, 10'000).size());
	ASSERT_EQUALS((std::size_t)0, schedules.Size());
}

namespace
{
CNetworkAddress Ipv6(std::uint8_t first, std::uint8_t second)
{
	std::array<std::uint8_t, 16> bytes{};
	bytes[0] = first;
	bytes[1] = second;
	bytes[15] = 1;
	return CNetworkAddress::FromIPv6Bytes(bytes.data());
}

// A 0x61 whose IPv4 is @a ipv4 and whose IPv6 endpoint is @a ipv6 on @a port6, built by hand so
// the plan is tested apart from the parser (which already drops a non-global address).
Info InfoWith(const IPv4 &ipv4, std::optional<CNetworkAddress> ipv6, std::uint16_t port6)
{
	Info info{};
	info.peerIP = ipv4;
	info.tcpPort = 4'662;
	info.udpPort = 4'672;
	info.peerIPv6 = ipv6;
	info.peerUdpPort6 = port6;
	return info;
}

const IPv4 kNoIPv4{};
const IPv4 kSomeIPv4{ { 192, 0, 2, 1 } };
} // namespace

TEST(NatServerHolePunch, AnIPv4OnlyInfoPlansNoIPv6Endpoint)
{
	const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kSomeIPv4, std::nullopt, 0), true);
	ASSERT_TRUE(plan.ipv4);
	ASSERT_FALSE(plan.ipv6.has_value());
}

TEST(NatServerHolePunch, AGlobalIPv6WithoutIPv4IsRegisteredOnItsOwnPort)
{
	const CNetworkAddress peer6 = Ipv6(0x2a, 0x00);
	const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kNoIPv4, peer6, 5'555), true);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_TRUE(plan.ipv6.has_value());
	ASSERT_TRUE(*plan.ipv6 == peer6);
	// The IPv6 port, not the IPv4 one (4672).
	ASSERT_EQUALS((std::uint16_t)5'555, plan.udpPort6);
}

TEST(NatServerHolePunch, AnIPv6OnlyInfoPlansNothingWhenTheBuildCannotExpectIPv6)
{
	const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kNoIPv4, Ipv6(0x2a, 0x00), 5'555), false);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_FALSE(plan.ipv6.has_value());
}

TEST(NatServerHolePunch, ADualInfoKeepsBothEndpoints)
{
	const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kSomeIPv4, Ipv6(0x2a, 0x00), 5'555), true);
	ASSERT_TRUE(plan.ipv4);
	ASSERT_TRUE(plan.ipv6.has_value());
	// Where the build cannot expect an IPv6 the same frame is the IPv4 one.
	const InfoEndpoints v4 = PlanInfoEndpoints(InfoWith(kSomeIPv4, Ipv6(0x2a, 0x00), 5'555), false);
	ASSERT_TRUE(v4.ipv4);
	ASSERT_FALSE(v4.ipv6.has_value());
}

TEST(NatServerHolePunch, ANonGlobalIPv6IsNeverRegistered)
{
	const std::array<std::uint8_t, 16> zeros{};
	const CNetworkAddress unspecified = CNetworkAddress::FromIPv6Bytes(zeros.data());
	// Link-local, unique-local, loopback (::1) and the unspecified address (::).
	for (const CNetworkAddress &peer6 :
		{ Ipv6(0xfe, 0x80), Ipv6(0xfd, 0x00), Ipv6(0x00, 0x00), unspecified }) {
		const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kNoIPv4, peer6, 5'555), true);
		ASSERT_FALSE(plan.ipv4);
		ASSERT_FALSE(plan.ipv6.has_value());
	}
}

TEST(NatServerHolePunch, AnIPv6WithoutAPortIsNeverRegistered)
{
	const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kNoIPv4, Ipv6(0x2a, 0x00), 0), true);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_FALSE(plan.ipv6.has_value());
}

TEST(NatServerHolePunch, AnInfoWithNeitherEndpointIsUnusable)
{
	const InfoEndpoints plan = PlanInfoEndpoints(InfoWith(kNoIPv4, std::nullopt, 0), true);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_FALSE(plan.ipv6.has_value());
}

TEST(NatServerHolePunch, AParsed54ByteInfoWithZeroIPv4PlansTheIPv6)
{
	std::array<std::uint8_t, 54> frame{};
	frame[4] = 0x36; // tcp port 4662
	frame[5] = 0x12;
	frame[6] = 0x40; // udp port 4672
	frame[7] = 0x12;
	frame[36] = 0x2a; // 2a00::1
	frame[51] = 0x01;
	frame[52] = 0x57; // udp6 port 5463
	frame[53] = 0x15;
	const auto info = ParseInfo(frame.data(), frame.size());
	ASSERT_TRUE(info.has_value());
	const InfoEndpoints plan = PlanInfoEndpoints(*info, true);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_TRUE(plan.ipv6.has_value());
	ASSERT_EQUALS((std::uint16_t)5'463, plan.udpPort6);
}

TEST(NatServerHolePunch, AnIPv6OnlyPairWithZeroIPv4AddressAndPortsPlansTheIPv6)
{
	Info info = InfoWith(kNoIPv4, Ipv6(0x2a, 0x00), 5'555);
	info.udpPort = 0;
	info.tcpPort = 0;
	const InfoEndpoints plan = PlanInfoEndpoints(info, true);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_TRUE(plan.ipv6.has_value());
}

TEST(NatServerHolePunch, AnIPv4WithAZeroPortIsNoIPv4EndpointButTheIPv6Stays)
{
	Info noUdp = InfoWith(kSomeIPv4, Ipv6(0x2a, 0x00), 5'555);
	noUdp.udpPort = 0;
	ASSERT_FALSE(PlanInfoEndpoints(noUdp, true).ipv4);
	ASSERT_TRUE(PlanInfoEndpoints(noUdp, true).ipv6.has_value());
	Info noTcp = InfoWith(kSomeIPv4, Ipv6(0x2a, 0x00), 5'555);
	noTcp.tcpPort = 0;
	ASSERT_FALSE(PlanInfoEndpoints(noTcp, true).ipv4);
	ASSERT_TRUE(PlanInfoEndpoints(noTcp, true).ipv6.has_value());
}

TEST(NatServerHolePunch, ZeroPortsWithoutAnIPv6AreUnusable)
{
	Info info = InfoWith(kSomeIPv4, std::nullopt, 0);
	info.udpPort = 0;
	info.tcpPort = 0;
	const InfoEndpoints plan = PlanInfoEndpoints(info, true);
	ASSERT_FALSE(plan.ipv4);
	ASSERT_FALSE(plan.ipv6.has_value());
}

namespace
{
CNetworkAddress PeerV6(unsigned last)
{
	return CNetworkAddress::FromString("2001:4860::" + std::to_string(last));
}
} // namespace

TEST(NatServerHolePunch, AnIPv6BurstSendsItsFirstPunchAtOnce)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 1'000);
	ASSERT_EQUALS(1u, bursts.Size());
	ASSERT_EQUALS(1'000u, bursts.NextDueAt());
	const auto due = bursts.TakeDue(1'000);
	ASSERT_EQUALS(1u, due.size());
	ASSERT_TRUE(due[0].address == PeerV6(1));
	ASSERT_EQUALS(4672u, due[0].port);
	ASSERT_FALSE(due[0].cryptHash.has_value());
}

TEST(NatServerHolePunch, AnIPv6BurstRepeatsEveryIntervalAndEnds)
{
	IPv6PunchBursts bursts;
	const Hash hash{ { 1 } };
	bursts.Start(PeerV6(1), 4672, 0, hash);
	ASSERT_EQUALS(1u, bursts.TakeDue(0).size());
	ASSERT_EQUALS(0u, bursts.TakeDue(kSteadyPunchIntervalMs - 1).size());
	std::size_t sent = 1;
	for (std::uint64_t at = kSteadyPunchIntervalMs; at < kSteadyPunchWindowMs;
		at += kSteadyPunchIntervalMs) {
		const auto due = bursts.TakeDue(at);
		ASSERT_EQUALS(1u, due.size());
		ASSERT_TRUE(due[0].cryptHash == std::optional<Hash>(hash));
		++sent;
	}
	ASSERT_EQUALS(IPv6PunchBursts::kPunchesPerBurst, sent);
	ASSERT_EQUALS(5u, sent);
	ASSERT_EQUALS(0u, bursts.Size());
	ASSERT_EQUALS(0u, bursts.TakeDue(kSteadyPunchWindowMs).size());
	ASSERT_EQUALS(UINT64_MAX, bursts.NextDueAt());
}

TEST(NatServerHolePunch, ALateTickSendsOneIPv6PunchNotACatchUp)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 0);
	ASSERT_EQUALS(1u, bursts.TakeDue(0).size());
	ASSERT_EQUALS(1u, bursts.TakeDue(350).size());
	ASSERT_EQUALS(450u, bursts.NextDueAt());
}

TEST(NatServerHolePunch, ASecondIPv6BurstForTheSameEndpointReplacesTheFirst)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 0);
	ASSERT_EQUALS(1u, bursts.TakeDue(0).size());
	bursts.Start(PeerV6(1), 4672, 200);
	ASSERT_EQUALS(1u, bursts.Size());
	ASSERT_EQUALS(1u, bursts.TakeDue(200).size());
	// The same address at another port is another endpoint.
	bursts.Start(PeerV6(1), 4673, 200);
	ASSERT_EQUALS(2u, bursts.Size());
}

TEST(NatServerHolePunch, AFullIPv6BurstSetDropsTheOldestForANewEndpoint)
{
	IPv6PunchBursts bursts;
	for (unsigned i = 1; i <= IPv6PunchBursts::kMaxIPv6Bursts; ++i) {
		bursts.Start(PeerV6(i), 4672, i);
	}
	ASSERT_EQUALS(IPv6PunchBursts::kMaxIPv6Bursts, bursts.Size());
	bursts.Start(PeerV6(100), 4672, 50);
	ASSERT_EQUALS(IPv6PunchBursts::kMaxIPv6Bursts, bursts.Size());
	ASSERT_FALSE(bursts.Cancel(PeerV6(1), 4672));
	ASSERT_TRUE(bursts.Cancel(PeerV6(2), 4672));
	ASSERT_TRUE(bursts.Cancel(PeerV6(100), 4672));
}

TEST(NatServerHolePunch, CancellingAnIPv6BurstStopsOnlyThatEndpoint)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 0);
	bursts.Start(PeerV6(2), 4672, 0);
	ASSERT_FALSE(bursts.Cancel(PeerV6(1), 4673));
	ASSERT_TRUE(bursts.Cancel(PeerV6(1), 4672));
	ASSERT_FALSE(bursts.Cancel(PeerV6(1), 4672));
	const auto due = bursts.TakeDue(0);
	ASSERT_EQUALS(1u, due.size());
	ASSERT_TRUE(due[0].address == PeerV6(2));
}

TEST(NatServerHolePunch, ClearingTheIPv6BurstsEmptiesThem)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 0);
	bursts.Start(PeerV6(2), 4672, 0);
	bursts.Clear();
	ASSERT_EQUALS(0u, bursts.Size());
	ASSERT_EQUALS(0u, bursts.TakeDue(0).size());
	ASSERT_EQUALS(UINT64_MAX, bursts.NextDueAt());
}

TEST(NatServerHolePunch, AnIPv6BurstNobodyServedExpiresWithTheExpectedEndpoint)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 0);
	ASSERT_EQUALS(0u, bursts.TakeDue(kExpectedEndpointTtlMs).size());
	ASSERT_EQUALS(0u, bursts.Size());
}

TEST(NatServerHolePunch, AnIPv6BurstSurvivesAClockThatMovesBackwards)
{
	IPv6PunchBursts bursts;
	bursts.Start(PeerV6(1), 4672, 100'000);
	// Unsigned, now - started would wrap to a huge value and look expired.
	ASSERT_EQUALS(0u, bursts.TakeDue(100'000 - 1'000).size());
	ASSERT_EQUALS(1u, bursts.Size());
	ASSERT_EQUALS(1u, bursts.TakeDue(100'000).size());
}

TEST(NatServerHolePunch, AnIPv6PunchNeedsAPortAGlobalAddressAndAKey)
{
	const IPv6PunchFacts ok{ true, false, false };
	ASSERT_TRUE(ShouldPunchIPv6(PeerV6(1), 4672, ok));
	ASSERT_FALSE(ShouldPunchIPv6(PeerV6(1), 0, ok));
	ASSERT_FALSE(ShouldPunchIPv6(PeerV6(1), 4672, IPv6PunchFacts{ false, false, false }));
	for (const char *text : { "fd00::1", "fe80::1", "2001:db8::1", "::1", "2001:4860::1%3" }) {
		ASSERT_FALSE(ShouldPunchIPv6(CNetworkAddress::FromString(text), 4672, ok));
	}
	ASSERT_FALSE(ShouldPunchIPv6(CNetworkAddress::FromString("192.0.2.1"), 4672, ok));
	ASSERT_FALSE(ShouldPunchIPv6(CNetworkAddress::FromString("::ffff:192.0.2.1"), 4672, ok));
	// A mapped IPv4 that is globally routable must still be refused, as only a native IPv6 is punched.
	ASSERT_FALSE(ShouldPunchIPv6(CNetworkAddress::FromString("::ffff:8.8.8.8"), 4672, ok));
	ASSERT_FALSE(ShouldPunchIPv6(CNetworkAddress::Absent(), 4672, ok));
}

TEST(NatServerHolePunch, AnIPv6PunchUnderRequiredObfuscationNeedsAHash)
{
	ASSERT_FALSE(ShouldPunchIPv6(PeerV6(1), 4672, IPv6PunchFacts{ true, true, false }));
	ASSERT_TRUE(ShouldPunchIPv6(PeerV6(1), 4672, IPv6PunchFacts{ true, true, true }));
	ASSERT_TRUE(ShouldPunchIPv6(PeerV6(1), 4672, IPv6PunchFacts{ true, false, false }));
}

// (cryptRequired, hasCryptHash, canKey): without "require" the punches go plain when they must.
TEST(NatServerHolePunch, AnIPv4PunchUnderRequiredObfuscationNeedsAHashAndAKey)
{
	ASSERT_TRUE(IPv4PunchRefusalOf(false, false, false) == IPv4PunchRefusal::None);
	ASSERT_TRUE(IPv4PunchRefusalOf(true, true, true) == IPv4PunchRefusal::None);
	ASSERT_TRUE(IPv4PunchRefusalOf(true, false, true) == IPv4PunchRefusal::NoCryptHash);
	ASSERT_TRUE(IPv4PunchRefusalOf(true, false, false) == IPv4PunchRefusal::NoCryptHash);
	ASSERT_TRUE(IPv4PunchRefusalOf(true, true, false) == IPv4PunchRefusal::NoKey);
}

TEST(NatServerHolePunch, AnIPv6HolePunchIsAdmittedOnlyEmptyAndFromAnExpectedPeer)
{
	ASSERT_TRUE(AdmitsIPv6HolePunch(OP_HOLEPUNCH, 0, [] { return true; }));
	ASSERT_FALSE(AdmitsIPv6HolePunch(OP_HOLEPUNCH, 0, [] { return false; }));
	ASSERT_FALSE(AdmitsIPv6HolePunch(OP_HOLEPUNCH, 1, [] { return true; }));
	ASSERT_FALSE(AdmitsIPv6HolePunch(OP_NATT_ENDPOINT_HINT, 0, [] { return true; }));
	ASSERT_FALSE(AdmitsIPv6HolePunch(OP_REASKCALLBACKUDP, 0, [] { return true; }));
	// The expectation is asked only of a frame that could be admitted.
	bool asked = false;
	ASSERT_FALSE(AdmitsIPv6HolePunch(OP_NATT_ENDPOINT_HINT, 0, [&] {
		asked = true;
		return true;
	}));
	ASSERT_FALSE(asked);
}

namespace
{
//! What AdmitsRendezvousPeer() asked, for a peer whose facts are given.
struct RendezvousFacts
{
	bool ipv4Allowed;
	bool filtered;
	bool banned;
	bool askedIPv4 = false;
	bool askedFiltered = false;
	bool askedBanned = false;

	bool Admits(const CNetworkAddress &peer)
	{
		return AdmitsRendezvousPeer(
			peer,
			[&] {
				askedIPv4 = true;
				return ipv4Allowed;
			},
			[&] {
				askedFiltered = true;
				return filtered;
			},
			[&] {
				askedBanned = true;
				return banned;
			});
	}
};
} // namespace

TEST(NatServerHolePunch, AnIPv6RendezvousPeerNeedsToBeNeitherFilteredNorBanned)
{
	const CNetworkAddress peer = PeerV6(1);
	RendezvousFacts none{ false, false, false };
	ASSERT_TRUE(none.Admits(peer));
	RendezvousFacts filtered{ false, true, false };
	ASSERT_FALSE(filtered.Admits(peer));
	RendezvousFacts banned{ false, false, true };
	ASSERT_FALSE(banned.Admits(peer));
	RendezvousFacts both{ false, true, true };
	ASSERT_FALSE(both.Admits(peer));
	// The IPv4 policy is not the one that decides an IPv6 peer.
	ASSERT_FALSE(none.askedIPv4);
}

TEST(NatServerHolePunch, AnIPv4RendezvousPeerFollowsTheIPv4PolicyAlone)
{
	for (const char *text : { "198.51.100.7", "::ffff:198.51.100.7" }) {
		const CNetworkAddress peer = CNetworkAddress::FromString(text);
		// Filtered and banned say nothing of an IPv4: the IPv4 policy already holds them.
		RendezvousFacts allowed{ true, true, true };
		ASSERT_TRUE(allowed.Admits(peer));
		RendezvousFacts refused{ false, false, false };
		ASSERT_FALSE(refused.Admits(peer));
		ASSERT_TRUE(allowed.askedIPv4 && refused.askedIPv4);
		ASSERT_FALSE(allowed.askedFiltered || allowed.askedBanned);
		ASSERT_FALSE(refused.askedFiltered || refused.askedBanned);
	}
}

TEST(NatServerHolePunch, NoAddressIsNoRendezvousPeer)
{
	RendezvousFacts facts{ true, false, false };
	ASSERT_FALSE(facts.Admits(CNetworkAddress::Absent()));
}

TEST(NatServerHolePunch, AFilteredIPv6RendezvousPeerIsNotAskedAboutBans)
{
	// The filter refuses it first: nothing else is spent on it.
	RendezvousFacts facts{ false, true, true };
	ASSERT_FALSE(facts.Admits(PeerV6(1)));
	ASSERT_TRUE(facts.askedFiltered);
	ASSERT_FALSE(facts.askedBanned);
}

namespace
{
const IPv4 kIPv4{ { 192, 0, 2, 1 } };
} // namespace

TEST(NatServerHolePunch, TheIPv4EndpointOfAnInfoIsDialledFirstAndItsIPv6OneAfter)
{
	ASSERT_TRUE(PlanIPv6Dial(false, true) == IPv6DialPlan::None);
	ASSERT_TRUE(PlanIPv6Dial(false, false) == IPv6DialPlan::None);
	ASSERT_TRUE(PlanIPv6Dial(true, true) == IPv6DialPlan::AfterIPv4);
	// No IPv4 dial started, so nothing goes first.
	ASSERT_TRUE(PlanIPv6Dial(true, false) == IPv6DialPlan::Now);
}

TEST(NatServerHolePunch, AnIPv6FallbackDialWaitsForItsDelayAndKeepsItsVouchedPeer)
{
	IPv6FallbackDialSchedule fallbacks;
	VouchedPeer vouched;
	vouched.userHash.fill(0x22);
	vouched.cryptOptions = 0x01;
	fallbacks.Schedule(CNetworkAddress::FromString("2001:4860::1"), 4672, 10, vouched, kIPv4);
	ASSERT_TRUE(fallbacks.TakeDue(10 + kIPv6FallbackDialDelayMs - 1).empty());
	const auto due = fallbacks.TakeDue(10 + kIPv6FallbackDialDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_TRUE(due[0].address == CNetworkAddress::FromString("2001:4860::1"));
	ASSERT_EQUALS(4672, due[0].udpPort);
	ASSERT_TRUE(due[0].peer.userHash == vouched.userHash);
	ASSERT_TRUE(due[0].peer.cryptOptions == vouched.cryptOptions);
	ASSERT_TRUE(fallbacks.TakeDue(100000).empty());
}

TEST(NatServerHolePunch, ANewerInfoForThePeerReplacesItsIPv6FallbackDial)
{
	IPv6FallbackDialSchedule fallbacks;
	VouchedPeer p;
	p.userHash.fill(0x11);
	VouchedPeer q;
	q.userHash.fill(0x22);
	fallbacks.Schedule(CNetworkAddress::FromString("2001:4860::1"), 4000, 0, p, kIPv4);
	fallbacks.Schedule(CNetworkAddress::FromString("2001:4860::2"), 4000, 0, q, kIPv4);
	fallbacks.Schedule(CNetworkAddress::FromString("2001:4860::1"), 5000, 1000, p, kIPv4);
	ASSERT_EQUALS((std::size_t)2, fallbacks.Size());
	auto due = fallbacks.TakeDue(kIPv6FallbackDialDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_TRUE(due[0].peer.userHash == q.userHash);
	due = fallbacks.TakeDue(1000 + kIPv6FallbackDialDelayMs);
	ASSERT_EQUALS((std::size_t)1, due.size());
	ASSERT_EQUALS(5000, due[0].udpPort);
}

TEST(NatServerHolePunch, IPv6FallbackDialsAreBounded)
{
	IPv6FallbackDialSchedule fallbacks;
	for (std::size_t i = 0; i <= kMaxDialBacks; ++i) {
		VouchedPeer peer;
		peer.userHash.fill(static_cast<std::uint8_t>(i + 1));
		fallbacks.Schedule(CNetworkAddress::FromString("2001:4860::" + std::to_string(i + 1)),
			4672,
			i,
			peer,
			kIPv4);
	}
	ASSERT_EQUALS(kMaxDialBacks, fallbacks.Size());
	const auto due = fallbacks.TakeDue(100000);
	ASSERT_EQUALS(kMaxDialBacks, due.size());
	// The oldest went first.
	ASSERT_TRUE(due[0].address == CNetworkAddress::FromString("2001:4860::2"));
}

TEST(NatServerHolePunch, OnlyAHelloFromTheDialledIPv4HostCancelsAnIPv6FallbackDial)
{
	IPv6FallbackDialSchedule fallbacks;
	VouchedPeer peer;
	peer.userHash.fill(0x33);
	fallbacks.Schedule(CNetworkAddress::FromString("2001:4860::1"), 4672, 0, peer, kIPv4);
	// Another host naming the hash ends nothing, nor does the host with another hash.
	fallbacks.CancelPeer({ { 198, 51, 100, 7 } }, peer.userHash);
	Hash other;
	other.fill(0x44);
	fallbacks.CancelPeer(kIPv4, other);
	ASSERT_EQUALS((std::size_t)1, fallbacks.Size());
	fallbacks.CancelPeer(kIPv4, peer.userHash);
	ASSERT_EQUALS((std::size_t)0, fallbacks.Size());
	ASSERT_TRUE(fallbacks.TakeDue(100000).empty());
}
