//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//

#include <muleunit/test.h>

#include "NatRendezvousPolicy.h"

#include <string>

using namespace muleunit;

DECLARE_SIMPLE(NatRendezvousPolicy)

namespace
{
PeerAddressing::UdpEndpoint Endpoint(const char *address, uint16_t port)
{
	return { CNetworkAddress::FromString(address), port };
}
} // namespace

TEST(NatRendezvousPolicy, AcceptsOnlyMatchingObservedEndpoint)
{
	const auto claimed = Endpoint("192.0.2.7", 4672);
	const auto observed = Endpoint("192.0.2.7", 4672);
	const auto accepted = NatRendezvous::AcceptObservedEndpoint(claimed, observed);

	ASSERT_TRUE(accepted.has_value());
	ASSERT_TRUE(observed.address == accepted->address);
	ASSERT_EQUALS(observed.port, accepted->port);
}

TEST(NatRendezvousPolicy, RejectsMismatchedEndpoint)
{
	const auto claimed = Endpoint("192.0.2.7", 4672);
	const auto observed = Endpoint("192.0.2.8", 4672);
	ASSERT_FALSE(NatRendezvous::AcceptObservedEndpoint(claimed, observed).has_value());
	ASSERT_FALSE(NatRendezvous::AcceptObservedEndpoint(claimed, Endpoint("192.0.2.7", 4673)).has_value());
}

TEST(NatRendezvousPolicy, ThrottlesRequesterAndExpiresBudget)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto requester = CNetworkAddress::FromString("192.0.2.7");

	ASSERT_TRUE(limiter.Admit(requester, 1000));
	ASSERT_FALSE(limiter.Admit(requester, 1001));
	ASSERT_TRUE(limiter.Admit(requester, 1000 + NatRendezvous::kRequestThrottleMs));
}

TEST(NatRendezvousPolicy, LimiterTakesItsOwnWindowAndCap)
{
	NatRendezvous::CRequesterLimiter limiter(500, 2);
	const auto first = CNetworkAddress::FromString("192.0.2.7");

	ASSERT_TRUE(limiter.Admit(first, 1000));
	ASSERT_FALSE(limiter.Admit(first, 1499));
	ASSERT_TRUE(limiter.Admit(first, 1500));
	// A third scope evicts the oldest, which then starts a new window.
	ASSERT_TRUE(limiter.Admit(CNetworkAddress::FromString("192.0.2.8"), 1501));
	ASSERT_TRUE(limiter.Admit(CNetworkAddress::FromString("192.0.2.9"), 1502));
	ASSERT_TRUE(limiter.Admit(first, 1503));
}

TEST(NatRendezvousPolicy, RejectsUnusableRequester)
{
	NatRendezvous::CRequesterLimiter limiter;
	ASSERT_FALSE(limiter.Admit(CNetworkAddress(), 1000));
	ASSERT_FALSE(limiter.Admit(CNetworkAddress::FromString("0.0.0.0"), 1000));
	ASSERT_FALSE(limiter.Admit(CNetworkAddress::FromString("::"), 1000));
	ASSERT_FALSE(limiter.Admit(CNetworkAddress::FromString("::ffff:0.0.0.0"), 1000));
}

TEST(NatRendezvousPolicy, ReanchorsWindowOnClockRollback)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto requester = CNetworkAddress::FromString("192.0.2.7");

	ASSERT_TRUE(limiter.Admit(requester, 2000));
	ASSERT_TRUE(limiter.Admit(requester, 1000));
	ASSERT_FALSE(limiter.Admit(requester, 1001));
	ASSERT_FALSE(limiter.Admit(requester, 1000 + NatRendezvous::kRequestThrottleMs - 1));
	ASSERT_TRUE(limiter.Admit(requester, 1000 + NatRendezvous::kRequestThrottleMs));
}

TEST(NatRendezvousPolicy, EvictsOldestScopeToAdmit257thRequester)
{
	NatRendezvous::CRequesterLimiter limiter;
	// Insert the oldest entry last so eviction cannot rely on insertion order.
	for (std::size_t i = 1; i < NatRendezvous::kMaxTrackedRequesters; ++i) {
		const auto address = "192.0.2." + std::to_string(i);
		ASSERT_TRUE(limiter.Admit(CNetworkAddress::FromString(address.c_str()), 1001));
	}
	const auto oldest = CNetworkAddress::FromString("192.0.2.0");
	const auto newest = CNetworkAddress::FromString("192.0.3.1");
	ASSERT_TRUE(limiter.Admit(oldest, 1000));
	ASSERT_TRUE(limiter.Admit(newest, 1002));
	ASSERT_FALSE(limiter.Admit(newest, 1003));
	ASSERT_FALSE(limiter.Admit(CNetworkAddress::FromString("192.0.2.1"), 1003));
	ASSERT_TRUE(limiter.Admit(oldest, 1003));
}

TEST(NatRendezvousPolicy, FreesExpiredSlotBeforeEvictingLiveScope)
{
	NatRendezvous::CRequesterLimiter limiter;
	for (std::size_t i = 0; i < NatRendezvous::kMaxTrackedRequesters; ++i) {
		const auto address = "192.0.2." + std::to_string(i);
		ASSERT_TRUE(
			limiter.Admit(CNetworkAddress::FromString(address.c_str()), i == 0 ? 1000 : 1001));
	}
	const auto now = 1000 + NatRendezvous::kRequestThrottleMs;
	ASSERT_TRUE(limiter.Admit(CNetworkAddress::FromString("192.0.3.1"), now));
	for (std::size_t i = 1; i < NatRendezvous::kMaxTrackedRequesters; ++i) {
		const auto address = "192.0.2." + std::to_string(i);
		ASSERT_FALSE(limiter.Admit(CNetworkAddress::FromString(address.c_str()), now));
	}
}

