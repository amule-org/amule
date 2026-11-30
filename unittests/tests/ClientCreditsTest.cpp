// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include <ClientCredits.h>
#include <Constants.h>
#include <GetTickCount.h>

using namespace muleunit;

// Link-time clock seam: exercise wait ownership without sleeps or application state.
static uint64 now = 1000;
uint64 GetTickCount64()
{
	return now;
}

static CreditStruct *SecureRecord()
{
	auto *record = new CreditStruct();
	record->nKeySize = 1;
	record->abySecureIdent[0] = 1;
	return record;
}

static CNetworkAddress IPv6(uint8_t suffix)
{
	CNetworkAddress::Octets octets{};
	octets[0] = 0x20;
	octets[1] = 0x01;
	octets[15] = suffix;
	return CNetworkAddress::IPv6FromOctets(octets);
}

static CNetworkAddress MappedIPv4()
{
	CNetworkAddress::Octets octets{};
	octets[10] = octets[11] = 0xff;
	octets[12] = 192;
	octets[14] = 2;
	octets[15] = 1;
	return CNetworkAddress::IPv6FromOctets(octets);
}

DECLARE_SIMPLE(ClientCredits)

TEST(ClientCredits, VerifiedIdentityDoesNotCollideAcrossIPv6Peers)
{
	CClientCredits credits(SecureRecord());
	credits.Verified(IPv6(1));
	ASSERT_EQUALS(IS_IDENTIFIED, credits.GetCurrentIdentState(IPv6(1)));
	ASSERT_EQUALS(IS_IDBADGUY, credits.GetCurrentIdentState(IPv6(2)));
	ASSERT_EQUALS(IS_IDBADGUY, credits.GetCurrentIdentState(CNetworkAddress::Absent()));
	ASSERT_EQUALS(IS_IDBADGUY, credits.GetCurrentIdentState(CNetworkAddress::FromIPv4NetworkOrder(0)));
	credits.AddDownloaded(2000000, IPv6(2), true);
	credits.AddUploaded(100, IPv6(2), true);
	ASSERT_EQUALS(uint64(0), credits.GetDownloadedTotal());
	ASSERT_EQUALS(uint64(0), credits.GetUploadedTotal());
	credits.AddDownloaded(2000000, IPv6(1), true);
	ASSERT_EQUALS(uint64(2000000), credits.GetDownloadedTotal());
	ASSERT_TRUE(credits.GetScoreRatio(IPv6(1), true) > 1.0f);
	ASSERT_EQUALS(1.0f, credits.GetScoreRatio(IPv6(2), true));
}

TEST(ClientCredits, MappedAndPlainIPv4ShareIdentityAndWait)
{
	const auto plain = CNetworkAddress::FromIPv4NetworkOrder(0x010200c0);
	CClientCredits credits(SecureRecord());
	credits.Verified(MappedIPv4());
	ASSERT_EQUALS(IS_IDENTIFIED, credits.GetCurrentIdentState(plain));
	credits.Verified(plain);
	ASSERT_EQUALS(IS_IDENTIFIED, credits.GetCurrentIdentState(MappedIPv4()));
	credits.SetIdentState(IS_IDNEEDED);
	now = 1000;
	credits.SetSecWaitStartTime(MappedIPv4());
	now = 2000;
	ASSERT_EQUALS(uint64(999), credits.GetSecureWaitStartTime(plain));
	credits.SetSecWaitStartTime(plain);
	now = 3000;
	ASSERT_EQUALS(uint64(1999), credits.GetSecureWaitStartTime(MappedIPv4()));
}

TEST(ClientCredits, UnverifiedWaitResetsForDifferentIPv6Endpoint)
{
	CClientCredits credits(SecureRecord());
	now = 1000;
	credits.SetSecWaitStartTime(IPv6(1));
	now = 2000;
	ASSERT_EQUALS(uint64(999), credits.GetSecureWaitStartTime(IPv6(1)));
	ASSERT_EQUALS(uint64(2000), credits.GetSecureWaitStartTime(IPv6(2)));
	now = 3000;
	ASSERT_EQUALS(uint64(2000), credits.GetSecureWaitStartTime(IPv6(2)));
	// Verification restores the secure wait, not another endpoint's unverified wait.
	credits.Verified(IPv6(2));
	ASSERT_EQUALS(uint64(999), credits.GetSecureWaitStartTime(IPv6(2)));
	ASSERT_EQUALS(uint64(3000), credits.GetSecureWaitStartTime(IPv6(1)));
}

TEST(ClientCredits, AbsenceCannotBecomeVerified)
{
	CClientCredits credits(SecureRecord());
	ASSERT_FALSE(credits.Verified(CNetworkAddress::Absent()));
	ASSERT_EQUALS(IS_IDNEEDED, credits.GetIdentState());
}

