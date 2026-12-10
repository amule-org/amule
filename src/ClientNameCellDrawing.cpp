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

#include "ClientNameCell.h"

#include <optional>

#include <wx/dc.h>
#include <wx/image.h>
#include <protocol/ed2k/ClientSoftware.h>
#include "Constants.h"
#include "DataToText.h"     // Needed for DownloadStateToStr
#include "OtherFunctions.h" // Needed for LabelWithColon
#include "amuleDlg.h"       // ClientSkinEnum

wxBitmap CClientImages::GetBitmap(size_t index, const wxSize &logicalSize, double contentScale) const
{
	if (index >= m_bundles.size()) {
		return wxNullBitmap;
	}
	const auto key = std::make_tuple(index, logicalSize.x, logicalSize.y, contentScale);
	const auto cached = m_bitmaps.find(key);
	if (cached != m_bitmaps.end()) {
		return cached->second;
	}
	wxBitmap bitmap = m_bundles[index].GetBitmap(
		wxSize(wxRound(logicalSize.x * contentScale), wxRound(logicalSize.y * contentScale)));
	if (bitmap.IsOk()) {
		bitmap.SetScaleFactor(contentScale);
	}
	return m_bitmaps.emplace(key, bitmap).first->second;
}

wxBitmap CClientImages::GetTintedBitmap(
	size_t index, const wxSize &logicalSize, double contentScale, const wxColour &tint) const
{
	if (!tint.IsOk()) {
		return GetBitmap(index, logicalSize, contentScale);
	}
	const auto key = std::make_tuple(index, logicalSize.x, logicalSize.y, contentScale, tint.GetRGB());
	const auto cached = m_tinted.find(key);
	if (cached != m_tinted.end()) {
		return cached->second;
	}
	wxBitmap bitmap = GetBitmap(index, logicalSize, contentScale);
	if (bitmap.IsOk()) {
		wxImage image = bitmap.ConvertToImage();
		image.SetRGB(wxRect(image.GetSize()), tint.Red(), tint.Green(), tint.Blue());
		bitmap = wxBitmap(image);
		bitmap.SetScaleFactor(contentScale);
	}
	return m_tinted.emplace(key, bitmap).first->second;
}

namespace
{
const int BADGE_POSITIONS = 3;

struct ClientNameLayout
{
	bool valid = false;
	wxSize imageSize;
	int slot = 0;
	int clientX = 0;
	int badgeX = 0;
	int flagX = 0;
	int textX = 0;
	wxString text;
};

ClientNameLayout LayoutClientNameCell(
	const ClientNameCell &cell, wxDC &dc, const CClientImages &images, const wxBitmap &flag)
{
	ClientNameLayout layout;
	layout.valid = !images.GetBundles().empty();
	layout.imageSize = dc.FromDIP(wxSize(16, 16));
	layout.slot = layout.imageSize.x + dc.FromDIP(2);
	layout.clientX = cell.showState ? layout.slot : 0;
	layout.badgeX = layout.clientX + layout.slot;
	// Room for every badge, so flags and names line up whichever badges a peer has.
	layout.flagX = layout.badgeX + BADGE_POSITIONS * layout.slot;
	layout.textX = layout.flagX;
	if (flag.IsOk()) {
		layout.textX += flag.GetLogicalSize().x + dc.FromDIP(2);
	}
	layout.text = cell.name.IsEmpty() ? wxString("?") : cell.name;
	return layout;
}

uint8 StateImage(const ClientNameCell &cell)
{
	if (cell.a4af) {
		return Client_Grey_Smiley;
	}
	switch (cell.downloadState) {
	case DS_CONNECTING:
	case DS_CONNECTED:
	case DS_WAITCALLBACK:
	case DS_TOOMANYCONNS:
		return Client_Red_Smiley;
	case DS_ONQUEUE:
		return cell.remoteQueueFull ? Client_Grey_Smiley : Client_Yellow_Smiley;
	case DS_DOWNLOADING:
	case DS_REQHASHSET:
		return Client_Green_Smiley;
	case DS_NONEEDEDPARTS:
	case DS_LOWTOLOWIP:
		return Client_Grey_Smiley;
	default: // DS_NONE i.e.
		return Client_White_Smiley;
	}
}

uint8 SoftwareImage(const ClientNameCell &cell)
{
	if (!cell.knownSoftware) {
		return Client_Unknown;
	}
	switch (cell.clientSoft) {
	case SO_AMULE:
		return Client_aMule_Smiley;
	case SO_MLDONKEY:
	case SO_NEW_MLDONKEY:
	case SO_NEW2_MLDONKEY:
		return Client_mlDonkey_Smiley;
	case SO_EDONKEY:
	case SO_EDONKEYHYBRID:
		return Client_eDonkeyHybrid_Smiley;
	case SO_EMULE:
	case SO_EMULEPLUS: // An eMule fork with its own client ID.
		return Client_eMule_Smiley;
	case SO_LPHANT:
		return Client_lphant_Smiley;
	case SO_SHAREAZA:
	case SO_NEW_SHAREAZA:
	case SO_NEW2_SHAREAZA:
		return Client_Shareaza_Smiley;
	case SO_LXMULE:
		return Client_xMule_Smiley;
	default:
		// cDonkey, Hydranode, Compatible, Unknown: no icon for those yet.
		return Client_Unknown;
	}
}

//! The secure-ident badge, or none.
std::optional<uint8> IdentImage(const ClientNameCell &cell)
{
	if (cell.identified) {
		return Client_SecIdent_Smiley;
	}
	if (cell.identFailed || cell.badGuy) {
		return Client_BadGuy_Smiley;
	}
	return std::nullopt;
}
} // namespace

