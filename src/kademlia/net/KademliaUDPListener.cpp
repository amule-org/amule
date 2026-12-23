//
// This file is part of aMule Project
//
// Copyright (c) 2004-2011 Angel Vidal ( kry@amule.org )
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2003-2011 Barry Dunne ( http://www.emule-project.net )
// Copyright (C)2007-2011 Merkur ( strEmail.Format("%s@%s", "devteam", "emule-project.net") /
// http://www.emule-project.net )

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either
// version 2 of the License, or (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA

// Note To Mods //
/*
Please do not change anything here and release it..
There is going to be a new forum created just for the Kademlia side of the client..
If you feel there is an error or a way to improve something, please
post it in the forum first and let us look at it.. If it is a real improvement,
it will be added to the official client.. Changing something without knowing
what all it does can cause great harm to the network if released in mass form..
Any mod that changes anything within the Kademlia side will not be allowed to advertise
there client on the eMule forum..
*/

#include <wx/wx.h>

#include "KademliaUDPListener.h"
#include "../utils/PublishMetrics.h"
#include "KadReceiverKeyPolicy.h" // Needed for DropsWithoutReceiverKey
#include "SearchExpression.h"

#include <protocol/Protocols.h>
#include <protocol/kad/Constants.h>
#include <protocol/kad/Client2Client/UDP.h>
#include <protocol/kad2/Constants.h>
#include <protocol/kad2/Client2Client/UDP.h>
#include <protocol/ed2k/Client2Client/TCP.h> // OP_CALLBACK is sent in some cases.
#include <common/Macros.h>
#include <common/Format.h>
#include <tags/FileTags.h>

#include "../routing/Contact.h"
#include "../routing/RoutingZone.h"
#include "../kademlia/Indexed.h"
#include "../kademlia/Defines.h"
#include "../kademlia/AICHHashList.h"
#include "../kademlia/UDPFirewallTester.h"
#include "../utils/KadUDPKey.h"
#include "../utils/KadClientSearcher.h"
#include "../../amule.h"
#include "../../ClientUDPSocket.h"
#include "../../Packet.h"
#include "../../ClientList.h"
#include "../../Statistics.h"
#include "../../MemFile.h"
#include "../../KadBuddyCallback.h"
#include "../../KadBuddySearchPolicy.h" // Needed for OwnBuddyID
#include "../../KadServedBuddyPolicy.h" // Needed for IsNatTCapableRequest
#include "../../updownclient.h"
#include "../../ClientTCPSocket.h"
#include "../../Logger.h"
#include "../../Preferences.h"
#include "../../ScopedPtr.h"
#include "../../IPFilter.h"
#include "../../RandomFunctions.h"  // Needed for GetRandomUint128()
#include "../../CompilerSpecific.h" // Needed for __FUNCTION__

#include <wx/tokenzr.h>

#include <set>

#define CHECK_PACKET_SIZE(OP, SIZE) \
	if (lenPacket OP(uint32_t)(SIZE)) \
	throw wxString(CFormat("***NOTE: Received wrong size (%u) packet in %s") % lenPacket % \
		       wxString::FromAscii(__FUNCTION__))

#define CHECK_PACKET_MIN_SIZE(SIZE) CHECK_PACKET_SIZE(<, SIZE)
#define CHECK_PACKET_EXACT_SIZE(SIZE) CHECK_PACKET_SIZE(!=, SIZE)

// A count read from a peer must be consistent with the bytes that follow it:
// every record needs at least a fixed-size prefix, so an impossible count is
// rejected before the processing loop can apply a partial result set and then
// fail half-way through on the truncated remainder.
#define CHECK_PACKET_SANE_COUNT(COUNT, MIN_RECORD_SIZE) \
	if ((sint64)(COUNT) * (sint64)(MIN_RECORD_SIZE) > bio.GetAvailable()) \
	throw wxString(CFormat("***NOTE: Received impossible count (%u) with %u bytes available in %s") % \
		       (uint32_t)(COUNT) % (uint32_t)bio.GetAvailable() % wxString::FromAscii(__FUNCTION__))

#define CHECK_TRACKED_PACKET(OPCODE) \
	if (!IsOnOutTrackList(ip, OPCODE)) \
	throw wxString(CFormat("***NOTE: Received unrequested response packet, size (%u) in %s") % \
		       lenPacket % wxString::FromAscii(__FUNCTION__))

////////////////////////////////////////
using namespace Kademlia;
////////////////////////////////////////

namespace
{
// The minimum-size check alone cannot detect a truncated variable-length tag in
// a later record. Parse all records before the caller applies any of them.
void CheckTagRecords(CMemFile &bio, uint16_t count)
{
	CHECK_PACKET_SANE_COUNT(count, 17);
	const uint64 start = bio.GetPosition();
	for (uint16_t i = 0; i < count; ++i) {
		bio.ReadUInt128();
		CScopedContainer<TagPtrList> tags;
		bio.ReadTagPtrList(tags.get(), true /*bOptUTF8*/);
	}
	bio.Seek(static_cast<sint64>(start), wxFromStart);
}

// Log the key result already computed by ClientUDPSocket.cpp; the same value is counted below.
void LogReceiverKey(const char *request, uint32_t ip, uint16_t port, bool validReceiverKey)
{
	AddDebugLogLineN(logClientKadUDP,
		wxString(request) + " from " + KadIPPortToString(ip, port) + ": receiver key " +
			(validReceiverKey ? "valid" : "not valid"));
}
} // namespace

CKademliaUDPListener::~CKademliaUDPListener()
{
	// report timeout to all pending FetchNodeIDRequests
	for (FetchNodeIDList::iterator it = m_fetchNodeIDRequests.begin(); it != m_fetchNodeIDRequests.end();
		++it) {
		it->requester->KadSearchNodeIDByIPResult(KCSR_TIMEOUT, NULL);
	}
}

// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::Bootstrap(
	uint32_t ip, uint16_t port, uint8_t kadVersion, const CUInt128 *cryptTargetID)
{
	wxASSERT(ip);

	DebugSend(Kad2BootstrapReq, ip, port);
	CMemFile bio(0);
	if (kadVersion >= 6) {
		SendPacket(bio, KADEMLIA2_BOOTSTRAP_REQ, ip, port, 0, cryptTargetID);
	} else {
		SendPacket(bio, KADEMLIA2_BOOTSTRAP_REQ, ip, port, 0, NULL);
	}
}

// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::SendMyDetails(uint8_t opcode,
	uint32_t ip,
	uint16_t port,
	uint8_t kadVersion,
	const CKadUDPKey &targetKey,
	const CUInt128 *cryptTargetID,
	bool requestAckPacket)
{
	CMemFile packetdata;
	packetdata.WriteUInt128(CKademlia::GetPrefs()->GetKadID());

	if (kadVersion > 1) {
		packetdata.WriteUInt16(thePrefs::GetPort());
		packetdata.WriteUInt8(CKademlia::GetPrefs()->GetAdvertisedKadVersion());
		uint8_t tagCount = 0;
		if (!CKademlia::GetPrefs()->GetUseExternKadPort()) {
			tagCount++;
		}
		if (kadVersion >= 8 && (requestAckPacket || CKademlia::GetPrefs()->GetFirewalled() ||
					       CUDPFirewallTester::IsFirewalledUDP(true))) {
			tagCount++;
		}
		packetdata.WriteUInt8(tagCount);
		if (!CKademlia::GetPrefs()->GetUseExternKadPort()) {
			packetdata.WriteTag(
				CTagVarInt(TAG_SOURCEUPORT, CKademlia::GetPrefs()->GetInternKadPort()));
		}
		if (kadVersion >= 8 && (requestAckPacket || CKademlia::GetPrefs()->GetFirewalled() ||
					       CUDPFirewallTester::IsFirewalledUDP(true))) {
			// If we are firewalled we send this tag, so the other client does not add
			// us to his routing table (if UDP firewalled) and for statistics (if TCP
			// firewalled). Layout: 5 reserved, 1 requesting HELLO_RES_ACK, 1 TCP
			// firewalled, 1 UDP firewalled.
			packetdata.WriteTag(CTagVarInt(TAG_KADMISCOPTIONS,
				(uint8_t)((requestAckPacket ? 1 : 0) << 2 |
					  (CKademlia::GetPrefs()->GetFirewalled() ? 1 : 0) << 1 |
					  (CUDPFirewallTester::IsFirewalledUDP(true) ? 1 : 0))));
		}
		if (kadVersion >= 6) {
			if (cryptTargetID == NULL || *cryptTargetID == 0) {
				AddDebugLogLineN(logClientKadUDP,
					CFormat("Sending hello response to crypt enabled Kad Node which "
						"provided an empty NodeID: %s (%u)") %
						KadIPToString(ip) % kadVersion);
				SendPacket(packetdata, opcode, ip, port, targetKey, NULL);
			} else {
				SendPacket(packetdata, opcode, ip, port, targetKey, cryptTargetID);
			}
		} else {
			SendPacket(packetdata, opcode, ip, port, 0, NULL);
			wxASSERT(targetKey.IsEmpty());
		}
	} else {
		wxFAIL; // can never happen
	}
}

// Kad1.0 and Kad2.0 currently.
void CKademliaUDPListener::FirewalledCheck(
	uint32_t ip, uint16_t port, const CKadUDPKey &senderKey, uint8_t kadVersion)
{
	if (kadVersion > 6) {
		// new opcode since 0.49a with extended information to support obfuscated connections properly
		CMemFile packetdata(19);
		packetdata.WriteUInt16(thePrefs::GetPort());
		packetdata.WriteUInt128(CKademlia::GetPrefs()->GetClientHash());
		packetdata.WriteUInt8(CPrefs::GetMyConnectOptions(true, false));
		DebugSend(KadFirewalled2Req, ip, port);
		SendPacket(packetdata, KADEMLIA_FIREWALLED2_REQ, ip, port, senderKey, NULL);
	} else {
		CMemFile packetdata(2);
		packetdata.WriteUInt16(thePrefs::GetPort());
		DebugSend(KadFirewalledReq, ip, port);
		SendPacket(packetdata, KADEMLIA_FIREWALLED_REQ, ip, port, senderKey, NULL);
	}
	theApp->clientlist->AddKadFirewallRequest(wxUINT32_SWAP_ALWAYS(ip));
}

void CKademliaUDPListener::SendNullPacket(uint8_t opcode,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &targetKey,
	const CUInt128 *cryptTargetID)
{
	CMemFile packetdata(0);
	SendPacket(packetdata, opcode, ip, port, targetKey, cryptTargetID);
}

