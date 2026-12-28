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

// The backtrace functions contain modified code from libYaMa, (c) Venkatesha Murthy G.
// You can check libYaMa at http://personal.pavanashree.org/libyama/

#include "RandomFunctions.h" // Interface declarations
#include "CryptoPP_Inc.h"    // Needed for Crypto functions

#include <mutex>

void GetRandomBlock(uint8_t *buffer, size_t length)
{
	// The upload thread draws too, and the pool has no lock of its own.
	static std::mutex mutex;
	static CryptoPP::AutoSeededRandomPool pool;

	const std::lock_guard<std::mutex> lock(mutex);
	pool.GenerateBlock(buffer, length);
}

template <typename T> static T GetRandomInteger()
{
	T value;
	GetRandomBlock(reinterpret_cast<uint8_t *>(&value), sizeof(value));
	return value;
}

uint8_t GetRandomUint8()
{
	return GetRandomInteger<uint8_t>();
}

uint16_t GetRandomUint16()
{
	return GetRandomInteger<uint16_t>();
}

uint32_t GetRandomUint32()
{
	return GetRandomInteger<uint32_t>();
}

uint64_t GetRandomUint64()
{
	return GetRandomInteger<uint64_t>();
}

namespace Kademlia
{
CUInt128 GetRandomUint128()
{
	uint8_t randomBytes[16];
	GetRandomBlock(randomBytes, sizeof(randomBytes));
	return CUInt128(randomBytes);
}
} // namespace Kademlia

// File_checked_for_headers
