//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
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

#include "ClientSoftwareIdentity.h"

#include <muleunit/test.h>

using namespace muleunit;

DECLARE_SIMPLE(ClientSoftwareIdentity)

namespace
{

ClientSoftwareTraits Peer(int hashType)
{
	ClientSoftwareTraits traits;
	traits.hashType = hashType;
	traits.userName = "peer";
	return traits;
}

// A peer with an eMule user hash.
ClientSoftwareTraits EMulePeer(uint32 compatibleClient, uint8 muleVersion)
{
	ClientSoftwareTraits traits = Peer(SO_EMULE);
	traits.compatibleClient = compatibleClient;
	traits.muleVersion = muleVersion;
	return traits;
}

ClientSoftwareTraits HybridPeer(uint32 clientVersion)
{
	ClientSoftwareTraits traits = Peer(SO_UNKNOWN);
	traits.isHybrid = true;
	traits.clientVersion = clientVersion;
	return traits;
}

// The version a peer sends when its version byte is 0x99.
uint32 Packed(uint32 major, uint32 minor, uint32 update)
{
	return (major << 17) | (minor << 10) | (update << 7);
}

void AssertIdentity(const ClientSoftwareTraits &traits,
	int clientSoft,
	uint32 clientVersion,
	const char *softwareName,
	const char *versionString)
{
	const ClientSoftwareIdentity id = IdentifyClientSoftware(traits);
	ASSERT_EQUALS(clientSoft, int(id.clientSoft));
	ASSERT_EQUALS(clientVersion, id.clientVersion);
	ASSERT_EQUALS(wxString(softwareName), id.softwareName);
	ASSERT_EQUALS(wxString(versionString), id.versionString);
}

} // namespace

TEST(ClientSoftwareIdentity, WithoutAUserNameNothingIsNamed)
{
	ClientSoftwareTraits traits = EMulePeer(SO_EMULE, 0x24);
	traits.userName.clear();
	traits.clientVersion = 1234;
	AssertIdentity(traits, SO_UNKNOWN, 1234, "Unknown", "Unknown");
	ASSERT_EQUALS(wxString("Unknown"), IdentifyClientSoftware(traits).fullName);
}

TEST(ClientSoftwareIdentity, TheVersionByteHoldsTwoDecimalDigits)
{
	AssertIdentity(EMulePeer(SO_EMULE, 0x24), SO_EMULE, 24000, "eMule", "v0.24");
	AssertIdentity(EMulePeer(SO_AMULE, 0x60), SO_AMULE, 60000, "aMule", "1.x (based on eMule v0.60)");
	AssertIdentity(EMulePeer(SO_LPHANT, 0x24), SO_LPHANT, 24000, "lphant", "< v0.05");
}

TEST(ClientSoftwareIdentity, VersionByte0x99ReadsThePackedVersion)
{
	ClientSoftwareTraits traits = EMulePeer(SO_EMULE, 0x99);
	traits.clientVersion = Packed(0, 70, 1);
	AssertIdentity(traits, SO_EMULE, 70100, "eMule", "v0.70b");
	ASSERT_EQUALS(wxString("eMule v0.70b"), IdentifyClientSoftware(traits).fullName);
}

TEST(ClientSoftwareIdentity, WithoutAVersionByteThereIsNoVersion)
{
	ClientSoftwareTraits traits = EMulePeer(SO_EMULE, 0);
	traits.clientVersion = 1234;
	AssertIdentity(traits, SO_EMULE, 0, "eMule", "");
	ASSERT_EQUALS(wxString("eMule"), IdentifyClientSoftware(traits).fullName);
}

TEST(ClientSoftwareIdentity, XMuleThatClaimsToBeEMuleIsFoundByModOrUserName)
{
	ClientSoftwareTraits traits = EMulePeer(SO_EMULE, 0x24);
	traits.modVersion = "xMule 1.0";
	AssertIdentity(traits, SO_LXMULE, 24000, "xMule 1.0 (Fake eMule)", "v0.24");

	traits.modVersion.clear();
	traits.userName = "leech.xmule.org";
	AssertIdentity(traits, SO_LXMULE, 24000, "xMule (Fake eMule)", "v0.24");
}

