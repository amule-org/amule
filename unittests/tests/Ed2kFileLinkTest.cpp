// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#include <muleunit/test.h>
#include "Ed2kFileLink.h"
#include <string>

using namespace muleunit;
DECLARE_SIMPLE(Ed2kFileLink)

TEST(Ed2kFileLink, ReadsTheHashAsLowercase)
{
	std::string hash;
	ASSERT_TRUE(webapi::Ed2kFileLinkHash(
		"ed2k://|file|Some%20File.iso|1234567|0123456789ABCDEF0123456789abcdef|/", hash));
	ASSERT_EQUALS(std::string("0123456789abcdef0123456789abcdef"), hash);
}

TEST(Ed2kFileLink, IgnoresWhatFollowsTheHash)
{
	std::string hash;
	ASSERT_TRUE(webapi::Ed2kFileLinkHash(
		"ED2K://|FILE|a|1|0123456789abcdef0123456789abcdef|h=ABCDEFGHIJKLMNOPQRSTUVWXYZ234567|/"
		"|sources,1.2.3.4:4662|/",
		hash));
	ASSERT_EQUALS(std::string("0123456789abcdef0123456789abcdef"), hash);
}

TEST(Ed2kFileLink, RefusesOtherLinksAndLeavesTheOutputAlone)
{
	const char *inputs[] = {
		"",
		"ed2k://|server|1.2.3.4|4661|/",
		"ed2k://|serverlist|http://example.org/list|/",
		"magnet:?xt=urn:ed2k:0123456789abcdef0123456789abcdef",
		"ed2k://|file|a|1|0123456789abcdef0123456789abcde|/",
		"ed2k://|file|a|1|0123456789abcdef0123456789abcdef0|/",
		"ed2k://|file|a|1|0123456789abcdef0123456789abcdeg|/",
		"ed2k://|file|a||0123456789abcdef0123456789abcdef|/",
		"ed2k://|file|a|0|0123456789abcdef0123456789abcdef|/",
		"ed2k://|file|a|000|0123456789abcdef0123456789abcdef|/",
		"ed2k://|file|a|abc|0123456789abcdef0123456789abcdef|/",
		"ed2k://|file|a|-5|0123456789abcdef0123456789abcdef|/",
		"ed2k://|file|a|1.5|0123456789abcdef0123456789abcdef|/",
		"ed2k://|file|a|1|0123456789abcdef0123456789abcdef",
		"ed2k://|file|a|1",
		"ed2k://|file|a",
		"ed2k://|file|",
	};
	for (const char *input : inputs) {
		std::string hash = "kept";
		ASSERT_FALSE(webapi::Ed2kFileLinkHash(input, hash));
		ASSERT_EQUALS(std::string("kept"), hash);
	}
}
