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
	std::vector<Result *> aliases;

	int UserRating() const { return rating; }
	const Result *GetParent() const { return parent; }
	const std::vector<Result *> &GetChildren() const { return aliases; }
	bool HasPoorOrInvalidKadRating() const
	{
		return std::any_of(
			commentVotes.begin(), commentVotes.end(), SearchRatingFilter::IsPoorOrInvalid);
	}
};
} // namespace

TEST(SearchRatingFilter, OnlyExplicitPoorAndInvalidVotesAreLow)
{
	for (int rating : { -1, 0, 3, 4, 5, 6, 255 }) {
		ASSERT_FALSE(SearchRatingFilter::IsPoorOrInvalid(rating));
	}
	ASSERT_TRUE(SearchRatingFilter::IsPoorOrInvalid(1));
	ASSERT_TRUE(SearchRatingFilter::IsPoorOrInvalid(2));
}

TEST(SearchRatingFilter, UnratedAndCommentOnlyResultsRemainVisible)
{
	Result result;
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, result));
	result.commentVotes = { 0, -1, 4 };
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, result));
	result.commentVotes.push_back(1);
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, result));
}

TEST(SearchRatingFilter, LowAliasHidesGroupEvenWithGoodAggregate)
{
	Result group, first, second;
	group.rating = 3;
	group.aliases = { &first, &second };
	first.parent = second.parent = &group;
	first.rating = 5;
	second.rating = 2;
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, group));
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, first));
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, second));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(false, group));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(false, first));
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, first));
	second.rating = 4;
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, group));
}

TEST(SearchRatingFilter, ExistingVoteOnAliasDoesNotHideAnotherFile)
{
	Result group, alias, other;
	group.aliases.push_back(&alias);
	alias.parent = &group;
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, group));
	alias.commentVotes.push_back(2);
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, group));
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, alias));
	ASSERT_FALSE(SearchRatingFilter::HidesGroup(true, other));
	group.rating = 1;
	alias.commentVotes.clear();
	ASSERT_TRUE(SearchRatingFilter::HidesGroup(true, alias));
}
