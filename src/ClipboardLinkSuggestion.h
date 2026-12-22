// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#ifndef CLIPBOARDLINKSUGGESTION_H
#define CLIPBOARDLINKSUGGESTION_H

#include <wx/string.h>
#include <wx/tokenzr.h>

class ClipboardLinkSuggestion
{
public:
	enum class LinkState
	{
		Invalid,
		AlreadyQueued,
		Available
	};

	// Only offer an entire clipboard consisting of links. Never retain unrelated clipboard
	// text, and don't turn a copied paragraph into a download candidate.
	template <typename Classify> wxString Offer(const wxString &clipboard, Classify classify)
	{
		if (clipboard.empty() || clipboard.size() > 64 * 1024) {
			return {};
		}
		wxString normalized, available;
		wxStringTokenizer lines(clipboard, "\r\n", wxTOKEN_STRTOK);
		size_t count = 0;
		while (lines.HasMoreTokens()) {
			wxString link = lines.GetNextToken();
			link.Trim(true).Trim(false);
			if (link.empty()) {
				continue;
			}
			if (++count > 64 || (!link.Left(7).IsSameAs("ed2k://", false) &&
						    !link.Left(7).IsSameAs("magnet:", false))) {
				return {};
			}
			for (wxUniChar c : link) {
				if (c < ' ' || c == 0x7f) {
					return {};
				}
			}
			const LinkState state = classify(link);
			if (state == LinkState::Invalid) {
				return {};
			}
			Append(normalized, link);
			if (state == LinkState::Available) {
				Append(available, link);
			}
		}
		if (available.empty() || normalized == m_lastOffered) {
			return {};
		}
		// Remember only valid link content, in memory, for this window's lifetime.
		m_lastOffered = normalized;
		return available;
	}

private:
	static void Append(wxString &list, const wxString &link)
	{
		if (!list.empty()) {
			list += "\n";
		}
		list += link;
	}
	wxString m_lastOffered;
};

#endif