bool CKademliaUDPListener::SendPublishSourcePacket(
	const CContact &contact, const CUInt128 &targetID, const CUInt128 &contactID, const TagPtrList &tags)
{
	uint8_t opcode;
	CMemFile packetdata;
	packetdata.WriteUInt128(targetID);
	if (contact.GetVersion() >= 4 /*47c*/) {
		opcode = KADEMLIA2_PUBLISH_SOURCE_REQ;
		packetdata.WriteUInt128(contactID);
		packetdata.WriteTagPtrList(tags);
		DebugSend(Kad2PublishSrcReq, contact.GetIPAddress(), contact.GetUDPPort());
	} else {
		opcode = KADEMLIA_PUBLISH_REQ;
		// We only use this for publishing sources now.. So we always send one here..
		packetdata.WriteUInt16(1);
		packetdata.WriteUInt128(contactID);
		packetdata.WriteTagPtrList(tags);
		DebugSend(KadPublishReq, contact.GetIPAddress(), contact.GetUDPPort());
	}
	if (contact.GetVersion() >= 6) { // obfuscated ?
		const CUInt128 &clientID = contact.GetClientID();
		return SendPacket(packetdata,
			opcode,
			contact.GetIPAddress(),
			contact.GetUDPPort(),
			contact.GetUDPKey(),
			&clientID);
	} else {
		return SendPacket(
			packetdata, opcode, contact.GetIPAddress(), contact.GetUDPPort(), 0, nullptr);
	}
}

