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

// The served node's 0x11 (OP_NATT_FRAME_IPV6HANDOFF) handoff to the IPv6 endpoint a forwarded
// 0xA0 named: the rule that lets it through, the payload bytes, and the repeat timing. The
// wiring around them needs theApp: HandleForwardedRendezvous() counts under theApp's buddy
// stats, SendNatTPacket() leaves through the socket, ExpectNatTPeer() records in the QUIC
// registry, and the stop hooks run in NoteRendezvousHello() and the punch cancel. The handoff
// registry's survival across a server login is wiring too: ResetServerPunchSchedules() no longer
// clears it, and removing that call is the whole change, so it is declared untested here. As for
// the other socket handlers (unittests/tests/ReservedProtocolFramesTest.cpp and its entry in
// unittests/tests/CMakeLists.txt), what is tested here is the pure part: the rule, the payload
// and the registry, with the clock injected.

#include <muleunit/test.h>

#include <string>
#include <utility>

#include "NatPunchIPv6.h"

using namespace muleunit;
using namespace NatPunch;

namespace
{
constexpr std::uint16_t kPort = 4672;
constexpr std::uint16_t kTcpPort = 4673;
constexpr std::uint32_t kClientId = 0x11223344;

CNetworkAddress Global()
{
	return CNetworkAddress::FromString("2a00:1450:4001::2");
}

//! An address in its own /64 per index, for the registry's bounds and replaces tests: one entry
//! per /64, so a second index is a second host, not a second port of one.
CNetworkAddress Endpoint(std::size_t index)
{
	return CNetworkAddress::FromString("2a00:1450:45" + std::to_string(index) + "::2");
}

CNetworkAddress OwnIPv6()
{
	return CNetworkAddress::FromString("2001:db8::1");
}

//! Another address in Global()'s /64: a temporary IPv6 differs from the stable one the peer
//! advertises, and is still the same host.
CNetworkAddress SamePrefix()
{
	return CNetworkAddress::FromString("2a00:1450:4001::99");
}

//! An address in another /64: another host.
CNetworkAddress OtherPrefix()
{
	return CNetworkAddress::FromString("2a00:1450:4002::2");
}

Hash HashOf(std::uint8_t value)
{
	Hash hash;
	hash.fill(value);
	return hash;
}

//! The requester's IPv4 as the buddy saw it, in the network order the entries compare.
IPv4 RequesterIPv4(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d)
{
	return IPv4{ a, b, c, d };
}

//! An IPv4 stream's remote address, the family NoteRendezvousHello() sees an IPv4 hello on.
CNetworkAddress IPv4Stream()
{
	return CNetworkAddress::FromString("192.0.2.1");
}

IPv6HandoffFacts Ready()
{
	IPv6HandoffFacts facts;
	facts.peerAllowed = true;
	facts.haveOwnIPv6 = true;
	facts.ipv6TransportShared = true;
	facts.cryptRequired = false;
	facts.hasCryptHash = true;
	return facts;
}

IPv6Handoff Handoff()
{
	IPv6Handoff handoff;
	handoff.clientId = kClientId;
	handoff.userHash = HashOf(0xA5);
	// The QUIC bit only: a build that serves QUIC alone. The uTP bit has its own tests below.
	handoff.connectOptions = 0x40;
	handoff.tcpPort = kTcpPort;
	handoff.ownIPv6 = OwnIPv6();
	return handoff;
}
} // namespace

DECLARE_SIMPLE(IPv6Handoff)

TEST(IPv6Handoff, HandsOffWhenEveryRuleHolds)
{
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, Ready()) == IPv6HandoffRefusal::None);
}

TEST(IPv6Handoff, NeedsAUdpPort)
{
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), 0, Ready()) == IPv6HandoffRefusal::NoPort);
}

TEST(IPv6Handoff, NeedsAGlobalUnscopedAddress)
{
	const char *const refused[] = {
		"fe80::1", "fd00::1", "2001:db8::1", "::ffff:192.0.2.1", "fe80::1%2"
	};
	for (const char *text : refused) {
		ASSERT_TRUE(IPv6HandoffRefusalOf(CNetworkAddress::FromString(text), kPort, Ready()) ==
			    IPv6HandoffRefusal::NoGlobalAddress);
	}
	// Global, but with an interface scope: only the scope refuses it.
	const CNetworkAddress scoped = CNetworkAddress::IPv6FromOctets(
		{ 0x2a, 0x00, 0x14, 0x50, 0x40, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 }, 2);
	ASSERT_TRUE(scoped.IsGloballyRoutableIPv6());
	ASSERT_TRUE(IPv6HandoffRefusalOf(scoped, kPort, Ready()) == IPv6HandoffRefusal::NoGlobalAddress);
	ASSERT_TRUE(IPv6HandoffRefusalOf(CNetworkAddress::Absent(), kPort, Ready()) ==
		    IPv6HandoffRefusal::NoGlobalAddress);
}