TEST(NatRendezvousPolicy, SharesBudgetAcrossMappedAndPlainIPv4)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto plain = CNetworkAddress::FromString("192.0.2.7");
	const auto mapped = CNetworkAddress::FromString("::ffff:192.0.2.7");

	ASSERT_TRUE(limiter.Admit(plain, 1000));
	ASSERT_FALSE(limiter.Admit(mapped, 1001));
	ASSERT_TRUE(limiter.Admit(mapped, 1000 + NatRendezvous::kRequestThrottleMs));
	ASSERT_FALSE(limiter.Admit(plain, 1001 + NatRendezvous::kRequestThrottleMs));
}

TEST(NatRendezvousPolicy, SharesBudgetAcrossAnIPv6Slash64)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto first = CNetworkAddress::FromString("2001:db8:1:2::1");
	const auto second = CNetworkAddress::FromString("2001:db8:1:2::2");

	ASSERT_TRUE(limiter.Admit(first, 1000));
	ASSERT_FALSE(limiter.Admit(second, 1001));
}

TEST(NatRendezvousPolicy, KeepsAdjacentIPv6PrefixesIndependent)
{
	NatRendezvous::CRequesterLimiter limiter;
	const auto first = CNetworkAddress::FromString("2001:db8:1:2::1");
	const auto second = CNetworkAddress::FromString("2001:db8:1:3::1");

	ASSERT_TRUE(limiter.Admit(first, 1000));
	ASSERT_TRUE(limiter.Admit(second, 1001));
}

namespace
{
using Requests = NatRendezvous::CKadRendezvousRequests;
using Action = NatRendezvous::SKadRendezvousAction;

constexpr std::uint32_t kTargetIP = 0x0A71000C;
constexpr std::uint16_t kTargetPort = 4672;

NatRendezvous::KadRendezvousHash HashOf(std::uint8_t value)
{
	NatRendezvous::KadRendezvousHash hash{};
	hash.fill(value);
	return hash;
}

NatRendezvous::SKadRendezvousTarget Target(
	std::uint8_t hash, std::uint32_t ip = kTargetIP, std::uint16_t port = kTargetPort)
{
	return { ip, port, HashOf(hash), 0x0B71000C, 5000 };
}

std::size_t CountOf(const std::vector<Action> &actions, Action::EKind kind)
{
	return static_cast<std::size_t>(std::count_if(actions.begin(),
		actions.end(),
		[kind](const Action &action) { return action.kind == kind; }));
}
} // namespace

TEST(NatRendezvousPolicy, RequesterSendsThreeTimesFiveSecondsApart)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));

	const auto first = requests.TakeDue(1000);
	ASSERT_EQUALS(1u, CountOf(first, Action::Send));
	ASSERT_TRUE(first.front().target.hash == HashOf(1));
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(1000), Action::Send));
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(5999), Action::Send));
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(6000), Action::Send));
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(11000), Action::Send));
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(16000), Action::Send));
}

TEST(NatRendezvousPolicy, AHandoffMayOnlyDialWhileItsRendezvousIsPending)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(7), 1000));
	ASSERT_TRUE(requests.IsPendingFor(HashOf(7), 1000));
	ASSERT_FALSE(requests.IsPendingFor(HashOf(8), 1000));
	// Once the attempt window has passed, a handoff naming it no longer dials.
	ASSERT_FALSE(requests.IsPendingFor(HashOf(7), 1000 + NatRendezvous::kRequesterAttemptMs));

	// eMuleQt binds the attempt to its first handoff source: a frame from any other one is
	// dropped, and the first one may come again.
	const auto source1 = CNetworkAddress::FromString("2001:db8::1");
	const auto source2 = CNetworkAddress::FromString("2001:db8::2");
	ASSERT_TRUE(requests.NoteHandoffSource(HashOf(7), source1, 1000));
	ASSERT_FALSE(requests.NoteHandoffSource(HashOf(7), source2, 1500));
	ASSERT_TRUE(requests.NoteHandoffSource(HashOf(7), source1, 2000));
	ASSERT_FALSE(requests.NoteHandoffSource(HashOf(8), source1, 1000));
}

TEST(NatRendezvousPolicy, AVerifiedHelloFromTheBoundHandoffSourceCompletesTheAttempt)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(7), 1000));
	const auto source = CNetworkAddress::FromString("2001:db8::1");
	const auto other = CNetworkAddress::FromString("2001:db8::2");
	ASSERT_TRUE(requests.NoteHandoffSource(HashOf(7), source, 1000));
	// The verified hello arrives over the IPv6 stream, not the target's IPv4: a hello from
	// another IPv6 address, or with another hash, does not complete the attempt.
	ASSERT_FALSE(requests.Complete(0, HashOf(7), &other).has_value());
	ASSERT_FALSE(requests.Complete(0, HashOf(8), &source).has_value());
	// The hello from the bound source does.
	ASSERT_TRUE(requests.Complete(0, HashOf(7), &source).has_value());
	// And the IPv4 match still completes a fresh attempt.
	ASSERT_TRUE(requests.Start(Target(7), 2000));
	ASSERT_TRUE(requests.Complete(kTargetIP, HashOf(7)).has_value());
}

