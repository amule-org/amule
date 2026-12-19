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
#include <QuicContext.h>
#include <FineTick.h>
#include <QuicCapabilityCache.h>
#include <NetworkAddress.h>

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

using namespace muleunit;
DECLARE_SIMPLE(QuicContext)

namespace
{
std::vector<uint8_t> Initial(uint8_t cid, size_t length = CQuicContext::kMinInitialDatagram)
{
	std::vector<uint8_t> packet = { 0xc0, 0x00, 0x00, 0x00, 0x01, 0x01, cid, 0x00 };
	packet.resize(length);
	return packet;
}

const CNetworkAddress kPeer = CNetworkAddress::FromString("192.0.2.1");
const std::array<uint8_t, 16> kPeerIdentity = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

CNetworkAddress PeerNumber(unsigned n)
{
	return CNetworkAddress::FromIPv4HostOrder(0xc6120000u + n);
}

std::vector<uint8_t> ShortPacket()
{
	return { 0x40, 0x01, 0x02 };
}

struct FakeConnection : IQuicConnection
{
	bool accepted = true;
	bool closed = false;
	bool closeCalled = false;
	bool *closeObserved = nullptr;
	unsigned calls = 0;

	bool ProcessDatagram(const uint8_t *, size_t, uint64_t) override
	{
		++calls;
		return accepted;
	}

	//! The two-step path's calls, in order: r(ead), m(ove), c(omplete), and o for the observer.
	std::string order;
	bool ReadDatagram(const uint8_t *, size_t, uint64_t) override
	{
		++calls;
		order += 'r';
		return accepted;
	}
	bool CompleteDatagram(uint64_t) override
	{
		order += 'c';
		return true;
	}

	EQuicReadProof proof = EQuicReadProof::None;
	EQuicReadProof LastReadProof() const override { return proof; }
	uint16_t movedTo = 0;
	void MoveTo(const CNetworkAddress &, uint16_t port) override
	{
		movedTo = port;
		order += 'm';
	}

	bool IsClosed() const override { return closed; }

	std::vector<std::string> issuedCids;
	bool OwnsConnectionId(const std::string &cid) const override
	{
		return std::find(issuedCids.begin(), issuedCids.end(), cid) != issuedCids.end();
	}
	std::string GetIssuedConnectionId() const override
	{
		return issuedCids.empty() ? std::string() : issuedCids.front();
	}

	unsigned ticks = 0;
	//! Same reason as closeObserved: a tick that closes this connection makes it fair game for
	//! CQuicContext::Tick()'s own EraseClosedConnections() before the caller gets to look, so
	//! the count has to be readable through something that outlives this object.
	unsigned *ticksObserved = nullptr;
	bool closeOnTick = false;
	void Tick(uint64_t) override
	{
		++ticks;
		if (ticksObserved != nullptr) {
			*ticksObserved = ticks;
		}
		if (closeOnTick) {
			closed = true;
		}
	}

	uint64_t nextExpiry = UINT64_MAX;
	uint64_t NextExpiryMs() const override { return nextExpiry; }

	const CUpDownClient *dialOwner = nullptr;
	bool IsDialFor(const CUpDownClient *owner) override { return owner != nullptr && owner == dialOwner; }

	void Close() override
	{
		closeCalled = true;
		if (closeObserved != nullptr) {
			*closeObserved = true;
		}
		closed = true;
	}
};

struct FakeFactory : IQuicConnectionFactory
{
	std::vector<FakeConnection *> created;
	std::unique_ptr<FakeConnection> next;
	unsigned calls = 0;
	bool alwaysCreate = false;
	CNetworkAddress lastAddress;
	uint16_t lastPort = 0;
	std::string lastCid;
	unsigned outboundCalls = 0;
	std::array<uint8_t, 16> lastExpectedIdentity{};
	EQuicInitialAddress validation = EQuicInitialAddress::Proven;
	unsigned validations = 0;

	EQuicInitialAddress ValidateInitialAddress(
		const uint8_t *, size_t, const CNetworkAddress &, uint16_t, uint64_t) override
	{
		++validations;
		return validation;
	}

	std::unique_ptr<IQuicConnection> CreateInbound(const uint8_t *,
		size_t,
		const CNetworkAddress &address,
		uint16_t port,
		const std::string &cid,
		uint64_t) override
	{
		++calls;
		lastAddress = address;
		lastPort = port;
		lastCid = cid;
		if (alwaysCreate && !next) {
			next = std::make_unique<FakeConnection>();
		}
		if (!next) {
			return nullptr;
		}
		created.push_back(next.get());
		return std::move(next);
	}