void CKademliaUDPListener::ProcessPacket(const uint8_t *data,
	uint32_t lenData,
	uint32_t ip,
	uint16_t port,
	bool validReceiverKey,
	const CKadUDPKey &senderKey)
{
	// we do not accept (<= 0.48a) unencrypted incoming packets from port 53 (DNS) to avoid attacks based
	// on DNS protocol confusion
	if (port == 53 && senderKey.IsEmpty()) {
		AddDebugLogLineN(logKadPacketTracking,
			"Dropping incoming unencrypted packet on port 53 (DNS), IP: " + KadIPToString(ip));
		return;
	}

	// Update connection state only when it changes.
	bool curCon = CKademlia::GetPrefs()->HasHadContact();
	CKademlia::GetPrefs()->SetLastContact();
	CUDPFirewallTester::Connected();
	if (curCon != CKademlia::GetPrefs()->HasHadContact()) {
		theApp->ShowConnectionState();
	}

	uint8_t opcode = data[1];
	const uint8_t *packetData = data + 2;
	uint32_t lenPacket = lenData - 2;

	Kademlia::CBuddyStats::Serving &buddyServing = theApp->clientlist->GetBuddyStats().serving;
	if (opcode == KADEMLIA_CALLBACK_REQ) {
		buddyServing.callbackRequestsPerClient.Add(ip, 1, ::GetTickCount64());
	}
	const IncomingPacket admission = InTrackListIsAllowedPacket(ip, opcode, validReceiverKey);
	if (admission != IncomingPacket::Allowed) {
		if (opcode == KADEMLIA_FINDBUDDY_REQ) {
			++buddyServing.requestsRateLimited;
			theApp->clientlist->LogBuddyPacketLimited("Buddy request",
				KadIPPortToString(ip, port),
				InTrackListCount(ip, opcode),
				InTrackListAllowedPerMinute(opcode),
				nullptr);
		} else if (opcode == KADEMLIA_CALLBACK_REQ) {
			++buddyServing.relays.callbacksRateLimited;
			uint8_t destination[16];
			const bool hasDestination = lenPacket >= sizeof(destination);
			if (hasDestination) {
				CMemFile peek(packetData, sizeof(destination));
				peek.ReadUInt128().ToByteArray(destination);
			}
			theApp->clientlist->LogBuddyPacketLimited("Callback request",
				KadIPPortToString(ip, port),
				InTrackListCount(ip, opcode),
				InTrackListAllowedPerMinute(opcode),
				hasDestination ? destination : nullptr);
		}
		// Only keyed packets reach MassiveFlood, so spoofing cannot get an honest peer banned.
		if (admission == IncomingPacket::MassiveFlood) {
			theApp->clientlist->AddBannedClient(wxUINT32_SWAP_ALWAYS(ip));
			CContact *contact = CKademlia::GetRoutingZone()->GetContact(ip, port, false);
			if (contact != nullptr) {
				contact->Expire();
			}
		}
		return;
	}

	switch (opcode) {
	case KADEMLIA2_BOOTSTRAP_REQ:
		DebugRecv(Kad2BootstrapReq, ip, port);
		Process2BootstrapRequest(ip, port, senderKey);
		break;
	case KADEMLIA2_BOOTSTRAP_RES:
		DebugRecv(Kad2BootstrapRes, ip, port);
		Process2BootstrapResponse(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA2_HELLO_REQ:
		DebugRecv(Kad2HelloReq, ip, port);
		Process2HelloRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA2_HELLO_RES:
		DebugRecv(Kad2HelloRes, ip, port);
		Process2HelloResponse(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA2_HELLO_RES_ACK:
		DebugRecv(Kad2HelloResAck, ip, port);
		Process2HelloResponseAck(packetData, lenPacket, ip, validReceiverKey);
		break;
	case KADEMLIA2_REQ:
		DebugRecv(Kad2Req, ip, port);
		ProcessKademlia2Request(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA2_RES:
		DebugRecv(Kad2Res, ip, port);
		ProcessKademlia2Response(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA2_SEARCH_NOTES_REQ:
		DebugRecv(Kad2SearchNotesReq, ip, port);
		Process2SearchNotesRequest(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA2_SEARCH_KEY_REQ:
		DebugRecv(Kad2SearchKeyReq, ip, port);
		Process2SearchKeyRequest(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA2_SEARCH_SOURCE_REQ:
		DebugRecv(Kad2SearchSourceReq, ip, port);
		Process2SearchSourceRequest(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA_SEARCH_RES:
		DebugRecv(KadSearchRes, ip, port);
		ProcessSearchResponse(packetData, lenPacket, ip, port);
		break;
	case KADEMLIA_SEARCH_NOTES_RES:
		DebugRecv(KadSearchNotesRes, ip, port);
		ProcessSearchNotesResponse(packetData, lenPacket, ip, port);
		break;
	case KADEMLIA2_SEARCH_RES:
		DebugRecv(Kad2SearchRes, ip, port);
		Process2SearchResponse(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA2_PUBLISH_NOTES_REQ:
		DebugRecv(Kad2PublishNotesReq, ip, port);
		LogReceiverKey("Kad2 notes publish", ip, port, validReceiverKey);
		Process2PublishNotesRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA2_PUBLISH_KEY_REQ:
		DebugRecv(Kad2PublishKeyReq, ip, port);
		LogReceiverKey("Kad2 keyword publish", ip, port, validReceiverKey);
		Process2PublishKeyRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA2_PUBLISH_SOURCE_REQ:
		DebugRecv(Kad2PublishSourceReq, ip, port);
		LogReceiverKey("Kad2 source publish", ip, port, validReceiverKey);
		Process2PublishSourceRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA_PUBLISH_RES:
		DebugRecv(KadPublishRes, ip, port);
		ProcessPublishResponse(packetData, lenPacket, ip, port);
		break;
	case KADEMLIA2_PUBLISH_RES:
		DebugRecv(Kad2PublishRes, ip, port);
		Process2PublishResponse(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA_FIREWALLED_REQ:
		DebugRecv(KadFirewalledReq, ip, port);
		LogReceiverKey("Kad firewall check", ip, port, validReceiverKey);
		ProcessFirewalledRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA_FIREWALLED2_REQ:
		DebugRecv(KadFirewalled2Req, ip, port);
		LogReceiverKey("Kad firewall2 check", ip, port, validReceiverKey);
		ProcessFirewalled2Request(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA_FIREWALLED_RES:
		DebugRecv(KadFirewalledRes, ip, port);
		ProcessFirewalledResponse(packetData, lenPacket, ip, senderKey);
		break;
	case KADEMLIA_FIREWALLED_ACK_RES:
		DebugRecv(KadFirewalledAck, ip, port);
		ProcessFirewalledAckResponse(lenPacket, ip);
		break;
	case KADEMLIA_FINDBUDDY_REQ:
		DebugRecv(KadFindBuddyReq, ip, port);
		LogReceiverKey("Kad find buddy request", ip, port, validReceiverKey);
		ProcessFindBuddyRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA_FINDBUDDY_RES:
		DebugRecv(KadFindBuddyRes, ip, port);
		ProcessFindBuddyResponse(packetData, lenPacket, ip, port, senderKey);
		break;
	case KADEMLIA_CALLBACK_REQ:
		DebugRecv(KadCallbackReq, ip, port);
		LogReceiverKey("Kad callback request", ip, port, validReceiverKey);
		ProcessCallbackRequest(packetData, lenPacket, ip, port, senderKey, validReceiverKey);
		break;
	case KADEMLIA2_PING:
		DebugRecv(Kad2Ping, ip, port);
		Process2Ping(ip, port, senderKey);
		break;
	case KADEMLIA2_PONG:
		DebugRecv(Kad2Pong, ip, port);
		Process2Pong(packetData, lenPacket, ip);
		break;
	case KADEMLIA2_FIREWALLUDP:
		DebugRecv(Kad2FirewallUDP, ip, port);
		Process2FirewallUDP(packetData, lenPacket, ip);
		break;

	// old Kad1 opcodes which we don't handle anymore
	case KADEMLIA_BOOTSTRAP_REQ_DEPRECATED:
	case KADEMLIA_BOOTSTRAP_RES_DEPRECATED:
	case KADEMLIA_HELLO_REQ_DEPRECATED:
	case KADEMLIA_HELLO_RES_DEPRECATED:
	case KADEMLIA_REQ_DEPRECATED:
	case KADEMLIA_RES_DEPRECATED:
	case KADEMLIA_PUBLISH_NOTES_REQ_DEPRECATED:
	case KADEMLIA_PUBLISH_NOTES_RES_DEPRECATED:
	case KADEMLIA_SEARCH_REQ:
	case KADEMLIA_PUBLISH_REQ:
	case KADEMLIA_SEARCH_NOTES_REQ:
		break;

	default: {
		throw wxString(
			CFormat("Unknown opcode %02x on CKademliaUDPListener::ProcessPacket()") % opcode);
	}
	}
}

// Used only for Kad2.0
bool CKademliaUDPListener::AddContact2(const uint8_t *data,
	uint32_t lenData,
	uint32_t ip,
	uint16_t &port,
	uint8_t *outVersion,
	const CKadUDPKey &udpKey,
	bool &ipVerified,
	bool update,
	bool fromHelloReq,
	bool *outRequestsACK,
	CUInt128 *outContactID)
{
	if (outRequestsACK != 0) {
		*outRequestsACK = false;
	}

	CMemFile bio(data, lenData);
	CUInt128 id = bio.ReadUInt128();
	if (outContactID != NULL) {
		*outContactID = id;
	}
	uint16_t tport = bio.ReadUInt16();
	uint8_t version = bio.ReadUInt8();
	if (version == 0) {
		throw wxString(CFormat("***NOTE: Received invalid Kademlia2 version (%u) in %s") % version %
			       wxString::FromAscii(__FUNCTION__));
	}
	if (outVersion != NULL) {
		*outVersion = version;
	}
	bool udpFirewalled = false;
	bool tcpFirewalled = false;
	uint8_t tags = bio.ReadUInt8();
	while (tags) {
		CTag *tag = bio.ReadTag(true);
		if (!tag->GetName().Cmp(TAG_SOURCEUPORT)) {
			if (tag->IsInt() && (uint16_t)tag->GetInt() > 0) {
				port = tag->GetInt();
			}
		} else if (!tag->GetName().Cmp(TAG_KADMISCOPTIONS)) {
			if (tag->IsInt() && tag->GetInt() > 0) {
				udpFirewalled = (tag->GetInt() & 0x01) > 0;
				tcpFirewalled = (tag->GetInt() & 0x02) > 0;
				if ((tag->GetInt() & 0x04) > 0) {
					if (outRequestsACK != NULL) {
						if (version >= 8) {
							*outRequestsACK = true;
						}
					} else {
						// The "requests ACK" bit is only meaningful in a
						// KADEMLIA2_HELLO_RES; a HELLO_REQ carrying it is
						// nonstandard. It is remote-controllable, though,
						// so log and ignore rather than asserting (#267).
						AddDebugLogLineN(logClientKadUDP,
							"Ignoring unexpected 'requests ACK' bit in a Kad2 "
							"HELLO_REQ (sender: " +
								KadIPToString(ip) + ")");
					}
				}
			}
		}
		delete tag;
		--tags;
	}

	// check if we are waiting for information (nodeid) about this client and if so inform the requester
	for (FetchNodeIDList::iterator it = m_fetchNodeIDRequests.begin(); it != m_fetchNodeIDRequests.end();
		++it) {
		if (it->ip == ip && it->tcpPort == tport) {
			uint8_t uchID[16];
			id.ToByteArray(uchID);
			it->requester->KadSearchNodeIDByIPResult(KCSR_SUCCEEDED, uchID);
			m_fetchNodeIDRequests.erase(it);
			break;
		}
	}

	if (fromHelloReq && version >= 8) {
		// Statistics only: the ratio of UDP-firewalled users is estimated by counting how
		// many of the nodes that have us in their routing table -- ours is supposed to hold
		// no UDP-firewalled nodes -- report themselves firewalled. Only works while we are
		// not firewalled ourselves.
		CKademlia::GetPrefs()->StatsIncUDPFirewalledNodes(udpFirewalled);
		CKademlia::GetPrefs()->StatsIncTCPFirewalledNodes(tcpFirewalled);
	}

	if (!udpFirewalled) { // do not add (or update) UDP firewalled sources to our routing table
		return CKademlia::GetRoutingZone()->Add(
			id, ip, port, tport, version, udpKey, ipVerified, update, true);
	} else {
		AddDebugLogLineN(logKadRouting,
			"Not adding firewalled client to routing table (" + KadIPToString(ip) + ")");
		return false;
	}
}

// KADEMLIA2_BOOTSTRAP_REQ
// Used only for Kad2.0
void CKademliaUDPListener::Process2BootstrapRequest(uint32_t ip, uint16_t port, const CKadUDPKey &senderKey)
{
	ContactList contacts;
	uint16_t numContacts = (uint16_t)CKademlia::GetRoutingZone()->GetBootstrapContacts(&contacts, 20);

	// Response packet: at most 20 contacts, max size 521 = 2 + 25(20) + 19.
	CMemFile packetdata(521);

	packetdata.WriteUInt128(CKademlia::GetPrefs()->GetKadID());
	packetdata.WriteUInt16(thePrefs::GetPort());
	packetdata.WriteUInt8(CKademlia::GetPrefs()->GetAdvertisedKadVersion());

	packetdata.WriteUInt16(numContacts);
	CContact *contact;
	for (ContactList::const_iterator it = contacts.begin(); it != contacts.end(); ++it) {
		contact = *it;
		packetdata.WriteUInt128(contact->GetClientID());
		packetdata.WriteUInt32(contact->GetIPAddress());
		packetdata.WriteUInt16(contact->GetUDPPort());
		packetdata.WriteUInt16(contact->GetTCPPort());
		packetdata.WriteUInt8(contact->GetVersion());
	}

	DebugSend(Kad2BootstrapRes, ip, port);
	SendPacket(packetdata, KADEMLIA2_BOOTSTRAP_RES, ip, port, senderKey, NULL);
}

// KADEMLIA2_BOOTSTRAP_RES
// Used only for Kad2.0
void CKademliaUDPListener::Process2BootstrapResponse(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	CHECK_TRACKED_PACKET(KADEMLIA2_BOOTSTRAP_REQ);

	CRoutingZone *routingZone = CKademlia::GetRoutingZone();

	CMemFile bio(packetData, lenPacket);
	CUInt128 contactID = bio.ReadUInt128();
	uint16_t tport = bio.ReadUInt16();
	uint8_t version = bio.ReadUInt8();
	uint16_t numContacts = bio.ReadUInt16();
	// Validate the whole contact list before adding even the responding peer.
	CHECK_PACKET_SANE_COUNT(numContacts, 25);
	// If we know no contacts yet and try to bootstrap, assume every contact is verified to
	// speed the connect up. The attack vectors for exploiting this are very small with no major
	// effects, so it is a good trade.
	bool assumeVerified = CKademlia::GetRoutingZone()->GetNumContacts() == 0;

	if (CKademlia::s_bootstrapList.empty()) {
		// The responder speaks for itself; the contacts it lists are mentions.
		routingZone->Add(
			contactID, ip, port, tport, version, senderKey, validReceiverKey, true, false, true);
	}

	while (numContacts) {
		contactID = bio.ReadUInt128();
		ip = bio.ReadUInt32();
		port = bio.ReadUInt16();
		tport = bio.ReadUInt16();
		version = bio.ReadUInt8();
		bool verified = assumeVerified;
		routingZone->Add(contactID, ip, port, tport, version, 0, verified, false, false);
		numContacts--;
	}
}

// KADEMLIA2_HELLO_REQ
// Used in Kad2.0 only
void CKademliaUDPListener::Process2HelloRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	DEBUG_ONLY(uint16_t dbgOldUDPPort = port;)
	uint8_t contactVersion = 0;
	CUInt128 contactID;
	bool addedOrUpdated = AddContact2(packetData,
		lenPacket,
		ip,
		port,
		&contactVersion,
		senderKey,
		validReceiverKey,
		true,
		true,
		NULL,
		&contactID); // might change (udp)port, validReceiverKey
	if (contactVersion < 2) {
		throw wxString(CFormat("***NOTE: Received invalid Kademlia2 version (%u) in %s") %
			       contactVersion % wxString::FromAscii(__FUNCTION__));
	}
#ifdef __DEBUG__
	if (dbgOldUDPPort != port) {
		AddDebugLogLineN(logClientKadUDP,
			CFormat("KadContact %s uses his internal (%u) instead external (%u) UDP Port") %
				KadIPToString(ip) % port % dbgOldUDPPort);
	}
#endif

	DebugSend(Kad2HelloRes, ip, port);
	// If this contact was added or updated -- so not filtered or invalid -- to our routing
	// table, and did not already send a valid receiver key or is not already verified there,
	// request an additional ACK package to complete a three-way handshake and verify the remote
	// IP.
	SendMyDetails(KADEMLIA2_HELLO_RES,
		ip,
		port,
		contactVersion,
		senderKey,
		&contactID,
		addedOrUpdated && !validReceiverKey);

	if (addedOrUpdated && !validReceiverKey && contactVersion == 7 && !HasActiveLegacyChallenge(ip)) {
		// Kad Version 7 doesn't support HELLO_RES_ACK but sender/receiver keys, so send a ping to
		// validate
		DebugSend(Kad2Ping, ip, port);
		SendNullPacket(KADEMLIA2_PING, ip, port, senderKey, NULL);
#ifdef __DEBUG__
		CContact *contact = CKademlia::GetRoutingZone()->GetContact(contactID);
		if (contact != NULL) {
			if (contact->GetType() < 2) {
				AddDebugLogLineN(logKadRouting,
					"Sending (ping) challenge to a long known contact (should be "
					"verified already) - " +
						KadIPToString(ip));
			}
		} else {
			wxFAIL;
		}
#endif
	} else if (CKademlia::GetPrefs()->FindExternKadPort(false) &&
		   contactVersion > 5) { // do we need to find out our extern port?
		DebugSend(Kad2Ping, ip, port);
		SendNullPacket(KADEMLIA2_PING, ip, port, senderKey, NULL);
	}

	if (addedOrUpdated && !validReceiverKey && contactVersion < 7 && !HasActiveLegacyChallenge(ip)) {
		// we need to verify this contact but it doesn't support HELLO_RES_ACK nor keys, do a little
		// workaround
		SendLegacyChallenge(ip, port, contactID);
	}

	// Check if firewalled
	if (CKademlia::GetPrefs()->GetRecheckIP()) {
		FirewalledCheck(ip, port, senderKey, contactVersion);
	}
}

// KADEMLIA2_HELLO_RES_ACK
// Used in Kad2.0 only
void CKademliaUDPListener::Process2HelloResponseAck(
	const uint8_t *packetData, uint32_t lenPacket, uint32_t ip, bool validReceiverKey)
{
	CHECK_PACKET_MIN_SIZE(17);
	CHECK_TRACKED_PACKET(KADEMLIA2_HELLO_RES);

	if (!validReceiverKey) {
		AddDebugLogLineN(
			logClientKadUDP, "Receiver key is invalid! (sender: " + KadIPToString(ip) + ")");
		return;
	}

	// Additional packet to complete a three-way-handshake, making sure the remote contact is not using a
	// spoofed ip.
	CMemFile bio(packetData, lenPacket);
	CUInt128 remoteID = bio.ReadUInt128();
	// cppcheck-suppress duplicateBranch
	if (!CKademlia::GetRoutingZone()->VerifyContact(remoteID, ip)) {
		AddDebugLogLineN(logKadRouting,
			"Unable to find valid sender in routing table (sender: " + KadIPToString(ip) + ")");
	} else {
		AddDebugLogLineN(
			logKadRouting, "Verified contact (" + KadIPToString(ip) + ") by HELLO_RES_ACK");
	}
}

// KADEMLIA2_HELLO_RES
// Used in Kad2.0 only
void CKademliaUDPListener::Process2HelloResponse(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	CHECK_TRACKED_PACKET(KADEMLIA2_HELLO_REQ);

	// Add or Update contact.
	uint8_t contactVersion;
	CUInt128 contactID;
	bool sendACK = false;
	bool addedOrUpdated = AddContact2(packetData,
		lenPacket,
		ip,
		port,
		&contactVersion,
		senderKey,
		validReceiverKey,
		true,
		false,
		&sendACK,
		&contactID);

	if (sendACK) {
		// the client requested us to send an ACK packet, which proves that we're not a spoofed fake
		// contact fulfill his wish
		if (senderKey.IsEmpty()) {
			// but we don't have a valid sender key - there is no point to reply in this case
			// most likely a bug in the remote client
			AddDebugLogLineN(logClientKadUDP,
				"Remote client demands ACK, but didn't send any sender key! (sender: " +
					KadIPToString(ip) + ")");
		} else {
			CMemFile packet(17);
			packet.WriteUInt128(CKademlia::GetPrefs()->GetKadID());
			packet.WriteUInt8(0); // no tags at this time
			DebugSend(Kad2HelloResAck, ip, port);
			SendPacket(packet, KADEMLIA2_HELLO_RES_ACK, ip, port, senderKey, NULL);
		}
	} else if (addedOrUpdated && !validReceiverKey && contactVersion < 7) {
		// Even though this is supposedly an answer to a request of ours, it can still be
		// spoofed as long as the attacker knows we would send a HELLO_REQ, which in this
		// case is quite often. So for old Kad versions with no key support we need this.
		SendLegacyChallenge(ip, port, contactID);
	}

	// do we need to find out our extern port?
	if (CKademlia::GetPrefs()->FindExternKadPort(false) && contactVersion > 5) {
		DebugSend(Kad2Ping, ip, port);
		SendNullPacket(KADEMLIA2_PING, ip, port, senderKey, NULL);
	}

	// Check if firewalled
	if (CKademlia::GetPrefs()->GetRecheckIP()) {
		FirewalledCheck(ip, port, senderKey, contactVersion);
	}
}

// KADEMLIA2_REQ
// Used in Kad2.0 only
void CKademliaUDPListener::ProcessKademlia2Request(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	CMemFile bio(packetData, lenPacket);
	uint8_t type = bio.ReadUInt8();
	type &= 0x1F;
	if (type == 0) {
		throw wxString(CFormat("***NOTE: Received wrong type (0x%02x) in %s") % type %
			       wxString::FromAscii(__FUNCTION__));
	}

	CUInt128 target = bio.ReadUInt128();
	CUInt128 distance(CKademlia::GetPrefs()->GetKadID());
	distance ^= target;

	// This makes sure we are not mistaken identify. Some client may have fresh installed and have a new
	// KadID.
	CUInt128 check = bio.ReadUInt128();
	if (CKademlia::GetPrefs()->GetKadID() == check) {
		ContactMap results;
		CKademlia::GetRoutingZone()->GetClosestTo(2, target, distance, type, &results);
		uint8_t count = (uint8_t)results.size();

		// Response: max count 32, size 817 = 16 + 1 + 25(32).
		CMemFile packetdata(817);
		packetdata.WriteUInt128(target);
		packetdata.WriteUInt8(count);
		CContact *c;
		for (ContactMap::const_iterator it = results.begin(); it != results.end(); ++it) {
			c = it->second;
			packetdata.WriteUInt128(c->GetClientID());
			packetdata.WriteUInt32(c->GetIPAddress());
			packetdata.WriteUInt16(c->GetUDPPort());
			packetdata.WriteUInt16(c->GetTCPPort());
			packetdata.WriteUInt8(
				c->GetVersion()); //<- Kad Version inserted to allow backward compatibility.
		}

		DebugSendF(CFormat("Kad2Res (count=%u)") % count, ip, port);
		SendPacket(packetdata, KADEMLIA2_RES, ip, port, senderKey, NULL);
	}
}

// KADEMLIA2_RES
// Used in Kad2.0 only
void CKademliaUDPListener::ProcessKademlia2Response(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	CHECK_TRACKED_PACKET(KADEMLIA2_REQ);

	CRoutingZone *routingZone = CKademlia::GetRoutingZone();

	CMemFile bio(packetData, lenPacket);
	CUInt128 target = bio.ReadUInt128();
	uint8_t numContacts = bio.ReadUInt8();

	// Is this one of our legacy challenge packets?
	CUInt128 contactID;
	if (IsLegacyChallenge(target, ip, KADEMLIA2_REQ, contactID)) {
		// yup it is, set the contact as verified
		// cppcheck-suppress duplicateBranch
		if (!routingZone->VerifyContact(contactID, ip)) {
			AddDebugLogLineN(logKadRouting,
				"Unable to find valid sender in routing table (sender: " + KadIPToString(ip) +
					")");
		} else {
			AddDebugLogLineN(logKadRouting,
				"Verified contact with legacy challenge (Kad2Req) - " + KadIPToString(ip));
		}
		return; // we do not actually care for its other content
	}
	CHECK_PACKET_EXACT_SIZE(16 + 1 + (16 + 4 + 2 + 2 + 1) * numContacts);

	// is this a search for firewallcheck ips?
	bool isFirewallUDPCheckSearch = false;
	if (CUDPFirewallTester::IsFWCheckUDPRunning() && CSearchManager::IsFWCheckUDPSearch(target)) {
		isFirewallUDPCheckSearch = true;
	}

	DEBUG_ONLY(uint32_t ignoredCount = 0;)
	DEBUG_ONLY(uint32_t kad1Count = 0;)
	CScopedPtr<ContactList> results;
	for (uint8_t i = 0; i < numContacts; i++) {
		CUInt128 id = bio.ReadUInt128();
		uint32_t contactIP = bio.ReadUInt32();
		uint16_t contactPort = bio.ReadUInt16();
		uint16_t tport = bio.ReadUInt16();
		uint8_t version = bio.ReadUInt8();
		uint32_t hostIP = wxUINT32_SWAP_ALWAYS(contactIP);
		if (version > 1) { // Kad1 nodes are no longer accepted and ignored
			if (::IsGoodIPPort(hostIP, contactPort, thePrefs::FilterLanIPs())) {
				if (!theApp->ipfilter->IsFiltered(hostIP) &&
					!(contactPort == 53 &&
						version <= 5) /*No DNS Port without encryption*/) {
					if (isFirewallUDPCheckSearch) {
						// UDP FirewallCheck searches are special: they need
						// an IP we have not sent a UDP message to, so these
						// contacts are neither added to the routing zone
						// nor handed back to the search manager, which
						// would UDP-ask them for further results. Reporting
						// them only to FirewallChecker cripples the search,
						// which does not matter: only the IPs do.
						CUDPFirewallTester::AddPossibleTestContact(id,
							contactIP,
							contactPort,
							tport,
							target,
							version,
							0,
							false);
					} else {
						bool verified = false;
						bool wasAdded = routingZone->AddUnfiltered(id,
							contactIP,
							contactPort,
							tport,
							version,
							0,
							verified,
							false,
							false);
						CContact *temp = new CContact(id,
							contactIP,
							contactPort,
							tport,
							version,
							0,
							false,
							target);
						if (wasAdded || routingZone->IsAcceptableContact(temp)) {
							results->push_back(temp);
						} else {
							DEBUG_ONLY(ignoredCount++;)
							delete temp;
						}
					}
				}
			}
		} else {
			DEBUG_ONLY(kad1Count++;)
		}
	}

#ifdef __DEBUG__
	if (ignoredCount > 0) {
		AddDebugLogLineN(logKadRouting,
			CFormat("Ignored %u bad %s in routing answer from %s") % ignoredCount %
				(ignoredCount > 1 ? "contacts" : "contact") % KadIPToString(ip));
	}
	if (kad1Count > 0) {
		AddDebugLogLineN(logKadRouting,
			CFormat("Ignored %u kad1 %s in routing answer from %s") % kad1Count %
				(kad1Count > 1 ? "contacts" : "contact") % KadIPToString(ip));
	}
#endif

	CSearchManager::ProcessResponse(target, ip, port, senderKey, results.release());
}

// KADEMLIA2_SEARCH_KEY_REQ
// Used in Kad2.0 only
void CKademliaUDPListener::Process2SearchKeyRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	CMemFile bio(packetData, lenPacket);
	CUInt128 target = bio.ReadUInt128();
	uint16_t startPosition = bio.ReadUInt16();
	bool restrictive = ((startPosition & 0x8000) == 0x8000);
	startPosition &= 0x7FFF;
	SSearchTerm *pSearchTerms = NULL;
	if (restrictive) {
		pSearchTerms = ParseSearchExpression(bio);
		if (pSearchTerms == NULL) {
			throw wxString("Invalid search expression");
		}
	}
	CKademlia::GetIndexed()->SendValidKeywordResult(
		target, pSearchTerms, ip, port, false, startPosition, senderKey);
	if (pSearchTerms) {
		FreeSearchExpression(pSearchTerms);
	}
}

// KADEMLIA2_SEARCH_SOURCE_REQ
// Used in Kad2.0 only
void CKademliaUDPListener::Process2SearchSourceRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	CMemFile bio(packetData, lenPacket);
	CUInt128 target = bio.ReadUInt128();
	uint16_t startPosition = (bio.ReadUInt16() & 0x7FFF);
	uint64_t fileSize = bio.ReadUInt64();
	CKademlia::GetIndexed()->SendValidSourceResult(target, ip, port, startPosition, fileSize, senderKey);
}

void CKademliaUDPListener::ProcessSearchResponse(CMemFile &bio, uint32_t fromIP, uint16_t fromPort)
{
	CUInt128 target = bio.ReadUInt128();

	uint16_t count = bio.ReadUInt16();
	// Each result carries at least a 16-byte answer ID plus a tag-count byte.
	CheckTagRecords(bio, count);
	while (count > 0) {
		CUInt128 answer = bio.ReadUInt128();

		// Get info about the answer. NOTE: this is the one and only place in Kad where we
		// allow string conversion to the local code page when we did not receive a UTF8
		// string. It is for backward compatibility with search results, which are meant to
		// be VIEWED by the user and not fed back into the Kad engine. If that tag list is
		// ever used for anything but viewing, string conversion needs special care.
		CScopedContainer<TagPtrList> tags;
		bio.ReadTagPtrList(tags.get(), true /*bOptUTF8*/);
		CSearchManager::ProcessResult(target, answer, tags.get(), fromIP, fromPort);
		count--;
	}
	CSearchManager::ProcessResultReply(target, fromIP, fromPort);
}

// KADEMLIA_SEARCH_RES
// Used in Kad1.0 only
void CKademliaUDPListener::ProcessSearchResponse(
	const uint8_t *packetData, uint32_t lenPacket, uint32_t fromIP, uint16_t fromPort)
{
	CHECK_PACKET_MIN_SIZE(37);

	CMemFile bio(packetData, lenPacket);
	ProcessSearchResponse(bio, fromIP, fromPort);
}

// KADEMLIA2_SEARCH_RES
// Used in Kad2.0 only
void CKademliaUDPListener::Process2SearchResponse(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &WXUNUSED(senderKey))
{
	CMemFile bio(packetData, lenPacket);

	bio.ReadUInt128();

	ProcessSearchResponse(bio, ip, port);
}

// KADEMLIA2_PUBLISH_KEY_REQ
// Used in Kad2.0 only
void CKademliaUDPListener::Process2PublishKeyRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::KeywordPublish, validReceiverKey);
	if (!CKademlia::GetIndexed()->IsReady()) {
		return;
	}
	CIndexed *indexed = CKademlia::GetIndexed();

	// check if we are UDP firewalled
	if (CUDPFirewallTester::IsFirewalledUDP(true)) {
		// We are firewalled. We should not index this entry and give publisher a false report.
		return;
	}

	CMemFile bio(packetData, lenPacket);
	CUInt128 file = bio.ReadUInt128();

	CUInt128 distance(CKademlia::GetPrefs()->GetKadID());
	distance ^= file;

	if (distance.Get32BitChunk(0) > SEARCHTOLERANCE && !::IsLanIP(wxUINT32_SWAP_ALWAYS(ip))) {
		return;
	}

	DEBUG_ONLY(wxString strInfo;)
	uint16_t count = bio.ReadUInt16();
	// Each entry carries at least a 16-byte source ID plus a tag-count byte.
	CheckTagRecords(bio, count);
	uint8_t load = 0;
	bool refusedFull = false;
	while (count > 0) {
		DEBUG_ONLY(strInfo.Clear();)

		CUInt128 target = bio.ReadUInt128();

		Kademlia::CKeyEntry *entry = indexed->CreateKeyEntry();
		try {
			entry->m_uIP = ip;
			entry->m_uUDPport = port;
			entry->m_uKeyID = file;
			entry->m_uSourceID = target;
			entry->m_tLifeTime = (uint32_t)time(NULL) + KADEMLIAREPUBLISHTIMEK;
			entry->m_bSource = false;
			uint32_t tags = bio.ReadUInt8();
			while (tags > 0) {
				const uint64_t tagStart = bio.GetPosition();
				CTag *tag = bio.ReadTag(true);
				const uint32_t tagBytes = static_cast<uint32_t>(bio.GetPosition() - tagStart);
				if (tag) {
					if (!tag->GetName().Cmp(TAG_FILESIZE)) {
						if (entry->m_uSize == 0) {
							if (tag->IsBsob() && tag->GetBsobSize() == 8) {
								entry->m_uSize = PeekUInt64(tag->GetBsob());
							} else {
								entry->m_uSize = tag->GetInt();
							}
							DEBUG_ONLY(strInfo +=
								   CFormat("  Size=%u") % entry->m_uSize;)
						}
						delete tag; // tag is no longer stored, but membervar is used
					} else if (thePrefs::GetKadProtocol10() &&
						   !tag->GetName().Cmp(TAG_KADAICHHASHPUB)) {
						// With the feature off, preserve the legacy AddTag() path
						// below. AICH root hash of the published file (Kad protocol
						// version 0x09). Kept as a member rather than a tag:
						// MergeIPsAndFilenames() attaches it to this publisher and
						// maintains the popularity counts of the stored entry.
						//
						// The optional version filter rejects known legacy
						// publishers, but advertised versions are not authentication.
						// Unknown peers remain accepted. Search-result roots stay
						// untrusted until download sources corroborate them, with
						// either filter setting.
						if (tag->IsBsob() &&
							tag->GetBsobSize() == KAD_AICH_HASH_SIZE) {
							bool acceptTag = true;
							if (thePrefs::GetKadStrictAichPublishers()) {
								uint8_t publisherVersion = 0;
								CContact *publisher =
									CKademlia::GetRoutingZone()
										->GetContact(ip, port, false);
								if (publisher != nullptr) {
									publisherVersion =
										publisher->GetVersion();
								}
								if (publisherVersion != 0 &&
									!CKadAICHHashList::
										PeerSupportsAICHKeywordStorage(
											publisherVersion)) {
									acceptTag = false;
									AddDebugLogLineN(logClientKadUDP,
										CFormat("TAG_KADAICHHASHPUB "
											"received from node "
											"advertising Kad "
											"version %u (< "
											"0x09), rejecting. "
											"%s") %
											publisherVersion %
											KadIPToString(ip));
								}
							}
							if (acceptTag) {
								if (entry->GetAICHHashCount() == 0) {
									CKadAICHHash hash;
									memcpy(hash.data(),
										tag->GetBsob(),
										hash.size());
									entry->SetPublishedAICHHash(hash);
								} else {
									AddDebugLogLineN(logClientKadUDP,
										"Multiple TAG_KADAICHHASHPUB "
										"tags "
										"received for a single file "
										"from " +
											KadIPToString(ip));
								}
							}
						} else {
							AddDebugLogLineN(logClientKadUDP,
								"Bad TAG_KADAICHHASHPUB received from " +
									KadIPToString(ip));
						}
						delete tag; // tag is no longer stored, but membervar is used
					} else {
						entry->AddPublishedTag(
							std::unique_ptr<CTag>(tag), tagBytes, ip);
					}
				}
				tags--;
			}
#ifdef __DEBUG__
			strInfo += CFormat("  Name=\"%s\"") % entry->GetCommonFileName();
			AddDebugLogLineN(logClientKadUDP, strInfo);
#endif
		} catch (...) {
			delete entry;
			throw;
		}

		if (!indexed->AddKeyword(file, target, entry, load)) {
			// We have already indexed the maximum number of keywords. We stop indexing
			// but still report success: if a VERY busy node told the publisher it
			// failed, that busy node would spread to all the surrounding nodes and
			// cause popular keywords to be stored on MANY of them. Once full, we
			// periodically clean our list until we can store again.
			delete entry;
			entry = NULL;
			refusedFull = refusedFull || (load == 100 && indexed->IsKeywordIndexFull());
		}
		count--;
	}
	if (refusedFull) {
		// A refresh after the refused entry must not hide that this node is full.
		load = 100;
	}
	CMemFile packetdata(17);
	packetdata.WriteUInt128(file);
	packetdata.WriteUInt8(load);
	DebugSend(Kad2PublishRes, ip, port);
	SendPacket(packetdata, KADEMLIA2_PUBLISH_RES, ip, port, senderKey, NULL);
}

// KADEMLIA2_PUBLISH_SOURCE_REQ
// Used in Kad2.0 only
void CKademliaUDPListener::Process2PublishSourceRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::SourcePublish, validReceiverKey);
	if (!CKademlia::GetIndexed()->IsReady()) {
		return;
	}
	CIndexed *indexed = CKademlia::GetIndexed();

	// check if we are UDP firewalled
	if (CUDPFirewallTester::IsFirewalledUDP(true)) {
		// We are firewalled. We should not index this entry and give publisher a false report.
		return;
	}

	CMemFile bio(packetData, lenPacket);
	CUInt128 file = bio.ReadUInt128();

	CUInt128 distance(CKademlia::GetPrefs()->GetKadID());
	distance ^= file;

	if (distance.Get32BitChunk(0) > SEARCHTOLERANCE && !::IsLanIP(wxUINT32_SWAP_ALWAYS(ip))) {
		return;
	}

	DEBUG_ONLY(wxString strInfo;)
	uint8_t load = 0;
	bool flag = false;
	uint8_t sourceType = 0;
	bool carriesPointerTag = false;
	CUInt128 target = bio.ReadUInt128();
	// A pointer record is a publish whose key is the bitwise NOT of its own source ID. The NOT
	// commutes with any byte order, so the test does not depend on how a publisher lays the ID out.
	const bool isPointerRecord = (file ^ target) == CUInt128(true);
	Kademlia::CEntry *entry = new Kademlia::CEntry();
	try {
		entry->m_uIP = ip;
		entry->m_uUDPport = port;
		entry->m_uKeyID = file;
		entry->m_uSourceID = target;
		entry->m_bSource = false;
		entry->m_tLifeTime = (uint32_t)time(NULL) + KADEMLIAREPUBLISHTIMES;
		bool addUDPPortTag = true;
		// Tags this client does not understand are kept for the clients that do, within a
		// per-source and an index-wide byte budget. Past either, the source is stored without
		// the rest of them.
		uint32_t extraBytes = 0;
		bool extraFull = false;
		// Known tags skip that budget, so each is kept once: the first usable one.
		std::set<wxString> keptNames;
		uint32_t tags = bio.ReadUInt8();
		while (tags > 0) {
			const uint64_t tagStart = bio.GetPosition();
			CTag *tag = bio.ReadTag(true);
			const uint32_t tagBytes = static_cast<uint32_t>(bio.GetPosition() - tagStart);
			if (tag) {
				if (!tag->GetName().Cmp(TAG_SOURCETYPE)) {
					if (entry->m_bSource == false) {
						if (tag->IsInt()) {
							sourceType = static_cast<uint8_t>(tag->GetInt());
						}
						entry->AddTag(new CTagVarInt(TAG_SOURCEIP, entry->m_uIP), 0);
						entry->AddTag(tag, ip);
						entry->m_bSource = true;
					} else {
						// More than one sourcetype tag found.
						delete tag;
					}
				} else if (!tag->GetName().Cmp(TAG_SOURCEIP)) {
					// Ours is the packet address. Searchers and a reload take the last
					// one, so a publisher's would point them at any IP.
					delete tag;
				} else if (!tag->GetName().Cmp(TAG_FILESIZE)) {
					if (entry->m_uSize == 0) {
						if (tag->IsBsob() && tag->GetBsobSize() == 8) {
							entry->m_uSize = PeekUInt64(tag->GetBsob());
						} else {
							entry->m_uSize = tag->GetInt();
						}
						DEBUG_ONLY(strInfo += CFormat("  Size=%u") % entry->m_uSize;)
					}
					delete tag;
				} else if (!tag->GetName().Cmp(TAG_SOURCEPORT)) {
					if (entry->m_uTCPport == 0) {
						entry->m_uTCPport = (uint16_t)tag->GetInt();
						entry->AddTag(tag, ip);
					} else {
						// More than one port tag found
						delete tag;
					}
				} else if (!tag->GetName().Cmp(TAG_SOURCEUPORT)) {
					if (addUDPPortTag && tag->IsInt() && tag->GetInt() != 0) {
						entry->m_uUDPport = (uint16_t)tag->GetInt();
						entry->AddTag(tag, ip);
						addUDPPortTag = false;
					} else {
						// More than one udp port tag found
						delete tag;
					}
				} else if (!tag->GetName().Cmp(TAG_SERVERIP) ||
					   !tag->GetName().Cmp(TAG_SERVERPORT) ||
					   !tag->GetName().Cmp(TAG_ENCRYPTION)) {
					if (tag->IsInt() && keptNames.insert(tag->GetName()).second) {
						entry->AddTag(tag, ip);
					} else {
						delete tag;
					}
				} else if (!tag->GetName().Cmp(TAG_BUDDYHASH) ||
					   !tag->GetName().Cmp(TAG_IPV6) ||
					   !tag->GetName().Cmp(TAG_SERVINGBUDDYIPV6)) {
					if (tag->IsStr() &&
						tag->GetStr().length() <= KADEMLIAMAXSOURCESTRLEN &&
						keptNames.insert(tag->GetName()).second) {
						entry->AddTag(tag, ip);
					} else {
						delete tag;
					}
				} else if (!tag->GetName().Cmp(TAG_BUDDYPOINTER)) {
					// Outside the extra-tag budget, so one integer is kept, as for the
					// names above. The flag is set either way, so an unkeyed record
					// is dropped.
					if (tag->IsInt() && keptNames.insert(tag->GetName()).second) {
						entry->AddTag(tag, ip);
					} else {
						delete tag;
					}
					carriesPointerTag = true;
				} else if (!extraFull &&
					   extraBytes + tagBytes <= KADEMLIAMAXSOURCEEXTRABYTES &&
					   indexed->HasRoomForExtraTags(extraBytes + tagBytes)) {
					extraBytes += tagBytes;
					entry->AddTag(tag, ip);
				} else {
					// Once one does not fit, none after it is kept: related tags (like
					// emule-qt's per-chunk HTTP cache tags) stay whole up to that point.
					extraFull = true;
					delete tag;
				}
			}
			tags--;
		}
		if (addUDPPortTag) {
			entry->AddTag(new CTagVarInt(TAG_SOURCEUPORT, entry->m_uUDPport), 0);
		}
		entry->m_extraTagBytes = extraBytes;
#ifdef __DEBUG__
		if (!strInfo.IsEmpty()) {
			AddDebugLogLineN(logClientKadUDP, strInfo);
		}
#endif
	} catch (...) {
		delete entry;
		throw;
	}

	if (DropsUnkeyedSourcePublish(sourceType, carriesPointerTag, isPointerRecord, validReceiverKey)) {
		AddDebugLogLineN(logClientKadUDP,
			CFormat("Dropped Kad2 source publish of type %u%s%s from %s: the receiver key did "
				"not prove the sender") %
				sourceType % (carriesPointerTag ? " with a pointer tag" : "") %
				(isPointerRecord ? " at a pointer key" : "") % KadIPPortToString(ip, port));
		delete entry;
		return;
	}

	if (entry->m_bSource == true) {
		if (indexed->AddSources(file, target, entry, load)) {
			flag = true;
		} else {
			delete entry;
			entry = NULL;
		}
	} else {
		delete entry;
		entry = NULL;
	}
	if (flag) {
		CMemFile packetdata(17);
		packetdata.WriteUInt128(file);
		packetdata.WriteUInt8(load);
		DebugSend(Kad2PublishRes, ip, port);
		SendPacket(packetdata, KADEMLIA2_PUBLISH_RES, ip, port, senderKey, NULL);
	}
}

// KADEMLIA_PUBLISH_RES
// Used only by Kad1.0
void CKademliaUDPListener::ProcessPublishResponse(
	const uint8_t *packetData, uint32_t lenPacket, uint32_t ip, uint16_t port)
{
	CHECK_PACKET_MIN_SIZE(16);
	CHECK_TRACKED_PACKET(KADEMLIA_PUBLISH_REQ);

	CMemFile bio(packetData, lenPacket);
	CUInt128 file = bio.ReadUInt128();

	bool loadResponse = false;
	uint8_t load = 0;
	if (bio.GetLength() > bio.GetPosition()) {
		loadResponse = true;
		load = bio.ReadUInt8();
	}

	CSearchManager::ProcessPublishResult(file, load, loadResponse, ip, port);
}

// KADEMLIA2_PUBLISH_RES
// Used only by Kad2.0
void CKademliaUDPListener::Process2PublishResponse(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	if (!IsOnOutTrackList(ip, KADEMLIA2_PUBLISH_KEY_REQ) &&
		!IsOnOutTrackList(ip, KADEMLIA2_PUBLISH_SOURCE_REQ) &&
		!IsOnOutTrackList(ip, KADEMLIA2_PUBLISH_NOTES_REQ)) {
		throw wxString(CFormat("***NOTE: Received unrequested response packet, size (%u) in %s") %
			       lenPacket % wxString::FromAscii(__FUNCTION__));
	}
	CMemFile bio(packetData, lenPacket);
	CUInt128 file = bio.ReadUInt128();
	uint8_t load = bio.ReadUInt8();
	CSearchManager::ProcessPublishResult(file, load, true, ip, port);
	if (bio.GetLength() > bio.GetPosition()) {
		// for future use
		uint8_t options = bio.ReadUInt8();
		bool requestACK = (options & 0x01) > 0;
		if (requestACK && !senderKey.IsEmpty()) {
			DebugSend(Kad2PublishResAck, ip, port);
			SendNullPacket(KADEMLIA2_PUBLISH_RES_ACK, ip, port, senderKey, NULL);
		}
	}
}

// KADEMLIA2_SEARCH_NOTES_REQ
// Used only by Kad2.0
void CKademliaUDPListener::Process2SearchNotesRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	CMemFile bio(packetData, lenPacket);
	CUInt128 target = bio.ReadUInt128();
	uint64_t fileSize = bio.ReadUInt64();
	CKademlia::GetIndexed()->SendValidNoteResult(target, ip, port, fileSize, senderKey);
}

// KADEMLIA_SEARCH_NOTES_RES
// Used only by Kad1.0
void CKademliaUDPListener::ProcessSearchNotesResponse(
	const uint8_t *packetData, uint32_t lenPacket, uint32_t ip, uint16_t port)
{
	CHECK_PACKET_MIN_SIZE(37);
	CHECK_TRACKED_PACKET(KADEMLIA_SEARCH_NOTES_REQ);

	CMemFile bio(packetData, lenPacket);
	ProcessSearchResponse(bio, ip, port);
}

// KADEMLIA2_PUBLISH_NOTES_REQ
// Used only by Kad2.0
void CKademliaUDPListener::Process2PublishNotesRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::NotesPublish, validReceiverKey);
	if (!CKademlia::GetIndexed()->IsReady()) {
		return;
	}
	// check if we are UDP firewalled
	if (CUDPFirewallTester::IsFirewalledUDP(true)) {
		// We are firewalled. We should not index this entry and give publisher a false report.
		return;
	}

	CMemFile bio(packetData, lenPacket);
	CUInt128 target = bio.ReadUInt128();

	CUInt128 distance(CKademlia::GetPrefs()->GetKadID());
	distance ^= target;

	if (distance.Get32BitChunk(0) > SEARCHTOLERANCE && !::IsLanIP(wxUINT32_SWAP_ALWAYS(ip))) {
		return;
	}

	CUInt128 source = bio.ReadUInt128();

	bool valid = true;
	Kademlia::CEntry *entry = new Kademlia::CEntry();
	try {
		entry->m_uIP = ip;
		entry->m_uUDPport = port;
		entry->m_uKeyID = target;
		entry->m_uSourceID = source;
		entry->m_bSource = false;
		entry->m_tLifeTime = (uint32_t)time(nullptr) + KADEMLIAREPUBLISHTIMEN;
		uint32_t tags = bio.ReadUInt8();
		while (tags > 0) {
			CTag *tag = bio.ReadTag(true);
			if (tag) {
				if (!tag->GetName().Cmp(TAG_FILENAME)) {
					if (tag->GetStr().length() > KADEMLIAMAXNOTENAMELEN) {
						valid = false;
					} else if (entry->GetCommonFileName().IsEmpty()) {
						entry->SetFileName(tag->GetStr());
					}
					delete tag;
				} else if (!tag->GetName().Cmp(TAG_FILESIZE)) {
					if (entry->m_uSize == 0) {
						entry->m_uSize = tag->GetInt();
					}
					delete tag;
				} else if (!tag->GetName().Cmp(TAG_DESCRIPTION)) {
					if (tag->GetStr().length() > KADEMLIAMAXNOTECOMMENTLEN) {
						valid = false;
						delete tag;
					} else {
						entry->AddTag(tag, ip);
					}
				} else if (!tag->GetName().Cmp(TAG_FILERATING) && tag->IsInt()) {
					entry->AddTag(tag, ip);
				} else {
					// A notes search reads only the name, comment and rating.
					delete tag;
				}
			}
			tags--;
		}
	} catch (...) {
		delete entry;
		entry = NULL;
		throw;
	}

	uint8_t load = 0;
	if (valid && CKademlia::GetIndexed()->AddNotes(target, source, entry, load)) {
		CMemFile packetdata(17);
		packetdata.WriteUInt128(target);
		packetdata.WriteUInt8(load);
		DebugSend(Kad2PublishRes, ip, port);
		SendPacket(packetdata, KADEMLIA2_PUBLISH_RES, ip, port, senderKey, NULL);
	} else {
		delete entry;
	}
}

