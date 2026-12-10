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

#include "ClientNameCell.h" // Interface declarations

#include <wx/dc.h>

#include "amule.h"    // Needed for theApp
#include "amuleDlg.h" // Needed for CamuleDlg::m_clientImages
#ifdef GEOIP_GUI
#include "CountryFlags.h"   // Needed for CCountryFlags (flag bitmaps)
#include "CountryDisplay.h" // Needed for GetDisplayCountryCode
#endif
// MUST match the build's client class: the reduced EC client for amulegui, the full one for
// monolithic. The wrong header gives this TU a different CUpDownClient layout than the rest of the
// GUI, so member reads land at the wrong offset.
#ifdef CLIENT_GUI
#include "UpDownClientEC.h"
#else
#include "updownclient.h"
#endif

ClientNameCell MakeClientNameCell(const CUpDownClient *client, bool a4af)
{
	ClientNameCell cell;
	if (client == nullptr) {
		return cell;
	}

	cell.name = client->GetUserName();
	cell.downloadState = static_cast<uint8>(client->GetDownloadState());
	cell.clientSoft = static_cast<uint8>(client->GetClientSoft());
	cell.software = client->GetClientVerString();
	cell.obfuscation = static_cast<uint8>(client->GetObfuscationStatus());
	cell.a4af = a4af;
	cell.remoteQueueFull = client->IsRemoteQueueFull();
	cell.isFriend = client->IsFriend();
	cell.identified = client->IsIdentified();
	cell.identFailed = client->SUIFailed();
	cell.badGuy = client->IsBadGuy();
	cell.extProtocol = client->ExtProtocolAvailable();
	cell.highCredits = client->GetCreditRatio() > 1;

#ifdef GEOIP_GUI
	// GetDisplayCountryCode() holds the shared gate (see CountryDisplay.h) so
	// every list that shows a flag stays in step.
	wxString code;
	if (GetDisplayCountryCode(client->IsCountryFromCore(),
		    client->GetCountryCode(),
		    client->GetFullIPNumeric(),
		    code)) {
		cell.countryCode = code;
	}
#endif

	return cell;
}

namespace
{
wxBitmap GetClientFlag(const ClientNameCell &cell, wxDC &dc)
{
#ifdef GEOIP_GUI
	if (!cell.countryCode.IsEmpty()) {
		return theApp->GetCountryFlags()->GetFlag(
			cell.countryCode, dc.FromDIP(wxSize(16, 12)), dc.GetContentScaleFactor());
	}
#else
	(void)cell;
	(void)dc;
#endif
	return wxBitmap();
}

wxBitmapBundle GetClientFlagBundle(const ClientNameCell &cell)
{
#ifdef GEOIP_GUI
	if (!cell.countryCode.IsEmpty()) {
		const auto flag = [&](double scale) {
			const wxBitmap bitmap =
				theApp->GetCountryFlags()->GetFlag(cell.countryCode, wxSize(16, 12), scale);
			// Without its scale factor: a bundle tells its sizes apart by pixels.
			return bitmap.IsOk() ? wxBitmap(bitmap.ConvertToImage()) : wxBitmap();
		};
		const wxBitmap normal = flag(1.0);
		if (normal.IsOk()) {
			return wxBitmapBundle::FromBitmaps(normal, flag(2.0));
		}
	}
#else
	(void)cell;
#endif
	return wxBitmapBundle();
}
} // namespace

int MeasureClientNameCell(const ClientNameCell &cell, wxDC &dc)
{
	return MeasureClientNameCell(cell, dc, theApp->amuledlg->m_clientImages, GetClientFlag(cell, dc));
}

void DrawClientNameCell(const ClientNameCell &cell, const wxRect &rect, wxDC *dc)
{
	if (rect.GetWidth() <= 0 || rect.GetHeight() <= 0) {
		return;
	}
	DrawClientNameCell(cell, rect, *dc, theApp->amuledlg->m_clientImages, GetClientFlag(cell, *dc));
}

CellToolTip ClientNameCellToolTip(const ClientNameCell &cell)
{
	return ClientNameCellToolTip(cell, theApp->amuledlg->m_clientImages, GetClientFlagBundle(cell));
}
// File_checked_for_headers
