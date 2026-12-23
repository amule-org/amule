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

#include "ClipboardLinkSuggestion.h"

#include <muleunit/test.h>

using namespace muleunit;

DECLARE_SIMPLE(ClipboardLinkSuggestion)

namespace
{
using State = ClipboardLinkSuggestion::LinkState;
const wxString file = "ed2k://|file|example.iso|123|d41d8cd98f00b204e9800998ecf8427e|/";
const wxString magnet = "magnet:?xt=urn:ed2k:d41d8cd98f00b204e9800998ecf8427e&xl=123";

State Classify(const wxString &link)
{
	if (link == file || link == magnet) {
		return State::Available;
	}
	return State::Invalid;
}
} // namespace

TEST(ClipboardLinkSuggestion, OffersOnceAndHandlesLineEndings)
{
	ClipboardLinkSuggestion suggestion;
	ASSERT_EQUALS(
		file + "\n" + magnet, suggestion.Offer(" \r\n" + file + "\r\n" + magnet + "\n", Classify));
	ASSERT_TRUE(suggestion.Offer(file + "\n" + magnet, Classify).empty());
	ASSERT_EQUALS(magnet, suggestion.Offer(magnet, Classify));
	ASSERT_TRUE(suggestion.Offer(magnet, Classify).empty());
}

TEST(ClipboardLinkSuggestion, RejectsUnrelatedTextAndMalformedCandidates)
{
	ClipboardLinkSuggestion suggestion;
	ASSERT_TRUE(suggestion.Offer("password or a private note", Classify).empty());
	ASSERT_TRUE(suggestion.Offer(file + "\nprivate note", Classify).empty());
	ASSERT_TRUE(suggestion.Offer("ed2k://bad", Classify).empty());
	ASSERT_TRUE(suggestion.Offer(file + "\n" + "magnet:invalid", Classify).empty());
	// The invalid mixed clipboard was never stored as an offer.
	ASSERT_EQUALS(file, suggestion.Offer(file, Classify));
}

TEST(ClipboardLinkSuggestion, OmitsQueuedLinksAndDoesNotReofferAfterClear)
{
	ClipboardLinkSuggestion suggestion;
	auto queued = [](const wxString &link) {
		return link == file ? State::AlreadyQueued : Classify(link);
	};
	ASSERT_EQUALS(magnet, suggestion.Offer(file + "\n" + magnet, queued));
	ASSERT_TRUE(suggestion.Offer(file + "\n" + magnet, queued).empty());
	ASSERT_TRUE(suggestion.Offer(file, queued).empty());
}

TEST(ClipboardLinkSuggestion, LimitsClipboardSizeAndLines)
{
	ClipboardLinkSuggestion suggestion;
	ASSERT_TRUE(suggestion.Offer(wxString('a', 65 * 1024), Classify).empty());
	wxString many;
	for (size_t i = 0; i < 65; ++i) {
		many += file + "\n";
	}
	ASSERT_TRUE(suggestion.Offer(many, Classify).empty());
	ASSERT_TRUE(suggestion.Offer(file + "\t" + magnet, Classify).empty());
	ASSERT_EQUALS(file, suggestion.Offer(file, Classify));
}
