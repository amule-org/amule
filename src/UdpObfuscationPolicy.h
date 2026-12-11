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

#ifndef UDPOBFUSCATIONPOLICY_H
#define UDPOBFUSCATIONPOLICY_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>

#include "PeerAddressing.h"

enum class EUdpSendForm
{
	Plain,
	Obfuscated,
	Drop
};

/**
 * Whether a queued UDP packet is given an obfuscation header. Either a crypt target or, for Kad, a
 * receiver key is needed to derive the key.
 *
 * Kad does not follow the user's crypt layer preference, as in eMule: the receiver key that proves
 * our address to a peer travels inside that header, so a node that stripped it could not prove
 * itself to anyone. The preference still decides the ed2k client traffic, which carries our user
 * hash and nothing a peer needs back.
 */
inline bool ObfuscateQueuedPacket(bool requested,
	bool haveCryptTarget,
	bool kad,
	std::uint32_t receiverVerifyKey,
	bool clientCryptLayerSupported)
{
	if (!requested || !(haveCryptTarget || (kad && receiverVerifyKey != 0))) {
		return false;
	}
	return kad || clientCryptLayerSupported;
}

/**
 * The hash that keys client UDP to a peer: its user hash when its crypt options, as eD2k and Kad carry
 * them, have the support bit (0x01). None sends plain.
 */
inline std::optional<std::array<std::uint8_t, 16>> ClientCryptHash(
	const std::array<std::uint8_t, 16> &userHash, std::uint8_t cryptOptions)
{
	if ((cryptOptions & 0x01) == 0 || userHash == std::array<std::uint8_t, 16>{}) {
		return std::nullopt;
	}
	return userHash;
}

/**
 * Our IP in a client UDP key. The receiver rebuilds the key from the datagram's source, so only an
 * address the peer sees us at will do: its per-peer key IP, else our verified public IP, else, while
 * we know neither, the key IP of a verified stream to that peer (CVerifiedStreamKeyIPs). Never the
 * host-name fallback of GetPublicIP(), which is a LAN or loopback address behind NAT. 0: no key.
 */
inline std::uint32_t ClientUdpKeyIP(
	std::uint32_t perPeerKeyIP, std::uint32_t verifiedPublicIP, std::uint32_t streamKeyIP = 0)
{
	if (perPeerKeyIP != 0) {
		return perPeerKeyIP;
	}
	return verifiedPublicIP != 0 ? verifiedPublicIP : streamKeyIP;
}

/**
 * The key IP of each verified, obfuscated uTP or QUIC stream, by peer IPv4. A live stream keeps the
 * key it was verified with: if our IP has changed since, the peer can no longer reach the stream
 * anyway, and if it has not, that key is still right while we know no IP, as after a server
 * disconnect with Kad off. A peer sees us at one IP whatever its port, so one entry serves all its
 * streams; the newest pin wins.
 */
class CVerifiedStreamKeyIPs
{
public:
	//! False, and nothing to unpin, without both addresses.
	bool Pin(std::uint32_t peerIP, std::uint32_t keyIP)
	{
		if (peerIP == 0 || keyIP == 0) {
			return false;
		}
		Entry &entry = m_entries[peerIP];
		entry.keyIP = keyIP;
		++entry.streams;
		return true;
	}

	void Unpin(std::uint32_t peerIP)
	{
		const auto found = m_entries.find(peerIP);
		if (found != m_entries.end() && --found->second.streams == 0) {
			m_entries.erase(found);
		}
	}

	std::uint32_t Lookup(std::uint32_t peerIP) const
	{
		const auto found = m_entries.find(peerIP);
		return found != m_entries.end() ? found->second.keyIP : 0;
	}

private:
	struct Entry
	{
		std::uint32_t keyIP = 0;
		unsigned streams = 0;
	};
	std::map<std::uint32_t, Entry> m_entries;
};

/**
 * Whether a uTP frame must leave obfuscated. As the RC4 layer does on TCP, "require" holds for the
 * whole stream: a frame with no key IP, neither its stream's (CVerifiedStreamKeyIPs) nor ours, is
 * dropped, and the transport sends it again later, never plain. A QUIC datagram is never plain under
 * "require", with or without a key.
 */
inline bool TransportFrameRequiresObfuscation(bool encrypt, bool haveCryptTarget, bool cryptLayerRequired)
{
	return encrypt && haveCryptTarget && cryptLayerRequired;
}

/**
 * How a queued UDP packet leaves. Client obfuscation needs our IP in the key (ClientUdpKeyIP()), so an
 * ordinary packet falls back to plain without one. A packet that must be obfuscated (one carrying our
 * user hash) is dropped instead: the public IP can be lost between queueing and sending.
 */
inline EUdpSendForm DecideUdpSendForm(bool encrypt, bool requireObfuscation, bool kad, std::uint32_t keyIP)
{
	if (encrypt && (keyIP != 0 || kad)) {
		return EUdpSendForm::Obfuscated;
	}
	return requireObfuscation ? EUdpSendForm::Drop : EUdpSendForm::Plain;
}

/**
 * How a queued UDP packet to an IPv6 peer leaves. The ed2k key holds our own advertised IPv6
 * (@a haveKeyAddress: it is one the receiver can derive from our datagram's source), never an IPv4 or
 * zero, and Kad does not reach IPv6. Otherwise the same rules as DecideUdpSendForm(): an ordinary
 * packet goes plain without a key address, one that must be obfuscated is dropped.
 */