// A type 6 source is asked directly, as eMuleQt does: up to three OP_DIRECTCALLBACKREQ 2 s apart
// to the source itself, and a dial to its Kad endpoint after 1 s without a punch.
NatRendezvous::SKadRendezvousTarget DirectTarget(std::uint8_t hash, std::uint32_t ip = kTargetIP)
{
	NatRendezvous::SKadRendezvousTarget target{ ip, kTargetPort, HashOf(hash), 0, 0 };
	target.direct = true;
	target.sharedTransports = 0x40;
	return target;
}

TEST(NatRendezvousPolicy, ADirectRequestGoesOutThreeTimesTwoSecondsApart)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(DirectTarget(1), 1000));

	const auto first = requests.TakeDue(1000);
	ASSERT_EQUALS(1u, CountOf(first, Action::Send));
	ASSERT_TRUE(first.front().target.direct);
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(2999), Action::Send));
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(3000), Action::Send));
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(5000), Action::Send));
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(7000), Action::Send));
}

TEST(NatRendezvousPolicy, ADirectRequestDialsTheSourceAfterOneSecondWithoutAPunch)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(DirectTarget(1), 1000));
	requests.TakeDue(1000);

	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(1999), Action::FallbackDial));
	const auto due = requests.TakeDue(2000);
	ASSERT_EQUALS(1u, CountOf(due, Action::FallbackDial));
	// The buddy path keeps its own 3 s.
	Requests buddy;
	ASSERT_TRUE(buddy.Start(Target(2), 1000));
	buddy.TakeDue(1000);
	ASSERT_EQUALS(0u, CountOf(buddy.TakeDue(2000), Action::FallbackDial));
}

// Both are requester attempts with the same cost, so they share the 32 slots and the cooldown.
TEST(NatRendezvousPolicy, DirectAndBuddyAttemptsShareTheSlots)
{
	Requests requests;
	for (std::uint8_t i = 0; i < NatRendezvous::kMaxRequesterAttempts; ++i) {
		const auto target = (i % 2) ? DirectTarget(i, kTargetIP + i) : Target(i, kTargetIP + i);
		ASSERT_TRUE(requests.Start(target, 1000));
	}
	ASSERT_FALSE(requests.Start(DirectTarget(200, kTargetIP + 200), 1000));
	ASSERT_FALSE(requests.Start(Target(201, kTargetIP + 201), 1000));
}

// An OP_FILENOTFOUND answers a reask, which only the buddy path sends: a direct attempt is not
// ended by one, and the source is not marked as unable to rendezvous.
TEST(NatRendezvousPolicy, AFileNotFoundDoesNotEndADirectAttempt)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(DirectTarget(1), 1000));
	ASSERT_FALSE(requests.NoRendezvous(kTargetIP, kTargetPort).has_value());
	ASSERT_TRUE(requests.Complete(kTargetIP, HashOf(1)).has_value());
}

// An endpoint hint comes from the buddy we asked, so it never moves a direct attempt, which has none.
TEST(NatRendezvousPolicy, AnEndpointHintNeverMovesADirectAttempt)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(DirectTarget(1), 1000));
	const NatRendezvous::SKadEndpoint hinted{ kTargetIP + 9, 5000 };
	ASSERT_FALSE(requests.TakeEndpointHint(0, 0, {}, HashOf(1), {}, hinted, 1100).has_value());
}

// The first punch of an attempt is counted even when we already dialled that endpoint: with the
// dial at 1 s, a lost first request makes the source punch only after the second one.
TEST(NatRendezvousPolicy, TheFirstPunchOfAnAttemptIsNotedEvenAfterTheDial)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(DirectTarget(1), 1000));
	requests.TakeDue(1000);
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(2000), Action::FallbackDial));

	NatRendezvous::SKadRendezvousPunch first;
	ASSERT_FALSE(requests.TakePunch(kTargetIP, kTargetPort, 3100, &first).has_value());
	ASSERT_TRUE(first.first);
	ASSERT_TRUE(first.direct);

	NatRendezvous::SKadRendezvousPunch again;
	ASSERT_FALSE(requests.TakePunch(kTargetIP, kTargetPort, 3200, &again).has_value());
	ASSERT_FALSE(again.first);

	// A buddy attempt's first punch, which we dial, is noted as the buddy path's.
	ASSERT_TRUE(requests.Start(Target(2, kTargetIP + 1), 4000));
	NatRendezvous::SKadRendezvousPunch buddy;
	ASSERT_TRUE(requests.TakePunch(kTargetIP + 1, kTargetPort, 4100, &buddy).has_value());
	ASSERT_TRUE(buddy.first);
	ASSERT_FALSE(buddy.direct);
}

// The caller counts a completed attempt under the path it took.
TEST(NatRendezvousPolicy, CompletingAnAttemptNamesItsTarget)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(DirectTarget(1), 1000));
	ASSERT_TRUE(requests.Start(Target(2, kTargetIP + 1), 1000));
	const auto direct = requests.Complete(kTargetIP, HashOf(1));
	ASSERT_TRUE(direct.has_value());
	ASSERT_TRUE(direct->direct);
	const auto buddy = requests.Complete(kTargetIP + 1, HashOf(2));
	ASSERT_TRUE(buddy.has_value());
	ASSERT_FALSE(buddy->direct);
	ASSERT_FALSE(requests.Complete(kTargetIP, HashOf(1)).has_value());
}