TEST(IPv6Handoff, RefusesAFilteredOrBannedPeer)
{
	IPv6HandoffFacts facts = Ready();
	facts.peerAllowed = false;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::PeerRefused);
}

TEST(IPv6Handoff, NeedsOwnIPv6)
{
	IPv6HandoffFacts facts = Ready();
	facts.haveOwnIPv6 = false;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::NoOwnIPv6);
}

TEST(IPv6Handoff, NeedsASharedTransportThatRunsOverIPv6)
{
	IPv6HandoffFacts facts = Ready();
	facts.ipv6TransportShared = false;
	ASSERT_TRUE(
		IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::NoSharedIPv6Transport);
}

// The reader: what BuildIPv6Handoff writes parses back field for field, and anything that is
// not exactly that shape does not parse.
TEST(IPv6Handoff, ParsesWhatItBuilds)
{
	Hash sender{};
	sender[15] = 0x21;
	IPv6Handoff handoff;
	handoff.clientId = 0x04030201;
	handoff.userHash = sender;
	handoff.connectOptions = 0x40; // QUIC, the bit the frame arms.
	handoff.tcpPort = 4672;
	handoff.ownIPv6 = Global();

	const auto bytes = BuildIPv6Handoff(handoff);
	const auto parsed = ParseIPv6Handoff(bytes.data(), bytes.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_EQUALS((std::uint32_t)0x04030201, parsed->clientId);
	ASSERT_TRUE(parsed->userHash == sender);
	ASSERT_EQUALS((std::uint8_t)0x40, parsed->connectOptions);
	ASSERT_EQUALS((std::uint16_t)4672, parsed->tcpPort);
	ASSERT_TRUE(parsed->ownIPv6.has_value());
	ASSERT_TRUE(*parsed->ownIPv6 == Global());

	// Without the address the payload is the 25-byte form and parses back without one.
	handoff.ownIPv6 = std::nullopt;
	const auto shortBytes = BuildIPv6Handoff(handoff);
	ASSERT_EQUALS((std::size_t)kIPv6HandoffSize, shortBytes.size());
	const auto shortParsed = ParseIPv6Handoff(shortBytes.data(), shortBytes.size());
	ASSERT_TRUE(shortParsed.has_value());
	ASSERT_FALSE(shortParsed->ownIPv6.has_value());
	ASSERT_TRUE(shortParsed->userHash == sender);
}

// Our options byte is eMuleQt's: our crypt bits and the transports we run over IPv6. An aMule
// requester reads the byte's crypt bits as ours, so they must be there.
TEST(IPv6Handoff, OurOptionsCarryOurCryptBitsAndOurIPv6Transports)
{
	const std::uint8_t options = IPv6HandoffOptions(0x0F, NatRendezvous::kNatTTransports);
	ASSERT_EQUALS(0x07, options & 0x07);
	ASSERT_EQUALS(0, options & 0x08); // the direct-callback bit is no transport
	ASSERT_EQUALS(NatRendezvous::NatTTransportsOverIPv6(NatRendezvous::kNatTTransports),
		options & NatRendezvous::kNatTTransports);
	ASSERT_EQUALS(0, IPv6HandoffOptions(0x00, NatRendezvous::kNatTQuic) & 0x07);
}

// The byte spelled out, so a change of the transports that run over IPv6 shows here: uTP is 0x80,
// QUIC is 0x40, our crypt bits are 0x07, and nothing else gets through.
TEST(IPv6Handoff, OurOptionsNameUtpAndQuicAsServed)
{
	const auto options = [](std::uint8_t crypt, std::uint8_t served) {
		return static_cast<int>(IPv6HandoffOptions(crypt, served));
	};
	ASSERT_EQUALS(0x47, options(0x07, NatRendezvous::kNatTQuic));
	ASSERT_EQUALS(0x87, options(0x07, NatRendezvous::kNatTUtp));
	ASSERT_EQUALS(0xC7, options(0x07, NatRendezvous::kNatTUtp | NatRendezvous::kNatTQuic));
	ASSERT_EQUALS(0x07, options(0x07, 0));
	ASSERT_EQUALS(0xC7, options(0x0F, 0xFF)); // the callback bit and a stray bit are dropped
}

// The list a requester reads is what the target served, whichever of the two it is: a target that
// serves uTP alone names uTP alone, and the frame carries it through the wire untouched.
TEST(IPv6Handoff, TheCapsFlagCarriesUtpAndQuicThroughTheWire)
{
	const std::pair<std::uint8_t, std::uint8_t> cases[] = {
		{ NatRendezvous::kNatTUtp, NatRendezvous::kNatTUtp },
		{ NatRendezvous::kNatTQuic, NatRendezvous::kNatTQuic },
		{ NatRendezvous::kNatTUtp | NatRendezvous::kNatTQuic,
			NatRendezvous::kNatTUtp | NatRendezvous::kNatTQuic },
	};
	for (const auto &[served, listed] : cases) {
		IPv6Handoff handoff = Handoff();
		handoff.connectOptions = IPv6HandoffOptions(0x07, served);
		const auto bytes = BuildIPv6Handoff(handoff);
		ASSERT_EQUALS(static_cast<int>(0x07 | listed), static_cast<int>(bytes[22]));
		const auto parsed = ParseIPv6Handoff(bytes.data(), bytes.size());
		ASSERT_TRUE(parsed.has_value());
		ASSERT_TRUE(IPv6HandoffTransports(*parsed) == std::optional<std::uint8_t>(listed));
	}
}

// With the caps flag, the byte's NAT-T bits are the transports the sender runs over IPv6, and its
// crypt bits are none of them.
TEST(IPv6Handoff, WithTheCapsFlagTheOptionsNameTheIPv6Transports)
{
	Hash sender{};
	sender[15] = 0x21;
	IPv6Handoff handoff;
	handoff.userHash = sender;
	handoff.connectOptions = std::uint8_t(0x07 | NatRendezvous::kNatTQuic);
	handoff.tcpPort = 4672;
	const auto bytes = BuildIPv6Handoff(handoff);
	const auto parsed = ParseIPv6Handoff(bytes.data(), bytes.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(parsed->caps);
	ASSERT_TRUE(IPv6HandoffTransports(*parsed) == std::optional<std::uint8_t>(NatRendezvous::kNatTQuic));

	// eMuleQt with its QUIC off sends its crypt bits and no transport: its list is empty.
	handoff.connectOptions = 0x07;
	const auto none = BuildIPv6Handoff(handoff);
	const auto parsedNone = ParseIPv6Handoff(none.data(), none.size());
	ASSERT_TRUE(parsedNone.has_value());
	ASSERT_TRUE(IPv6HandoffTransports(*parsedNone) == std::optional<std::uint8_t>(0));
}

TEST(IPv6Handoff, RefusesHandoffsThatAreNotExactlyItsShape)
{
	Hash sender{};
	sender[15] = 0x21;
	IPv6Handoff handoff;
	handoff.userHash = sender;
	handoff.connectOptions = 0x40;
	handoff.tcpPort = 4672;
	handoff.ownIPv6 = Global();
	const auto bytes = BuildIPv6Handoff(handoff);

	std::vector<std::uint8_t> truncated(bytes.begin(), bytes.end() - 1);
	ASSERT_FALSE(ParseIPv6Handoff(truncated.data(), truncated.size()).has_value());
	std::vector<std::uint8_t> trailing(bytes.begin(), bytes.end());
	trailing.push_back(0x00);
	ASSERT_FALSE(ParseIPv6Handoff(trailing.data(), trailing.size()).has_value());

	std::vector<std::uint8_t> wrongVersion = bytes;
	wrongVersion[0] = kIPv6HandoffVersion + 1;
	ASSERT_FALSE(ParseIPv6Handoff(wrongVersion.data(), wrongVersion.size()).has_value());

	std::vector<std::uint8_t> withoutCaps = bytes;
	withoutCaps[1] &= ~kIPv6HandoffFlagCaps;
	// eMuleQt up to 0.8.9 sends handoffs without the caps flag: it is not required on what we
	// read, and such a frame carries no transport list.
	const auto oldFrame = ParseIPv6Handoff(withoutCaps.data(), withoutCaps.size());
	ASSERT_TRUE(oldFrame.has_value());
	ASSERT_FALSE(oldFrame->caps);
	ASSERT_FALSE(IPv6HandoffTransports(*oldFrame).has_value());
	std::vector<std::uint8_t> withoutAnswer = bytes;
	withoutAnswer[1] &= ~kIPv6HandoffFlagAnswer;
	// eMuleQt sends its own handoffs with the answer flag off, and an aMule requester never sends
	// one for it to answer: the flag is optional on what we read.
	ASSERT_TRUE(ParseIPv6Handoff(withoutAnswer.data(), withoutAnswer.size()).has_value());

	// The flag and the address travel together: neither side of that pair alone parses.
	std::vector<std::uint8_t> flagWithoutAddress(bytes.begin(), bytes.begin() + kIPv6HandoffSize);
	ASSERT_FALSE(ParseIPv6Handoff(flagWithoutAddress.data(), flagWithoutAddress.size()).has_value());
	handoff.ownIPv6 = std::nullopt;
	std::vector<std::uint8_t> addressWithoutFlag = BuildIPv6Handoff(handoff);
	addressWithoutFlag.insert(addressWithoutFlag.end(), 16, 0x00);
	ASSERT_FALSE(ParseIPv6Handoff(addressWithoutFlag.data(), addressWithoutFlag.size()).has_value());

	std::vector<std::uint8_t> zeroHash = bytes;
	std::fill(zeroHash.begin() + 6, zeroHash.begin() + 22, 0x00);
	ASSERT_FALSE(ParseIPv6Handoff(zeroHash.data(), zeroHash.size()).has_value());
}

TEST(IPv6Handoff, NeedsACryptHashWhenObfuscationIsRequired)
{
	// Without a key every frame would only be dropped at send time, so the handoff is refused up
	// front rather than arming an endpoint it can never reach.
	IPv6HandoffFacts facts = Ready();
	facts.cryptRequired = true;
	facts.hasCryptHash = false;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::NoCryptHash);
}

TEST(IPv6Handoff, CryptRequiredWithAKeyGoesAhead)
{
	IPv6HandoffFacts facts = Ready();
	facts.cryptRequired = true;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::None);
}

