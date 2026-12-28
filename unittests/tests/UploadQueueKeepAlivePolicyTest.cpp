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
#include "UploadQueueKeepAlivePolicy.h"

using namespace muleunit;

DECLARE_SIMPLE(UploadQueueKeepAlivePolicy)

namespace
{

SUploadKeepAliveFacts BaseEligibleFacts()
{
	SUploadKeepAliveFacts facts;
	facts.hasLowId = true;
	facts.connected = true;
	facts.extProtocol = true;
	facts.inQueue = true;
	facts.queuePosition = 1;
	facts.hasDirectCallback = false;
	facts.onOurServer = false;
	facts.hasKadBuddyCallback = false;
	facts.hasCallableIPv6 = false;
	facts.hasHelloBuddy = true;
	facts.unaskedRankings = 0;
	return facts;
}

} // namespace

TEST(UploadQueueKeepAlivePolicy, BaseEligiblePeerPasses)
{
	ASSERT_TRUE(IsUploadKeepAliveEligible(BaseEligibleFacts()));
}

TEST(UploadQueueKeepAlivePolicy, ConnectionStatePrerequisites)
{
	SUploadKeepAliveFacts facts = BaseEligibleFacts();

	facts.hasLowId = false;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts = BaseEligibleFacts();
	facts.connected = false;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts = BaseEligibleFacts();
	facts.extProtocol = false;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts = BaseEligibleFacts();
	facts.inQueue = false;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));
}

TEST(UploadQueueKeepAlivePolicy, QueuePositionThreshold)
{
	SUploadKeepAliveFacts facts = BaseEligibleFacts();

	facts.queuePosition = 0;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts.queuePosition = kUploadKeepAliveMaxClients;
	ASSERT_TRUE(IsUploadKeepAliveEligible(facts));

	facts.queuePosition = kUploadKeepAliveMaxClients + 1;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));
}

TEST(UploadQueueKeepAlivePolicy, MaxPingsFloodLimit)
{
	SUploadKeepAliveFacts facts = BaseEligibleFacts();

	facts.unaskedRankings = 0;
	ASSERT_TRUE(IsUploadKeepAliveEligible(facts));

	facts.unaskedRankings = 1;
	ASSERT_TRUE(IsUploadKeepAliveEligible(facts));

	facts.unaskedRankings = 2;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts.unaskedRankings = 3;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));
}

TEST(UploadQueueKeepAlivePolicy, AlternativeCallbackRoutesPreclude)
{
	SUploadKeepAliveFacts facts = BaseEligibleFacts();

	facts.hasDirectCallback = true;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts = BaseEligibleFacts();
	facts.onOurServer = true;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts = BaseEligibleFacts();
	facts.hasKadBuddyCallback = true;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));

	facts = BaseEligibleFacts();
	facts.hasCallableIPv6 = true;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));
}

TEST(UploadQueueKeepAlivePolicy, RequiresHelloBuddy)
{
	SUploadKeepAliveFacts facts = BaseEligibleFacts();
	facts.hasHelloBuddy = false;
	ASSERT_FALSE(IsUploadKeepAliveEligible(facts));
}

TEST(UploadQueueKeepAlivePolicy, IsDueIntervalBoundary)
{
	ASSERT_FALSE(IsUploadKeepAliveDue(100, 100 + kUploadKeepAliveIntervalMs - 1));
	ASSERT_TRUE(IsUploadKeepAliveDue(100, 100 + kUploadKeepAliveIntervalMs));
	ASSERT_TRUE(IsUploadKeepAliveDue(100, 100 + kUploadKeepAliveIntervalMs + 5000));
	ASSERT_FALSE(IsUploadKeepAliveDue(100, 99));
}