	std::unique_ptr<IQuicConnection> CreateOutbound(const CNetworkAddress &address,
		uint16_t port,
		const std::array<uint8_t, 16> &expectedIdentity,
		uint64_t) override
	{
		++outboundCalls;
		lastAddress = address;
		lastPort = port;
		lastExpectedIdentity = expectedIdentity;
		if (!next) {
			return nullptr;
		}
		created.push_back(next.get());
		return std::move(next);
	}
};
} // namespace

TEST(QuicContext, CapabilityPolicyOnlyAllowsCachedCompatiblePeers)
{
	CQuicCapabilityCache cache(8);
	const auto peer = kPeerIdentity;
	ASSERT_EQUALS((int)QuicCapabilityState::Unknown, (int)cache.Lookup(peer, 0).state);
	cache.Remember(peer, 0, 1, 1000);
	ASSERT_EQUALS((int)QuicCapabilityState::Incompatible, (int)cache.Lookup(peer, 1).state);
	cache.Remember(peer, QuicNatt::EAQC_CAP_QUIC, 2, 1000);
	ASSERT_EQUALS((int)QuicCapabilityState::Compatible, (int)cache.Lookup(peer, 2).state);
	cache.RememberFailure(peer, 3, 1000);
	ASSERT_EQUALS((int)QuicCapabilityState::Cooldown, (int)cache.Lookup(peer, 3).state);
}

TEST(QuicContext, CapabilityProbeExpiresAndReturnsToUnknown)
{
	CQuicCapabilityCache cache(8);
	cache.Remember(kPeerIdentity, QuicNatt::EAQC_CAP_QUIC, 10, 5);
	ASSERT_EQUALS((int)QuicCapabilityState::Compatible, (int)cache.Lookup(kPeerIdentity, 14).state);
	ASSERT_EQUALS((int)QuicCapabilityState::Unknown, (int)cache.Lookup(kPeerIdentity, 15).state);
}

TEST(QuicContext, OutboundDialCreatesOwnedConnection)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);

	ASSERT_TRUE(context.Dial(kPeer, 4672, kPeerIdentity, 0));
	ASSERT_EQUALS(1u, factory.outboundCalls);
	ASSERT_TRUE(factory.lastAddress == kPeer);
	ASSERT_EQUALS(4672u, factory.lastPort);
	for (size_t i = 0; i < kPeerIdentity.size(); ++i) {
		ASSERT_EQUALS((int)kPeerIdentity[i], (int)factory.lastExpectedIdentity[i]);
	}
	ASSERT_EQUALS(1u, context.ConnectionCount());
}

TEST(QuicContext, ADialTellsTheObserverWhomItDialsBeforeItsInitial)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	unsigned observed = 0;
	unsigned outboundCallsBefore = 1;
	CNetworkAddress observedAddress;
	uint16_t observedPort = 0;
	std::array<uint8_t, 16> observedPeer{};
	context.SetDialObserver([&](const CNetworkAddress &address,
					uint16_t port,
					const std::array<uint8_t, 16> &peer,
					uint64_t) {
		++observed;
		outboundCallsBefore = factory.outboundCalls;
		observedAddress = address;
		observedPort = port;
		observedPeer = peer;
	});

	ASSERT_TRUE(context.Dial(kPeer, 4672, kPeerIdentity, 0));
	ASSERT_EQUALS(1u, observed);
	// The connection sends its Initial when it is created.
	ASSERT_EQUALS(0u, outboundCallsBefore);
	ASSERT_TRUE(observedAddress == kPeer);
	ASSERT_EQUALS(4672u, observedPort);
	ASSERT_TRUE(observedPeer == kPeerIdentity);
}

TEST(QuicContext, HasDialForOnlyWhileTheOwnersConnectionIsOpen)
{
	const auto *owner = reinterpret_cast<const CUpDownClient *>(static_cast<uintptr_t>(1));
	const auto *other = reinterpret_cast<const CUpDownClient *>(static_cast<uintptr_t>(2));
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	factory.next->dialOwner = owner;
	CQuicContext context(&factory);
	ASSERT_FALSE(context.HasDialFor(owner));

	ASSERT_TRUE(context.Dial(kPeer, 4672, kPeerIdentity, 0));
	ASSERT_TRUE(context.HasDialFor(owner));
	ASSERT_FALSE(context.HasDialFor(other));

	// Closed, not yet erased by Tick().
	factory.created.front()->closed = true;
	ASSERT_EQUALS(1u, context.ConnectionCount());
	ASSERT_FALSE(context.HasDialFor(owner));
}

TEST(QuicContext, DeclinesUntilConnectionOwnerExists)
{
	CQuicContext context;
	auto payload = Initial(0x11);
	ASSERT_TRUE(!context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 0));
}

TEST(QuicContext, EmptyDatagramIsAlsoFailClosed)
{
	CQuicContext context;
	ASSERT_TRUE(!context.ProcessDatagram(nullptr, 0, CNetworkAddress(), 0, 0));
}