TEST(IPv6Handoff, RefusesAtTheFirstFailingFact)
{
	// Every fact fails at once: the rule returns the first one, in the order it asks. The crypt
	// facts fail too, and are asked last, so they displace no earlier refusal.
	IPv6HandoffFacts facts;
	facts.cryptRequired = true;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), 0, facts) == IPv6HandoffRefusal::NoPort);
	ASSERT_TRUE(IPv6HandoffRefusalOf(CNetworkAddress::Absent(), kPort, facts) ==
		    IPv6HandoffRefusal::NoGlobalAddress);
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::PeerRefused);
	facts.peerAllowed = true;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::NoOwnIPv6);
	facts.haveOwnIPv6 = true;
	ASSERT_TRUE(
		IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::NoSharedIPv6Transport);
	facts.ipv6TransportShared = true;
	// Last of all: obfuscation required of a request that gave no key.
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::NoCryptHash);
	facts.hasCryptHash = true;
	ASSERT_TRUE(IPv6HandoffRefusalOf(Global(), kPort, facts) == IPv6HandoffRefusal::None);
}

TEST(IPv6Handoff, PayloadStartsWithVersionAndFlags)
{
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(Handoff());
	ASSERT_TRUE(payload.size() == kIPv6HandoffSizeWithIPv6);
	ASSERT_EQUALS(1, static_cast<int>(payload[0]));
	// caps | answer | HasIPv6: we never read 0x11, so every frame we send is an answer.
	ASSERT_EQUALS(0x07, static_cast<int>(payload[1]));
	IPv6Handoff noAddress = Handoff();
	noAddress.ownIPv6 = std::nullopt;
	const std::vector<std::uint8_t> shortPayload = BuildIPv6Handoff(noAddress);
	ASSERT_TRUE(shortPayload.size() == kIPv6HandoffSize);
	// caps | answer, and no HasIPv6 bit without the address.
	ASSERT_EQUALS(0x06, static_cast<int>(shortPayload[1]));
}