// KADEMLIA_FIREWALLED_REQ
// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::ProcessFirewalledRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::FirewallCheck, validReceiverKey);
	CHECK_PACKET_EXACT_SIZE(2);

	CMemFile bio(packetData, lenPacket);
	uint16_t tcpport = bio.ReadUInt16();

	CUInt128 zero;
	CContact contact(zero, ip, port, tcpport, 0, 0, false, zero);
	if (!theApp->clientlist->RequestTCP(&contact, 0)) {
		return; // cancelled for some reason, don't send a response
	}

	CMemFile packetdata(4);
	packetdata.WriteUInt32(ip);
	DebugSend(KadFirewalledRes, ip, port);
	SendPacket(packetdata, KADEMLIA_FIREWALLED_RES, ip, port, senderKey, NULL);
}

// KADEMLIA_FIREWALLED2_REQ
// Used by Kad2.0 Prot.Version 7+
void CKademliaUDPListener::ProcessFirewalled2Request(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::Firewall2Check, validReceiverKey);
	if (DropsWithoutReceiverKey(EKadReceiverKeyHandler::Firewall2Check, validReceiverKey)) {
		AddDebugLogLineN(logClientKadUDP,
			"Dropped Kad firewall2 check from " + KadIPPortToString(ip, port) +
				": the receiver key did not prove the sender");
		return;
	}
	CHECK_PACKET_MIN_SIZE(19);

	CMemFile bio(packetData, lenPacket);
	uint16_t tcpPort = bio.ReadUInt16();
	CUInt128 userID = bio.ReadUInt128();
	uint8_t connectOptions = bio.ReadUInt8();

	CUInt128 zero;
	CContact contact(userID, ip, port, tcpPort, 0, 0, false, zero);
	if (!theApp->clientlist->RequestTCP(&contact, connectOptions)) {
		return; // cancelled for some reason, don't send a response
	}

	CMemFile packetdata(4);
	packetdata.WriteUInt32(ip);
	DebugSend(KadFirewalledRes, ip, port);
	SendPacket(packetdata, KADEMLIA_FIREWALLED_RES, ip, port, senderKey, NULL);
}

