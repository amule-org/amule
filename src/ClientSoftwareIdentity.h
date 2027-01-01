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

#ifndef CLIENTSOFTWAREIDENTITY_H
#define CLIENTSOFTWAREIDENTITY_H

#include "Types.h"

#include <protocol/ed2k/ClientSoftware.h>

#include <wx/string.h>

/** What a peer has told us about its software. */
struct ClientSoftwareTraits
{
	int hashType = SO_UNKNOWN;   // CUpDownClient::GetHashType()
	uint32 compatibleClient = 0; // ET_COMPATIBLECLIENT
	uint8 muleVersion = 0;       // CUpDownClient::GetMuleVersion()
	uint32 clientVersion = 0;    // CUpDownClient::GetVersion()
	bool isMLDonkey = false;
	bool isHybrid = false;
	wxString userName;
	wxString modVersion;
};

struct ClientSoftwareIdentity
{
	uint8 clientSoft;     // EClientSoftware
	uint32 clientVersion; // Packed by MAKE_CLIENT_VERSION
	wxString softwareName;
	wxString versionString; // Empty if the peer gave no version.
	wxString fullName;      // Software, mod and version
};

/**
 * Name a peer's software and version.
 *
 * Without a user name the software is SO_UNKNOWN and clientVersion comes back unchanged.
 */
ClientSoftwareIdentity IdentifyClientSoftware(const ClientSoftwareTraits &traits);

/**
 * Name a peer's software as the core identified it, for a remote GUI; clientVersion is 0.
 *
 * The core sends the version of SO_UNKNOWN as "Unknown" in its own language, so it is not used.
 */
ClientSoftwareIdentity NameIdentifiedSoftware(
	uint8 clientSoft, const wxString &modVersion, const wxString &versionString);

#endif // CLIENTSOFTWAREIDENTITY_H