TEST(IPv6Handoff, ClientIdIsLittleEndian)
{
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(Handoff());
	ASSERT_EQUALS(0x44, static_cast<int>(payload[2]));
	ASSERT_EQUALS(0x33, static_cast<int>(payload[3]));
	ASSERT_EQUALS(0x22, static_cast<int>(payload[4]));
	ASSERT_EQUALS(0x11, static_cast<int>(payload[5]));
}

TEST(IPv6Handoff, UserHashNamesTheSender)
{
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(Handoff());
	for (std::size_t i = 6; i < 22; ++i) {
		ASSERT_EQUALS(0xA5, static_cast<int>(payload[i]));
	}
}

TEST(IPv6Handoff, ConnectOptionsByteIsTheGivenOne)
{
	// The caller passes the served transports through NatTTransportsOverIPv6(), as the frame
	// rides IPv6. This one serves QUIC alone.
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(Handoff());
	ASSERT_EQUALS(0x40, static_cast<int>(payload[22]));
}

TEST(IPv6Handoff, TcpPortIsLittleEndian)
{
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(Handoff());
	ASSERT_EQUALS(0x41, static_cast<int>(payload[23]));
	ASSERT_EQUALS(0x12, static_cast<int>(payload[24]));
}

TEST(IPv6Handoff, OwnIPv6EndsThePayload)
{
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(Handoff());
	// 2001:db8::1 in the wire form the frame carries, written out by the builder itself.
	static const std::uint8_t expected[] = {
		0x20, 0x01, 0x0d, 0xb8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01
	};
	for (std::size_t i = 0; i < 16; ++i) {
		ASSERT_EQUALS(static_cast<int>(expected[i]), static_cast<int>(payload[25 + i]));
	}
}

