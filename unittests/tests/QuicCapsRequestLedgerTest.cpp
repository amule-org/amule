#include <muleunit/test.h>

#include <NetworkAddress.h>
#include <QuicCapsRequestLedger.h>

#include <array>

using namespace muleunit;
DECLARE_SIMPLE(QuicCapsRequestLedger)

namespace
{
std::array<uint8_t, 16> Bytes(uint8_t value)
{
	std::array<uint8_t, 16> result{};
	result.fill(value);
	return result;
}

CNetworkAddress Global6()
{
	const uint8_t bytes[16] = { 0x20, 0x01, 0x48, 0x60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	return CNetworkAddress::FromIPv6Bytes(bytes);
}

CNetworkAddress Mapped(uint32_t ip)
{
	uint8_t bytes[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0, 0, 0 };
	const auto octets = CNetworkAddress::FromIPv4NetworkOrder(ip).GetOctets();
	for (std::size_t i = 0; i < 4; ++i)
		bytes[12 + i] = octets[i];
	return CNetworkAddress::FromIPv6Bytes(bytes);
}
} // namespace

TEST(QuicCapsRequestLedger, ExactFieldsAndConsumeOnce)
{
	CQuicCapsRequestLedger ledger(2);
	ASSERT_TRUE(ledger.Add(Bytes(1), 0x01020304, 4662, Bytes(9), 100));
	ASSERT_TRUE(!ledger.Consume(Bytes(2), 0x01020304, 4662, Bytes(9), 101));
	ASSERT_TRUE(ledger.Consume(Bytes(1), 0x01020304, 4662, Bytes(8), 101));
	ASSERT_TRUE(!ledger.Consume(Bytes(1), 0x01020304, 4662, Bytes(9), 101));
}

TEST(QuicCapsRequestLedger, DuplicateAndExpiry)
{
	CQuicCapsRequestLedger ledger(2);
	ASSERT_TRUE(ledger.Add(Bytes(1), 1, 2, Bytes(3), 0));
	ASSERT_TRUE(!ledger.Add(Bytes(1), 1, 2, Bytes(3), 1));
	ASSERT_EQUALS(1, ledger.Size(1));
	ASSERT_TRUE(!ledger.Consume(Bytes(1), 1, 2, Bytes(3), 30000));
	ASSERT_EQUALS(0, ledger.Size(30000));
}

TEST(QuicCapsRequestLedger, BoundedOldestEvictionAndZeroCapacity)
{
	CQuicCapsRequestLedger ledger(2);
	ASSERT_TRUE(ledger.Add(Bytes(1), 1, 1, Bytes(1), 0));
	ASSERT_TRUE(ledger.Add(Bytes(2), 2, 2, Bytes(2), 0));
	ASSERT_TRUE(ledger.Add(Bytes(3), 3, 3, Bytes(3), 0));
	ASSERT_TRUE(!ledger.Consume(Bytes(1), 1, 1, Bytes(1), 1));
	ASSERT_TRUE(ledger.Consume(Bytes(2), 2, 2, Bytes(2), 1));
	CQuicCapsRequestLedger empty(0);
	ASSERT_TRUE(!empty.Add(Bytes(1), 1, 1, Bytes(1), 0));
	ASSERT_EQUALS(0, empty.Size(0));
}

TEST(QuicCapsRequestLedger, ANativeIPv6HasItsOwnEntry)
{
	CQuicCapsRequestLedger ledger(4);
	ASSERT_TRUE(ledger.Add(Bytes(1), Global6(), 4662, Bytes(9), 0));
	ASSERT_TRUE(ledger.Add(Bytes(1), 0x01020304u, 4662, Bytes(9), 0));
	ASSERT_TRUE(!ledger.Consume(Bytes(1), Global6(), 4663, Bytes(9), 1));
	ASSERT_TRUE(ledger.Consume(Bytes(1), Global6(), 4662, Bytes(9), 1));
	ASSERT_TRUE(!ledger.Consume(Bytes(1), Global6(), 4662, Bytes(9), 1));
	ASSERT_TRUE(ledger.Consume(Bytes(1), 0x01020304u, 4662, Bytes(9), 1));
}

TEST(QuicCapsRequestLedger, AMappedIPv6IsTheSameEntryAsItsIPv4)
{
	CQuicCapsRequestLedger ledger(4);
	ASSERT_TRUE(ledger.Add(Bytes(1), 0x01020304u, 4662, Bytes(9), 0));
	ASSERT_TRUE(!ledger.Add(Bytes(1), Mapped(0x01020304u), 4662, Bytes(9), 1));
	ASSERT_TRUE(ledger.Consume(Bytes(1), Mapped(0x01020304u), 4662, Bytes(9), 2));
}

TEST(QuicCapsRequestLedger, AnAbsentOrUnspecifiedAddressIsRejectedLikeZero)
{
	CQuicCapsRequestLedger ledger(4);
	ASSERT_TRUE(!ledger.Add(Bytes(1), CNetworkAddress::Absent(), 4662, Bytes(9), 0));
	ASSERT_TRUE(!ledger.Add(Bytes(1), CNetworkAddress::FromIPv4NetworkOrder(0), 4662, Bytes(9), 0));
	ASSERT_TRUE(!ledger.Add(Bytes(1), CNetworkAddress::AnyIPv6(), 4662, Bytes(9), 0));
	ASSERT_EQUALS(0, ledger.Size(0));
}
