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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

#include <muleunit/test.h>

#include "KadCallbackCrypt.h"

using namespace muleunit;
using namespace KadCallbackCrypt;

DECLARE_SIMPLE(KadCallbackCrypt)

namespace
{
Hash Filled(std::uint8_t value)
{
	Hash hash;
	hash.fill(value);
	return hash;
}

CryptFields Fields(std::uint8_t options, std::uint8_t hashByte)
{
	CryptFields fields;
	fields.cryptOptions = options;
	fields.userHash = Filled(hashByte);
	return fields;
}

// The target's view of a requester's 0xAD: what follows <RequesterIP 4><UDPPort 2>.
std::vector<std::uint8_t> TargetControl(const std::vector<std::uint8_t> &requesterBody)
{
	return std::vector<std::uint8_t>(requesterBody.begin() + 16, requesterBody.end());
}

const std::uint32_t kIP = 0x0100000A;
const std::uint16_t kPort = 4662;
} // namespace

TEST(KadCallbackCrypt, TheSizesAreTheAgreedOnes)
{
	ASSERT_EQUALS((std::size_t)55, kExtendedRequestSize);
	ASSERT_EQUALS((std::size_t)55, kExtendedCallbackSize);
	ASSERT_EQUALS((std::size_t)40, kCryptReaskSize);
	ASSERT_EQUALS(0xAD, (int)OP_KADCALLBACK_CRYPT);
}

TEST(KadCallbackCrypt, OnlyACallbackOf55BytesOrMoreCarriesTheFields)
{
	std::vector<std::uint8_t> callback(kLegacyCallbackSize, 0x11);
	ASSERT_FALSE(ParseCallbackCrypt(callback.data(), callback.size()).has_value());
	callback.push_back(0x07);
	callback.insert(callback.end(), 15, 0x22);
	ASSERT_FALSE(ParseCallbackCrypt(callback.data(), callback.size()).has_value());
	callback.push_back(0x22);
	const auto fields = ParseCallbackCrypt(callback.data(), callback.size());
	ASSERT_TRUE(fields.has_value());
	ASSERT_EQUALS(0x07, (int)fields->cryptOptions);
	ASSERT_TRUE(fields->userHash == Filled(0x22));
	// A tail changes nothing.
	callback.insert(callback.end(), { 0x01, 0x00 });
	ASSERT_TRUE(ParseCallbackCrypt(callback.data(), callback.size()).has_value());
}

TEST(KadCallbackCrypt, AZeroHashNamesNobody)
{
	std::vector<std::uint8_t> callback(kExtendedCallbackSize, 0);
	callback[kLegacyCallbackSize] = 0x07;
	ASSERT_FALSE(ParseCallbackCrypt(callback.data(), callback.size()).has_value());
}

TEST(KadCallbackCrypt, TheReaskKeepsTheRendezvousOrderAndAZeroHint)
{
	const std::vector<std::uint8_t> body =
		BuildCryptReask(Filled(0x33), Fields(0x03, 0x44), Filled(0x55), 0x1236);
	ASSERT_EQUALS((std::size_t)(16 + 16 + kCryptReaskSize), body.size());
	for (std::size_t i = 16; i < 32; ++i) {
		ASSERT_EQUALS(0, (int)body[i]);
	}
	ASSERT_EQUALS(0xAD, (int)body[32]);
	ASSERT_EQUALS(0x44, (int)body[33]);
	ASSERT_EQUALS(0x03, (int)body[49]);
	ASSERT_EQUALS(0x55, (int)body[50]);
	// eMuleAI's buddy reads bytes 66 to 71 as an IP and a port, and ignores them with IP 0.
	for (std::size_t i = 66; i < 70; ++i) {
		ASSERT_EQUALS(0, (int)body[i]);
	}
	ASSERT_EQUALS(0x36, (int)body[70]);
	ASSERT_EQUALS(0x12, (int)body[71]);
}