// KADEMLIA_FIREWALLED_RES
// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::ProcessFirewalledResponse(
	const uint8_t *packetData, uint32_t lenPacket, uint32_t ip, const CKadUDPKey &WXUNUSED(senderKey))
{
	// Verify packet is expected size
	CHECK_PACKET_EXACT_SIZE(4);

	// The recheck has its answers: a late one would only let its sender have the last word.
	if (!CKademlia::GetPrefs()->GetRecheckIP()) {
		return;
	}
	if (!theApp->clientlist->TakeKadFirewallReply(wxUINT32_SWAP_ALWAYS(ip),
		    CFirewallCheckRequests::Reply::PublicIP)) { /* KADEMLIA_FIREWALLED(2)_REQ */
		throw wxString("Received unrequested firewall response packet in ") +
			wxString::FromAscii(__FUNCTION__);
	}

	CMemFile bio(packetData, lenPacket);
	uint32_t firewalledIP = bio.ReadUInt32();

	// Update con state only if something changes.
	if (CKademlia::GetPrefs()->GetIPAddress() != firewalledIP) {
		CKademlia::GetPrefs()->SetIPAddress(firewalledIP, ip);
		theApp->ShowConnectionState();
	}
	CKademlia::GetPrefs()->IncRecheckIP();
}

