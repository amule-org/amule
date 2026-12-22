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

	// Manual Add links deliberately accepts extensions it doesn't understand. An automatic
	// suggestion must be narrower: the whole line has to be a file link, not a file link
	// followed by other clipboard text. The core parser still validates each accepted field.
	// Try literal delimiters first to preserve a filename's genuine "%7C" escape.
	static bool IsWholeEd2kFileLink(const wxString &uri)
	{
		if (HasOnlyFileLinkTokens(uri)) {
			return true;
		}
		wxString restored(uri);
		restored.Replace("%7C", "|");
		restored.Replace("%7c", "|");
		return restored != uri && HasOnlyFileLinkTokens(restored);
	}

	// Magnet names (including spaces) can be percent-escaped. Don't let the lenient
	// converter silently discard a bare query fragment or absorb trailing prose.
	static bool IsWholeMagnetLink(const wxString &uri)
	{
		if (!uri.Left(8).IsSameAs("magnet:?", false) || uri.size() <= 8) {
			return false;
		}
		for (wxUniChar c : uri) {
			if (c <= ' ' || c == 0x7f) {
				return false;
			}
		}
		wxStringTokenizer fields(uri.Mid(8), "&", wxTOKEN_RET_EMPTY_ALL);
		while (fields.HasMoreTokens()) {
			if (fields.GetNextToken().Find('=') <= 0) {
				return false;
			}
		}
		return true;
	}

private:
	static bool HasOnlyFileLinkTokens(const wxString &uri)
	{
		wxStringTokenizer fields(uri, "|", wxTOKEN_RET_EMPTY_ALL);
		if (fields.CountTokens() < 6 || !fields.GetNextToken().IsSameAs("ed2k://", false) ||
			!fields.GetNextToken().IsSameAs("file", false) || fields.GetNextToken().empty()) {
			return false;
		}
		const wxString size = fields.GetNextToken();
		const wxString hash = fields.GetNextToken();
		if (size.empty() || hash.size() != 32) {
			return false;
		}
		// Check the base field boundaries before trying percent-decoded delimiters.
		for (wxUniChar c : size) {
			if (c < '0' || c > '9') {
				return false;
			}
		}
		for (wxUniChar c : hash) {
			if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) {
				return false;
			}
		}
		bool terminated = false;
		while (fields.HasMoreTokens()) {
			const wxString field = fields.GetNextToken();
			terminated = field == "/";
			if (terminated) {
				continue;
			}
			const wxString lower = field.Lower();
			// A percent-encoded delimiter in metadata belongs to the decoded-token
			// pass. Otherwise the core parser's permissive retry could ignore a suffix.
			if (lower.Contains("%7c")) {
				return false;
			}
			if (!((lower.StartsWith("h=") && field.size() > 2) ||
				    (lower.StartsWith("p=") && field.size() > 2) ||
				    (lower.StartsWith("sources,") && field.size() > 8))) {
				return false;
			}
			// Unlike filenames, these URI fields should not contain literal whitespace.
			// The production parser performs the remaining validation of their values.
			for (wxUniChar c : field) {
				if (c <= ' ' || c == 0x7f) {
					return false;
				}
			}
		}
		return terminated;
	}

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