TEST(ClientSoftwareIdentity, AnLXMuleAboveVersion0x26IsMarkedFake)
{
	AssertIdentity(EMulePeer(SO_LXMULE, 0x26), SO_LXMULE, 26000, "(l/x)Mule", "v0.26");
	AssertIdentity(
		EMulePeer(SO_LXMULE, 0x30), SO_LXMULE, 30000, "(l/x)Mule (Fake eMule version 0x30)", "v0.30");

	ClientSoftwareTraits traits = EMulePeer(SO_LXMULE, 0x99);
	traits.clientVersion = Packed(0, 70, 1);
	AssertIdentity(traits, SO_LXMULE, 70100, "(l/x)Mule", "v0.70.1");
}

TEST(ClientSoftwareIdentity, AnUnnamedCompatibleClientShowsItsValue)
{
	ClientSoftwareTraits traits = EMulePeer(0x7f, 0x24);
	AssertIdentity(traits, SO_COMPAT_UNK, 24000, "eMule Compatible(0x7f)", "v0.24");

	traits.isHybrid = true;
	AssertIdentity(traits, SO_EDONKEYHYBRID, 24000, "eDonkeyHybrid", "v0.24");

	traits.isMLDonkey = true;
	AssertIdentity(traits, SO_MLDONKEY, 24000, "Old MLDonkey", "v0.24");
}

TEST(ClientSoftwareIdentity, AHybridVersionIsReadByItsLength)
{
	AssertIdentity(HybridPeer(105010), SO_EDONKEYHYBRID, 51000, "eDonkeyHybrid", "v0.50.10");
	AssertIdentity(HybridPeer(10501), SO_EDONKEYHYBRID, 50100, "eDonkeyHybrid", "v0.50.1");
	AssertIdentity(HybridPeer(1051), SO_EDONKEYHYBRID, 51000, "eDonkeyHybrid", "v0.51");
	AssertIdentity(HybridPeer(501), SO_EDONKEYHYBRID, 50100, "eDonkeyHybrid", "v0.50.1");
	AssertIdentity(HybridPeer(50), SO_EDONKEYHYBRID, 50000, "eDonkeyHybrid", "v0.50");
}

TEST(ClientSoftwareIdentity, MLDonkeyIsFoundByHashOrFlag)
{
	ClientSoftwareTraits traits = Peer(SO_MLDONKEY);
	traits.clientVersion = 63;
	AssertIdentity(traits, SO_MLDONKEY, 63000, "Old MLDonkey", "v0.63");

	traits.hashType = SO_UNKNOWN;
	traits.isMLDonkey = true;
	AssertIdentity(traits, SO_MLDONKEY, 63000, "Old MLDonkey", "v0.63");
}

TEST(ClientSoftwareIdentity, TheOtherHashTypesAreOldEMuleAndEDonkey)
{
	ClientSoftwareTraits traits = Peer(SO_OLDEMULE);
	traits.clientVersion = 42;
	AssertIdentity(traits, SO_OLDEMULE, 42000, "eMule", "v0.42");

	traits = Peer(SO_UNKNOWN);
	traits.clientVersion = 105200;
	AssertIdentity(traits, SO_EDONKEY, 1052000, "eDonkey", "v10.52");
}

// An Italian core sends "Sconosciuto". Added to the name, it gave "Unknown Sconosciuto".
TEST(ClientSoftwareIdentity, AnUnknownRemotePeerIsNamedOnceInOurLanguage)
{
	const ClientSoftwareIdentity id = NameIdentifiedSoftware(SO_UNKNOWN, "", "Sconosciuto");
	ASSERT_EQUALS(wxString("Unknown"), id.softwareName);
	ASSERT_EQUALS(wxString("Unknown"), id.versionString);
	ASSERT_EQUALS(wxString("Unknown"), id.fullName);
}

TEST(ClientSoftwareIdentity, AKnownRemotePeerKeepsItsVersion)
{
	ClientSoftwareIdentity id = NameIdentifiedSoftware(SO_AMULE, "", "v2.3.1");
	ASSERT_EQUALS(wxString("aMule"), id.softwareName);
	ASSERT_EQUALS(wxString("v2.3.1"), id.versionString);
	ASSERT_EQUALS(wxString("aMule v2.3.1"), id.fullName);

	id = NameIdentifiedSoftware(SO_EMULE, "MyMod", "v0.50a");
	ASSERT_EQUALS(wxString("eMule"), id.softwareName);
	ASSERT_EQUALS(wxString("eMule (MyMod) v0.50a"), id.fullName);
}
