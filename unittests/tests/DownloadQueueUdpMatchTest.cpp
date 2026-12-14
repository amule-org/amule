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

// Which queued download source a UDP reply belongs to, decided by address and not by a 32-bit host.
//
// The reply handlers (OP_REASKACK, OP_QUEUEFULL, OP_FILENOTFOUND) used to find the asking source by
// the uint32 form of the datagram's address. An IPv6 source has none, so it was a 0, which matched
// any source whose own IPv4 was 0. The pure DownloadQueueUdpMatch::Matches() and AnswerSource
// decide it. AnswerSource also takes a reply from another port when only one source has that
// address.

#include <muleunit/test.h>

#include <DownloadQueue.h>

#include <cstdint>
#include <initializer_list>
#include <tuple>

using namespace muleunit;

DECLARE_SIMPLE(DownloadQueueUdpMatch)

namespace
{
const CNetworkAddress kV6 = CNetworkAddress::FromString("2001:db8::1");
const CNetworkAddress kOtherV6 = CNetworkAddress::FromString("2001:db8::2");
const CNetworkAddress kV4 = CNetworkAddress::FromIPv4NetworkOrder(0x0100000Au);      // 10.0.0.1
const CNetworkAddress kOtherV4 = CNetworkAddress::FromIPv4NetworkOrder(0x0200000Au); // 10.0.0.2
} // namespace

TEST(DownloadQueueUdpMatch, IPv6SourceMatchesItsClient)
{
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(kV6, 4672, kV6, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, kOtherV6, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, kV6, 4673));
}

TEST(DownloadQueueUdpMatch, IPv6SourceNeverMatchesAClientWithoutIPv6)
{
	// A client with no address at all, with 0.0.0.0, and with another IPv4: what a 0 used to match.
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, CNetworkAddress::Absent(), 4672));
	ASSERT_FALSE(
		DownloadQueueUdpMatch::Matches(kV6, 4672, CNetworkAddress::FromIPv4NetworkOrder(0), 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV6, 4672, kV4, 4672));
	// And the reverse: an IPv4 source never lands on an IPv6 client.
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV4, 4672, kV6, 4672));
}

TEST(DownloadQueueUdpMatch, AbsentOrUnspecifiedSourceMatchesNothing)
{
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::Absent(), 4672, CNetworkAddress::Absent(), 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::AnyIPv6(), 4672, CNetworkAddress::AnyIPv6(), 4672));
	const CNetworkAddress zero = CNetworkAddress::FromIPv4NetworkOrder(0);
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(zero, 4672, zero, 4672));
}

TEST(DownloadQueueUdpMatch, IPv4StillMatchesAsBefore)
{
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(kV4, 4672, kV4, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV4, 4672, kOtherV4, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(kV4, 4672, kV4, 4673));
	// The same value as the 32-bit overload builds it.
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(0x0100000Au), 4672, kV4, 4672));
	// The 32-bit overload's zero names nobody.
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(0), 4672, CNetworkAddress::Absent(), 4672));
}

TEST(DownloadQueueUdpMatch, MappedIPv4MatchesTheIPv4Client)
{
	const CNetworkAddress mapped = CNetworkAddress::FromString("::ffff:10.0.0.1");
	ASSERT_TRUE(mapped.IsIPv4Mapped());
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(mapped, 4672, kV4, 4672));
	ASSERT_TRUE(DownloadQueueUdpMatch::Matches(kV4, 4672, mapped, 4672));
	ASSERT_FALSE(DownloadQueueUdpMatch::Matches(mapped, 4672, kOtherV4, 4672));
}

namespace
{
constexpr int kFirst = 1;
constexpr int kSecond = 2;

const int *Pick(DownloadQueueUdpMatch::AnswerSource<const int> answer,
	std::initializer_list<std::tuple<const int *, CNetworkAddress, std::uint16_t>> sources)
{
	for (const auto &[client, address, port] : sources) {
		if (answer.Offer(client, address, port)) {
			break;
		}
	}
	return answer.Result();
}
} // namespace

TEST(DownloadQueueUdpMatch, AnswerFromTheHelloPortFindsItsSource)
{
	const DownloadQueueUdpMatch::AnswerSource<const int> answer(kV4, 4672, true);
	ASSERT_TRUE(Pick(answer, { { &kFirst, kV4, 4673 }, { &kSecond, kV4, 4672 } }) == &kSecond);
}

TEST(DownloadQueueUdpMatch, AnswerFromAnotherPortFindsTheOnlySourceAtThatAddress)
{
	// A NAT gave the answer a port of its own.
	const DownloadQueueUdpMatch::AnswerSource<const int> answer(kV4, 50000, true);
	ASSERT_TRUE(Pick(answer, { { &kFirst, kV4, 4672 }, { &kSecond, kOtherV4, 4672 } }) == &kFirst);
	const DownloadQueueUdpMatch::AnswerSource<const int> mapped(
		CNetworkAddress::FromString("::ffff:10.0.0.1"), 50000, true);
	ASSERT_TRUE(Pick(mapped, { { &kFirst, kV4, 4672 } }) == &kFirst);
	const DownloadQueueUdpMatch::AnswerSource<const int> v6(kV6, 50000, true);
	ASSERT_TRUE(Pick(v6, { { &kFirst, kV6, 4672 } }) == &kFirst);
}

TEST(DownloadQueueUdpMatch, AnswerFromAnotherPortOfASharedAddressFindsNone)
{
	const DownloadQueueUdpMatch::AnswerSource<const int> answer(kV4, 50000, true);
	ASSERT_TRUE(Pick(answer, { { &kFirst, kV4, 4672 }, { &kSecond, kV4, 4673 } }) == nullptr);
}

TEST(DownloadQueueUdpMatch, AnswerFromAnotherPortFindsNoneWhenTheCallerWantsThePort)
{
	const DownloadQueueUdpMatch::AnswerSource<const int> answer(kV4, 50000, false);
	ASSERT_TRUE(Pick(answer, { { &kFirst, kV4, 4672 } }) == nullptr);
	const DownloadQueueUdpMatch::AnswerSource<const int> exact(kV4, 4672, false);
	ASSERT_TRUE(Pick(exact, { { &kFirst, kV4, 4672 } }) == &kFirst);
}

TEST(DownloadQueueUdpMatch, AnswerFromNowhereFindsNone)
{
	const DownloadQueueUdpMatch::AnswerSource<const int> other(kOtherV4, 50000, true);
	ASSERT_TRUE(Pick(other, { { &kFirst, kV4, 4672 } }) == nullptr);
	const DownloadQueueUdpMatch::AnswerSource<const int> absent(CNetworkAddress::Absent(), 4672, true);
	ASSERT_TRUE(Pick(absent, { { &kFirst, CNetworkAddress::Absent(), 4672 } }) == nullptr);
	const CNetworkAddress zero = CNetworkAddress::FromIPv4NetworkOrder(0);
	const DownloadQueueUdpMatch::AnswerSource<const int> unspecified(zero, 50000, true);
	ASSERT_TRUE(Pick(unspecified, { { &kFirst, zero, 4672 } }) == nullptr);
}
