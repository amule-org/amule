//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//

#include <muleunit/test.h>

#include "NatRendezvousProtocol.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(NatRendezvousProtocol)

namespace
{
using Bytes = std::vector<std::uint8_t>;
using Hash = NatRendezvous::UserHash;

PeerAddressing::UdpEndpoint Endpoint(const char *address, std::uint16_t port = 4672)
{
	return { CNetworkAddress::FromString(address), port };
}

Hash HashValue(std::uint8_t first)
{
	Hash hash{};
	hash[0] = first;
	return hash;
}

void AppendHash(Bytes &bytes, std::uint8_t first)
{
	const auto hash = HashValue(first);
	bytes.insert(bytes.end(), hash.begin(), hash.end());
}

// This is the OP_REASKCALLBACKUDP payload built by eMuleAI's BaseClient.cpp. The outer
// OP_REASKCALLBACKUDP opcode is not part of the payload passed to the handler.
Bytes Rendezvous(bool withEndpointHint, bool withFileContext)
{
	Bytes bytes;
	bytes.reserve(withEndpointHint ? NatRendezvous::kRendezvousEnvelopeWithHintSize
				       : NatRendezvous::kRendezvousEnvelopeSize);
	AppendHash(bytes, 0x10); // ServingBuddyID selects the target on the relay.
	bytes.insert(bytes.end(), NatRendezvous::kHashSize, 0); // Extended-payload marker.
	bytes.push_back(NatRendezvous::OP_RENDEZVOUS);
	AppendHash(bytes, 0x01); // Requester's own user hash.
	bytes.push_back(0x82);   // Connect options, including the endpoint-hint capability.
	if (withFileContext) {
		AppendHash(bytes, 0x02);
	} else {
		bytes.insert(bytes.end(), NatRendezvous::kHashSize, 0);
	}
	if (withEndpointHint) {
		// 8.8.8.8, UDP port 4672, transport hint 2; the port is native little-endian.
		bytes.insert(bytes.end(), { 8, 8, 8, 8, 0x40, 0x12, 2 });
	}
	return bytes;
}

bool Relay(const Bytes &bytes,
	const PeerAddressing::UdpEndpoint &observed,
	NatRendezvous::CRequesterLimiter &limiter,
	std::uint64_t now = 1000)
{
	return NatRendezvous::DecideRelay(bytes.data(), bytes.size(), observed, limiter, now).has_value();
}
} // namespace

TEST(NatRendezvousProtocol, ParsesEMuleAIRendezvousWithZeroFilePlaceholder)
{
	const auto bytes = Rendezvous(false, false);
	const auto parsed = NatRendezvous::ParseRendezvousEnvelope(bytes.data(), bytes.size());

	ASSERT_TRUE(parsed.has_value());
	ASSERT_EQUALS(std::uint8_t(0x10), parsed->servingBuddyId[0]);
	ASSERT_EQUALS(std::uint8_t(1), parsed->request.requesterHash[0]);
	ASSERT_EQUALS(std::uint8_t(0x82), parsed->request.connectOptions);
	ASSERT_FALSE(parsed->request.fileHash.has_value());
	ASSERT_FALSE(parsed->request.requesterHint.has_value());
}

TEST(NatRendezvousProtocol, ParsesFileContextAndUnverifiedEndpointHint)
{
	const auto bytes = Rendezvous(true, true);
	const auto parsed = NatRendezvous::ParseRendezvousEnvelope(bytes.data(), bytes.size());

	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(parsed->request.fileHash.has_value());
	ASSERT_EQUALS(std::uint8_t(2), parsed->request.fileHash->at(0));
	ASSERT_TRUE(parsed->request.requesterHint.has_value());
	ASSERT_TRUE(parsed->request.requesterHint->address == CNetworkAddress::FromString("8.8.8.8"));
	ASSERT_EQUALS(std::uint16_t(4672), parsed->request.requesterHint->port);
	ASSERT_EQUALS(NatRendezvous::kTransportHintQuic, parsed->request.transportHint);
}

TEST(NatRendezvousProtocol, RejectsTruncationTrailingBytesWrongOpcodeAndInvalidMarkers)
{
	const auto valid = Rendezvous(false, false);
	for (std::size_t size = 0; size < valid.size(); ++size) {
		ASSERT_FALSE(NatRendezvous::ParseRendezvousEnvelope(valid.data(), size).has_value());
	}

	auto trailing = valid;
	trailing.push_back(0);
	trailing.push_back(1);
	ASSERT_TRUE(NatRendezvous::ParseRendezvousEnvelope(trailing.data(), trailing.size()).has_value());

	auto wrongOpcode = valid;
	wrongOpcode[NatRendezvous::kRendezvousPrefixSize] = 0xA1;
	ASSERT_FALSE(
		NatRendezvous::ParseRendezvousEnvelope(wrongOpcode.data(), wrongOpcode.size()).has_value());

	auto nullBuddy = valid;
	std::fill(nullBuddy.begin(), nullBuddy.begin() + NatRendezvous::kHashSize, 0);
	ASSERT_FALSE(NatRendezvous::ParseRendezvousEnvelope(nullBuddy.data(), nullBuddy.size()).has_value());

	auto nonzeroMarker = valid;
	nonzeroMarker[NatRendezvous::kHashSize] = 1;
	const bool nonzeroMarkerAccepted =
		NatRendezvous::ParseRendezvousEnvelope(nonzeroMarker.data(), nonzeroMarker.size())
			.has_value();
	ASSERT_FALSE(nonzeroMarkerAccepted);

	auto nullRequester = valid;
	std::fill(nullRequester.begin() + NatRendezvous::kRendezvousPrefixSize + 1,
		nullRequester.begin() + NatRendezvous::kRendezvousPrefixSize + 1 + NatRendezvous::kHashSize,
		0);
	const bool nullRequesterAccepted =
		NatRendezvous::ParseRendezvousEnvelope(nullRequester.data(), nullRequester.size())
			.has_value();
	ASSERT_FALSE(nullRequesterAccepted);
}

TEST(NatRendezvousProtocol, DropsInvalidOptionalEndpointHintButKeepsRequest)
{
	for (const auto invalid : { std::array<std::uint8_t, 7>{ 0, 0, 0, 0, 0x40, 0x12, 2 },
		     std::array<std::uint8_t, 7>{ 192, 0, 2, 7, 0, 0, 2 } }) {
		auto bytes = Rendezvous(false, false);
		bytes.insert(bytes.end(), invalid.begin(), invalid.end());
		const auto parsed = NatRendezvous::ParseRendezvousEnvelope(bytes.data(), bytes.size());
		ASSERT_TRUE(parsed.has_value());
		ASSERT_FALSE(parsed->request.requesterHint.has_value());
		// eMuleAI reads the transport byte whatever the address before it.
		ASSERT_EQUALS(NatRendezvous::kTransportHintQuic, parsed->request.transportHint);
	}
}

