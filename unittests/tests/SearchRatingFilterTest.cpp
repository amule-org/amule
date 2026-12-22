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

#include <muleunit/test.h>

#include "SearchRatingFilter.h"

#include <algorithm>
#include <vector>

using namespace muleunit;
DECLARE_SIMPLE(SearchRatingFilter)

namespace
{
struct Result
{
	int rating = 0;
	std::vector<int> commentVotes;
	Result *parent = nullptr;

	int UserRating() const { return rating; }
	const Result *GetParent() const { return parent; }
	bool HasFakeKadRating() const
	{
		return std::any_of(
			commentVotes.begin(), commentVotes.end(), SearchRatingFilter::IsFakeRating);
	}
};
} // namespace

TEST(SearchRatingFilter, OnlyRatingOneCountsAsReportedFake)
{
	for (int rating : { -1, 0, 2, 3, 4, 5, 6, 255 }) {
		ASSERT_FALSE(SearchRatingFilter::IsFakeRating(rating));
	}
	ASSERT_TRUE(SearchRatingFilter::IsFakeRating(1));
}

TEST(SearchRatingFilter, CommentsWithoutFakeVotesDoNotHideAFile)
{
	Result result;
	result.rating = 2;
	result.commentVotes = { 0, -1, 2, 4 };
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, result));
	result.commentVotes.push_back(1);
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, result));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(false, result));
}

TEST(SearchRatingFilter, AliasDoesNotOverrideTheDisplayedResultRating)
{
	Result group, first, second;
	group.rating = 3;
	first.parent = second.parent = &group;
	first.rating = 5;
	second.rating = 2;
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, group));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, second));
	second.rating = 1;
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, second));
	group.rating = 1;
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, group));
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, first));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(false, first));
}

TEST(SearchRatingFilter, CachedFakeVoteAppliesToItsOwnEntireGroup)
{
	Result group, alias, other;
	alias.parent = &group;
	group.rating = 5;
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, alias));
	group.commentVotes = { 1 };
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, group));
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, alias));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, other));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(false, alias));
}