inline EUdpSendForm DecideUdpSendFormIPv6(bool encrypt, bool requireObfuscation, bool haveKeyAddress)
{
	return DecideUdpSendForm(encrypt, requireObfuscation, false, haveKeyAddress ? 1u : 0u);
}

/**
 * Whether a client packet may leave at all: always, unless "require obfuscation" holds and the
 * packet cannot be obfuscated, for want of the peer's hash, of the crypt layer, or of a key: the
 * IPv4 the peer sees us at (@a keyIP) or a keyable IPv6 of ours (@a canKeyIPv6). The rule
 * CMuleUDPSocket::TrySendClientPacket() applies, so a caller can ask before acting on a request
 * whose answer would be refused.
 */
inline bool ClientPacketSendable(bool requireObfuscation,
	bool hasTargetHash,
	bool cryptSupported,
	bool toIPv6,
	bool canKeyIPv6,
	std::uint32_t keyIP)
{
	if (!requireObfuscation) {
		return true;
	}
	const bool encrypt = hasTargetHash && cryptSupported;
	const EUdpSendForm form = toIPv6 ? DecideUdpSendFormIPv6(encrypt, true, canKeyIPv6)
					 : DecideUdpSendForm(encrypt, true, false, keyIP);
	return form == EUdpSendForm::Obfuscated;
}

/**
 * What one queued datagram to an IPv6 peer leaves as: its form, the address its key is made of, and
 * the source it is pinned to. Absent addresses mean none.
 */
struct UdpSendPlan
{
	EUdpSendForm form = EUdpSendForm::Plain;
	CNetworkAddress keyAddress;
	CNetworkAddress pinnedSource;
};

/**
 * The per-datagram choice for an IPv6 peer, over a snapshot of our advertised IPv6 @a ownIPv6.
 *
 * With a usable one (PeerAddressing::CanKeyEd2kUdpOnIPv6()) every datagram leaves from it, plain
 * ones too, as TCP does (OutboundIPv6Source()): the peer matches the source against the address it
 * recorded from our hello, and the kernel would otherwise pick a temporary one. An obfuscated one
 * is also keyed on it. Without one nothing is pinned and nothing can be keyed.
 */
inline UdpSendPlan DecideUdpSendPlanIPv6(
	bool encrypt, bool requireObfuscation, const CNetworkAddress &ownIPv6)
{
	const bool usable = PeerAddressing::CanKeyEd2kUdpOnIPv6(ownIPv6);
	UdpSendPlan plan;
	plan.form = DecideUdpSendFormIPv6(encrypt, requireObfuscation, usable);
	if (usable) {
		plan.pinnedSource = ownIPv6;
		if (plan.form == EUdpSendForm::Obfuscated) {
			plan.keyAddress = ownIPv6;
		}
	}
	return plan;
}

/**
 * Whether a server takes our datagram obfuscated the server way: the crypt layer is on, and the
 * server supports it and gave us its UDP key. CServerUDPSocket::SendPacket() asks the same.
 */
constexpr bool ServerWayUdpReady(
	bool cryptLayerUdpEnabled, std::uint32_t serverKeyUdp, bool serverSupportsObfuscationUdp) noexcept
{
	return cryptLayerUdpEnabled && serverKeyUdp != 0 && serverSupportsObfuscationUdp;
}

/**
 * Whether @a decide refuses @a facts only for want of the server's UDP key, so what it decides is
 * owed once the key is recovered. @a facts names the key serverKeyUdp.
 */
template <typename Facts, typename Decide> bool AwaitsServerKey(Facts facts, Decide decide)
{
	if (facts.serverKeyUdp != 0) {
		return false;
	}
	facts.serverKeyUdp = 1;
	return decide(facts);
}

struct ServerUdpKeyCandidates
{
	std::array<std::uint32_t, 2> keys{};
	std::size_t count = 0;
};

/**
 * The keys to try on an obfuscated datagram from a server, in order. The crypt ping challenge keys
 * only the status ping reply. Everything else the server sends while that reply is pending, such as
 * a source or search answer or a NAT callback, uses its UDP key.
 */
inline ServerUdpKeyCandidates ServerUdpReceiveKeys(
	bool cryptPingReplyPending, std::uint32_t challenge, std::uint32_t serverKeyUdp)
{
	ServerUdpKeyCandidates candidates;
	if (cryptPingReplyPending && challenge != 0) {
		candidates.keys[candidates.count++] = challenge;
	}
	if (serverKeyUdp != 0 && (candidates.count == 0 || candidates.keys[0] != serverKeyUdp)) {
		candidates.keys[candidates.count++] = serverKeyUdp;
	}
	return candidates;
}

/**
 * The result of the first key that decrypts, or bufLen when none does. decrypt(key) must return
 * bufLen and leave the buffer unchanged when it fails, as DecryptReceivedServer() does.
 */
template <typename Decrypt>
int DecryptWithServerUdpKeys(const ServerUdpKeyCandidates &candidates, int bufLen, Decrypt decrypt)
{
	for (std::size_t index = 0; index != candidates.count; ++index) {
		const int result = decrypt(candidates.keys[index]);
		if (result < bufLen) {
			return result;
		}
	}
	return bufLen;
}

//! The same for any list of keys, such as those of the cross-server requests still pending.
template <typename Keys, typename Decrypt>
int DecryptWithServerUdpKeys(const Keys &keys, int bufLen, Decrypt decrypt)
{
	for (const std::uint32_t key : keys) {
		const int result = decrypt(key);
		if (result < bufLen) {
			return result;
		}
	}
	return bufLen;
}

#endif // UDPOBFUSCATIONPOLICY_H