// KADEMLIA_FIREWALLED_ACK_RES
// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::ProcessFirewalledAckResponse(uint32_t lenPacket, uint32_t ip)
{
	// Deprecated since KadVersion 7+: the result is now sent over TCP instead of UDP, because
	// UDP fails if our internal UDP port is unreachable. We want the TCP test result regardless
	// of UDP being firewalled; the new UDP state and test take care of the rest.

	// Verify packet is expected size
	CHECK_PACKET_EXACT_SIZE(0);

	if (!theApp->clientlist->TakeKadFirewallReply(
		    wxUINT32_SWAP_ALWAYS(ip), CFirewallCheckRequests::Reply::Reachable)) {
		throw wxString("Received unrequested firewall ack packet in ") +
			wxString::FromAscii(__FUNCTION__);
	}
	CKademlia::GetPrefs()->IncFirewalled();
}

// KADEMLIA_FINDBUDDY_REQ
// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::ProcessFindBuddyRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey,
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::FindBuddy, validReceiverKey);
	// Verify packet is expected size
	CHECK_PACKET_MIN_SIZE(34);

	CMemFile bio(packetData, lenPacket);
	CUInt128 BuddyID = bio.ReadUInt128();
	CUInt128 userID = bio.ReadUInt128();
	uint16_t tcpport = bio.ReadUInt16();
	// eMuleAI and eMuleQt append their connect options; stock clients send 34 bytes.
	const uint8_t connectOptions = lenPacket > 34 ? bio.ReadUInt8() : 0;
	const uint32_t blockAt = std::min<uint32_t>(lenPacket, 35);

	// A node we serve repeats its request as a refresh, keyed so the IP is proven. No slot or
	// firewall rule applies, and it gets no answer (ModderMule/emule-qt#281).
	if (validReceiverKey && theApp->clientlist->RefreshServedBuddy(
					userID, ip, port, packetData + blockAt, lenPacket - blockAt)) {
		return;
	}

	Kademlia::CBuddyStats::Serving &stats = theApp->clientlist->GetBuddyStats().serving;
	++stats.requestsReceived;
	if (CKademlia::GetPrefs()->GetFirewalled() || CUDPFirewallTester::IsFirewalledUDP(true) ||
		!CUDPFirewallTester::IsVerified()) {
		// We are firewalled but somehow we still got this packet.. Don't send a response..
		++stats.requestsRefusedFirewalled;
		AddDebugLogLineN(logKadBuddy,
			"Buddy request from " + KadIPPortToString(ip, port) + " refused: we are firewalled");
		return;
	}
	if (Kademlia::IsNatTCapableRequest(connectOptions)) {
		++stats.requestsNatT;
	}

	CUInt128 zero;
	CContact contact(userID, ip, port, tcpport, 0, 0, false, zero);
	const char *refusal = nullptr;
	switch (theApp->clientlist->IncomingBuddy(&contact, &BuddyID, connectOptions)) {
	case CClientList::EIncomingBuddy::Offered:
		break;
	case CClientList::EIncomingBuddy::Full:
		++stats.requestsRefusedFull;
		refusal = "the slots it may take are in use";
		break;
	case CClientList::EIncomingBuddy::SameIP:
		++stats.requestsRefusedSameIP;
		refusal = "we already serve, or have offered to, that address";
		break;
	case CClientList::EIncomingBuddy::Conflict:
		++stats.requestsRefusedConflict;
		refusal = "we already know that client, or it is us";
		break;
	}
	if (refusal != nullptr) {
		AddDebugLogLineN(logKadBuddy,
			"Buddy request from " + KadIPPortToString(ip, port) + " refused: " + refusal);
		return;
	}

	CMemFile packetdata(34);
	packetdata.WriteUInt128(BuddyID);
	packetdata.WriteUInt128(CKademlia::GetPrefs()->GetClientHash());
	packetdata.WriteUInt16(thePrefs::GetPort());
	if (!senderKey.IsEmpty()) { // remove check for later versions
		packetdata.WriteUInt8(CPrefs::GetMyConnectOptions(
			true, false)); // new since 0.49a, old mules will ignore it  (hopefully ;) )
	}

	DebugSend(KadFindBuddyRes, ip, port);
	SendPacket(packetdata, KADEMLIA_FINDBUDDY_RES, ip, port, senderKey, NULL);
	++stats.requestsOffered;
	AddDebugLogLineN(logKadBuddy, "Buddy offer sent to " + KadIPPortToString(ip, port));
}

