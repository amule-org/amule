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

#include "Server.h" // Interface declarations.

#include <tags/ServerTags.h>

#include "Logger.h"           // Needed for AddDebugLogLineN
#include "LibSocket.h"        // Needed for GetSocketAdvertisedIPv6, GetSocketLocalIPv6
#include "NetworkFunctions.h" // Needed for StringIPtoUint32
#include "OtherStructs.h"     // Needed for ServerMet_Struct
#include "PeerAddressing.h"   // Needed for NatTSourceIPv6
#include "ServerNatTIPv6.h"   // Needed for Prefix64IsCurrent
#include "amule.h"

CServer::CServer(ServerMet_Struct *in_data)
{
	port = in_data->port;
	ip = in_data->ip;

	Init();
}

CServer::CServer(uint16 in_port, const wxString &i_addr)
{

	port = in_port;
	ip = StringIPtoUint32(i_addr);

	Init();

	// GonoszTopi - Init() would clear dynip !
	// Check that the ip isn't in fact 0.0.0.0
	if (!ip && !StringIPtoUint32(i_addr, ip)) {
		// If ip == 0, the address is a hostname
		dynip = i_addr;
	}
}

// copy constructor
CServer::CServer(CServer *pOld)
: CECID(pOld->ECID())
{
	wxASSERT(pOld != NULL);

	TagPtrList::iterator it = pOld->m_taglist.begin();
	for (; it != pOld->m_taglist.end(); ++it) {
		m_taglist.push_back((*it)->CloneTag());
	}
	port = pOld->port;
	ip = pOld->ip;
	realport = pOld->realport;
	staticservermember = pOld->IsStaticMember();
	tagcount = pOld->tagcount;
	ipfull = pOld->ipfull;
	files = pOld->files;
	users = pOld->users;
	preferences = pOld->preferences;
	ping = pOld->ping;
	failedcount = pOld->failedcount;
	lastpinged = pOld->lastpinged;
	lastpingedtime = pOld->lastpingedtime;
	m_dwRealLastPingedTime = pOld->m_dwRealLastPingedTime;
	description = pOld->description;
	listname = pOld->listname;
	dynip = pOld->dynip;
	maxusers = pOld->maxusers;
	m_strVersion = pOld->m_strVersion;
	m_uTCPFlags = pOld->m_uTCPFlags;
	m_uUDPFlags = pOld->m_uUDPFlags;
	m_bUDPStatusKnown = pOld->m_bUDPStatusKnown;
	challenge = pOld->challenge;
	softfiles = pOld->softfiles;
	hardfiles = pOld->hardfiles;
	m_uDescReqChallenge = pOld->m_uDescReqChallenge;
	m_uLowIDUsers = pOld->m_uLowIDUsers;
	lastdescpingedcout = pOld->lastdescpingedcout;
	m_auxPorts = pOld->m_auxPorts;
	m_dwServerKeyUDP = pOld->m_dwServerKeyUDP;
	m_bCryptPingReplyPending = pOld->m_bCryptPingReplyPending;
	m_unansweredCryptPings = pOld->m_unansweredCryptPings;
	m_bKeyRecoveryPing = pOld->m_bKeyRecoveryPing;
	m_dwIPServerKeyUDP = pOld->m_dwIPServerKeyUDP;
	m_nObfuscationPortTCP = pOld->m_nObfuscationPortTCP;
	m_nObfuscationPortUDP = pOld->m_nObfuscationPortUDP;
	m_dwServerKeyUDP64 = pOld->m_dwServerKeyUDP64;
	m_addrServerKeyUDP64Prefix = pOld->m_addrServerKeyUDP64Prefix;
	m_nObfuscationPortUDP64 = pOld->m_nObfuscationPortUDP64;
}

CServer::~CServer()
{
	deleteTagPtrListEntries(&m_taglist);
	m_taglist.clear();
}

void CServer::Init()
{

	ipfull = Uint32toStringIP(ip);

	realport = 0;
	tagcount = 0;
	files = 0;
	users = 0;
	preferences = 0;
	ping = 0;
	description.Clear();
	listname.Clear();
	dynip.Clear();
	failedcount = 0;
	lastpinged = 0;
	lastpingedtime = 0;
	m_dwRealLastPingedTime = 0;
	staticservermember = false;
	maxusers = 0;
	m_uTCPFlags = 0;
	m_uUDPFlags = 0;
	challenge = 0;
	softfiles = 0;
	hardfiles = 0;
	// Empty, not _("Unknown"): this is a display placeholder, and every non-display consumer of
	// the field is worse off holding a translated one. server.met would persist the running
	// locale's word (an Italian aMule wrote ST_VERSION="Sconosciuta"), EC would ship it to
	// amulegui and amuleapi, and /api/v1/servers would answer a localized string on a surface
	// documented as English-only. The server list renders the placeholder itself when this is
	// empty.
	m_strVersion.Clear();
	m_uLowIDUsers = 0;
	m_uDescReqChallenge = 0;
	lastdescpingedcout = 0;
	m_auxPorts.Clear();
	m_lastdnssolve = 0;
	m_dnsfailure = false;

	m_dwServerKeyUDP = 0;
	m_bCryptPingReplyPending = false;
	m_bKeyRecoveryPing = false;
	m_dwIPServerKeyUDP = 0;
	m_nObfuscationPortTCP = 0;
	m_nObfuscationPortUDP = 0;
	m_dwServerKeyUDP64 = 0;
	m_addrServerKeyUDP64Prefix = CNetworkAddress::Absent();
	m_nObfuscationPortUDP64 = 0;
}

