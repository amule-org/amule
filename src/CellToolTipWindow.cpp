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

#include "CellToolTipWindow.h"

#include <algorithm>

#include <wx/dcbuffer.h>
#include <wx/image.h>
#include <wx/settings.h>

#include "MuleColour.h" // Needed for MixColours

namespace
{
wxColour Background()
{
#ifdef __WXMSW__
	// Windows still reports the old yellow here, while its own tooltips look like a window.
	return wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
#else
	return wxSystemSettings::GetColour(wxSYS_COLOUR_INFOBK);
#endif
}

wxColour Foreground()
{
#ifdef __WXMSW__
	return wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
#else
	return wxSystemSettings::GetColour(wxSYS_COLOUR_INFOTEXT);
#endif
}

wxBitmap Tinted(const wxBitmap &bitmap, const wxColour &colour)
{
	wxImage image = bitmap.ConvertToImage();
	image.SetRGB(wxRect(image.GetSize()), colour.Red(), colour.Green(), colour.Blue());
	return wxBitmap(image, -1, bitmap.GetScaleFactor());
}
} // namespace

struct CCellToolTipWindow::Metrics
{
	wxSize padding;
	int icon = 0;
	int gap = 0;
	int lineHeight = 0;
	int lineGap = 0;
	int titleHeight = 0;
	int textX = 0;
	int valueX = 0;
	wxSize size;
};

CCellToolTipWindow::CCellToolTipWindow(wxWindow *parent)
: wxPopupWindow(parent, wxBORDER_NONE)
{
	SetBackgroundStyle(wxBG_STYLE_PAINT);
	Bind(wxEVT_PAINT, &CCellToolTipWindow::OnPaint, this);
}

CCellToolTipWindow::Metrics CCellToolTipWindow::Measure(wxDC &dc) const
{
	Metrics m;
	m.padding = FromDIP(wxSize(8, 6));
	m.icon = FromDIP(16);
	m.gap = FromDIP(6);
	m.lineGap = FromDIP(3);

	dc.SetFont(GetFont());
	m.lineHeight = std::max(m.icon, dc.GetCharHeight());
	const bool icons = std::any_of(m_tip.lines.begin(),
		m_tip.lines.end(),
		[](const CellToolTipLine &line) { return line.icon.IsOk(); });
	m.textX = m.padding.x + (icons ? m.icon + m.gap : 0);
	int labelWidth = 0;
	for (const CellToolTipLine &line : m_tip.lines) {
		if (!line.label.empty()) {
			labelWidth = std::max(labelWidth, dc.GetTextExtent(line.label).x);
		}
	}
	m.valueX = m.textX + (labelWidth > 0 ? labelWidth + m.gap : 0);

	int width = 0;
	int height = m.padding.y;
	if (!m_tip.title.empty()) {
		dc.SetFont(GetFont().Bold());
		const wxSize title = dc.GetTextExtent(m_tip.title);
		dc.SetFont(GetFont());
		width = m.padding.x + title.x;
		m.titleHeight = title.y;
		height += m.titleHeight;
		if (!m_tip.lines.empty()) {
			// A rule between the title and the lines, with room on both sides.
			height += 2 * m.lineGap + 1 + m.lineGap;
		}
	}
	for (const CellToolTipLine &line : m_tip.lines) {
		const int x = line.label.empty() ? m.textX : m.valueX;
		width = std::max(width, x + dc.GetTextExtent(line.text).x);
	}
	if (!m_tip.lines.empty()) {
		height += static_cast<int>(m_tip.lines.size()) * (m.lineHeight + m.lineGap) - m.lineGap;
	}
	m.size = wxSize(width + m.padding.x, height + m.padding.y);
	return m;
}

void CCellToolTipWindow::ShowAt(const CellToolTip &tip, const wxPoint &pointer)
{
	m_tip = tip;
	wxClientDC dc(this);
	SetClientSize(Measure(dc).size);
	// Below the pointer's arrow, as a native tooltip opens.
	Position(pointer, wxSize(0, FromDIP(20)));
	Refresh();
	if (!IsShown()) {
		Show();
	}
}

void CCellToolTipWindow::OnPaint(wxPaintEvent &WXUNUSED(event))
{
	wxAutoBufferedPaintDC dc(this);
	const Metrics m = Measure(dc);
	const wxColour back = Background();
	const wxColour text = Foreground();
	const wxColour border = MixColours(back, text, 0.3);

	dc.SetBackground(wxBrush(back));
	dc.Clear();
	dc.SetPen(wxPen(border));
	dc.SetBrush(*wxTRANSPARENT_BRUSH);
	dc.DrawRectangle(wxRect(GetClientSize()));
	dc.SetBackgroundMode(wxBRUSHSTYLE_TRANSPARENT);

	int y = m.padding.y;
	if (!m_tip.title.empty()) {
		dc.SetFont(GetFont().Bold());
		dc.SetTextForeground(text);
		dc.DrawText(m_tip.title, m.padding.x, y);
		dc.SetFont(GetFont());
		y += m.titleHeight;
		if (!m_tip.lines.empty()) {
			y += 2 * m.lineGap;
			dc.DrawLine(m.padding.x, y, GetClientSize().x - m.padding.x, y);
			y += 1 + m.lineGap;
		}
	}

	const wxColour labelColour = MixColours(text, back, 0.35);
	const int textOffset = (m.lineHeight - dc.GetCharHeight()) / 2;
	for (const CellToolTipLine &line : m_tip.lines) {
		if (line.icon.IsOk()) {
			wxBitmap bitmap = line.icon.GetBitmapFor(this);
			if (bitmap.IsOk()) {
				if (line.tintIcon) {
					bitmap = Tinted(bitmap, text);
				}
				const wxSize size = bitmap.GetLogicalSize();
				dc.DrawBitmap(bitmap,
					m.padding.x + (m.icon - size.x) / 2,
					y + (m.lineHeight - size.y) / 2,
					true);
			}
		}
		int x = m.textX;
		if (!line.label.empty()) {
			dc.SetTextForeground(labelColour);
			dc.DrawText(line.label, x, y + textOffset);
			x = m.valueX;
		}
		dc.SetTextForeground(text);
		dc.DrawText(line.text, x, y + textOffset);
		y += m.lineHeight + m.lineGap;
	}
}
