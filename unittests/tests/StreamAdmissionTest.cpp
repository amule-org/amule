//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

#include <StreamAdmission.h>
#include <libs/common/Format.h>

#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(StreamAdmission)

namespace
{
const char *Name(EStreamAdmission value)
{
	switch (value) {
	case EStreamAdmission::Admit:
		return "Admit";
	case EStreamAdmission::ShuttingDown:
		return "ShuttingDown";
	case EStreamAdmission::NotNatTPeer:
		return "NotNatTPeer";
	case EStreamAdmission::TooManySockets:
		return "TooManySockets";
	case EStreamAdmission::TooManyHalfOpen:
		return "TooManyHalfOpen";
	case EStreamAdmission::NoAddress:
		return "NoAddress";
	case EStreamAdmission::Filtered:
		return "Filtered";
	case EStreamAdmission::Banned:
		return "Banned";
	}
	return "?";
}

SStreamAdmissionFacts Healthy()
{
	return {};
}
} // namespace

TEST(StreamAdmission, DecisionTable)
{
	struct Row
	{
		const char *label;
		SStreamAdmissionFacts facts;
		EStreamAdmission expected;
	};
	std::vector<Row> rows;
	rows.push_back({ "healthy peer", Healthy(), EStreamAdmission::Admit });
	{
		SStreamAdmissionFacts facts;
		facts.running = false;
		facts.natTDialAllowed = false;
		facts.tooManySockets = true;
		facts.usableAddress = false;
		facts.filtered = true;
		facts.banned = true;
		rows.push_back(
			{ "shutdown outranks every other reason", facts, EStreamAdmission::ShuttingDown });
	}
	{
		// A dial no rendezvous asked for spends no limit, and counts in no limit's statistics.
		SStreamAdmissionFacts facts;
		facts.natTDialAllowed = false;
		facts.tooManySockets = true;
		facts.halfOpen = kMaxHalfOpenUtpStreams;
		facts.filtered = true;
		rows.push_back(
			{ "a stranger's dial outranks the limits", facts, EStreamAdmission::NotNatTPeer });
	}
	{
		SStreamAdmissionFacts facts;
		facts.tooManySockets = true;
		facts.halfOpen = kMaxHalfOpenUtpStreams;
		facts.usableAddress = false;
		rows.push_back({ "the connection limit", facts, EStreamAdmission::TooManySockets });
	}
	{
		SStreamAdmissionFacts facts;
		facts.halfOpen = kMaxHalfOpenUtpStreams;
		facts.filtered = true;
		rows.push_back({ "the half-open budget", facts, EStreamAdmission::TooManyHalfOpen });
	}
	{
		SStreamAdmissionFacts facts;
		facts.halfOpen = kMaxHalfOpenUtpStreams - 1;
		rows.push_back({ "the last half-open stream", facts, EStreamAdmission::Admit });
	}
	{
		SStreamAdmissionFacts facts;
		facts.usableAddress = false;
		facts.filtered = true;
		rows.push_back(
			{ "an address the transport cannot carry", facts, EStreamAdmission::NoAddress });
	}
	{
		// The reason reaches the log, so the order is observable.
		SStreamAdmissionFacts facts;
		facts.filtered = true;
		facts.banned = true;
		rows.push_back({ "filtered outranks banned", facts, EStreamAdmission::Filtered });
	}
	{
		SStreamAdmissionFacts facts;
		facts.banned = true;
		rows.push_back({ "banned", facts, EStreamAdmission::Banned });
	}
	for (const Row &row : rows) {
		const EStreamAdmission actual = DecideStreamAdmission(row.facts);
		CFormat format("%s: expected %s, got %s");
		const wxString message = format % row.label % Name(row.expected) % Name(actual);
		ASSERT_TRUE_M(actual == row.expected, message);
	}
}

TEST(StreamAdmission, OnlyOneOutcomeAdmits)
{
	for (unsigned mask = 0; mask < 128; ++mask) {
		SStreamAdmissionFacts facts;
		facts.running = (mask & 1) != 0;
		facts.natTDialAllowed = (mask & 2) != 0;
		facts.tooManySockets = (mask & 4) != 0;
		facts.halfOpen = (mask & 8) != 0 ? kMaxHalfOpenUtpStreams : 0;
		facts.usableAddress = (mask & 16) != 0;
		facts.filtered = (mask & 32) != 0;
		facts.banned = (mask & 64) != 0;
		const bool admits = DecideStreamAdmission(facts) == EStreamAdmission::Admit;
		ASSERT_EQUALS(mask == (1 | 2 | 16), admits);
	}
}
