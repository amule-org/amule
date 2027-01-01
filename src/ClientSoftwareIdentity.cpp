//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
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

#include "ClientSoftwareIdentity.h"

#include <wx/intl.h>

#include "ClientVersionString.h" // FormatClientVersion and MAKE_CLIENT_VERSION
#include "DataToText.h"          // GetSoftName, FormatClientSoftware
#include <common/Format.h>

ClientSoftwareIdentity IdentifyClientSoftware(const ClientSoftwareTraits &traits)
{
	if (traits.userName.IsEmpty()) {
		return { SO_UNKNOWN, traits.clientVersion, _("Unknown"), _("Unknown"), _("Unknown") };
	}

	uint8 clientSoft = SO_UNKNOWN;
	uint32 nClientVersion = traits.clientVersion;
	wxString softwareName;
	wxString versionString;

	const int iHashType = traits.hashType;
	if (iHashType == SO_EMULE) {

		clientSoft = traits.compatibleClient;
		softwareName = GetSoftName(clientSoft, traits.modVersion);
		// Special issues:
		// Isn't xMule annoying?
		if ((clientSoft == SO_LXMULE) && (traits.muleVersion > 0x26) &&
			(traits.muleVersion != 0x99)) {
			softwareName += CFormat(_(" (Fake eMule version %#x)")) % traits.muleVersion;
		}
		if ((clientSoft == SO_EMULE) &&
			(wxString(traits.modVersion).MakeLower().Find("xmule") != -1 ||
				traits.userName.Find("xmule.") != -1)) {
			// FAKE eMule -a newer xMule faking is ident.
			clientSoft = SO_LXMULE;
			if (traits.modVersion.IsEmpty() == false) {
				softwareName = traits.modVersion + _(" (Fake eMule)");
			} else {
				softwareName =
					_("xMule (Fake eMule)"); // don't use GetSoftName, it's not lmule.
			}
		}
		// Now, what if we don't know this SO_ID?
		if (softwareName.IsEmpty()) {
			if (traits.isMLDonkey) {
				clientSoft = SO_MLDONKEY;
				softwareName = GetSoftName(clientSoft);
			} else if (traits.isHybrid) {
				clientSoft = SO_EDONKEYHYBRID;
				softwareName = GetSoftName(clientSoft);
			} else if (traits.compatibleClient != 0) {
				clientSoft = SO_COMPAT_UNK;
				softwareName = CFormat("%s(%#x)") % GetSoftName(clientSoft) %
					       traits.compatibleClient;
			} else {
				// Getting here might mean two things: an eMule, or a Compat Client
				// that has sent no MuleInfo packet yet.
				clientSoft = SO_EMULE;
				softwareName = "eMule";
			}
		}

		if (traits.muleVersion == 0) {
			nClientVersion = MAKE_CLIENT_VERSION(0, 0, 0);
		} else if (traits.muleVersion != 0x99) {
			uint32 nClientMinVersion =
				(traits.muleVersion >> 4) * 10 + (traits.muleVersion & 0x0f);
			nClientVersion = MAKE_CLIENT_VERSION(0, nClientMinVersion, 0);
			switch (clientSoft) {
			case SO_AMULE:
				versionString = CFormat(_("1.x (based on eMule v0.%u)")) % nClientMinVersion;
				break;
			case SO_LPHANT:
				versionString = "< v0.05";
				break;
			default:
				versionString = CFormat("v0.%u") % nClientMinVersion;
				break;
			}
		} else {
			uint32 nClientMajVersion = (nClientVersion >> 17) & 0x7f;
			uint32 nClientMinVersion = (nClientVersion >> 10) & 0x7f;
			uint32 nClientUpVersion = (nClientVersion >> 7) & 0x07;

			nClientVersion =
				MAKE_CLIENT_VERSION(nClientMajVersion, nClientMinVersion, nClientUpVersion);

			// One renderer for every consumer: the history rows derive the same
			// string from the stored numeric, and used to disagree with this one.
			versionString = FormatClientVersion(
				clientSoft, nClientMajVersion, nClientMinVersion, nClientUpVersion);
		}
	} else if (traits.isHybrid) {
		// seen:
		// 105010	50.10
		// 10501	50.1
		// 1051		51.0
		// 501		50.1

		clientSoft = SO_EDONKEYHYBRID;
		softwareName = GetSoftName(clientSoft);

		uint32 nClientMajVersion;
		uint32 nClientMinVersion;
		uint32 nClientUpVersion;
		if (nClientVersion > 100000) {
			uint32 uMaj = nClientVersion / 100000;
			nClientMajVersion = uMaj - 1;
			nClientMinVersion = (nClientVersion - uMaj * 100000) / 100;
			nClientUpVersion = nClientVersion % 100;
		} else if (nClientVersion > 10000) {
			uint32 uMaj = nClientVersion / 10000;
			nClientMajVersion = uMaj - 1;
			nClientMinVersion = (nClientVersion - uMaj * 10000) / 10;
			nClientUpVersion = nClientVersion % 10;
		} else if (nClientVersion > 1000) {
			uint32 uMaj = nClientVersion / 1000;
			nClientMajVersion = uMaj - 1;
			nClientMinVersion = nClientVersion - uMaj * 1000;
			nClientUpVersion = 0;
		} else if (nClientVersion > 100) {
			uint32 uMin = nClientVersion / 10;
			nClientMajVersion = 0;
			nClientMinVersion = uMin;
			nClientUpVersion = nClientVersion - uMin * 10;
		} else {
			nClientMajVersion = 0;
			nClientMinVersion = nClientVersion;
			nClientUpVersion = 0;
		}
		nClientVersion = MAKE_CLIENT_VERSION(nClientMajVersion, nClientMinVersion, nClientUpVersion);
		if (nClientUpVersion) {
			versionString = CFormat("v%u.%u.%u") % nClientMajVersion % nClientMinVersion %
					nClientUpVersion;
		} else {
			versionString = CFormat("v%u.%u") % nClientMajVersion % nClientMinVersion;
		}
	} else if (traits.isMLDonkey || (iHashType == SO_MLDONKEY)) {
		clientSoft = SO_MLDONKEY;
		softwareName = GetSoftName(clientSoft);
		uint32 nClientMinVersion = nClientVersion;
		nClientVersion = MAKE_CLIENT_VERSION(0, nClientMinVersion, 0);
		versionString = CFormat("v0.%u") % nClientMinVersion;
	} else if (iHashType == SO_OLDEMULE) {
		clientSoft = SO_OLDEMULE;
		softwareName = GetSoftName(clientSoft);
		uint32 nClientMinVersion = nClientVersion;
		nClientVersion = MAKE_CLIENT_VERSION(0, nClientMinVersion, 0);
		versionString = CFormat("v0.%u") % nClientMinVersion;
	} else {
		clientSoft = SO_EDONKEY;
		softwareName = GetSoftName(clientSoft);
		nClientVersion *= 10;
		versionString =
			CFormat("v%u.%u") % (nClientVersion / 100000) % ((nClientVersion / 1000) % 100);
	}

	wxString fullName = FormatClientSoftware(softwareName, traits.modVersion, versionString);
	return { clientSoft, nClientVersion, softwareName, versionString, fullName };
}

ClientSoftwareIdentity NameIdentifiedSoftware(
	uint8 clientSoft, const wxString &modVersion, const wxString &versionString)
{
	if (clientSoft == SO_UNKNOWN) {
		return { SO_UNKNOWN, 0, _("Unknown"), _("Unknown"), _("Unknown") };
	}
	const wxString softwareName = GetSoftName(clientSoft, modVersion);
	return { clientSoft,
		0,
		softwareName,
		versionString,
		FormatClientSoftware(softwareName, modVersion, versionString) };
}