TEST(NatRendezvousProtocol, RelayCarriesBuddyRequesterOptionsAndObservedEndpoint)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto observed = Endpoint("192.0.2.8", 4673);
	const auto bytes = Rendezvous(true, true);
	const auto action = NatRendezvous::DecideRelay(bytes.data(), bytes.size(), observed, limiter, 1000);

	ASSERT_TRUE(action.has_value());
	ASSERT_EQUALS(std::uint8_t(0x10), action->servingBuddyId[0]);
	ASSERT_EQUALS(std::uint8_t(1), action->requesterHash[0]);
	ASSERT_EQUALS(std::uint8_t(0x82), action->connectOptions);
	ASSERT_TRUE(action->fileHash.has_value());
	ASSERT_TRUE(action->requesterHint.has_value());
	ASSERT_TRUE(action->observed.address == observed.address);
	ASSERT_EQUALS(observed.port, action->observed.port);
}

TEST(NatRendezvousProtocol, RejectsUnusableObservedEndpoint)
{
	NatRendezvous::CRequesterLimiter limiter;
	ASSERT_FALSE(Relay(Rendezvous(false, false), Endpoint("0.0.0.0"), limiter));
	ASSERT_FALSE(Relay(Rendezvous(false, false), Endpoint("::", 4672), limiter));
	ASSERT_FALSE(Relay(Rendezvous(false, false), Endpoint("192.0.2.7", 0), limiter));
}

TEST(NatRendezvousProtocol, ObservedMappedIPv4SharesExistingIPv4Policy)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto plain = Endpoint("192.0.2.7");
	const auto mapped = Endpoint("::ffff:192.0.2.7");

	ASSERT_TRUE(Relay(Rendezvous(false, false), plain, limiter));
	ASSERT_FALSE(Relay(Rendezvous(false, false), mapped, limiter, 1001));
}

TEST(NatRendezvousProtocol, AppliesRateLimitBeforeProducingRelayAction)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto observed = Endpoint("192.0.2.7");

	ASSERT_TRUE(Relay(Rendezvous(false, false), observed, limiter));
	ASSERT_FALSE(Relay(Rendezvous(false, false), observed, limiter, 1001));
	ASSERT_TRUE(
		Relay(Rendezvous(false, false), observed, limiter, 1000 + NatRendezvous::kRequestThrottleMs));
}

// The observed source is a routing input, not proof of origin. Return-routability belongs to a
// future established-session or cookie handler; this pure decision API intentionally has no such
// authority and does not send packets.
TEST(NatRendezvousProtocol, RelayDecisionDoesNotClaimAuthentication)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto bytes = Rendezvous(false, false);
	const auto action =
		NatRendezvous::DecideRelay(bytes.data(), bytes.size(), Endpoint("192.0.2.7"), limiter, 1000);
	ASSERT_TRUE(action.has_value());
}

TEST(NatRendezvousProtocol, ForwardedRendezvousIsRebuiltFromTheParsedRequest)
{
	for (const bool hint : { false, true }) {
		for (const bool file : { false, true }) {
			Bytes in = Rendezvous(hint, file);
			const auto envelope = NatRendezvous::ParseRendezvousEnvelope(in.data(), in.size());
			ASSERT_TRUE(envelope.has_value());
			const auto body = NatRendezvous::BuildForwardedRendezvous(envelope->request, {});
			// Same bytes as received after the serving-buddy ID, for a well-formed request.
			ASSERT_EQUALS(in.size() - NatRendezvous::kHashSize, body.size());
			const auto received = in.begin() + NatRendezvous::kHashSize;
			ASSERT_TRUE(std::equal(body.begin(), body.end(), received));
		}
	}
}

namespace
{
// What our buddy writes after the requester's ip/port in OP_REASKCALLBACKTCP: the envelope less the
// serving-buddy ID, so the extended-payload marker comes first.
Bytes ForwardedBody(bool withEndpointHint, std::uint8_t connectOptions = 0xC2)
{
	Bytes body = Rendezvous(withEndpointHint, true);
	body.erase(body.begin(), body.begin() + NatRendezvous::kHashSize);
	body[NatRendezvous::kHashSize + 1 + NatRendezvous::kHashSize] = connectOptions;
	return body;
}

NatRendezvous::ServedRendezvousDecision Served(const Bytes &body,
	std::uint8_t localTransports = NatRendezvous::kNatTTransports,
	const PeerAddressing::UdpEndpoint &observed = Endpoint("192.0.2.8", 4673))
{
	return NatRendezvous::DecideServedRendezvous(observed, body.data(), body.size(), localTransports);
}
} // namespace

TEST(NatRendezvousProtocol, ForwardedControlIsMarkedByAZeroFileHash)
{
	const Bytes body = ForwardedBody(false);
	ASSERT_TRUE(NatRendezvous::IsForwardedControl(body.data(), body.size()));

	Bytes reask(NatRendezvous::kHashSize, 0);
	reask[0] = 0x2A; // A file hash: a plain reask.
	ASSERT_FALSE(NatRendezvous::IsForwardedControl(reask.data(), reask.size()));

	const Bytes shortBody(NatRendezvous::kHashSize - 1, 0);
	ASSERT_FALSE(NatRendezvous::IsForwardedControl(shortBody.data(), shortBody.size()));
}

