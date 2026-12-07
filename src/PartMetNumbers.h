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

#ifndef PARTMETNUMBERS_H
#define PARTMETNUMBERS_H

#include <algorithm>
#include <functional>
#include <mutex>

// Hands out the numbers of the NNN.part.met files. Starting the search at 001 each time costs one
// stat per download already in the temp folder, so the search starts at a hint instead. The mutex
// makes the search and the hint update one step: downloads are also created off the main thread
// (the importer), and a .part.met appears only at its first save.
class CPartMetNumbers
{
public:
	// The lowest number at or above the hint for which `exists` is false.
	int Take(const std::function<bool(int)> &exists)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		int number = m_hint;
		while (exists(number)) {
			++number;
		}
		m_hint = number + 1;
		return number;
	}

	// The files of `number` are gone: it may be given out again.
	void Release(int number)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_hint = std::min(m_hint, number);
	}

private:
	std::mutex m_mutex;
	int m_hint = 1;
};

#endif // PARTMETNUMBERS_H
