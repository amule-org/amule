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

#include <algorithm>
#include <cstdint>

namespace SearchRatingFilter
{
constexpr bool IsPoorOrInvalid(std::uint64_t rating) noexcept
{
	// 1 is Invalid / Corrupt / Fake and 2 is Poor (see GetRateString). An absent
	// vote (0), a text-only comment, and unrecognized values are not negative votes.
	return rating == 1 || rating == 2;
}

template <typename Result> bool HidesGroup(bool enabled, const Result &result)
{
	if (!enabled) {
		return false;
	}
	const Result *root = result.GetParent();
	if (root == nullptr) {
		root = &result;
	}
	const auto isRatedPoorly = [](const Result *row) {
		return IsPoorOrInvalid(row->UserRating()) || row->HasPoorOrInvalidKadRating();
	};
	// Aliases in a search group represent the same file. A low vote on any
	// alias matters even when the displayed average is higher.
	const auto &aliases = root->GetChildren();
	return isRatedPoorly(root) || std::any_of(aliases.begin(), aliases.end(), isRatedPoorly);
}
} // namespace SearchRatingFilter

#endif
