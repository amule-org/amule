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

#ifndef CCTYPEASCIISCOPE_H
#define CCTYPEASCIISCOPE_H

#include "config.h" // Needed for HAVE_USELOCALE

#include <clocale>
#include <cstdlib>
#include <cstring>

// RAII helper that pins LC_CTYPE to "C" on the calling thread for the duration of its scope.
//
// Used to neutralise locale-dependent case folding around code paths that assume ASCII semantics.
// The motivating case is the Turkish I/i divergence in tr_TR, where libc and wxString routines fold
// ASCII 'I' to U+0131 (dotless i) instead of 'i'. That breaks:
//
//   - wxFileConfig's case-insensitive entry / group lookups, which bottom out at strcasecmp /
// wcscasecmp on POSIX, so the sorted m_aEntries array desyncs from its comparator across a locale
// switch and Write() appends duplicate keys (#852).
//   - Lowercasing of ISO 3166-1 alpha-2 country codes used to build embedded flag bitmap names
// ("IT" -> "it"), so the country flag does not render.
//
// Only LC_CTYPE is touched, so LC_MESSAGES (translations), LC_TIME (date formatting), LC_NUMERIC
// (numbers) and LC_COLLATE (sort orders such as filenames in list controls) stay locale-aware.
//
// Other threads keep their locale. Switching the process-wide one at runtime races with them:
// FreeBSD's setlocale() rewrites the global LC_CTYPE in place, so a concurrent mbstowcs() can call
// a NULL function pointer.
class CCtypeAsciiScope
{
public:
#ifdef HAVE_USELOCALE
	CCtypeAsciiScope()
	: m_locale(MakeAsciiCtype())
	, m_previous(m_locale ? uselocale(m_locale) : nullptr)
	{
	}

	~CCtypeAsciiScope()
	{
		if (m_locale) {
			uselocale(m_previous);
			freelocale(m_locale);
		}
	}
#else
	CCtypeAsciiScope()
	: m_saved(NULL)
#ifdef _WIN32
	// Makes the setlocale() calls below affect only this thread.
	, m_mode(_configthreadlocale(_ENABLE_PER_THREAD_LOCALE))
#endif
	{
		const char *current = std::setlocale(LC_CTYPE, NULL);
		if (current) {
			m_saved = strdup(current);
		}
		std::setlocale(LC_CTYPE, "C");
	}

	~CCtypeAsciiScope()
	{
		if (m_saved) {
			std::setlocale(LC_CTYPE, m_saved);
			std::free(m_saved);
		}
#ifdef _WIN32
		if (m_mode != -1) {
			_configthreadlocale(m_mode);
		}
#endif
	}
#endif

	CCtypeAsciiScope(const CCtypeAsciiScope &) = delete;
	CCtypeAsciiScope &operator=(const CCtypeAsciiScope &) = delete;

private:
#ifdef HAVE_USELOCALE
	// A copy of the thread's current locale with only LC_CTYPE replaced, or null on failure.
	static locale_t MakeAsciiCtype()
	{
		locale_t base = duplocale(uselocale(nullptr));
		if (!base) {
			return nullptr;
		}
		locale_t ascii = newlocale(LC_CTYPE_MASK, "C", base);
		if (!ascii) {
			freelocale(base);
		}
		return ascii;
	}

	locale_t m_locale;
	locale_t m_previous;
#else
	char *m_saved;
#ifdef _WIN32
	int m_mode;
#endif
#endif
};

#endif // CCTYPEASCIISCOPE_H
