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

#include "EncryptionRequirement.h"

using namespace muleunit;
using EncryptionRequirement::CryptSettingsForbidDial;
using EncryptionRequirement::MustRefusePlainConnection;

DECLARE_SIMPLE(EncryptionRequirement)

TEST(EncryptionRequirement, ObfuscatingTransportSatisfiesRequire)
{
	ASSERT_FALSE(MustRefusePlainConnection(false, true, false));
	ASSERT_FALSE(MustRefusePlainConnection(true, true, false));
}

TEST(EncryptionRequirement, PlainTransportIsRefused)
{
	ASSERT_TRUE(MustRefusePlainConnection(false, false, false));
}

TEST(EncryptionRequirement, TestConnectionIsExemptUnlessStrict)
{
	ASSERT_FALSE(MustRefusePlainConnection(false, false, true));
	ASSERT_TRUE(MustRefusePlainConnection(true, false, true));
}

namespace
{
EncryptionRequirement::DialFacts RequireFacts()
{
	EncryptionRequirement::DialFacts f;
	f.weSupport = true;
	f.weRequire = true;
	return f;
}
} // namespace

TEST(EncryptionRequirement, RequireRefusesPlainPeer)
{
	ASSERT_TRUE(CryptSettingsForbidDial(RequireFacts()));
}

TEST(EncryptionRequirement, RequireAllowsObfuscatingPeer)
{
	EncryptionRequirement::DialFacts f = RequireFacts();
	f.peerSupports = true;
	ASSERT_FALSE(CryptSettingsForbidDial(f));
}

TEST(EncryptionRequirement, UdpFirewallCheckIsExemptUnlessStrict)
{
	EncryptionRequirement::DialFacts f = RequireFacts();
	f.isUdpFirewallCheck = true;
	ASSERT_FALSE(CryptSettingsForbidDial(f));
	f.weRequireStrict = true;
	ASSERT_TRUE(CryptSettingsForbidDial(f));
}

TEST(EncryptionRequirement, PeerRequiringCryptNeedsOurSupport)
{
	EncryptionRequirement::DialFacts f;
	f.peerSupports = true;
	f.peerRequires = true;
	ASSERT_TRUE(CryptSettingsForbidDial(f));
	f.weSupport = true;
	ASSERT_FALSE(CryptSettingsForbidDial(f));
}

TEST(EncryptionRequirement, ConnectOptionsGiveThePeersCryptBits)
{
	using namespace EncryptionRequirement;
	// A Kad buddy offer: no options at all (Kad 1), the crypt layer, or the crypt layer required.
	ASSERT_TRUE(CryptSettingsForbidDial(WithPeerConnectOptions(RequireFacts(), 0)));
	ASSERT_FALSE(CryptSettingsForbidDial(WithPeerConnectOptions(RequireFacts(), kCryptSupported)));
	ASSERT_FALSE(CryptSettingsForbidDial(
		WithPeerConnectOptions(RequireFacts(), kCryptSupported | kCryptRequested | kCryptRequired)));
	// The NAT-T bits are not crypt bits.
	ASSERT_TRUE(CryptSettingsForbidDial(WithPeerConnectOptions(RequireFacts(), 0x80 | 0x40)));
	// Without "require", only a peer that requires the crypt layer we lack is out of reach.
	DialFacts plain;
	ASSERT_FALSE(CryptSettingsForbidDial(WithPeerConnectOptions(plain, 0)));
	ASSERT_TRUE(CryptSettingsForbidDial(WithPeerConnectOptions(plain, kCryptSupported | kCryptRequired)));
}

TEST(EncryptionRequirement, UnderRequireASourceNeedsTheCryptLayerAndAHash)
{
	using namespace EncryptionRequirement;
	DialFacts f = RequireFacts();
	// No crypt options, no hash, as a server's UDP source answer (0x9B) gives it.
	ASSERT_TRUE(SourceCryptRulesOut(f, false, false));
	// The crypt layer without a hash: the obfuscated dial needs the hash.
	f.peerSupports = true;
	ASSERT_TRUE(SourceCryptRulesOut(f, false, false));
	ASSERT_FALSE(SourceCryptRulesOut(f, true, false));
}

TEST(EncryptionRequirement, UnderRequireASourceACrossServerAnswerCanTellIsKept)
{
	using namespace EncryptionRequirement;
	// The 0xA7 brings its crypt options and hash, and comes only if it can obfuscate.
	ASSERT_FALSE(SourceCryptRulesOut(RequireFacts(), false, true));
}

TEST(EncryptionRequirement, WithoutRequireOnlyASourceThatRequiresUsIsOutOfReach)
{
	using namespace EncryptionRequirement;
	DialFacts plain;
	ASSERT_FALSE(SourceCryptRulesOut(plain, false, false));
	plain.peerSupports = true;
	plain.peerRequires = true;
	ASSERT_TRUE(SourceCryptRulesOut(plain, true, false));
	plain.weSupport = true;
	ASSERT_FALSE(SourceCryptRulesOut(plain, true, false));
	// It requires the crypt layer, and we have no hash to key the dial with.
	ASSERT_TRUE(SourceCryptRulesOut(plain, false, false));
}
