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

#include "LicensesDialog.h"

#include "Licenses.h"

#include <wx/button.h>
#include <wx/intl.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

CLicensesDlg::CLicensesDlg(wxWindow *parent)
: wxDialog(parent,
	  wxID_ANY,
	  _("Licenses"),
	  wxDefaultPosition,
	  wxDefaultSize,
	  wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
	// wxTE_RICH2: without it, the control holds 64 KB at most on Windows.
	auto *text = new wxTextCtrl(this,
		wxID_ANY,
		wxString::FromUTF8(reinterpret_cast<const char *>(amule_licenses), amule_licenses_len),
		wxDefaultPosition,
		FromDIP(wxSize(680, 480)),
		wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2);
	// The license texts are laid out for a fixed width.
	text->SetFont(wxFont(wxFontInfo(wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT).GetPointSize())
				     .Family(wxFONTFAMILY_TELETYPE)));
	text->SetInsertionPoint(0);

	auto *close = new wxButton(this, wxID_CLOSE);
	close->SetDefault();
	SetAffirmativeId(wxID_CLOSE);
	SetEscapeId(wxID_CLOSE);

	auto *top = new wxBoxSizer(wxVERTICAL);
	top->Add(text, wxSizerFlags(1).Expand().Border(wxALL, 10));
	top->Add(close, wxSizerFlags().Right().Border(wxLEFT | wxRIGHT | wxBOTTOM, 10));
	SetSizerAndFit(top);
	SetMinSize(FromDIP(wxSize(400, 300)));
	CentreOnParent();
	close->SetFocus();
}