TEST(QuicContext, UnknownNonInitialDoesNotCreateConnection)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto payload = ShortPacket();
	ASSERT_TRUE(!context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(0u, factory.calls);
}

TEST(QuicContext, InitialCreatesOwnedConnection)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto payload = Initial(0x22);
	ASSERT_TRUE(context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(1u, factory.calls);
	ASSERT_TRUE(factory.lastAddress == kPeer);
	ASSERT_EQUALS(4662u, factory.lastPort);
	ASSERT_EQUALS(1u, factory.created[0]->calls);
}

TEST(QuicContext, AnInitialTheGateRefusesCostsNoRetryAndNoState)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	bool admit = false;
	unsigned asked = 0;
	context.SetInboundGate([&](const CNetworkAddress &address, uint16_t port) {
		++asked;
		return admit && address == kPeer && port == 4662;
	});
	auto payload = Initial(0x22);
	ASSERT_FALSE(context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(1u, asked);
	ASSERT_EQUALS(0u, factory.validations);
	ASSERT_EQUALS(0u, factory.calls);
	ASSERT_EQUALS(static_cast<size_t>(0), context.ConnectionCount());
	// A resend of the same Initial is judged again, so it gets in once a rendezvous names the sender.
	admit = true;
	ASSERT_TRUE(context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 1000));
	ASSERT_EQUALS(1u, factory.calls);
	// The gate is asked only for a new connection.
	admit = false;
	auto packet = ShortPacket();
	ASSERT_TRUE(context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 2000));
	ASSERT_EQUALS(2u, asked);
}

TEST(QuicContext, SubsequentPacketRoutesToOwnedEndpoint)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto initial = Initial(0x33);
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
	auto packet = ShortPacket();
	ASSERT_TRUE(context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(1u, factory.calls);
	ASSERT_EQUALS(2u, factory.created[0]->calls);
}

TEST(QuicContext, DuplicateInitialDoesNotReplaceOwnedConnection)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto initial = Initial(0x44);
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
	factory.next = std::make_unique<FakeConnection>();
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(1u, factory.calls);
	ASSERT_EQUALS(2u, factory.created[0]->calls);
}

TEST(QuicContext, AmbiguousNonInitialFromSharedEndpointIsRefused)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto first = Initial(0x45);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	factory.next = std::make_unique<FakeConnection>();
	auto second = Initial(0x46);
	ASSERT_TRUE(context.ProcessDatagram(
		second.data(), second.size(), kPeer, 4662, CQuicContext::kNewConnectionIntervalMs));
	auto packet = ShortPacket();
	ASSERT_TRUE(!context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(2u, factory.calls);
	ASSERT_EQUALS(1u, factory.created[0]->calls);
	ASSERT_EQUALS(1u, factory.created[1]->calls);
}

TEST(QuicContext, NonInitialRoutesByCidWhenConnectionsExposeOne)
{
	FakeFactory factory;
	auto first = std::make_unique<FakeConnection>();
	first->issuedCids = { std::string("\x01", 1) };
	factory.next = std::move(first);
	CQuicContext context(&factory);
	auto firstInitial = Initial(0x51);
	ASSERT_TRUE(context.ProcessDatagram(firstInitial.data(), firstInitial.size(), kPeer, 4662, 0));

	auto second = std::make_unique<FakeConnection>();
	second->issuedCids = { std::string("\x02", 1) };
	factory.next = std::move(second);
	auto secondInitial = Initial(0x52);
	ASSERT_TRUE(context.ProcessDatagram(secondInitial.data(),
		secondInitial.size(),
		kPeer,
		4662,
		CQuicContext::kNewConnectionIntervalMs));

	// Short header: flags, then the DCID this context must match against each connection's
	// own issued CID -- not "the sole connection at this endpoint", since there are two.
	std::vector<uint8_t> packet = { 0x40, 0x02, 0x99 };
	ASSERT_TRUE(context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(2u, factory.calls);
	ASSERT_EQUALS(1u, factory.created[0]->calls);
	ASSERT_EQUALS(2u, factory.created[1]->calls);
}

// A non-Initial packet is not necessarily a short header -- a Handshake packet is a long header
// too, with its CID at a different offset and an explicit length byte (RFC 9000 section 17.2),
// unlike a short header's. Reading it at the short header's offset 1 would read into the version
// field instead and never match, falling back to endpoint routing, which this test's two
// connections at one endpoint make ambiguous.
TEST(QuicContext, NonInitialLongHeaderRoutesByCidWhenConnectionsExposeOne)
{
	FakeFactory factory;
	auto first = std::make_unique<FakeConnection>();
	first->issuedCids = { std::string("\x01", 1) };
	factory.next = std::move(first);
	CQuicContext context(&factory);
	auto firstInitial = Initial(0x53);
	ASSERT_TRUE(context.ProcessDatagram(firstInitial.data(), firstInitial.size(), kPeer, 4662, 0));

	auto second = std::make_unique<FakeConnection>();
	second->issuedCids = { std::string("\x02", 1) };
	factory.next = std::move(second);
	auto secondInitial = Initial(0x54);
	ASSERT_TRUE(context.ProcessDatagram(secondInitial.data(),
		secondInitial.size(),
		kPeer,
		4662,
		CQuicContext::kNewConnectionIntervalMs));

	// Long header: flags (bit 0x80 set), a 4-byte version, a DCID length byte, then the DCID
	// itself -- the offset this fix actually reads from.
	std::vector<uint8_t> packet = { 0xE0, 0x00, 0x00, 0x00, 0x01, 0x01, 0x02 };
	ASSERT_TRUE(context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(2u, factory.calls);
	ASSERT_EQUALS(1u, factory.created[0]->calls);
	ASSERT_EQUALS(2u, factory.created[1]->calls);
}

TEST(QuicContext, ConnectionFailureRemovesOwnership)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto initial = Initial(0x55);
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
	factory.created[0]->accepted = false;
	auto packet = ShortPacket();
	ASSERT_TRUE(!context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 0));
	factory.next = std::make_unique<FakeConnection>();
	ASSERT_TRUE(context.ProcessDatagram(
		initial.data(), initial.size(), kPeer, 4662, CQuicContext::kNewConnectionIntervalMs));
	ASSERT_EQUALS(2u, factory.calls);
}