void CKademliaUDPListener::WriteFindBuddyRequest(CMemFile &packetdata)
{
	// Our BuddyID, not the lookup target: the offer must echo it, and sources publish it.
	packetdata.WriteUInt128(OwnBuddyID(CKademlia::GetPrefs()->GetKadID()));
	packetdata.WriteUInt128(CKademlia::GetPrefs()->GetClientHash());
	packetdata.WriteUInt16(thePrefs::GetPort());
	// The 35th byte: the buddy forwards a rendezvous only between peers that share a transport,
	// and we declare only what our handler for a forwarded one arms.
	packetdata.WriteUInt8(CPrefs::GetMyConnectOptions(true, false) |
			      (theApp->clientudp ? theApp->clientudp->ServedNatTTransports() : 0));
}

void CKademliaUDPListener::SendBuddyRefresh(uint32_t ip, uint16_t port, const CKadUDPKey &key)
{
	CMemFile packetdata;
	WriteFindBuddyRequest(packetdata);
	// Only our own buddy gets this block, for the requesters it hints to; the nodes a search asks
	// get none.
	if (theApp->clientudp) {
		const std::vector<uint8_t> block = theApp->clientudp->OwnServedBlock();
		if (!block.empty()) {
			packetdata.Write(block.data(), block.size());
		}
	}
	DebugSend(KadFindBuddyReq, ip, port);
	SendPacket(packetdata, KADEMLIA_FINDBUDDY_REQ, ip, port, key, nullptr);
	AddDebugLogLineN(logKadBuddy, "Buddy refresh sent to " + KadIPPortToString(ip, port));
}

// KADEMLIA_FINDBUDDY_RES
// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::ProcessFindBuddyResponse(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &senderKey)
{
	// Verify packet is expected size
	CHECK_PACKET_MIN_SIZE(34);
	CHECK_TRACKED_PACKET(KADEMLIA_FINDBUDDY_REQ);

	CMemFile bio(packetData, lenPacket);
	if (bio.ReadUInt128() == OwnBuddyID(CKademlia::GetPrefs()->GetKadID())) {
		CUInt128 userID = bio.ReadUInt128();
		uint16_t tcpport = bio.ReadUInt16();
		uint8_t connectOptions = 0;
		if (lenPacket > 34) {
			// 0.49+ (kad version 7) sends additionally its connect options so we know whether to
			// use an obfuscated connection
			connectOptions = bio.ReadUInt8();
		}

		++theApp->clientlist->GetBuddyStats().own.offersReceived;
		AddDebugLogLineN(logKadBuddy, "Buddy offer from " + KadIPPortToString(ip, port));
		CUInt128 zero;
		CContact contact(userID, ip, port, tcpport, 0, 0, false, zero);
		theApp->clientlist->RequestBuddy(&contact, connectOptions, senderKey);
	}
}

// KADEMLIA_CALLBACK_REQ
// Used by Kad1.0 and Kad2.0
void CKademliaUDPListener::ProcessCallbackRequest(const uint8_t *packetData,
	uint32_t lenPacket,
	uint32_t ip,
	uint16_t port,
	const CKadUDPKey &WXUNUSED(senderKey),
	bool validReceiverKey)
{
	theStats::AddKadReceiverKeyObservation(EKadReceiverKeyHandler::Callback, validReceiverKey);
	// Verify packet is expected size
	CHECK_PACKET_MIN_SIZE(34);

	uint8_t destination[16];
	{
		CMemFile peek(packetData, sizeof(destination));
		peek.ReadUInt128().ToByteArray(destination);
	}
	CUpDownClient *buddy = theApp->clientlist->FindServedBuddy(destination);
	if (buddy == nullptr) {
		theApp->clientlist->RecordBuddyRelayDrop(true, destination);
	} else {
		CMemFile bio(packetData, lenPacket);
		CMemFile packetdata(lenPacket + 6);
		if (!BuildBuddyCallback(bio, CUInt128(buddy->GetBuddyID()), ip, packetdata)) {
			theApp->clientlist->RecordBuddyRelayDrop(true, destination);
			return;
		}

		Kademlia::CBuddyRelayCounts &relays = theApp->clientlist->GetBuddyStats().serving.relays;
		// One a minute from each sender for each buddy: a caller that downloads from two of our
		// buddies reaches both, while one repeating itself is limited as stock eMule limits it.
		if (!theApp->clientlist->AllowBuddyCallback(buddy, ip)) {
			++relays.callbacksRateLimited;
			theApp->clientlist->LogBuddyCallbackLimited(KadIPPortToString(ip, port), destination);
			return;
		}
		if (buddy->GetSocket()) {
			CPacket *packet = new CPacket(packetdata, OP_EMULEPROT, OP_CALLBACK);
			const uint32 packetSize = packet->GetPacketSize();
			if (!theApp->clientlist->HasBuddyRelayBudget(buddy, packetSize)) {
				delete packet;
				++relays.callbacksOverBudget;
				return;
			}
			AddDebugLogLineN(logLocalClient, "Local Client: OP_CALLBACK to " + KadIPToString(ip));
			buddy->GetSocket()->SendPacket(packet);
			theStats::AddUpOverheadFileRequest(packetSize);
			theApp->clientlist->RecordBuddyRelay(buddy, true, packetSize);
		} else {
			throw wxString::FromAscii(__FUNCTION__) + ": Buddy has no valid socket";
		}
	}
}