TEST(KadCallbackCrypt, TheTargetReadsWhatTheRequesterWrote)
{
	const std::vector<std::uint8_t> control =
		TargetControl(BuildCryptReask(Filled(0x33), Fields(0x03, 0x44), Filled(0x55), 0x1236));
	ASSERT_TRUE(IsCryptReask(control.data(), control.size()));
	const auto reask = ParseCryptReask(control.data(), control.size());
	ASSERT_TRUE(reask.has_value());
	ASSERT_EQUALS(0x03, (int)reask->fields.cryptOptions);
	ASSERT_TRUE(reask->fields.userHash == Filled(0x44));
	ASSERT_TRUE(reask->fileHash == Filled(0x55));
	ASSERT_EQUALS(0x1236, (int)reask->tcpPort);
}

TEST(KadCallbackCrypt, AMalformedReaskIsRefused)
{
	const std::vector<std::uint8_t> good =
		TargetControl(BuildCryptReask(Filled(0x33), Fields(0x03, 0x44), Filled(0x55), 0x1236));
	std::vector<std::uint8_t> bad = good;
	bad.pop_back();
	ASSERT_FALSE(ParseCryptReask(bad.data(), bad.size()).has_value());
	bad = good;
	bad[3] = 1; // not a zero file hash
	ASSERT_FALSE(ParseCryptReask(bad.data(), bad.size()).has_value());
	bad = good;
	bad[16] = 0xA0; // a rendezvous
	ASSERT_FALSE(IsCryptReask(bad.data(), bad.size()));
	ASSERT_FALSE(ParseCryptReask(bad.data(), bad.size()).has_value());
	const std::vector<std::uint8_t> zeroHash =
		TargetControl(BuildCryptReask(Filled(0x33), Fields(0x03, 0x00), Filled(0x55), 0x1236));
	ASSERT_FALSE(ParseCryptReask(zeroHash.data(), zeroHash.size()).has_value());
	const std::vector<std::uint8_t> noPort =
		TargetControl(BuildCryptReask(Filled(0x33), Fields(0x03, 0x44), Filled(0x55), 0));
	ASSERT_FALSE(ParseCryptReask(noPort.data(), noPort.size()).has_value());
}

TEST(KadCallbackCrypt, ATailAfterTheReaskIsIgnored)
{
	std::vector<std::uint8_t> control =
		TargetControl(BuildCryptReask(Filled(0x33), Fields(0x03, 0x44), Filled(0x55), 0x1236));
	control.insert(control.end(), 300, 0x77);
	const auto reask = ParseCryptReask(control.data(), control.size());
	ASSERT_TRUE(reask.has_value());
	ASSERT_EQUALS(0x1236, (int)reask->tcpPort);
}

TEST(KadCallbackCrypt, TheTargetDialsWithTheHashWhenItHasOne)
{
	CallbackDialFacts facts;
	facts.haveFields = true;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::WithHash);
	facts.weRequire = true;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::WithHash);
	facts.buddyRelays = true;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::WithHash);
}

TEST(KadCallbackCrypt, WithoutTheHashOnlyATargetThatRequiresObfuscationHoldsOff)
{
	CallbackDialFacts facts;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::Plain);
	facts.buddyRelays = true;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::Plain);
	facts.weRequire = true;
	// A relaying buddy would have carried the fields: the requester sent none.
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::None);
	facts.buddyRelays = false;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::WaitForReask);
}

TEST(KadCallbackCrypt, AKnownRequesterWeCanDialIsDialledWithoutTheFields)
{
	// An older requester waiting in our queue sends no fields, and we already have its hash.
	CallbackDialFacts facts;
	facts.weRequire = true;
	facts.knownClientDials = true;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::Plain);
	facts.buddyRelays = true;
	ASSERT_TRUE(DecideCallbackDial(facts) == ECallbackDial::Plain);
}