TEST(QuicContext, TickServicesEveryLiveConnectionAndErasesClosedOnes)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	CQuicContext context(&factory);
	auto first = Initial(0x70);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));

	factory.next = std::make_unique<FakeConnection>();
	auto second = Initial(0x71);
	ASSERT_TRUE(context.ProcessDatagram(
		second.data(), second.size(), kPeer, 4662, CQuicContext::kNewConnectionIntervalMs));

	// factory.created[1] does not survive this Tick(): closeOnTick makes it IsClosed(), and
	// CQuicContext::Tick() erases (destroys) closed connections in the same call. Read its tick
	// count through ticksObserved, which outlives it, not through the now-dangling pointer.
	unsigned secondTicks = 0;
	factory.created[1]->closeOnTick = true;
	factory.created[1]->ticksObserved = &secondTicks;
	context.Tick(123);

	ASSERT_EQUALS(1u, factory.created[0]->ticks);
	ASSERT_EQUALS(1u, secondTicks);
	ASSERT_EQUALS(1u, context.ConnectionCount());
}

TEST(QuicContext, NextExpiryIsTheEarliestDeadlineOfTheOpenConnections)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	ASSERT_EQUALS(UINT64_MAX, context.NextExpiryMs());

	factory.next = std::make_unique<FakeConnection>();
	auto first = Initial(0x72);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	factory.next = std::make_unique<FakeConnection>();
	auto second = Initial(0x73);
	ASSERT_TRUE(context.ProcessDatagram(
		second.data(), second.size(), kPeer, 4662, CQuicContext::kNewConnectionIntervalMs));
	factory.created[0]->nextExpiry = 500;
	factory.created[1]->nextExpiry = 200;
	ASSERT_EQUALS(200u, context.NextExpiryMs());

	// Closed but not yet erased: its timers will never be serviced again.
	factory.created[1]->closed = true;
	ASSERT_EQUALS(500u, context.NextExpiryMs());
}

TEST(QuicContext, FineTickStartsOnlyForADeadlineWithinOneCoreTick)
{
	CFineTick tick(300);
	ASSERT_TRUE(tick.Update(UINT64_MAX, 1000) == CFineTick::EAction::None);
	ASSERT_TRUE(tick.Update(1301, 1000) == CFineTick::EAction::None);
	ASSERT_TRUE(!tick.IsRunning());
	ASSERT_TRUE(tick.Update(1300, 1000) == CFineTick::EAction::Start);
	ASSERT_TRUE(tick.IsRunning());
}

TEST(QuicContext, FineTickTreatsAPastDeadlineAsDue)
{
	CFineTick tick(300);
	ASSERT_TRUE(tick.Update(0, 1000) == CFineTick::EAction::Start);
}

TEST(QuicContext, FineTickStartsOnceWhileDeadlinesKeepComing)
{
	CFineTick tick(300);
	ASSERT_TRUE(tick.Update(1005, 1000) == CFineTick::EAction::Start);
	for (uint64_t now = 1005; now < 3000; now += 5) {
		ASSERT_TRUE(tick.Update(now + 25, now) == CFineTick::EAction::None);
	}
	ASSERT_TRUE(tick.IsRunning());
}

