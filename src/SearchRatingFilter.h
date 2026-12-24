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

#ifndef SEARCH_RATING_FILTER_H
#define SEARCH_RATING_FILTER_H

#include <cstdint>

#include "SearchGroupFilter.h"

namespace SearchRatingFilter
{
constexpr bool IsFakeRating(std::uint64_t rating) noexcept
{
	// 1 is Invalid / Corrupt / Fake. 2 (Poor), no vote, and unknown values are not reports.
	return rating == 1;
}

template <typename Result> bool HidesGroup(bool enabled, const Result &result)
{
	if (!enabled) {
		return false;
	}
	const Result &root = SearchGroupFilter::GetRoot(result);
	// Match the WebUI's result-level rating. Aliases do not override the displayed rating;
	// existing Kad notes are already shared by result hash.
	return IsFakeRating(root.UserRating()) || root.HasFakeKadRating();
}
} // namespace SearchRatingFilter

#endif
