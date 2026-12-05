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

#ifndef DATATOTEXT_H
#define DATATOTEXT_H

#include <wx/string.h>

#include "Types.h" // Needed for uint64

// Returns the textual representation of a priority value
wxString PriorityToStr(int priority, bool isAuto);

// Returns the textual representation of download states
wxString DownloadStateToStr(int state, bool queueFull);
// "Waiting to ask (hh:mm:ss)" for a source whose next ask is secondsLeft away.
wxString WaitingToAskToStr(uint64 secondsLeft);

/// @return Human-readable client software name.
const wxString GetSoftName(unsigned int software_ident);

//! Software name with the existing non-eMule mod-name substitution.
wxString GetSoftName(unsigned int software_ident, const wxString &modVersion);

//! Display software and mod identity, optionally followed by the bare version.
//! The name overload preserves core-specific annotations; the numeric overload
//! applies the same software-name selection to stored peers.
wxString FormatClientSoftware(
	const wxString &name, const wxString &modVersion, const wxString &version = wxEmptyString);
wxString FormatClientSoftware(
	unsigned int software_ident, const wxString &modVersion, const wxString &version = wxEmptyString);

/**
 * Get "Source From" text, i.e. where we got the source from.
 * @param source_from A ESourceFrom enum value.
 * @return Human-readable text for the ESourceFrom enum values.
 */
wxString OriginToText(unsigned int source_from);

/**
 * Every channel a source has been seen on, already translated and joined: "Local Server + Kad".
 * Falls back to @a primary, the source's own ESourceFrom, when the mask is empty.
 */
wxString OriginsToText(unsigned int originMask, unsigned int primary);

//! The contact route as a noun phrase (EContactRouteReport). @a lowToLow: the source waits
//! LowID-to-LowID, where the Kad buddy route is the rendezvous. @a overIPv6: the dial goes to the
//! peer's IPv6. A wxTRANSLATE marker, so the caller applies wxGetTranslation(); empty before the
//! first attempt.
wxString ContactRouteToText(unsigned int route, bool lowToLow, bool overIPv6);

/**
 * The source list's status line while a contact is in flight, already translated: the route, which
 * is ContactRouteToText()'s, and when it is one, that the route is a fallback or is unproven.
 * Empty for an empty route.
 */
wxString ContactRouteStatus(const wxString &route, bool unproven, bool fromFallback);

/**
 * How a client's connection came about, already translated: "Server callback (TCP, IPv4)". Takes
 * PackConnectionRoute()'s byte; empty before the first connection.
 */
wxString ConnectionRouteToText(unsigned int packed);

/// @return The textual representation of a partfile conversion state.
wxString GetConversionState(unsigned int state);

//! An EIPv6AdvertisingState, already translated; "Unknown" for a value this build does not know.
wxString IPv6AdvertisingStateToText(unsigned int state);

#endif /* DATATOTEXT_H */
// File_checked_for_headers