TEST(QuicContext, FineTickStopsOneCoreTickAfterTheLastDeadline)
{
	CFineTick tick(300);
	ASSERT_TRUE(tick.Update(1005, 1000) == CFineTick::EAction::Start);
	// A connection that went idle: its next deadline is its idle timeout.
	ASSERT_TRUE(tick.Update(31000, 1100) == CFineTick::EAction::None);
	ASSERT_TRUE(tick.Update(31000, 1299) == CFineTick::EAction::None);
	ASSERT_TRUE(tick.Update(31000, 1300) == CFineTick::EAction::Stop);
	ASSERT_TRUE(!tick.IsRunning());
	ASSERT_TRUE(tick.Update(31000, 1400) == CFineTick::EAction::None);
	ASSERT_TRUE(tick.Update(1405, 1400) == CFineTick::EAction::Start);
}

TEST(QuicContext, FineTickRetriesAFailedStartOnlyAfterOneCoreTick)
{
	CFineTick tick(300);
	ASSERT_TRUE(tick.Update(1005, 1000) == CFineTick::EAction::Start);
	tick.StartFailed(1000);
	ASSERT_TRUE(!tick.IsRunning());
	// Each datagram asks again; a failing thread creation must not be retried for every one.
	ASSERT_TRUE(tick.Update(1010, 1005) == CFineTick::EAction::None);
	ASSERT_TRUE(tick.Update(1300, 1299) == CFineTick::EAction::None);
	ASSERT_TRUE(tick.Update(1305, 1300) == CFineTick::EAction::Start);
}

TEST(QuicContext, DestructionClosesOwnedConnections)
{
	FakeFactory factory;
	factory.next = std::make_unique<FakeConnection>();
	bool closeObserved = false;
	{
		CQuicContext context(&factory);
		auto initial = Initial(0x66);
		ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
		factory.created[0]->closeObserved = &closeObserved;
		ASSERT_TRUE(!factory.created[0]->closeCalled);
	}
	ASSERT_TRUE(closeObserved);
}

TEST(QuicContext, UndersizedInitialIsNotAdmitted)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto payload = Initial(0x70, CQuicContext::kMinInitialDatagram - 1);
	ASSERT_TRUE(!context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(0u, factory.calls);
}

TEST(QuicContext, NewConnectionsFromOneScopeAreRateLimited)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto first = Initial(0x71);
	auto second = Initial(0x72);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	ASSERT_TRUE(!context.ProcessDatagram(
		second.data(), second.size(), kPeer, 4663, CQuicContext::kNewConnectionIntervalMs - 1));
	ASSERT_TRUE(context.ProcessDatagram(
		second.data(), second.size(), kPeer, 4663, CQuicContext::kNewConnectionIntervalMs));
	ASSERT_EQUALS(2u, factory.calls);
}

TEST(QuicContext, AnsweredInitialOpensNothingAndCostsNoRateBudget)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	factory.validation = EQuicInitialAddress::Answered;
	CQuicContext context(&factory);
	auto first = Initial(0x80);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(0u, factory.calls);
	ASSERT_EQUALS(0u, context.ConnectionCount());

	factory.validation = EQuicInitialAddress::Proven;
	auto retried = Initial(0x81);
	ASSERT_TRUE(context.ProcessDatagram(retried.data(), retried.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(1u, factory.calls);
	ASSERT_TRUE(factory.lastCid == std::string(1, '\x81'));
	ASSERT_EQUALS(1u, context.ConnectionCount());
}

TEST(QuicContext, RefusedAddressDropsTheInitial)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	factory.validation = EQuicInitialAddress::Refused;
	CQuicContext context(&factory);
	auto initial = Initial(0x82);
	ASSERT_TRUE(!context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
	ASSERT_EQUALS(1u, factory.validations);
	ASSERT_EQUALS(0u, factory.calls);
}

TEST(QuicContext, ExistingConnectionIsNotValidatedAgain)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto initial = Initial(0x83);
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 0));
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), kPeer, 4662, 1));
	ASSERT_EQUALS(1u, factory.validations);
	ASSERT_EQUALS(2u, factory.created[0]->calls);
}

TEST(QuicContext, RefusedCreationStillCountsAgainstRateLimit)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	auto payload = Initial(0x73);
	ASSERT_TRUE(!context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 0));
	factory.next = std::make_unique<FakeConnection>();
	ASSERT_TRUE(!context.ProcessDatagram(payload.data(), payload.size(), kPeer, 4662, 1));
	ASSERT_EQUALS(1u, factory.calls);
}