TEST(NatRendezvousPolicy, RequesterDialsTheKadEndpointOnceWithoutAPunch)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	requests.TakeDue(1000);

	ASSERT_EQUALS(0u,
		CountOf(requests.TakeDue(1000 + NatRendezvous::kRequesterFallbackDialMs - 1),
			Action::FallbackDial));
	const auto due = requests.TakeDue(1000 + NatRendezvous::kRequesterFallbackDialMs);
	ASSERT_EQUALS(1u, CountOf(due, Action::FallbackDial));
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(9000), Action::FallbackDial));
}

TEST(NatRendezvousPolicy, RequesterDialsTheFirstPunchAndStopsSending)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	requests.TakeDue(1000);

	// The punch comes from the target's mapping, which need not be its Kad port.
	const auto punched = requests.TakePunch(kTargetIP, 40000, 2000);
	ASSERT_TRUE(punched.has_value());
	ASSERT_TRUE(punched->hash == HashOf(1));
	ASSERT_FALSE(requests.TakePunch(kTargetIP, 40000, 2100).has_value());

	const auto later = requests.TakeDue(20000);
	ASSERT_EQUALS(0u, CountOf(later, Action::FallbackDial));
	ASSERT_EQUALS(0u, CountOf(later, Action::Send));
}

TEST(NatRendezvousPolicy, RequesterPunchFromAnotherPortNeedsALoneAttemptAtTheAddress)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	ASSERT_TRUE(requests.Start(Target(2, kTargetIP, 4700), 1000));

	ASSERT_FALSE(requests.TakePunch(kTargetIP, 40000, 2000).has_value());
	const auto exact = requests.TakePunch(kTargetIP, 4700, 2000);
	ASSERT_TRUE(exact.has_value());
	ASSERT_TRUE(exact->hash == HashOf(2));
	ASSERT_FALSE(requests.TakePunch(0x0C71000C, kTargetPort, 2000).has_value());
}

TEST(NatRendezvousPolicy, RequesterAttemptExpiresAndCoolsDown)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	ASSERT_FALSE(requests.Start(Target(1), 1001));
	requests.TakeDue(1000);

	ASSERT_EQUALS(0u,
		CountOf(requests.TakeDue(1000 + NatRendezvous::kRequesterAttemptMs - 1), Action::Expired));
	const auto expired = requests.TakeDue(1000 + NatRendezvous::kRequesterAttemptMs);
	ASSERT_EQUALS(1u, CountOf(expired, Action::Expired));
	ASSERT_FALSE(requests.TakePunch(kTargetIP, kTargetPort, 1000 + NatRendezvous::kRequesterAttemptMs)
			     .has_value());

	const std::uint64_t expiredAt = 1000 + NatRendezvous::kRequesterAttemptMs;
	ASSERT_FALSE(requests.Start(Target(1), expiredAt + NatRendezvous::kRequesterCooldownMs - 1));
	ASSERT_TRUE(requests.Start(Target(1), expiredAt + NatRendezvous::kRequesterCooldownMs));
}

TEST(NatRendezvousPolicy, RequesterHelloEndsTheAttemptWithoutACooldown)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	ASSERT_FALSE(requests.Complete(kTargetIP, HashOf(2)));
	ASSERT_TRUE(requests.Complete(kTargetIP, HashOf(1)));
	ASSERT_FALSE(requests.Complete(kTargetIP, HashOf(1)));

	ASSERT_EQUALS(0u, requests.TakeDue(60000).size());
	ASSERT_TRUE(requests.Start(Target(1), 60000));
}

TEST(NatRendezvousPolicy, RequesterFileNotFoundMeansNoRendezvousForGood)
{
	Requests requests;
	ASSERT_FALSE(requests.NoRendezvous(kTargetIP, kTargetPort).has_value());
	ASSERT_TRUE(requests.Start(Target(1), 1000));

	const auto ended = requests.NoRendezvous(kTargetIP, kTargetPort);
	ASSERT_TRUE(ended.has_value());
	ASSERT_TRUE(ended->hash == HashOf(1));
	ASSERT_FALSE(requests.NoRendezvous(kTargetIP, kTargetPort).has_value());
	ASSERT_EQUALS(0u, requests.TakeDue(2000).size());

	ASSERT_FALSE(requests.Start(Target(1), 1000 + 24ull * 3600 * 1000));
	ASSERT_TRUE(requests.Start(Target(2), 2000));
}

TEST(NatRendezvousPolicy, RequesterAttemptsAreBounded)
{
	Requests requests;
	for (std::size_t i = 0; i < NatRendezvous::kMaxRequesterAttempts; ++i) {
		ASSERT_TRUE(requests.Start(
			Target(static_cast<std::uint8_t>(i + 1), kTargetIP + static_cast<std::uint32_t>(i)),
			1000));
	}
	ASSERT_FALSE(requests.Start(Target(0xF0, 0x0D71000C), 1000));
	ASSERT_TRUE(requests.Complete(kTargetIP, HashOf(1)));
	ASSERT_TRUE(requests.Start(Target(0xF0, 0x0D71000C), 1000));
}

TEST(NatRendezvousPolicy, RequesterDoesNotDialAgainTheEndpointTheFallbackDialled)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	const auto due = requests.TakeDue(1000 + NatRendezvous::kRequesterFallbackDialMs);
	ASSERT_EQUALS(1u, CountOf(due, Action::FallbackDial));

	// The punch shows the endpoint the fallback already dialled: no second dial, and no more sends.
	ASSERT_FALSE(requests.TakePunch(kTargetIP, kTargetPort, 4500).has_value());
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(20000), Action::Send));
	// A punch from another port is a mapping the fallback did not reach: that one is dialled, once.
	const auto moved = requests.TakePunch(kTargetIP, 40000, 21000);
	ASSERT_TRUE(moved.has_value());
	ASSERT_TRUE(moved->hash == HashOf(1));
	ASSERT_FALSE(requests.TakePunch(kTargetIP, 40001, 21100).has_value());
}

