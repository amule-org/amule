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
#include "A4AFSources.h"

using namespace muleunit;

typedef CRemoteA4AFSources::IDSet IDSet;

namespace
{
// What one reply links: the clients known so far, by file.
std::map<uint32_t, IDSet> Process(CRemoteA4AFSources &sources, const IDSet &known)
{
	std::map<uint32_t, IDSet> linked;
	sources.Process([&known](uint32_t client) { return known.count(client) != 0; },
		[&linked](uint32_t file, const IDSet &clients) { linked[file] = clients; });
	return linked;
}
} // namespace

DECLARE_SIMPLE(A4AFSources)

// The first reply names the files first, and an unchanged file does not come again.
TEST(A4AFSources, ListWaitsForItsClients)
{
	CRemoteA4AFSources sources;
	sources.Set(1, { 10, 11 });
	ASSERT_TRUE(Process(sources, {})[1].empty());
	ASSERT_TRUE((Process(sources, { 10 })[1] == IDSet{ 10 }));
	ASSERT_TRUE((Process(sources, { 10, 11, 12 })[1] == IDSet{ 10, 11 }));
	ASSERT_TRUE(Process(sources, { 10, 11, 12 }).empty());
}

TEST(A4AFSources, NewListReplacesTheOldOne)
{
	CRemoteA4AFSources sources;
	sources.Set(1, { 10, 11 });
	sources.Set(1, { 12 });
	sources.Set(2, {});
	std::map<uint32_t, IDSet> linked = Process(sources, { 10, 11, 12 });
	ASSERT_TRUE((linked[1] == IDSet{ 12 }));
	// An empty list is applied too: it removes the last A4AF source.
	ASSERT_EQUALS(1u, linked.count(2));
	ASSERT_TRUE(linked[2].empty());
}

TEST(A4AFSources, RemovedFileIsForgotten)
{
	CRemoteA4AFSources sources;
	sources.Set(1, { 10 });
	sources.Forget(1);
	ASSERT_TRUE(Process(sources, { 10 }).empty());
}

namespace
{
typedef std::set<std::pair<int, char>> Rows;

// Files 1, 2 and 3. askedFor gives the file of each source; 0 is none.
Rows RowsFor(const std::vector<int> &shown, const std::map<char, int> &askedFor)
{
	return A4AFRows<char>(
		shown,
		[&askedFor](int file) {
			std::set<char> sources;
			for (const auto &source : askedFor) {
				if (source.second != file) {
					sources.insert(source.first);
				}
			}
			return sources;
		},
		[&askedFor](char source) { return askedFor.at(source); });
}
} // namespace

TEST(A4AFSources, RowUnderEachShownFileTheSourceIsNotAskedFor)
{
	ASSERT_TRUE(RowsFor({}, { { 'a', 1 } }).empty());
	ASSERT_TRUE(RowsFor({ 1 }, { { 'a', 1 } }).empty());
	ASSERT_TRUE((RowsFor({ 2 }, { { 'a', 1 }, { 'b', 2 } }) == Rows{ { 2, 'a' } }));
	ASSERT_TRUE((RowsFor({ 1, 3 }, { { 'a', 2 } }) == Rows{ { 1, 'a' }, { 3, 'a' } }));
}

// Its row is under the file it is asked for.
TEST(A4AFSources, NoRowWhileTheAskedFileIsShown)
{
	ASSERT_TRUE(RowsFor({ 1, 2 }, { { 'a', 1 } }).empty());
	ASSERT_TRUE(RowsFor({ 1, 2, 3 }, { { 'a', 3 } }).empty());
}

// A client that left can still be in the list of a file that an older core did not send again.
TEST(A4AFSources, NoRowForASourceThatIsAskedForNothing)
{
	ASSERT_TRUE((RowsFor({ 2 }, { { 'a', 0 }, { 'b', 1 } }) == Rows{ { 2, 'b' } }));
}