TEST(KadCallbackCrypt, AReaskKeepsItsFieldsForTheCallbackFor10Seconds)
{
	Pending pending;
	ASSERT_TRUE(pending.NoteReask(kIP, kPort, Fields(0x03, 0x44), 0) == EReaskAction::Keep);
	ASSERT_FALSE(pending.TakeFields(kIP, kPort + 1, 1).has_value());
	const auto fields = pending.TakeFields(kIP, kPort, kReaskFieldsTtlMs - 1);
	ASSERT_TRUE(fields.has_value());
	ASSERT_TRUE(fields->userHash == Filled(0x44));
	ASSERT_FALSE(pending.TakeFields(kIP, kPort, kReaskFieldsTtlMs - 1).has_value());
	pending.NoteReask(kIP, kPort, Fields(0x03, 0x44), 100);
	ASSERT_FALSE(pending.TakeFields(kIP, kPort, 100 + kReaskFieldsTtlMs).has_value());
	ASSERT_EQUALS((std::size_t)0, pending.Size());
}

TEST(KadCallbackCrypt, AReaskWithin3SecondsAnswersTheCallbackThatWaits)
{
	Pending pending;
	pending.Wait(kIP, kPort, 0);
	ASSERT_TRUE(pending.NoteReask(kIP, kPort, Fields(0x03, 0x44), kReaskWaitMs - 1) ==
		    EReaskAction::DialWaiting);
	// Answered once.
	ASSERT_TRUE(pending.NoteReask(kIP, kPort, Fields(0x03, 0x44), kReaskWaitMs) == EReaskAction::Keep);
	Pending late;
	late.Wait(kIP, kPort, 0);
	ASSERT_TRUE(late.NoteReask(kIP, kPort, Fields(0x03, 0x44), kReaskWaitMs) == EReaskAction::Keep);
}

TEST(KadCallbackCrypt, AReaskAfterAPlainAnswerDialsAgain)
{
	Pending pending;
	pending.NotePlainAnswer(kIP, kPort, 0);
	ASSERT_TRUE(pending.NoteReask(kIP, kPort, Fields(0x03, 0x44), kReaskFieldsTtlMs - 1) ==
		    EReaskAction::DialAgain);
	Pending late;
	late.NotePlainAnswer(kIP, kPort, 0);
	ASSERT_TRUE(late.NoteReask(kIP, kPort, Fields(0x03, 0x44), kReaskFieldsTtlMs) == EReaskAction::Keep);
}

TEST(KadCallbackCrypt, PendingEntriesAreBounded)
{
	Pending pending;
	for (std::uint16_t port = 1; port <= kMaxPending + 1; ++port) {
		pending.NoteReask(kIP, port, Fields(0x03, 0x44), 0);
	}
	ASSERT_EQUALS(kMaxPending, pending.Size());
	// The oldest went first.
	ASSERT_FALSE(pending.TakeFields(kIP, 1, 0).has_value());
	ASSERT_TRUE(pending.TakeFields(kIP, kMaxPending + 1, 0).has_value());
}

TEST(KadCallbackCrypt, ANotFoundFromTheTargetAnswersOurReaskOnce)
{
	SentReasks sent;
	sent.Note(kIP, 0);
	ASSERT_FALSE(sent.TakeNotFound(kIP + 1, 1));
	ASSERT_TRUE(sent.TakeNotFound(kIP, SentReasks::kAnswerWindowMs - 1));
	ASSERT_FALSE(sent.TakeNotFound(kIP, SentReasks::kAnswerWindowMs - 1));
	sent.Note(kIP, 100);
	ASSERT_FALSE(sent.TakeNotFound(kIP, 100 + SentReasks::kAnswerWindowMs));
}

TEST(KadCallbackCrypt, AReaskToNoAddressIsNotNoted)
{
	// A source behind a buddy: GetIP() is 0 until its hello, its own IP comes from its Kad record.
	SentReasks sent;
	sent.Note(kIP, 0);
	sent.Note(0, 0);
	ASSERT_FALSE(sent.TakeNotFound(0, 1));
	ASSERT_TRUE(sent.TakeNotFound(kIP, 1));
}
