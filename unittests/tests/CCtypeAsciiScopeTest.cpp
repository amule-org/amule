//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

#include "CCtypeAsciiScope.h"

#include <clocale>
#include <cstdlib>
#include <cwctype>
#include <future>
#include <initializer_list>
#include <iostream>
#include <string>
#include <thread>

using namespace muleunit;

namespace
{

// Sets the global LC_CTYPE to the first available UTF-8 locale in names and restores the old one
// on exit.
class CUtf8Ctype
{
public:
	explicit CUtf8Ctype(std::initializer_list<const char *> names = { "C.UTF-8", "en_US.UTF-8", ".UTF8" })
	: m_saved(std::setlocale(LC_CTYPE, nullptr))
	, m_ok(false)
	{
		for (const char *name : names) {
			if (std::setlocale(LC_CTYPE, name) && MB_CUR_MAX > 1) {
				m_ok = true;
				break;
			}
		}
		if (!m_ok) {
			std::cerr << "Locale unavailable; skipping\n";
		}
	}

	~CUtf8Ctype() { std::setlocale(LC_CTYPE, m_saved.c_str()); }

	bool IsOk() const { return m_ok; }

private:
	std::string m_saved;
	bool m_ok;
};

} // namespace

DECLARE_SIMPLE(CCtypeAsciiScope)

TEST(CCtypeAsciiScope, PinsCtypeAndRestoresIt)
{
	CUtf8Ctype utf8;
	if (!utf8.IsOk()) {
		return;
	}
	{
		CCtypeAsciiScope outer;
		ASSERT_EQUALS(1u, static_cast<unsigned>(MB_CUR_MAX));
		{
			CCtypeAsciiScope inner;
			ASSERT_EQUALS(1u, static_cast<unsigned>(MB_CUR_MAX));
		}
		ASSERT_EQUALS(1u, static_cast<unsigned>(MB_CUR_MAX));
	}
	ASSERT_TRUE(MB_CUR_MAX > 1);
}

// A scope on one thread must not change the locale another thread converts with (#2756).
TEST(CCtypeAsciiScope, LeavesOtherThreadsAlone)
{
	CUtf8Ctype utf8;
	if (!utf8.IsOk()) {
		return;
	}
	const std::string before = std::setlocale(LC_CTYPE, nullptr);

	std::promise<void> entered;
	std::promise<void> release;
	unsigned scopedMax = 0;
	std::thread worker([&] {
		CCtypeAsciiScope scope;
		scopedMax = static_cast<unsigned>(MB_CUR_MAX);
		entered.set_value();
		release.get_future().wait();
	});
	entered.get_future().wait();

	const std::string during = std::setlocale(LC_CTYPE, nullptr);
	const unsigned mainMax = static_cast<unsigned>(MB_CUR_MAX);
	wchar_t wide[4];
	const size_t converted = std::mbstowcs(wide, "\xc3\xa9", 4); // "é" in UTF-8
	release.set_value();
	worker.join();

	ASSERT_EQUALS(1u, scopedMax);
	ASSERT_EQUALS(before, during);
	ASSERT_TRUE(mainMax > 1);
	ASSERT_EQUALS(static_cast<size_t>(1), converted);
}

// What the scope is for: Turkish folds ASCII 'I' to U+0131 (dotless i).
TEST(CCtypeAsciiScope, FoldsAsciiUnderTurkish)
{
	CUtf8Ctype turkish({ "tr_TR.UTF-8", "tr_TR.utf8", "tr-TR.UTF8" });
	if (!turkish.IsOk()) {
		return;
	}
	if (std::towlower(L'I') == L'i') {
		std::cerr << "Locale does not fold I to U+0131; skipping\n";
		return;
	}
	CCtypeAsciiScope scope;
	ASSERT_EQUALS(static_cast<unsigned>(L'i'), static_cast<unsigned>(std::towlower(L'I')));
}
