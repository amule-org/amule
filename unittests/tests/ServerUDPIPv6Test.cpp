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

#include "ServerUDPIPv6.h"

using namespace muleunit;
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

TEST(ServerUDPIPv6, IPv6AnswerStoresNoKeysOrFlags)
{
	const StatusReplyEffects v6 = EffectsOfStatusReply(true);
	ASSERT_FALSE(v6.storesKeysAndFlags);
}

TEST(ServerUDPIPv6, IPv4AnswerKeepsItsEffects)
{
	const StatusReplyEffects v4 = EffectsOfStatusReply(false);
	ASSERT_TRUE(v4.storesKeysAndFlags);
}