TEST(QuicContext, CapsConnectionsPerScope)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	uint64_t now = 0;
	for (unsigned i = 0; i < CQuicContext::kMaxConnectionsPerScope; ++i) {
		auto payload = Initial(static_cast<uint8_t>(i + 1));
		ASSERT_TRUE(context.ProcessDatagram(
			payload.data(), payload.size(), kPeer, static_cast<uint16_t>(1000 + i), now));
		now += CQuicContext::kNewConnectionIntervalMs;
	}
	auto extra = Initial(0xfe);
	ASSERT_TRUE(!context.ProcessDatagram(extra.data(), extra.size(), kPeer, 2000, now));
	ASSERT_EQUALS(CQuicContext::kMaxConnectionsPerScope, factory.calls);
	// No Retry for an Initial that could not open a connection anyway.
	ASSERT_EQUALS(CQuicContext::kMaxConnectionsPerScope, factory.validations);
}

TEST(QuicContext, CapsTotalConnections)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto payload = Initial(0x74);
	for (unsigned i = 0; i < CQuicContext::kMaxConnections; ++i) {
		ASSERT_TRUE(
			context.ProcessDatagram(payload.data(), payload.size(), PeerNumber(i + 1), 4662, 0));
	}
	ASSERT_TRUE(!context.ProcessDatagram(
		payload.data(), payload.size(), PeerNumber(CQuicContext::kMaxConnections + 1), 4662, 0));
	ASSERT_EQUALS(CQuicContext::kMaxConnections, context.ConnectionCount());
	ASSERT_EQUALS(CQuicContext::kMaxConnections, factory.validations);
}

TEST(QuicContext, ClosedConnectionsReleaseCapacity)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto payload = Initial(0x75);
	for (unsigned i = 0; i < CQuicContext::kMaxConnections; ++i) {
		ASSERT_TRUE(
			context.ProcessDatagram(payload.data(), payload.size(), PeerNumber(i + 1), 4662, 0));
	}
	factory.created[0]->closed = true;
	ASSERT_TRUE(context.ProcessDatagram(
		payload.data(), payload.size(), PeerNumber(CQuicContext::kMaxConnections + 1), 4662, 0));
	ASSERT_EQUALS(CQuicContext::kMaxConnections, context.ConnectionCount());
}

TEST(QuicContext, IPv6PeerIsKeyedByItsOwnAddress)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	const CNetworkAddress peer = CNetworkAddress::FromString("2001:db8::1");
	auto initial = Initial(0x76);
	ASSERT_TRUE(context.ProcessDatagram(initial.data(), initial.size(), peer, 4662, 0));
	ASSERT_TRUE(factory.lastAddress == peer);
	auto packet = ShortPacket();
	ASSERT_TRUE(context.ProcessDatagram(packet.data(), packet.size(), peer, 4662, 1));
	ASSERT_TRUE(!context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 1));
	ASSERT_EQUALS(2u, factory.created[0]->calls);
}

TEST(QuicContext, InitialWithServerIssuedDcidRoutesToExistingConnection)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto first = Initial(0x77);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	factory.created[0]->issuedCids.push_back(std::string(1, '\x78'));
	auto second = Initial(0x78);
	ASSERT_TRUE(context.ProcessDatagram(second.data(), second.size(), kPeer, 4662, 1));
	ASSERT_EQUALS(1u, factory.calls);
	ASSERT_EQUALS(2u, factory.created[0]->calls);
	ASSERT_EQUALS(1u, context.ConnectionCount());
	auto packet = ShortPacket();
	ASSERT_TRUE(context.ProcessDatagram(packet.data(), packet.size(), kPeer, 4662, 2));
	ASSERT_EQUALS(3u, factory.created[0]->calls);
}

TEST(QuicContext, InitialWithForeignDcidIsNotRoutedToEndpointConnection)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto first = Initial(0x79);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	factory.created[0]->issuedCids.push_back(std::string(1, '\x7a'));
	auto foreign = Initial(0x7b);
	ASSERT_TRUE(context.ProcessDatagram(
		foreign.data(), foreign.size(), kPeer, 4662, CQuicContext::kNewConnectionIntervalMs));
	ASSERT_EQUALS(2u, factory.calls);
	ASSERT_EQUALS(1u, factory.created[0]->calls);
}

TEST(QuicContext, IssuedDcidFromAnotherEndpointIsNotRouted)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto first = Initial(0x7c);
	ASSERT_TRUE(context.ProcessDatagram(first.data(), first.size(), kPeer, 4662, 0));
	factory.created[0]->issuedCids.push_back(std::string(1, '\x7d'));
	auto second = Initial(0x7d);
	ASSERT_TRUE(context.ProcessDatagram(second.data(), second.size(), PeerNumber(1), 4662, 0));
	ASSERT_EQUALS(2u, factory.calls);
	ASSERT_EQUALS(1u, factory.created[0]->calls);
}

