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

#include <muleunit/test.h>

#include "ClientIdChange.h"

using namespace muleunit;

DECLARE_SIMPLE(ClientIdChange)

namespace
{
// IPv4 in network order.
constexpr std::uint32_t kPeerIP = 0x0403020A;
constexpr std::uint32_t kOtherIP = 0x0503020B;
constexpr std::uint32_t kLowID = 12345;
constexpr std::uint16_t kServerPort = 4661;
} // namespace

TEST(ClientIdChange, ALowIDOnAServerWeKnowIsTaken)
{
	const SClientIdChange change = DecideClientIdChange(kLowID, kPeerIP, kServerPort);
	ASSERT_TRUE(change.takeID);
	ASSERT_EQUALS(kLowID, change.id);
	ASSERT_EQUALS(kServerPort, change.serverPort);
}

// Kept, the old ID would have the peer dialled, or asked for through the server it left.
TEST(ClientIdChange, ALowIDOnAServerWeDoNotKnowIsTakenToo)
{
	const SClientIdChange change = DecideClientIdChange(kLowID, kPeerIP, std::nullopt);
	ASSERT_TRUE(change.takeID);
	ASSERT_EQUALS(kLowID, change.id);
	ASSERT_EQUALS(std::uint16_t{ 0 }, change.serverPort);
}

TEST(ClientIdChange, AHighIDAtThePeersIPIsTakenInTheHybridForm)
{
	SClientIdChange change = DecideClientIdChange(kPeerIP, kPeerIP, kServerPort);
	ASSERT_TRUE(change.takeID);
	ASSERT_EQUALS(HybridIDOfIPv4(kPeerIP), change.id);
	ASSERT_EQUALS(kServerPort, change.serverPort);
	change = DecideClientIdChange(kPeerIP, kPeerIP, std::nullopt);
	ASSERT_TRUE(change.takeID);
	ASSERT_EQUALS(std::uint16_t{ 0 }, change.serverPort);
}

TEST(ClientIdChange, AHighIDAtAnotherIPChangesNothing)
{
	ASSERT_FALSE(DecideClientIdChange(kOtherIP, kPeerIP, kServerPort).takeID);
	ASSERT_FALSE(DecideClientIdChange(kOtherIP, kPeerIP, std::nullopt).takeID);
}
