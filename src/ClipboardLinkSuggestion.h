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

	// Only offer when all non-empty lines start with and classify as file links.
	// Reject unrelated lines without remembering them.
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