TEST(IPv6Handoff, AnOwnAddressThatIsNotIPv6NamesNoAddress)
{
	// The flag and the bytes go together, so a present address that will not write out as IPv6
	// sends neither: no HasIPv6 bit, and the 25-byte payload.
	const CNetworkAddress own = CNetworkAddress::FromString("1.2.3.4");
	ASSERT_TRUE(own.IsPresent());
	ASSERT_FALSE(own.IsIPv6());
	IPv6Handoff handoff = Handoff();
	handoff.ownIPv6 = own;
	const std::vector<std::uint8_t> payload = BuildIPv6Handoff(handoff);
	ASSERT_TRUE(payload.size() == kIPv6HandoffSize);
	// caps | answer, and no HasIPv6 bit.
	ASSERT_EQUALS(0x06, static_cast<int>(payload[1]));
}

TEST(IPv6Handoff, FirstHandoffIsDueAtStart)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1), HashOf(0x5A));
	const std::vector<IPv6HandoffDue> due = repeats.TakeDue(1000);
	ASSERT_TRUE(due.size() == 1);
	ASSERT_TRUE(due[0].address == Global());
	ASSERT_TRUE(due[0].port == kPort);
	ASSERT_TRUE(due[0].cryptHash == HashOf(0x5A));
	ASSERT_TRUE(repeats.NextDueAt() == 3000);
}

TEST(IPv6Handoff, RepeatsEveryTwoSeconds)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	ASSERT_TRUE(repeats.TakeDue(1000).size() == 1);
	ASSERT_TRUE(repeats.TakeDue(2999).empty());
	ASSERT_TRUE(repeats.TakeDue(3000).size() == 1);
	ASSERT_TRUE(repeats.NextDueAt() == 5000);
}

TEST(IPv6Handoff, LateTickOwesOnePerEndpoint)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// A tick 24 s late owes one handoff, not the twelve it missed, and the next one is a window
	// away. Past kExpectedEndpointTtlMs the repeat is stale and owes nothing at all.
	ASSERT_TRUE(repeats.TakeDue(25000).size() == 1);
	ASSERT_TRUE(repeats.NextDueAt() == 27000);
	ASSERT_TRUE(repeats.TakeDue(31000).empty());
}

TEST(IPv6Handoff, CancelStopsTheEndpoint)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	ASSERT_TRUE(repeats.Cancel(Global(), kPort));
	ASSERT_TRUE(repeats.TakeDue(3000).empty());
	ASSERT_TRUE(repeats.NextDueAt() == UINT64_MAX);
	ASSERT_FALSE(repeats.Cancel(Global(), kPort));
}