TEST(NatRendezvousProtocol, ServedRendezvousPunchesTheObservedEndpointNotTheHint)
{
	const auto observed = Endpoint("192.0.2.8", 4673);
	const auto decision = Served(ForwardedBody(true), NatRendezvous::kNatTTransports, observed);

	ASSERT_TRUE(decision.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_TRUE(decision.target.address == observed.address);
	ASSERT_EQUALS(observed.port, decision.target.port);
	ASSERT_TRUE(decision.request.requesterHint.has_value());
	ASSERT_FALSE(decision.target.address == decision.request.requesterHint->address);
	ASSERT_EQUALS(std::uint8_t(1), decision.request.requesterHash[0]);
}

TEST(NatRendezvousProtocol, ServedRendezvousParsesWithAndWithoutTheTail)
{
	Bytes sixByteTail = ForwardedBody(true);
	sixByteTail.pop_back();
	for (const Bytes &body : { ForwardedBody(false), ForwardedBody(true), sixByteTail }) {
		ASSERT_TRUE(Served(body).outcome == NatRendezvous::EServedRendezvous::Punch);
	}
	ASSERT_EQUALS(NatRendezvous::kTransportHintQuic, Served(ForwardedBody(true)).request.transportHint);
	ASSERT_EQUALS(std::uint8_t(0), Served(sixByteTail).request.transportHint);
}

// ModderMule/emule-qt#265 appends typed elements after the full 7-byte tail. A 0x01 shorter than
// 18 bytes is not an IPv6 endpoint, and the rest of the request parses as if the block were absent.
TEST(NatRendezvousProtocol, ServedRendezvousParsesABodyWithTheExtensionBlock)
{
	Bytes body = ForwardedBody(true);
	body.insert(body.end(), { 0x01, 0x04, 0xDE, 0xAD, 0xBE, 0xEF, 0x02, 0x00 });
	const auto decision = Served(body);

	ASSERT_TRUE(decision.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_TRUE(decision.request.requesterHint->address == CNetworkAddress::FromString("8.8.8.8"));
	ASSERT_FALSE(decision.request.requesterUdp6.has_value());
}

TEST(NatRendezvousProtocol, ServedRendezvousDropsAnythingButAWellFormed0xA0)
{
	Bytes otherOpcode = ForwardedBody(false);
	otherOpcode[NatRendezvous::kHashSize] = 0xA1;
	Bytes nullRequester = ForwardedBody(false);
	std::fill_n(nullRequester.begin() + NatRendezvous::kHashSize + 1, NatRendezvous::kHashSize, 0);
	Bytes truncated = ForwardedBody(false);
	truncated.pop_back();
	const Bytes markerOnly(NatRendezvous::kHashSize, 0);
	for (const Bytes &body : { otherOpcode, nullRequester, truncated, markerOnly }) {
		ASSERT_TRUE(Served(body).outcome == NatRendezvous::EServedRendezvous::Malformed);
	}
	for (const auto &observed : { Endpoint("0.0.0.0"), Endpoint("192.0.2.8", 0) }) {
		const auto decision = Served(ForwardedBody(false), NatRendezvous::kNatTTransports, observed);
		ASSERT_TRUE(decision.outcome == NatRendezvous::EServedRendezvous::Malformed);
	}
}

// We never dial here: we arm what we share with the requester and let it choose.
TEST(NatRendezvousProtocol, ServedRendezvousNeedsATransportBothSidesHave)
{
	const auto quicOnlyRequester = ForwardedBody(false, 0x40 | 0x02);
	ASSERT_TRUE(Served(quicOnlyRequester, 0x80).outcome ==
		    NatRendezvous::EServedRendezvous::NoSharedTransport);
	const auto shared = Served(quicOnlyRequester, 0x80 | 0x40);
	ASSERT_TRUE(shared.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_EQUALS(std::uint8_t(0x40), shared.sharedTransports);

	const auto noBits = ForwardedBody(false, 0x02);
	ASSERT_TRUE(Served(noBits).outcome == NatRendezvous::EServedRendezvous::NoSharedTransport);
	ASSERT_TRUE(Served(ForwardedBody(false), 0).outcome ==
		    NatRendezvous::EServedRendezvous::NoSharedTransport);
}

// eMuleQt sets no NAT-T bit in the connect options, only its crypt bits and 0x20 (it takes an
// endpoint hint), and names QUIC in the tail.
TEST(NatRendezvousProtocol, ServedRendezvousTakesTheTransportFromTheTail)
{
	const auto emuleQt = ForwardedBody(true, 0x20 | 0x01);
	const auto quic = Served(emuleQt, 0x80 | 0x40);
	ASSERT_TRUE(quic.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_EQUALS(std::uint8_t(0x40), quic.sharedTransports);
	ASSERT_TRUE(Served(emuleQt, 0x80).outcome == NatRendezvous::EServedRendezvous::NoSharedTransport);

	Bytes utp = emuleQt;
	utp.back() = NatRendezvous::kTransportHintUtp;
	ASSERT_EQUALS(std::uint8_t(0x80), Served(utp, 0x80 | 0x40).sharedTransports);
}

TEST(NatRendezvousProtocol, RequesterTransportsAreTheBitsAndTheTail)
{
	NatRendezvous::RendezvousRequest request{};
	request.connectOptions = 0x80 | 0x02;
	ASSERT_EQUALS(std::uint8_t(0x80), NatRendezvous::RequesterTransports(request));
	request.transportHint = NatRendezvous::kTransportHintQuic;
	ASSERT_EQUALS(std::uint8_t(0xC0), NatRendezvous::RequesterTransports(request));

	// eMuleAI takes only 1 and 2.
	request.connectOptions = 0x02;
	for (const std::uint8_t unknown : std::array<std::uint8_t, 3>{ 0, 3, 0xFF }) {
		request.transportHint = unknown;
		ASSERT_EQUALS(std::uint8_t(0), NatRendezvous::RequesterTransports(request));
	}
}

TEST(NatRendezvousProtocol, ServedRendezvousRepeatJoinsTheAttemptInFlight)
{
	NatRendezvous::CServedRendezvousGate gate;
	const auto requester = Endpoint("192.0.2.8", 4673);
	using EAdmission = NatRendezvous::EServedAdmission;

	ASSERT_TRUE(gate.Admit(requester, 1000) == EAdmission::Start);
	// eMuleQt resends up to three times, 5 s apart.
	for (const std::uint64_t resend : { 6000, 11000, 16000 }) {
		ASSERT_TRUE(gate.Admit(requester, resend) == EAdmission::Join);
	}
	ASSERT_TRUE(gate.Admit(requester, 1000 + NatRendezvous::kServedRendezvousInFlightMs) ==
		    EAdmission::Start);
}

TEST(NatRendezvousProtocol, ServedRendezvousLimitsEachRequesterAddress)
{
	NatRendezvous::CServedRendezvousGate gate;
	using EAdmission = NatRendezvous::EServedAdmission;

	ASSERT_TRUE(gate.Admit(Endpoint("192.0.2.8", 4673), 1000) == EAdmission::Start);
	ASSERT_TRUE(gate.Admit(Endpoint("192.0.2.8", 4674), 1001) == EAdmission::RequesterLimited);
	ASSERT_TRUE(gate.Admit(Endpoint("192.0.2.8", 4674),
			    1000 + NatRendezvous::kServedRendezvousPerRequesterMs) == EAdmission::Start);
}

// A buddy relays a 0xA0 from any UDP source, and the source can be forged: a sender that forges a
// new one each time is stopped only by a limit for all requesters.
TEST(NatRendezvousProtocol, ServedRendezvousHasAGlobalLimitThatJoinsDoNotSpend)
{
	NatRendezvous::CServedRendezvousGate gate;
	using EAdmission = NatRendezvous::EServedAdmission;
	const auto requester = [](std::size_t i) {
		const std::string address = "198.51.100." + std::to_string(i + 1);
		return Endpoint(address.c_str());
	};

	for (std::size_t i = 0; i < NatRendezvous::kMaxServedRendezvousPerWindow; ++i) {
		ASSERT_TRUE(gate.Admit(requester(i), 1000) == EAdmission::Start);
		ASSERT_TRUE(gate.Admit(requester(i), 1001) == EAdmission::Join);
	}
	const auto next = requester(NatRendezvous::kMaxServedRendezvousPerWindow);
	ASSERT_TRUE(gate.Admit(next, 1002) == EAdmission::OverGlobalLimit);
	ASSERT_TRUE(gate.Admit(next, 1000 + NatRendezvous::kServedRendezvousWindowMs) == EAdmission::Start);
}

namespace
{
const char *const kRequesterIPv6 = "2606:4700::1111";

// An endpoint element: kRequesterIPv6, UDP port 4673 (little-endian), padded or cut to @a len.
Bytes Udp6Element(std::uint8_t len = NatRendezvous::kExtUdp6Size,
	std::uint8_t firstOctet = 0x26,
	std::uint8_t type = NatRendezvous::kExtRequesterUdp6)
{
	Bytes element{ type, len, firstOctet, 0x06, 0x47, 0x00 };
	element.insert(element.end(), 10, 0);
	element.insert(element.end(), { 0x11, 0x11, 0x41, 0x12 });
	element.resize(2 + std::size_t(len), 0xEE);
	return element;
}

std::vector<std::uint8_t> Forward(const Bytes &in)
{
	const auto envelope = NatRendezvous::ParseRendezvousEnvelope(in.data(), in.size());
	return envelope ? NatRendezvous::BuildForwardedRendezvous(envelope->request,
				  NatRendezvous::UnknownExtensionElements(in.data(), in.size()))
			: Bytes{};
}

// What the buddy should forward: the envelope less the serving-buddy ID, then @a block.
Bytes Expected(const Bytes &envelope, const Bytes &block)
{
	Bytes body(envelope.begin() + NatRendezvous::kHashSize, envelope.end());
	body.insert(body.end(), block.begin(), block.end());
	return body;
}
} // namespace

TEST(NatRendezvousProtocol, ForwardedRendezvousDropsTrailingBytesTheParserDidNotAccept)
{
	Bytes in = Rendezvous(false, true);
	in.push_back(0x55);
	ASSERT_TRUE(Forward(in) == Expected(Rendezvous(false, true), {}));
}

TEST(NatRendezvousProtocol, ForwardedRendezvousCarriesTheRequesterIPv6Endpoint)
{
	Bytes in = Rendezvous(true, true);
	const Bytes element = Udp6Element();
	in.insert(in.end(), element.begin(), element.end());
	const auto envelope = NatRendezvous::ParseRendezvousEnvelope(in.data(), in.size());
	ASSERT_TRUE(envelope.has_value());
	ASSERT_TRUE(envelope->request.requesterUdp6.has_value());
	ASSERT_TRUE(envelope->request.requesterUdp6->address == CNetworkAddress::FromString(kRequesterIPv6));
	ASSERT_EQUALS(std::uint16_t(4673), envelope->request.requesterUdp6->port);

	const auto body = NatRendezvous::BuildForwardedRendezvous(envelope->request, {});
	ASSERT_TRUE(body == Expected(in, {}));
	const auto decision = Served(body);
	ASSERT_TRUE(decision.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_TRUE(decision.request.requesterUdp6->address == CNetworkAddress::FromString(kRequesterIPv6));
}

// A longer 0x01 is read for its first 18 bytes and sent as 18; the other types follow as received.
TEST(NatRendezvousProtocol, ForwardedRendezvousPassesUnknownElementsOn)
{
	Bytes in = Rendezvous(true, true);
	in.insert(in.end(), { 0x02, 0x03, 0xAA, 0xBB, 0xCC });
	const Bytes longer = Udp6Element(20);
	in.insert(in.end(), longer.begin(), longer.end());
	in.insert(in.end(), { 0x7F, 0x00 });
	Bytes block = Udp6Element();
	block.insert(block.end(), { 0x02, 0x03, 0xAA, 0xBB, 0xCC, 0x7F, 0x00 });
	const Bytes body = Forward(in);
	ASSERT_TRUE(body == Expected(Rendezvous(true, true), block));

	// The served node reads the fields it knows past them.
	const auto decision = Served(body);
	ASSERT_TRUE(decision.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_TRUE(decision.request.requesterUdp6->address == CNetworkAddress::FromString(kRequesterIPv6));
}

// Without the tail a parser would read the elements as the requester's endpoint.
TEST(NatRendezvousProtocol, ForwardedRendezvousWritesAZeroTailBeforeUnknownElements)
{
	Bytes in = Rendezvous(false, true);
	in.insert(in.end(), NatRendezvous::kRendezvousTailSize, 0);
	in.insert(in.end(), { 0x02, 0x01, 0xAA });
	ASSERT_TRUE(Forward(in) == Expected(in, {}));
}

// Over the limit the unknown elements are dropped, but the rendezvous and its 0x01 still go out.
TEST(NatRendezvousProtocol, ForwardedRendezvousLimitsTheUnknownElements)
{
	const Bytes udp6 = Udp6Element();
	const std::size_t fits = NatRendezvous::kMaxForwardedExtensionSize - udp6.size() - 2;
	for (const bool over : { false, true }) {
		const std::size_t len = fits + (over ? 1 : 0);
		Bytes unknown{ 0x02, std::uint8_t(len) };
		unknown.resize(2 + len, 0xAA);
		Bytes in = Rendezvous(true, true);
		in.insert(in.end(), udp6.begin(), udp6.end());
		in.insert(in.end(), unknown.begin(), unknown.end());
		Bytes block = udp6;
		if (!over) {
			block.insert(block.end(), unknown.begin(), unknown.end());
		}
		ASSERT_TRUE(Forward(in) == Expected(Rendezvous(true, true), block));
	}
}

// As eMuleQt's target reads it: the first 0x01 with a routable address and a port wins.
TEST(NatRendezvousProtocol, ForwardedRendezvousTakesTheFirstUsableIPv6Element)
{
	Bytes portZero = Udp6Element();
	portZero[portZero.size() - 2] = 0;
	portZero[portZero.size() - 1] = 0;
	for (const Bytes &unusable :
		{ Udp6Element(18, 0xFD), Udp6Element(18, 0xFE), Udp6Element(4), portZero }) {
		Bytes in = Rendezvous(true, true);
		in.insert(in.end(), unusable.begin(), unusable.end());
		ASSERT_TRUE(Forward(in) == Expected(Rendezvous(true, true), {}));

		const Bytes good = Udp6Element();
		in.insert(in.end(), good.begin(), good.end());
		ASSERT_TRUE(Forward(in) == Expected(Rendezvous(true, true), good));
	}

	Bytes twice = Rendezvous(true, true);
	const Bytes first = Udp6Element();
	Bytes second = Udp6Element();
	second[3] = 0x07;
	twice.insert(twice.end(), first.begin(), first.end());
	twice.insert(twice.end(), second.begin(), second.end());
	ASSERT_TRUE(Forward(twice) == Expected(Rendezvous(true, true), first));
}

// An element that runs past the end, or a lone byte left at the end, voids the whole block.
TEST(NatRendezvousProtocol, ForwardedRendezvousDropsABlockThatRunsPastItsEnd)
{
	Bytes good = Udp6Element();
	good.insert(good.end(), { 0x03, 0x01, 0xAA });
	for (const Bytes &bad : { Bytes{ 0x02, 0x05, 0x01, 0x02 }, Bytes{ 0x02 } }) {
		Bytes in = Rendezvous(true, true);
		in.insert(in.end(), good.begin(), good.end());
		in.insert(in.end(), bad.begin(), bad.end());
		const auto envelope = NatRendezvous::ParseRendezvousEnvelope(in.data(), in.size());
		ASSERT_TRUE(envelope.has_value());
		ASSERT_FALSE(envelope->request.requesterUdp6.has_value());
		ASSERT_TRUE(Forward(in) == Expected(Rendezvous(true, true), {}));
	}
}

// A requester that knows no public IPv4 sends a zero tail before the block; it is kept as zeros.
TEST(NatRendezvousProtocol, ForwardedRendezvousWritesAZeroTailBeforeTheIPv6Element)
{
	Bytes in = Rendezvous(false, true);
	in.insert(in.end(), NatRendezvous::kRendezvousTailSize, 0);
	const Bytes element = Udp6Element();
	in.insert(in.end(), element.begin(), element.end());
	const auto envelope = NatRendezvous::ParseRendezvousEnvelope(in.data(), in.size());
	ASSERT_TRUE(envelope.has_value());
	ASSERT_FALSE(envelope->request.requesterHint.has_value());
	ASSERT_EQUALS(std::uint8_t(0), envelope->request.transportHint);
	ASSERT_TRUE(NatRendezvous::BuildForwardedRendezvous(envelope->request, {}) == Expected(in, {}));
}

// Our buddy forwards the transport byte of a tail whose address it drops, with a zero address.
TEST(NatRendezvousProtocol, ForwardedRendezvousKeepsTheTransportOfAnUnusableHint)
{
	Bytes in = Rendezvous(false, true);
	in[NatRendezvous::kRendezvousPrefixSize + 1 + NatRendezvous::kHashSize] = 0x20 | 0x01;
	in.insert(in.end(), { 192, 168, 1, 7, 0x40, 0x12, NatRendezvous::kTransportHintQuic });
	const auto envelope = NatRendezvous::ParseRendezvousEnvelope(in.data(), in.size());
	ASSERT_TRUE(envelope.has_value());
	ASSERT_FALSE(envelope->request.requesterHint.has_value());

	const auto body = NatRendezvous::BuildForwardedRendezvous(envelope->request, {});
	const Bytes tail(body.end() - 7, body.end());
	ASSERT_TRUE(tail == Bytes({ 0, 0, 0, 0, 0, 0, NatRendezvous::kTransportHintQuic }));
	const auto decision = Served(body);
	ASSERT_TRUE(decision.outcome == NatRendezvous::EServedRendezvous::Punch);
	ASSERT_EQUALS(std::uint8_t(0x40), decision.sharedTransports);
	ASSERT_FALSE(decision.request.requesterHint.has_value());
}

namespace
{
NatRendezvous::ServingBuddyId BuddyId(std::uint8_t first)
{
	NatRendezvous::ServingBuddyId id{};
	id.fill(0x33);
	id[0] = first;
	return id;
}

Hash Filled(std::uint8_t value)
{
	Hash hash{};
	hash.fill(value);
	return hash;
}
} // namespace

TEST(NatRendezvousProtocol, RequesterEnvelopeHasTheSketchedLayout)
{
	const Bytes envelope = NatRendezvous::BuildRendezvousEnvelope(
		BuddyId(0x44), Filled(0x11), 0xC2, Filled(0x22), 0x0100A8C0, 0x1235, 2);

	ASSERT_EQUALS(NatRendezvous::kRendezvousEnvelopeWithHintSize + 2, envelope.size());
	ASSERT_EQUALS(std::uint8_t(0x44), envelope[0]);
	ASSERT_EQUALS(std::uint8_t(0x33), envelope[15]);
	for (std::size_t i = 16; i < 32; ++i) {
		ASSERT_EQUALS(std::uint8_t(0), envelope[i]);
	}
	ASSERT_EQUALS(NatRendezvous::OP_RENDEZVOUS, envelope[32]);
	ASSERT_EQUALS(std::uint8_t(0x11), envelope[33]);
	ASSERT_EQUALS(std::uint8_t(0x11), envelope[48]);
	ASSERT_EQUALS(std::uint8_t(0xC2), envelope[49]);
	ASSERT_EQUALS(std::uint8_t(0x22), envelope[50]);
	ASSERT_EQUALS(std::uint8_t(0x22), envelope[65]);
	// Our IPv4 as aMule stores it (192.168.0.1), then the UDP port low byte first, then the hint.
	ASSERT_EQUALS(std::uint8_t(192), envelope[66]);
	ASSERT_EQUALS(std::uint8_t(168), envelope[67]);
	ASSERT_EQUALS(std::uint8_t(0), envelope[68]);
	ASSERT_EQUALS(std::uint8_t(1), envelope[69]);
	ASSERT_EQUALS(std::uint8_t(0x35), envelope[70]);
	ASSERT_EQUALS(std::uint8_t(0x12), envelope[71]);
	ASSERT_EQUALS(std::uint8_t(2), envelope[72]);
	// We read a block after the hint: an empty element.
	ASSERT_EQUALS(NatRendezvous::kExtReadsHintBlock, envelope[73]);
	ASSERT_EQUALS(std::uint8_t(0), envelope[74]);
}

TEST(NatRendezvousProtocol, RequesterEnvelopeAlwaysWritesItsTail)
{
	const Bytes envelope = NatRendezvous::BuildRendezvousEnvelope(
		BuddyId(0x44), Filled(0x11), 0x80, Filled(0x22), 0, 0, 1);

	ASSERT_EQUALS(NatRendezvous::kRendezvousEnvelopeWithHintSize + 2, envelope.size());
	for (std::size_t i = 66; i < 72; ++i) {
		ASSERT_EQUALS(std::uint8_t(0), envelope[i]);
	}
	ASSERT_EQUALS(std::uint8_t(1), envelope[72]);
}

TEST(NatRendezvousProtocol, RequesterEnvelopeIsWhatOurBuddyParses)
{
	const Bytes envelope = NatRendezvous::BuildRendezvousEnvelope(
		BuddyId(0x44), Filled(0x11), 0xC2, Filled(0x22), 0, 0, 2);

	const auto parsed = NatRendezvous::ParseRendezvousEnvelope(envelope.data(), envelope.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(parsed->servingBuddyId == BuddyId(0x44));
	ASSERT_TRUE(parsed->request.requesterHash == Filled(0x11));
	ASSERT_EQUALS(std::uint8_t(0xC2), parsed->request.connectOptions);
	ASSERT_TRUE(parsed->request.fileHash.has_value());
	ASSERT_TRUE(*parsed->request.fileHash == Filled(0x22));
	// A zero endpoint is "unknown", so no hint reaches the served node.
	ASSERT_FALSE(parsed->request.requesterHint.has_value());
}

// The 0x01 element lets the serving buddy hand an IPv6 requester to the target: our own ask
// carries it only when we actually have a NAT-T IPv6 source.
TEST(NatRendezvousProtocol, RequesterEnvelopeCarriesOurUdp6WhenWeHaveOne)
{
	const auto ourUdp6 =
		NatRendezvous::RequesterEndpointHint{ CNetworkAddress::FromString("2606:4700::1111"), 4673 };
	const Bytes envelope = NatRendezvous::BuildRendezvousEnvelope(
		BuddyId(0x44), Filled(0x11), 0xC2, Filled(0x22), 0x0100A8C0, 0x1235, 2, ourUdp6);

	ASSERT_EQUALS(NatRendezvous::kRendezvousEnvelopeWithHintSize + 2 + NatRendezvous::kExtUdp6Size + 2,
		envelope.size());
	const auto parsed = NatRendezvous::ParseRendezvousEnvelope(envelope.data(), envelope.size());
	ASSERT_TRUE(parsed.has_value());
	ASSERT_TRUE(parsed->request.requesterUdp6.has_value());
	ASSERT_EQUALS((std::uint16_t)4673, parsed->request.requesterUdp6->port);
	std::array<std::uint8_t, 16> back{};
	ASSERT_TRUE(parsed->request.requesterUdp6->address.ToIPv6Bytes(back.data()));
	// All 16 octets, as Udp6Element() writes them (header first, then the address).
	const Bytes element = Udp6Element();
	for (std::size_t i = 0; i < back.size(); ++i) {
		ASSERT_EQUALS(element[2 + i], back[i]);
	}

	// What the buddy forwards: the element survives into the body the target parses, past the
	// zero marker that opens it.
	const Bytes forwarded = NatRendezvous::BuildForwardedRendezvous(parsed->request, {});
	const auto targetParsed = NatRendezvous::ParseRendezvousRequestWithHint(
		forwarded.data() + NatRendezvous::kHashSize, forwarded.size() - NatRendezvous::kHashSize);
	ASSERT_TRUE(targetParsed.has_value());
	ASSERT_TRUE(targetParsed->requesterUdp6.has_value());
	ASSERT_EQUALS((std::uint16_t)4673, targetParsed->requesterUdp6->port);
	std::array<std::uint8_t, 16> forwardedBytes{};
	ASSERT_TRUE(targetParsed->requesterUdp6->address.ToIPv6Bytes(forwardedBytes.data()));
	for (std::size_t i = 0; i < forwardedBytes.size(); ++i) {
		ASSERT_EQUALS(element[2 + i], forwardedBytes[i]);
	}

	const Bytes plain = NatRendezvous::BuildRendezvousEnvelope(
		BuddyId(0x44), Filled(0x11), 0xC2, Filled(0x22), 0x0100A8C0, 0x1235, 2);
	ASSERT_EQUALS(NatRendezvous::kRendezvousEnvelopeWithHintSize + 2, plain.size());
	const auto plainParsed = NatRendezvous::ParseRendezvousEnvelope(plain.data(), plain.size());
	ASSERT_TRUE(plainParsed.has_value());
	ASSERT_FALSE(plainParsed->request.requesterUdp6.has_value());
}

TEST(NatRendezvousProtocol, RequesterOptionsAddOurNatTAndAskForAHint)
{
	ASSERT_EQUALS(std::uint8_t(0xE3), NatRendezvous::RequesterConnectOptions(0x03, 0xC0));
	ASSERT_EQUALS(std::uint8_t(0xA3), NatRendezvous::RequesterConnectOptions(0x03, 0x80));
	// Only the NAT-T bits of the local transports are added.
	ASSERT_EQUALS(std::uint8_t(0x21), NatRendezvous::RequesterConnectOptions(0x01, 0x0F));
}

TEST(NatRendezvousProtocol, RequesterHintIsQuicWhenWeServeQuicElseUtp)
{
	ASSERT_EQUALS(std::uint8_t(2), NatRendezvous::RequesterTransportHint(0xC0));
	ASSERT_EQUALS(std::uint8_t(2), NatRendezvous::RequesterTransportHint(0x40));
	ASSERT_EQUALS(std::uint8_t(1), NatRendezvous::RequesterTransportHint(0x80));
}

TEST(NatRendezvousProtocol, RequesterNamesItsOutsidePortWhenItKnowsOne)
{
	// The port a peer sees us from, so eMuleAI's punches to our named port go where its buddy
	// saw us, not to a port our NAT does not use.
	ASSERT_EQUALS(std::uint16_t(51000), NatRendezvous::RequesterUdpPort(51000, 4672));
	ASSERT_EQUALS(std::uint16_t(4672), NatRendezvous::RequesterUdpPort(4672, 4672));
	// Unknown: the configured port, as before.
	ASSERT_EQUALS(std::uint16_t(4672), NatRendezvous::RequesterUdpPort(0, 4672));
	// UDP off: nothing to name.
	ASSERT_EQUALS(std::uint16_t(0), NatRendezvous::RequesterUdpPort(0, 0));
}

// 1.2.3.4 in aMule's byte order, first octet lowest.
constexpr std::uint32_t kPublicIPv4 = 0x04030201;

TEST(NatRendezvousProtocol, EndpointHintIsTheFiftySixBytesEMuleAIReads)
{
	const NatRendezvous::EndpointHint hint{
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, 0x1234, 0xC3
	};
	const auto bytes = NatRendezvous::BuildEndpointHint(hint);
	ASSERT_EQUALS(static_cast<std::size_t>(56), bytes.size());
	ASSERT_EQUALS(std::uint8_t(1), bytes[0]);
	ASSERT_TRUE(std::equal(bytes.begin() + 1, bytes.begin() + 17, Filled(0x11).begin()));
	ASSERT_TRUE(std::equal(bytes.begin() + 17, bytes.begin() + 33, BuddyId(0x44).begin()));
	ASSERT_TRUE(std::equal(bytes.begin() + 33, bytes.begin() + 49, Filled(0x22).begin()));
	const Bytes tail(bytes.begin() + 49, bytes.end());
	ASSERT_TRUE((tail == Bytes{ 1, 2, 3, 4, 0x34, 0x12, 0xC3 }));
}

// The port a buddy request or refresh came from is the node's outside port; the hello's Kad port is
// only the fallback. No hint without an address the caller found usable.
TEST(NatRendezvousProtocol, ServedHintPrefersTheObservedPortAndNeedsAUsableAddress)
{
	const auto make = [](bool usable, std::uint16_t observed, std::uint16_t kad) {
		return NatRendezvous::MakeServedEndpointHint(Filled(0x11),
			BuddyId(0x44),
			Filled(0x22),
			kPublicIPv4,
			usable,
			observed,
			kad,
			0x03,
			0x80);
	};
	ASSERT_EQUALS(std::uint16_t(5000), make(true, 5000, 4672)->udpPort);
	ASSERT_EQUALS(std::uint16_t(4672), make(true, 0, 4672)->udpPort);
	ASSERT_EQUALS(kPublicIPv4, make(true, 5000, 0)->ipv4);
	ASSERT_FALSE(make(true, 0, 0).has_value());
	ASSERT_FALSE(make(false, 5000, 4672).has_value());
}

// The crypt bits of the node, and the NAT-T transports its buddy request declared, as eMuleAI's
// requester reads them from the hint.
TEST(NatRendezvousProtocol, ServedHintCarriesCryptBitsAndDeclaredTransports)
{
	const auto hint = NatRendezvous::MakeServedEndpointHint(
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, true, 5000, 0, 0x0F, 0xE1);
	ASSERT_TRUE(hint.has_value());
	ASSERT_EQUALS(std::uint8_t(0xC7), hint->connectOptions);
}

TEST(NatRendezvousProtocol, AMovedPortIsHintedAgainWithinThreeSeconds)
{
	NatRendezvous::CSentEndpointHints sent;
	const auto hint = *NatRendezvous::MakeServedEndpointHint(
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, true, 5000, 0, 0, 0);
	sent.Record(0x0D0C0B0A, 4662, hint, 1000, Filled(0x55));
	ASSERT_TRUE(sent.TakeMoved(Filled(0x11), 5000, 1500).empty());
	ASSERT_TRUE(sent.TakeMoved(Filled(0x33), 6000, 1500).empty());
	const auto moved = sent.TakeMoved(Filled(0x11), 6000, 2000);
	ASSERT_EQUALS(static_cast<std::size_t>(1), moved.size());
	ASSERT_EQUALS(std::uint32_t(0x0D0C0B0A), moved[0].requesterIP);
	ASSERT_EQUALS(std::uint16_t(4662), moved[0].requesterPort);
	ASSERT_EQUALS(std::uint16_t(6000), moved[0].hint.udpPort);
	// Resent keyed as the first one was.
	ASSERT_TRUE(moved[0].requesterCryptHash == Filled(0x55));
	// Already sent at that port.
	ASSERT_TRUE(sent.TakeMoved(Filled(0x11), 6000, 2500).empty());
	// The window counts from the first hint.
	ASSERT_TRUE(sent.TakeMoved(Filled(0x11), 7000, 4001).empty());
}

TEST(NatRendezvousProtocol, SentHintsKeepOnePerRequesterAndAreCapped)
{
	NatRendezvous::CSentEndpointHints sent;
	const auto hint = *NatRendezvous::MakeServedEndpointHint(
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, true, 5000, 0, 0, 0);
	sent.Record(0x0D0C0B0A, 4662, hint, 1000);
	sent.Record(0x0D0C0B0A, 4662, hint, 1100);
	ASSERT_EQUALS(static_cast<std::size_t>(1), sent.TakeMoved(Filled(0x11), 6000, 1200).size());

	NatRendezvous::CSentEndpointHints full;
	for (std::uint16_t port = 1; port <= NatRendezvous::kMaxSentEndpointHints + 1; ++port) {
		full.Record(0x0D0C0B0A, port, hint, 1000);
	}
	const auto moved = full.TakeMoved(Filled(0x11), 6000, 1000);
	ASSERT_EQUALS(NatRendezvous::kMaxSentEndpointHints, moved.size());
	// The oldest made room.
	ASSERT_EQUALS(std::uint16_t(2), moved.front().requesterPort);
}

TEST(NatRendezvousProtocol, ARequesterReadsTheHintItsBuddyBuilt)
{
	const NatRendezvous::EndpointHint sent{
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, 0x1234, 0xC3
	};
	const auto bytes = NatRendezvous::BuildEndpointHint(sent);
	const auto read = NatRendezvous::ParseEndpointHint(bytes.data(), bytes.size());
	ASSERT_TRUE(read.has_value());
	ASSERT_TRUE(read->target == Filled(0x11));
	ASSERT_TRUE(read->buddyId == BuddyId(0x44));
	ASSERT_TRUE(read->fileHash == Filled(0x22));
	ASSERT_EQUALS(kPublicIPv4, read->ipv4);
	ASSERT_EQUALS(std::uint16_t(0x1234), read->udpPort);
	ASSERT_EQUALS(std::uint8_t(0xC3), read->connectOptions);

	// eMuleAI's version, at least its size, and an endpoint we could punch.
	ASSERT_FALSE(NatRendezvous::ParseEndpointHint(bytes.data(), bytes.size() - 1).has_value());
	auto other = bytes;
	other[0] = 2;
	ASSERT_FALSE(NatRendezvous::ParseEndpointHint(other.data(), other.size()).has_value());
	other = bytes;
	other[53] = other[54] = 0;
	ASSERT_FALSE(NatRendezvous::ParseEndpointHint(other.data(), other.size()).has_value());
}

namespace
{
// An element of a type no aMule knows.
const Bytes kNewElement{ 0x7F, 2, 0xAB, 0xCD };

Bytes ServedElement()
{
	return Udp6Element(NatRendezvous::kExtUdp6Size, 0x26, NatRendezvous::kExtServedUdp6);
}

Bytes Joined(Bytes first, const Bytes &second)
{
	first.insert(first.end(), second.begin(), second.end());
	return first;
}

Bytes KeptBlock(const Bytes &block)
{
	return NatRendezvous::ServedBlock(block.data(), block.size());
}
} // namespace

// A buddy adds a block to a hint only for a requester that says it reads one: a reader of exactly 56
// bytes would drop the whole hint.
TEST(NatRendezvousProtocol, ARequesterSaysItReadsABlockAfterAHint)
{
	const Bytes ours = NatRendezvous::BuildRendezvousEnvelope(
		BuddyId(0x44), Filled(0x11), 0xC2, Filled(0x22), 0, 0, 2);
	ASSERT_TRUE(NatRendezvous::ParseRendezvousEnvelope(ours.data(), ours.size())->request.readsHintBlock);

	const Bytes older(ours.begin(), ours.end() - 2);
	ASSERT_FALSE(
		NatRendezvous::ParseRendezvousEnvelope(older.data(), older.size())->request.readsHintBlock);
	// A lone byte at the end voids the block.
	const Bytes broken = Joined(ours, { 0x7F });
	ASSERT_FALSE(
		NatRendezvous::ParseRendezvousEnvelope(broken.data(), broken.size())->request.readsHintBlock);
	// It is for the buddy: the served node does not get it.
	ASSERT_TRUE(NatRendezvous::UnknownExtensionElements(ours.data(), ours.size()).empty());
}

TEST(NatRendezvousProtocol, ABuddyKeepsNewElementsOfAServedNodeUnchecked)
{
	ASSERT_TRUE(KeptBlock({}).empty());
	ASSERT_TRUE(KeptBlock(ServedElement()) == ServedElement());
	// The checked endpoint goes first, whatever the order.
	ASSERT_TRUE(KeptBlock(Joined(kNewElement, ServedElement())) == Joined(ServedElement(), kNewElement));
	// An address no peer could reach (fe80::/10) is dropped, the rest stays.
	const Bytes linkLocal = Udp6Element(NatRendezvous::kExtUdp6Size, 0xFE, NatRendezvous::kExtServedUdp6);
	Bytes unusable = linkLocal;
	unusable[3] = 0x80;
	ASSERT_TRUE(KeptBlock(Joined(unusable, kNewElement)) == kNewElement);
	// An element that runs past the end voids the whole block.
	ASSERT_TRUE(KeptBlock(Joined(ServedElement(), { 0x7F, 9, 0xAB })).empty());
}

// The limit counts the whole block, so a served node knows what every buddy passes on.
TEST(NatRendezvousProtocol, ABuddyLimitsWhatItKeepsForARequester)
{
	const std::size_t room = NatRendezvous::kMaxServedBlockSize - ServedElement().size();
	const auto filler = [](std::size_t size) {
		Bytes element(size, 0xEE);
		element[0] = 0x7F;
		element[1] = std::uint8_t(size - 2);
		return element;
	};
	const Bytes full = Joined(ServedElement(), filler(room));
	ASSERT_EQUALS(NatRendezvous::kMaxServedBlockSize, full.size());
	ASSERT_TRUE(KeptBlock(full) == full);
	ASSERT_TRUE(KeptBlock(Joined(ServedElement(), filler(room + 1))) == ServedElement());
}

TEST(NatRendezvousProtocol, AHintCarriesWhatItsRequesterCanUse)
{
	const Bytes served = Joined(ServedElement(), kNewElement);
	ASSERT_TRUE(NatRendezvous::HintBlock(served, { true, true }) == served);
	// Without an IPv6 of its own, a requester has no use for the node's.
	ASSERT_TRUE(NatRendezvous::HintBlock(served, { true, false }) == kNewElement);
	ASSERT_TRUE(NatRendezvous::HintBlock(served, { false, true }).empty());

	NatRendezvous::EndpointHint sent{
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, 0x1234, 0xC3
	};
	sent.block = served;
	const auto bytes = NatRendezvous::BuildEndpointHint(sent);
	ASSERT_EQUALS(NatRendezvous::kEndpointHintSize + served.size(), bytes.size());
	const auto read = NatRendezvous::ParseEndpointHint(bytes.data(), bytes.size());
	ASSERT_TRUE(read.has_value());
	ASSERT_EQUALS(std::uint16_t(0x1234), read->udpPort);
	const auto endpoint = NatRendezvous::ParseExtensionUdp6(
		read->block.data(), read->block.size(), NatRendezvous::kExtServedUdp6);
	ASSERT_TRUE(endpoint.has_value());
	ASSERT_TRUE(endpoint->address == CNetworkAddress::FromString(kRequesterIPv6));
	ASSERT_EQUALS(std::uint16_t(4673), endpoint->port);
}

// A refresh the rendezvous itself caused can bring the block after the hint went out.
TEST(NatRendezvousProtocol, AChangedBlockIsHintedAgain)
{
	NatRendezvous::CSentEndpointHints sent;
	const auto hint = *NatRendezvous::MakeServedEndpointHint(
		Filled(0x11), BuddyId(0x44), Filled(0x22), kPublicIPv4, true, 5000, 0, 0, 0);
	sent.Record(0x0D0C0B0A, 4662, hint, 1000, std::nullopt, { true, true });
	sent.Record(0x0D0C0B0A, 4663, hint, 1000, std::nullopt, { false, true });
	const auto moved = sent.TakeMoved(Filled(0x11), 5000, 1500, ServedElement());
	ASSERT_EQUALS(static_cast<std::size_t>(1), moved.size());
	ASSERT_EQUALS(std::uint16_t(4662), moved[0].requesterPort);
	ASSERT_TRUE(moved[0].hint.block == ServedElement());
	ASSERT_TRUE(sent.TakeMoved(Filled(0x11), 5000, 1600, ServedElement()).empty());
}

// OP_NATT_FRAME_FAILED's payload: <ID 16><reason 1>. Surplus bytes are read past, so it can grow; a
// shorter one or a zero ID is not one.
TEST(NatRendezvousProtocol, FailureFrameIsTheIdAndAReason)
{
	const NatRendezvous::NatTFailure sent{ Filled(0x11),
		static_cast<std::uint8_t>(NatRendezvous::ENatTFailure::UnknownTarget) };
	const auto bytes = NatRendezvous::BuildNatTFailure(sent);
	ASSERT_EQUALS(static_cast<std::size_t>(17), bytes.size());
	ASSERT_TRUE(std::equal(bytes.begin(), bytes.begin() + 16, Filled(0x11).begin()));
	ASSERT_EQUALS(std::uint8_t(3), bytes[16]);

	Bytes longer(bytes.begin(), bytes.end());
	longer.push_back(0x55);
	const auto read = NatRendezvous::ParseNatTFailure(longer.data(), longer.size());
	ASSERT_TRUE(read.has_value());
	ASSERT_TRUE(read->id == Filled(0x11));
	ASSERT_EQUALS(std::uint8_t(3), read->reason);

	ASSERT_FALSE(NatRendezvous::ParseNatTFailure(bytes.data(), bytes.size() - 1).has_value());
	ASSERT_FALSE(NatRendezvous::ParseNatTFailure(nullptr, 0).has_value());
	auto zero = bytes;
	std::fill(zero.begin(), zero.begin() + 16, std::uint8_t(0));
	ASSERT_FALSE(NatRendezvous::ParseNatTFailure(zero.data(), zero.size()).has_value());
}

TEST(NatRendezvousProtocol, FailureReasonsHaveTheProposedValues)
{
	ASSERT_EQUALS(1, static_cast<int>(NatRendezvous::ENatTFailure::NoSharedTransport));
	ASSERT_EQUALS(2, static_cast<int>(NatRendezvous::ENatTFailure::Refused));
	ASSERT_EQUALS(3, static_cast<int>(NatRendezvous::ENatTFailure::UnknownTarget));
}

TEST(NatRendezvousProtocol, BothTransportsRunOverIPv6)
{
	ASSERT_EQUALS(0x80, NatRendezvous::kNatTUtp);
	ASSERT_EQUALS(0x40, NatRendezvous::kNatTQuic);
	ASSERT_EQUALS(NatRendezvous::kNatTTransports, NatRendezvous::kNatTUtp | NatRendezvous::kNatTQuic);
	ASSERT_EQUALS(NatRendezvous::kNatTTransports,
		NatRendezvous::NatTTransportsOverIPv6(NatRendezvous::kNatTTransports));
	ASSERT_EQUALS(0x80, NatRendezvous::NatTTransportsOverIPv6(0x80));
	ASSERT_EQUALS(0x40, NatRendezvous::NatTTransportsOverIPv6(0x40));
	ASSERT_EQUALS(0xC0, NatRendezvous::NatTTransportsOverIPv6(0xFF)); // not a transport bit
	ASSERT_EQUALS(0, NatRendezvous::NatTTransportsOverIPv6(0));
}