TEST(NatRendezvousPolicy, RequesterDialsThePunchFromTheKadPortBeforeTheFallback)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	requests.TakeDue(1000);
	ASSERT_TRUE(requests.TakePunch(kTargetIP, kTargetPort, 2000).has_value());
	ASSERT_EQUALS(0u, CountOf(requests.TakeDue(20000), Action::FallbackDial));
}

namespace
{
NatRendezvous::KadRendezvousHash HashOfIndex(std::size_t index)
{
	NatRendezvous::KadRendezvousHash hash{};
	hash.fill(0xEE);
	hash[0] = static_cast<std::uint8_t>(index);
	hash[1] = static_cast<std::uint8_t>(index >> 8);
	return hash;
}
} // namespace

TEST(NatRendezvousPolicy, RequesterCooldownsDoNotPushOutANoRendezvousMark)
{
	Requests requests;
	NatRendezvous::SKadRendezvousTarget silent{
		kTargetIP, kTargetPort, HashOfIndex(0xFFFF), 0x0B71000C, 5000
	};
	ASSERT_TRUE(requests.Start(silent, 1000));
	ASSERT_TRUE(requests.NoRendezvous(kTargetIP, kTargetPort).has_value());

	// More timed-out attempts than there is room for marks, each with a cooldown of its own.
	for (std::size_t i = 0; i < NatRendezvous::kMaxRequesterMarks + 1; ++i) {
		NatRendezvous::SKadRendezvousTarget target{ 0x0C000000u + static_cast<std::uint32_t>(i),
			kTargetPort,
			HashOfIndex(i),
			0x0B71000C,
			5000 };
		ASSERT_TRUE(requests.Start(target, 1000));
		ASSERT_EQUALS(1u,
			CountOf(requests.TakeDue(1000 + NatRendezvous::kRequesterAttemptMs),
				Action::Expired));
	}
	ASSERT_FALSE(requests.Start(silent, 1000 + NatRendezvous::kRequesterAttemptMs));
}

TEST(NatRendezvousPolicy, WithOnlyNoRendezvousMarksTheOldestMakesRoom)
{
	Requests requests;
	const auto target = [](std::size_t i) {
		return NatRendezvous::SKadRendezvousTarget{ 0x0C000000u + static_cast<std::uint32_t>(i),
			kTargetPort,
			HashOfIndex(i),
			0x0B71000C,
			5000 };
	};
	for (std::size_t i = 0; i < NatRendezvous::kMaxRequesterMarks + 1; ++i) {
		ASSERT_TRUE(requests.Start(target(i), 1000));
		ASSERT_TRUE(requests.NoRendezvous(target(i).ip, kTargetPort).has_value());
	}
	ASSERT_TRUE(requests.Start(target(0), 2000));
	ASSERT_FALSE(requests.Start(target(1), 2000));
	ASSERT_FALSE(requests.Start(target(NatRendezvous::kMaxRequesterMarks), 2000));
}

// A known source at the attempt's endpoint answers OP_FILENOTFOUND: it is the target itself only when
// it carries the attempt's hash, as a source that connected before does.
TEST(NatRendezvousPolicy, RequesterFileNotFoundFromAKnownSourceIsTheTargetsOnlyWithItsHash)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	ASSERT_FALSE(requests.NoRendezvous(kTargetIP, kTargetPort, HashOf(2)).has_value());
	ASSERT_EQUALS(1u, requests.Size());

	const auto ended = requests.NoRendezvous(kTargetIP, kTargetPort, HashOf(1));
	ASSERT_TRUE(ended.has_value());
	ASSERT_TRUE(ended->hash == HashOf(1));
	ASSERT_EQUALS(0u, requests.Size());
	ASSERT_FALSE(requests.Start(Target(1), 2000));
}

// A restarted source has a new port while nodes still hand out its older records, in any order.
TEST(NatRendezvousPolicy, RequesterKeepsTheEndpointsEarlierRecordsNamed)
{
	using Endpoint = NatRendezvous::SKadEndpoint;
	std::vector<Endpoint> former;
	const Endpoint fresh{ kTargetIP, 53927 };
	const Endpoint stale{ kTargetIP, 54310 };
	NatRendezvous::NoteKadEndpointChange(former, Endpoint{}, fresh);
	ASSERT_TRUE(former.empty());

	// The current record first, a stale one last: the current endpoint is kept as a former one.
	NatRendezvous::NoteKadEndpointChange(former, fresh, stale);
	ASSERT_EQUALS(1u, former.size());
	ASSERT_TRUE(former[0] == fresh);
	NatRendezvous::NoteKadEndpointChange(former, stale, stale);
	ASSERT_EQUALS(1u, former.size());
	// An endpoint that comes back leaves the list.
	NatRendezvous::NoteKadEndpointChange(former, stale, fresh);
	ASSERT_EQUALS(1u, former.size());
	ASSERT_TRUE(former[0] == stale);

	Endpoint current = fresh;
	for (std::uint16_t port = 1; port <= 5; ++port) {
		const Endpoint next{ kTargetIP, port };
		NatRendezvous::NoteKadEndpointChange(former, current, next);
		current = next;
	}
	ASSERT_EQUALS(NatRendezvous::kMaxFormerKadEndpoints, former.size());
	ASSERT_TRUE(former[0] == (Endpoint{ kTargetIP, 4 }));
}

