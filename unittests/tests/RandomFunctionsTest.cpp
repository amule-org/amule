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

#include "RandomFunctions.h"

#include <algorithm>
#include <array>
#include <thread>
#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(RandomFunctions)

// Two threads inside the pool at once can both get the same block.
TEST(RandomFunctions, ThreadsNeverDrawTheSameBlock)
{
	using Block = std::array<uint8_t, 16>;
	constexpr size_t kThreads = 4;
	constexpr size_t kBlocks = 100000;

	std::vector<Block> blocks(kThreads * kBlocks);
	std::vector<std::thread> threads;
	for (size_t t = 0; t < kThreads; ++t) {
		threads.emplace_back([&blocks, t] {
			for (size_t i = 0; i < kBlocks; ++i) {
				Block &block = blocks[t * kBlocks + i];
				GetRandomBlock(block.data(), block.size());
			}
		});
	}
	for (std::thread &thread : threads) {
		thread.join();
	}

	std::sort(blocks.begin(), blocks.end());
	ASSERT_TRUE(std::adjacent_find(blocks.begin(), blocks.end()) == blocks.end());
}
