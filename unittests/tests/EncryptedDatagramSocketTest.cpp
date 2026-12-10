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

// The ed2k UDP key a receiver derives from the datagram source.
//
// CEncryptedDatagramSocket::DecryptReceivedClient() itself cannot be linked here: it needs the
// application (theApp, preferences, Kademlia, statistics). What it derives its key from is
// factored into PeerAddressing::BuildEd2kUdpKeyDataIPv4/IPv6(), which it calls for both families,
// and that is what is pinned below: known-answer layouts, which sources never yield a key, and a
// round trip through the production RC4 buffer and MD5 whose sender and receiver halves are
// written out here the way EncryptSendClient() and the ed2k try of the decrypt write them.

#include <muleunit/test.h>

#include <PeerAddressing.h>
#include <RC4Encrypt.h>
#include <common/MD5Sum.h>

#include <array>
#include <cstdint>
#include <vector>

using namespace muleunit;
using namespace PeerAddressing;

DECLARE_SIMPLE(EncryptedDatagramSocket)

namespace
{
// MAGICVALUE_UDP_SYNC_CLIENT 0x395F2EC1 as it is written to the wire: little-endian.
constexpr std::array<std::uint8_t, 4> kSyncClientOnWire = { 0xC1, 0x2E, 0x5F, 0x39 };

std::array<std::uint8_t, 16> UserHash()
{
	std::array<std::uint8_t, 16> hash{};
	for (std::size_t i = 0; i < hash.size(); ++i) {
		hash[i] = static_cast<std::uint8_t>(0x10 + i);
	}
	return hash;
}

// <marker><random key part 2><RC4: magic 4, pad length 1, payload>, as EncryptSendClient() builds an
// ed2k datagram with no padding. The marker has bit 0 set and is no protocol header byte.
std::vector<std::uint8_t> Encrypt(const std::uint8_t *keyData,
	std::size_t keyLen,
	const std::uint8_t *randomKeyPart,
	const std::vector<std::uint8_t> &payload)
{
	MD5Sum md5;
	md5.Calculate(keyData, keyLen);
	CRC4EncryptableBuffer cipher;
	cipher.SetKey(md5, true);
	std::vector<std::uint8_t> packet(8 + payload.size());
	packet[0] = 0x4D;
	packet[1] = randomKeyPart[0];
	packet[2] = randomKeyPart[1];
	cipher.RC4Crypt(kSyncClientOnWire.data(), packet.data() + 3, 4);
	const std::uint8_t padLen = 0;
	cipher.RC4Crypt(&padLen, packet.data() + 7, 1);
	if (!payload.empty()) {
		cipher.RC4Crypt(payload.data(), packet.data() + 8, static_cast<uint32>(payload.size()));
	}
	return packet;
}

// The ed2k try of the decrypt: the random part is read from the datagram, and the packet is
// accepted only when the first four decrypted bytes are the sync value.
template <std::size_t N>
bool Decrypt(const std::vector<std::uint8_t> &packet,
	const std::array<std::uint8_t, N> &keyData,
	std::vector<std::uint8_t> &out)
{
	MD5Sum md5;
	md5.Calculate(keyData.data(), keyData.size());
	CRC4EncryptableBuffer cipher;
	cipher.SetKey(md5, true);
	std::array<std::uint8_t, 4> magic{};
	cipher.RC4Crypt(packet.data() + 3, magic.data(), 4);
	if (magic != kSyncClientOnWire) {
		return false;
	}
	std::uint8_t padLen = 0;
	cipher.RC4Crypt(packet.data() + 7, &padLen, 1);
	out.assign(packet.size() - 8, 0);
	if (!out.empty()) {
		cipher.RC4Crypt(packet.data() + 8, out.data(), static_cast<uint32>(out.size()));
	}
	return true;
}

const std::uint8_t kRandom[2] = { 0xAB, 0xCD };
} // namespace

TEST(EncryptedDatagramSocket, IPv4KeyDataIsTheTwentyThreeByteLayout)
{
	const auto hash = UserHash();
	const auto key = BuildEd2kUdpKeyDataIPv4(hash.data(), 0x01020304u, kRandom);
	ASSERT_EQUALS(23u, static_cast<unsigned>(key.size()));
	for (std::size_t i = 0; i < 16; ++i) {
		ASSERT_EQUALS(unsigned(hash[i]), unsigned(key[i]));
	}
	// The address is a uint32 written little-endian, whatever the host: PokeUInt32().
	ASSERT_EQUALS(0x04u, unsigned(key[16]));
	ASSERT_EQUALS(0x03u, unsigned(key[17]));
	ASSERT_EQUALS(0x02u, unsigned(key[18]));
	ASSERT_EQUALS(0x01u, unsigned(key[19]));
	ASSERT_EQUALS(91u, unsigned(key[20]));
	ASSERT_EQUALS(0xABu, unsigned(key[21]));
	ASSERT_EQUALS(0xCDu, unsigned(key[22]));
}