TEST(IPv6Handoff, HelloStopsTheVouchedEndpointOnly)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	repeats.Start(Endpoint(1), kPort, 1000, HashOf(0xB6), RequesterIPv4(192, 0, 2, 2));
	// The endpoints lie in different /64s, so both remain, and the hash decides which one a
	// hello on that host stops. An IPv6 stream carries no IPv4, so the host clause decides.
	// The wrong hash is asked while the vouched entry is still alive, so a cancel that ignores
	// the hash would stop it here and fail.
	ASSERT_FALSE(repeats.CancelPeer(HashOf(0xC7), IPv4{}, SamePrefix()));
	ASSERT_FALSE(repeats.CancelPeer(HashOf(0xC7), IPv4{}, OtherPrefix()));
	ASSERT_TRUE(repeats.CancelPeer(HashOf(0xA5), IPv4{}, SamePrefix()));
	const std::vector<IPv6HandoffDue> due = repeats.TakeDue(3000);
	ASSERT_TRUE(due.size() == 1);
	ASSERT_TRUE(due[0].address == Endpoint(1));
}

TEST(IPv6Handoff, HelloFromTheEndpointOwnAddressStopsIt)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// An IPv6 stream carries no IPv4 (GetIP() is 0), so the host decides: the endpoint's own
	// address stops it.
	ASSERT_TRUE(repeats.CancelPeer(HashOf(0xA5), IPv4{}, Global()));
	ASSERT_TRUE(repeats.Size() == 0);
	ASSERT_TRUE(repeats.NextDueAt() == UINT64_MAX);
}

TEST(IPv6Handoff, HelloFromAnotherHostStopsNothing)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// The hello's hash is the peer's own word: one claiming it from another /64 is another host,
	// and stops none of that requester's repeats.
	ASSERT_FALSE(repeats.CancelPeer(HashOf(0xA5), IPv4{}, OtherPrefix()));
	ASSERT_TRUE(repeats.TakeDue(3000).size() == 1);
}

TEST(IPv6Handoff, HelloFromTheRequestersOwnIPv4StopsIt)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// The hello arrives on the requester's own IPv4 stream: the same hash from that address is
	// the requester's link, so its repeats stop.
	ASSERT_TRUE(repeats.CancelPeer(HashOf(0xA5), RequesterIPv4(192, 0, 2, 1), IPv4Stream()));
	ASSERT_TRUE(repeats.Size() == 0);
	ASSERT_TRUE(repeats.NextDueAt() == UINT64_MAX);
}

TEST(IPv6Handoff, HelloFromAnotherIPv4StopsNothing)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// A different IPv4 address with the same hash is another peer: it cancels nothing.
	ASSERT_FALSE(repeats.CancelPeer(HashOf(0xA5), RequesterIPv4(198, 51, 100, 1), IPv4Stream()));
	ASSERT_TRUE(repeats.TakeDue(3000).size() == 1);
}

TEST(IPv6Handoff, PunchWindowEndsTheRepeat)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// The repeats ride the punch window: kExpectedEndpointTtlMs after the start it has ended.
	ASSERT_TRUE(repeats.TakeDue(30000).size() == 1);
	ASSERT_TRUE(repeats.NextDueAt() == 32000);
	ASSERT_TRUE(repeats.TakeDue(32000).empty());
	ASSERT_TRUE(repeats.Size() == 0);
	ASSERT_TRUE(repeats.NextDueAt() == UINT64_MAX);
}

TEST(IPv6Handoff, ABackwardsClockExpiresNothing)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 10000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// A tick from before the start has expired nothing, however far the window would reach: the
	// guard is now >= started, so the repeat survives and still fires at its own time.
	ASSERT_TRUE(repeats.TakeDue(1000).empty());
	ASSERT_TRUE(repeats.Size() == 1);
	ASSERT_TRUE(repeats.NextDueAt() == 10000);
	ASSERT_TRUE(repeats.TakeDue(12000).size() == 1);
}

