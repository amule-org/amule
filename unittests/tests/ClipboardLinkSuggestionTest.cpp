// Copyright (c) 2026 aMule Team
// SPDX-License-Identifier: GPL-2.0-or-later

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
