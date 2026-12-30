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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
//

#ifndef SOURCECOUNTTHRESHOLDS_H
#define SOURCECOUNTTHRESHOLDS_H

#include <algorithm>
#include <vector>

// The source counts below which a download counts as rare, then as common, recomputed by the
// download queue on every tick from the source count of each active download.
namespace SourceCountThresholds
{
constexpr int kRarityFactor = 4;    // The lowest quarter is rare.
constexpr int kNormalityFactor = 2; // Half of the others are common, the rest well sourced.

struct Thresholds
{
	int rare;
	int common;
};

// Only two order statistics of the counts are read, so two partial selections give the values a
// full sort did, in linear time: the queue sorted a linked list of every download's count ten
// times a second, which with tens of thousands of downloads was most of an idle core's work.
// The counts are reordered; they must not be empty.
inline Thresholds Compute(std::vector<int> &counts)
{
	const int n = static_cast<int>(counts.size());
	Thresholds t;
	if (n == 1) {
		// High anyway.
		t.rare = counts.front() + 1;
		t.common = t.rare + 1;
	} else if (n == 2) {
		// One high, one low (unless they're both 0, then both high).
		const int high = std::max(counts[0], counts[1]);
		t.rare = (high > 0) ? (high - 1) : 1;
		t.common = t.rare + 1;
	} else {
		const int rareCutPoint = n / kRarityFactor;
		const int commonCutPoint = (n - rareCutPoint) / kNormalityFactor;
		const std::vector<int>::iterator rare = counts.begin() + rareCutPoint;
		std::nth_element(counts.begin(), rare, counts.end());
		t.rare = (*rare > 0) ? (*rare - 1) : 1;
		// Everything after rare is at least as large, so the second selection only looks there.
		const std::vector<int>::iterator common = rare + commonCutPoint;
		std::nth_element(rare, common, counts.end());
		t.common = (*common > 0) ? (*common - 1) : 1;
	}
	return t;
}
} // namespace SourceCountThresholds
#endif
