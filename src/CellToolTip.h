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

#ifndef CELLTOOLTIP_H
#define CELLTOOLTIP_H

#include <vector>

#include <wx/arrstr.h>
#include <wx/bmpbndl.h>
#include <wx/string.h>

//! One line of a list cell's tooltip.
struct CellToolTipLine
{
	//! Drawn 16 DIP high in front of the line; empty for none.
	wxBitmapBundle icon;
	//! Recolour the icon to the text colour, for one-colour glyphs.
	bool tintIcon = false;
	//! With its colon, as LabelWithColon() writes it. Empty to give `text` the whole line.
	wxString label;
	wxString text;
};

//! What a list shows over a cell: an optional bold title, then one line per fact.
struct CellToolTip
{
	wxString title;
	std::vector<CellToolTipLine> lines;

	bool empty() const { return title.empty() && lines.empty(); }

	//! The tooltip as plain text. Two tooltips with the same text show the same thing.
	wxString ToText() const
	{
		wxString text = title;
		for (const CellToolTipLine &line : lines) {
			if (!text.empty()) {
				text += '\n';
			}
			text += line.label.empty() ? line.text : line.label + " " + line.text;
		}
		return text;
	}

	//! One text-only line per line of `text`.
	static CellToolTip FromText(const wxString &text)
	{
		CellToolTip tip;
		if (!text.empty()) {
			for (const wxString &part : wxSplit(text, '\n', 0)) {
				CellToolTipLine line;
				line.text = part;
				tip.lines.push_back(line);
			}
		}
		return tip;
	}
};

#endif // CELLTOOLTIP_H
