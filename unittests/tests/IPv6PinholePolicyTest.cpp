// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include "IPv6PinholePolicy.h"

using namespace muleunit;

DECLARE_SIMPLE(IPv6PinholePolicy)

TEST(IPv6PinholePolicy, RequiresIPv6ListenerAndBackend)
{
	// Not gated on the gateway: a request made before discovery is recorded and replayed later.
	ASSERT_FALSE(ShouldRequestIPv6Pinhole(false, true));
	ASSERT_FALSE(ShouldRequestIPv6Pinhole(true, false));
	ASSERT_TRUE(ShouldRequestIPv6Pinhole(true, true));
}

TEST(IPv6PinholePolicy, RenewsAtOrInsideMargin)
{
	ASSERT_FALSE(ShouldRenewIPv6Pinhole(61, 60));
	ASSERT_TRUE(ShouldRenewIPv6Pinhole(60, 60));
	ASSERT_TRUE(ShouldRenewIPv6Pinhole(59, 60));
}

TEST(IPv6PinholePolicy, ReplacesWhenAddressChanges)
{
	ASSERT_FALSE(IsIPv6PinholeStale("2001:db8::1", "2001:db8::1"));
	ASSERT_TRUE(IsIPv6PinholeStale("2001:db8::2", "2001:db8::1"));
}

TEST(IPv6PinholePolicy, RetryDelayDoublesUpToTenMinutes)
{
	ASSERT_EQUALS(60U, IPv6PinholeRetryDelay(1, 3600));
	ASSERT_EQUALS(120U, IPv6PinholeRetryDelay(2, 3600));
	ASSERT_EQUALS(480U, IPv6PinholeRetryDelay(4, 3600));
	ASSERT_EQUALS(600U, IPv6PinholeRetryDelay(5, 3600));
	ASSERT_EQUALS(600U, IPv6PinholeRetryDelay(1000, 3600));
	// A lease shorter than two minutes still waits, but never past its half.
	ASSERT_EQUALS(30U, IPv6PinholeRetryDelay(1, 60));
}

TEST(IPv6PinholePolicy, GatewayChangeSettlesAfterQuiet)
{
	ASSERT_FALSE(IsGatewayChangeSettled(0, 60000));
	ASSERT_FALSE(IsGatewayChangeSettled(10000, 10000 + kGatewayEventQuietMs - 1));
	ASSERT_TRUE(IsGatewayChangeSettled(10000, 10000 + kGatewayEventQuietMs));
	// An event that lands after the clock was read is not settled.
	ASSERT_FALSE(IsGatewayChangeSettled(10001, 10000));
}

TEST(IPv6PinholePolicy, OnlyPortSharingVariablesCount)
{
	ASSERT_TRUE(IsGatewayPortSharingVariable("PortMappingNumberOfEntries"));
	ASSERT_TRUE(IsGatewayPortSharingVariable("FirewallEnabled"));
	ASSERT_TRUE(IsGatewayPortSharingVariable("InboundPinholeAllowed"));
	ASSERT_FALSE(IsGatewayPortSharingVariable("SystemUpdateID"));
	ASSERT_FALSE(IsGatewayPortSharingVariable("ExternalIPAddress"));
}

TEST(IPv6PinholePolicy, ProtocolsUseTheIANANumbers)
{
	// PCP's MAP opcode and IGD2's AddPinhole both carry these numbers.
	ASSERT_EQUALS(6, static_cast<int>(PinholeProtocol::TCP));
	ASSERT_EQUALS(17, static_cast<int>(PinholeProtocol::UDP));
	ASSERT_EQUALS(std::string("TCP"), std::string(PinholeProtocolName(PinholeProtocol::TCP)));
	ASSERT_EQUALS(std::string("UDP"), std::string(PinholeProtocolName(PinholeProtocol::UDP)));
}

TEST(IPv6PinholePolicy, OnlyTheTCPPinholeMattersToTheServerProbe)
{
	// The server dials the ed2k TCP port: a UDP pinhole opening must not spend a re-probe, and
	// losing one must not clear a proof that came over TCP.
	ASSERT_TRUE(IsServerProbedPinhole(static_cast<int>(PinholeProtocol::TCP)));
	ASSERT_FALSE(IsServerProbedPinhole(static_cast<int>(PinholeProtocol::UDP)));
}