TEST(NatRendezvousPolicy, RequesterTakesAPunchFromAFormerEndpoint)
{
	Requests requests;
	NatRendezvous::SKadRendezvousTarget target = Target(1);
	// Only an earlier record named the address the source punches from.
	target.former.push_back({ 0x0C71000C, 53927 });
	ASSERT_TRUE(requests.Start(target, 1000));

	const auto punch = requests.TakePunch(0x0C71000C, 53927, 2000);
	ASSERT_TRUE(punch.has_value());
	ASSERT_TRUE(punch->hash == HashOf(1));
	ASSERT_TRUE(requests.Complete(0x0C71000C, HashOf(1)));
	ASSERT_EQUALS(0u, requests.Size());
}

namespace
{
constexpr std::uint32_t kBuddyIP = 0x0B71000C;
constexpr std::uint16_t kBuddyPort = 5000;
const NatRendezvous::SKadEndpoint kHinted{ 0x0D71000C, 5555 };

NatRendezvous::SKadRendezvousTarget HintedTarget()
{
	auto target = Target(1);
	target.buddyID = HashOf(9);
	target.fileHash = HashOf(7);
	return target;
}

std::optional<NatRendezvous::SKadRendezvousTarget> Hint(Requests &requests,
	std::uint64_t now,
	std::uint16_t buddyPort = kBuddyPort,
	std::uint8_t buddyID = 9,
	std::uint8_t hash = 1,
	NatRendezvous::SKadEndpoint hinted = kHinted,
	std::uint8_t fileHash = 7)
{
	return requests.TakeEndpointHint(
		kBuddyIP, buddyPort, HashOf(buddyID), HashOf(hash), HashOf(fileHash), hinted, now);
}

const Action *FallbackDial(const std::vector<Action> &actions)
{
	const auto it = std::find_if(actions.begin(), actions.end(), [](const Action &action) {
		return action.kind == Action::FallbackDial;
	});
	return it != actions.end() ? &*it : nullptr;
}
} // namespace

// The IPv6 endpoint a hint names is punched for the target's handoff (0x11).
TEST(NatRendezvousPolicy, RequesterPunchesAHintedIPv6EndpointUntilTheHandoffComes)
{
	const CNetworkAddress first = CNetworkAddress::FromString("2606:4700::1111");
	const CNetworkAddress moved = CNetworkAddress::FromString("2606:4700::2222");
	const auto hint = [](Requests &requests,
				  const CNetworkAddress &address,
				  std::uint64_t now,
				  std::uint8_t buddyID = 9) {
		return requests.TakeHintedIPv6(
			kBuddyIP, kBuddyPort, HashOf(buddyID), HashOf(1), HashOf(7), address, 4673, now);
	};
	Requests requests;
	ASSERT_FALSE(hint(requests, first, 1000).has_value());
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	ASSERT_FALSE(hint(requests, first, 1100, 8).has_value());
	const auto target = hint(requests, first, 1100);
	ASSERT_TRUE(target.has_value());
	ASSERT_TRUE(target->hash == HashOf(1));
	// Once per endpoint, and one more after a move: a buddy cannot aim more punches.
	ASSERT_FALSE(hint(requests, first, 1200).has_value());
	ASSERT_TRUE(hint(requests, moved, 1300).has_value());
	ASSERT_FALSE(hint(requests, CNetworkAddress::FromString("2606:4700::3333"), 1400).has_value());

	Requests answered;
	ASSERT_TRUE(answered.Start(HintedTarget(), 1000));
	ASSERT_TRUE(answered.NoteHandoffSource(HashOf(1), first, 1100));
	ASSERT_FALSE(hint(answered, first, 1200).has_value());

	Requests punched;
	ASSERT_TRUE(punched.Start(HintedTarget(), 1000));
	ASSERT_TRUE(punched.TakePunch(kTargetIP, kTargetPort, 1100).has_value());
	ASSERT_FALSE(hint(punched, first, 1200).has_value());
}

// A dial with no crypt options would go plain, so a target that requires obfuscation never takes uTP.
TEST(NatRendezvousPolicy, ATargetNamesItsCryptOptionsForTheDialAsForThePunches)
{
	NatRendezvous::SKadRendezvousTarget target{ kTargetIP, kTargetPort, HashOf(0x31), 0x0B71000C, 5000 };
	target.cryptOptions = 0x07;
	const NatPunch::VouchedPeer peer = target.Peer();
	ASSERT_TRUE(peer.userHash == target.hash);
	ASSERT_TRUE(peer.cryptOptions == std::optional<std::uint8_t>(0x07));
	ASSERT_TRUE(peer.CryptHash() == std::optional<NatPunch::Hash>(target.hash));

	target.cryptOptions = 0;
	ASSERT_FALSE(target.Peer().CryptHash().has_value());
}

