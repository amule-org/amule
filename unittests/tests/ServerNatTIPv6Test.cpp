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

#include "ServerNatTIPv6.h"

#include <array>

using namespace muleunit;
using namespace ServerNatTIPv6;

namespace
{
CNetworkAddress Parse(const std::array<std::uint8_t, 16> &bytes)
{
	return ParseGlobalIPv6(bytes.data());
}
} // namespace

DECLARE_SIMPLE(ServerNatTIPv6)

TEST(ServerNatTIPv6, AcceptsAGlobalUnicastAddressInNetworkOrder)
{
	const std::array<std::uint8_t, 16> bytes{
		{ 0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11 }
	};
	const CNetworkAddress address = Parse(bytes);
	ASSERT_TRUE(address.IsPresent());
	ASSERT_TRUE(address == CNetworkAddress::FromIPv6Bytes(bytes.data()));
	ASSERT_EQUALS(0, static_cast<int>(address.GetScopeId()));
}

TEST(ServerNatTIPv6, RefusesWhatIsNotAReachableGlobalAddress)
{
	std::array<std::uint8_t, 16> bytes{};
	ASSERT_TRUE(Parse(bytes).IsAbsent()); // all zero tag
	bytes[15] = 1;
	ASSERT_TRUE(Parse(bytes).IsAbsent()); // ::1
	bytes = { { 0xFD, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 } };
	ASSERT_TRUE(Parse(bytes).IsAbsent()); // unique local
	bytes = { { 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 } };
	ASSERT_TRUE(Parse(bytes).IsAbsent()); // link-local
	bytes = { { 0x20, 0x01, 0x0D, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 } };
	ASSERT_TRUE(Parse(bytes).IsAbsent()); // documentation
	ASSERT_TRUE(ParseGlobalIPv6(nullptr).IsAbsent());
}

TEST(ServerNatTIPv6, KeepaliveFlagLooksAtItsOwnBitOnly)
{
	ASSERT_TRUE(KeepaliveOverIPv6(0x01));
	ASSERT_FALSE(KeepaliveOverIPv6(0x02));
	ASSERT_TRUE(KeepaliveOverIPv6(0x03));
	ASSERT_FALSE(KeepaliveOverIPv6(0x00));
	ASSERT_TRUE(KeepaliveOverIPv6(0xFD | 0x01));
	ASSERT_FALSE(KeepaliveOverIPv6(0xFE));
}

TEST(ServerNatTIPv6, ObfuscatedFlagLooksAtItsOwnBitOnly)
{
	ASSERT_TRUE(ObfuscatedOverIPv6(0x02));
	ASSERT_FALSE(ObfuscatedOverIPv6(0x01));
	ASSERT_TRUE(ObfuscatedOverIPv6(0x03));
	ASSERT_FALSE(ObfuscatedOverIPv6(0x00));
	ASSERT_TRUE(ObfuscatedOverIPv6(0xFC | 0x02));
	ASSERT_FALSE(ObfuscatedOverIPv6(0xFD));
}

// The request goes obfuscated, so bit 0x04 alone offers nothing we can use.
TEST(ServerNatTIPv6, ACrossServerCallbackNeedsTheObfuscatedListenersToo)
{
	ASSERT_TRUE(ForeignCallbackOverIPv6(0x07));
	ASSERT_TRUE(ForeignCallbackOverIPv6(0x06));
	ASSERT_FALSE(ForeignCallbackOverIPv6(0x04));
	ASSERT_FALSE(ForeignCallbackOverIPv6(0x05));
	ASSERT_FALSE(ForeignCallbackOverIPv6(0x03));
	ASSERT_FALSE(ForeignCallbackOverIPv6(0x00));
}
