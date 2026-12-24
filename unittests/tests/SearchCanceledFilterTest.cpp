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

#include "SearchCanceledFilter.h"

using namespace muleunit;
DECLARE_SIMPLE(SearchCanceledFilter)

namespace
{
struct Result
{
	enum Status
	{
		NEW,
		DOWNLOADED,
		QUEUED,
		CANCELED,
		QUEUEDCANCELED
	};
	Status status = NEW;
	Result *parent = nullptr;

	Status GetDownloadStatus() const { return status; }
	const Result *GetParent() const { return parent; }
};
} // namespace

TEST(SearchCanceledFilter, OnlyCurrentlyCanceledIsHidden)
{
	Result result;
	for (auto status : { Result::NEW, Result::DOWNLOADED, Result::QUEUED, Result::QUEUEDCANCELED }) {
		result.status = status;
		ASSERT_FALSE(SearchCanceledFilter::HidesGroup(true, result));
	}
	result.status = Result::CANCELED;
	ASSERT_TRUE(SearchCanceledFilter::HidesGroup(true, result));
	ASSERT_FALSE(SearchCanceledFilter::HidesGroup(false, result));
}

TEST(SearchCanceledFilter, TheDisplayedGroupStatusAppliesToAliases)
{
	Result group, alias, other;
	alias.parent = &group;
	group.status = Result::CANCELED;
	ASSERT_TRUE(SearchCanceledFilter::HidesGroup(true, group));
	ASSERT_TRUE(SearchCanceledFilter::HidesGroup(true, alias));
	ASSERT_FALSE(SearchCanceledFilter::HidesGroup(true, other));
	group.status = Result::QUEUEDCANCELED;
	ASSERT_FALSE(SearchCanceledFilter::HidesGroup(true, alias));
	ASSERT_FALSE(SearchCanceledFilter::HidesGroup(false, alias));
}

TEST(SearchCanceledFilter, KnownAndCanceledFiltersAreComplementary)
{
	Result result;
	for (auto status : { Result::NEW,
		     Result::DOWNLOADED,
		     Result::QUEUED,
		     Result::CANCELED,
		     Result::QUEUEDCANCELED }) {
		result.status = status;
		const bool known = SearchGroupFilter::IsKnown(result);
		const bool canceled = SearchCanceledFilter::HidesGroup(true, result);
		ASSERT_EQUALS(status == Result::DOWNLOADED || status == Result::QUEUED ||
				      status == Result::QUEUEDCANCELED,
			known);
		ASSERT_EQUALS(status == Result::CANCELED, canceled);
		ASSERT_FALSE(known && canceled);
		ASSERT_EQUALS(status == Result::NEW, !known && !canceled);
	}
}
