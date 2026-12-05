// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include <kademlia/kademlia/ExternKadPort.h>

using namespace muleunit;
using Kademlia::CExternKadPort;
using EAnswer = Kademlia::CExternKadPort::EAnswer;

DECLARE_SIMPLE(KadExternPort)

namespace Kademlia
{
// For ASSERT_EQUALS, found by argument-dependent lookup.
wxString StringFrom(CExternKadPort::EAnswer answer)
{
	return wxString() << static_cast<int>(answer);
}
} // namespace Kademlia

namespace
{
const uint64_t kStart = 1000000;
const uint32_t kA = 0x01020304;
const uint32_t kB = 0x05060708;
const uint32_t kC = 0x090A0B0C;
const uint32_t kD = 0x0D0E0F10;
const uint32_t kE = 0x11121314;

CExternKadPort Measured(uint16_t port, uint64_t now)
{
	CExternKadPort tracker;
	tracker.Answer(port, kA, now);
	tracker.Answer(port, kB, now);
	return tracker;
}
} // namespace

TEST(KadExternPort, TwoEqualAnswersSetThePort)
{
	CExternKadPort tracker;
	ASSERT_TRUE(tracker.Measuring());
	ASSERT_EQUALS(EAnswer::Pending, tracker.Answer(59519, kA, kStart));
	ASSERT_EQUALS(0, tracker.Get());
	ASSERT_FALSE(tracker.IsFresh(kStart));
	ASSERT_EQUALS(EAnswer::Agreed, tracker.Answer(59519, kB, kStart + 1));
	ASSERT_EQUALS(59519, tracker.Get());
	ASSERT_FALSE(tracker.Measuring());
	ASSERT_TRUE(tracker.IsFresh(kStart + 1));
}

TEST(KadExternPort, ThirdAnswerCanAgreeWithTheFirst)
{
	CExternKadPort tracker;
	ASSERT_EQUALS(EAnswer::Pending, tracker.Answer(59519, kA, kStart));
	ASSERT_EQUALS(EAnswer::Pending, tracker.Answer(4672, kB, kStart));
	ASSERT_EQUALS(EAnswer::Agreed, tracker.Answer(59519, kC, kStart));
	ASSERT_EQUALS(59519, tracker.Get());
}

TEST(KadExternPort, AnIPCountsOnce)
{
	CExternKadPort tracker;
	ASSERT_EQUALS(EAnswer::Pending, tracker.Answer(59519, kA, kStart));
	ASSERT_EQUALS(EAnswer::Repeated, tracker.Answer(59519, kA, kStart));
	ASSERT_EQUALS(0, tracker.Get());
	ASSERT_TRUE(tracker.Measuring());
}

// A NAT that maps a port per destination.
TEST(KadExternPort, ThreeDifferentAnswersLeaveNoPort)
{
	CExternKadPort tracker;
	tracker.Answer(1001, kA, kStart);
	tracker.Answer(1002, kB, kStart);
	ASSERT_EQUALS(EAnswer::Unreliable, tracker.Answer(1003, kC, kStart));
	ASSERT_EQUALS(0, tracker.Get());
	ASSERT_TRUE(tracker.PortsDisagree());
	ASSERT_FALSE(tracker.Measuring());
	ASSERT_FALSE(tracker.IsFresh(kStart));
	ASSERT_EQUALS(EAnswer::Ignored, tracker.Answer(1004, kD, kStart));
	ASSERT_TRUE(tracker.PortsDisagree());
}

TEST(KadExternPort, AnswersKeepThePortFresh)
{
	CExternKadPort tracker = Measured(59519, kStart);
	const uint64_t later = kStart + 4 * 60 * 1000;
	ASSERT_EQUALS(EAnswer::Confirmed, tracker.Answer(59519, kC, later));
	ASSERT_TRUE(tracker.IsFresh(later + CExternKadPort::kFreshMs - 1));
	ASSERT_FALSE(tracker.IsFresh(later + CExternKadPort::kFreshMs));
}

TEST(KadExternPort, WithoutAnswersThePortGoesStale)
{
	const CExternKadPort tracker = Measured(59519, kStart);
	ASSERT_TRUE(tracker.IsFresh(kStart + CExternKadPort::kFreshMs - 1));
	ASSERT_FALSE(tracker.IsFresh(kStart + CExternKadPort::kFreshMs));
	ASSERT_EQUALS(59519, tracker.Get());
	ASSERT_FALSE(tracker.IsFresh(kStart - 1));
}

// Kad measured 59519; after a quiet spell the NAT uses 59551.
TEST(KadExternPort, AnotherPortStartsANewMeasurement)
{
	CExternKadPort tracker = Measured(59519, kStart);
	ASSERT_EQUALS(EAnswer::Moved, tracker.Answer(59551, kC, kStart + 60000));
	ASSERT_EQUALS(59519, tracker.Get());
	ASSERT_FALSE(tracker.IsFresh(kStart + 60000));
	ASSERT_TRUE(tracker.Measuring());
	ASSERT_EQUALS(EAnswer::Repeated, tracker.Answer(59551, kC, kStart + 60001));
	ASSERT_EQUALS(EAnswer::Agreed, tracker.Answer(59551, kD, kStart + 75000));
	ASSERT_EQUALS(59551, tracker.Get());
	ASSERT_TRUE(tracker.IsFresh(kStart + 75000));
	ASSERT_FALSE(tracker.Measuring());
}

// One contact that names a wrong port cannot set it.
TEST(KadExternPort, OneWrongAnswerDoesNotMoveThePort)
{
	CExternKadPort tracker = Measured(59519, kStart);
	ASSERT_EQUALS(EAnswer::Moved, tracker.Answer(1234, kC, kStart));
	ASSERT_EQUALS(EAnswer::Pending, tracker.Answer(59519, kD, kStart));
	ASSERT_EQUALS(EAnswer::Agreed, tracker.Answer(59519, kE, kStart));
	ASSERT_EQUALS(59519, tracker.Get());
}

TEST(KadExternPort, StartMeasuringKeepsThePort)
{
	CExternKadPort tracker = Measured(59519, kStart);
	tracker.StartMeasuring();
	ASSERT_TRUE(tracker.Measuring());
	ASSERT_EQUALS(59519, tracker.Get());
	ASSERT_TRUE(tracker.IsFresh(kStart));
	ASSERT_EQUALS(EAnswer::Pending, tracker.Answer(59519, kC, kStart));
	ASSERT_EQUALS(EAnswer::Agreed, tracker.Answer(59519, kD, kStart));
}