TEST(QuicContext, FullTableRefusesOutboundBeforeCreatingHandshake)
{
	FakeFactory factory;
	factory.alwaysCreate = true;
	CQuicContext context(&factory);
	auto payload = Initial(0x75);
	for (unsigned i = 0; i < CQuicContext::kMaxConnections; ++i) {
		ASSERT_TRUE(
			context.ProcessDatagram(payload.data(), payload.size(), PeerNumber(i + 1), 4662, 0));
	}
	unsigned observed = 0;
	context.SetDialObserver(
		[&](const CNetworkAddress &, uint16_t, const std::array<uint8_t, 16> &, uint64_t) {
			++observed;
		});
	factory.next = std::make_unique<FakeConnection>();
	ASSERT_TRUE(!context.Dial(PeerNumber(CQuicContext::kMaxConnections + 1), 4662, kPeerIdentity, 0));
	ASSERT_EQUALS(0u, factory.outboundCalls);
	// A refused dial sends nothing, so nothing is noted for it.
	ASSERT_EQUALS(0u, observed);
	ASSERT_EQUALS(CQuicContext::kMaxConnections, context.ConnectionCount());
}

namespace
{
struct SMove
{
	uint16_t oldPort;
	uint16_t newPort;
	EQuicReadProof proof;
};

//! A connection from kPeer:@p port that issued the one-byte connection ID @p cid, opened at @p nowMs.
FakeConnection *OpenWithCid(
	FakeFactory &factory, CQuicContext &context, uint8_t cid, uint16_t port, uint64_t nowMs)
{
	auto connection = std::make_unique<FakeConnection>();
	connection->issuedCids = { std::string(1, static_cast<char>(cid)) };
	factory.next = std::move(connection);
	auto initial = Initial(cid);
	if (!context.ProcessDatagram(initial.data(), initial.size(), kPeer, port, nowMs)) {
		return nullptr;
	}
	return factory.created.back();
}

std::vector<uint8_t> ShortPacketFor(uint8_t cid)
{
	return { 0x40, cid, 0x99 };
}

bool Send(CQuicContext &context,
	const std::vector<uint8_t> &packet,
	uint16_t port,
	uint64_t nowMs,
	const CNetworkAddress &from = kPeer)
{
	return context.ProcessDatagram(packet.data(), packet.size(), from, port, nowMs);
}
} // namespace

TEST(QuicContext, MoveDecisionTable)
{
	SQuicMoveFacts facts;
	ASSERT_TRUE(DecideQuicMove(facts) == EQuicMove::Unproven);
	facts.proof = EQuicReadProof::Progress;
	ASSERT_TRUE(DecideQuicMove(facts) == EQuicMove::Move);
	// A datagram that only decrypted may be a replay.
	facts.proof = EQuicReadProof::Authenticated;
	facts.sinceOldPortHeardMs = kQuicSilentPortMs - 1;
	ASSERT_TRUE(DecideQuicMove(facts) == EQuicMove::OldPortHeard);
	facts.sinceOldPortHeardMs = kQuicSilentPortMs;
	ASSERT_TRUE(DecideQuicMove(facts) == EQuicMove::Move);
	// Silence never stands in for proof.
	facts.proof = EQuicReadProof::None;
	ASSERT_TRUE(DecideQuicMove(facts) == EQuicMove::Unproven);
}

TEST(QuicContext, AConnectionFollowsItsPeerToANewPortOnFreshData)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	std::vector<SMove> moves;
	context.SetMoveObserver([&](const CNetworkAddress &address,
					uint16_t oldPort,
					uint16_t newPort,
					EQuicReadProof proof) {
		ASSERT_TRUE(address == kPeer);
		moves.push_back({ oldPort, newPort, proof });
	});
	FakeConnection *connection = OpenWithCid(factory, context, 0x5a, 4662, 0);
	ASSERT_TRUE(connection != nullptr);
	connection->proof = EQuicReadProof::Progress;

	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 100));
	ASSERT_EQUALS(2u, connection->calls);
	ASSERT_EQUALS(5000, connection->movedTo);
	ASSERT_EQUALS(static_cast<size_t>(1), moves.size());
	ASSERT_EQUALS(4662, moves[0].oldPort);
	ASSERT_EQUALS(5000, moves[0].newPort);
	ASSERT_TRUE(moves[0].proof == EQuicReadProof::Progress);
	// The new port is its endpoint now.
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 200));
	ASSERT_EQUALS(3u, connection->calls);
	// A late datagram from the port it left still reaches it, and does not move it back.
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 4662, 300));
	ASSERT_EQUALS(4u, connection->calls);
	ASSERT_EQUALS(5000, connection->movedTo);
	ASSERT_EQUALS(static_cast<size_t>(1), moves.size());
	ASSERT_EQUALS(static_cast<size_t>(1), context.ConnectionCount());
}

