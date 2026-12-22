// Copyright (c) 2026 aMule Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "MediaExecutableSignature.h"

#include <array>
#include <iostream>

using MediaExecutableSignature::LooksExecutable;

int main()
{
	int failures = 0;
	const auto check = [&](bool condition, const char *description) {
		if (!condition) {
			std::cerr << "FAIL: " << description << '\n';
			++failures;
		}
	};

	std::array<std::uint8_t, MediaExecutableSignature::PrefixLimit> pe{};
	pe[0] = 'M';
	pe[1] = 'Z';
	pe[0x3c] = 128;
	pe[128] = 'P';
	pe[129] = 'E';
	check(LooksExecutable(pe.data(), pe.size()), "PE signature");
	check(!LooksExecutable(pe.data(), 131), "truncated PE signature");
	check(!LooksExecutable(pe.data(), 2), "MZ alone");
	pe[130] = 1;
	check(!LooksExecutable(pe.data(), pe.size()), "wrong PE signature");
	pe[130] = 0;
	pe[0x3c] = 0xff;
	pe[0x3d] = 0xff;
	pe[0x3e] = 0xff;
	pe[0x3f] = 0xff;
	check(!LooksExecutable(pe.data(), pe.size()), "out-of-range PE offset");
	pe[0x3c] = 0xfc;
	pe[0x3d] = 0x0f;
	pe[0x3e] = pe[0x3f] = 0;
	pe[4092] = 'P';
	pe[4093] = 'E';
	check(LooksExecutable(pe.data(), pe.size()), "last valid PE offset");

	std::array<std::uint8_t, 16> elf{ 0x7f, 'E', 'L', 'F', 2, 1, 1 };
	check(LooksExecutable(elf.data(), elf.size()), "ELF 64-bit little-endian");
	elf[4] = 1;
	elf[5] = 2;
	check(LooksExecutable(elf.data(), elf.size()), "ELF 32-bit big-endian");
	elf[5] = 0;
	check(!LooksExecutable(elf.data(), elf.size()), "invalid ELF encoding");
	check(!LooksExecutable(elf.data(), 4), "truncated ELF");

	std::array<std::uint8_t, 32> macho{ 0xcf, 0xfa, 0xed, 0xfe };
	macho[12] = 2;
	check(LooksExecutable(macho.data(), macho.size()), "little-endian Mach-O executable");
	check(!LooksExecutable(macho.data(), 28), "truncated 64-bit Mach-O");
	macho = { 0xfe, 0xed, 0xfa, 0xce };
	macho[15] = 2;
	check(LooksExecutable(macho.data(), 28), "big-endian Mach-O executable");
	macho[15] = 0;
	check(!LooksExecutable(macho.data(), 28), "unknown Mach-O type");

	const std::array<std::uint8_t, 32> java{ 0xca, 0xfe, 0xba, 0xbe };
	const std::array<std::uint8_t, 32> mp4{ 0, 0, 0, 24, 'f', 't', 'y', 'p' };
	const std::array<std::uint8_t, 32> jpeg{ 0xff, 0xd8, 0xff, 0xe0 };
	const std::array<std::uint8_t, 32> mp3{ 'I', 'D', '3', 4 };
	const std::array<std::uint8_t, 32> empty{};
	for (const auto &header : { java, mp4, jpeg, mp3, empty }) {
		check(!LooksExecutable(header.data(), header.size()), "nonmatching header is unknown");
	}
	check(!LooksExecutable(nullptr, 0), "no data");

	return failures ? 1 : 0;
}
