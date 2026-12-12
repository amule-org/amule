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

#ifndef CLIENT_ID_CHANGE_H
#define CLIENT_ID_CHANGE_H

#include "NetworkFunctions.h" // Needed for IsLowID and HybridIDOfIPv4

#include <cstdint>
#include <optional>

//! What OP_CHANGE_CLIENT_ID changes in the record of the peer that sent it.
struct SClientIdChange
{
	bool takeID = false;
	//! The new ID, in the hybrid form.
	std::uint32_t id = 0;
	//! The new server's port in our list, or 0 for a server we do not know.
	std::uint16_t serverPort = 0;
};

/**
 * OP_CHANGE_CLIENT_ID: the peer moved to the server at a new IP. A HighID other than the peer's own
 * IP @a peerIP says nothing true. A server we do not know still gives the ID: the old one would have
 * the peer dialled after it said it is LowID, or asked for through a server it left. The port stays
 * 0, so no server is asked for the peer.
 */
inline SClientIdChange DecideClientIdChange(
	std::uint32_t newID, std::uint32_t peerIP, std::optional<std::uint16_t> knownServerPort)
{
	SClientIdChange change;
	if (!IsLowID(newID) && newID != peerIP) {
		return change;
	}
	change.takeID = true;
	change.id = IsLowID(newID) ? newID : HybridIDOfIPv4(newID);
	change.serverPort = knownServerPort.value_or(0);
	return change;
}

#endif // CLIENT_ID_CHANGE_H
