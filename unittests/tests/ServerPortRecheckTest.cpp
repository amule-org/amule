// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include "ServerPortRecheck.h"

using namespace muleunit;
using Evidence = CServerPortRecheck::SEvidence;

DECLARE_SIMPLE(ServerPortRecheck)

namespace
{
constexpr uint64_t kLogin = 1000000;
constexpr uint64_t kMinute = 60 * 1000;
const Evidence kNone;
const Evidence kKadOpen{ true, 0 };

CServerPortRecheck LoggedIn(const Evidence &evidence = kNone)
{
	CServerPortRecheck recheck;
	recheck.Login(evidence, kLogin);
	return recheck;
}

//! The first time in [from, to) at which the recheck is due, checked each second; to when never.
uint64_t FirstDue(CServerPortRecheck &recheck, const Evidence &evidence, uint64_t from, uint64_t to)
{
	for (uint64_t now = from; now < to; now += 1000) {
		if (recheck.IsDue(evidence, true, now)) {
			return now;
		}
	}
	return to;
}
} // namespace

TEST(ServerPortRecheck, NeverAsksWithoutEvidence)
{
	CServerPortRecheck recheck = LoggedIn();
	const uint64_t day = kLogin + 24 * 60 * kMinute;
	ASSERT_EQUALS(day, FirstDue(recheck, kNone, kLogin, day));
}

TEST(ServerPortRecheck, AsksAtOnceWhenKadTurnsOpen)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_FALSE(recheck.IsDue(kNone, true, kLogin + 1000));
	ASSERT_TRUE(recheck.IsDue(kKadOpen, true, kLogin + 2000));
}

TEST(ServerPortRecheck, AsksAtOnceForANewMapping)
{
	CServerPortRecheck recheck = LoggedIn({ false, 1 });
	ASSERT_FALSE(recheck.IsDue({ false, 1 }, true, kLogin + 1000));
	ASSERT_TRUE(recheck.IsDue({ false, 2 }, true, kLogin + 2000));
}

// The server has just tested the port with Kad open, so the next test waits.
TEST(ServerPortRecheck, KadOpenAtLoginWaitsFiveMinutes)
{
	CServerPortRecheck recheck = LoggedIn(kKadOpen);
	ASSERT_EQUALS(kLogin + 5 * kMinute, FirstDue(recheck, kKadOpen, kLogin, kLogin + 60 * kMinute));
}

// Evidence that comes while we cannot ask, with a HighID or an old server, is kept.
TEST(ServerPortRecheck, KeepsEvidenceWhileItMayNotAsk)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_FALSE(recheck.IsDue(kKadOpen, false, kLogin + 1000));
	ASSERT_TRUE(recheck.IsDue(kKadOpen, true, kLogin + 2000));
}

TEST(ServerPortRecheck, WaitsLongerAfterEachTry)
{
	CServerPortRecheck recheck = LoggedIn();
	uint64_t now = kLogin + 1000;
	ASSERT_TRUE(recheck.IsDue(kKadOpen, true, now));
	recheck.Ask(kKadOpen, now);
	recheck.Answered();
	for (const uint64_t minutes : { 5, 15, 60, 60 }) {
		const uint64_t due = FirstDue(recheck, kKadOpen, now, now + 120 * kMinute);
		ASSERT_EQUALS(now + minutes * kMinute, due);
		now = due;
		recheck.Ask(kKadOpen, now);
		recheck.Answered();
	}
}

// A server takes one request in 120 seconds, whatever we learn meanwhile.
TEST(ServerPortRecheck, NewEvidenceStillKeepsTheServersPace)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_TRUE(recheck.IsDue({ false, 1 }, true, kLogin));
	recheck.Ask({ false, 1 }, kLogin);
	recheck.Answered();
	ASSERT_EQUALS(kLogin + 150 * 1000, FirstDue(recheck, { false, 2 }, kLogin, kLogin + 60 * kMinute));
}

// The startup wait asks without IsDue(), and the evidence it asks with is not new afterwards.
TEST(ServerPortRecheck, AskingUsesUpTheEvidence)
{
	CServerPortRecheck recheck = LoggedIn();
	const Evidence mapped{ true, 1 };
	recheck.Ask(mapped, kLogin);
	recheck.Answered();
	ASSERT_EQUALS(kLogin + 5 * kMinute, FirstDue(recheck, mapped, kLogin, kLogin + 60 * kMinute));
}

TEST(ServerPortRecheck, AServerAnswersOneRequestInItsInterval)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_TRUE(recheck.IsAnswerable(kLogin));
	recheck.Ask(kNone, kLogin);
	recheck.Answered();
	ASSERT_FALSE(recheck.IsAnswerable(kLogin + 149999));
	ASSERT_TRUE(recheck.IsAnswerable(kLogin + 150000));
}

// A silent server never counts as one that answered, also when its time is over.
TEST(ServerPortRecheck, KnowsWhetherTheServerAnswered)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_FALSE(recheck.WasAnswered());
	recheck.Ask(kNone, kLogin);
	ASSERT_FALSE(recheck.WasAnswered());
	ASSERT_FALSE(recheck.IsPending(kLogin + 30000));
	ASSERT_FALSE(recheck.WasAnswered());
	recheck.Answered();
	ASSERT_TRUE(recheck.WasAnswered());
}

TEST(ServerPortRecheck, StopsWhenKadClosesAgain)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_TRUE(recheck.IsDue(kKadOpen, true, kLogin));
	recheck.Ask(kKadOpen, kLogin);
	recheck.Answered();
	const uint64_t day = kLogin + 24 * 60 * kMinute;
	ASSERT_EQUALS(day, FirstDue(recheck, kNone, kLogin, day));
}

TEST(ServerPortRecheck, AnAnswerOrThirtySecondsEndTheRequest)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_FALSE(recheck.IsPending(kLogin));
	recheck.Ask(kNone, kLogin);
	ASSERT_TRUE(recheck.IsPending(kLogin + 29999));
	ASSERT_FALSE(recheck.IsPending(kLogin + 30000));
	recheck.Ask(kNone, kLogin);
	recheck.Answered();
	ASSERT_FALSE(recheck.IsPending(kLogin + 1));
}

TEST(ServerPortRecheck, ALoginFollowsOnlyWhenTheServerIsSilent)
{
	CServerPortRecheck recheck = LoggedIn();
	recheck.Ask(kNone, kLogin);
	ASSERT_FALSE(recheck.IsLoginDue(kLogin + 30000));
	recheck.LoginIfSilent();
	ASSERT_FALSE(recheck.IsLoginDue(kLogin + 29999));
	ASSERT_TRUE(recheck.IsLoginDue(kLogin + 30000));
	recheck.Answered();
	ASSERT_FALSE(recheck.IsLoginDue(kLogin + 30000));
}

TEST(ServerPortRecheck, ANewLoginStartsClean)
{
	CServerPortRecheck recheck = LoggedIn();
	ASSERT_TRUE(recheck.IsDue(kKadOpen, true, kLogin));
	recheck.Ask(kKadOpen, kLogin);
	recheck.LoginIfSilent();
	recheck.Login(kKadOpen, kLogin + 1000);
	ASSERT_FALSE(recheck.IsPending(kLogin + 1000));
	ASSERT_FALSE(recheck.IsLoginDue(kLogin + kMinute));
	ASSERT_FALSE(recheck.IsDue(kKadOpen, true, kLogin + 2000));
}
