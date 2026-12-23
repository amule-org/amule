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

#ifndef REHASHDELAY_H
#define REHASHDELAY_H

#include <algorithm>
#include <ctime>
#include <iterator>
#include <unordered_map>
#include <vector>
#include <wx/string.h>

#include "Types.h"

// When to hash a changed shared file again. Each hash reads the whole file, so one that another
// program is still writing has to stay unchanged for a while first. The wait doubles after each
// hash, so a file written now and then is not read again after every write either.
class CRehashDelay
{
public:
	static constexpr uint64 kFirstQuietMs = 10 * 1000;
	static constexpr uint64 kMaxQuietMs = 60 * 60 * 1000;

	enum class DiskState
	{
		Read,
		Unreadable, // On Windows, while another program holds the file.
		Gone,
	};

	// The file no longer matches its last hash; `date` and `size` are the ones on the disk. The
	// wait counts from the last change. True when it starts, false when it goes on.
	bool OnChanged(const wxString &key, const wxString &path, time_t date, sint64 size, uint64 now)
	{
		Entry &entry = m_entries[key];
		const bool starts = !entry.waiting;
		if (starts || date != entry.date || size != entry.size) {
			entry.path = path;
			entry.date = date;
			entry.size = size;
			entry.since = now;
			entry.waiting = true;
		}
		return starts;
	}

	bool IsWaiting(const wxString &key) const
	{
		const auto it = m_entries.find(key);
		return it != m_entries.end() && it->second.waiting;
	}

	// The files to hash now. `stat(path, date, size)` reads the disk and returns a DiskState. The
	// watcher's events are not enough: they are held back while they keep coming, and there are
	// none with the watcher off.
	template <typename Stat> std::vector<wxString> TakeDue(uint64 now, Stat stat)
	{
		std::vector<wxString> due;
		for (auto it = m_entries.begin(); it != m_entries.end();) {
			Entry &entry = it->second;
			const uint64 elapsed = now - entry.since;
			if (!entry.waiting) {
				it = elapsed >= kMaxQuietMs ? m_entries.erase(it) : std::next(it);
				continue;
			}
			if (elapsed >= entry.quietMs) {
				time_t date = 0;
				sint64 size = 0;
				const DiskState state = stat(entry.path, date, size);
				if (state == DiskState::Gone) {
					it = m_entries.erase(it);
					continue;
				}
				entry.since = now;
				if (state == DiskState::Read) {
					if (date == entry.date && size == entry.size) {
						entry.waiting = false;
						entry.quietMs = std::min(entry.quietMs * 2, kMaxQuietMs);
						due.push_back(entry.path);
					} else {
						entry.date = date;
						entry.size = size;
					}
				}
			}
			++it;
		}
		return due;
	}

	// Drops the files whose key matches, such as those of a folder no longer shared.
	template <typename Match> void ForgetIf(Match match)
	{
		for (auto it = m_entries.begin(); it != m_entries.end();) {
			it = match(it->first) ? m_entries.erase(it) : std::next(it);
		}
	}

	void Clear() { m_entries.clear(); }

private:
	struct Entry
	{
		wxString path;
		time_t date = 0;
		sint64 size = 0;
		uint64 quietMs = kFirstQuietMs;
		// Start of the current wait, or the time of the last hash.
		uint64 since = 0;
		bool waiting = false;
	};
	std::unordered_map<wxString, Entry> m_entries;
};

#endif // REHASHDELAY_H