// KADEMLIA2_PING
void CKademliaUDPListener::Process2Ping(uint32_t ip, uint16_t port, const CKadUDPKey &senderKey)
{
	// can be used just as PING, currently it is however only used to determine one's external port
	CMemFile packetdata(2);
	packetdata.WriteUInt16(port);
	DebugSend(Kad2Pong, ip, port);
	SendPacket(packetdata, KADEMLIA2_PONG, ip, port, senderKey, NULL);
}

// KADEMLIA2_PONG
void CKademliaUDPListener::Process2Pong(const uint8_t *packetData, uint32_t lenPacket, uint32_t ip)
{
	CHECK_PACKET_MIN_SIZE(2);
	CHECK_TRACKED_PACKET(KADEMLIA2_PING);

	// Is this one of our legacy challenge packets?
	CUInt128 contactID;
	if (IsLegacyChallenge(CUInt128((uint32_t)0), ip, KADEMLIA2_PING, contactID)) {
		// yup it is, set the contact as verified
		// cppcheck-suppress duplicateBranch
		if (!CKademlia::GetRoutingZone()->VerifyContact(contactID, ip)) {
			AddDebugLogLineN(logKadRouting,
				"Unable to find valid sender in routing table (sender: " + KadIPToString(ip) +
					")");
		} else {
			AddDebugLogLineN(logKadRouting,
				"Verified contact with legacy challenge (Kad2Ping) - " + KadIPToString(ip));
		}
		return; // we do not actually care for its other content
	}

	const bool measuring = CKademlia::GetPrefs()->FindExternKadPort(false);
	// A contact can see another port than the others: some routers keep the internal port
	// for a destination they saw recently. Outside a measurement, that answer starts a new
	// one, and the port changes only when two answers agree.
	CKademlia::GetPrefs()->SetExternKadPort(PeekUInt16(packetData), ip);
	if (measuring && CUDPFirewallTester::IsFWCheckUDPRunning()) {
		CUDPFirewallTester::QueryNextClient();
	}
	theApp->ShowConnectionState();
}

// KADEMLIA2_FIREWALLUDP
void CKademliaUDPListener::Process2FirewallUDP(const uint8_t *packetData, uint32_t lenPacket, uint32_t ip)
{
	// Verify packet is expected size
	CHECK_PACKET_MIN_SIZE(3);

	uint8_t errorCode = PeekUInt8(packetData);
	uint16_t incomingPort = PeekUInt16(packetData + 1);
	if ((incomingPort != CKademlia::GetPrefs()->GetExternalKadPort() &&
		    incomingPort != CKademlia::GetPrefs()->GetInternKadPort()) ||
		incomingPort == 0) {
		AddDebugLogLineN(logClientKadUDP,
			CFormat("Received UDP FirewallCheck on unexpected incoming port %u from %s") %
				incomingPort % KadIPToString(ip));
		CUDPFirewallTester::SetUDPFWCheckResult(false, true, ip, 0);
	} else if (errorCode == 0) {
		AddDebugLogLineN(logClientKadUDP,
			CFormat("Received UDP FirewallCheck packet from %s with incoming port %u") %
				KadIPToString(ip) % incomingPort);
		CUDPFirewallTester::SetUDPFWCheckResult(true, false, ip, incomingPort);
	} else {
		AddDebugLogLineN(logClientKadUDP,
			CFormat("Received UDP FirewallCheck packet from %s with incoming port %u with remote "
				"errorcode %u - ignoring result") %
				KadIPToString(ip) % incomingPort % errorCode);
		CUDPFirewallTester::SetUDPFWCheckResult(false, true, ip, 0);
	}
}

bool CKademliaUDPListener::SendPacket(const CMemFile &data,
	uint8_t opcode,
	uint32_t destinationHost,
	uint16_t destinationPort,
	const CKadUDPKey &targetKey,
	const CUInt128 *cryptTargetID)
{
	AddTrackedOutPacket(destinationHost, opcode);
	CPacket *packet = new CPacket(data, OP_KADEMLIAHEADER, opcode);
	if (packet->GetPacketSize() > 200) {
		packet->PackPacket();
	}
	uint8_t cryptData[16];
	uint8_t *cryptKey;
	if (cryptTargetID != NULL) {
		cryptKey = (uint8_t *)&cryptData;
		cryptTargetID->StoreCryptValue(cryptKey);
	} else {
		cryptKey = NULL;
	}
	theStats::AddUpOverheadKad(packet->GetPacketSize());
	const bool queued = theApp->clientudp->TrySendPacket(packet,
		wxUINT32_SWAP_ALWAYS(destinationHost),
		destinationPort,
		true,
		cryptKey,
		true,
		targetKey.GetKeyValue(theApp->GetPublicIP(false)));
	if (queued) {
		const uint64_t now = ::GetTickCount64();
		CKadSendBudgets &budgets = CKadSendBudgets::Instance();
		switch (opcode) {
		case KADEMLIA2_REQ:
			budgets.lookups.Sent(destinationHost, now);
			if (theLogger.IsEnabled(logKadPublish)) {
				CPublishMetrics::Instance().LookupQueued(destinationHost, now);
			}
			break;
		case KADEMLIA2_PUBLISH_KEY_REQ:
			budgets.keywordStores.Sent(destinationHost, now);
			break;
		case KADEMLIA2_PUBLISH_SOURCE_REQ:
			budgets.sourceStores.Sent(destinationHost, now);
			break;
		default:
			break;
		}
	}
	return queued;
}

CKadSendBudgets &CKadSendBudgets::Instance()
{
	// eMule 0.70b looks up the wrong per-opcode entry (== for !=), so all our request kinds can
	// share one 60 s bucket, often a HELLO_REQ's. After a HELLO_REQ it drops the 7th in a burst.
	static CKadSendBudgets budgets{ CPerIPBudget(7),
		CPerIPBudget(CPacketTracking::InTrackListAllowedPerMinute(KADEMLIA2_PUBLISH_KEY_REQ)),
		CPerIPBudget(CPacketTracking::InTrackListAllowedPerMinute(KADEMLIA2_PUBLISH_SOURCE_REQ)) };
	return budgets;
}

#if 0
// This function is called only from CKademlia::FindNodeIDByIP (currently unused)
// TODO if ever enabled: the contact version in SendMyDetails *must* be > 1
bool CKademliaUDPListener::FindNodeIDByIP(CKadClientSearcher* requester, uint32_t ip, uint16_t tcpPort, uint16_t udpPort)
{
	// send a hello packet to the given IP in order to get a HELLO_RES with the NodeID
	AddDebugLogLineN(logClientKadUDP, "FindNodeIDByIP: Requesting NodeID from " + KadIPToString(ip) + " by sending Kad2HelloReq");
	DebugSend(Kad2HelloReq, ip, udpPort);
	SendMyDetails(KADEMLIA2_HELLO_REQ, ip, udpPort, 1, 0, NULL, false); // todo: we send this unobfuscated, which is not perfect, see this can be avoided in the future
	FetchNodeID_Struct sRequest = { ip, tcpPort, ::GetTickCount64() + SEC2MS(60), requester };
	m_fetchNodeIDRequests.push_back(sRequest);
	return true;
}
#endif

void CKademliaUDPListener::ExpireClientSearch(CKadClientSearcher *expireImmediately)
{
	uint64_t now = ::GetTickCount64();
	for (FetchNodeIDList::iterator it = m_fetchNodeIDRequests.begin();
		it != m_fetchNodeIDRequests.end();) {
		FetchNodeIDList::iterator it2 = it++;
		if (it2->requester == expireImmediately) {
			m_fetchNodeIDRequests.erase(it2);
		} else if (it2->expire < now) {
			it2->requester->KadSearchNodeIDByIPResult(KCSR_TIMEOUT, NULL);
			m_fetchNodeIDRequests.erase(it2);
		}
	}
}

void CKademliaUDPListener::SendLegacyChallenge(uint32_t ip, uint16_t port, const CUInt128 &contactID)
{
	// We want to verify that a pre-0.49a contact is valid and not sent from a spoofed IP. Those
	// versions support no direct validation, so we send a KAD_REQ with a random ID as our
	// challenge; an answer packet for that request proves the contact is not spoofed.
#ifdef __DEBUG__
	CContact *contact = CKademlia::GetRoutingZone()->GetContact(contactID);
	if (contact != NULL) {
		if (contact->GetType() < 2) {
			AddDebugLogLineN(logKadRouting,
				"Sending challenge to a long known contact (should be verified already) - " +
					KadIPToString(ip));
		}
	} else {
		wxFAIL;
	}
#endif

	if (HasActiveLegacyChallenge(ip)) {
		// don't send more than one challenge at a time
		return;
	}
	CMemFile packetdata(33);
	packetdata.WriteUInt8(KADEMLIA_FIND_VALUE);
	CUInt128 challenge(GetRandomUint128());
	if (challenge == 0) {
		// hey there is a 2^128 chance that this happens ;)
		challenge = 1;
	}
	// Put the target we want into the packet. This is our challenge
	packetdata.WriteUInt128(challenge);
	// Add the ID of the contact we are contacting for sanity checks on the other end.
	packetdata.WriteUInt128(contactID);
	DebugSendF("Kad2Req(SendLegacyChallenge)", ip, port);
	// those versions we send those requests to don't support encryption / obfuscation
	SendPacket(packetdata, KADEMLIA2_REQ, ip, port, 0, NULL);
	AddLegacyChallenge(contactID, challenge, ip, KADEMLIA2_REQ);
}

#if 0
void CKademliaUDPListener::DebugClientOutput(const wxString& place, uint32 kad_ip, uint32 port, const uint8_t* data, int len)
{
	uint32 ip = wxUINT32_SWAP_ALWAYS(kad_ip);
	printf("Error on %s received from: %s\n",(const char*)unicode2char(place),(const char*)unicode2char(Uint32_16toStringIP_Port(ip,port)));
	if (data) {
		printf("Packet dump:\n");
		DumpMem(data, len);
	}
	CClientList::SourceList clientslist = theApp->clientlist->GetClientsByIP(ip);
	if (!clientslist.empty()) {
		for (CClientList::SourceList::iterator it = clientslist.begin(); it != clientslist.end(); ++it) {
			printf("Ip Matches: %s\n",(const char*)unicode2char((*it)->GetClientFullInfo()));
		}
	} else {
		printf("No ip match, trying to create a client connection:\n");
		printf("Trying port %d\n", port - 10);
		CUpDownClient* client = new CUpDownClient(port-10,kad_ip,0,0,NULL,false,false);
		client->SetConnectionReason("Error on " + place);
		client->TryToConnect(true);
	}
}
#endif
// File_checked_for_headers