// Only the buddy we asked, naming the buddy ID we sent, the target and the file, moves the endpoint;
// the old one stays punched (ModderMule/emule-qt#281).
TEST(NatRendezvousPolicy, AHintFromTheTargetsBuddyMovesTheEndpointWeDial)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	ASSERT_FALSE(Hint(requests, 1500, kBuddyPort + 1).has_value());
	ASSERT_FALSE(Hint(requests, 1500, kBuddyPort, 8).has_value());
	ASSERT_FALSE(Hint(requests, 1500, kBuddyPort, 9, 2).has_value());
	ASSERT_FALSE(Hint(requests, 1500, kBuddyPort, 9, 1, kHinted, 6).has_value());
	ASSERT_FALSE(Hint(requests, 1500, kBuddyPort, 9, 1, { kTargetIP, kTargetPort }).has_value());

	const auto moved = Hint(requests, 1500);
	ASSERT_TRUE(moved.has_value());
	ASSERT_EQUALS(kHinted.ip, moved->ip);
	ASSERT_EQUALS(kHinted.port, moved->udpPort);
	ASSERT_TRUE(moved->Names(kTargetIP, kTargetPort));
	// The target punches from where the hint said, and we dial it there.
	const auto punch = requests.TakePunch(kHinted.ip, kHinted.port, 1600);
	ASSERT_TRUE(punch.has_value());
	ASSERT_EQUALS(kHinted.port, punch->udpPort);
}

TEST(NatRendezvousPolicy, TheFallbackDialsTheHintedEndpoint)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	ASSERT_TRUE(Hint(requests, 1500).has_value());
	requests.TakeDue(1000);
	const auto due = requests.TakeDue(1000 + NatRendezvous::kRequesterFallbackDialMs);
	ASSERT_TRUE(FallbackDial(due) != nullptr);
	ASSERT_EQUALS(kHinted.port, FallbackDial(due)->target.udpPort);
}

TEST(NatRendezvousPolicy, AHintAfterThePunchChangesNothing)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	ASSERT_TRUE(requests.TakePunch(kTargetIP, kTargetPort, 1200).has_value());
	ASSERT_FALSE(Hint(requests, 1500).has_value());
}

// The fallback already dialled the record's endpoint: the hinted one is dialled too.
TEST(NatRendezvousPolicy, AHintAfterTheFallbackDialIsDialledToo)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	requests.TakeDue(1000);
	const auto first = requests.TakeDue(1000 + NatRendezvous::kRequesterFallbackDialMs);
	ASSERT_EQUALS(kTargetPort, FallbackDial(first)->target.udpPort);
	ASSERT_TRUE(Hint(requests, 5000).has_value());
	const auto second = requests.TakeDue(5000);
	ASSERT_TRUE(FallbackDial(second) != nullptr);
	ASSERT_EQUALS(kHinted.port, FallbackDial(second)->target.udpPort);
	ASSERT_TRUE(FallbackDial(requests.TakeDue(5100)) == nullptr);
}

namespace
{
const NatRendezvous::SKadEndpoint kFormerA{ 0x0E71000C, 6001 };
const NatRendezvous::SKadEndpoint kFormerB{ 0x0E71000C, 6002 };

// The endpoint each TakeDue() from @a from on, 5 s apart, dials as a fallback; 0 when none.
std::vector<std::uint16_t> FallbackPorts(Requests &requests, std::uint64_t from, std::size_t count)
{
	std::vector<std::uint16_t> ports;
	for (std::size_t i = 0; i < count; ++i) {
		// Kept: FallbackDial() points into it.
		const auto due = requests.TakeDue(from + i * NatRendezvous::kRequesterFallbackStepMs);
		const Action *dial = FallbackDial(due);
		ports.push_back(dial != nullptr ? dial->target.udpPort : 0);
	}
	return ports;
}
} // namespace

// The hint is tried first; then, 5 s apart, every other endpoint we know: the record's, then the
// ones earlier records named, each once.
TEST(NatRendezvousPolicy, WithoutAPunchTheHintComesFirstThenEveryKnownEndpoint)
{
	Requests requests;
	auto target = HintedTarget();
	target.former = { kFormerA, kFormerB };
	ASSERT_TRUE(requests.Start(target, 1000));
	ASSERT_TRUE(Hint(requests, 1500).has_value());
	requests.TakeDue(1000);
	ASSERT_TRUE(FallbackDial(requests.TakeDue(3999)) == nullptr);
	const std::vector<std::uint16_t> expected{
		kHinted.port, kTargetPort, kFormerA.port, kFormerB.port, 0
	};
	ASSERT_TRUE(FallbackPorts(requests, 4000, 5) == expected);
}

TEST(NatRendezvousPolicy, WithoutAHintTheRecordComesFirstThenTheFormerEndpoints)
{
	Requests requests;
	auto target = Target(1);
	target.former = { kFormerA };
	ASSERT_TRUE(requests.Start(target, 1000));
	requests.TakeDue(1000);
	const std::vector<std::uint16_t> expected{ kTargetPort, kFormerA.port, 0 };
	ASSERT_TRUE(FallbackPorts(requests, 4000, 3) == expected);
}

// A punch from any known endpoint is dialled and ends the fallback dials.
TEST(NatRendezvousPolicy, APunchEndsTheFallbackDials)
{
	Requests requests;
	auto target = HintedTarget();
	target.former = { kFormerA };
	ASSERT_TRUE(requests.Start(target, 1000));
	ASSERT_TRUE(Hint(requests, 1500).has_value());
	requests.TakeDue(1000);
	ASSERT_EQUALS(kHinted.port, FallbackDial(requests.TakeDue(4000))->target.udpPort);
	ASSERT_TRUE(requests.TakePunch(kFormerA.ip, kFormerA.port, 5000).has_value());
	ASSERT_TRUE(FallbackDial(requests.TakeDue(9000)) == nullptr);
	ASSERT_TRUE(FallbackDial(requests.TakeDue(14000)) == nullptr);
}

