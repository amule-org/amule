//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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
// along with this program; if not, write to the Free Software Foundation,
// Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA.
// If not, see <https://www.gnu.org/licenses/>.
//

#ifndef EC_NATT_CAPABILITIES_H
#define EC_NATT_CAPABILITIES_H

#include "ECTag.h"   // Needed for CECTag
#include "ECCodes.h" // Needed for EC_TAG_GENERAL_NATT_*_AVAILABLE

/**
 * The NAT-T transports a core can dial, for the GENERAL preferences packet, so a remote UI shows
 * the transport preference and disables a transport the core lacks.
 *
 * Header-only, as ECForwardingCapabilities.h: the ec library is built without app defines, and the
 * transport defines exist only in the core targets, so a remote GUI reports none of its own.
 */
namespace ECNatTCapabilities
{

inline bool UtpAvailable()
{
#if defined(ENABLE_NAT_TRAVERSAL) && defined(AMULE_UTP_TRANSPORT) && !defined(CLIENT_GUI)
	return true;
#else
	return false;
#endif
}

inline bool QuicAvailable()
{
#if defined(ENABLE_NAT_TRAVERSAL) && defined(AMULE_QUIC_TRANSPORT) && !defined(CLIENT_GUI)
	return true;
#else
	return false;
#endif
}

/**
 * Both tags, always as bools, so a client tells a core without the transport (false) from one
 * predating the tags (absent).
 */
inline void AddCapabilityTags(CECTag &generalPrefs)
{
	generalPrefs.AddTag(CECTag(EC_TAG_GENERAL_NATT_UTP_AVAILABLE, UtpAvailable()));
	generalPrefs.AddTag(CECTag(EC_TAG_GENERAL_NATT_QUIC_AVAILABLE, QuicAvailable()));
}

/** An absent tag means unavailable. Each setter is called once, in every case. */
inline void ApplyCapabilityTags(
	const CECTag &generalPrefs, void (*setUtpAvailable)(bool), void (*setQuicAvailable)(bool))
{
	const CECTag *utp = generalPrefs.GetTagByName(EC_TAG_GENERAL_NATT_UTP_AVAILABLE);
	setUtpAvailable(utp != nullptr && utp->GetInt() != 0);
	const CECTag *quic = generalPrefs.GetTagByName(EC_TAG_GENERAL_NATT_QUIC_AVAILABLE);
	setQuicAvailable(quic != nullptr && quic->GetInt() != 0);
}

} // namespace ECNatTCapabilities

#endif /* EC_NATT_CAPABILITIES_H */
