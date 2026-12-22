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
#include "MediaExecutableSignature.h"

#include <array>

using namespace muleunit;
using MediaExecutableSignature::LooksExecutable;

DECLARE_SIMPLE(MediaExecutableSignature)

TEST(MediaExecutableSignature, RecognizesBoundedPE)
{
	std::array<std::uint8_t, MediaExecutableSignature::PrefixLimit> pe{};
	pe[0] = 'M';
	pe[1] = 'Z';
	pe[0x3c] = 128;
	pe[128] = 'P';
	pe[129] = 'E';
	ASSERT_TRUE(LooksExecutable(pe.data(), pe.size()));
	ASSERT_FALSE(LooksExecutable(pe.data(), 131));
	ASSERT_FALSE(LooksExecutable(pe.data(), 2));

	pe[130] = 1;
	ASSERT_FALSE(LooksExecutable(pe.data(), pe.size()));
	pe[130] = 0;
	pe[0x3c] = pe[0x3d] = pe[0x3e] = pe[0x3f] = 0xff;
	ASSERT_FALSE(LooksExecutable(pe.data(), pe.size()));

	pe[0x3c] = 0xfc;
	pe[0x3d] = 0x0f;
	pe[0x3e] = pe[0x3f] = 0;
	pe[4092] = 'P';
	pe[4093] = 'E';
	ASSERT_TRUE(LooksExecutable(pe.data(), pe.size()));
}

TEST(MediaExecutableSignature, RecognizesELF)
{
	std::array<std::uint8_t, 16> elf{ 0x7f, 'E', 'L', 'F', 2, 1, 1 };
	ASSERT_TRUE(LooksExecutable(elf.data(), elf.size()));
	elf[4] = 1;
	elf[5] = 2;
	ASSERT_TRUE(LooksExecutable(elf.data(), elf.size()));
	elf[5] = 0;
	ASSERT_FALSE(LooksExecutable(elf.data(), elf.size()));
	ASSERT_FALSE(LooksExecutable(elf.data(), 4));
}

TEST(MediaExecutableSignature, RecognizesThinMachO)
{
	std::array<std::uint8_t, 32> macho{ 0xcf, 0xfa, 0xed, 0xfe };
	macho[12] = 2;
	ASSERT_TRUE(LooksExecutable(macho.data(), macho.size()));
	ASSERT_FALSE(LooksExecutable(macho.data(), 28));
	macho = { 0xfe, 0xed, 0xfa, 0xce };
	macho[15] = 2;
	ASSERT_TRUE(LooksExecutable(macho.data(), 28));
	macho[15] = 0;
	ASSERT_FALSE(LooksExecutable(macho.data(), 28));
}

TEST(MediaExecutableSignature, DistinguishesUniversalMachOFromJava)
{
	std::array<std::uint8_t, 8> header{ 0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 1 };
	ASSERT_TRUE(LooksExecutable(header.data(), header.size()));
	ASSERT_FALSE(LooksExecutable(header.data(), header.size() - 1));
	header[3] = 0xbf;
	header[7] = 44;
	ASSERT_TRUE(LooksExecutable(header.data(), header.size()));
	header[7] = 0;
	ASSERT_FALSE(LooksExecutable(header.data(), header.size()));
	header[4] = 1;
	ASSERT_FALSE(LooksExecutable(header.data(), header.size()));

	header = { 0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 45 };
	ASSERT_FALSE(LooksExecutable(header.data(), header.size()));
	header[7] = 65;
	ASSERT_FALSE(LooksExecutable(header.data(), header.size()));
	header = { 0xbe, 0xba, 0xfe, 0xca, 1, 0, 0, 0 };
	ASSERT_FALSE(LooksExecutable(header.data(), header.size()));
}

TEST(MediaExecutableSignature, LeavesOtherHeadersUnknown)
{
	const std::array<std::uint8_t, 32> mp4{ 0, 0, 0, 24, 'f', 't', 'y', 'p' };
	const std::array<std::uint8_t, 32> jpeg{ 0xff, 0xd8, 0xff, 0xe0 };
	const std::array<std::uint8_t, 32> mp3{ 'I', 'D', '3', 4 };
	const std::array<std::uint8_t, 32> empty{};
	for (const auto &header : { mp4, jpeg, mp3, empty }) {
		ASSERT_FALSE(LooksExecutable(header.data(), header.size()));
	}
	ASSERT_FALSE(LooksExecutable(nullptr, 0));
}
