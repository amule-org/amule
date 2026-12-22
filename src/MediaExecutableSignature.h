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

#ifndef MEDIAEXECUTABLESIGNATURE_H
#define MEDIAEXECUTABLESIGNATURE_H

#include <cstddef>
#include <cstdint>

namespace MediaExecutableSignature
{

// A cheap, bounded preflight, not an antivirus scan or a validation of media.
// Recognize only distinctive executable/object headers; an unrecognized header
// is not evidence that the file is safe. PE headers outside the prefix are unknown.
constexpr std::size_t PrefixLimit = 4096;

inline constexpr std::uint32_t Read32(const std::uint8_t *p, bool littleEndian)
{
	return littleEndian ? std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
				      (std::uint32_t(p[3]) << 24)
			    : (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
				      (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

inline constexpr bool LooksExecutable(const std::uint8_t *p, std::size_t size)
{
	if (!p || size < 4) {
		return false;
	}
	// MZ alone is not sufficient. The little-endian e_lfanew must point to a PE
	// signature in the prefix, without overflowing or pointing into the DOS header.
	if (size >= 64 && p[0] == 'M' && p[1] == 'Z') {
		const auto offset = Read32(p + 0x3c, true);
		return offset >= 64 && offset <= size - 4 && p[offset] == 'P' && p[offset + 1] == 'E' &&
		       p[offset + 2] == 0 && p[offset + 3] == 0;
	}
	// ELF: magic plus the defined class, encoding and version fields.
	if (size >= 16 && p[0] == 0x7f && p[1] == 'E' && p[2] == 'L' && p[3] == 'F') {
		return (p[4] == 1 || p[4] == 2) && (p[5] == 1 || p[5] == 2) && p[6] == 1;
	}
	// Universal Mach-O headers are stored big-endian. The 32-bit magic is
	// shared with Java class files, whose major version starts at 45. A
	// small, nonzero architecture count distinguishes the likely headers.
	if (size >= 8) {
		const auto magic = Read32(p, false);
		if (magic == 0xcafebabe || magic == 0xcafebabf) {
			const auto architectures = Read32(p + 4, false);
			return architectures >= 1 && architectures <= 44;
		}
	}
	// Thin Mach-O headers.
	if (size >= 28) {
		const auto magic = Read32(p, false);
		const bool little = magic == 0xcefaedfe || magic == 0xcffaedfe;
		const bool big = magic == 0xfeedface || magic == 0xfeedfacf;
		const bool wide = magic == 0xcffaedfe || magic == 0xfeedfacf;
		if ((little || big) && (!wide || size >= 32)) {
			const auto fileType = Read32(p + 12, little);
			return fileType == 2 || fileType == 6 || fileType == 8; // execute, dylib, bundle
		}
	}
	return false;
}

} // namespace MediaExecutableSignature

#endif // MEDIAEXECUTABLESIGNATURE_H