int MeasureClientNameCell(
	const ClientNameCell &cell, wxDC &dc, const CClientImages &images, const wxBitmap &flag)
{
	const ClientNameLayout layout = LayoutClientNameCell(cell, dc, images, flag);
	return layout.valid ? layout.textX + dc.GetTextExtent(layout.text).x : 0;
}

void DrawClientNameCell(const ClientNameCell &cell,
	const wxRect &rect,
	wxDC &context,
	const CClientImages &images,
	const wxBitmap &flag)
{
	if (rect.GetWidth() <= 0 || rect.GetHeight() <= 0) {
		return;
	}

	wxDC *dc = &context;
	wxDCClipper clipper(*dc, rect);
	const ClientNameLayout layout = LayoutClientNameCell(cell, *dc, images, flag);
	if (!layout.valid) {
		return;
	}
#ifdef wxHAS_DPI_INDEPENDENT_PIXELS
	const double contentScale = dc->GetContentScaleFactor();
#else
	// Drawing coordinates are already physical pixels, even on a DC whose bitmap has a scale.
	const double contentScale = 1.0;
#endif
	const auto draw = [&](size_t index, int x, int y) {
		const wxBitmap bitmap = images.GetBitmap(index, layout.imageSize, contentScale);
		if (bitmap.IsOk()) {
			dc->DrawBitmap(bitmap, x, y, true);
		}
	};
	const int imageYOffset = ((rect.GetHeight() - layout.imageSize.y) / 2) + 1;
	wxPoint point(rect.GetX(), rect.GetY());

	if (cell.showState) {
		draw(StateImage(cell), point.x, point.y + imageYOffset);
	}
	point.x = rect.GetX() + layout.clientX;

	// A friend's icon stands in for the software's.
	const uint8 clientImage =
		cell.knownSoftware && cell.isFriend ? Client_Friend_Smiley : SoftwareImage(cell);
	const int realY = point.y + imageYOffset;
	draw(clientImage, point.x, realY);

	int badgeX = rect.GetX() + layout.badgeX;
	const auto badge = [&](const wxBitmap &bitmap) {
		if (bitmap.IsOk()) {
			dc->DrawBitmap(bitmap, badgeX, realY, true);
			badgeX += layout.slot;
		}
	};
	if (const auto ident = IdentImage(cell)) {
		badge(images.GetBitmap(*ident, layout.imageSize, contentScale));
	}
	if (cell.obfuscation == OBST_ENABLED) {
		// In the name's colour, so it shows on every row background, the selection included.
		badge(images.GetTintedBitmap(
			Client_Encryption_Smiley, layout.imageSize, contentScale, dc->GetTextForeground()));
	}
	if (cell.highCredits) {
		badge(images.GetBitmap(Client_CreditsYellow_Smiley, layout.imageSize, contentScale));
	}

	if (flag.IsOk()) {
		const int flagY = point.y + (rect.GetHeight() - flag.GetLogicalSize().y) / 2 + 1;
		dc->DrawBitmap(flag, rect.GetX() + layout.flagX, flagY, true);
	}

	const int textOffset = ((rect.GetHeight() - dc->GetCharHeight()) / 2) + 1 /* Fixes rounding */;
	dc->DrawText(layout.text, rect.GetX() + layout.textX, rect.GetY() + textOffset);
}

CellToolTip ClientNameCellToolTip(
	const ClientNameCell &cell, const CClientImages &images, const wxBitmapBundle &flag)
{
	CellToolTip tip;
	tip.title = cell.name;
	const auto add = [&](const wxBitmapBundle &icon, const wxString &label, const wxString &text) {
		CellToolTipLine line;
		line.icon = icon;
		line.label = label.empty() ? label : LabelWithColon(label);
		line.text = text;
		tip.lines.push_back(line);
	};
	if (cell.showState) {
		// The Sources list's Status column words.
		const wxString state = cell.a4af
					       ? _("Asked for another file")
					       : DownloadStateToStr(cell.downloadState, cell.remoteQueueFull);
		add(images.GetBundle(StateImage(cell)), _("Status"), state);
	}
	add(images.GetBundle(SoftwareImage(cell)),
		_("Software"),
		cell.software.IsEmpty() ? wxString(_("Unknown")) : cell.software);
	if (cell.isFriend) {
		add(images.GetBundle(Client_Friend_Smiley), wxString(), _("On your friend list"));
	}
	// The Client Details dialog's words for the same states.
	if (const auto ident = IdentImage(cell)) {
		const wxString state = cell.identified    ? _("Verified - OK")
				       : cell.identFailed ? _("Failed")
							  : _("Bad Guy");
		add(images.GetBundle(*ident), _("Secure ident"), state);
	}
	if (cell.obfuscation == OBST_ENABLED) {
		add(images.GetBundle(Client_Encryption_Smiley), _("Obfuscation"), _("Enabled"));
		tip.lines.back().tintIcon = true;
	}
	if (cell.highCredits) {
		add(images.GetBundle(Client_CreditsYellow_Smiley),
			/* TRANSLATORS: the upload credit a peer has earned by sending us data. */
			_("Credits"),
			_("Moves up faster in our upload queue"));
	}
	if (!cell.countryCode.IsEmpty()) {
		add(flag, _("Country"), cell.countryCode.Upper());
	}
	if (!cell.extProtocol) {
		add(wxBitmapBundle(), wxString(), _("Does not support the eMule extended protocol"));
	}
	return tip;
}
// File_checked_for_headers