TEST(QuicContext, AnAuthenticatedDatagramMovesAConnectionOnlyOnceTheOldPortIsSilent)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	FakeConnection *connection = OpenWithCid(factory, context, 0x5a, 4662, 0);
	ASSERT_TRUE(connection != nullptr);
	connection->proof = EQuicReadProof::Authenticated;

	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 1000));
	ASSERT_EQUALS(0, connection->movedTo);
	// The peer is still heard on its old port.
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 4662, 2000));
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 2000 + kQuicSilentPortMs - 1));
	ASSERT_EQUALS(0, connection->movedTo);
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 2000 + kQuicSilentPortMs));
	ASSERT_EQUALS(5000, connection->movedTo);
	ASSERT_EQUALS(5u, connection->calls);
}

TEST(QuicContext, AnUnprovenDatagramNeverMovesAConnection)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	FakeConnection *connection = OpenWithCid(factory, context, 0x5a, 4662, 0);
	ASSERT_TRUE(connection != nullptr);
	// Read, as a datagram from its endpoint would be, but it decrypted nothing.
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 10 * CNatPortMoveLimiter::WindowMs));
	ASSERT_EQUALS(2u, connection->calls);
	ASSERT_EQUALS(0, connection->movedTo);
}

TEST(QuicContext, AConnectionMovesAtMostOncePerInterval)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	FakeConnection *connection = OpenWithCid(factory, context, 0x5a, 4662, 0);
	ASSERT_TRUE(connection != nullptr);
	connection->proof = EQuicReadProof::Progress;
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 100));
	ASSERT_EQUALS(5000, connection->movedTo);
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 6000, 100 + CNatPortMoveLimiter::WindowMs - 1));
	ASSERT_EQUALS(5000, connection->movedTo);
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 6000, 100 + CNatPortMoveLimiter::WindowMs));
	ASSERT_EQUALS(6000, connection->movedTo);
}

TEST(QuicContext, AnotherIpOrALongHeaderIsNeverFollowed)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	FakeConnection *connection = OpenWithCid(factory, context, 0x5a, 4662, 0);
	ASSERT_TRUE(connection != nullptr);
	connection->proof = EQuicReadProof::Progress;
	// Following another IP could aim our traffic at a third party.
	ASSERT_TRUE(!Send(context, ShortPacketFor(0x5a), 5000, 100, PeerNumber(1)));
	// A Handshake packet: a connection moves only once its handshake is done.
	const std::vector<uint8_t> handshake = { 0xe0, 0x00, 0x00, 0x00, 0x01, 0x01, 0x5a, 0x00 };
	ASSERT_TRUE(!Send(context, handshake, 5000, 100));
	ASSERT_EQUALS(1u, connection->calls);
	ASSERT_EQUALS(0, connection->movedTo);
}

TEST(QuicContext, AMovedPeerOutranksTheSoleConnectionAlreadyOnItsNewPort)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	FakeConnection *moving = OpenWithCid(factory, context, 0x5a, 4662, 0);
	FakeConnection *resident =
		OpenWithCid(factory, context, 0x6b, 5000, CQuicContext::kNewConnectionIntervalMs);
	ASSERT_TRUE(moving != nullptr && resident != nullptr);
	moving->proof = EQuicReadProof::Progress;
	const uint64_t nowMs = 2 * CQuicContext::kNewConnectionIntervalMs;
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, nowMs));
	ASSERT_EQUALS(2u, moving->calls);
	ASSERT_EQUALS(1u, resident->calls);
	ASSERT_EQUALS(5000, moving->movedTo);
	// Both on one endpoint now, each found by its own connection ID.
	ASSERT_TRUE(Send(context, ShortPacketFor(0x6b), 5000, nowMs));
	ASSERT_EQUALS(2u, resident->calls);
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, nowMs));
	ASSERT_EQUALS(3u, moving->calls);
}

TEST(QuicContext, ADatagramThatMovesAConnectionIsAnsweredAtTheNewPort)
{
	FakeFactory factory;
	CQuicContext context(&factory);
	FakeConnection *connection = OpenWithCid(factory, context, 0x5a, 4662, 0);
	ASSERT_TRUE(connection != nullptr);
	context.SetMoveObserver([&](const CNetworkAddress &, uint16_t, uint16_t, EQuicReadProof) {
		connection->order += 'o';
	});
	connection->proof = EQuicReadProof::Progress;
	// Its reply, and the key it is obfuscated with, follow the move: nothing is sent before it.
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 5000, 100));
	ASSERT_EQUALS(std::string("rmoc"), connection->order);
	// One that does not move it is still read and answered.
	connection->order.clear();
	ASSERT_TRUE(Send(context, ShortPacketFor(0x5a), 4662, 200));
	ASSERT_EQUALS(std::string("rc"), connection->order);
}
