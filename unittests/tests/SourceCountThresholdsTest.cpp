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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
//

#include <muleunit/test.h>
#include "SourceCountThresholds.h"

#include <list>
#include <random>

using namespace muleunit;
DECLARE_SIMPLE(SourceCountThresholds)

namespace
{
// What CDownloadQueue::Process() computed before: sort a list of the counts, pop the rare quarter,
// then half of the rest, reading the front after each.
SourceCountThresholds::Thresholds SortedList(const std::vector<int> &counts)
{
	std::list<int> list(counts.begin(), counts.end());
	const int n = static_cast<int>(list.size());
	list.sort();
	SourceCountThresholds::Thresholds t;
	if (n == 1) {
		t.rare = list.front() + 1;
		t.common = t.rare + 1;
	} else if (n == 2) {
		t.rare = (list.back() > 0) ? (list.back() - 1) : 1;
		t.common = t.rare + 1;
	} else {
		const int rareCutPoint = n / 4;
		for (int i = 0; i < rareCutPoint; ++i) {
			list.pop_front();
		}
		t.rare = (list.front() > 0) ? (list.front() - 1) : 1;
		const int commonCutPoint = (n - rareCutPoint) / 2;
		for (int i = 0; i < commonCutPoint; ++i) {
			list.pop_front();
		}
		t.common = (list.front() > 0) ? (list.front() - 1) : 1;
	}
	return t;
}

void AssertSameAsSortedList(const std::vector<int> &counts)
{
	const SourceCountThresholds::Thresholds expected = SortedList(counts);
	std::vector<int> scratch(counts);
	const SourceCountThresholds::Thresholds actual = SourceCountThresholds::Compute(scratch);
	ASSERT_EQUALS(expected.rare, actual.rare);
	ASSERT_EQUALS(expected.common, actual.common);
}
} // namespace

TEST(SourceCountThresholds, OneOrTwoDownloads)
{
	std::vector<int> one{ 7 };
	SourceCountThresholds::Thresholds t = SourceCountThresholds::Compute(one);
	ASSERT_EQUALS(8, t.rare);
	ASSERT_EQUALS(9, t.common);

	// The higher of the two counts sets both, whichever comes first.
	for (std::vector<int> two : { std::vector<int>{ 3, 10 }, std::vector<int>{ 10, 3 } }) {
		t = SourceCountThresholds::Compute(two);
		ASSERT_EQUALS(9, t.rare);
		ASSERT_EQUALS(10, t.common);
	}

	std::vector<int> none{ 0, 0 };
	t = SourceCountThresholds::Compute(none);
	ASSERT_EQUALS(1, t.rare);
	ASSERT_EQUALS(2, t.common);
}

TEST(SourceCountThresholds, QuarterThenHalfOfTheRest)
{
	// 8 counts: the rare cut is the 3rd smallest (index 2), the common one index 2 + 3 = 5.
	std::vector<int> counts{ 40, 5, 30, 1, 20, 50, 10, 60 };
	const SourceCountThresholds::Thresholds t = SourceCountThresholds::Compute(counts);
	ASSERT_EQUALS(9, t.rare);
	ASSERT_EQUALS(39, t.common);

	// No sources anywhere: both thresholds stay at 1.
	std::vector<int> zeros(1000, 0);
	const SourceCountThresholds::Thresholds z = SourceCountThresholds::Compute(zeros);
	ASSERT_EQUALS(1, z.rare);
	ASSERT_EQUALS(1, z.common);
}

TEST(SourceCountThresholds, SameAsTheSortedList)
{
	for (int n = 1; n <= 64; ++n) {
		std::vector<int> ascending(n), descending(n), equal(n, 3);
		for (int i = 0; i < n; ++i) {
			ascending[i] = i;
			descending[i] = n - i;
		}
		AssertSameAsSortedList(ascending);
		AssertSameAsSortedList(descending);
		AssertSameAsSortedList(equal);
	}

	// Few distinct values make many ties, the case a selection is most likely to get wrong.
	std::mt19937 rng(2026);
	for (int trial = 0; trial < 20000; ++trial) {
		const int n = 1 + static_cast<int>(rng() % 200);
		const int distinct = 1 + static_cast<int>(rng() % 30);
		std::vector<int> counts(n);
		for (int &count : counts) {
			count = static_cast<int>(rng() % distinct);
		}
		AssertSameAsSortedList(counts);
	}

	std::vector<int> large(50000);
	for (int &count : large) {
		count = static_cast<int>(rng() % 600);
	}
	AssertSameAsSortedList(large);
}
