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

#ifndef NATRENDEZVOUSPROTOCOL_H
#define NATRENDEZVOUSPROTOCOL_H

#include "NatRendezvousPolicy.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace NatRendezvous
{
// These are nested control-payload opcodes, not eD2k opcodes. eMuleAI also uses 0xA1 for
// OP_HOLEPUNCH and 0xAA for OP_NATT_ENDPOINT_HINT, below.
constexpr std::uint8_t OP_RENDEZVOUS = 0xA0;
constexpr std::size_t kHashSize = 16;
constexpr std::size_t kRendezvousPayloadSize = 1 + kHashSize + 1 + kHashSize;
constexpr std::size_t kRendezvousPrefixSize = kHashSize + kHashSize;
constexpr std::size_t kRendezvousEnvelopeSize = kRendezvousPrefixSize + kRendezvousPayloadSize;
constexpr std::size_t kRendezvousTailSize = 4 + 2 + 1;
constexpr std::size_t kRendezvousEnvelopeWithHintSize = kRendezvousEnvelopeSize + kRendezvousTailSize;
// The extension block after the tail (ModderMule/emule-qt#265): <type 1><len 1><value len> elements.
// The same block follows a served node's refresh and a hint. One table of types for all three.
constexpr std::uint8_t kExtRequesterUdp6 = 0x01;  // <ipv6 16><udp port 2 LE>
constexpr std::uint8_t kExtServedUdp6 = 0x02;     // The same, the served node's.
constexpr std::uint8_t kExtReadsHintBlock = 0x03; // Empty: the requester reads a block after a hint.
constexpr std::size_t kExtUdp6Size = 16 + 2;
// The largest block, known elements included, whose unknown ones a buddy passes on to the node it
// serves.
constexpr std::size_t kMaxForwardedExtensionSize = 256;
// The same towards a requester. Smaller: a hint goes over UDP to an address nobody verified.
constexpr std::size_t kMaxServedBlockSize = 128;

using ServingBuddyId = std::array<std::uint8_t, kHashSize>;
using UserHash = std::array<std::uint8_t, kHashSize>;
using FileHash = std::array<std::uint8_t, kHashSize>;

struct RequesterEndpointHint
{
	CNetworkAddress address;
	std::uint16_t port;
};

// The tail's last byte, eMuleAI's ENatTraversalTransport.
constexpr std::uint8_t kTransportHintUtp = 1;
constexpr std::uint8_t kTransportHintQuic = 2;

struct RendezvousRequest
{
	UserHash requesterHash;
	std::uint8_t connectOptions;
	std::optional<FileHash> fileHash;
	std::optional<RequesterEndpointHint> requesterHint;
	// Kept when the address before it is unusable, as eMuleAI reads it.
	std::uint8_t transportHint = 0;
	// From the extension block. A buddy forwards it; the target starts the IPv6 handoff with it
	// (#2896), so it names our IPv6 endpoint and the UDP port our IPv6 datagrams leave from.
	std::optional<RequesterEndpointHint> requesterUdp6;
	// It sent kExtReadsHintBlock. Without it a hint keeps its 56 bytes, as older readers need.
	bool readsHintBlock = false;
};

inline bool IsZeroHash(const std::array<std::uint8_t, kHashSize> &hash) noexcept
{
	return std::all_of(hash.begin(), hash.end(), [](std::uint8_t byte) { return byte == 0; });
}

inline std::uint32_t ReadNetworkIPv4(const std::uint8_t *data) noexcept
{
	return std::uint32_t(data[0]) | (std::uint32_t(data[1]) << 8) | (std::uint32_t(data[2]) << 16) |
	       (std::uint32_t(data[3]) << 24);
}

inline std::optional<RendezvousRequest> ParseRendezvousRequest(
	const std::uint8_t *data, std::size_t size) noexcept
{
	if (!data || size != kRendezvousPayloadSize || data[0] != OP_RENDEZVOUS) {
		return std::nullopt;
	}

	RendezvousRequest request{};
	std::copy_n(data + 1, kHashSize, request.requesterHash.begin());
	request.connectOptions = data[1 + kHashSize];
	if (IsZeroHash(request.requesterHash)) {
		return std::nullopt;
	}

	FileHash fileHash{};
	std::copy_n(data + 1 + kHashSize + 1, kHashSize, fileHash.begin());
	if (!IsZeroHash(fileHash)) {
		request.fileHash = fileHash;
	}
	return request;
}

// Calls visit(type, value, len) for each element. False when an element runs past the end or a lone
// byte is left at the end: that voids the whole block, also what was visited before.
template <typename Visitor> bool WalkExtensionBlock(const std::uint8_t *data, std::size_t size, Visitor visit)
{
	std::size_t pos = 0;
	while (pos < size) {
		if (size - pos < 2) {
			return false;
		}
		const std::uint8_t type = data[pos];
		const std::size_t len = data[pos + 1];
		pos += 2;
		if (len > size - pos) {
			return false;
		}
		visit(type, data + pos, len);
		pos += len;
	}
	return true;
}

// The first usable endpoint element of type @a wanted, as eMuleQt's target reads the block. A longer
// value is read for its first 18 bytes.
inline std::optional<RequesterEndpointHint> ParseExtensionUdp6(
	const std::uint8_t *data, std::size_t size, std::uint8_t wanted = kExtRequesterUdp6) noexcept
{
	std::optional<RequesterEndpointHint> found;
	const bool wellFormed = WalkExtensionBlock(
		data, size, [&found, wanted](std::uint8_t type, const std::uint8_t *value, std::size_t len) {
			if (type != wanted || len < kExtUdp6Size || found) {
				return;
			}
			const CNetworkAddress address = CNetworkAddress::FromIPv6Bytes(value);
			const std::uint16_t port = std::uint16_t(value[16]) | (std::uint16_t(value[17]) << 8);
			if (port != 0 && address.IsGloballyRoutableIPv6()) {
				found = RequesterEndpointHint{ address, port };
			}
		});
	return wellFormed ? found : std::nullopt;
}

inline void AppendExtensionUdp6(
	std::vector<std::uint8_t> &out, std::uint8_t type, const RequesterEndpointHint &endpoint)
{
	std::array<std::uint8_t, 16> ipv6{};
	if (!endpoint.address.ToIPv6Bytes(ipv6.data())) {
		return;
	}
	out.push_back(type);
	out.push_back(std::uint8_t(kExtUdp6Size));
	out.insert(out.end(), ipv6.begin(), ipv6.end());
	out.push_back(std::uint8_t(endpoint.port));
	out.push_back(std::uint8_t(endpoint.port >> 8));
}

// The elements whose type @a known does not name, as received. Empty when the block is malformed or
// over @a maxSize.
template <typename Known>
std::vector<std::uint8_t> UnknownElements(
	const std::uint8_t *block, std::size_t size, std::size_t maxSize, Known known)
{
	std::vector<std::uint8_t> unknown;
	if (!block || size > maxSize) {
		return unknown;
	}
	const bool wellFormed = WalkExtensionBlock(block,
		size,
		[&unknown, &known](std::uint8_t type, const std::uint8_t *value, std::size_t len) {
			if (!known(type)) {
				unknown.push_back(type);
				unknown.push_back(std::uint8_t(len));
				unknown.insert(unknown.end(), value, value + len);
			}
		});
	if (!wellFormed) {
		unknown.clear();
	}
	return unknown;
}

inline std::optional<RendezvousRequest> ParseRendezvousRequestWithHint(
	const std::uint8_t *data, std::size_t size) noexcept
{
	if (size < kRendezvousPayloadSize) {
		return std::nullopt;
	}
	const auto request = ParseRendezvousRequest(data, kRendezvousPayloadSize);
	if (!request) {
		return std::nullopt;
	}
	if (size < kRendezvousPayloadSize + 6) {
		return request;
	}

	RendezvousRequest result = *request;
	const auto *hint = data + kRendezvousPayloadSize;
	const std::uint32_t address = ReadNetworkIPv4(hint);
	const std::uint16_t port = std::uint16_t(hint[4]) | (std::uint16_t(hint[5]) << 8);
	const CNetworkAddress endpoint = CNetworkAddress::FromIPv4NetworkOrder(address);
	if (address != 0 && port != 0 && endpoint.IsGloballyRoutableIPv4()) {
		result.requesterHint = RequesterEndpointHint{ endpoint, port };
	}
	result.transportHint = size >= kRendezvousPayloadSize + kRendezvousTailSize ? hint[6] : 0;
	if (size > kRendezvousPayloadSize + kRendezvousTailSize) {
		const std::uint8_t *block = hint + kRendezvousTailSize;
		const std::size_t blockSize = size - kRendezvousPayloadSize - kRendezvousTailSize;
		result.requesterUdp6 = ParseExtensionUdp6(block, blockSize);
		bool reads = false;
		const bool wellFormed = WalkExtensionBlock(
			block, blockSize, [&reads](std::uint8_t type, const std::uint8_t *, std::size_t) {
				reads = reads || type == kExtReadsHintBlock;
			});
		result.readsHintBlock = wellFormed && reads;
	}
	return result;
}

struct RendezvousEnvelope
{
	ServingBuddyId servingBuddyId;
	RendezvousRequest request;
};

// The envelope is OP_REASKCALLBACKUDP's payload. eMuleAI uses the serving-buddy ID to select the
// target, a zero hash marker to identify the extended payload, then OP_RENDEZVOUS and its request.
inline std::optional<RendezvousEnvelope> ParseRendezvousEnvelope(
	const std::uint8_t *data, std::size_t size) noexcept
{
	if (!data || size < kRendezvousEnvelopeSize) {
		return std::nullopt;
	}

	RendezvousEnvelope envelope{};
	std::copy_n(data, kHashSize, envelope.servingBuddyId.begin());
	if (IsZeroHash(envelope.servingBuddyId) || !std::all_of(data + kHashSize,
							   data + kRendezvousPrefixSize,
							   [](std::uint8_t byte) { return byte == 0; })) {
		return std::nullopt;
	}

	const auto request =
		ParseRendezvousRequestWithHint(data + kRendezvousPrefixSize, size - kRendezvousPrefixSize);
	if (!request) {
		return std::nullopt;
	}
	envelope.request = *request;
	return envelope;
}

// The elements of a received envelope's extension block whose type we do not know, as received.
// Empty when the block is malformed or over kMaxForwardedExtensionSize.
inline std::vector<std::uint8_t> UnknownExtensionElements(const std::uint8_t *envelope, std::size_t size)
{
	if (!envelope || size <= kRendezvousEnvelopeWithHintSize) {
		return {};
	}
	return UnknownElements(envelope + kRendezvousEnvelopeWithHintSize,
		size - kRendezvousEnvelopeWithHintSize,
		kMaxForwardedExtensionSize,
		[](std::uint8_t type) { return type == kExtRequesterUdp6 || type == kExtReadsHintBlock; });
}

// The block after the 35 bytes of a served node's refresh, as its buddy keeps it: a checked
// kExtServedUdp6 first, then the elements of a type we do not know, as received, so a new one needs no
// buddy upgrade. A malformed block is empty, and one over kMaxServedBlockSize keeps only the first.
inline std::vector<std::uint8_t> ServedBlock(const std::uint8_t *data, std::size_t size)
{
	std::vector<std::uint8_t> block;
	if (const auto endpoint = ParseExtensionUdp6(data, size, kExtServedUdp6)) {
		AppendExtensionUdp6(block, kExtServedUdp6, *endpoint);
	}
	const auto unknown = UnknownElements(
		data, size, kMaxServedBlockSize, [](std::uint8_t type) { return type == kExtServedUdp6; });
	block.insert(block.end(), unknown.begin(), unknown.end());
	return block;
}

// What a requester can use of a served node's block.
struct HintReader
{
	bool readsBlock = false;
	bool hasIPv6 = false;
};

inline HintReader HintReaderOf(const RendezvousRequest &request) noexcept
{
	return HintReader{ request.readsHintBlock, request.requesterUdp6.has_value() };
}

// What a hint to @a reader carries of @a served, a ServedBlock(). The node's IPv6 endpoint goes only
// to a requester that named its own.
inline std::vector<std::uint8_t> HintBlock(const std::vector<std::uint8_t> &served, const HintReader &reader)
{
	if (!reader.readsBlock || served.empty()) {
		return {};
	}
	if (reader.hasIPv6) {
		return served;
	}
	return UnknownElements(served.data(), served.size(), served.size(), [](std::uint8_t type) {
		return type == kExtServedUdp6;
	});
}

// What a buddy forwards after the requester's observed endpoint. The fields we know are written from
// the parsed request. @a unknownElements go out unchecked, so a new element needs no buddy upgrade;
// the served node must check them.
inline std::vector<std::uint8_t> BuildForwardedRendezvous(
	const RendezvousRequest &request, const std::vector<std::uint8_t> &unknownElements)
{
	std::vector<std::uint8_t> body(kHashSize, 0); // Extended-payload marker.
	body.push_back(OP_RENDEZVOUS);
	body.insert(body.end(), request.requesterHash.begin(), request.requesterHash.end());
	body.push_back(request.connectOptions);
	const FileHash noFile{};
	const FileHash &file = request.fileHash ? *request.fileHash : noFile;
	body.insert(body.end(), file.begin(), file.end());
	if (request.requesterHint || request.transportHint != 0 || request.requesterUdp6 ||
		!unknownElements.empty()) {
		// An unusable address goes out as zeros, so the transport byte still reaches the served node.
		const std::uint32_t address =
			request.requesterHint ? request.requesterHint->address.ToIPv4NetworkOrderOrZero() : 0;
		const std::uint16_t port = request.requesterHint ? request.requesterHint->port : 0;
		for (int shift = 0; shift < 32; shift += 8) {
			body.push_back(std::uint8_t(address >> shift));
		}
		body.push_back(std::uint8_t(port));
		body.push_back(std::uint8_t(port >> 8));
		body.push_back(request.transportHint);
	}
	if (request.requesterUdp6) {
		AppendExtensionUdp6(body, kExtRequesterUdp6, *request.requesterUdp6);
	}
	body.insert(body.end(), unknownElements.begin(), unknownElements.end());
	return body;
}

// The NAT-T bits of a rendezvous' connect options: 0x80 for uTP, 0x40 for QUIC (eMuleAI).
constexpr std::uint8_t kNatTUtp = 0x80;
constexpr std::uint8_t kNatTQuic = 0x40;
constexpr std::uint8_t kNatTTransports = kNatTUtp | kNatTQuic;
// The NAT-T transports that run over IPv6: both. uTP accepts IPv6 peers (CanAdmitUtpPeer()) and
// starts a dial there as it does to an IPv4 one (CanStartNatTUtpDial()).
constexpr std::uint8_t kNatTTransportsOverIPv6 = kNatTQuic | kNatTUtp;
constexpr std::uint8_t NatTTransportsOverIPv6(std::uint8_t transports)
{
	return transports & kNatTTransportsOverIPv6;
}
// A requester's 0xA0 asks the buddy for a 0xAA (endpoint hint) with this bit.
constexpr std::uint8_t kEndpointHintBit = 0x20;

// OP_NATT_ENDPOINT_HINT (0xAA), eMuleAI's, sent over UDP from the buddy to the requester, plain or
// keyed with the requester's hash (CClientUDPSocket::SendEndpointHint()):
// <version 1><target hash 16><buddy ID 16><file hash 16><IPv4 4><UDP port 2 LE><connect options 1>.
// eMuleAI drops any other size or version, and an address that is not public. The served node's block
// (HintBlock()) follows only for a requester that sent kExtReadsHintBlock.
constexpr std::uint8_t kEndpointHintVersion = 1;
constexpr std::size_t kEndpointHintSize = 1 + kHashSize * 3 + 4 + 2 + 1;

struct EndpointHint
{
	UserHash target;
	ServingBuddyId buddyId; // As the requester sent it, in its layout.
	FileHash fileHash;
	std::uint32_t ipv4; // aMule's byte order, first octet lowest.
	std::uint16_t udpPort;
	std::uint8_t connectOptions;
	std::vector<std::uint8_t> block{};
};

inline std::vector<std::uint8_t> BuildEndpointHint(const EndpointHint &hint)
{
	std::vector<std::uint8_t> out;
	out.reserve(kEndpointHintSize + hint.block.size());
	out.push_back(kEndpointHintVersion);
	out.insert(out.end(), hint.target.begin(), hint.target.end());
	out.insert(out.end(), hint.buddyId.begin(), hint.buddyId.end());
	out.insert(out.end(), hint.fileHash.begin(), hint.fileHash.end());
	for (int shift = 0; shift < 32; shift += 8) {
		out.push_back(std::uint8_t(hint.ipv4 >> shift));
	}
	out.push_back(std::uint8_t(hint.udpPort));
	out.push_back(std::uint8_t(hint.udpPort >> 8));
	out.push_back(hint.connectOptions);
	out.insert(out.end(), hint.block.begin(), hint.block.end());
	return out;
}

// A hint a requester received, with the block after it as received. The caller checks the address; a
// zero one is refused here.
inline std::optional<EndpointHint> ParseEndpointHint(const std::uint8_t *data, std::size_t size)
{
	if (!data || size < kEndpointHintSize || data[0] != kEndpointHintVersion) {
		return std::nullopt;
	}
	EndpointHint hint{};
	const std::uint8_t *at = data + 1;
	std::copy_n(at, kHashSize, hint.target.begin());
	std::copy_n(at + kHashSize, kHashSize, hint.buddyId.begin());
	std::copy_n(at + 2 * kHashSize, kHashSize, hint.fileHash.begin());
	at += 3 * kHashSize;
	hint.ipv4 = ReadNetworkIPv4(at);
	hint.udpPort = std::uint16_t(at[4] | (at[5] << 8));
	hint.connectOptions = at[6];
	hint.block.assign(data + kEndpointHintSize, data + size);
	if (hint.ipv4 == 0 || hint.udpPort == 0) {
		return std::nullopt;
	}
	return hint;
}

/**
 * The hint a buddy sends for the node it serves (ModderMule/emule-qt#281): the node's IPv4 with
 * the UDP port its buddy request or last refresh came from. A NAT keeps that outside port for
 * every destination; the hello's Kad port is the inside one, so it is only the fallback. The
 * options are the node's crypt bits and the NAT-T transports its buddy request declared.
 * @a addressUsable is the caller's: IsHintableServedIP().
 */
inline std::optional<EndpointHint> MakeServedEndpointHint(const UserHash &target,
	const ServingBuddyId &buddyId,
	const FileHash &fileHash,
	std::uint32_t servedIPv4,
	bool addressUsable,
	std::uint16_t observedUdpPort,
	std::uint16_t kadPort,
	std::uint8_t cryptOptions,
	std::uint8_t servedOptions) noexcept
{
	const std::uint16_t port = observedUdpPort != 0 ? observedUdpPort : kadPort;
	if (port == 0 || !addressUsable) {
		return std::nullopt;
	}
	return EndpointHint{ target,
		buddyId,
		fileHash,
		servedIPv4,
		port,
		std::uint8_t((cryptOptions & 0x07) | (servedOptions & kNatTTransports)) };
}

// 0xB2 frame type 0x04 (OP_NATT_FRAME_FAILED), sent to the requester of a NAT-T request that will
// not be served: <ID 16><reason 1>. The ID is the serving buddy ID in a buddy's frame, else the
// sender's own user hash. Surplus bytes are ignored, so the payload can grow.
constexpr std::size_t kNatTFailureSize = kHashSize + 1;

enum class ENatTFailure : std::uint8_t
{
	NoSharedTransport = 1, // The two peers share no NAT-T transport.
	Refused = 2,           // A limit held the request back; a later one may pass.
	UnknownTarget = 3      // The buddy serves no node with that ID now.
};

struct NatTFailure
{
	UserHash id;
	std::uint8_t reason; // An ENatTFailure, or one a later version adds.
};

inline std::array<std::uint8_t, kNatTFailureSize> BuildNatTFailure(const NatTFailure &failure) noexcept
{
	std::array<std::uint8_t, kNatTFailureSize> out{};
	std::copy(failure.id.begin(), failure.id.end(), out.begin());
	out[kHashSize] = failure.reason;
	return out;
}

inline std::optional<NatTFailure> ParseNatTFailure(const std::uint8_t *data, std::size_t size) noexcept
{
	if (!data || size < kNatTFailureSize) {
		return std::nullopt;
	}
	NatTFailure failure{};
	std::copy_n(data, kHashSize, failure.id.begin());
	failure.reason = data[kHashSize];
	if (IsZeroHash(failure.id)) {
		return std::nullopt;
	}
	return failure;
}

inline const char *NatTFailureText(std::uint8_t reason) noexcept
{
	switch (static_cast<ENatTFailure>(reason)) {
	case ENatTFailure::NoSharedTransport:
		return "no shared NAT-T transport";
	case ENatTFailure::Refused:
		return "refused for now";
	case ENatTFailure::UnknownTarget:
		return "the buddy does not serve it";
	}
	return "an unknown reason";
}

// How long after a hint a refresh that moves the served node's port, or changes its block, sends the
// requester another.
constexpr std::uint64_t kEndpointRehintMs = 3000;
constexpr std::size_t kMaxSentEndpointHints = 64;

//! The hints a buddy sent in the last kEndpointRehintMs.
class CSentEndpointHints
{
public:
	struct Sent
	{
		std::uint32_t requesterIP; // Network order, as the UDP socket reports it.
		std::uint16_t requesterPort;
		EndpointHint hint;
		std::uint64_t at;
		//! The requester's hash when it takes obfuscated packets.
		std::optional<UserHash> requesterCryptHash;
		HintReader reader;
	};

	void Record(std::uint32_t requesterIP,
		std::uint16_t requesterPort,
		const EndpointHint &hint,
		std::uint64_t now,
		const std::optional<UserHash> &requesterCryptHash = std::nullopt,
		const HintReader &reader = {})
	{
		Prune(now);
		m_sent.erase(std::remove_if(m_sent.begin(),
				     m_sent.end(),
				     [&](const Sent &sent) {
					     return sent.requesterIP == requesterIP &&
						    sent.requesterPort == requesterPort &&
						    sent.hint.target == hint.target;
				     }),
			m_sent.end());
		if (m_sent.size() >= kMaxSentEndpointHints) {
			m_sent.pop_front();
		}
		m_sent.push_back({ requesterIP, requesterPort, hint, now, requesterCryptHash, reader });
	}

	//! The hints for @a target still in the window that named another port than @a udpPort, or
	//! carried another part of @a served, its ServedBlock(); now with both.
	std::vector<Sent> TakeMoved(const UserHash &target,
		std::uint16_t udpPort,
		std::uint64_t now,
		const std::vector<std::uint8_t> &served = {})
	{
		Prune(now);
		std::vector<Sent> moved;
		for (Sent &sent : m_sent) {
			if (sent.hint.target != target) {
				continue;
			}
			std::vector<std::uint8_t> block = HintBlock(served, sent.reader);
			if (sent.hint.udpPort != udpPort || sent.hint.block != block) {
				sent.hint.udpPort = udpPort;
				sent.hint.block = std::move(block);
				moved.push_back(sent);
			}
		}
		return moved;
	}

private:
	void Prune(std::uint64_t now)
	{
		m_sent.erase(std::remove_if(m_sent.begin(),
				     m_sent.end(),
				     [now](const Sent &sent) { return now - sent.at > kEndpointRehintMs; }),
			m_sent.end());
	}

	std::deque<Sent> m_sent;
};

// What a requester sends its target's buddy as OP_REASKCALLBACKUDP. The tail is always written,
// zeros for what we do not know, so the extension block of ModderMule/emule-qt#265 can follow it.
// @a ourIPv4 is in aMule's byte order, first octet lowest, as BuildForwardedRendezvous writes it.
// @a ourUdp6, when present and convertible, appends the 0x01 element naming our IPv6 source and
// UDP port, so the serving buddy can hand an IPv6 requester to the target. kExtReadsHintBlock always
// follows: we read a block after the hint.
inline std::vector<std::uint8_t> BuildRendezvousEnvelope(const ServingBuddyId &buddyId,
	const UserHash &ourHash,
	std::uint8_t connectOptions,
	const FileHash &fileHash,
	std::uint32_t ourIPv4,
	std::uint16_t ourUdpPort,
	std::uint8_t transportHint,
	const std::optional<RequesterEndpointHint> &ourUdp6 = std::nullopt)
{
	std::vector<std::uint8_t> envelope(buddyId.begin(), buddyId.end());
	envelope.resize(kRendezvousPrefixSize, 0);
	envelope.push_back(OP_RENDEZVOUS);
	envelope.insert(envelope.end(), ourHash.begin(), ourHash.end());
	envelope.push_back(connectOptions);
	envelope.insert(envelope.end(), fileHash.begin(), fileHash.end());
	for (int shift = 0; shift < 32; shift += 8) {
		envelope.push_back(std::uint8_t(ourIPv4 >> shift));
	}
	envelope.push_back(std::uint8_t(ourUdpPort));
	envelope.push_back(std::uint8_t(ourUdpPort >> 8));
	envelope.push_back(transportHint);
	if (ourUdp6) {
		AppendExtensionUdp6(envelope, kExtRequesterUdp6, *ourUdp6);
	}
	envelope.push_back(kExtReadsHintBlock);
	envelope.push_back(0);
	return envelope;
}

// Our connect options plus the NAT-T transports we serve, so the target arms one we can dial, and
// the bit that asks the target's buddy for a hint.
inline std::uint8_t RequesterConnectOptions(std::uint8_t myConnectOptions, std::uint8_t localNatT) noexcept
{
	return std::uint8_t(myConnectOptions | (localNatT & kNatTTransports) | kEndpointHintBit);
}

// The UDP port we name in the rendezvous: the one peers see us from when Kad or our server told
// us, else the configured one. When Kad's nodes saw different ports, our NAT maps a port per
// destination and the outside port is 0, even if our server saw one. eMuleAI punches and sweeps
// the endpoint we name too, after the one its buddy saw; behind a NAT that admits only the last
// port it sent to, a named port our NAT does not use leaves the wrong port open.
inline std::uint16_t RequesterUdpPort(std::uint16_t outsidePort, std::uint16_t configuredPort) noexcept
{
	return outsidePort != 0 ? outsidePort : configuredPort;
}

// The transport we will dial first: QUIC when we serve it, else uTP.
inline std::uint8_t RequesterTransportHint(std::uint8_t localNatT) noexcept
{
	return (localNatT & kNatTQuic) != 0 ? kTransportHintQuic : kTransportHintUtp;
}

// The transports a requester declared, as NAT-T connect-options bits. eMuleAI sets the bits; eMuleQt
// sets none and names its one transport in the tail.
inline std::uint8_t RequesterTransports(const RendezvousRequest &request) noexcept
{
	const std::uint8_t hinted = request.transportHint == kTransportHintUtp    ? 0x80
				    : request.transportHint == kTransportHintQuic ? 0x40
										  : 0;
	return std::uint8_t((request.connectOptions & kNatTTransports) | hinted);
}

// What follows the requester's ip and port in an OP_REASKCALLBACKTCP from our buddy: a plain reask
// starts with its file hash, a forwarded control payload with an all-zero one.
inline bool IsForwardedControl(const std::uint8_t *body, std::size_t size) noexcept
{
	return body && size >= kHashSize &&
	       std::all_of(body, body + kHashSize, [](std::uint8_t byte) { return byte == 0; });
}

enum class EServedRendezvous
{
	Punch,
	Malformed,
	NoSharedTransport
};

struct ServedRendezvousDecision
{
	EServedRendezvous outcome;
	RendezvousRequest request;
	// The endpoint our buddy saw the request come from. The requester's hint is never punched:
	// it only helps a requester on the buddy's own network.
	PeerAddressing::UdpEndpoint target;
	std::uint8_t sharedTransports;
};

// The served node's side of a forwarded 0xA0 (rendezvous). The requester dials and we wait, so we
// arm every transport both sides have and let it choose; with none in common there is nothing to
// arm. Our buddy checks this too, but an eMuleAI buddy forwards without the check.
inline ServedRendezvousDecision DecideServedRendezvous(const PeerAddressing::UdpEndpoint &observed,
	const std::uint8_t *body,
	std::size_t size,
	std::uint8_t localTransports) noexcept
{
	ServedRendezvousDecision decision{ EServedRendezvous::Malformed, {}, observed, 0 };
	if (!IsForwardedControl(body, size) || size <= kHashSize || body[kHashSize] != OP_RENDEZVOUS ||
		PeerAddressing::ClassifyUdpPeer(observed) == PeerAddressing::EUdpRoute::Reject) {
		return decision;
	}
	const auto request = ParseRendezvousRequestWithHint(body + kHashSize, size - kHashSize);
	if (!request) {
		return decision;
	}
	decision.request = *request;
	decision.sharedTransports = RequesterTransports(*request) & localTransports;
	decision.outcome = decision.sharedTransports != 0 ? EServedRendezvous::Punch
							  : EServedRendezvous::NoSharedTransport;
	return decision;
}

// The endpoint is deliberately not read as an identity from the payload. eMuleAI receives this
// request through a buddy, whose observed source endpoint is the routing input. The optional
// requester hint is unverified metadata only. An observed source is not authentication: a later
// handler must require an established session or cookie-based return-routability before sending
// relay traffic. This slice only decides.
struct RelayAction
{
	ServingBuddyId servingBuddyId;
	UserHash requesterHash;
	std::uint8_t connectOptions;
	std::optional<FileHash> fileHash;
	std::optional<RequesterEndpointHint> requesterHint;
	PeerAddressing::UdpEndpoint observed;
};

inline std::optional<RelayAction> DecideRelay(const std::uint8_t *data,
	std::size_t size,
	const PeerAddressing::UdpEndpoint &observed,
	CRequesterLimiter &limiter,
	std::uint64_t now) noexcept
{
	const auto envelope = ParseRendezvousEnvelope(data, size);
	if (!envelope || PeerAddressing::ClassifyUdpPeer(observed) == PeerAddressing::EUdpRoute::Reject ||
		!limiter.Admit(observed.address, now)) {
		return std::nullopt;
	}

	return RelayAction{ envelope->servingBuddyId,
		envelope->request.requesterHash,
		envelope->request.connectOptions,
		envelope->request.fileHash,
		envelope->request.requesterHint,
		observed };
}
} // namespace NatRendezvous

#endif // NATRENDEZVOUSPROTOCOL_H
