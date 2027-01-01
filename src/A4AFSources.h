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

#ifndef A4AF_SOURCES_H
#define A4AF_SOURCES_H

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>
#include <utility>
#include <vector>

// The A4AF rows of the source list, as (file, source), for the files it shows. A source gets none
// while the file it is asked for is shown too. shown is sorted; sourcesOf(file) gives the A4AF
// sources of a file, askedFor(source) the file that source is asked for.
template <typename Source, typename File, typename SourcesOf, typename AskedFor>
std::set<std::pair<File, Source>> A4AFRows(
	const std::vector<File> &shown, SourcesOf sourcesOf, AskedFor askedFor)
{
	std::set<std::pair<File, Source>> rows;
	for (const File &file : shown) {
		for (const Source &source : sourcesOf(file)) {
			const File asked = askedFor(source);
			if (asked && !std::binary_search(shown.begin(), shown.end(), asked)) {
				rows.emplace(file, source);
			}
		}
	}
	return rows;
}

// The A4AF clients the core names for each download. An EC reply carries the files before the
// clients, and a file comes again only when it changes, so a list stays here until all of its
// clients are known.
class CRemoteA4AFSources
{
public:
	typedef std::set<uint32_t> IDSet;

	void Set(uint32_t file, IDSet clients) { m_lists[file] = std::move(clients); }
	void Forget(uint32_t file) { m_lists.erase(file); }

	// Calls apply(file, clients) with the clients of each list that isKnown(client) accepts.
	template <typename Known, typename Apply> void Process(Known isKnown, Apply apply)
	{
		for (auto it = m_lists.begin(); it != m_lists.end();) {
			IDSet known;
			for (uint32_t client : it->second) {
				if (isKnown(client)) {
					known.insert(client);
				}
			}
			apply(it->first, known);
			it = known.size() == it->second.size() ? m_lists.erase(it) : std::next(it);
		}
	}

private:
	std::map<uint32_t, IDSet> m_lists;
};

#endif // A4AF_SOURCES_H