TEST(EncryptedDatagramSocket, IPv6KeyDataIsTheThirtyFiveByteLayout)
{
	const auto hash = UserHash();
	const auto address = CNetworkAddress::FromString("2606:4700::1111");
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
	ASSERT_TRUE(BuildEd2kUdpKeyDataIPv6(hash.data(), address, kRandom, key));
	ASSERT_EQUALS(35u, static_cast<unsigned>(key.size()));
	for (std::size_t i = 0; i < 16; ++i) {
		ASSERT_EQUALS(unsigned(hash[i]), unsigned(key[i]));
	}
	// The sixteen address bytes in network order.
	const unsigned expected[16] = { 0x26, 0x06, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11 };
	for (std::size_t i = 0; i < 16; ++i) {
		ASSERT_EQUALS(expected[i], unsigned(key[16 + i]));
	}
	// The magic follows the address, at 32 and not 20; the random part is the last two bytes.
	ASSERT_EQUALS(91u, unsigned(key[32]));
	ASSERT_EQUALS(0xABu, unsigned(key[33]));
	ASSERT_EQUALS(0xCDu, unsigned(key[34]));
}

TEST(EncryptedDatagramSocket, NoKeyIsDerivedFromASourceNoSenderCouldHaveKeyedOn)
{
	const auto hash = UserHash();
	const char *const refused[] = { "fe80::1", // link-local
		"fe80::1%2",                       // link-local with a scope
		"2606:4700::1111%2",               // global, but scoped
		"::1",                             // loopback
		"fd00::1",                         // unique-local
		"ff02::1",                         // multicast
		"2001:db8::1",                     // documentation
		"::ffff:192.0.2.1",                // mapped IPv4 never takes the 35-byte layout
		"192.0.2.1",                       // plain IPv4 neither
		"::" };
	for (const char *text : refused) {
		const auto address = CNetworkAddress::FromString(text);
		ASSERT_TRUE(address.IsPresent());
		std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
		key.fill(0x5A);
		ASSERT_FALSE(BuildEd2kUdpKeyDataIPv6(hash.data(), address, kRandom, key));
		// Left untouched on refusal.
		for (const auto byte : key) {
			ASSERT_EQUALS(0x5Au, unsigned(byte));
		}
	}
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
	ASSERT_FALSE(BuildEd2kUdpKeyDataIPv6(hash.data(), CNetworkAddress::Absent(), kRandom, key));
}

TEST(EncryptedDatagramSocket, IPv4DatagramRoundTripsThroughTheTwentyThreeByteKey)
{
	const auto hash = UserHash();
	const std::vector<std::uint8_t> payload = { 0xE3, 0x90, 1, 2, 3, 4, 5 };
	const auto key = BuildEd2kUdpKeyDataIPv4(hash.data(), 0x0A0B0C0Du, kRandom);
	const auto packet = Encrypt(key.data(), key.size(), kRandom, payload);

	std::vector<std::uint8_t> out;
	ASSERT_TRUE(Decrypt(packet, key, out));
	ASSERT_TRUE(out == payload);

	// A different source address is a different key: junk, not a decrypt.
	const auto other = BuildEd2kUdpKeyDataIPv4(hash.data(), 0x0A0B0C0Eu, kRandom);
	ASSERT_FALSE(Decrypt(packet, other, out));
}

TEST(EncryptedDatagramSocket, IPv6DatagramDecryptsOnlyForTheSourceItWasKeyedOn)
{
	const auto hash = UserHash();
	const std::vector<std::uint8_t> payload = { 0xE3, 0x90, 9, 8, 7, 6, 5, 4, 3 };
	const auto sender = CNetworkAddress::FromString("2606:4700::1111");
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
	ASSERT_TRUE(BuildEd2kUdpKeyDataIPv6(hash.data(), sender, kRandom, key));
	const auto packet = Encrypt(key.data(), key.size(), kRandom, payload);

	std::vector<std::uint8_t> out;
	ASSERT_TRUE(Decrypt(packet, key, out));
	ASSERT_TRUE(out == payload);

	// Another global source derives another key and reads the datagram as junk.
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> otherKey{};
	ASSERT_TRUE(BuildEd2kUdpKeyDataIPv6(
		hash.data(), CNetworkAddress::FromString("2606:4700::1112"), kRandom, otherKey));
	ASSERT_FALSE(Decrypt(packet, otherKey, out));

	// The 23-byte key of the same peer is not the 35-byte one: the family chooses the layout.
	const auto ipv4Key = BuildEd2kUdpKeyDataIPv4(hash.data(), 0x26064700u, kRandom);
	ASSERT_FALSE(Decrypt(packet, ipv4Key, out));
}

