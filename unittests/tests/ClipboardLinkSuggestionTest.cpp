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

TEST(ClipboardLinkSuggestion, RequiresAWholeEd2kFileLink)
{
	using Suggestion = ClipboardLinkSuggestion;
	const wxString hash = "d41d8cd98f00b204e9800998ecf8427e";
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink(file));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink("ED2K://|FILE|name%7Cwith spaces|123|" + hash + "|/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink("ed2k://%7Cfile%7Cname%7C123%7C" + hash + "%7C/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink("ed2k://|file%7Cname|123|" + hash + "|/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink(
		"ed2k://%7Cfile%7Cname%257Cescaped%7C123%7C" + hash + "%7C/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink(file + "|sources,192.0.2.1:4662|/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink(
		"ed2k://|file|name|123|" + hash +
		"|h=ABCDEFGHIJKLMNOPQRSTUVWXYZ234567|/|sources,192.0.2.1:4662|/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink("ed2k://|file|name|123|" + hash + "|p=" + hash + "|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + " unrelated note|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "|private-note|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "|unknown=private|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "%7Cprivate%7C/"));
	ASSERT_FALSE(
		Suggestion::IsWholeEd2kFileLink(file + "|h=ABCDEFGHIJKLMNOPQRSTUVWXYZ234567%7Cprivate|/"));
	ASSERT_TRUE(Suggestion::IsWholeEd2kFileLink(file + "|sources,192.0.2.1:4662%7C/"));

	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink("ed2k://|file|name|123|" + hash + "|private note|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "|sources,private note:4662|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "|h=|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "|p=|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink(file + "|sources,|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink("ed2k://|server|192.0.2.1|4662|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink("ed2k://|file||123|" + hash + "|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink("ed2k://|file|name|oops|" + hash + "|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink("ed2k://|file|name|123|bad-hash|/"));
	ASSERT_FALSE(Suggestion::IsWholeEd2kFileLink("ed2k://|file|name|123|" + hash + "|"));
}

TEST(ClipboardLinkSuggestion, RequiresAWholeMagnetLink)
{
	using Suggestion = ClipboardLinkSuggestion;
	ASSERT_TRUE(Suggestion::IsWholeMagnetLink(magnet));
	ASSERT_TRUE(Suggestion::IsWholeMagnetLink(magnet + "&dn=name%20with%20spaces%7Cescaped"));
	ASSERT_TRUE(
		Suggestion::IsWholeMagnetLink("MAGNET:?xt=urn:ed2k:d41d8cd98f00b204e9800998ecf8427e&xl=123"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink(magnet + " unrelated note"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink(magnet + "&dn=name unrelated note"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink(magnet + "&private-note"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink(magnet + "&=private"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink(magnet + "&"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink(
		"magnet:private?xt=urn:ed2k:d41d8cd98f00b204e9800998ecf8427e&xl=123"));
	ASSERT_FALSE(Suggestion::IsWholeMagnetLink("magnet:?"));
}