TEST(ClientCredits, IPv4CreditsKeepMappedScoreEquivalence)
{
	const auto plain = CNetworkAddress::FromIPv4NetworkOrder(0x010200c0);
	CClientCredits credits(SecureRecord());
	credits.Verified(plain);
	credits.AddDownloaded(2000000, plain, true);
	credits.AddUploaded(1000000, MappedIPv4(), true);
	ASSERT_EQUALS(uint64(1000000), credits.GetUploadedTotal());
	ASSERT_EQUALS(credits.GetScoreRatio(plain, true), credits.GetScoreRatio(MappedIPv4(), true));
}

// The identity gate belongs to scoring, not to the number the lists show (issue #1474). A record
// with a public key it has not answered for sits in IS_IDNEeded, which used to force every display
// surface to 1.0 -- including the credit store, where there is no live peer to challenge.
TEST(ClientCredits, CreditRatioIgnoresTheIdentityGateThatScoringApplies)
{
	const auto peer = CNetworkAddress::FromIPv4NetworkOrder(0x010200c0);
	CClientCredits credits(SecureRecord());
	// 100 MB down, nothing back: the volume formula's upper region, far from 1.0. Recorded with
	// cryptoavail false because AddDownloaded applies the same gate and would drop the bytes.
	credits.AddDownloaded(100000000, peer, false);

	// Unverified secure-ident record + crypto available = the scoring gate fires.
	ASSERT_EQUALS(1.0f, credits.GetScoreRatio(peer, true));
	ASSERT_TRUE(credits.GetCreditRatio() > 1.0f);
	// Without crypto the gate cannot fire, so scoring already agreed with the display value.
	ASSERT_EQUALS(credits.GetCreditRatio(), credits.GetScoreRatio(peer, false));

	// Once the peer has answered for its key, both agree.
	credits.Verified(peer);
	ASSERT_EQUALS(credits.GetCreditRatio(), credits.GetScoreRatio(peer, true));
}

// The formula itself, at the three edges the column renders. Guards the split: GetCreditRatio has
// to keep computing what GetScoreRatio used to compute inline.
TEST(ClientCredits, CreditRatioClampsAtBothEnds)
{
	const auto peer = CNetworkAddress::FromIPv4NetworkOrder(0x010200c0);

	// Under 1 MB downloaded there is not enough history to earn a modifier.
	CClientCredits small(SecureRecord());
	small.AddDownloaded(999999, peer, false);
	ASSERT_EQUALS(1.0f, small.GetCreditRatio());

	// Nothing uploaded: the sqrt term is the cap, not the flat 10.
	CClientCredits leech(SecureRecord());
	leech.AddDownloaded(10485760, peer, false); // 10 MiB -> sqrt(12) ~ 3.46
	ASSERT_TRUE(leech.GetCreditRatio() > 3.4f && leech.GetCreditRatio() < 3.5f);

	// Enough volume that both terms clear 10.
	CClientCredits heavy(SecureRecord());
	heavy.AddDownloaded(4000000000u, peer, false);
	ASSERT_EQUALS(10.0f, heavy.GetCreditRatio());

	// Uploaded more than downloaded: the ratio floors at 1.0 rather than going below.
	CClientCredits seeder(SecureRecord());
	seeder.AddDownloaded(2000000, peer, false);
	seeder.AddUploaded(100000000, peer, false);
	ASSERT_EQUALS(1.0f, seeder.GetCreditRatio());
}

TEST(ClientCredits, ModIdentityRefreshesAndClearsWithThePeer)
{
	CClientCredits credits(SecureRecord());
	credits.UpdateMeta("peer", 0, 4662, 4672, 0, 0, "AI v1.6", 0, 0, true);
	ASSERT_EQUALS(wxString("AI v1.6"), credits.GetMeta().modVersion);
	credits.UpdateMeta("peer", 0, 4662, 4672, 0, 0, "eMule Qt 1.0", 0, 0, false);
	ASSERT_EQUALS(wxString("eMule Qt 1.0"), credits.GetMeta().modVersion);
	credits.UpdateMeta("peer", 0, 4662, 4672, 0, 0, "", 0, 0, false);
	ASSERT_TRUE(credits.GetMeta().modVersion.IsEmpty());
	ASSERT_EQUALS(1u, credits.GetMeta().sessions);
}

TEST(ClientCredits, OriginSurvivesAConnectionThatIsNotASource)
{
	CClientCredits credits(SecureRecord());
	credits.UpdateMeta("peer", 0, 4662, 4672, 0, 0, "", SF_KADEMLIA, 0, true);
	// The peer comes back only to download from us.
	credits.UpdateMeta("peer", 0, 4662, 4672, 0, 0, "", SF_NONE, 0, true);
	ASSERT_EQUALS(static_cast<uint8>(SF_KADEMLIA), credits.GetMeta().sourceFrom);
	// A real origin still replaces the saved one.
	credits.UpdateMeta("peer", 0, 4662, 4672, 0, 0, "", SF_PASSIVE, 0, false);
	ASSERT_EQUALS(static_cast<uint8>(SF_PASSIVE), credits.GetMeta().sourceFrom);
}