TEST(EncryptedDatagramSocket, LinkLocalSourceYieldsNoKeyToDecryptWith)
{
	const auto hash = UserHash();
	// A link-local source cannot be keyed on, so there is nothing to decrypt with even when the
	// datagram was built for exactly that address.
	const auto linkLocal = CNetworkAddress::FromString("fe80::1");
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
	ASSERT_FALSE(BuildEd2kUdpKeyDataIPv6(hash.data(), linkLocal, kRandom, key));
	ASSERT_FALSE(SupportsEd2kUdpObfuscation(linkLocal));
}

TEST(EncryptedDatagramSocket, SupportedSourcesAreExactlyThoseWithAKey)
{
	const auto hash = UserHash();
	const char *const sources[] = { "192.0.2.1",
		"::ffff:192.0.2.1",
		"2606:4700::1111",
		"2001:db8::1",
		"fe80::1",
		"::1",
		"fd00::1",
		"0.0.0.0",
		"::ffff:0.0.0.0" };
	for (const char *text : sources) {
		const auto address = CNetworkAddress::FromString(text);
		std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
		const bool v6Key = BuildEd2kUdpKeyDataIPv6(hash.data(), address, kRandom, key);
		// An IPv4 key exists for whatever narrows to a non-zero IPv4, a 35-byte one only for a
		// global unicast IPv6, and the predicate says yes for exactly those.
		ASSERT_EQUALS(HasEd2kWireForm(address) || v6Key, SupportsEd2kUdpObfuscation(address));
	}
}

TEST(EncryptedDatagramSocket, TheSenderKeysOnItsOwnAddressTheReceiverOnTheSource)
{
	// The sender holds the TARGET's user hash and our own advertised IPv6; the receiver holds its own
	// hash (the same one) and the datagram's source. When the source is our advertised address the
	// two derive one key: that is what the source pinning of the next step guarantees.
	const auto targetHash = UserHash();
	const auto ownAddress = CNetworkAddress::FromString("2606:4700::1111");
	ASSERT_TRUE(CanKeyEd2kUdpOnIPv6(ownAddress));
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> sendKey{};
	ASSERT_TRUE(BuildEd2kUdpKeyDataIPv6(targetHash.data(), ownAddress, kRandom, sendKey));
	const std::vector<std::uint8_t> payload = { 0xE3, 0x90, 1, 2, 3, 4 };
	const auto packet = Encrypt(sendKey.data(), sendKey.size(), kRandom, payload);

	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> receiveKey{};
	ASSERT_TRUE(BuildEd2kUdpKeyDataIPv6(targetHash.data(), ownAddress, kRandom, receiveKey));
	std::vector<std::uint8_t> out;
	ASSERT_TRUE(Decrypt(packet, receiveKey, out));
	ASSERT_TRUE(out == payload);

	// A datagram that leaves from another address than the one it was keyed on is junk.
	std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> otherSource{};
	ASSERT_TRUE(BuildEd2kUdpKeyDataIPv6(
		targetHash.data(), CNetworkAddress::FromString("2606:4700::2222"), kRandom, otherSource));
	ASSERT_FALSE(Decrypt(packet, otherSource, out));
}

TEST(EncryptedDatagramSocket, OnlyAGlobalUnscopedIPv6CanKeyTheSendSide)
{
	ASSERT_TRUE(CanKeyEd2kUdpOnIPv6(CNetworkAddress::FromString("2606:4700::1111")));
	const char *const unusable[] = { "fe80::1",
		"fe80::1%2",
		"2606:4700::1111%2",
		"::1",
		"fd00::1",
		"ff02::1",
		"2001:db8::1",
		"::ffff:192.0.2.1",
		"192.0.2.1",
		"::",
		"0.0.0.0" };
	for (const char *text : unusable) {
		ASSERT_FALSE(CanKeyEd2kUdpOnIPv6(CNetworkAddress::FromString(text)));
	}
	// An absent address (no advertised IPv6) is no key address either.
	ASSERT_FALSE(CanKeyEd2kUdpOnIPv6(CNetworkAddress::Absent()));

	// And the predicate is exactly what the key builder accepts, so sender and receiver agree.
	const auto hash = UserHash();
	for (const char *text : unusable) {
		std::array<std::uint8_t, kEd2kUdpKeyIPv6Size> key{};
		const auto address = CNetworkAddress::FromString(text);
		ASSERT_FALSE(BuildEd2kUdpKeyDataIPv6(hash.data(), address, kRandom, key));
	}
}
