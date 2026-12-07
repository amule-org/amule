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
#include "PartMetNumbers.h"
#include <set>

using namespace muleunit;

namespace
{
// The temp folder: the numbers whose .part.met exists, and how many times it was asked.
struct Folder
{
	std::set<int> files;
	int asked = 0;

	// Takes a number the way CreatePartFile does, and creates its file.
	int Take(CPartMetNumbers &numbers)
	{
		asked = 0;
		const int number = numbers.Take([this](int n) {
			++asked;
			return files.count(n) != 0;
		});
		files.insert(number);
		return number;
	}

	// Removes the file and gives its number back.
	void Release(CPartMetNumbers &numbers, int number)
	{
		files.erase(number);
		numbers.Release(number);
	}
};
} // namespace

DECLARE_SIMPLE(PartMetNumbers)

TEST(PartMetNumbers, FirstNumberIsOne)
{
	CPartMetNumbers numbers;
	Folder folder;
	ASSERT_EQUALS(1, folder.Take(numbers));
}

TEST(PartMetNumbers, SearchStartsAtTheHint)
{
	CPartMetNumbers numbers;
	Folder folder;
	for (int i = 1; i <= 500; ++i) {
		ASSERT_EQUALS(i, folder.Take(numbers));
		// One check for the number given out: nothing below it is looked at again.
		ASSERT_EQUALS(1, folder.asked);
	}
}

TEST(PartMetNumbers, LowestReleasedNumberIsGivenOutFirst)
{
	CPartMetNumbers numbers;
	Folder folder;
	for (int i = 1; i <= 6; ++i) {
		folder.Take(numbers);
	}
	folder.Release(numbers, 4);
	folder.Release(numbers, 2);
	folder.Release(numbers, 5);

	ASSERT_EQUALS(2, folder.Take(numbers));
	ASSERT_EQUALS(4, folder.Take(numbers));
	ASSERT_EQUALS(5, folder.Take(numbers));
	ASSERT_EQUALS(7, folder.Take(numbers));
}

TEST(PartMetNumbers, ReleaseAboveTheHintChangesNothing)
{
	CPartMetNumbers numbers;
	Folder folder;
	for (int i = 1; i <= 3; ++i) {
		folder.Take(numbers);
	}
	numbers.Release(10);

	ASSERT_EQUALS(4, folder.Take(numbers));
	ASSERT_EQUALS(1, folder.asked);
}

TEST(PartMetNumbers, ExistingNameIsSkipped)
{
	CPartMetNumbers numbers;
	Folder folder;
	folder.files = { 1, 2, 3, 5 };
	ASSERT_EQUALS(4, folder.Take(numbers));
	// 6 appears behind the hint's back, as a file put there by hand would.
	folder.files.insert(6);
	ASSERT_EQUALS(7, folder.Take(numbers));
}
