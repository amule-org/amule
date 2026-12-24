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

#ifndef SEARCH_GROUP_FILTER_H
#define SEARCH_GROUP_FILTER_H

namespace SearchGroupFilter
{
template <typename Result> const Result &GetRoot(const Result &result)
{
	const Result *root = result.GetParent();
	return root == nullptr ? result : *root;
}

// Canceled results are handled by a separate filter; queued-again results are known.
template <typename Result> bool IsKnown(const Result &result)
{
	const auto status = result.GetDownloadStatus();
	return status != Result::NEW && status != Result::CANCELED;
}
} // namespace SearchGroupFilter

#endif