TEST(NatRendezvousPolicy, FormerPortsAtTheTargetsAddressShareItsPunchSchedule)
{
	NatRendezvous::SKadRendezvousTarget target = Target(1);
	const std::uint32_t other = target.ip + 1;
	target.former = { { target.ip, 4'002 }, { other, 4'003 }, { target.ip, 0 }, { target.ip, 4'004 } };
	const std::vector<std::uint16_t> ports = target.FormerPortsAtAddress();
	ASSERT_EQUALS((std::size_t)2, ports.size());
	ASSERT_EQUALS((std::uint32_t)4'002, (std::uint32_t)ports[0]);
	ASSERT_EQUALS((std::uint32_t)4'004, (std::uint32_t)ports[1]);
}

TEST(NatRendezvousPolicy, OnlyTheSendsAfterTheFirstAreRepeats)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(Target(1), 1000));
	const auto first = requests.TakeDue(1000);
	ASSERT_EQUALS((std::size_t)1, first.size());
	ASSERT_TRUE(first[0].kind == NatRendezvous::SKadRendezvousAction::Send && !first[0].repeat);
	bool repeated = false;
	for (const auto &action : requests.TakeDue(1000 + NatRendezvous::kRequesterSendIntervalMs)) {
		if (action.kind == NatRendezvous::SKadRendezvousAction::Send) {
			repeated = action.repeat;
		}
	}
	ASSERT_TRUE(repeated);
}

// A failure frame ends the attempt it answers and cools the target down as a timeout would. The buddy
// we asked names the buddy ID we sent; the target names its own hash, from any port at its address.
TEST(NatRendezvousPolicy, AFailureFromTheBuddyOrTheTargetEndsTheAttempt)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	// The buddy ID from another socket, the target's hash from the buddy, another ID from the buddy.
	ASSERT_FALSE(requests.TakeFailure(kTargetIP, kTargetPort, HashOf(9), false, 1500).has_value());
	ASSERT_FALSE(requests.TakeFailure(kBuddyIP, kBuddyPort + 1, HashOf(9), false, 1500).has_value());
	ASSERT_FALSE(requests.TakeFailure(kBuddyIP, kBuddyPort, HashOf(8), false, 1500).has_value());

	const auto ended = requests.TakeFailure(kBuddyIP, kBuddyPort, HashOf(9), false, 1500);
	ASSERT_TRUE(ended.has_value());
	ASSERT_TRUE(ended->ended);
	ASSERT_TRUE(ended->target.hash == HashOf(1));
	ASSERT_EQUALS(0u, requests.TakeDue(60000).size());
	ASSERT_FALSE(requests.Start(HintedTarget(), 1500 + NatRendezvous::kRequesterCooldownMs - 1));
	ASSERT_TRUE(requests.Start(HintedTarget(), 1500 + NatRendezvous::kRequesterCooldownMs));

	Requests direct;
	ASSERT_TRUE(direct.Start(DirectTarget(1), 1000));
	ASSERT_FALSE(direct.TakeFailure(kTargetIP, kTargetPort, HashOf(2), false, 1500).has_value());
	ASSERT_TRUE(direct.TakeFailure(kTargetIP, kTargetPort + 7, HashOf(1), false, 1500).has_value());
}

// A punch is the better answer: a failure after it, or after the attempt's time, changes nothing.
TEST(NatRendezvousPolicy, AFailureAfterThePunchOrTheTimeoutChangesNothing)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	ASSERT_TRUE(requests.TakePunch(kTargetIP, kTargetPort, 1200).has_value());
	ASSERT_FALSE(requests.TakeFailure(kBuddyIP, kBuddyPort, HashOf(9), false, 1500).has_value());
	ASSERT_FALSE(requests.TakeFailure(kTargetIP, kTargetPort, HashOf(1), false, 1500).has_value());

	Requests late;
	ASSERT_TRUE(late.Start(HintedTarget(), 1000));
	ASSERT_FALSE(
		late.TakeFailure(
			    kBuddyIP, kBuddyPort, HashOf(9), false, 1000 + NatRendezvous::kRequesterAttemptMs)
			.has_value());
}

// A refusal ends a buddy-path attempt only once its last request has gone out: the limit that held
// one back can pass the next. A direct attempt's resends meet the stock limit, so it ends at once.
TEST(NatRendezvousPolicy, ARefusalEndsABuddyAttemptOnlyAfterItsLastRequest)
{
	Requests requests;
	ASSERT_TRUE(requests.Start(HintedTarget(), 1000));
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(1000), Action::Send));
	const auto first = requests.TakeFailure(kBuddyIP, kBuddyPort, HashOf(9), true, 1500);
	ASSERT_TRUE(first.has_value());
	ASSERT_FALSE(first->ended);
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(6000), Action::Send));
	const auto second = requests.TakeFailure(kTargetIP, kTargetPort, HashOf(1), true, 6500);
	ASSERT_TRUE(second.has_value());
	ASSERT_FALSE(second->ended);
	ASSERT_EQUALS(1u, CountOf(requests.TakeDue(11000), Action::Send));
	const auto last = requests.TakeFailure(kBuddyIP, kBuddyPort, HashOf(9), true, 11500);
	ASSERT_TRUE(last.has_value());
	ASSERT_TRUE(last->ended);
	ASSERT_FALSE(requests.Start(HintedTarget(), 11500 + NatRendezvous::kRequesterCooldownMs - 1));

	Requests direct;
	ASSERT_TRUE(direct.Start(DirectTarget(1), 1000));
	direct.TakeDue(1000);
	const auto refused = direct.TakeFailure(kTargetIP, kTargetPort, HashOf(1), true, 1500);
	ASSERT_TRUE(refused.has_value());
	ASSERT_TRUE(refused->ended);
}