TEST(IPv6Handoff, BoundedEntriesDropTheOldest)
{
	IPv6HandoffRepeats repeats;
	for (std::size_t i = 0; i < IPv6HandoffRepeats::kMaxIPv6Handoffs; ++i) {
		repeats.Start(Endpoint(i), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	}
	repeats.Start(Endpoint(IPv6HandoffRepeats::kMaxIPv6Handoffs),
		kPort,
		1000,
		HashOf(0xA5),
		RequesterIPv4(192, 0, 2, 1));
	ASSERT_TRUE(repeats.Size() == IPv6HandoffRepeats::kMaxIPv6Handoffs);
	// The oldest endpoint is gone; the last forward is the freshest.
	ASSERT_FALSE(repeats.Cancel(Endpoint(0), kPort));
	ASSERT_TRUE(repeats.Cancel(Endpoint(IPv6HandoffRepeats::kMaxIPv6Handoffs), kPort));
}

TEST(IPv6Handoff, ASecondForwardReplacesTheRepeat)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	repeats.Start(Global(), kPort, 1500, HashOf(0xB6), RequesterIPv4(192, 0, 2, 1), HashOf(0x5A));
	ASSERT_TRUE(repeats.Size() == 1);
	const std::vector<IPv6HandoffDue> due = repeats.TakeDue(1500);
	ASSERT_TRUE(due.size() == 1);
	ASSERT_TRUE(due[0].cryptHash == HashOf(0x5A));
	ASSERT_TRUE(repeats.NextDueAt() == 3500);
}

TEST(IPv6Handoff, OneRepeatPerPrefix64)
{
	IPv6HandoffRepeats repeats;
	repeats.Start(Global(), kPort, 1000, HashOf(0xA5), RequesterIPv4(192, 0, 2, 1));
	// A second port in the same /64 replaces the first: one target per /64.
	repeats.Start(SamePrefix(), 4673, 1500, HashOf(0xB6), RequesterIPv4(192, 0, 2, 1));
	ASSERT_TRUE(repeats.Size() == 1);
	const std::vector<IPv6HandoffDue> due = repeats.TakeDue(1500);
	ASSERT_TRUE(due.size() == 1);
	ASSERT_TRUE(due[0].address == SamePrefix());
	// A second /64 is another host: both remain.
	repeats.Start(OtherPrefix(), kPort, 2000, HashOf(0xC7), RequesterIPv4(192, 0, 2, 2));
	ASSERT_TRUE(repeats.Size() == 2);
}

// The IPv6 punch bursts keep the path that started them, so a server login clears the server-path
// ones and leaves a Kad rendezvous' running; the Kad path keeps one burst per /64, as the handoff
// repeats do, and the server path one per endpoint, as a 0x61 asks for.
TEST(IPv6Handoff, AServerLoginClearsOnlyServerPathBursts)
{
	IPv6PunchBursts bursts;
	bursts.Start(Global(), kPort, 1000, HashOf(0x5A), RendezvousPath::ServerPunch);
	bursts.Start(OtherPrefix(), kPort, 1000, HashOf(0x5A), RendezvousPath::KadBuddy);
	bursts.ClearServerPaths();
	// The login drops the server-path burst; the Kad-path one keeps punching.
	ASSERT_TRUE(bursts.Size() == 1);
	const std::vector<IPv6PunchDue> due = bursts.TakeDue(1100);
	ASSERT_TRUE(due.size() == 1);
	ASSERT_TRUE(due[0].address == OtherPrefix());
	ASSERT_TRUE(due[0].port == kPort);
}

TEST(IPv6Handoff, KadPathBurstsKeepOnePerPrefix64)
{
	IPv6PunchBursts bursts;
	bursts.Start(Global(), kPort, 1000, HashOf(0x5A), RendezvousPath::KadBuddy);
	// A second port in the same /64 replaces the first: one Kad entry per /64.
	bursts.Start(SamePrefix(), 4673, 1000, HashOf(0x5A), RendezvousPath::KadBuddy);
	ASSERT_TRUE(bursts.Size() == 1);
	// A second /64 is another host: both remain.
	bursts.Start(OtherPrefix(), kPort, 1000, HashOf(0x5A), RendezvousPath::KadBuddy);
	ASSERT_TRUE(bursts.Size() == 2);
}

TEST(IPv6Handoff, ServerPathBurstsKeepPerEndpointBehavior)
{
	IPv6PunchBursts bursts;
	bursts.Start(Global(), kPort, 1000, HashOf(0x5A), RendezvousPath::ServerPunch);
	// The 0x61 path keeps one burst per endpoint: a second server-path burst in the same /64
	// does not replace the first.
	bursts.Start(SamePrefix(), 4673, 1000, HashOf(0x5A), RendezvousPath::ServerPunch);
	ASSERT_TRUE(bursts.Size() == 2);
}