void CServer::AddTagFromFile(const CTag &tag)
{
	uint64_t val;

	switch (tag.GetNameID()) {
	case ST_SERVERNAME:
		if (listname.IsEmpty()) {
			listname = tag.GetStr();
		}
		break;

	case ST_DESCRIPTION:
		if (description.IsEmpty()) {
			description = tag.GetStr();
		}
		break;

	case ST_PREFERENCE:
		preferences = tag.GetInt();
		break;

	case ST_PING:
		ping = tag.GetInt();
		break;

	case ST_DYNIP:
		if (dynip.IsEmpty()) {
			dynip = tag.GetStr();
		}
		break;

	case ST_FAIL:
		failedcount = tag.GetInt();
		break;

	case ST_LASTPING:
		val = tag.GetInt();
		// Pre-fix aMule wrote ms-since-boot here; reject obviously-future values.
		lastpingedtime = (val > (uint64_t)time(NULL)) ? 0 : (time_t)val;
		break;

	case ST_MAXUSERS:
		maxusers = tag.GetInt();
		break;

	case ST_SOFTFILES:
		softfiles = tag.GetInt();
		break;

	case ST_HARDFILES:
		hardfiles = tag.GetInt();
		break;

	case ST_VERSION:
		if (tag.IsStr()) {
			// First writer wins: server.met carries ST_VERSION twice, a UTF-8 copy and
			// a raw one, and the second must not overwrite what the first decoded.
			if (m_strVersion.IsEmpty()) {
				m_strVersion = tag.GetStr();
			}
		} else if (tag.IsInt()) {
			m_strVersion = CFormat("%u.%u") % (tag.GetInt() >> 16) % (tag.GetInt() & 0xFFFF);
		}
		break;

	case ST_UDPFLAGS:
		m_uUDPFlags = tag.GetInt();
		m_bUDPStatusKnown = m_uUDPFlags != 0;
		break;

	case ST_AUXPORTSLIST:
		m_auxPorts = tag.GetStr();

		// Some server.mets contain empty ST_AUXPORTSLIST tags
		if (!m_auxPorts.IsEmpty()) {
			realport = port;
			port = StrToULong(m_auxPorts.BeforeFirst(','));
		}
		break;

	case ST_LOWIDUSERS:
		m_uLowIDUsers = tag.GetInt();
		break;

	case ST_UDPKEY:
		m_dwServerKeyUDP = tag.GetInt();
		break;

	case ST_UDPKEYIP:
		m_dwIPServerKeyUDP = tag.GetInt();
		break;

	case ST_TCPPORTOBFUSCATION:
		m_nObfuscationPortTCP = (uint16)tag.GetInt();
		break;

	case ST_UDPPORTOBFUSCATION:
		m_nObfuscationPortUDP = (uint16)tag.GetInt();
		break;

	default:
		if (tag.GetName() == "files") {
			files = tag.GetInt();
		} else if (tag.GetName() == "users") {
			users = tag.GetInt();
		} else {
			// server.met also comes from URLs: skip unknown tags, as eMule does.
			AddDebugLogLineN(logServer, "Skipping unknown server.met tag: " + tag.GetFullInfo());
		}
	}
}

void CServer::SetListName(const wxString &newname)
{
	listname = newname;
}

void CServer::SetDescription(const wxString &newname)
{
	description = newname;
}

void CServer::SetID(uint32 newip)
{
	wxASSERT(newip);
	ip = newip;
	ipfull = Uint32toStringIP(ip);
}

void CServer::SetDynIP(const wxString &newdynip)
{
	dynip = newdynip;
}

void CServer::SetLastDescPingedCount(bool bReset)
{
	if (bReset) {
		lastdescpingedcout = 0;
	} else {
		lastdescpingedcout++;
	}
}

uint32 CServer::GetServerKeyUDP(bool bForce) const
{
	if ((m_dwIPServerKeyUDP != 0 && m_dwIPServerKeyUDP == theApp->GetPublicIP()) || bForce) {
		return m_dwServerKeyUDP;
	} else {
		return 0;
	}
}

void CServer::SetServerKeyUDP(uint32 dwServerKeyUDP)
{
	// A key can come before we know our IP. It is then bound to GetPublicIP()'s local
	// fallback, so GetServerKeyUDP() uses it until our IP is known and ignores it after.
	m_dwServerKeyUDP = dwServerKeyUDP;
	m_dwIPServerKeyUDP = theApp->GetPublicIP();
}

uint32 CServer::GetServerKeyUDP64() const
{
	// The lazy check GetServerKeyUDP() makes for the IPv4 key, against our /64 instead of our IP.
	// No bForce parameter and no RecoverServerKeyUDP() counterpart: the IPv4 key's forced readers
	// (the server.met writer, CheckForExpiredUDPKeys()) never apply to a key that is never
	// persisted and never expires, and the next IPv6 0x97 answer restores a lost /64 key by itself.
	// The snapshot is the one the obfuscated 0x9F leaves from and the one the key was stamped with
	// at arrival, so the key lives exactly as long as those sends can.
	if (!ServerNatTIPv6::Prefix64IsCurrent(m_addrServerKeyUDP64Prefix,
		    PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6()))) {
		return 0;
	}
	return m_dwServerKeyUDP64;
}

void CServer::SetServerKeyUDP64(
	uint32 dwServerKeyUDP64, uint16 nObfuscationPortUDP64, const CNetworkAddress &prefix64)
{
	// Truncated here so the stamp is always a /64, whichever address the answer arrived on; an
	// absent source stays absent, which GetServerKeyUDP64() reads as "no key".
	m_dwServerKeyUDP64 = dwServerKeyUDP64;
	m_nObfuscationPortUDP64 = nObfuscationPortUDP64;
	m_addrServerKeyUDP64Prefix = prefix64.TruncatedToPrefix(64);
}
// File_checked_for_headers
