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

#include "KadCallbackPolicy.h"
#include "UploadCallbackPolicy.h"
#include "RequestPacing.h" // Needed for LastAskedTimeToAskAt
#include <wx/wx.h>
#include <wx/mstream.h>
#include <wx/tokenzr.h>

#include <algorithm>
#include <array>
#include <utility> // Needed for std::exchange

#include "updownclient.h"   // Needed for CUpDownClient
#include "SharedFileList.h" // Needed for CSharedFileList

#include <protocol/Protocols.h>
#include <protocol/ed2k/Client2Client/TCP.h>
#include <protocol/ed2k/ClientSoftware.h>
#include <protocol/kad/Client2Client/UDP.h>
#include <protocol/kad2/Constants.h>
#include <protocol/kad2/Client2Client/TCP.h>
#include <protocol/kad2/Client2Client/UDP.h>

#include <common/ClientVersion.h>

#include <tags/ClientTags.h>

#include <zlib.h> // Needed for inflateEnd

#include <common/Format.h> // Needed for CFormat

#include "SearchList.h"        // Needed for CSearchList
#include "DownloadQueue.h"     // Needed for CDownloadQueue
#include "UploadQueue.h"       // Needed for CUploadQueue
#include "IPFilter.h"          // Needed for CIPFilter
#include "NetworkAddress.h"    // Needed for the IPv6 tag-edge rule
#include "PeerAddressing.h"    // Needed for IsUsableTagIdentity
#include "SecIdentPolicy.h"    // Needed for SecIdent version negotiation
#include "ServerConnect.h"     // Needed for CServerConnect
#include "ClientCredits.h"     // Needed for CClientCredits
#include "ClientCreditsList.h" // Needed for CClientCreditsList
#include "Server.h"            // Needed for CServer
#include "Preferences.h"       // Needed for CPreferences
#include "MemFile.h"           // Needed for CMemFile
#include "Packet.h"            // Needed for CPacket
#include "Friend.h"            // Needed for CFriend
#include "PublicIPAnswerPolicy.h"
#include "PublicIPv6Corroboration.h"
#include "ClientSoftwareIdentity.h"
#include "ClientList.h"       // Needed for CClientList
#include "ChatSessionStore.h" // Needed for CChatSessionStore
#include "ChatCaptcha.h"
#include "CaptchaGenerator.h"
#ifndef AMULE_DAEMON
#include "amuleDlg.h"      // Needed for CamuleDlg
#include "CaptchaDialog.h" // Needed for CCaptchaDialog
#include "ChatWnd.h"       // Needed for CChatWnd
#endif
#include "BrowseManager.h"
#include "amule.h"           // Needed for theApp
#include "PartFile.h"        // Needed for CPartFile
#include "ClientTCPSocket.h" // Needed for CClientTCPSocket
#include "ListenSocket.h"    // Needed for CListenSocket
#include "FriendList.h"      // Needed for CFriendList
#include "Statistics.h"      // Needed for theStats
#include "ClientUDPSocket.h"
#include "LibSocket.h"           // Needed for GetSocketAdvertisedIPv6
#include "DirectNatTPolicy.h"    // Needed for SharedDirectTransports
#include "NatTTransportPolicy.h" // Needed for NatTTransport::NextTransport
#include "AddressFamilyPolicy.h" // Needed for AddressFamilyPolicy::Permits
#ifdef ENABLE_IPV6
#include "ServerIPv6Callback.h"     // Needed for ShouldRequestIPv6Callback
#include "AdvertisedIPv6.h"         // Needed for AdvertisedIPv6ForPeers
#include "IPv6ReachabilityProof.h"  // Needed for inbound IPv6 hello proof
#include "IPv6ChangeNotification.h" // Needed for OP_CHANGE_CLIENT_IP policy
#include "ServerSocket.h"           // Needed for HasIPv6CallbackDeclined
#endif
#include "ChatState.h"             // Needed for ChatStateAfterFailedConnect
#include "ContactDialPolicy.h"     // Needed for DecideContactRoute
#include "EncryptionRequirement.h" // Needed for CryptSettingsForbidDial
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
#include "UtpDialPolicy.h" // Needed for file-request recovery after a stream swap
#endif
#include "Logger.h"
#include "GuiEvents.h"       // Needed for Notify_
#include "ServerList.h"      // For CServerList
#include "RandomFunctions.h" // Needed for GetRandomUint32

#include "kademlia/kademlia/Kademlia.h"
#include "kademlia/kademlia/Prefs.h"
#include "kademlia/kademlia/Search.h"
#include "kademlia/kademlia/UDPFirewallTester.h"
#include "kademlia/routing/RoutingZone.h"
#include "KadBuddyIdLayout.h"    // Needed for ConvertBuddyIdLayout (#1835)
#include "KadPointerLookup.h"    // Needed for KadPointerLookup::Cache
#include "KadBuddyMergePolicy.h" // Needed for DecideKadBuddyMerge
#include "SourceRetryPolicy.h"   // Needed for KeepOnDisconnect
#include "SourceRoutePolicy.h"   // Needed for NextSourceRoute
#include "ExtSourceExchange.h"   // Needed for ExtSX::SRecord
#ifdef ENABLE_NAT_TRAVERSAL
#include "GlobalSourceQueue.h"  // Needed for AwaitsFirstServerStatus
#include "NatCallback.h"        // Needed for ShouldRequestNatCallback
#include "NatServerHolePunch.h" // Needed for ShouldRequestLowIdHolePunch
#endif

// #define __PACKET_DEBUG__

// some client testing variables
static wxString crash_name = "[Invalid User Name]";
static wxString empty_name = "[Empty User Name]";

//	members of CUpDownClient
//	which are used by down and uploading functions

CProtocolPeerIdentity CUpDownClient::GetProtocolPeerIdentity() const
{
	return CProtocolPeerIdentity::FromClientState(
		m_nUserIDHybrid, HasLowID(), m_userAddress, m_dwServerIP, m_nServerPort);
}

CUpDownClient::CUpDownClient(CClientTCPSocket *sender)
{
#ifdef __DEBUG__
	m_socket = NULL;
	SetSocket(sender);
#else
	m_socket = sender;
#endif
	Init();
}

CUpDownClient::CUpDownClient(uint16 in_port,
	uint32 in_userid,
	uint32 in_serverip,
	uint16 in_serverport,
	CPartFile *in_reqfile,
	bool ed2kID,
	bool checkfriend)
{
	m_socket = NULL;
	Init();
	const SStoredSourceRoute route =
		NewSourceRoute(in_port, in_userid, in_serverip, in_serverport, ed2kID);
	m_nUserPort = route.tcpPort;
	SetUserIDHybrid(route.id);
	if (route.address.IsPresent()) {
		m_connectAddress = route.address;
		m_FullUserIP = m_connectAddress.ToIPv4NetworkOrderOrZero();
	}
	m_dwServerIP = route.serverIP;
	m_nServerPort = route.serverPort;
	SetRequestFile(in_reqfile);
	ReGetClientSoft();

	if (checkfriend) {
		if ((m_Friend = theApp->friendlist->FindFriend(CMD4Hash(), GetIP(), m_nUserPort)) !=
			nullptr) {
			m_Friend->LinkClient(
				CCLIENTREF(this, "CUpDownClient::CUpDownClient m_Friend->LinkClient"));
		} else {
			// avoid that an unwanted client instance keeps a friend slot
			m_bFriendSlot = false;
		}
	}
}

void CUpDownClient::Init()
{
	m_linked = 0;
#ifdef DEBUG_ZOMBIE_CLIENTS
	m_linkedDebug = false;
#endif
	m_bAddNextConnect = false;
	m_dialingIPv6 = false;
	m_preserveIdentityOnHello = false;
	m_preparedDialAddress = CNetworkAddress::Absent();
	m_dialledIPv6Address = CNetworkAddress::Absent();
	m_unansweredIPv6Address = CNetworkAddress::Absent();
	m_unansweredNativeIPv6 = CNetworkAddress::Absent();
	credits = NULL;
	m_byChatstate = MS_NONE;
	m_nKadState = KS_NONE;
	m_nChatCaptchaState = CA_NONE;
	m_reqfile = NULL; // No file required yet
	m_nTransferredUp = 0;
	m_lastUploadDisplayUpdate = 0;
	m_cAsked = 0;
	msReceivedPrev = 0;
	kBpsDown = 0.0;
	bytesReceivedCycle = 0;
	m_nServerPort = 0;
	m_browseSearchId = 0;
	m_browseEcInitiated = false;
	m_browsePinned = false;
	m_dwLastUpRequest = 0;
	m_uploadCallbackSentAt = 0;
	m_uploadCallbackSpent = false;
	m_uploadCallbackExpected = false;
	m_uploadTurnFailures = 0;
	m_bEmuleProtocol = false;
	m_bCompleteSource = false;
	m_bFriendSlot = false;
	m_bCommentDirty = false;
	m_bReaskPending = false;
	m_reask = PeerAddressing::PendingReask{};
	m_nUserPort = 0;
	m_nPartCount = 0;
	m_dwLastAskedTime = 0;
	m_lastPacedRequest = 0;
	m_requestScore = 0;
	m_nDownloadState = DS_NONE;
	m_dwUploadTime = 0;
	m_nTransferredDown = 0;
	m_nUploadState = US_NONE;
	m_dwLastBlockReceived = 0;
	m_bUnicodeSupport = false;

	m_fSentOutOfPartReqs = 0;
	m_nUpDatarate = 0;
	m_nSumForAvgUpDataRate = 0;

	m_nRemoteQueueRank = 0;
	m_nOldRemoteQueueRank = 0;
	m_dwLastSourceRequest = 0;
	m_dwLastAskedForSources = 0;

	m_SecureIdentState = IS_UNAVAILABLE;
	m_signatureGuard = SecIdent::SignatureAddressGuard();

	m_byInfopacketsReceived = IP_NONE;

	m_bIsHybrid = false;
	m_bIsML = false;
	m_Friend = NULL;
	m_iRating = 0;
	m_nCurSessionUp = 0;
	m_clientSoft = SO_UNKNOWN;

	m_bRemoteQueueFull = false;
	m_HasValidHash = false;
	SetWaitStartTime();

	m_fHashsetRequesting = 0;
	m_fSharedDirectories = 0;
	m_lastPartAsked = 0xffff;
	m_nUpCompleteSourcesCount = 0;
	m_waitingPosition = 0;
	m_score = 0;
	m_lastRefreshedDLDisplay = 0;
	m_bHelloAnswerPending = false;
	m_fSentCancelTransfer = 0;
	m_Aggressiveness = 0;
	m_LastFileRequest = 0;

	m_clientState = CS_NEW;

	ClearHelloProperties();

	m_pReqFileAICHHash = NULL;
	m_fSupportsAICH = 0;
	m_fAICHRequested = 0;
	m_fSupportsLargeFiles = 0;
	m_fExtMultiPacket = 0;
	m_fIsSpammer = 0;

	m_userAddress = CNetworkAddress::Absent();
	m_connectAddress = CNetworkAddress::Absent();
	m_dwServerIP = 0;

	m_fNeedOurPublicIP = false;
	m_bHashsetRequested = false;

	m_lastDownloadingPart = 0;

	m_uploadingfile = NULL;

	m_OSInfo_sent = false;

	/* Kad stuff */
	SetBuddyID(NULL);
	m_nBuddyIP = 0;
	m_nBuddyPort = 0;
	m_nUserIDHybrid = 0;

	m_nSourceFrom = SF_NONE;

	if (m_socket) {
		SetUserAddress(m_socket->GetPeerAddress());
	} else {
		SetIP(0);
	}

	/* Statistics */
	m_lastClientSoft = (uint32)(-1);
	m_lastClientVersion = 0;

	m_last_block_start = 0;
	m_lastaverage = 0;
	m_minRTT = 0;

	m_buddyLiveness.Reset(::GetTickCount64());
	m_fRequestsCryptLayer = 0;
	m_fSupportsCryptLayer = 0;
	m_fRequiresCryptLayer = 0;
	m_fSupportsSourceEx2 = 0;
	m_fSupportsCaptcha = 0;
	m_fDirectUDPCallback = 0;
	m_contact.directCallbackDeadline = 0;

	m_hasbeenobfuscatinglately = false;

	m_cCaptchasSent = 0;
}

CUpDownClient::~CUpDownClient()
{
#ifdef __DEBUG__
	if (!connection_reason.IsEmpty()) {
		AddDebugLogLineN(logClient,
			"Client to check for " + connection_reason + " was deleted without connection.");
	}
#endif

	if (m_lastClientSoft == SO_UNKNOWN) {
		theStats::RemoveUnknownClient();
	} else if (m_lastClientSoft != (uint32)(-1)) {
		theStats::RemoveKnownClient(m_lastClientSoft, m_lastClientVersion, m_lastOSInfo);
	}

	// Indicate that we are not anymore on stats
	m_lastClientSoft = (uint32)(-1);

	// The socket should have been removed in Safe_Delete, but it
	// doesn't hurt to have an extra check.
	if (m_socket) {
		m_socket->Safe_Delete();
		// Paranoia
		SetSocket(NULL);
	}

	ClearUploadBlockRequests();
	ClearDownloadBlockRequests();

	DeleteContents(m_WaitingPackets_list);

	// Allow detection of deleted clients that didn't go through Safe_Delete
	m_clientState = CS_DYING;
}

void CUpDownClient::ClearHelloProperties()
{
	m_nUDPPort = 0;
	m_byUDPVer = 0;
	m_byDataCompVer = 0;
	m_byEmuleVersion = 0;
	m_bySourceExchange1Ver = 0;
	m_byAcceptCommentVer = 0;
	m_byExtendedRequestsVer = 0;
	m_byCompatibleClient = 0;
	m_nKadPort = 0;
	m_bySupportSecIdent = 0;
	m_bSupportsPreview = 0;
	m_nClientVersion = 0;
	m_fSharedDirectories = 0;
	m_bMultiPacket = 0;
	m_fOsInfoSupport = 0;
	SecIdentSupRec = 0;
	m_byKadVersion = 0;
	m_modCapabilities.Reset();
	m_hasModIPv6 = false;
	m_hasServingBuddyIPv6 = false;
#ifdef ENABLE_IPV6
	m_pendingIPv6Change = false;
	m_ipv6ChangeHelloComplete = false;
#endif
	memset(m_modIPv6, 0, sizeof(m_modIPv6));
	memset(m_servingBuddyIPv6, 0, sizeof(m_servingBuddyIPv6));
	m_fRequestsCryptLayer = 0;
	m_fSupportsCryptLayer = 0;
	m_fRequiresCryptLayer = 0;
	m_fSupportsSourceEx2 = 0;
	m_fSupportsCaptcha = 0;
	m_fDirectUDPCallback = 0;
	m_bIsHybrid = false;
	m_bIsML = false;
	m_fNoViewSharedFiles = true; // that's a sensible default to assume until we get the real value
	m_bUnicodeSupport = false;
}

bool CUpDownClient::ProcessHelloPacket(const uint8_t *pachPacket, uint32 nSize)
{
	const CMemFile data(pachPacket, nSize);
	uint8 hashsize = data.ReadUInt8();
	if (16 != hashsize) {
		// Other sizes cannot be accepted here: the magic number is spread all over the source,
		// and the answer packet lacks the size field.
		throw wxString("Invalid Hello packet: Other userhash sizes than 16 are not implemented");
	}
	// eMule 0.42: reset all client properties; a client may not send a particular emule tag any longer
	ClearHelloProperties();

	const bool isMuleHello = ProcessHelloTypePacket(data, true);
#ifdef ENABLE_IPV6
	// Only an inbound OP_HELLO reaches this function: a HELLOANSWER from our own dial goes
	// straight to ProcessHelloTypePacket(), so our outgoing connections cannot prove us.
	const CNetworkAddress localIPv6 = SelectedLocalIPv6().value_or(CNetworkAddress::Absent());
	const CNetworkAddress peerAddress = m_socket->GetPeerAddress();
	if (localIPv6.IsIPv6() && peerAddress.IsIPv6() &&
		peerAddress.TruncatedToPrefix(48) != localIPv6.TruncatedToPrefix(48)) {
		IPv6ReachabilityProof().NoteHello(::GetTickCount64());
		theStats::AddIPv6Event(EIPv6Event::InboundHello);
	}
#endif

	return isMuleHello;
}

void CUpDownClient::Safe_Delete()
{
	// Because we are delaying the deletion, we might end up trying to delete
	// it twice, however, this is normal and shouldn't trigger any failures
	if (m_clientState == CS_DYING) {
		return;
	}

	// If called from background, post an event to process it in main thread
	if (!wxThread::IsMain()) {
		CoreNotify_Client_Delete(
			CCLIENTREF(this, "CUpDownClient::Safe_Delete CoreNotify_Client_Delete"));
		return;
	}

	m_clientState = CS_DYING;

	// Make sure client doesn't get deleted until this method is finished
	CClientRef ref(CCLIENTREF(this, "CUpDownClient::Safe_Delete reflocker"));

	// Close the socket to avoid any more connections and related events
	if (m_socket) {
		m_socket->Safe_Delete();
		// Paranoia
		SetSocket(NULL);
	}

	// Remove the client from the clientlist if we still have it
	if (theApp->clientlist) {
		theApp->clientlist->RemoveClient(this);
	}

	// Doing what RemoveClient used to do. Just to be sure...
	if (theApp->uploadqueue) {
		theApp->uploadqueue->RemoveFromUploadQueue(this, "deleted");
		theApp->uploadqueue->RemoveFromWaitingQueue(this);
	}
	if (theApp->downloadqueue) {
		theApp->downloadqueue->RemoveSource(this);
	}

	// For security, remove it from the lists unconditionally.
	Notify_SharedCtrlRemoveClient(ECID(), (CKnownFile *)NULL);
	Notify_SourceCtrlRemoveSource(ECID(), (CPartFile *)NULL);
	theApp->ForgetECObject(ECID());

	if (IsAICHReqPending()) {
		m_fAICHRequested = FALSE;
		CAICHHashSet::ClientAICHRequestFailed(this);
	}

	if (m_Friend) {
		m_Friend->UnLinkClient(); // this notifies
		m_Friend = NULL;
	}

	if (m_iRating > 0 || !m_strComment.IsEmpty()) {
		m_iRating = 0;
		m_strComment.Clear();
		if (m_reqfile) {
			m_reqfile->UpdateFileRatingCommentAvail();
		}
	}

	// Ensure that source-counts gets updated in case
	// of a source not on the download-queue
	SetRequestFile(NULL);

	SetUploadFileID(NULL);

	delete m_pReqFileAICHHash;
	m_pReqFileAICHHash = NULL;

#ifdef DEBUG_ZOMBIE_CLIENTS
	if (m_linked > 1) {
		// Normal level, same as the "last reference ... delete it" line this pairs with.
		// Deferred deletion is the expected outcome of a source list being walked from a
		// snapshot, not a fault; logging the first half as critical and the second as normal
		// made every ordinary deferral read as an error (amule-org/amule#1086).
		AddLogLineN(CFormat("Client %d: deletion deferred, still referenced in %d place(s): %s") %
			    ECID() % (m_linked - 1) % GetLinkedFrom());
		m_linkedDebug = true;
	}
#endif
}

bool CUpDownClient::ProcessHelloAnswer(const uint8_t *pachPacket, uint32 nSize)
{
	const CMemFile data(pachPacket, nSize);
	bool bIsMule = ProcessHelloTypePacket(data, false);
	m_bHelloAnswerPending = false;
	return bIsMule;
}

bool CUpDownClient::ProcessHelloTypePacket(const CMemFile &data, bool inbound)
{
	ForgetOldIdentityProof();
	m_strModVersion.Clear();
	uint32 dwEmuleTags = 0;

	CMD4Hash hash = data.ReadHash();
	const bool routeUnproven = PeerAddressing::HelloRouteUnproven(
		m_routeUnproven, inbound, m_dialingIPv6 && m_preserveIdentityOnHello && m_modIPv6FromRecord);
	const bool checked =
		routeUnproven || PeerAddressing::ChecksDialAnswer(inbound, GetCreditsHash() != nullptr);
	// The route this hello answers: an advertised IPv6 we dialled, or the route in use.
	const auto answeredRoute = [this] {
		if (m_dialingIPv6 && m_preserveIdentityOnHello) {
			SStoredSourceRoute advertised;
			advertised.address = m_dialledIPv6Address;
			advertised.tcpPort = GetUserPort();
			advertised.kadPort = GetKadPort();
			return advertised.DeadKey();
		}
		return CurrentStoredRoute().DeadKey();
	};
	const PeerAddressing::EHelloIdentity identity =
		PeerAddressing::CheckHelloIdentity(checked, HasValidHash(), hash == GetUserHash());
	if (PeerAddressing::ClearsOtherHostMark(identity, inbound)) {
		RemoveOtherHostKey(m_otherHostKeys, answeredRoute());
	}
	switch (identity) {
	case PeerAddressing::EHelloIdentity::OtherHost:
		AddOtherHostKey(m_otherHostKeys, answeredRoute());
		// The counter covers routes from source records; a dial for a known client logs only.
		if (routeUnproven) {
			theStats::AddSourceRouteEvent(ESourceRouteEvent::OtherHostRefused);
		}
		AddDebugLogLineN(routeUnproven ? logSourceRoutes : logClient,
			CFormat("Another host (hash %s) answered the route to %s at %s") % hash.Encode() %
				GetUserHash().Encode() %
				(m_socket != nullptr ? m_socket->GetPeerAddress().ToWxString()
						     : wxString("?")));
		throw CHelloFromOtherHost{ "Another host answered the route" };
	case PeerAddressing::EHelloIdentity::Proves:
		m_routeUnproven = false;
		if (m_dialingIPv6 && m_preserveIdentityOnHello) {
			m_modIPv6FromRecord = false;
		}
		break;
	case PeerAddressing::EHelloIdentity::Usual:
		break;
	}
	SetUserHash(hash);
	// The route tags are taken once the hello is read: one that throws drops the source.
	SHelloRoutes helloRoutes;
	helloRoutes.answer = !inbound;
	helloRoutes.id = data.ReadUInt32();
	SetUserIDHybrid(helloRoutes.id);
	uint16 nUserPort = data.ReadUInt16(); // hmm clientport is sent twice - why?
	uint32 tagcount = data.ReadUInt32();
	for (uint32 i = 0; i < tagcount; i++) {
		CTag temptag(data, true);
		switch (temptag.GetNameID()) {
		case CT_NAME:
			m_Username = temptag.GetStr();
			break;

		case CT_VERSION:
			m_nClientVersion = temptag.GetInt();
			break;

		case ET_MOD_VERSION:
			if (temptag.IsStr()) {
				m_strModVersion = temptag.GetStr();
			} else if (temptag.IsInt()) {
				m_strModVersion = CFormat("ModID=%u") % temptag.GetInt();
			} else {
				m_strModVersion = "ModID=<Unknown>";
			}

			break;

		case CT_PORT:
			nUserPort = temptag.GetInt();
			break;

		case CT_EMULE_UDPPORTS:
			// 16 KAD Port
			// 16 UDP Port
			helloRoutes.udpPortsTag = true;
			helloRoutes.kadPort = (temptag.GetInt() >> 16) & 0xFFFF;
			m_nUDPPort = temptag.GetInt() & 0xFFFF;
			dwEmuleTags |= 1;
#ifdef __PACKET_DEBUG__
			AddLogLineNS(CFormat("Hello type packet processing with eMule ports UDP=%i KAD=%i") %
				     m_nUDPPort % helloRoutes.kadPort);
#endif
			break;

		case CT_EMULE_BUDDYIP:
			// 32 BUDDY IP
			helloRoutes.buddyIPTag = true;
			helloRoutes.buddyIP = temptag.GetInt();
#ifdef __PACKET_DEBUG__
			AddLogLineNS(CFormat("Hello type packet processing with eMule BuddyIP=%u (%s)") %
				     helloRoutes.buddyIP % Uint32toStringIP(helloRoutes.buddyIP));
#endif
			break;

		case CT_EMULE_BUDDYUDP:
			// 16 --Reserved for future use--
			// 16 BUDDY Port
			helloRoutes.buddyPortTag = true;
			helloRoutes.buddyPort = (uint16)temptag.GetInt();
#ifdef __PACKET_DEBUG__
			AddLogLineNS(CFormat("Hello type packet processing with eMule BuddyPort=%u") %
				     helloRoutes.buddyPort);
#endif
			break;

		case CT_EMULE_MISCOPTIONS1: {
			//  3 AICH Version (0 = not supported)
			//  1 Unicode
			//  4 UDP version
			//  4 Data compression version
			//  4 Secure Ident
			//  4 Source Exchange
			//  4 Ext. Requests
			//  4 Comments
			//	 1 PeerCache supported
			//	 1 No 'View Shared Files' supported
			//	 1 MultiPacket
			//  1 Preview
			uint32 flags = temptag.GetInt();
			m_fSupportsAICH = (flags >> (4 * 7 + 1)) & 0x07;
			m_bUnicodeSupport = (flags >> 4 * 7) & 0x01;
			m_byUDPVer = (flags >> 4 * 6) & 0x0f;
			m_byDataCompVer = (flags >> 4 * 5) & 0x0f;
			m_bySupportSecIdent = (flags >> 4 * 4) & 0x0f;
			m_bySourceExchange1Ver = (flags >> 4 * 3) & 0x0f;
			m_byExtendedRequestsVer = (flags >> 4 * 2) & 0x0f;
			m_byAcceptCommentVer = (flags >> 4 * 1) & 0x0f;
			m_fNoViewSharedFiles = (flags >> 1 * 2) & 0x01;
			m_bMultiPacket = (flags >> 1 * 1) & 0x01;
			m_fSupportsPreview = (flags >> 1 * 0) & 0x01;
			dwEmuleTags |= 2;
#ifdef __PACKET_DEBUG__
			AddLogLineNS("Hello type packet processing with eMule Misc Options:");
			AddLogLineNS(CFormat("m_byUDPVer = %i") % m_byUDPVer);
			AddLogLineNS(CFormat("m_byDataCompVer = %i") % m_byDataCompVer);
			AddLogLineNS(CFormat("m_bySupportSecIdent = %i") % m_bySupportSecIdent);
			AddLogLineNS(CFormat("m_bySourceExchangeVer = %i") % m_bySourceExchange1Ver);
			AddLogLineNS(CFormat("m_byExtendedRequestsVer = %i") % m_byExtendedRequestsVer);
			AddLogLineNS(CFormat("m_byAcceptCommentVer = %i") % m_byAcceptCommentVer);
			AddLogLineNS(CFormat("m_fNoViewSharedFiles = %i") % m_fNoViewSharedFiles);
			AddLogLineNS(CFormat("m_bMultiPacket = %i") % m_bMultiPacket);
			AddLogLineNS(CFormat("m_fSupportsPreview = %i") % m_fSharedDirectories);
			AddLogLineNS("That's all.");
#endif
			SecIdentSupRec += 1;
			break;
		}

		case CT_EMULE_MISCOPTIONS2:
			//  19 Reserved
			//   1 Direct UDP Callback supported and available
			//   1 Supports ChatCaptchas
			//   1 Supports SourceExachnge2 Packets, ignores SX1 Packet Version
			//   1 Requires CryptLayer
			//   1 Requests CryptLayer
			//   1 Supports CryptLayer
			//   1 Reserved (ModBit)
			//   1 Ext Multipacket (Hash+Size instead of Hash)
			//   1 Large Files (includes support for 64bit tags)
			//   4 Kad Version - will go up to version 15 only (may need to add another field at
			//   some point in the future)
			helloRoutes.miscOptions1Tag = true;
			helloRoutes.directCallback = ((temptag.GetInt() >> 12) & 0x01) != 0;
			m_fSupportsCaptcha = (temptag.GetInt() >> 11) & 0x01;
			m_fSupportsSourceEx2 = (temptag.GetInt() >> 10) & 0x01;
			m_fRequiresCryptLayer = (temptag.GetInt() >> 9) & 0x01;
			m_fRequestsCryptLayer = (temptag.GetInt() >> 8) & 0x01;
			m_fSupportsCryptLayer = (temptag.GetInt() >> 7) & 0x01;
			// reserved 1
			m_fExtMultiPacket = (temptag.GetInt() >> 5) & 0x01;
			m_fSupportsLargeFiles = (temptag.GetInt() >> 4) & 0x01;
			m_byKadVersion = (temptag.GetInt() >> 0) & 0x0f;
			dwEmuleTags |= 8;

			m_fRequestsCryptLayer &= m_fSupportsCryptLayer;
			m_fRequiresCryptLayer &= m_fRequestsCryptLayer;

#ifdef __PACKET_DEBUG__
			AddLogLineNS("Hello type packet processing with eMule Misc Options 2:");
			AddLogLineNS(CFormat("	m_fDirectUDPCallback	= %i") % helloRoutes.directCallback);
			AddLogLineNS(CFormat("	m_fSupportsCaptcha		= %i") % m_fSupportsCaptcha);
			AddLogLineNS(CFormat("	m_fSupportsSourceEx2	= %i") % m_fSupportsSourceEx2);
			AddLogLineNS(CFormat("	m_fRequiresCryptLayer	= %i") % m_fRequiresCryptLayer);
			AddLogLineNS(CFormat("	m_fRequestsCryptLayer	= %i") % m_fRequestsCryptLayer);
			AddLogLineNS(CFormat("	m_fSupportsCryptLayer	= %i") % m_fSupportsCryptLayer);
			AddLogLineNS(CFormat("	m_fExtMultiPacket	= %i") % m_fExtMultiPacket);
			AddLogLineNS(CFormat("	m_fSupportsLargeFiles	= %i") % m_fSupportsLargeFiles);
			AddLogLineNS(CFormat("	KadVersion		= %u") % m_byKadVersion);
			AddLogLineNS("That's all.");
#endif
			break;

		// Special tag for Compat. Clients Misc options.
		case CT_EMULECOMPAT_OPTIONS:
			//  1 Operative System Info
			m_fOsInfoSupport = (temptag.GetInt() >> 1 * 0) & 0x01;
			break;

		case CT_EMULE_VERSION:
			//  8 Compatible Client ID
			//  7 Mjr Version (Doesn't really matter..)
			//  7 Min Version (Only need 0-99)
			//  3 Upd Version (Only need 0-5)
			//  7 Bld Version (Only need 0-99)
			m_byCompatibleClient = (temptag.GetInt() >> 24);
			m_nClientVersion = temptag.GetInt() & 0x00ffffff;
			m_byEmuleVersion = 0x99;
			m_fSharedDirectories = 1;
			dwEmuleTags |= 4;
			break;

		// eMuleAI vendor capability bits: see src/PeerCapabilities.h. SetFromWire() masks off the
		// ones we do not know.
		case CT_MOD_MISCOPTIONS:
			if (temptag.IsInt()) {
				m_modCapabilities.SetFromWire((uint32)temptag.GetInt());
				AddDebugLogLineN(logClient,
					CFormat("Peer advertises vendor capabilities 0x%02X (%s)") %
						m_modCapabilities.KnownBits() %
						m_modCapabilities.GetDisplayText());
			}
			break;

		case CT_MOD_IP_V6:
			// 16 bytes, big-endian: the peer's own IPv6, which we may dial instead of its IPv4.
			//
			// Kept only when this edge can name it unambiguously: a tag carries no scope id,
			// so a link-local address here and the same peer's socket address are two
			// identities. See PeerAddressing::IsUsableTagIdentity.
			if (temptag.IsHash() &&
				PeerAddressing::IsUsableTagIdentity(
					CNetworkAddress::FromIPv6Bytes(temptag.GetHash().GetHash()))) {
				md4cpy(m_modIPv6, temptag.GetHash().GetHash());
				m_hasModIPv6 = true;
				m_modIPv6FromRecord = false;
#ifdef ENABLE_IPV6
				theStats::AddIPv6Event(EIPv6Event::HelloWithAddress);
#endif
			}
			break;

		case CT_EMULE_SERVINGBUDDYIPV6:
			// 16 bytes, big-endian: the v6 counterpart of CT_EMULE_BUDDYIP above. Stored, but not
			// used: we reach a buddy over IPv4. Kept under the same rule as CT_MOD_IP_V6.
			if (temptag.IsHash() &&
				PeerAddressing::IsUsableTagIdentity(
					CNetworkAddress::FromIPv6Bytes(temptag.GetHash().GetHash()))) {
				md4cpy(m_servingBuddyIPv6, temptag.GetHash().GetHash());
				m_hasServingBuddyIPv6 = true;
			}
			break;

		case CT_MOD_YOUR_IP:
			// The address this peer says it saw us arrive from. Only the hash form is read:
			// eMuleAI also accepts an integer form and sets its own public IPv4 from it, which
			// lets a single unverified peer decide what this client believes its own address to
			// be. emule-qt ignores the integer form, and this follows emule-qt.
			//
			// Even the hash form is not believed on one peer's word. The tracker adopts only an
			// address this machine holds, so peers can never make us advertise a foreign one, and
			// counts one vote per /48 of a peer that reached us over IPv6 from outside the
			// claimed address's /48, keyed on where the packet came from rather than on a
			// self-declared user hash. Only a peer that dialled us votes; votes for any of our
			// addresses in one /64 add up, within a time window. Claims for a /64 we do not hold
			// are counted the same way as evidence that can veto advertising ours.
			if (temptag.IsHash() && m_socket != nullptr) {
				const std::uint8_t *claimed = temptag.GetHash().GetHash();
				if (ObservedPublicIPv6().AddClaim(m_socket->GetPeerAddress(),
					    claimed,
					    inbound,
					    ::GetTickCount64())) {
					AddDebugLogLineN(logClient,
						CFormat("Peers reaching us over IPv6 see us in %s/64") %
							CNetworkAddress::FromIPv6Bytes(claimed)
								.TruncatedToPrefix(64)
								.ToWxString());
				}
#ifdef ENABLE_IPV6
				// A claim can form or end a veto. Act on it now: the hello answer that would
				// otherwise re-evaluate it is not sent when this hello is itself the answer.
				AdvertisedIPv6ForPeers();
#endif
			}
			break;

		default:
			// An unrecognised tag is not a broken handshake. The switch has always fallen through
			// silently for tags aMule does not know; the only thing added here is visibility for
			// the vendor range, because a new CT_MOD_* tag arriving in the wild is worth knowing
			// about.
			if (temptag.GetNameID() >= 0xA0 && temptag.GetNameID() <= 0xAF) {
				AddDebugLogLineN(logClient,
					CFormat("Ignoring unknown vendor tag 0x%02X in hello from %s") %
						temptag.GetNameID() % GetFullIP());
			}
			break;
		}
	}

	helloRoutes.servedBuddy = IsServedBuddy();
	helloRoutes.kadState = GetKadState();
	helloRoutes.userPort = nUserPort;
	helloRoutes.serverIP = data.ReadUInt32();
	helloRoutes.serverPort = data.ReadUInt16();
	{
		const uint32 buddyIP = GetBuddyIP();
		const uint16 buddyPort = GetBuddyPort();
		SSourceRecord record = SourceRecord();
		const bool droppedBuddy = ApplyHelloRoutes(record, helloRoutes);
		ApplySourceRecord(record);
		if (droppedBuddy) {
			AddDebugLogLineN(logKadBuddy,
				CFormat("Kad buddy %s of source %s dropped: its hello names none") %
					Uint32_16toStringIP_Port(buddyIP, buddyPort) %
					GetUserHash().Encode());
			// The pointer route, if the record has one, looks the buddy up again.
			m_kadPointerBuddyAsked = false;
		}
	}
	// Hybrid now has an extra uint32.. What is it for?
	// Also, many clients seem to send an extra 6? These are not eDonkeys or Hybrids..
	if (data.GetLength() - data.GetPosition() == sizeof(uint32)) {
		uint32 test = data.ReadUInt32();
		// if (test == 'KDLM') below: kdlm is converted to ascii values, which fixes a warning
		// with gcc 3.4. K=4b D=44 L=4c M=4d
		if (test == 0x4b444c4d) { // if it's == "KDLM"
			m_bIsML = true;
		} else {
			m_bIsHybrid = true;
			m_fSharedDirectories = 1;
		}
	}

	if (m_socket) {
		const CNetworkAddress peerAddress = m_socket->GetPeerAddress();
		SSourceRecord record = SourceRecord();
		// SetUserAddress() even to the same address: it adopts a chat session waiting there.
		if (ApplyHelloIdentity(record, peerAddress, m_preserveIdentityOnHello)) {
			SetUserAddress(peerAddress);
		}
		ApplySourceRecord(record);
		m_helloOwn = PeerAddressing::OwnAddressAtHello(peerAddress.Unmapped().IsIPv6(),
			!inbound && m_dialingIPv6,
			CNetworkAddress::FromIPv4NetworkOrderOrAbsent(theApp->GetPublicIP(true)),
			GetSocketAdvertisedIPv6(),
			m_dialledIPv6Address);
	} else {
		throw wxString("Huh, socket failure. Avoided crash this time.");
	}

	if (thePrefs::AddServersFromClient()) {
		CServer *addsrv = new CServer(m_nServerPort, Uint32toStringIP(m_dwServerIP));
		addsrv->SetListName(addsrv->GetAddress());
		if (!theApp->AddServer(addsrv)) {
			delete addsrv;
		}
	}

	// get client credits
	CClientCredits *pFoundCredits = theApp->clientcredits->GetCredit(m_UserHash);
	if (credits == NULL) {
		credits = pFoundCredits;
		// Logged for diagnosis, not banned: users behind one NAT share the address and often
		// the default port, and servers grant a HighID to whichever host answers there. A
		// peer that changes its hash on purpose avoids this check by changing its port anyway.
		if (!theApp->clientlist->ComparePriorUserhash(
			    GetTrackingAddress(), m_nUserPort, pFoundCredits)) {
			AddDebugLogLineN(logClient,
				CFormat("Client: %s (%s) Userhash differs from the one tracked for this "
					"address and port (TrackedClientsList)") %
					GetUserName() % GetFullIP());
		}
	} else if (credits != pFoundCredits) {
		// userhash change ok, however two hours "waittime" before it can be used
		credits = pFoundCredits;
		AddDebugLogLineN(logClient,
			CFormat("Client: %s (%s) Banreason: Userhash changed") % GetUserName() % GetFullIP());
		Ban();
	}

	UpdateFriendLink();

	ReGetClientSoft();

	// ConnectionEstablished() refreshes this only after the hello, too late for the history.
	RefreshObfuscationState();

	// Everything worth remembering about this peer is populated by now: the name came out of
	// the hello tags above, the address from the connection, and ReGetClientSoft() has just
	// resolved the software and version. The credit record is the only thing that outlives the
	// connection, so this is where a peer stops being anonymous in the history.
	//
	// The session count is taken once per client object rather than once per call: an outgoing
	// connection processes a hello answer as well as a hello, and a count that rose per packet
	// would measure traffic instead of visits.
	UpdateClientMeta(!m_metaSessionCounted);

	m_byInfopacketsReceived |= IP_EDONKEYPROTPACK;

	// check if at least CT_EMULEVERSION was received, all other tags are optional
	bool bIsMule = (dwEmuleTags & 0x04) == 0x04;
	if (bIsMule) {
		m_bEmuleProtocol = true;
		m_byInfopacketsReceived |= IP_EMULEPROTPACK;
	}

	// GetIP() is zero for a peer with no ed2k wire form, and Kad speaks 32-bit
	// addresses only: bootstrapping from zero asserts in a debug build, and in a
	// release one sends KADEMLIA2_BOOTSTRAP_REQ to 0.0.0.0 while still arming the
	// ten-second throttle, so a run of such peers starves Kad of real attempts.
	if (GetIP() != 0 && GetKadPort() && GetKadVersion() > 1) {
		Kademlia::CKademlia::Bootstrap(wxUINT32_SWAP_ALWAYS(GetIP()), GetKadPort());
	}

	return bIsMule;
}

void CUpDownClient::UpdateFriendLink()
{
	// A friend record can already be linked to this client from before the handshake, matched
	// on address alone, and an address gets recycled. Now that the peer has said who it is, a
	// record that turns out to be about somebody else has to let go: clearing only this
	// client's side would leave that record pointing here and showing its friend as connected.
	// Unlink first, because UnLinkClient() clears m_Friend as it goes.
	CFriend *previous = m_Friend;
	CFriend *found = theApp->friendlist->FindFriend(m_UserHash, GetIP(), m_nUserPort);
	if (found != nullptr) {
		const CUpDownClient *current = found->GetLinkedClient().GetClient();
		if (current != nullptr && current != this &&
			!SecIdent::FriendMovesTo(current->HasProvenIdentity(), HasProvenIdentity())) {
			found = nullptr;
		}
	}
	if (previous != nullptr && previous != found) {
		previous->UnLinkClient();
	}
	m_Friend = found;
	if (m_Friend != nullptr) {
		m_Friend->LinkClient(CCLIENTREF(this, "CUpDownClient::UpdateFriendLink m_Friend->LinkClient"),
			GetHashProof() == SecIdent::HashProof::Given);
	} else {
		// avoid that an unwanted client instance keeps a friend slot
		SetFriendSlot(false);
	}
}

void CUpDownClient::UpdateClientMeta(bool countSession)
{
	if (credits != nullptr) {
		credits->UpdateMeta(m_Username,
			GetIP(),
			m_nUserPort,
			m_nKadPort,
			m_nClientVersion,
			m_clientSoft,
			m_strModVersion,
			static_cast<uint8>(m_nSourceFrom),
			GetObfuscationStatus(),
			countSession);
		if (countSession) {
			m_metaSessionCounted = true;
		}
	}
}

bool CUpDownClient::SendHelloPacket()
{
	wxCHECK(m_socket != NULL, true);

	// if IP is filtered, don't greet him but disconnect...
	if (theApp->ipfilter->IsFiltered(m_socket->GetPeerAddress())) {
		if (Disconnected("IPFilter")) {
			Safe_Delete();
			return false;
		}
		return true;
	}

	CMemFile data(128);
	data.WriteUInt8(16); // size of userhash
	SendHelloTypePacket(&data);

	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_HELLO);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	SendPacket(packet, true);
	m_bHelloAnswerPending = true;
	AddDebugLogLineN(logLocalClient, "Local Client: OP_HELLO to " + GetFullIP());
	return true;
}

void CUpDownClient::SendMuleInfoPacket(bool bAnswer, bool OSInfo)
{
	wxCHECK2(m_socket != NULL, return);

	CPacket *packet = NULL;
	CMemFile data;

	data.WriteUInt8(CURRENT_VERSION_SHORT);

	if (OSInfo) {

		// Special MuleInfo packet for clients supporting it.
		// This means aMule >= 2.0.0 and Hydranode

		// Violently mark it as a special Mule Info packet. Sending this makes
		// non-supporting-osinfo clients refuse to read it -- and it should NEVER reach one.

		data.WriteUInt8(/*EMULE_PROTOCOL*/ 0xFF);

		data.WriteUInt32(1); // One Tag (OS_INFO)

		CTagString tag1(ET_OS_INFO, theApp->GetOSType());
		tag1.WriteTagToFile(&data);

		m_OSInfo_sent = true; // So we don't send it again

	} else {

		// Normal MuleInfo packet

		// Kry - There's no point on upgrading to VBT tags here
		// as no client supporting it uses mule info packet.

		data.WriteUInt8(EMULE_PROTOCOL);

		// Tag number
		data.WriteUInt32(9);

		CTagInt32 tag1(ET_COMPRESSION, 1);
		tag1.WriteTagToFile(&data);
		CTagInt32 tag2(ET_UDPVER, 4);
		tag2.WriteTagToFile(&data);
		CTagInt32 tag3(ET_UDPPORT, thePrefs::GetEffectiveUDPPort());
		tag3.WriteTagToFile(&data);
		CTagInt32 tag4(ET_SOURCEEXCHANGE, 3);
		tag4.WriteTagToFile(&data);
		CTagInt32 tag5(ET_COMMENTS, 1);
		tag5.WriteTagToFile(&data);
		CTagInt32 tag6(ET_EXTENDEDREQUEST, 2);
		tag6.WriteTagToFile(&data);

		uint32 dwTagValue = SecIdent::SupportedVersions(theApp->CryptoAvailable(), HasPeerIPv4());
		// Kry - Needs the preview code from eMule
		/*
		// set 'Preview supported' only if 'View Shared Files' allowed
		if (thePrefs::CanSeeShares() != vsfaNobody) {
			dwTagValue |= 128;
		}
		*/
		CTagInt32 tag7(ET_FEATURES, dwTagValue);
		tag7.WriteTagToFile(&data);

		CTagInt32 tag8(ET_COMPATIBLECLIENT, SO_AMULE);
		tag8.WriteTagToFile(&data);

		// Support for tag ET_MOD_VERSION
		wxString mod_name(MOD_VERSION_LONG);
		CTagString tag9(ET_MOD_VERSION, mod_name);
		tag9.WriteTagToFile(&data);
		// Maella end
	}

	packet = new CPacket(data, OP_EMULEPROT, (bAnswer ? OP_EMULEINFOANSWER : OP_EMULEINFO));

	if (m_socket) {
		theStats::AddUpOverheadOther(packet->GetPacketSize());
		SendPacket(packet, true, true);

#ifdef __DEBUG__
		if (!bAnswer) {
			if (!OSInfo) {
				AddDebugLogLineN(
					logLocalClient, "Local Client: OP_EMULEINFO to " + GetFullIP());
			} else {
				AddDebugLogLineN(logLocalClient,
					"Local Client: OP_EMULEINFO/OS_INFO to " + GetFullIP());
			}
		} else {
			AddDebugLogLineN(
				logLocalClient, "Local Client: OP_EMULEINFOANSWER to " + GetFullIP());
		}
#endif
	}
}

bool CUpDownClient::ProcessMuleInfoPacket(const uint8_t *pachPacket, uint32 nSize)
{
	uint8 protocol_version;

	const CMemFile data(pachPacket, nSize);

	// The version number part of this packet will soon be useless, since it can only go to
	// v.99. Why the version is a uint8 rather than a tag like the eDonkey hello packet is not
	// known -- sooner or later this has to switch to setting the version from the eDonkey
	// hello packet instead.
	uint8 mule_version = data.ReadUInt8();
	protocol_version = data.ReadUInt8();
	uint32 tagcount = data.ReadUInt32();
	if (protocol_version == 0xFF) {
		// OS Info supporting clients sending a recycled Mule info packet
		for (uint32 i = 0; i < tagcount; i++) {
			CTag temptag(data, true);
			switch (temptag.GetNameID()) {
			case ET_OS_INFO:
				// Special tag, only supporting clients (aMule/Hydranode). It was
				// recycled from a mod's tag, so if the other side does not support OS
				// Info, we are seriously stuck.
				m_sClientOSInfo = temptag.GetStr();

				// If we didn't send our OSInfo to this client, just send it
				if (!m_OSInfo_sent) {
					SendMuleInfoPacket(false, true);
				}

				UpdateStats();

				break;

				// Your ad... er... I mean TAG, here

			default:
				break;
			}
		}
	} else {
		// Old eMule sending tags
		m_byCompatibleClient = 0;
		m_byEmuleVersion = mule_version;

		if (m_byEmuleVersion == 0x2B) {
			m_byEmuleVersion = 0x22;
		}

		if (!(m_bEmuleProtocol = (protocol_version == EMULE_PROTOCOL))) {
			return false;
		}

		for (uint32 i = 0; i < tagcount; i++) {
			CTag temptag(data, false);
			switch (temptag.GetNameID()) {
			case ET_COMPRESSION:
				// Bits 31- 8: 0 - reserved
				// Bits  7- 0: data compression version
				m_byDataCompVer = temptag.GetInt();
				break;

			case ET_UDPPORT:
				// Bits 31-16: 0 - reserved
				// Bits 15- 0: UDP port
				m_nUDPPort = temptag.GetInt();
				break;

			case ET_UDPVER:
				// Bits 31- 8: 0 - reserved
				// Bits  7- 0: UDP protocol version
				m_byUDPVer = temptag.GetInt();
				break;

			case ET_SOURCEEXCHANGE:
				// Bits 31- 8: 0 - reserved
				// Bits  7- 0: source exchange protocol version
				m_bySourceExchange1Ver = temptag.GetInt();
				break;

			case ET_COMMENTS:
				// Bits 31- 8: 0 - reserved
				// Bits  7- 0: comments version
				m_byAcceptCommentVer = temptag.GetInt();
				break;

			case ET_EXTENDEDREQUEST:
				// Bits 31- 8: 0 - reserved
				// Bits  7- 0: extended requests version
				m_byExtendedRequestsVer = temptag.GetInt();
				break;

			case ET_COMPATIBLECLIENT:
				// Bits 31- 8: 0 - reserved
				// Bits  7- 0: compatible client ID
				m_byCompatibleClient = temptag.GetInt();
				break;

			case ET_FEATURES:
				// Bits 31- 8: 0 - reserved
				// Bit	    7: Preview
				// Bit   6- 0: secure identification
				m_bySupportSecIdent = temptag.GetInt() & 3;
				m_bSupportsPreview = (temptag.GetInt() & 128) > 0;
				SecIdentSupRec += 2;
				break;

			case ET_MOD_VERSION:
				if (temptag.IsStr()) {
					m_strModVersion = temptag.GetStr();
				} else if (temptag.IsInt()) {
					m_strModVersion = CFormat("ModID=%u") % temptag.GetInt();
				} else {
					m_strModVersion = "ModID=<Unknown>";
				}

				break;

			default:
				AddDebugLogLineN(logPacketErrors,
					CFormat("Unknown Mule tag (%s) from client: %s") %
						temptag.GetFullInfo() % GetClientFullInfo());

				break;
			}
		}

		if (m_byDataCompVer == 0) {
			m_bySourceExchange1Ver = 0;
			m_byExtendedRequestsVer = 0;
			m_byAcceptCommentVer = 0;
			m_nUDPPort = 0;
		}

		// implicitly supported options by older clients
		// in the future do not use version to guess about new features
		if (m_byEmuleVersion < 0x25 && m_byEmuleVersion > 0x22) {
			m_byUDPVer = 1;
		}

		if (m_byEmuleVersion < 0x25 && m_byEmuleVersion > 0x21) {
			m_bySourceExchange1Ver = 1;
		}

		if (m_byEmuleVersion == 0x24) {
			m_byAcceptCommentVer = 1;
		}

		// Shared directories are requested from eMule 0.28+ because eMule 0.27 has a bug in the
		// OP_ASKSHAREDFILESDIR handler, which does not return the shared files for a directory
		// with a trailing backslash.
		if (m_byEmuleVersion >= 0x28 &&
			!m_bIsML) { // MLdonkey currently does not support shared directories
			m_fSharedDirectories = 1;
		}

		ReGetClientSoft();
		if (m_metaSessionCounted) {
			UpdateClientMeta(false);
		}

		m_byInfopacketsReceived |= IP_EMULEPROTPACK;
	}

	return (protocol_version == 0xFF); // This was a OS_Info?
}

void CUpDownClient::SendHelloAnswer()
{
	wxCHECK2(m_socket != NULL, return);

	CMemFile data(128);
	SendHelloTypePacket(&data);
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_HELLOANSWER);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_HELLOANSWER to " + GetFullIP());
	SendPacket(packet, true);
}

void CUpDownClient::SendHelloTypePacket(CMemFile *data)
{
	data->WriteHash(thePrefs::GetUserHash());
	data->WriteUInt32(theApp->GetID());
	data->WriteUInt16(thePrefs::GetPort());

	uint32 tagcount = 6;

	if (theApp->clientlist->GetBuddy() && theApp->IsFirewalled()) {
		tagcount += 2;
	}
	tagcount++; // eMule misc flags 2 (kad version)
	const uint32 localModMiscOptions = LocalAdvertisedModMiscOptions(
		theApp->IsFirewalled(), theApp->clientudp ? theApp->clientudp->ServedNatTTransports() : 0);
	if (localModMiscOptions != 0) {
		tagcount++;
	}
#ifdef ENABLE_IPV6
	const std::optional<CNetworkAddress> advertisedIPv6 = AdvertisedIPv6ForPeers();
	if (advertisedIPv6) {
		tagcount++;
	}
#endif

#ifdef __GIT__
	// Kry - This is the tagcount!!! Be sure to update it!!
	// Last update: CT_EMULECOMPAT_OPTIONS included
	data->WriteUInt32(tagcount + 1);
#else
	data->WriteUInt32(tagcount); // NO MOD_VERSION
#endif

	CTagString tagname(CT_NAME, thePrefs::GetUserNick());
	tagname.WriteTagToFile(data, utf8strRaw);

	CTagVarInt tagversion(CT_VERSION, EDONKEYVERSION, 32);
	tagversion.WriteTagToFile(data);
	// eMule UDP Ports

	uint32 kadUDPPort = 0;

	if (Kademlia::CKademlia::IsConnected()) {
		const uint16 verifiedPort = Kademlia::CKademlia::GetPrefs()->GetVerifiedExternKadPort();
		kadUDPPort = verifiedPort != 0 ? verifiedPort
					       : Kademlia::CKademlia::GetPrefs()->GetInternKadPort();
	}

	CTagVarInt tagUdpPorts(
		CT_EMULE_UDPPORTS, (kadUDPPort << 16) | ((uint32)thePrefs::GetEffectiveUDPPort()), 32);
	tagUdpPorts.WriteTagToFile(data);

	if (theApp->clientlist->GetBuddy() && theApp->IsFirewalled()) {
		CTagVarInt tagBuddyIP(CT_EMULE_BUDDYIP, theApp->clientlist->GetBuddy()->GetIP(), 32);
		tagBuddyIP.WriteTagToFile(data);

		CTagVarInt tagBuddyPort(CT_EMULE_BUDDYUDP,
			//					( RESERVED
			//)
			((uint32)theApp->clientlist->GetBuddy()->GetUDPPort()),
			32);
		tagBuddyPort.WriteTagToFile(data);
	}

	// aMule Version
	CTagVarInt tagMuleVersion(CT_EMULE_VERSION,
		(SO_AMULE << 24) | make_full_ed2k_version(VERSION_MJR, VERSION_MIN, VERSION_UPDATE)
		// | (RESERVED			     )
		,
		32);
	tagMuleVersion.WriteTagToFile(data);

	// eMule Misc. Options #1
	const uint32 uUdpVer = 4;
	const uint32 uDataCompVer = 1;
	const uint32 uSupportSecIdent = SecIdent::SupportedVersions(theApp->CryptoAvailable(), HasPeerIPv4());
	const uint32 uSourceExchangeVer = 3;
	const uint32 uExtendedRequestsVer = 2;
	const uint32 uAcceptCommentVer = 1;
	const uint32 uNoViewSharedFiles =
		(thePrefs::CanSeeShares() == vsfaNobody)
			? 1
			: 0; // for backward compatibility this has to be a 'negative' flag
	const uint32 uMultiPacket = 1;
	const uint32 uSupportPreview = 0; // No network preview at all.
	const uint32 uPeerCache = 0;      // No peercache for aMule, baby
	const uint32 uUnicodeSupport = 1;
	const uint32 nAICHVer = 1; // AICH is ENABLED right now.

	CTagVarInt tagMisOptions(CT_EMULE_MISCOPTIONS1,
		(nAICHVer << ((4 * 7) + 1)) | (uUnicodeSupport << 4 * 7) | (uUdpVer << 4 * 6) |
			(uDataCompVer << 4 * 5) | (uSupportSecIdent << 4 * 4) |
			(uSourceExchangeVer << 4 * 3) | (uExtendedRequestsVer << 4 * 2) |
			(uAcceptCommentVer << 4 * 1) | (uPeerCache << 1 * 3) | (uNoViewSharedFiles << 1 * 2) |
			(uMultiPacket << 1 * 1) | (uSupportPreview << 1 * 0),
		32);
	tagMisOptions.WriteTagToFile(data);

	// eMule Misc. Options #2
	const uint32 uKadVersion = Kademlia::CPrefs::GetAdvertisedKadVersion();
	const uint32 uSupportLargeFiles = 1;
	const uint32 uExtMultiPacket = 1;
	const uint32 uReserved = 0; // mod bit
	const uint32 uSupportsCryptLayer = thePrefs::IsClientCryptLayerSupported() ? 1 : 0;
	const uint32 uRequestsCryptLayer = thePrefs::IsClientCryptLayerRequested() ? 1 : 0;
	const uint32 uRequiresCryptLayer = thePrefs::IsClientCryptLayerRequired() ? 1 : 0;
	const uint32 uSupportsSourceEx2 = 1;
	const uint32 uSupportsCaptcha = 1;
	// direct callback is only possible if connected to kad, tcp firewalled and verified UDP open (for
	// example on a full cone NAT)
	const bool udpFirewalled = Kademlia::CUDPFirewallTester::IsFirewalledUDP(true);
	const uint32 uDirectUDPCallback =
		(Kademlia::CKademlia::IsRunning() &&
			Kademlia::DirectCallbackAvailable(Kademlia::CKademlia::IsFirewalled(),
				udpFirewalled,
				Kademlia::CUDPFirewallTester::IsVerified()))
			? 1
			: 0;

	CTagVarInt tagMisOptions2(CT_EMULE_MISCOPTIONS2,
		//				(RESERVED				     )
		(uDirectUDPCallback << 12) | (uSupportsCaptcha << 11) | (uSupportsSourceEx2 << 10) |
			(uRequiresCryptLayer << 9) | (uRequestsCryptLayer << 8) | (uSupportsCryptLayer << 7) |
			(uReserved << 6) | (uExtMultiPacket << 5) | (uSupportLargeFiles << 4) |
			(uKadVersion << 0),
		32);
	tagMisOptions2.WriteTagToFile(data);

	const uint32 nOSInfoSupport = 1; // We support OS_INFO

	CTagVarInt tagMisCompatOptions(CT_EMULECOMPAT_OPTIONS, (nOSInfoSupport << 1 * 0), 32);

	tagMisCompatOptions.WriteTagToFile(data);

	// eMuleAI vendor capabilities (CT_MOD_MISCOPTIONS).
	if (localModMiscOptions != 0) {
		CTagVarInt tagModMiscOptions(CT_MOD_MISCOPTIONS, localModMiscOptions, 32);
		tagModMiscOptions.WriteTagToFile(data);
	}

#ifdef ENABLE_IPV6
	if (advertisedIPv6) {
		std::uint8_t ipv6Bytes[16];
		advertisedIPv6->ToIPv6Bytes(ipv6Bytes);
		CTagHash tagIPv6(CT_MOD_IP_V6, CMD4Hash(ipv6Bytes));
		// Not restrictive: that mode silently drops a hash tag, and the count above would then lie.
		tagIPv6.WriteTagToFile(data, utf8strNone, false);
	}
#endif

#ifdef __GIT__
	wxString mod_name(MOD_VERSION_LONG);
	CTagString tagModName(ET_MOD_VERSION, mod_name);
	tagModName.WriteTagToFile(data);
#endif

	uint32 dwIP = 0;
	uint16 nPort = 0;
	if (theApp->IsConnectedED2K()) {
		dwIP = theApp->serverconnect->GetCurrentServer()->GetIP();
		nPort = theApp->serverconnect->GetCurrentServer()->GetPort();
	}
	data->WriteUInt32(dwIP);
	data->WriteUInt16(nPort);
}

void CUpDownClient::ProcessMuleCommentPacket(const uint8_t *pachPacket, uint32 nSize)
{
	if (!m_reqfile) {
		throw CInvalidPacket("Comment packet for unknown file");
	}

	if (!m_reqfile->IsPartFile()) {
		throw CInvalidPacket("Comment packet for completed file");
	}

	const CMemFile data(pachPacket, nSize);

	uint8 rating = data.ReadUInt8();
	if (rating > 5) {
		AddDebugLogLineN(logClient,
			wxString("Invalid Rating for file '")
				<< m_clientFilename << "' received: " << rating);
		m_iRating = 0;
	} else {
		m_iRating = rating;
		AddDebugLogLineN(logClient,
			wxString("Rating for file '") << m_clientFilename << "' received: " << m_iRating);
	}

	// The comment is unicoded, with a uint32 len and safe read (it will not break if the string
	// size is smaller than the advertised len). Truncated to MAXFILECOMMENTLEN.
	m_strComment =
		data.ReadString((GetUnicodeSupport() != utf8strNone), 4 /* bytes (it's a uint32)*/, true)
			.Left(MAXFILECOMMENTLEN);

	AddDebugLogLineN(logClient,
		wxString("Description for file '") << m_clientFilename << "' received: " << m_strComment);

	// Update file rating
	m_reqfile->UpdateFileRatingCommentAvail();
}

void CUpDownClient::ClearDownloadBlockRequests()
{
	m_writeBufferBlocked = false;
	{
		std::list<Requested_Block_Struct *>::iterator it = m_DownloadBlocks_list.begin();
		for (; it != m_DownloadBlocks_list.end(); ++it) {
			Requested_Block_Struct *cur_block = *it;

			if (m_reqfile) {
				m_reqfile->RemoveBlockFromList(cur_block->StartOffset, cur_block->EndOffset);
			}

			delete cur_block;
		}

		m_DownloadBlocks_list.clear();
	}

	{
		std::list<Pending_Block_Struct *>::iterator it = m_PendingBlocks_list.begin();
		for (; it != m_PendingBlocks_list.end(); ++it) {
			Pending_Block_Struct *pending = *it;

			if (m_reqfile) {
				m_reqfile->RemoveBlockFromList(
					pending->block->StartOffset, pending->block->EndOffset);
			}

			delete pending->block;
			// Not always allocated
			if (pending->zStream) {
				inflateEnd(pending->zStream);
				delete pending->zStream;
			}

			delete pending;
		}

		m_PendingBlocks_list.clear();
	}
}

bool CUpDownClient::Disconnected(const wxString &strReason, bool bFromSocket)
{
	// wxASSERT(theApp->clientlist->IsValidClient(this));

	if (m_nUploadState == US_ONUPLOADQUEUE || m_nUploadState == US_CONNECTING) {
		FailUploadCallbackInFlight();
	} else {
		ClearUploadCallbackInFlight();
	}
	if (HasBeenDeleted()) {
		AddDebugLogLineN(logClient,
			"Disconnected() called for already deleted client on ip " +
				Uint32toStringIP(GetConnectIP()));
		return false;
	}

#ifdef ENABLE_IPV6
	m_pendingIPv6Change = false;
	m_ipv6ChangeHelloComplete = false;
#endif

	const SContactEnded ended = CloseContact(m_contact);
	if (ended.directCallbackAwaited) {
		theApp->clientlist->RemoveDirectCallback(this);
		theApp->clientlist->AddDeadSource(this);
		AddDebugLogLineN(logClient,
			"Direct callback failed to client on ip " + Uint32toStringIP(GetConnectIP()));
	}
	if (ended.serverCallbackPending) {
		theApp->clientlist->RemoveServerCallbacks(this);
#ifdef ENABLE_IPV6
		m_ipv6CallbackPending = false;
#endif
	}

	if (GetKadState() == KS_QUEUED_FWCHECK_UDP || GetKadState() == KS_CONNECTING_FWCHECK_UDP) {
		Kademlia::CUDPFirewallTester::SetUDPFWCheckResult(false,
			true,
			wxUINT32_SWAP_ALWAYS(GetConnectIP()),
			0); // inform the tester that this test was cancelled
	} else if (GetKadState() == KS_FWCHECK_UDP) {
		Kademlia::CUDPFirewallTester::SetUDPFWCheckResult(false,
			false,
			wxUINT32_SWAP_ALWAYS(GetConnectIP()),
			0); // inform the tester that this test has failed
	} else if (GetKadState() == KS_CONNECTED_BUDDY) {
		theApp->clientlist->LogBuddyDisconnect(this, strReason);
	}

	// Local filtering, settings refusals and cleanup do not mark the IP as failed.
	// An advertised IPv6 dial did not try GetConnectIP(); leave IPv4 fallback eligible.
	if (GetKadState() == KS_CONNECTING_BUDDY && bFromSocket && !m_dialingIPv6) {
		theApp->clientlist->RecordBuddyFailure(GetConnectIP());
	}

	// If this is a KAD client object, just delete it!
	SetKadState(KS_NONE);

	// Logged below: the cleanup that follows changes it, and an active upload would read as US_NONE.
	const uint8 uploadStateOnEntry = m_nUploadState;

	if (GetUploadState() == US_UPLOADING) {
		// sets US_NONE
		theApp->uploadqueue->RemoveFromUploadQueue(this, strReason);
	}

	// An advertised IPv6 supplements the address a peer is known by rather than replacing it.
	// Remember a failed advertised target so later attempts use that address. ConnectionEstablished()
	// clears m_dialingIPv6 once the hellos are through, so it still being set means this dial never
	// got that far.
	const bool failedAdvertisedIPv6 =
		IsUnansweredAdvertisedDial(m_dialingIPv6, m_dialledIPv6Address, GetConnectAddress());
#ifdef ENABLE_IPV6
	if (m_dialingIPv6) {
		theStats::AddIPv6Event(EIPv6Event::DialUnanswered);
	}
#endif
	if (failedAdvertisedIPv6) {
		m_unansweredIPv6Address = m_dialledIPv6Address;
	} else if (m_dialingIPv6) {
		m_unansweredNativeIPv6 = m_dialledIPv6Address;
	}
	if (m_dialingIPv6 && GetUploadState() == US_CONNECTING) {
		theApp->uploadqueue->RequeueUnreachable(this);
	}

	if (GetDownloadState() == DS_DOWNLOADING) {
		SetDownloadState(DS_ONQUEUE);
	} else {
		// ensure that all possible block requests are removed from the partfile
		ClearDownloadBlockRequests();

		if (GetDownloadState() == DS_CONNECTED) {
			// successfully connected, but probably didn't respond to our filerequest
			theApp->clientlist->AddDeadSource(this);
			theApp->downloadqueue->RemoveSource(this);
		}
	}

	// we had still an AICH request pending, handle it
	if (IsAICHReqPending()) {
		m_fAICHRequested = FALSE;
		CAICHHashSet::ClientAICHRequestFailed(this);
	}

	// The remote client does not have to answer with OP_HASHSETANSWER *immediately* after we
	// sent OP_HASHSETREQUEST. A (buggy) remote client may send us another OP_FILESTATUS, which
	// would change the DL-state to DS_ONQUEUE.
	if (((GetDownloadState() == DS_REQHASHSET) || m_fHashsetRequesting) && (m_reqfile)) {
		m_reqfile->SetHashSetNeeded(true);
	}

	SourceItemType source_type = UNAVAILABLE_SOURCE;
	SourceItemType peer_type = UNAVAILABLE_SOURCE;

	// A source is given up only once every route it offers has failed.
	bool restoredChainStart = false;
	// A Kad callback to the same buddy IP waits out eMule's flood interval as "Waiting to ask".
	bool waitsForKadCallback = false;
	if (KeepForNextRoute(failedAdvertisedIPv6)) {
		waitsForKadCallback = !IsKadCallbackRetryDue(::GetTickCount64());
		SetDownloadState(waitsForKadCallback ? DS_NONE : DS_ONQUEUE);
		m_bReaskPending = true;
		// The source never got our request, so it is asked on the next tick, not at the next reask.
		ResetLastAskedTime();
	} else if (m_contact.route != ESourceRoute::None) {
		// Every route failed. A client that survives this, for an upload or a chat, starts its next
		// reask from its own route with every route untried, as it would on master.
		restoredChainStart = RestoreChainStart();
		ResetContactRoutes();
	}
	m_contact.route = ESourceRoute::None;

	// check if this client is needed in any way, if not delete it
	bool bDelete = true;
	switch (m_nUploadState) {
	case US_ONUPLOADQUEUE:
		bDelete = false;
		peer_type = AVAILABLE_SOURCE;
		break;
	};

	if (m_nDownloadState == DS_ONQUEUE || waitsForKadCallback) {
		source_type = A4AF_SOURCE; // Will be checked.
	}
	if (SourceRetryPolicy::KeepOnDisconnect(m_nDownloadState, m_reqfile != nullptr)) {
		bDelete = false;
	}

	switch (m_nUploadState) {
	case US_CONNECTING:
	case US_WAITCALLBACK:
	case US_ERROR:
		theApp->clientlist->AddDeadSource(this);
		bDelete = true;
	};

	switch (m_nDownloadState) {
	case DS_CONNECTING:
	case DS_WAITCALLBACK:
	case DS_ERROR:
	case DS_BANNED:
		theApp->clientlist->AddDeadSource(this);
		bDelete = true;
	};

	// A received CAPTCHA belongs to the connection that delivered it. A new
	// connection must start with a normal message, not a stale solution.
	if (GetChatCaptchaState() == CA_ACCEPTING || GetChatCaptchaState() == CA_CAPTCHARECV ||
		GetChatCaptchaState() == CA_SOLUTIONSENT) {
		m_nChatCaptchaState = CA_NONE;
	}

	// We keep chat partners in any case
	if (GetChatState() != MS_NONE) {
		bDelete = false;
		m_pendingMessage.Clear();
		SetChatState(ChatStateAfterFailedConnect(GetChatState()));
		Notify_ChatConnResult(false, GetChatPeer(), "");
	}

	m_dialingIPv6 = false;
	m_preserveIdentityOnHello = false;
	m_preparedDialAddress = CNetworkAddress::Absent();
	m_dialledIPv6Address = CNetworkAddress::Absent();

	// Delete socket
	if (!bFromSocket && m_socket) {
		wxASSERT(theApp->listensocket->IsValidSocket(m_socket));
		m_socket->Safe_Delete();
	}

	SetSocket(NULL);

	theApp->browsemanager->Fail(this);

	if (bDelete) {
		if (m_Friend) {
			// Remove the friend linkage
			m_Friend->UnLinkClient(); // this notifies
		}
	} else {
		Notify_SharedCtrlRefreshClient(ECID(), peer_type);
		Notify_SourceCtrlUpdateSource(ECID(), source_type);

		m_fHashsetRequesting = 0;
		SetSentCancelTransfer(0);
		m_bHelloAnswerPending = false;
		m_fSentOutOfPartReqs = 0;
		if (restoredChainStart) {
			AddDebugLogLineN(logClient,
				CFormat("Every route to source %s failed, back to its own route for the next "
					"reask: ID %u, address %s") %
					GetUserHash().Encode() % GetUserIDHybrid() %
					GetUserAddress().ToWxString());
		}
	}
	AddDebugLogLineN(logClient,
		CFormat("--- %s client D:%d U:%d \"%s\"; Reason was %s") %
			(bDelete ? "Deleted" : "Disconnected") % m_nDownloadState % uploadStateOnEntry %
			GetClientFullInfo() % strReason);

	return bDelete;
}

void CUpDownClient::QuicDialFailed()
{
#ifdef AMULE_NAT_TRAVERSAL
	// A hello on another stream ended the dial (EndNatTDialOnHello()). A refused hand-off means
	// that stream still holds this client.
	if (HasBeenDeleted() || !(IsRendezvousDial() || IsNatCallbackDial()) ||
		(m_socket != nullptr && m_socket->IsOk())) {
		return;
	}
	// Temporary clients created for server-vouched LowID rendezvous have no TCP fallback: the dial
	// goes on over uTP if that is still untried, or ends.
#ifdef AMULE_QUIC_TRANSPORT
	m_natTQuicTried = true;
#endif
	if (!TryNatTDial()) {
		EndNatTDial("NAT-T dial failed over every transport");
	}
#endif
}

// The returned bool is not whether TryToConnect succeeded: false means the client was
// deleted, true means it was not.
bool CUpDownClient::TryToConnect(bool bIgnoreMaxCon)
{
	const EContactResult result = TryToContact(bIgnoreMaxCon);
	// Exactly what this returned before the outcomes were named: false where
	// the caller must stop touching the client, true otherwise.
	return result != EContactResult::ClientDeleted && result != EContactResult::ConnectNotStarted;
}

#ifdef ENABLE_IPV6
namespace
{
//! An IPv6 host on our own network. IPv6 LAN hosts have global addresses, so "Filter LAN IPs"
//! needs our own prefixes to keep a peer, Kad or a server from pointing a dial there.
bool IsOwnNetworkIPv6(const CNetworkAddress &address)
{
	CPublicIPv6Corroboration::Address bytes{};
	return thePrefs::FilterLanIPs() && !address.IsIPv4Mapped() && address.ToIPv6Bytes(bytes.data()) &&
	       ObservedPublicIPv6().IsOnLocalNetwork(bytes);
}
} // namespace
#endif

CNetworkAddress CUpDownClient::GetDialAddress() const
{
	if (m_preparedDialAddress.IsPresent()) {
		return m_preparedDialAddress;
	}
#ifdef ENABLE_IPV6
	const CNetworkAddress peerIPv6 =
		m_hasModIPv6 ? CNetworkAddress::FromIPv6Bytes(m_modIPv6) : CNetworkAddress::Absent();
	return PromotePeerIPv6ForDial(GetConnectAddress(),
		peerIPv6,
		m_unansweredIPv6Address,
		AddressFamilyPolicy::Configured() == AddressFamilyPolicy::Families::DualStack,
		SelectedLocalIPv6().value_or(CNetworkAddress::Absent()),
		thePrefs::GetProxyData()->m_proxyEnable,
		IsOwnNetworkIPv6(peerIPv6));
#else
	return GetConnectAddress();
#endif
}

CNetworkAddress CUpDownClient::ContactAddress() const
{
	// A prepared target is the one this attempt will really dial, so filter and ban checks must
	// see it rather than the identity retained for protocol bookkeeping.
	if (m_preparedDialAddress.IsPresent()) {
		return m_preparedDialAddress;
	}
	return PeerAddressing::ContactCheckAddress(
		GetUserAddress(), GetDialAddress(), HasLowID(), wxUINT32_SWAP_ALWAYS(m_nUserIDHybrid));
}

static EncryptionRequirement::DialFacts OurDialFacts()
{
	EncryptionRequirement::DialFacts facts;
	facts.weSupport = thePrefs::IsClientCryptLayerSupported();
	facts.weRequire = thePrefs::IsClientCryptLayerRequired();
	facts.weRequireStrict = thePrefs::IsClientCryptLayerRequiredStrict();
	return facts;
}

bool CUpDownClient::CryptSettingsForbidDial() const
{
	EncryptionRequirement::DialFacts facts = OurDialFacts();
	facts.peerSupports = SupportsCryptLayer();
	facts.peerRequires = RequiresCryptLayer();
	facts.isUdpFirewallCheck =
		GetKadState() == KS_QUEUED_FWCHECK_UDP || GetKadState() == KS_CONNECTING_FWCHECK_UDP;
	return EncryptionRequirement::CryptSettingsForbidDial(facts);
}

bool CUpDownClient::CryptSettingsForbidDial(uint8_t connectOptions)
{
	return EncryptionRequirement::CryptSettingsForbidDial(
		EncryptionRequirement::WithPeerConnectOptions(OurDialFacts(), connectOptions));
}

bool CUpDownClient::CryptSettingsRuleOutSource() const
{
	EncryptionRequirement::DialFacts facts = OurDialFacts();
	facts.peerSupports = SupportsCryptLayer();
	facts.peerRequires = RequiresCryptLayer();
	return EncryptionRequirement::SourceCryptRulesOut(
		facts, HasValidHash(), AwaitsCryptFromCrossServerAnswer());
}

bool CUpDownClient::AwaitsCryptFromCrossServerAnswer() const
{
#ifdef ENABLE_NAT_TRAVERSAL
	// A missing key is recovered, and the request goes once it exists, as without "require".
	bool awaitsKey = false;
	return CryptOptionsUnknown() && (ForeignNatCallbackServer(&awaitsKey) != nullptr || awaitsKey);
#else
	return false;
#endif
}

bool CUpDownClient::IsRedialAllowed() const
{
	// Every refusal CheckContactPreconditions() makes, asked without acting on the
	// answer: a redial happens where that function never runs, so anything it would
	// have caught has to be caught here instead.
	if (CryptSettingsForbidDial()) {
		return false;
	}
	const CNetworkAddress contactAddress = ContactAddress();
	if (!PeerAddressing::CanCheckContactAddress(contactAddress)) {
		return false;
	}
	if (contactAddress.IsAbsent()) {
		// The contact path tolerates absence, because a LowID peer is reached
		// through a server or a buddy rather than dialled. A redial has no such
		// route: Connect() would aim at the zero address.
		return false;
	}
#ifdef ENABLE_IPV6
	if (IsOwnNetworkIPv6(contactAddress)) {
		return false;
	}
#endif
	return !theApp->ipfilter->IsFiltered(contactAddress) &&
	       !theApp->clientlist->IsBannedClient(contactAddress) && ContactRoute() != EContactRoute::Refuse;
}

SContactFacts CUpDownClient::ContactFactsFor(const CNetworkAddress &address) const
{
	SContactFacts facts;
	facts.contactAddress = address;
	facts.socketConnected = IsConnected();
#ifdef ENABLE_IPV6
	facts.ipv6Built = true;
#endif
	facts.familyPermitted = AddressFamilyPolicy::Permits(facts.contactAddress);
	facts.proxyEnabled = thePrefs::GetProxyData()->m_proxyEnable;
	return facts;
}

EContactRoute CUpDownClient::ContactRoute() const
{
	return DecideContactRoute(ContactFactsFor(ContactAddress()));
}

bool CUpDownClient::IsCallableIPv6Contact() const
{
	// Asked of the target TryToContact() will freeze and dial. ContactAddress() is the IPv4 identity
	// for a greeted LowID, which would hide an advertised IPv6 behind a callback that is not needed.
	const CNetworkAddress target = GetDialAddress();
	return !IPv6DialFailedThisRound() && target != m_unansweredNativeIPv6 &&
	       IsDialableWithoutCallback(ContactFactsFor(target), m_unansweredIPv6Address);
}

// Re-check the standing reasons to refuse this peer, disconnecting it on a hit:
// incompatible obfuscation settings, a filtered IP, a banned IP. Returns Contacting when
// the peer is clean -- "carry on" rather than "we sent something" -- and ClientDeleted or
// Declined otherwise.
//
// Extracted so it can run on both routes to a peer: TryToContact, which is about to open a
// connection, and the already-connected browse path, which is not. All three checks are
// settings-derived and every one of those settings is changeable while a connection is
// open, so a peer admitted before the filter list grew, or before "require obfuscation" was
// switched on, keeps its socket. The max-sockets check is NOT here on purpose: it governs
// opening a new socket, which a peer we are already connected to does not need.
//
// Keeping the Disconnected / Safe_Delete handling in one place matters more than the two
// call sites: it can delete `this`.
EContactResult CUpDownClient::CheckContactPreconditions()
{
	// A source whose crypt options only a cross-server answer brings is not dialled here: that
	// answer's dial is keyed with its hash and crypt options. A redial stays refused.
	if (CryptSettingsForbidDial() && !AwaitsCryptFromCrossServerAnswer()) {
		if (Disconnected("CryptLayer-Settings (Obfuscation) incompatible")) {
			Safe_Delete();
			return EContactResult::ClientDeleted;
		}
		return EContactResult::Declined;
	}

	const CNetworkAddress contactAddress = ContactAddress();
	if (!PeerAddressing::CanCheckContactAddress(contactAddress)) {
		if (Disconnected("Contact security checks unavailable")) {
			Safe_Delete();
			return EContactResult::ClientDeleted;
		}
		return EContactResult::Declined;
	}
	if (contactAddress.IsAbsent()) {
		return EContactResult::Contacting;
	}
	// Although all received IPs (server sources, source exchange) and all incoming connection
	// attempts are filtered, outgoing connection attempts have to be filtered here too, because
	// the ip filter list may have been updated since.
	const std::vector<CNetworkAddress> checkedAddresses =
		ContactSecurityAddresses(contactAddress, GetConnectAddress());
#ifdef ENABLE_IPV6
	// Only before a dial: like "Filter LAN IPs" for IPv4, this governs where we connect, not a
	// socket that is already open.
	if (!IsConnected()) {
		for (const CNetworkAddress &address : checkedAddresses) {
			if (IsOwnNetworkIPv6(address)) {
				AddDebugLogLineN(logClient,
					"Refused to connect to " + address.ToWxString() +
						": it is on our own network");
				if (Disconnected("IPv6 address on our own network")) {
					Safe_Delete();
					return EContactResult::ClientDeleted;
				}
				return EContactResult::Declined;
			}
		}
	}
#endif
	for (const CNetworkAddress &address : checkedAddresses) {
		if (theApp->ipfilter->IsFiltered(address)) {
			AddDebugLogLineN(
				logIPFilter, "Filtered ip " + address.ToWxString() + " on TryToConnect");
			if (Disconnected("IPFilter")) {
				Safe_Delete();
				return EContactResult::ClientDeleted;
			}
			return EContactResult::Declined;
		}
	}

	// for safety: check again whether that IP is banned
	for (const CNetworkAddress &address : checkedAddresses) {
		if (theApp->clientlist->IsBannedClient(address)) {
			AddDebugLogLineN(
				logClient, "Refused to connect to banned client " + address.ToWxString());
			if (Disconnected("Banned IP")) {
				Safe_Delete();
				return EContactResult::ClientDeleted;
			}
			return EContactResult::Declined;
		}
	}
	if (ContactRoute() == EContactRoute::Refuse) {
		if (Disconnected("Outbound IPv6 connections unavailable")) {
			Safe_Delete();
			return EContactResult::ClientDeleted;
		}
		return EContactResult::Declined;
	}
	return EContactResult::Contacting;
}

#ifdef ENABLE_NAT_TRAVERSAL
namespace
{
struct NatCallbackRoute
{
	CServer *server = nullptr;
	// The server UDP fields are updated on the server-list entry, not on cur_server's snapshot.
	CServer *serverListEntry = nullptr;
	NatCallback::CallbackRequestFacts facts;
};

std::optional<NatCallbackRoute> BuildNatCallbackRoute(const CUpDownClient &client, uint32 targetId)
{
	if (theApp->serverconnect == nullptr || theApp->clientudp == nullptr) {
		return std::nullopt;
	}
	NatCallbackRoute route;
	route.server = theApp->serverconnect->GetCurrentServer();
	if (route.server == nullptr) {
		return std::nullopt;
	}
	route.serverListEntry =
		theApp->serverlist->GetServerByAddress(route.server->GetAddress(), route.server->GetPort());
	if (route.serverListEntry == nullptr) {
		return std::nullopt;
	}
	route.facts = { theApp->serverconnect->GetClientID(),
		targetId,
		theApp->serverconnect->IsLocalServer(client.GetServerIP(), client.GetServerPort()),
		route.server->IsNatCallbackActive(),
		thePrefs::IsServerCryptLayerUDPEnabled(),
		route.serverListEntry->GetServerKeyUDP(),
		route.serverListEntry->SupportsObfuscationUDP(),
		AwaitsFirstServerStatus(route.serverListEntry->IsUDPStatusKnown(),
			route.serverListEntry->GetLastPingedTime(),
			route.serverListEntry->GetRealLastPingedTime(),
			time(nullptr)) };
	return route;
}
} // namespace

bool CUpDownClient::TrySendKadBuddyRendezvous()
{
#ifdef AMULE_NAT_TRAVERSAL
	if (m_reqfile == nullptr || !HasLowID() || !HasValidHash() || !HasValidBuddyID() ||
		GetBuddyIP() == 0 || GetBuddyPort() == 0 || GetKadSourceIP() == 0 || GetKadPort() == 0 ||
		GetUserPort() == 0 || !Kademlia::CKademlia::IsConnected() || theApp->clientudp == nullptr ||
		theApp->clientudp->ServedNatTTransports() == 0) {
		return false;
	}
	NatRendezvous::SKadRendezvousTarget target{
		GetKadSourceIP(), GetKadPort(), {}, GetBuddyIP(), GetBuddyPort(), GetUserPort()
	};
	std::copy_n(GetUserHash().GetHash(), target.hash.size(), target.hash.begin());
	// A buddy compares the first 16 bytes with the stored ToByteArray() form, as eMule's requester
	// and our plain reask send it. Not m_bBuddyIdUseAmuleLayout: every source that speaks the
	// rendezvous publishes the eMule layout, and an unanswered callback can leave the flag set.
	std::copy_n(GetBuddyID(), target.buddyID.size(), target.buddyID.begin());
	std::copy_n(m_reqfile->GetFileHash().GetHash(), target.fileHash.size(), target.fileHash.begin());
	target.cryptOptions = GetCryptOptions();
	for (const NatRendezvous::SKadEndpoint &former : m_formerKadEndpoints) {
		if (!target.Names(former.ip, former.port)) {
			target.former.push_back(former);
		}
	}
	return theApp->clientudp->StartKadRendezvous(target);
#else
	return false;
#endif
}

bool CUpDownClient::TrySendDirectNatTRequest()
{
#ifdef AMULE_NAT_TRAVERSAL
	if (m_reqfile == nullptr || !HasLowID() || !HasValidHash() || !SupportsDirectUDPCallback() ||
		GetBuddyIP() != 0 || GetConnectIP() == 0 || GetKadPort() == 0 || GetUserPort() == 0 ||
		thePrefs::GetEffectiveUDPPort() == 0 || !Kademlia::CKademlia::IsConnected() ||
		theApp->clientudp == nullptr) {
		return false;
	}
	const uint8_t shared = DirectNatT::SharedDirectTransports(
		GetDeclaredNatTTransports(), theApp->clientudp->ServedNatTTransports());
	if (shared == 0) {
		return false;
	}
	NatRendezvous::SKadRendezvousTarget target{ GetConnectIP(), GetKadPort(), {}, 0, 0, GetUserPort() };
	std::copy_n(GetUserHash().GetHash(), target.hash.size(), target.hash.begin());
	target.direct = true;
	target.sharedTransports = shared;
	target.obfuscate = ShouldReceiveCryptUDPPackets();
	target.cryptOptions = GetCryptOptions();
	for (const NatRendezvous::SKadEndpoint &former : m_formerKadEndpoints) {
		if (!target.Names(former.ip, former.port)) {
			target.former.push_back(former);
		}
	}
	return theApp->clientudp->StartKadRendezvous(target);
#else
	return false;
#endif
}

bool CUpDownClient::TrySendNatCallbackRequest()
{
	const NatCallback::ERequestSend sent =
		SendNatCallbackRequest(GetUserIDHybrid(), NatCallback::kNatCallbackReverseReserve);
	// RetryLowIdHolePunchRequest() sends a held-back request with the next free slot.
	m_contact.natCallbackHeldBack = sent == NatCallback::ERequestSend::Paced;
#ifdef AMULE_NAT_TRAVERSAL
	m_contact.natCallbackAwaitsServerKey = false;
	if (sent != NatCallback::ERequestSend::Sent) {
		if (sent == NatCallback::ERequestSend::NotSent) {
			m_contact.natCallbackAwaitsServerKey = AwaitServerKeyForNatCallback();
		}
		return false;
	}
	// The source's target dials us: the attempt is the request, its success that source's hello.
	theStats::AddNatCallbackAttempt();
	m_contact.natCallbackRequest.NoteSent(::GetTickCount64());
	theApp->clientudp->NoteNatCallbackRequested(GetUserIDHybrid());
#endif
	return sent == NatCallback::ERequestSend::Sent;
}

NatCallback::ERequestSend CUpDownClient::SendNatCallbackRequest(uint32 targetId, std::uint32_t keep) const
{
	const std::optional<NatCallbackRoute> route = BuildNatCallbackRoute(*this, targetId);
	if (!route || !NatCallback::ShouldRequestNatCallback(route->facts)) {
		return NatCallback::ERequestSend::NotSent;
	}
	if (!theApp->serverconnect->NatCallbackRequestPacer().TryTake(::GetTickCount64(), keep)) {
		return NatCallback::ERequestSend::Paced;
	}
	CServer *server = route->server;
	CServer *serverListEntry = route->serverListEntry;

	const NatCallback::CallbackRequest request{ targetId, theApp->serverconnect->GetClientID() };
	const std::array<std::uint8_t, 8> payload = NatCallback::BuildCallbackRequest(request);
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST);

	AddDebugLogLineN(logClientUDP,
		CFormat("Client UDP socket: OP_NAT_CALLBACKREQUEST for source %u to %s") % targetId %
			Uint32_16toStringIP_Port(server->GetIP(), serverListEntry->GetObfuscationPortUDP()));
	theStats::AddUpOverheadOther(theApp->clientudp->SendServerWayObfuscated(packet,
		server->GetIP(),
		serverListEntry->GetObfuscationPortUDP(),
		serverListEntry->GetServerKeyUDP()));
	theApp->clientudp->AwaitNatCallbackDial();
	return NatCallback::ERequestSend::Sent;
}

namespace
{
// Asked before a retry, so a request the pacer holds back looks no server up until a slot frees.
bool NatCallbackRequestSlotReady(uint64 now, std::uint32_t keep)
{
	CServerConnect *connect = theApp->serverconnect;
	return connect != nullptr && connect->NatCallbackRequestPacer().Ready(now, keep);
}

NatServerHolePunch::RequestFacts BuildLowIdHolePunchRequestFacts(const CUpDownClient &client)
{
	NatServerHolePunch::RequestFacts facts;
	if (theApp->serverconnect == nullptr) {
		return facts;
	}
	CServer *server = theApp->serverconnect->GetCurrentServer();
	if (server == nullptr) {
		return facts;
	}
	facts.ourId = theApp->serverconnect->GetClientID();
	facts.sourceId = client.GetUserIDHybrid();
	facts.sameServer = theApp->serverconnect->IsLocalServer(client.GetServerIP(), client.GetServerPort());
	facts.serverAnnouncesHolePunch = server->SupportsLowIdHolePunch();
	facts.ourUdpPort = thePrefs::GetEffectiveUDPPort();
#ifdef AMULE_NAT_TRAVERSAL
	facts.canDial = true;
#endif
	return facts;
}
} // namespace

bool CUpDownClient::TrySendLowIdHolePunchRequest()
{
	const NatServerHolePunch::RequestFacts facts = BuildLowIdHolePunchRequestFacts(*this);
	if (!NatServerHolePunch::ShouldRequestLowIdHolePunch(facts)) {
		return false;
	}
	const uint64 now = ::GetTickCount64();
	if (!theApp->serverconnect->LowIdHolePunchPendingRequests().CanSend(GetUserIDHybrid(), now)) {
		return false;
	}
	// The 0x61 that answers it skips the shared action budget, so our requests spend their own. A
	// request held back here is sent again by RetryLowIdHolePunchRequest().
	NatPunch::ActionRateLimiter &requests = theApp->serverconnect->LowIdHolePunchRequestLimiter();
	const bool admitted = requests.Admit(now);
	if (const std::optional<std::uint32_t> held =
			admitted ? requests.TakeHeldRefusals(now) : requests.TakeRefusalReport(now)) {
		if (admitted) {
			AddDebugLogLineN(logServer,
				CFormat("Server: %u tries of OP_LOWID_HOLEPUNCH_REQUEST held back since "
					"the last line, at %u a minute") %
					*held %
					static_cast<unsigned>(NatServerHolePunch::kMaxRequestsPerWindow));
		} else {
			AddDebugLogLineN(logServer,
				CFormat("Server: OP_LOWID_HOLEPUNCH_REQUEST for source %u held back, "
					"our %u a minute spent (%u tries since the last line)") %
					GetUserIDHybrid() %
					static_cast<unsigned>(NatServerHolePunch::kMaxRequestsPerWindow) %
					*held);
		}
	}
	if (!admitted) {
		return false;
	}

	const NatServerHolePunch::Request request{ GetUserIDHybrid(), facts.ourUdpPort };
	const std::array<std::uint8_t, 6> payload = NatServerHolePunch::BuildRequest(request);
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, NatServerTcp::OP_LOWID_HOLEPUNCH_REQUEST);

	AddDebugLogLineN(
		logServer, CFormat("Server: OP_LOWID_HOLEPUNCH_REQUEST for source %u") % GetUserIDHybrid());
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	theApp->serverconnect->SendPacket(packet);
	theApp->serverconnect->LowIdHolePunchPendingRequests().OnSent(GetUserIDHybrid(), ::GetTickCount64());
	m_contact.holePunchFallback.OnPunchSent(::GetTickCount64());
	// With the wake keepalive one 0x9F goes with each 0x60, so the 0x61 carries our current port.
	if (theApp->serverconnect->IsWakeKeepaliveActive()) {
		// The IPv6 copy goes with the regular keepalive only; the server's IPv6 slot lasts 600 s.
		theApp->serverconnect->TrySendLowIdHolePunchKeepalive(false);
	}
	return true;
}

CServer *CUpDownClient::ForeignNatCallbackServer(bool *awaitsKey) const
{
	if (awaitsKey != nullptr) {
		*awaitsKey = false;
	}
#ifndef AMULE_NAT_TRAVERSAL
	return nullptr;
#else
	// No session of ours is needed: the server answers the address the request came from.
	CServerConnect *connect = theApp->serverconnect;
	if (connect == nullptr || theApp->clientudp == nullptr) {
		return nullptr;
	}
	bool keyMissing = false;
	CServer *server = connect->ForeignCallbackServer(GetServerIP(), GetServerPort(), &keyMissing);
	NatCallback::ForeignRequestFacts facts;
	facts.sourceId = GetUserIDHybrid();
	facts.sourceServerIsOurs = connect->IsLocalServer(GetServerIP(), GetServerPort());
	facts.serverTakesForeignCallback = server != nullptr || keyMissing;
	facts.ourUdpPort = thePrefs::GetEffectiveUDPPort();
	facts.weSupportCryptLayer = thePrefs::IsClientCryptLayerSupported();
	facts.weRequireCryptLayer = thePrefs::IsClientCryptLayerRequired();
	facts.sourceSupportsCryptLayer = SupportsCryptLayer();
	facts.sourceRequiresCryptLayer = RequiresCryptLayer();
	facts.sourceCryptUnknown = CryptOptionsUnknown();
	if (!NatCallback::ShouldRequestForeignCallback(facts)) {
		return nullptr;
	}
	if (awaitsKey != nullptr) {
		*awaitsKey = server == nullptr;
	}
	return server;
#endif
}

bool CUpDownClient::CryptOptionsUnknown() const
{
	return GetSourceFrom() == SF_REMOTE_SERVER && !HasValidHash();
}

#ifdef AMULE_NAT_TRAVERSAL
namespace
{
// Our CT_SERVER_FLAGS crypt bits, shifted down as the server encodes them.
uint8_t OurServerCryptBits()
{
	return static_cast<uint8_t>((thePrefs::IsClientCryptLayerSupported() ? 0x01 : 0) |
				    (thePrefs::IsClientCryptLayerRequested() ? 0x02 : 0) |
				    (thePrefs::IsClientCryptLayerRequired() ? 0x04 : 0));
}

std::optional<NatPunch::Hash> KnownHash(const CUpDownClient &client)
{
	if (!client.HasValidHash()) {
		return std::nullopt;
	}
	NatPunch::Hash hash{};
	std::copy_n(client.GetUserHash().GetHash(), hash.size(), hash.begin());
	return hash;
}
} // namespace
#endif

bool CUpDownClient::TrySendForeignNatCallbackRequest(unsigned maxTargets)
{
#ifndef AMULE_NAT_TRAVERSAL
	return false;
#else
	CServer *server = ForeignNatCallbackServer();
	if (server == nullptr) {
		return false;
	}
	if (!theApp->clientudp->SendForeignNatCallbackRequest(server,
		    GetUserIDHybrid(),
		    OurServerCryptBits(),
		    GetUserPort(),
		    KnownHash(*this),
		    maxTargets)) {
		return false;
	}
	// As a NAT callback request: the attempt is the request, its success this source's hello.
	theStats::AddNatCallbackAttempt();
	m_contact.natCallbackRequest.NoteSent(::GetTickCount64());
	return true;
#endif
}

#ifdef AMULE_NAT_IPV6_PUNCH
bool CUpDownClient::PrepareForeignNatCallbackIPv6() const
{
	CServer *server = ForeignNatCallbackServer();
	return server != nullptr && theApp->serverconnect->PrepareForeignCallbackIPv6(*server);
}

bool CUpDownClient::TrySendForeignNatCallbackRequestIPv6()
{
	const CServer *server = ForeignNatCallbackServer();
	if (server == nullptr ||
		!theApp->clientudp->SendForeignNatCallbackRequestIPv6(
			*server, GetUserIDHybrid(), OurServerCryptBits(), KnownHash(*this))) {
		return false;
	}
	theStats::AddNatCallbackAttempt();
	m_contact.natCallbackRequest.NoteSent(::GetTickCount64());
	return true;
}
#endif

#ifdef AMULE_NAT_TRAVERSAL
SLowToLowFacts CUpDownClient::LowToLowFacts(uint64 now) const
{
	SLowToLowFacts facts;
	facts.holePunchAllowed =
		NatServerHolePunch::ShouldRequestLowIdHolePunch(BuildLowIdHolePunchRequestFacts(*this));
	facts.holePunchSentThisRound = m_contact.holePunchSentThisRound;
	facts.foreignRetryDue = now >= m_contact.nextForeignRetry;
	facts.foreignIPv6Due = m_contact.nextForeignIPv6Try != 0 && now >= m_contact.nextForeignIPv6Try;
	facts.natCallbackHeldBack = m_contact.natCallbackHeldBack;
	facts.natCallbackAwaitsServerKey = m_contact.natCallbackAwaitsServerKey;
	facts.serverKeyCheckDue = now >= m_contact.nextServerKeyCheck;
	facts.fallbackDue = m_contact.holePunchFallback.IsDue(now);
	facts.punchRefused = m_contact.holePunchFallback.PunchRefused();
	facts.serverCallbackPending = m_contact.serverCallbackPending;
	facts.lastStep = m_contact.lastStep;
	facts.lastStepAgeMs = StepAgeMs(m_contact, now);
	return facts;
}

SLowToLowTryResult CUpDownClient::TryLowToLowStep(ELowToLowTry step, uint64 now, bool roundStart)
{
	SLowToLowTryResult result;
	switch (step) {
	case ELowToLowTry::ForeignNatCallback:
		// Asked again at most once per request timeout: each try looks the source's server up in
		// the list. A round's own request starts no such wait.
		if (!roundStart) {
			m_contact.nextForeignRetry = now + NatCallback::kForeignRequestTimeoutMs;
		}
		result.sent = TrySendForeignNatCallbackRequest();
#ifdef AMULE_NAT_IPV6_PUNCH
		if (result.sent) {
			// Asks for the server's key now, so the request over IPv6 finds it when it is due.
			PrepareForeignNatCallbackIPv6();
			m_contact.nextForeignIPv6Try = now + NatCallback::kForeignIPv6DelayMs;
		}
#endif
		break;
	case ELowToLowTry::ForeignNatCallbackIPv6:
#ifdef AMULE_NAT_IPV6_PUNCH
		// Done once it is out, or when the server takes none. Its description or its key may
		// still be on the way.
		m_contact.nextForeignIPv6Try = 0;
		if (PrepareForeignNatCallbackIPv6()) {
			result.sent = TrySendForeignNatCallbackRequestIPv6();
			if (!result.sent) {
				m_contact.nextForeignIPv6Try = now + NatCallback::kForeignIPv6RetryMs;
			}
		}
#endif
		break;
	case ELowToLowTry::ServerHolePunch:
		result.sent = TrySendLowIdHolePunchRequest();
		break;
	case ELowToLowTry::NatCallback:
		result.sent = TrySendNatCallbackRequest();
		break;
	case ELowToLowTry::NatCallbackHeldBack:
		// The step's answer window starts when the request goes out, not when it was held back.
		result.sent = NatCallbackRequestSlotReady(now, NatCallback::kNatCallbackReverseReserve) &&
			      TrySendNatCallbackRequest();
		break;
	case ELowToLowTry::NatCallbackAfterKey:
		m_contact.nextServerKeyCheck = now + NatCallback::kAwaitedServerKeyCheckMs;
		result.sent = RetryNatCallbackAwaitingServerKey();
		break;
	case ELowToLowTry::NatCallbackResend:
		result.sent = ResendNatCallbackRequest(now);
		break;
	case ELowToLowTry::KadBuddyRendezvous:
		result.sent = TrySendKadBuddyRendezvous();
		break;
	case ELowToLowTry::DirectNatT:
		result.sent = TrySendDirectNatTRequest();
		break;
	}
	result.natCallbackHeldBack = m_contact.natCallbackHeldBack;
	result.natCallbackAwaitsServerKey = m_contact.natCallbackAwaitsServerKey;
	return result;
}

void CUpDownClient::ApplyLowToLowPlan(const SLowToLowPlan &plan, uint64 now)
{
	if (::ApplyLowToLowPlan(m_contact, plan, now)) {
		AddDebugLogLineN(logClient,
			CFormat("Hole punch to source %u failed, trying the NAT callback") %
				GetUserIDHybrid());
	}
}

void CUpDownClient::RetryLowIdHolePunchRequest()
{
	if (GetDownloadState() != DS_LOWTOLOWIP) {
		return;
	}
	const uint64 now = ::GetTickCount64();
	ApplyLowToLowPlan(
		PlanLowToLowRetry(LowToLowFacts(now),
			[this, now](ELowToLowTry step) { return TryLowToLowStep(step, now, false); }),
		now);
}

bool CUpDownClient::IsLowToLowRoundDue(uint64 now) const
{
	// A step still awaited, such as a Kad rendezvous this round retried, gets its answer first.
	const bool stepAwaited = m_contact.lastStep != EContactRouteReport::None && !IsContactAttemptEnded();
	return SourceRetryPolicy::IsLowToLowRoundDue(stepAwaited,
		now,
		m_contact.lowToLowRoundStart,
		thePrefs::GetSourceReaskTime(),
		m_contact.lowToLowRounds);
}

void CUpDownClient::LowIdHolePunchRefused()
{
	// The same LowID on another server is another client.
	if (!theApp->serverconnect->IsLocalServer(GetServerIP(), GetServerPort())) {
		return;
	}
	// The 0x60 can be the upload side's: its callback stops holding an in-flight slot.
	if (m_uploadCallbackRoute == EContactRouteReport::ServerHolePunch) {
		FailUploadCallbackInFlight();
	}
	if (RefusePunch(m_contact, GetDownloadState() == DS_LOWTOLOWIP)) {
		RetryLowIdHolePunchRequest();
	}
}

bool CUpDownClient::AwaitServerKeyForNatCallback()
{
	const std::optional<NatCallbackRoute> route = BuildNatCallbackRoute(*this, GetUserIDHybrid());
	if (!route || !NatCallback::NatCallbackAwaitsServerKey(route->facts)) {
		return false;
	}
	theApp->serverlist->RecoverServerKeyUDP(route->serverListEntry);
	return true;
}

bool CUpDownClient::RetryNatCallbackAwaitingServerKey()
{
	if (AwaitServerKeyForNatCallback()) {
		return false;
	}
	// Every waiting source can send once the key arrives; the pacer holds back the ones over its
	// pace. The step's answer window starts when the request goes out, not when it was deferred.
	return TrySendNatCallbackRequest();
}

bool CUpDownClient::ResendNatCallbackRequest(uint64 now)
{
	// The reverse forward proves the request arrived, whether or not the dial it starts works.
	if (!m_contact.natCallbackRequest.ResendDue(now) || theApp->clientudp == nullptr ||
		!theApp->clientudp->AwaitsReverseNatCallback(GetUserIDHybrid()) ||
		!NatCallbackRequestSlotReady(now, NatCallback::kNatCallbackResendReserve)) {
		return false;
	}
	const NatCallback::ERequestSend sent =
		SendNatCallbackRequest(GetUserIDHybrid(), NatCallback::kNatCallbackResendReserve);
	if (sent == NatCallback::ERequestSend::Paced) {
		return false;
	}
	// Spent even when the copy cannot go out, so a source that cannot send stops trying.
	m_contact.natCallbackRequest.NoteResent(now);
	if (sent != NatCallback::ERequestSend::Sent) {
		return false;
	}
	// The same attempt, so not counted again; a reverse forward after the copy is still ours.
	theApp->clientudp->NoteNatCallbackRequested(GetUserIDHybrid());
	AddDebugLogLineN(logClient,
		CFormat("No answer to the NAT callback request for source %u: sent it again") %
			GetUserIDHybrid());
	return true;
}

static_assert(kNatStepAnswerWindowMs == NatPunch::kRendezvousOutcomeTtlMs,
	"a NAT-T step explains a connection for as long as its rendezvous does");
static_assert(NatCallback::kCallbackResendAfterMs * NatCallback::kMaxCallbackResends < kNatStepAnswerWindowMs,
	"every copy of a NAT callback request goes out within the step's answer window");
#endif
#endif

void CUpDownClient::StartLowToLowContact()
{
#ifdef ENABLE_NAT_TRAVERSAL
	// AskForDownload() and the IPv6 callback sent first both set m_dwLastAskedTime to this round's
	// ask. Copied, since the IPv6 retry from the wait moves it. RetryLowIdHolePunchRequest() sends
	// what the round holds back or loses.
	StartLowToLowRound(m_contact, m_dwLastAskedTime);
#ifdef AMULE_NAT_TRAVERSAL
	SLowToLowFacts facts;
	facts.holePunchAllowed =
		NatServerHolePunch::ShouldRequestLowIdHolePunch(BuildLowIdHolePunchRequestFacts(*this));
	const uint64 now = ::GetTickCount64();
	ApplyLowToLowPlan(
		PlanLowToLowRound(
			facts, [this, now](ELowToLowTry step) { return TryLowToLowStep(step, now, true); }),
		now);
#endif
#endif
	SetDownloadState(DS_LOWTOLOWIP);
}

bool CUpDownClient::LowToLowAnswerAwaited() const
{
#ifdef AMULE_NAT_TRAVERSAL
	return true;
#else
#ifdef ENABLE_IPV6
	// A late answer to our IPv6 callback.
	if (m_contact.lastStep == EContactRouteReport::ServerCallback &&
		StepAgeMs(m_contact, ::GetTickCount64()) < kNatStepAnswerWindowMs) {
		return true;
	}
#endif
	return false;
#endif
}

#ifdef ENABLE_IPV6
bool CUpDownClient::TrySendIPv6CallbackRequest(bool fromLowToLowWait)
{
	CServer *server =
		theApp->serverconnect != nullptr ? theApp->serverconnect->GetCurrentServer() : nullptr;
	if (server == nullptr) {
		return false;
	}
	SIPv6CallbackRequestFacts facts;
	facts.weAreLowID = theApp->serverconnect->IsLowID();
	facts.sourceLowID = HasLowID() && GetUserIDHybrid() != 0;
	facts.sourceOnOurServer = theApp->serverconnect->IsLocalServer(GetServerIP(), GetServerPort());
	facts.serverOffers = server->OffersIPv6Callback();
	facts.verdict = server->GetIPv6Verdict();
	const CServerSocket *socket = theApp->serverconnect->GetConnectedSocket();
	facts.sourceDeclined = socket != nullptr && socket->HasIPv6CallbackDeclined(m_nUserIDHybrid);
	facts.sourceIPv6OnOurNetwork =
		m_hasModIPv6 && IsOwnNetworkIPv6(CNetworkAddress::FromIPv6Bytes(m_modIPv6));
	if (!ShouldRequestIPv6Callback(facts)) {
		return false;
	}

	CMemFile data;
	data.WriteUInt32(m_nUserIDHybrid);
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_IPV6_CALLBACK_REQUEST);
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient,
		CFormat("Local Client: OP_IPV6_CALLBACK_REQUEST for source %u") % m_nUserIDHybrid);
	theApp->serverconnect->SendPacket(packet);

	const uint64 now = ::GetTickCount64();
	AwaitServerCallback(m_contact);
	m_ipv6CallbackPending = true;
	m_ipv6CallbackFromWait = fromLowToLowWait;
	m_nextIPv6CallbackTry = now + thePrefs::GetSourceReaskTime();
	// An ask: else the DS_WAITCALLBACK reask sends a retry from the wait a second time.
	m_dwLastAskedTime = now;
	theApp->clientlist->AddServerCallbackRequest(this, kIPv6CallbackAnswerMs);
	SetDownloadState(DS_WAITCALLBACK);
	NoteContactStep(EContactRouteReport::ServerCallback);
	return true;
}

bool CUpDownClient::RetryIPv6CallbackRequest()
{
	const uint64 now = ::GetTickCount64();
	const bool natStepOut = IsServerNatStep(m_contact.lastStep) || IsKadRequesterStep(m_contact.lastStep);
	if (GetUploadState() != US_CONNECTING &&
		IsIPv6CallbackRetryDue(now, m_nextIPv6CallbackTry, natStepOut, StepAgeMs(m_contact, now))) {
		return TrySendIPv6CallbackRequest(true);
	}
	return false;
}

void CUpDownClient::IPv6CallbackFailed(const wxString &why)
{
	theApp->clientlist->RemoveServerCallbacks(this);
	RefuseServerCallback(m_contact, false);
	m_ipv6CallbackPending = false;
	// A connected socket means the source reached us after all.
	if ((m_socket != nullptr && m_socket->IsConnected()) || GetDownloadState() != DS_WAITCALLBACK) {
		return;
	}
	AddDebugLogLineN(logClient,
		CFormat("IPv6 callback to source %u %s, going on LowID-to-LowID") % m_nUserIDHybrid % why);
	if (m_ipv6CallbackFromWait) {
		SetDownloadState(DS_LOWTOLOWIP);
#ifdef AMULE_NAT_TRAVERSAL
		// This retry then stands for the round's IPv6 step: the NAT-T steps follow, with no
		// second IPv6 request from the round's own TryToContact().
		if (IsLowToLowRoundDue(::GetTickCount64())) {
			StartLowToLowContact();
		}
#endif
	} else {
		StartLowToLowContact();
	}
}
#endif

void CUpDownClient::ServerCallbackExpired()
{
#ifdef ENABLE_IPV6
	if (m_ipv6CallbackPending) {
		IPv6CallbackFailed("unanswered");
	}
#endif
	// A classic request's placeholder socket ends its wait (CheckTimeOut()).
}

void CUpDownClient::SendClassicCallbackRequest()
{
	CMemFile data;
	// AFAICS, this id must be reversed to be sent to clients
	// But if I reverse it, we do a serve violation ;)
	data.WriteUInt32(m_nUserIDHybrid);
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_CALLBACKREQUEST);
	theStats::AddUpOverheadServer(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_CALLBACKREQUEST to " + GetFullIP());
	theApp->serverconnect->SendPacket(packet);
	AwaitServerCallback(m_contact);
	theApp->clientlist->AddServerCallbackRequest(this, CONNECTION_TIMEOUT);
}

bool CUpDownClient::ServerCallbackRefused([[maybe_unused]] std::uint8_t reason)
{
#ifdef ENABLE_IPV6
	if (m_ipv6CallbackPending) {
		if (ActOnIPv6CallbackRefusal(reason).retrySoon) {
			m_nextIPv6CallbackTry = ::GetTickCount64() + kIPv6CallbackRetryAfterRateLimitMs;
		}
		IPv6CallbackFailed(CFormat("refused (%s)") % ServerCallbackRefusalText(reason));
		return false;
	}
#endif
	return ServerCallbackRefused();
}

bool CUpDownClient::ServerCallbackRefused()
{
#ifdef ENABLE_IPV6
	if (m_ipv6CallbackPending) {
		IPv6CallbackFailed("refused");
		return false;
	}
#endif
	theApp->clientlist->RemoveServerCallbacks(this);
	const bool contactEnds = RefuseServerCallback(m_contact, GetDownloadState() == DS_WAITCALLBACK);
	if (m_uploadCallbackRoute == EContactRouteReport::ServerCallback) {
		FailUploadCallbackInFlight();
	}
	// A connected socket means the peer reached us after all; its own handling decides.
	if ((m_socket != nullptr && m_socket->IsConnected()) || !contactEnds) {
		return false;
	}
	return Disconnected("Server callback refused");
}

bool CUpDownClient::IsDirectCallbackPossible() const
{
	return ::IsDirectCallbackPossible(SourceRecord(), thePrefs::GetEffectiveUDPPort() != 0);
}

void CUpDownClient::SendDirectCallbackRequest()
{
	CMemFile data;
	data.WriteUInt16(thePrefs::GetPort());   // needs to know our port
	data.WriteHash(thePrefs::GetUserHash()); // and userhash
	// our connection settings
	data.WriteUInt8(Kademlia::CPrefs::GetMyConnectOptions(true, false));
	AddDebugLogLineN(logClientUDP,
		"Sending OP_DIRECTCALLBACKREQ to " + Uint32_16toStringIP_Port(GetConnectIP(), GetKadPort()));
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_DIRECTCALLBACKREQ);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	theApp->clientudp->SendPacket(packet,
		GetConnectIP(),
		GetKadPort(),
		ShouldReceiveCryptUDPPackets(),
		GetUserHash().GetHash(),
		false,
		0);
	NoteDirectCallbackRequest(m_contact, ::GetTickCount64());
}

SSourceRouteFacts CUpDownClient::SourceRouteFacts(bool callbackOnly) const
{
	SSourceContactContext context;
	context.ourUdpPort = thePrefs::GetEffectiveUDPPort() != 0;
	context.kadPointerEnabled = thePrefs::IsKadBuddyPointerEnabled();
	// Also asked from Disconnected(), which runs during shutdown.
	context.connectionsKnown = theApp->serverconnect != nullptr;
	if (context.connectionsKnown) {
		context.own = theApp->OwnConnections();
#ifdef ENABLE_NAT_TRAVERSAL
		// A server list lookup, needed only for a LowID. A server that lacks only its UDP key
		// takes the request once the key is recovered; until then the contact waits for reask.
		if (callbackOnly) {
			bool awaitsKey = false;
			context.foreignNatCallback =
				ForeignNatCallbackServer(&awaitsKey) != nullptr || awaitsKey;
		}
#endif
	} else {
		context.own.kadConnected = Kademlia::CKademlia::IsConnected();
	}
	return SourceRouteFactsOf(SourceRecord(), context, callbackOnly);
}

bool CUpDownClient::IsUploadKadBuddyCallbackPossible() const
{
	return HasLowID() && m_reqfile != nullptr && HasValidBuddyID() && GetBuddyIP() != 0 &&
	       GetBuddyPort() != 0 && Kademlia::CKademlia::IsConnected();
}

void CUpDownClient::SendKadBuddyCallbackRequest()
{
	uint8_t buddyIDToSend[16];
	if (m_bBuddyIdUseAmuleLayout) {
		Kademlia::ConvertBuddyIdLayout(GetBuddyID(), buddyIDToSend);
	} else {
		md4cpy(buddyIDToSend, GetBuddyID());
	}
	// Both sides wait on this: eMule's flood limit counts every request from our IP.
	m_kadCallbackSentTime = ::GetTickCount64();
	// A buddy without the extension rebuilds the callback without our crypt fields; the 0xAD
	// reask, which every buddy forwards as read, carries them past it. First, so it usually comes
	// before the OP_CALLBACK. The plain reask's buddy ID form, the stored one. A source behind a
	// buddy has its own IP in GetKadSourceIP() until its hello, as for the rendezvous.
	if (thePrefs::IsClientCryptLayerRequired() || RequiresCryptLayer()) {
		theApp->clientudp->SendKadCallbackCrypt(GetBuddyID(),
			GetBuddyIP(),
			GetBuddyPort(),
			m_reqfile->GetFileHash(),
			{ GetKadSourceIP(), GetIP() });
	}
	CMemFile bio(KadCallbackCrypt::kExtendedRequestSize);
	bio.WriteUInt128(Kademlia::CUInt128(buddyIDToSend));
	bio.WriteUInt128(Kademlia::CUInt128(m_reqfile->GetFileHash().GetHash()));
	bio.WriteUInt16(thePrefs::GetPort());
	// eMuleAI's hint slot, zero, then our crypt options and raw user hash.
	bio.WriteUInt32(0);
	bio.WriteUInt8(Kademlia::CPrefs::GetMyConnectOptions(true, false));
	bio.WriteHash(thePrefs::GetUserHash());
	CPacket *packet = new CPacket(bio, OP_KADEMLIAHEADER, KADEMLIA_CALLBACK_REQ);
	AddDebugLogLineN(logClientKadUDP,
		CFormat("KadCallbackReq (size=%i) to %s") % packet->GetPacketSize() %
			Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()));
	theStats::AddUpOverheadKad(packet->GetRealPacketSize());
	// The upload thread deletes the packet once sent, so nothing may read it after this.
	// eMule FIXME: We don't know which kadversion the buddy has, so we need to send unencrypted
	theApp->clientudp->SendPacket(packet, GetBuddyIP(), GetBuddyPort(), false, nullptr, true, 0);
}

bool CUpDownClient::StartKadBuddyCallback()
{
	if (GetBuddyIP() && GetBuddyPort()) {
		// One form per request: eMule's flood protection allows about one request per minute (#1835).
		m_bBuddyOtherLayoutTried = m_bBuddyOtherLayoutTried || m_bBuddyCallbackUnanswered;
		m_bBuddyIdUseAmuleLayout = Kademlia::NextBuddyIdUsesAmuleLayout(
			m_bBuddyIdUseAmuleLayout, m_bBuddyCallbackUnanswered);
		m_bBuddyCallbackUnanswered = true;
		m_kadCallbackRetryTime = 0;
		SendKadBuddyCallbackRequest();
	} else {
		AddLogLineN(_("Searching buddy for lowid connection"));
		// Create search to find buddy.
		Kademlia::CSearch *findSource = new Kademlia::CSearch;
		findSource->SetSearchTypes(Kademlia::CSearch::FINDSOURCE);
		findSource->SetTargetID(Kademlia::CUInt128(GetBuddyID()));
		findSource->AddFileID(Kademlia::CUInt128(m_reqfile->GetFileHash().GetHash()));
		// Kad runs one search per target. TryToContact() declines a second search for this buddy
		// first; this guard must not assert, as peer input names the buddy.
		if (!Kademlia::CSearchManager::StartSearch(findSource)) {
			AddDebugLogLineN(logKadBuddy,
				"Kad buddy search for source " + GetUserHash().Encode() +
					" not started: Kad already runs a search for that ID");
			return false;
		}
	}
	SetDownloadState(DS_WAITCALLBACKKAD);
	StartSourceRoute(ESourceRoute::KadBuddy);
	return true;
}

bool CUpDownClient::KeepForNextRoute(bool failedAdvertisedIPv6)
{
	const uint8 state = m_nDownloadState;
	if (state != DS_CONNECTING && state != DS_WAITCALLBACK && state != DS_WAITCALLBACKKAD) {
		return false;
	}
	// The next dial goes to the IPv4 identity (ContactDialPolicy.h).
	if (failedAdvertisedIPv6 && state == DS_CONNECTING) {
		return true;
	}
	if (m_contact.route == ESourceRoute::None || m_reqfile == nullptr) {
		return false;
	}
	if (m_contact.route == ESourceRoute::KadBuddy) {
		const uint32 askedIP = GetBuddyIP();
		// A record with the pointer route comes from a publisher that writes the buddy ID in one
		// layout only; its pointer is worth more than the other layout.
		const bool viaPointer = UsesKadPointerRoute();
		// A fallback buddy leaves the buddy route untried.
		bool askAgain = SwitchToBuddyCandidate();
		if (!askAgain && !viaPointer && GetBuddyIP() && GetBuddyPort() &&
			Kademlia::HasOtherBuddyIdLayoutLeft(
				m_bBuddyCallbackUnanswered, m_bBuddyOtherLayoutTried)) {
			AddDebugLogLineN(logKadBuddy,
				CFormat("Kad buddy %s of source %s did not pass on a callback, asking it "
					"again in the other buddy ID layout") %
					Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()) %
					GetUserHash().Encode());
			askAgain = true;
		}
		if (!askAgain && viaPointer && m_bBuddyCallbackUnanswered) {
			askAgain = TakeKadPointerRoute();
			// Its pointer may have moved on since: look it up again at the next reask.
			if (!askAgain && KeepForKadPointerRetry()) {
				return true;
			}
		}
		if (askAgain) {
			// The source waits to ask while eMule's flood interval runs out, not in the
			// callback socket. One waiting for its pointer lookup waits for that instead.
			if (!m_kadPointerWaiting && GetBuddyIP() != 0) {
				m_kadCallbackRetryTime = Kademlia::KadCallbackRetryTime(
					m_kadCallbackSentTime, GetBuddyIP() == askedIP);
			}
			return true;
		}
	}
	return KeepAfterRouteFailed();
}

bool CUpDownClient::KeepAfterRouteFailed()
{
	if ((m_contact.refreshedRoutes & SourceRouteBit(m_contact.route)) != 0) {
		m_contact.refreshedRoutes &= ~SourceRouteBit(m_contact.route);
		AddDebugLogLineN(logSourceRoutes,
			CFormat("Contact route %s to source %s failed on data our server has replaced, "
				"trying it again") %
				SourceRouteName(m_contact.route) % GetUserHash().Encode());
		return true;
	}
	m_contact.failedRoutes |= SourceRouteBit(m_contact.route);
	const ESourceRoute failedRoute = m_contact.route;
	const ESourceRoute next = NextSourceRouteNow();
	if (next != ESourceRoute::None) {
		theStats::AddSourceRouteEvent(ESourceRouteEvent::NextRoute);
		AddDebugLogLineN(logSourceRoutes,
			CFormat("Contact route %s to source %s failed, trying %s") %
				SourceRouteName(failedRoute) % GetUserHash().Encode() %
				SourceRouteName(next));
		return true;
	}
	const CNetworkAddress &user = GetUserAddress();
	SSourceFallbacks available;
	available.serverCandidate = m_serverCandidate.Present();
	available.lastResortIPv4 = m_lastResortIPv4.Present();
	available.lastResortIPv6 = m_lastResortIPv6.Present();
	available.nativeIPv6 = user.IsIPv6() && !user.IsIPv4Mapped();
	return UseFirstUsableFallback(available, [this, failedRoute](ESourceFallback fallback) {
		return UseSourceFallback(fallback, failedRoute);
	});
}

ESourceRoute CUpDownClient::NextSourceRouteNow() const
{
	// A LowID reached by its IPv6 moves on to its callback routes once that dial fails.
	const CNetworkAddress &user = GetUserAddress();
	const bool nativeIPv6 = user.IsIPv6() && !user.IsIPv4Mapped();
	const bool dialFailed = (m_contact.failedRoutes & SourceRouteBit(ESourceRoute::Dial)) != 0;
	return NextSourceRoute(SourceRouteFacts(HasLowID() && (!nativeIPv6 || dialFailed)));
}

bool CUpDownClient::UseSourceFallback(ESourceFallback fallback, ESourceRoute failedRoute)
{
	SStoredSourceRoute &slot = fallback == ESourceFallback::ServerCandidate  ? m_serverCandidate
				   : fallback == ESourceFallback::LastResortIPv4 ? m_lastResortIPv4
										 : m_lastResortIPv6;
	SaveChainStart();
	const SStoredSourceRoute route = slot;
	slot = SStoredSourceRoute();
	// Checked here rather than when stored: the filter counts only addresses we would dial.
	if (route.address.IsPresent() && theApp->ipfilter->IsFiltered(route.address)) {
		return false;
	}
	m_formerDeadSourceKeys.push_back(CurrentStoredRoute().DeadKey());
	ApplyStoredRoute(route);
	m_contact.failedRoutes = FailedAfterFallback(fallback, m_contact.failedRoutes);
	// Unproven until a hello comes from it: the hash tracking uses the socket address meanwhile.
	m_identityFromFallback = fallback == ESourceFallback::LastResortIPv4;
	m_routeUnproven = true;
	if (NextSourceRouteNow() == ESourceRoute::None) {
		return false;
	}
	theStats::AddSourceRouteEvent(
		fallback == ESourceFallback::ServerCandidate  ? ESourceRouteEvent::FallbackServerRoute
		: fallback == ESourceFallback::LastResortIPv4 ? ESourceRouteEvent::FallbackIPv4
							      : ESourceRouteEvent::FallbackIPv6);
	AddDebugLogLineN(logSourceRoutes,
		CFormat("Contact route %s to source %s failed, moving to its fallback route: ID %u, "
			"address %s, server %s") %
			SourceRouteName(failedRoute) % GetUserHash().Encode() % GetUserIDHybrid() %
			GetUserAddress().ToWxString() %
			Uint32_16toStringIP_Port(GetServerIP(), GetServerPort()));
	return true;
}

namespace
{
SStoredSourceRoute StoredRouteOf(const CUpDownClient &client)
{
	return StoredRouteOf(client.SourceRecord());
}
} // namespace

void CUpDownClient::NoteOtherHostOnRoute()
{
	AddOtherHostKey(m_otherHostKeys, CurrentStoredRoute().DeadKey());
}

bool CUpDownClient::IsRouteAnsweredByOtherHost() const
{
	const CDeadSourceKey key = CurrentStoredRoute().DeadKey();
	return std::find(m_otherHostKeys.begin(), m_otherHostKeys.end(), key) != m_otherHostKeys.end();
}

CNetworkAddress CUpDownClient::GetTrackingAddress() const
{
	return PeerAddressing::TrackingAddress(GetUserAddress(),
		m_socket != nullptr ? m_socket->GetPeerAddress() : CNetworkAddress::Absent(),
		m_identityFromFallback);
}

SStoredSourceRoute CUpDownClient::CurrentStoredRoute() const
{
	return StoredRouteOf(*this);
}

void CUpDownClient::ApplyStoredRoute(const SStoredSourceRoute &route)
{
	if (route.id != 0) {
		SetUserIDHybrid(route.id);
	}
	if (route.address.IsPresent()) {
		SetUserAddress(route.address);
		SetDirectUDPCallbackSupport(route.directCallback);
	}
	if (route.serverPort != 0) {
		SetServerIP(route.serverIP);
		SetServerPort(route.serverPort);
	}
	if (route.tcpPort != 0) {
		SetUserPort(route.tcpPort);
	}
	if (route.kadPort != 0) {
		SetKadPort(route.kadPort);
	}
}

SSourceRoutes CUpDownClient::CurrentRoutes() const
{
	return RoutesOf(SourceRecord());
}

void CUpDownClient::ApplyRoutes(const SSourceRoutes &routes)
{
	SSourceRecord record = SourceRecord();
	ApplyRoutesTo(record, routes);
	ApplySourceRecord(record);
}

SSourceBuddy CUpDownClient::SourceBuddy() const
{
	SSourceBuddy buddy;
	std::copy_n(m_achBuddyID, buddy.id.size(), buddy.id.begin());
	buddy.idValid = m_bBuddyIDValid;
	buddy.idFromKad = m_bBuddyIDFromKad;
	buddy.ip = m_nBuddyIP;
	buddy.port = m_nBuddyPort;
	buddy.kadSourceIP = m_kadSourceIP;
	buddy.candidateIP = m_nBuddyCandidateIP;
	buddy.candidatePort = m_nBuddyCandidatePort;
	buddy.candidateKadIP = m_nBuddyCandidateKadIP;
	buddy.candidateKadPort = m_nBuddyCandidateKadPort;
	buddy.candidateIsFormer = m_bBuddyCandidateIsFormer;
	buddy.pointerMarked = m_kadPointerMarked;
	buddy.pointerRecordIP = m_kadRecordIP;
	buddy.pointerRecordType = m_kadRecordType;
	return buddy;
}

SSourceRecord CUpDownClient::SourceRecord() const
{
	SSourceRecord record;
	record.id = GetUserIDHybrid();
	record.userAddress = m_userAddress;
	record.connectAddress = m_connectAddress;
	record.helloIPv6Alias = m_helloIPv6Alias;
	record.serverIP = m_dwServerIP;
	record.serverPort = m_nServerPort;
	record.userPort = m_nUserPort;
	record.kadPort = m_nKadPort;
	record.directCallbackFlag = m_fDirectUDPCallback != 0;
	record.hashKnown = HasValidHash();
	record.buddy = SourceBuddy();
	record.serverCandidate = m_serverCandidate;
	record.lastResortIPv4 = m_lastResortIPv4;
	record.lastResortIPv6 = m_lastResortIPv6;
	record.identityFromFallback = m_identityFromFallback;
	record.routeUnproven = m_routeUnproven;
	record.failedRoutes = m_contact.failedRoutes;
	return record;
}

void CUpDownClient::ApplySourceRecord(const SSourceRecord &record)
{
	if (record.id != GetUserIDHybrid()) {
		SetUserIDHybrid(record.id);
	}
	if (!(record.userAddress == m_userAddress) || !(record.connectAddress == m_connectAddress)) {
		// Only MoveUserAddress() changes the connect address, and it sets both.
		wxASSERT(record.connectAddress == record.userAddress);
		SetUserAddress(record.userAddress);
	}
	m_helloIPv6Alias = record.helloIPv6Alias;
	m_dwServerIP = record.serverIP;
	m_nServerPort = record.serverPort;
	m_nUserPort = record.userPort;
	m_nKadPort = record.kadPort;
	if (record.directCallbackFlag != (m_fDirectUDPCallback != 0)) {
		SetDirectUDPCallbackSupport(record.directCallbackFlag);
	}
	const SSourceBuddy &buddy = record.buddy;
	if (buddy.idValid != m_bBuddyIDValid || buddy.idFromKad != m_bBuddyIDFromKad ||
		!std::equal(buddy.id.begin(), buddy.id.end(), m_achBuddyID)) {
		SetBuddyID(buddy.id.data(), buddy.idFromKad);
	}
	m_nBuddyIP = buddy.ip;
	m_nBuddyPort = buddy.port;
	m_kadSourceIP = buddy.kadSourceIP;
	m_nBuddyCandidateIP = buddy.candidateIP;
	m_nBuddyCandidatePort = buddy.candidatePort;
	m_nBuddyCandidateKadIP = buddy.candidateKadIP;
	m_nBuddyCandidateKadPort = buddy.candidateKadPort;
	m_bBuddyCandidateIsFormer = buddy.candidateIsFormer;
	m_kadPointerMarked = buddy.pointerMarked;
	m_kadRecordIP = buddy.pointerRecordIP;
	m_kadRecordType = buddy.pointerRecordType;
	m_serverCandidate = record.serverCandidate;
	m_lastResortIPv4 = record.lastResortIPv4;
	m_lastResortIPv6 = record.lastResortIPv6;
	m_identityFromFallback = record.identityFromFallback;
	m_routeUnproven = record.routeUnproven;
	m_contact.failedRoutes = record.failedRoutes;
}

void CUpDownClient::SaveChainStart()
{
	m_contact.chainStart.Save(CurrentRoutes(), m_formerDeadSourceKeys.size());
}

bool CUpDownClient::RestoreChainStart()
{
	const std::optional<CSourceRouteChainStart::SStart> start = m_contact.chainStart.Take();
	if (!start) {
		return false;
	}
	theStats::AddSourceRouteEvent(ESourceRouteEvent::ChainRestored);
	ApplyRoutes(start->routes);
	m_formerDeadSourceKeys.erase(
		m_formerDeadSourceKeys.begin() + static_cast<std::ptrdiff_t>(start->formerKeys),
		m_formerDeadSourceKeys.end());
	return true;
}

void CUpDownClient::SetLastResortIPv6(const CNetworkAddress &address)
{
	m_lastResortIPv6 = SStoredSourceRoute();
	m_lastResortIPv6.address = address;
	m_lastResortIPv6.tcpPort = GetUserPort();
	m_lastResortIPv6.kadPort = GetKadPort();
}

EContactResult CUpDownClient::TryToContact(bool bIgnoreMaxCon)
{
	// Only the socket this attempt opens answers the callback request: a refusal below must not
	// leave it for a later dial of ours.
	const EConnectionOpener answer = std::exchange(m_answerOpener, EConnectionOpener::Dial);
	// Kad reviewed
	if (theApp->listensocket->TooManySockets() && !bIgnoreMaxCon) {
		if (!(m_socket && m_socket->IsConnected())) {
			if (Disconnected("Too many connections")) {
				Safe_Delete();
				return EContactResult::ClientDeleted;
			}
			return EContactResult::Declined;
		}
	}

	// Freeze the target before checking it. The security checks, socket constructor and Connect()
	// must all use this same address, even if a preference changes mid-attempt.
	m_preparedDialAddress = GetDialAddress();
	if (const EContactResult refused = CheckContactPreconditions();
		refused != EContactResult::Contacting) {
		return refused;
	}
	// A contact we can dial at its IPv6 needs no callback.
	// A LowID whose IPv6 dial failed is called back instead.
	const bool dialIPv6 = ContactRoute() == EContactRoute::DialIPv6 && !IPv6DialFailedThisRound();
	if (!dialIPv6) {
		m_preparedDialAddress = CNetworkAddress::Absent();
	}
	// Our own request still in flight is waited for below, as before.
	const bool callbackOnly = CallbackOnlyContact(SourceRecord(), dialIPv6);
	const SSourceRouteChoice choice = ChooseSourceRoute(SourceRouteFacts(callbackOnly),
		m_contact.directCallbackDeadline == 0 &&
			IsDirectCallbackThrottled(m_contact.lastDirectCallbackRequest,
				::GetTickCount64(),
				PeerAddressing::kCallbackRequestThrottleMs));
	const ESourceRoute route = choice.route;
	if (choice.directHeld) {
		AddDebugLogLineN(logClient,
			"Skipped a direct callback to " + GetFullIP() +
				": it would come too soon after our last one, so the peer would drop it");
	}

	if (GetKadState() == KS_QUEUED_FWCHECK) {
		SetKadState(KS_CONNECTING_FWCHECK);
	} else if (GetKadState() == KS_QUEUED_FWCHECK_UDP) {
		SetKadState(KS_CONNECTING_FWCHECK_UDP);
	}

	// A live socket is used as it is: each route below opens a new one. For a LowID peer we cannot
	// call back, that is a new 0x60, and its 0x61 is dropped as a duplicate within 10 s of the last.
	if (m_socket && m_socket->IsConnected()) {
		ConnectionEstablished();
		return EContactResult::Contacting;
	}

	if (ContactsLowToLow(callbackOnly, theApp->CanDoCallback(GetServerIP(), GetServerPort()))) {
		if (GetDownloadState() == DS_CONNECTING) {
			// A step of an earlier round is not awaited any more.
			NoteContactStep(EContactRouteReport::None);
#ifdef ENABLE_IPV6
			// First: its answer is a plain TCP connection to our IPv6.
			if (GetUploadState() != US_CONNECTING && TrySendIPv6CallbackRequest(false)) {
				return EContactResult::Contacting;
			}
#endif
			StartLowToLowContact();
		} else if (GetDownloadState() == DS_REQHASHSET) {
			SetDownloadState(DS_ONQUEUE);
			m_reqfile->SetHashSetNeeded(true);
		}
		if (GetUploadState() == US_CONNECTING) {
			if (Disconnected("LowID->LowID and US_CONNECTING")) {
				Safe_Delete();
				return EContactResult::ClientDeleted;
			}
		}
		// Nothing was sent and nothing will arrive: this peer cannot be
		// reached while we cannot call back.
		return EContactResult::Declined;
	}

	// A source with no buddy of its own but the pointer route (type 7) asks the buddy its pointer
	// names. The route needs us reachable, as below.
	if (route == ESourceRoute::KadBuddy && !GetBuddyIP() && !GetBuddyPort() && UsesKadPointerRoute() &&
		m_reqfile != nullptr && GetDownloadState() == DS_CONNECTING) {
		switch (TakeKadPointerRouteFirst()) {
		case EKadPointerFirst::Ask:
			break;
		case EKadPointerFirst::Deferred:
			return EContactResult::Declined;
		case EKadPointerFirst::Waiting:
			// Asked on the tick its pointer names a buddy (UpdateKadPointerWait()).
			SetDownloadState(DS_NONE);
			ResetLastAskedTime();
			return EContactResult::Declined;
		case EKadPointerFirst::None:
			if (KeepAfterKadPointerGaveNone()) {
				return EContactResult::Declined;
			}
			theApp->downloadqueue->RemoveSource(this);
			if (Disconnected("Kad source with no buddy from its pointer")) {
				Safe_Delete();
				return EContactResult::ClientDeleted;
			}
			return EContactResult::Declined;
		}
	}

	// A buddy without both an IP and a port is searched for by its ID first. The route needs us
	// reachable, which the LowID->LowID decline above and the policy's HighID check ensure.
	if (route == ESourceRoute::KadBuddy && !(GetBuddyIP() && GetBuddyPort())) {
		if (Kademlia::CKademlia::GetPrefs()->GetTotalSource() > 0 ||
			Kademlia::CSearchManager::AlreadySearchingFor(Kademlia::CUInt128(GetBuddyID()))) {
			// There are too many source lookups already or we are already searching this key.
			SetDownloadState(DS_TOOMANYCONNSKAD);
			return EContactResult::Declined;
		}
	}

	// With no other route left, the source is asked again when the peer takes a request from us
	// again, rather than given up.
	if (choice.directHeld && route == ESourceRoute::None && GetUploadState() != US_CONNECTING) {
		if (GetDownloadState() == DS_CONNECTING) {
			m_bReaskPending = true;
			SetDownloadState(DS_ONQUEUE);
			m_dwLastAskedTime = LastAskedTimeToAskAt(::GetTickCount64(),
				m_contact.lastDirectCallbackRequest +
					PeerAddressing::kCallbackRequestThrottleMs,
				thePrefs::GetSourceReaskTime());
		}
		return EContactResult::Declined;
	}

	if (m_socket) {
		m_socket->Safe_Delete();
	}
	m_answerOpener = answer;
	m_socket = new CClientTCPSocket(this, thePrefs::GetProxyData());

	if (route == ESourceRoute::DirectUdpCallback) {
		if (m_contact.directCallbackDeadline != 0) {
			AddDebugLogLineN(logClient,
				"ERROR: Trying Direct UDP Callback while already trying to connect to client "
				"on ip " +
					Uint32toStringIP(GetConnectIP()));
			// Already on its way, with its own 45s deadline.
			return EContactResult::Contacting;
		}
		// A direct callback is possible. Since no other parties are involved and only one extra
		// packet of overhead is used, handle it like a normal connection try: no restrictions
		// apply, and !theApp->CanDoCallback(this) above already checked whether any callback is
		// possible at all.
		AwaitDirectCallback(m_contact, ::GetTickCount64());
		theApp->clientlist->AddDirectCallbackClient(this);
		AddDebugLogLineN(logClient,
			CFormat("Direct Callback on port %u to client on ip %s") % GetKadPort() %
				Uint32toStringIP(GetConnectIP()));
		SendDirectCallbackRequest();
		StartSourceRoute(route);
	} else if (HasLowID() && !dialIPv6) { // LOWID
		// Set where a packet actually goes out. Several of the paths below reach the end having
		// sent nothing -- a source we are merely queued at, a peer that is not a download source, a
		// Kad lookup that fails to start -- and reporting those as Contacting let a browse of them
		// wait out the whole silence timeout instead of failing at once.
		bool contacted = false;
		if (GetDownloadState() == DS_CONNECTING) {
			SetDownloadState(DS_WAITCALLBACK);
		}
		if (GetUploadState() == US_CONNECTING) {
			if (Disconnected("LowID and US_CONNECTING")) {
				Safe_Delete();
				return EContactResult::ClientDeleted;
			}
			return EContactResult::Declined;
		}

		if (route == ESourceRoute::ServerCallback) {
			SendClassicCallbackRequest();
			SetDownloadState(DS_WAITCALLBACK);
			StartSourceRoute(route);
			contacted = true;
		} else if (GetUploadState() == US_NONE && (!GetRemoteQueueRank() || m_bReaskPending)) {
			if (route == ESourceRoute::KadBuddy) {
				if (GetDownloadState() == DS_WAITCALLBACK) {
					contacted = StartKadBuddyCallback();
				}
#ifdef ENABLE_NAT_TRAVERSAL
			} else if (route == ESourceRoute::ForeignNatCallback) {
				// Its own server can wake it for us, whatever our ID. Like the buddy route
				// above, only for the download queue's own contact: a chat or a browse must
				// not remove the source.
				if (GetDownloadState() == DS_WAITCALLBACK) {
					if (TrySendForeignNatCallbackRequest()) {
						StartSourceRoute(route);
						return EContactResult::Contacting;
					}
					// Held back by the request limits or the server's missing UDP key:
					// asked again on reask.
					m_bReaskPending = true;
					SetDownloadState(DS_ONQUEUE);
					return EContactResult::Declined;
				}
#endif
			} else {
				theApp->downloadqueue->RemoveSource(this);
				const wxString reason =
					HasValidBuddyID() && !Kademlia::CKademlia::IsConnected()
						? wxString("Kad Firewalled source but not connected to Kad.")
						: wxString("LowID and US_NONE and QR=0");
				if (Disconnected(reason)) {
					Safe_Delete();
					return EContactResult::ClientDeleted;
				}
				return EContactResult::Declined;
			}
		} else if (GetDownloadState() == DS_WAITCALLBACK) {
			m_bReaskPending = true;
			SetDownloadState(DS_ONQUEUE);
		}
		if (!contacted) {
			return EContactResult::Declined;
		}
	} else if (route == ESourceRoute::KadBuddy && GetDownloadState() == DS_CONNECTING) {
		// A HighID that has become firewalled since: a newer Kad result gave it a buddy.
		SetDownloadState(DS_WAITCALLBACK);
		if (!StartKadBuddyCallback()) {
			return EContactResult::Declined;
		}
	} else { // HIGHID
		// Always TCP, even to a peer that offers uTP: TCP is far faster on the same path.
		StartSourceRoute(ESourceRoute::Dial, dialIPv6);
		if (!Connect()) {
			return EContactResult::ConnectNotStarted;
		}
	}
	// A direct UDP callback, a LowID path that reported sending, or a HighID
	// connect: something is on its way.
	return EContactResult::Contacting;
}

#ifdef AMULE_NAT_TRAVERSAL
namespace
{
std::array<uint8_t, 16> PeerHashOf(const CUpDownClient &client)
{
	std::array<uint8_t, 16> hash{};
	std::copy_n(client.GetUserHash().GetHash(), hash.size(), hash.begin());
	return hash;
}

std::array<uint8_t, 16> RequestedFileHashOf(const CUpDownClient &client)
{
	std::array<uint8_t, 16> hash{};
	if (const CPartFile *file = client.GetRequestFile()) {
		std::copy_n(file->GetFileHash().GetHash(), hash.size(), hash.begin());
	}
	return hash;
}

// What we know of a rendezvous peer: the NAT-T bits any client with its hash declared, then our
// newer CAPS answer from it.
NatTTransport::SDialFacts MakeNatTDialFacts(const CUpDownClient &client, bool utpTried, bool quicTried)
{
	NatTTransport::SDialFacts facts;
	facts.preferUtp = thePrefs::IsUtpPreferredForNatT();
#ifdef AMULE_UTP_TRANSPORT
	facts.utpUsable = client.CanStartNatTUtpDial();
#endif
	facts.utpTried = utpTried;
	facts.quicTried = quicTried;
	if (!client.HasValidHash()) {
		return facts;
	}
	uint8_t declared = 0;
	for (const CClientRef &known : theApp->clientlist->GetClientsByHash(client.GetUserHash())) {
		declared |= known.GetClient()->GetDeclaredNatTTransports();
	}
	NatTTransport::TakeDeclared(facts, declared);
#ifdef AMULE_QUIC_TRANSPORT
	// QUIC proves the peer by its hash, so only a dial that knows it can use QUIC.
	facts.quicUsable =
		PeerAddressing::CanDialQuic(client.GetConnectAddress(),
			client.GetUDPPort(),
			theApp->clientudp->CanKeyNatTUdp(client.GetConnectAddress())) &&
		NatTTransport::PeerNamesTransport(client.GetNatTNamedTransports(), NatRendezvous::kNatTQuic);
	const QuicCapabilityResult caps = theApp->clientudp->KnownQuicCaps(PeerHashOf(client));
	if (caps.state == QuicCapabilityState::Compatible ||
		caps.state == QuicCapabilityState::Incompatible) {
		NatTTransport::TakeCapsAnswer(facts,
			caps.state == QuicCapabilityState::Compatible,
			(caps.options & QuicNatt::EAQC_CAP_UTP) != 0);
	}
#endif
	return facts;
}

const char *NatTTransportName(NatTTransport::ETransport transport)
{
	return transport == NatTTransport::ETransport::Utp ? "uTP" : "QUIC";
}
} // namespace

bool CUpDownClient::TryNatTDial()
{
	if (m_socket != nullptr && m_socket->IsOk()) {
		return false;
	}
	for (;;) {
#ifdef AMULE_QUIC_TRANSPORT
		const bool quicTried = m_natTQuicTried;
#else
		const bool quicTried = true;
#endif
		const NatTTransport::SDialFacts facts = MakeNatTDialFacts(*this, m_natTUtpTried, quicTried);
		const std::optional<NatTTransport::ETransport> next = NatTTransport::NextTransport(facts);
		if (!next) {
			return false;
		}
		AddDebugLogLineN(logClientUDP,
			CFormat("NAT-T dial to %s over %s") %
				AddressWithPort(GetConnectAddress().ToWxString(), GetUDPPort()) %
				NatTTransportName(*next));
		if (*next == NatTTransport::ETransport::Utp) {
#ifdef AMULE_UTP_TRANSPORT
			m_natTUtpTried = true;
			if (StartNatTUtpDial()) {
#ifdef AMULE_QUIC_TRANSPORT
				// A peer that turns out to have QUIC and no uTP will never answer the SYN.
				if (facts.quicUsable && !facts.quicTried &&
					facts.peerQuic == NatTTransport::EKnown::Unknown) {
					WatchCapsDuringUtpDial();
				}
#endif
				return true;
			}
			continue;
#else
			// Not reached: uTP is never usable without it.
			return false;
#endif
		}
#ifdef AMULE_QUIC_TRANSPORT
		m_natTQuicTried = true;
		// StartNatTQuicDial() is also true while a CAPS answer is pending.
		if (StartNatTQuicDial()) {
			return true;
		}
		continue;
#else
		return false;
#endif
	}
}

bool CUpDownClient::HasNatTUtpFallback() const
{
#ifdef AMULE_UTP_TRANSPORT
	return !m_natTUtpTried && CanStartNatTUtpDial();
#else
	return false;
#endif
}

#ifdef AMULE_UTP_TRANSPORT
bool CUpDownClient::CanStartNatTUtpDial() const
{
	IUtpContext *utp = theApp->clientudp->GetUtpContext();
	const SUtpDialFacts facts = NatTUtpDialFacts(
		utp != nullptr && utp->IsAvailable() && theApp->clientudp->Ok(),
		thePrefs::GetProxyData()->m_proxyEnable,
		GetUDPPort() != 0 &&
			IsRoutableUtpPeer(GetConnectAddress(),
				[](uint32_t ip) { return IsGoodIP(ip, thePrefs::FilterLanIPs()); }) &&
			MayDialUtpOverFamily(GetConnectAddress(),
				NatRendezvous::NatTTransportsOverIPv6(NatRendezvous::kNatTUtp) != 0) &&
			NatTTransport::PeerNamesTransport(GetNatTNamedTransports(), NatRendezvous::kNatTUtp),
		ShouldObfuscateUtpFrames(),
		thePrefs::IsClientCryptLayerRequired() || RequiresCryptLayer());
	return IsRedialAllowed() && DecideUtpDial(facts) == EUtpDialDecision::TryUtp;
}

bool CUpDownClient::StartNatTUtpDial()
{
	if (!CanStartNatTUtpDial()) {
		return false;
	}
	IUtpContext *utp = theApp->clientudp->GetUtpContext();
	const bool obfuscateFrames = ShouldObfuscateUtpFrames();
	std::unique_ptr<IStreamTransport> transport;
	const SUtpDialOptions dialOptions{ true, ::GetTickCount64(), ECID() };
	if (!utp->Dial(PeerAddressing::PeerIp(GetConnectAddress()),
		    GetUDPPort(),
		    obfuscateFrames,
		    HasValidHash() ? GetUserHash().GetHash() : nullptr,
		    dialOptions,
		    transport)) {
		return false;
	}
	if (m_socket != nullptr) {
		m_socket->Safe_Delete();
	}
	m_socket = new CClientTCPSocket(this, thePrefs::GetProxyData());
	m_socket->AttachTransport(std::move(transport));
	// With plain frames the stream stays plain: no handshake runs over a transport.
	if (obfuscateFrames) {
		m_socket->SetConnectionEncryption(true, GetUserHash().GetHash(), false);
	} else {
		m_socket->SetConnectionEncryption(false, nullptr, false);
	}
	return true;
}

#endif

#ifdef AMULE_QUIC_TRANSPORT
bool CUpDownClient::StartNatTQuicDial()
{
	return theApp->clientudp->TryQuicDial(
		PeerHashOf(*this), GetConnectAddress(), GetUDPPort(), RequestedFileHashOf(*this), this);
}

#ifdef AMULE_UTP_TRANSPORT
void CUpDownClient::WatchCapsDuringUtpDial()
{
	theApp->clientudp->WatchQuicCapsDuringUtpDial(
		PeerHashOf(*this), GetConnectAddress(), GetUDPPort(), RequestedFileHashOf(*this), this);
}
#endif
#endif

#ifdef AMULE_UTP_TRANSPORT
bool CUpDownClient::UtpDialFailed(CClientTCPSocket *socket)
{
#ifdef AMULE_QUIC_TRANSPORT
	if (!(IsRendezvousDial() || IsNatCallbackDial()) || HasBeenDeleted() || m_natTQuicTried ||
		m_socket != socket) {
		return false;
	}
	// The peer also ends our stream when another one between us won. A hash is only a claim, so the
	// address must match too.
	for (const CClientRef &ref : theApp->clientlist->GetClientsByHash(GetUserHash())) {
		const CUpDownClient *const known = ref.GetClient();
		if (known != nullptr && known->IsConnected() &&
			PeerAddressing::IsSameHostAddress(GetConnectAddress(),
				known->GetSocket()->GetRemoteAddress(),
				CNetworkAddress::Absent())) {
			return false;
		}
	}
	// The failed socket deletes itself; the dial goes on without it.
	m_socket = nullptr;
	if (TryNatTDial()) {
		return true;
	}
	m_socket = socket;
#else
	(void)socket;
#endif
	return false;
}

void CUpDownClient::MoveUtpDialToQuic()
{
#ifdef AMULE_QUIC_TRANSPORT
	if (!(IsRendezvousDial() || IsNatCallbackDial()) || HasBeenDeleted() || m_natTQuicTried) {
		return;
	}
	// A stream that connected, or one the peer opened, keeps the client; one dial at a time, so
	// the unanswered one goes first.
	if (m_socket == nullptr || !NatTTransport::IsUnansweredUtpDial(m_socket->HasUtpTransport(),
					   m_socket->IsUtpInbound(),
					   m_socket->HasStreamConnected())) {
		return;
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("CAPS from %s names QUIC but not uTP: dropping our uTP dial for QUIC") %
			AddressWithPort(GetConnectAddress().ToWxString(), GetUDPPort()));
	m_socket->Safe_Delete();
	m_socket = nullptr;
	if (!TryNatTDial()) {
		EndNatTDial("NAT-T dial failed over every transport");
	}
#endif
}
#endif

void CUpDownClient::CompleteNatCallbackOnHello(uint32 helloUserId)
{
	if (!IsNatCallbackDial()) {
		return;
	}
	const NatCallback::CallbackFailureKey failureKey = GetNatCallbackFailureKey();
	NatCallback::ClearCallbackFailureAfterHello(
		failureKey, helloUserId, [](const NatCallback::CallbackFailureKey &key) {
			if (theApp->clientudp != nullptr) {
				theApp->clientudp->ClearNatCallbackFailure(key);
			}
		});
	CompleteNatCallbackDial();
	if (theApp->clientudp != nullptr) {
		theApp->clientudp->CompleteNatCallbackRendezvous(failureKey);
	}
}

bool CUpDownClient::EndNatTDialOnHello(uint32 helloUserId)
{
	CompleteNatCallbackOnHello(helloUserId);
	return TakeRendezvousDial();
}

void CUpDownClient::EndRendezvousDialAnsweredElsewhere(uint32 helloUserId)
{
	if (HasBeenDeleted() || !IsRendezvousDial() || IsConnected()) {
		return;
	}
	// As a hello on this dial would, so a NAT callback dial records no failure. The client goes,
	// so no QUIC failure on its dead path stores a cooldown for the peer's hash.
	EndNatTDialOnHello(helloUserId);
	if (Disconnected("another stream to the peer answered")) {
		Safe_Delete();
	}
}

void CUpDownClient::LimitDialToCurrentTry(uint32 helloUserId)
{
	if (HasBeenDeleted() || !IsRendezvousDial()) {
		return;
	}
	CompleteNatCallbackOnHello(helloUserId);
	m_natTUtpTried = true;
	m_natTQuicTried = true;
}

void CUpDownClient::EndNatTDialOnFailure()
{
	// A dial client that a source list merge made a source outlives its dial.
	TakeRendezvousDial();
	NatCallback::CallbackFailureKey failureKey{};
	bool answersOwnRequest = false;
	if (!TakeNatCallbackRequestOnFailure(failureKey, answersOwnRequest)) {
		return;
	}
	NatCallback::HandleCallbackDialFailure(
		failureKey,
		[](const NatCallback::CallbackFailureKey &key) {
			if (theApp->clientudp != nullptr) {
				theApp->clientudp->RecordNatCallbackFailure(key);
			}
		},
		[&failureKey](uint32) {
			if (theApp->clientudp != nullptr &&
				!theApp->clientudp->IsNatCallbackRendezvousActive(failureKey)) {
				theApp->clientudp->SendNatCallbackRequest(failureKey);
			}
		},
		answersOwnRequest);
}

void CUpDownClient::EndNatTDial(const wxString &reason)
{
	EndNatTDialOnFailure();
	if (Disconnected(reason)) {
		Safe_Delete();
	}
}
#endif

bool CUpDownClient::Connect()
{
	m_hasbeenobfuscatinglately = false;

	if (!m_socket->IsOk()) {
		// Enable or disable crypting based on our and the remote clients preference
		if (WantsStreamObfuscation()) {
			m_socket->SetConnectionEncryption(true, GetUserHash().GetHash(), false);
		} else {
			m_socket->SetConnectionEncryption(false, NULL, false);
		}
#ifdef ENABLE_IPV6
		const CNetworkAddress connectAddress = GetDialAddress();
		if (connectAddress.IsIPv6() && !connectAddress.IsIPv4Mapped()) {
			AddDebugLogLineN(logClient,
				CFormat("Trying to connect to [%s]:%u") % connectAddress.ToWxString() %
					static_cast<unsigned int>(GetUserPort()));
			m_dialingIPv6 = true;
			theStats::AddIPv6Event(EIPv6Event::Dial);
			// A peer reached at its advertised IPv6 keeps the identity it is known by, so that
			// address stays the fallback if the advertised one later stops answering.
			m_preserveIdentityOnHello = IsAdvertisedIPv6Dial(connectAddress, GetConnectAddress());
			m_dialledIPv6Address = connectAddress;
			m_preparedDialAddress = CNetworkAddress::Absent();
			m_socket->ConnectIPv6(connectAddress, GetUserPort(), false);
			return true;
		}
#endif
		amuleIPV4Address tmp;
		tmp.Hostname(GetConnectIP());
		tmp.Service(GetUserPort());
		AddDebugLogLineN(logClient,
			"Trying to connect to " + Uint32_16toStringIP_Port(GetConnectIP(), GetUserPort()));
		m_dialingIPv6 = false;
		m_preserveIdentityOnHello = false;
		m_preparedDialAddress = CNetworkAddress::Absent();
		m_dialledIPv6Address = CNetworkAddress::Absent();
		m_socket->Connect(tmp, false);
		// We should send hello packets AFTER connecting!
		// so I moved it to OnConnect
		return true;
	} else {
		return false;
	}
}

// Put the browse's ask on the wire, if this browse is still waiting for it.
//
// One implementation, two callers: ConnectionEstablished (the ask follows the connect) and
// RequestSharedFileList (the peer was already on the line). Extracted rather than
// duplicated because the packet is the smaller half of what has to happen -- the guard and
// the clock below are the rest, and a copy that dropped either would spam the peer or
// charge it for our connect time.
//
// The guard: ConnectionEstablished runs on every reconnect, and a browsed peer that is also
// a download source reconnects often -- re-asking each time put unrequested packets on the
// wire and an error line in the peer's log. It only makes the ask single-shot for a
// DIRECTORY browse; a flat one stays askable.
void CUpDownClient::SendSharedFilesRequest()
{
	if (!theApp->browsemanager->AwaitingDirectoryList(this)) {
		return;
	}
	CPacket *packet =
		new CPacket(m_fSharedDirectories ? OP_ASKSHAREDDIRS : OP_ASKSHAREDFILES, 0, OP_EDONKEYPROT);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	SendPacket(packet, true, true);
	// Re-base the silence deadline: Store::Start already set one, but from the click, and the
	// connect that got us here may have taken a while. Without this the peer is charged for our
	// connect time and the browse can expire early -- most visibly on the
	// ConnectionEstablished path.
	theApp->browsemanager->OnRequestSent(this, ::GetTickCount64());
#ifdef __DEBUG__
	if (m_fSharedDirectories) {
		AddDebugLogLineN(logLocalClient, "Local Client: OP_ASKSHAREDDIRS to " + GetFullIP());
	} else {
		AddDebugLogLineN(logLocalClient, "Local Client: OP_ASKSHAREDFILES to " + GetFullIP());
	}
#endif
}

void CUpDownClient::RefreshObfuscationState()
{
	m_hasbeenobfuscatinglately = m_socket && m_socket->IsConnected() && m_socket->IsObfusicating();
}

static_assert(kKadRendezvousAttemptMs == NatRendezvous::kRequesterAttemptMs,
	"the GUIs show a Kad rendezvous for as long as its attempt lasts");

bool CUpDownClient::IsContactAttemptEnded() const
{
	if (m_contact.lastStep == EContactRouteReport::None) {
		return false;
	}
	const uint64 now = ::GetTickCount64();
	SContactAttemptFacts facts;
	facts.downloadState = GetDownloadState();
	facts.uploadState = GetUploadState();
	facts.attempt = m_contact.lastStep;
	facts.stepAgeMs = StepAgeMs(m_contact, now);
#ifdef ENABLE_NAT_TRAVERSAL
	facts.punchRefused = m_contact.holePunchFallback.PunchRefused();
#endif
	return !ContactAttemptAwaited(facts);
}

EConnectionOpener CUpDownClient::TakeConnectionOpener()
{
	const EConnectionOpener answer = m_answerOpener;
#ifdef AMULE_NAT_TRAVERSAL
	// A NAT callback dial opens a second socket when it goes on over the other transport, and that
	// one answers the callback too.
	if (!IsNatCallbackDial()) {
		m_answerOpener = EConnectionOpener::Dial;
	}
	return ResolveConnectionOpener(
		answer, IsNatCallbackDial(), IsRendezvousDial(), IsKadRendezvousDial());
#else
	m_answerOpener = EConnectionOpener::Dial;
	return ResolveConnectionOpener(answer, false, false, false);
#endif
}

#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
bool CUpDownClient::HasRequestOnSocket() const
{
	const uint8 state = GetDownloadState();
	return state == DS_CONNECTED || state == DS_ONQUEUE || state == DS_DOWNLOADING ||
	       GetUploadState() == US_UPLOADING;
}

void CUpDownClient::NoteFileRequestLostToSocketSwap()
{
	// The pending blocks went out on the stream given up, and the upload slot's socket with it:
	// both transfers start over on the stream kept, as after a reconnect.
	if (GetDownloadState() == DS_DOWNLOADING) {
		SetDownloadState(DS_ONQUEUE);
	}
	if (GetUploadState() == US_UPLOADING) {
		theApp->uploadqueue->RemoveFromUploadQueue(this, "uTP stream swap");
	}
	m_fileRequestLostToSocketSwap = true;
}
#endif

void CUpDownClient::ConnectionEstablished()
{
	// Kry - First thing, check if this client was just used to retrieve info. That is some
	// debug thing for myself -- check the connection_reason definition.

	// Before anything below moves the states that say a contact of ours was in flight.
	if (m_socket != nullptr) {
		const uint64 now = ::GetTickCount64();
		SContactInFlightFacts facts;
		facts.downloadState = GetDownloadState();
		facts.uploadState = GetUploadState();
		facts.attempt = m_contact.lastStep;
		facts.natStepAgeMs = StepAgeMs(m_contact, now);
		facts.uploadCallbackInFlight = HasUploadCallbackInFlight(now);
		facts.uploadCallbackRoute = m_uploadCallbackRoute;
		const std::optional<EContactRouteReport> inFlight = ContactInFlight(facts);
		m_connectionRoute = m_socket->ConnectionRoute(
			inFlight.has_value(), inFlight.value_or(EContactRouteReport::None));
#ifdef AMULE_SESSION_TRAFFIC_STATS
		m_natTraversalSession = IsNatTraversalConnection(m_connectionRoute);
#endif
	}
	m_answerOpener = EConnectionOpener::Dial;

	RefreshObfuscationState();
#ifdef ENABLE_IPV6
	if (m_dialingIPv6) {
		theStats::AddIPv6Event(EIPv6Event::DialAnswered);
		m_unansweredNativeIPv6 = CNetworkAddress::Absent();
	}
#endif
	m_dialingIPv6 = false;
	m_preparedDialAddress = CNetworkAddress::Absent();
	m_dialledIPv6Address = CNetworkAddress::Absent();
	if (AnswerContact(m_contact)) {
		theStats::AddSourceRouteEvent(ESourceRouteEvent::ReachedAfterFailure);
	}
	{
		SSourceRecord record = SourceRecord();
		NoteConnectionEstablished(record);
		ApplySourceRecord(record);
	}

#ifdef __DEBUG__
	if (!connection_reason.IsEmpty()) {
		AddLogLineN(CFormat("Got client info checking for %s: %s\nDisconnecting and deleting.") %
			    connection_reason % GetClientFullInfo());
		connection_reason.Clear(); // So we don't re-print on destructor.
		Safe_Delete();
		return;
	}
#endif

	// Check if we should use this client to retrieve our public IP
	// Ignore local ip on GetPublicIP (could be wrong). Only a peer on IPv4 sees our IPv4.
	uint32 socketIPv4 = 0;
	if (theApp->GetPublicIP(true) == 0 && theApp->IsConnectedED2K() && m_socket != nullptr &&
		m_socket->GetPeerAddress().ToIPv4NetworkOrder(socketIPv4)) {
		SendPublicIPRequest();
	}

	const SContactEnded ended = CloseContact(m_contact);
	if (ended.directCallbackAwaited) {
		theApp->clientlist->RemoveDirectCallback(this);
		AddDebugLogLineN(logClient,
			"Direct Callback succeeded, connection established to " +
				Uint32toStringIP(GetConnectIP()));
	}
	if (ended.serverCallbackPending) {
		theApp->clientlist->RemoveServerCallbacks(this);
#ifdef ENABLE_IPV6
		m_ipv6CallbackPending = false;
#endif
	}

	switch (GetKadState()) {
	case KS_CONNECTING_FWCHECK:
		SetKadState(KS_CONNECTED_FWCHECK);
		break;
	case KS_CONNECTING_BUDDY:
	case KS_INCOMING_BUDDY:
		SetKadState(KS_CONNECTED_BUDDY);
		break;
	case KS_CONNECTING_FWCHECK_UDP:
		SetKadState(KS_FWCHECK_UDP);
		SendFirewallCheckUDPRequest();
		break;
	default:
		break;
	}

	// ok we have a connection, lets see if we want anything from this client
	SendQueuedChat();

	if (m_kadPointerBuddyAsked &&
		(GetDownloadState() == DS_WAITCALLBACKKAD || m_kadCallbackRetryTime != 0)) {
		// The callback came through the buddy the pointer named (#2513).
		theStats::AddKadPointerEvent(EKadPointerEvent::SourceReached);
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad source %s reached through buddy %s from its pointer, record type %u") %
				GetUserHash().Encode() %
				Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()) % m_kadRecordType);
		m_kadPointerBuddyAsked = false;
		m_kadPointerMisses = 0;
	}
	if (m_kadCallbackRetryTime != 0) {
		// The source called back late, while its next request waited. The reask below skips a
		// source waiting to ask, so it gets its file request here.
		m_kadCallbackRetryTime = 0;
		m_bBuddyCallbackUnanswered = false;
		m_bBuddyOtherLayoutTried = false;
		m_kadPointerWaiting = false;
		if (GetDownloadState() == DS_NONE) {
			m_bReaskPending = false;
			SetDownloadState(DS_CONNECTED);
			SendFileRequest();
		}
	}
	switch (GetDownloadState()) {
	case DS_LOWTOLOWIP:
		if (!LowToLowAnswerAwaited()) {
			break;
		}
		[[fallthrough]];
	case DS_CONNECTING:
	case DS_WAITCALLBACK:
	case DS_WAITCALLBACKKAD:
		m_bBuddyCallbackUnanswered = false;
		m_bBuddyOtherLayoutTried = false;
		m_bReaskPending = false;
		SetDownloadState(DS_CONNECTED);
		SendFileRequest();
	}
	if (m_bReaskPending) {
		m_bReaskPending = false;
		if (GetDownloadState() != DS_NONE && GetDownloadState() != DS_DOWNLOADING) {
			SetDownloadState(DS_CONNECTED);
			SendFileRequest();
		}
	}
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	RetryFileRequestAfterUtpSocketSwap(m_fileRequestLostToSocketSwap,
		m_reqfile != nullptr &&
			(GetDownloadState() == DS_CONNECTED || GetDownloadState() == DS_ONQUEUE),
		[&]() {
			SetDownloadState(DS_CONNECTED);
			SendFileRequest();
		});
#endif
	switch (GetUploadState()) {
	case US_CONNECTING:
	case US_WAITCALLBACK:
		if (theApp->uploadqueue->IsDownloading(this)) {
			SetUploadState(US_UPLOADING);
			CPacket *packet = new CPacket(OP_ACCEPTUPLOADREQ, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
			SendPacket(packet, true);
			AddDebugLogLineN(
				logLocalClient, "Local Client: OP_ACCEPTUPLOADREQ to " + GetFullIP());
		}
	}
	SendSharedFilesRequest();

	while (!m_WaitingPackets_list.empty()) {
		CPacket *packet = m_WaitingPackets_list.front();
		m_WaitingPackets_list.pop_front();

		SendPacket(packet);
	}
}

int CUpDownClient::GetHashType() const
{
	if (m_UserHash[5] == 13 && m_UserHash[14] == 110) {
		return SO_OLDEMULE;
	}

	if (m_UserHash[5] == 14 && m_UserHash[14] == 111) {
		return SO_EMULE;
	}

	if (m_UserHash[5] == 'M' && m_UserHash[14] == 'L') {
		return SO_MLDONKEY;
	}

	return SO_UNKNOWN;
}

bool CUpDownClient::ReplaceSocket(CClientTCPSocket *socket)
{
	if (m_socket != nullptr && m_socket->IsConnected()) {
		return false;
	}
	if (m_socket != nullptr) {
		m_socket->Safe_Delete();
	}
	SetSocket(socket);
	return true;
}

void CUpDownClient::SetSocket(CClientTCPSocket *socket)
{
#ifdef __DEBUG__
	if (m_socket == NULL && socket != NULL) {
		theStats::SocketAssignedToClient();
	} else if (m_socket != NULL && socket == NULL) {
		theStats::SocketUnassignedFromClient();
	}
#endif
	m_socket = socket;
	if (m_socket != nullptr) {
		m_identityProofIsOld = true;
		m_connectionChat = SChatCount();
	}
}

void CUpDownClient::ForgetOldIdentityProof()
{
	if (!m_identityProofIsOld) {
		return;
	}
	m_identityProofIsOld = false;
	m_signatureGuard = SecIdent::SignatureAddressGuard();
	m_secIdentChallenge = 0;
	m_provenIdentity = SecIdent::ProvenIdentity();

	// The captcha we sent can have gone to another client with the hash of the friend.
	if (HasFriendHash()) {
		if (m_nChatCaptchaState == CA_CHALLENGESENT || m_nChatCaptchaState == CA_CAPTCHASOLVED) {
			m_nChatCaptchaState = CA_NONE;
		}
		m_strCaptchaChallenge.Clear();
		m_strCaptchaPendingMsg.Clear();
		m_cCaptchasSent = 0;
	}
}

void CUpDownClient::ReGetClientSoft()
{
	ClientSoftwareTraits traits;
	traits.hashType = GetHashType();
	traits.compatibleClient = m_byCompatibleClient;
	traits.muleVersion = m_byEmuleVersion;
	traits.clientVersion = m_nClientVersion;
	traits.isMLDonkey = m_bIsML;
	traits.isHybrid = m_bIsHybrid;
	traits.userName = m_Username;
	traits.modVersion = m_strModVersion;

	const ClientSoftwareIdentity id = IdentifyClientSoftware(traits);
	m_clientSoft = id.clientSoft;
	m_nClientVersion = id.clientVersion;
	m_clientSoftString = id.softwareName;
	m_clientVerString = id.versionString;
	m_clientVersionString = id.versionString;
	m_fullClientVerString = id.fullName;

#ifdef __DEBUG__
	// Shows a new ET_COMPATIBLECLIENT value. 0xf0 is a known Chinese leech mod.
	if (m_clientSoft == SO_COMPAT_UNK && static_cast<uint8>(m_byCompatibleClient) != SO_COMPAT_UNK &&
		m_byCompatibleClient != 0xf0) {
		AddLogLineNS(CFormat("Compatible client found with ET_COMPATIBLECLIENT of %x") %
			     m_byCompatibleClient);
	}
#endif

	UpdateStats();
}

void CUpDownClient::RequestSharedFileList()
{
	if (theApp->browsemanager->SearchIdFor(this) != 0) {
		AddDebugLogLineN(logClient,
			CFormat("Requesting shared files from user %s (%u) is already in progress") %
				GetUserName() % GetUserIDHybrid());
		return;
	}
	AddDebugLogLineN(logClient, wxString("Requesting shared files from ") + GetUserName());

	// Allocate the ID before the request goes out, for a local browse as much as an EC one. It
	// used to be assigned when the first result arrived, so until then the browse was keyed on
	// this client's pointer -- which left state behind that nothing pruned, and collided when
	// an address was reused.
	//
	// Otherwise this peer keeps the ID it was browsed under before: AllocateEd2kId is a
	// monotonic counter that never reissues, so an ID we were given stays ours, and reusing it
	// keeps one tab and one result bucket per peer however many times the user asks.
	// Allocating afresh each time left the previous registration, results and browse record
	// behind with nothing to free them.
	//
	// The previous record has to go before the new one can take its place: Store::Start refuses
	// an ID it still holds.
	if (m_browsePinned) {
		m_browsePinned = false;
	} else {
		if (m_browseSearchId == 0) {
			m_browseSearchId = theApp->searchlist->AllocateEd2kId();
		} else {
			theApp->browsemanager->Remove(m_browseSearchId);
		}
		// Chosen here, so this browse is ours -- otherwise the flag would
		// still describe whoever asked for the previous one.
		m_browseEcInitiated = false;
	}
	// Take the browse first: it is the thing that can refuse, and refusing after announcing a
	// tab would leave one open against a browse nobody is running.
	if (!theApp->browsemanager->Start(this, m_browseSearchId, ::GetTickCount64())) {
		AddDebugLogLineN(logClient,
			CFormat("Browse of user %s (%u) was not started") % GetUserName() %
				GetUserIDHybrid());
		return;
	}
	// Describe it before any result arrives, so it is listable as a browse of this peer rather
	// than as a nameless search -- but only when the ID is ours to describe. A caller that
	// pinned one has already registered it under the identity IT considers authoritative: the
	// friend path keys on the friend's ECID, and re-registering here would overwrite that with
	// this client's, which is a different number from the same counter.
	if (!m_browseEcInitiated) {
		theApp->searchlist->RegisterBrowseSearch(m_browseSearchId, GetUserName(), ECID());
	}

	// Open the "View Files" tab up front (monolithic) so a peer that denies or
	// never answers still shows a tab that can flip to "failed".
	Notify_Browse_Started(ECID(), GetUserName(), (uint64)m_browseSearchId);

	// Already on the line: ask over the socket we have, and skip TryToContact entirely.
	//
	// TryToContact answers a reachability question -- can we reach this peer if we are not
	// already talking to it -- and for a LowID peer it answers Declined before it ever looks at
	// the socket. Two of those declines do not imply we are unreachable at all: a LowID peer on
	// our own server with Kad open, and being connected to neither network, both of which leave
	// an established socket working. A browse over such a socket was failed on the spot even
	// though the ask would have gone out fine.
	//
	// Deliberately narrow: TryToContact keeps its behaviour for every other caller. Hoisting
	// the connected case inside it would also turn a connected LowID source's DS_LOWTOLOWIP
	// into a SendFileRequest(), which is a download-path change with no business riding along
	// here.
	//
	// Note what this caller gives up: a connected peer used to reach TryToContact's `else`
	// branch and so ConnectionEstablished(), which does far more than send the ask -- Kad
	// fw-check transitions, the chat MS_CONNECTING -> MS_CHATTING flush, DS_WAITCALLBACK ->
	// DS_CONNECTED plus SendFileRequest(), the upload OP_ACCEPTUPLOADREQ, and the
	// waiting-packet drain. Not taking that branch is the point rather than a side effect.
	if (IsConnected()) {
		// Re-validate first. TryToContact does this before it looks at the socket, so skipping
		// straight past it would let a peer that became unacceptable since the connection came up
		// -- filtered, banned, or incompatible with an obfuscation setting switched on meanwhile
		// -- be browsed and be sent a packet. ClientDeleted means `this` is gone; the browse died
		// with it.
		switch (CheckContactPreconditions()) {
		case EContactResult::ClientDeleted:
			return;
		case EContactResult::Declined:
		case EContactResult::ConnectNotStarted:
			theApp->browsemanager->Fail(this);
			return;
		case EContactResult::Contacting:
			break;
		}
		// The guard is checked here rather than left to the helper's silent return. The two
		// callers want opposite things from it: on ConnectionEstablished a false guard is the
		// reconnect suppression working, while here it would mean returning with the tab already
		// announced, nothing on the wire and no terminal path -- the browse that waits out its
		// deadline. Start() guarantees the state, so this is a can't-happen, and it has to be
		// greppable as one: in the log a bare Fail() here is indistinguishable from an ordinary
		// browse failure.
		if (!theApp->browsemanager->AwaitingDirectoryList(this)) {
			AddDebugLogWarningC(logClient,
				CFormat("Browse of user %s (%u): the request guard was unset immediately "
					"after Start() -- browse abandoned") %
					GetUserName() % GetUserIDHybrid());
			wxFAIL;
			theApp->browsemanager->Fail(this);
			return;
		}
		SendSharedFilesRequest();
		return;
	}

	switch (TryToContact(true)) {
	case EContactResult::ClientDeleted:
		// Destroyed on the way out, through Disconnected(), which has already
		// ended the browse. Nothing left that may be touched.
		return;
	case EContactResult::Declined:
	case EContactResult::ConnectNotStarted:
		// Nothing was sent, so no terminal path downstream will ever run. The deadline would catch
		// it eventually; saying so now is both correct and cheaper. This used to be inferred from
		// the client's side effects, because the bool could not distinguish "I tried" from "I
		// decided not to" -- and the inference was wrong twice.
		theApp->browsemanager->Fail(this);
		return;
	case EContactResult::Contacting:
		break;
	}
}

void CUpDownClient::ProcessSharedFileList(const uint8_t *pachPacket, uint32 nSize, wxString &pszDirectory)
{
	if (theApp->browsemanager->SearchIdFor(this) == 0) {
		return;
	}
	theApp->searchlist->ProcessSharedFileList(pachPacket, nSize, this, nullptr, pszDirectory);
	// A listing arrived, so the browse is alive and one step further along. Both protocol forms
	// report here, and completion is decided in one place from the count -- the flat form used
	// to have nothing mark it at all.
	theApp->browsemanager->OnListingReceived(this, ::GetTickCount64());
}

void CUpDownClient::ResetFileStatusInfo()
{
	m_nPartCount = 0;

	if (m_reqfile) {
		m_reqfile->UpdatePartsFrequency(this, false);
	}
	m_downPartStatus.clear();

	m_clientFilename.Clear();

	m_bCompleteSource = false;
	m_dwLastAskedTime = 0;
	m_iRating = 0;
	m_strComment.Clear();

	if (m_pReqFileAICHHash != NULL) {
		delete m_pReqFileAICHHash;
		m_pReqFileAICHHash = NULL;
	}
}

wxString CUpDownClient::GetUploadFileInfo()
{
	// build info text and display it
	wxString sRet;
	sRet = wxString(CFormat(_("NickName: %s ID: %u")) % GetUserName() % GetUserIDHybrid()) + " ";
	if (m_reqfile) {
		sRet += CFormat(_("Requested: %s\n")) % m_reqfile->GetFileName();
		sRet += CFormat(wxPLURAL(
				"Filestats for this session: Accepted %d of %d request, %s transferred\n",
				"Filestats for this session: Accepted %d of %d requests, %s transferred\n",
				m_reqfile->statistic.GetRequests())) %
			m_reqfile->statistic.GetAccepts() % m_reqfile->statistic.GetRequests() %
			CastItoXBytes(m_reqfile->statistic.GetTransferred());
		sRet += CFormat(wxPLURAL(
				"Filestats for all sessions: Accepted %d of %d request, %s transferred\n",
				"Filestats for all sessions: Accepted %d of %d requests, %s transferred\n",
				m_reqfile->statistic.GetAllTimeRequests())) %
			m_reqfile->statistic.GetAllTimeAccepts() % m_reqfile->statistic.GetAllTimeRequests() %
			CastItoXBytes(m_reqfile->statistic.GetAllTimeTransferred());
	} else {
		sRet += _("Requested unknown file");
	}
	return sRet;
}

// Sends a packet, establishing a connection first if needed. Options used: ignore max
// connections, control packet, delete packet. If it returns false it is _possible_ that
// this client object was deleted, because the connection try failed.
bool CUpDownClient::SafeSendPacket(CPacket *packet)
{
	if (IsConnected()) {
		SendPacket(packet, true);
		return true;
	} else {
		m_WaitingPackets_list.push_back(packet);
		return TryToConnect(true);
	}
}

void CUpDownClient::SendPublicKeyPacket()
{
	// send our public key to the client who requested it
	wxCHECK2(m_socket != NULL, return);
	wxCHECK2(credits != NULL, return);
	wxCHECK2(m_SecureIdentState == IS_KEYANDSIGNEEDED, return);

	if (!theApp->CryptoAvailable())
		return;

	CMemFile data;
	data.WriteUInt8(theApp->clientcredits->GetPubKeyLen());
	data.Write(theApp->clientcredits->GetPublicKey(), theApp->clientcredits->GetPubKeyLen());
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_PUBLICKEY);

	theStats::AddUpOverheadOther(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_PUBLICKEY to " + GetFullIP());
	SendPacket(packet, true, true);
	m_SecureIdentState = IS_SIGNATURENEEDED;
}

void CUpDownClient::SendSignaturePacket()
{
	// signate the public key of this client and send it
	wxCHECK2(m_socket != NULL, return);
	wxCHECK2(credits != NULL, return);
	wxCHECK2(m_SecureIdentState != 0, return);

	if (!theApp->CryptoAvailable()) {
		return;
	}
	if (credits->GetSecIDKeyLen() == 0) {
		return; // We don't have his public key yet, will be back here later
	}
	// do we have a challenge value received (actually we should if we are in this function)
	if (credits->m_dwCryptRndChallengeFrom == 0) {
		AddDebugLogLineN(logClient,
			wxString("Want to send signature but challenge value is invalid - User ") +
				GetUserName());
		return;
	}
	// Only a real IPv4 endpoint can supply the unchanged SecureIdent v2 wire value.
	uint32 peerIPv4 = 0;
	const bool hasIPv4 = SecIdent::PeerIPv4(GetUserAddress(), peerIPv4);
	const SecIdent::Version version = SecIdent::SignatureVersion(m_bySupportSecIdent, hasIPv4);
	if (version == SecIdent::Unavailable) {
		return; // No mutually usable version; do not send v1 to a v2-only peer.
	}
	const bool bUseV2 = version == SecIdent::V2;

	uint8 byChaIPKind = 0;
	uint32 ChallengeIP = 0;
	if (bUseV2) {
		if (::IsLowID(theApp->GetED2KID())) {
			// we cannot do not know for sure our public ip, so use the remote clients one
			ChallengeIP = peerIPv4;
			byChaIPKind = CRYPT_CIP_REMOTECLIENT;
		} else {
			ChallengeIP = theApp->GetED2KID();
			byChaIPKind = CRYPT_CIP_LOCALCLIENT;
		}
	}
	// end v2
	uint8_t achBuffer[250];

	uint8 siglen =
		theApp->clientcredits->CreateSignature(credits, achBuffer, 250, ChallengeIP, byChaIPKind);
	wxCHECK2(siglen != 0, return);

	CMemFile data;
	data.WriteUInt8(siglen);
	data.Write(achBuffer, siglen);
	if (bUseV2) {
		data.WriteUInt8(byChaIPKind);
	}

	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_SIGNATURE);

	theStats::AddUpOverheadOther(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_SIGNATURE to " + GetFullIP());
	SendPacket(packet, true, true);
	m_SecureIdentState = IS_ALLREQUESTSSEND;
}

void CUpDownClient::ProcessPublicKeyPacket(const uint8_t *pachPacket, uint32 nSize)
{
	theApp->clientlist->AddTrackClient(this);

	wxCHECK2(m_socket != NULL, return);
	wxCHECK2(credits != NULL, return);
	if (pachPacket[0] != nSize - 1) {
		AddDebugLogLineN(logClient,
			CFormat("Inconsistent packet size (%d != %d)") % pachPacket[0] % (nSize - 1));
		return;
	}
	if (nSize == 0) {
		AddDebugLogLineN(logClient, "Invalid packet size (0)");
		return;
	}
	if (nSize > 250) {
		AddDebugLogLineN(logClient, CFormat("Invalid packet size (%d > 250)") % nSize);
		return;
	}
	if (!theApp->CryptoAvailable())
		return;
	// the function will handle everything (multiple key etc)
	if (credits->SetSecureIdent(pachPacket + 1, pachPacket[0])) {
		// if this client wants a signature, now we can send him one
		if (m_SecureIdentState == IS_SIGNATURENEEDED) {
			SendSignaturePacket();
		} else if (m_SecureIdentState == IS_KEYANDSIGNEEDED) {
			// something is wrong
			AddDebugLogLineN(logClient,
				"Invalid State error: IS_KEYANDSIGNEEDED in ProcessPublicKeyPacket");
		}
	} else {
		AddDebugLogLineN(logClient, "Failed to use new received public key");
	}
}

void CUpDownClient::ProcessSignaturePacket(const uint8_t *pachPacket, uint32 nSize)
{
	// here we spread the good guys from the bad ones ;)

	wxCHECK2(m_socket != NULL, return);
	wxCHECK2(credits != NULL, return);
	if (nSize == 0) {
		AddDebugLogLineN(logClient, "Invalid packet size (0)");
		return;
	}
	if (nSize > 250) {
		AddDebugLogLineN(logClient, CFormat("Invalid packet size (%d > 250)") % nSize);
		return;
	}

	uint32 peerIPv4 = 0;
	const bool hasIPv4 = SecIdent::PeerIPv4(GetUserAddress(), peerIPv4);
	uint8 byChaIPKind;
	if (pachPacket[0] == nSize - 1)
		byChaIPKind = 0;
	else if (pachPacket[0] == nSize - 2 && (m_bySupportSecIdent & SecIdent::V2) > 0 &&
		 hasIPv4) // v2 requires the IPv4 endpoint used by VerifyIdent
		byChaIPKind = pachPacket[nSize - 1];
	else {
		// Unknown or invalid format
		AddDebugLogLineN(logClient, "Invalid or unknown challenge format - ignoring");
		return;
	}

	if (!theApp->CryptoAvailable())
		return;

	// we accept only one signature per IP, to avoid floods which need a lot cpu time for cryptfunctions
	if (m_signatureGuard.IsRepeat(GetUserAddress())) {
		AddDebugLogLineN(logClient, "received multiple signatures from one client");
		return;
	}
	// also make sure this client has a public key
	if (credits->GetSecIDKeyLen() == 0) {
		AddDebugLogLineN(logClient, "received signature for client without public key");
		return;
	}
	// and one more check: did we ask for a signature and sent a challenge packet?
	if (m_secIdentChallenge == 0) {
		AddDebugLogLineN(logClient,
			"received signature for client with invalid challenge value - User " + GetUserName());
		return;
	}

	uint32 ownIPAsSeen = 0;
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	// Over uTP or QUIC the peer saw our UDP address, which a TCP/UDP split NAT makes differ.
	if (hasIPv4 && m_socket->HasTransport() && theApp->clientudp != nullptr) {
		ownIPAsSeen = theApp->clientudp->IdentUdpIP();
	}
#endif
	// cppcheck-suppress duplicateBranch
	if (theApp->clientcredits->VerifyIdent(credits,
		    m_secIdentChallenge,
		    pachPacket + 1,
		    pachPacket[0],
		    GetUserAddress(),
		    byChaIPKind,
		    ownIPAsSeen)) {
		m_provenIdentity.Set(GetUserHash(), GetUserAddress());
		UpdateFriendLink();
		AddDebugLogLineN(logClient,
			CFormat("'%s' has passed the secure identification, V2 State: %i") % GetUserName() %
				byChaIPKind);
	} else {
		AddDebugLogLineN(logClient,
			CFormat("'%s' has failed the secure identification, V2 State: %i") % GetUserName() %
				byChaIPKind);
	}

	m_signatureGuard.Note(GetUserAddress());
}

void CUpDownClient::SendSecIdentStatePacket()
{
	wxCHECK2(credits != NULL, return);

	// check if we need public key and signature
	uint8 nValue = 0;
	if (theApp->CryptoAvailable()) {
		if (credits->GetSecIDKeyLen() == 0) {
			nValue = IS_KEYANDSIGNEEDED;
		} else if (!m_signatureGuard.IsRepeat(GetUserAddress())) {
			nValue = IS_SIGNATURENEEDED;
		}
	}
	if (nValue == 0) {
		AddDebugLogLineN(logClient, "Not sending SecIdentState Packet, because State is Zero");
		return;
	}
	// When both sides greet on one connection, the peer's hello and its hello answer each bring us
	// here. The signature for the first challenge is on its way by then: a second one would replace
	// that challenge, and the signature would fail.
	if (m_secIdentChallenge != 0) {
		return;
	}
	// crypt: send random data to sign. 0 means no challenge.
	uint32 dwRandom = GetRandomUint32();
	if (dwRandom == 0) {
		dwRandom = 1;
	}
	m_secIdentChallenge = dwRandom;

	CMemFile data;
	data.WriteUInt8(nValue);
	data.WriteUInt32(dwRandom);
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_SECIDENTSTATE);

	theStats::AddUpOverheadOther(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_SECIDENTSTATE to " + GetFullIP());
	SendPacket(packet, true, true);
}

void CUpDownClient::ProcessSecIdentStatePacket(const uint8_t *pachPacket, uint32 nSize)
{
	if (nSize != 5) {
		return;
	}

	wxCHECK2(credits, return);

	CMemFile data(pachPacket, nSize);

	switch (data.ReadUInt8()) {
	case 0:
		m_SecureIdentState = IS_UNAVAILABLE;
		break;
	case 1:
		m_SecureIdentState = IS_SIGNATURENEEDED;
		break;
	case 2:
		m_SecureIdentState = IS_KEYANDSIGNEEDED;
		break;
	default:
		return;
	}

	credits->m_dwCryptRndChallengeFrom = data.ReadUInt32();
}

void CUpDownClient::InfoPacketsReceived()
{
	// indicates that both Information Packets has been received
	// needed for actions, which process data from both packets
	wxASSERT(m_byInfopacketsReceived == IP_BOTH);
	m_byInfopacketsReceived = IP_NONE;

	if (SecIdent::SignatureVersion(m_bySupportSecIdent, HasPeerIPv4()) != SecIdent::Unavailable) {
		SendSecIdentStatePacket();
	}
}

bool CUpDownClient::CheckHandshakeFinished() const
{
	if (m_bHelloAnswerPending) {
		// this triggers way too often.. need more time to look at this -> only create a warning
		// The reason for this is that 2 clients are connecting to each other at the same time..
		AddDebugLogLineN(logClient, "Handshake not finished while processing packet.");
		return false;
	}

	return true;
}

wxString CUpDownClient::GetClientFullInfo()
{
	if (m_clientVerString.IsEmpty()) {
		ReGetClientSoft();
	}

	return CFormat("Client %s on IP:Port %s:%d using %s %s %s") %
	       (m_Username.IsEmpty() ? wxString(_("Unknown")) : m_Username) % GetFullIP() % GetUserPort() %
	       m_clientSoftString % m_clientVerString % m_strModVersion;
}

wxString CUpDownClient::GetClientShortInfo()
{
	if (m_clientVerString.IsEmpty()) {
		ReGetClientSoft();
	}

	return CFormat("'%s' (%s %s %s)") % (m_Username.IsEmpty() ? wxString(_("Unknown")) : m_Username) %
	       m_clientSoftString % m_clientVerString % m_strModVersion;
}

void CUpDownClient::SendPublicIPRequest()
{
	if (IsConnected()) {
		CPacket *packet = new CPacket(OP_PUBLICIP_REQ, 0, OP_EMULEPROT);
		theStats::AddUpOverheadOther(packet->GetPacketSize());
		AddDebugLogLineN(logLocalClient, "Local Client: OP_PUBLICIP_REQ to " + GetFullIP());
		SendPacket(packet, true);
		m_fNeedOurPublicIP = true;
	}
}

void CUpDownClient::ProcessPublicIPAnswer(const uint8_t *pbyData, uint32 uSize)
{
	if (uSize != 4) {
		throw wxString("Wrong Packet size on Public IP answer");
	}
	uint32 dwIP = PeekUInt32(pbyData);
	if (m_fNeedOurPublicIP == true) { // did we?
		m_fNeedOurPublicIP = false;
		// Ignore local ip on GetPublicIP (could be wrong)
		uint32 answerer = 0;
		if (theApp->GetPublicIP(true) == 0 && m_socket != nullptr &&
			m_socket->GetPeerAddress().ToIPv4NetworkOrder(answerer)) {
			const uint32 agreed = PublicIPAnswerVotes().Add(answerer, dwIP, theApp->GetED2KID());
			if (agreed != 0) {
				AddDebugLogLineN(logClient,
					"Two /16 networks confirm our IP " + Uint32toStringIP(agreed));
				theApp->SetPublicIP(agreed);
			}
		}
	}
}

bool CUpDownClient::IsConnected() const
{
	return m_socket && m_socket->IsConnected();
}

bool CUpDownClient::SendPacket(CPacket *packet, bool delpacket, bool controlpacket)
{
	if (m_socket) {
#ifdef ENABLE_IPV6
		SendPendingIPv6Change();
#endif
		m_socket->SendPacket(packet, delpacket, controlpacket);
		return true;
	} else {
		AddLogLineN(LOG_DIAGNOSTIC("CAUGHT DEAD SOCKET IN SENDPACKET()"));
		return false;
	}
}

#ifdef ENABLE_IPV6
void CUpDownClient::MarkIPv6ChangeNotificationPending()
{
	if (HasModIPv6() && IsConnected() && m_ipv6ChangeHelloComplete) {
		m_pendingIPv6Change = true;
	}
}

void CUpDownClient::MarkIPv6ChangeConnectionReady()
{
	m_ipv6ChangeHelloComplete = true;
}

void CUpDownClient::SendPendingIPv6Change()
{
	if (!m_pendingIPv6Change) {
		return;
	}

	const std::optional<CNetworkAddress> advertised = AdvertisedIPv6ForPeers();
	if (!ShouldSendPendingIPv6Change(m_pendingIPv6Change,
		    HasModIPv6(),
		    IsConnected(),
		    m_ipv6ChangeHelloComplete,
		    advertised)) {
		return;
	}

	uint8_t payload[16];
	if (!EncodeIPv6ChangePayload(*advertised, payload)) {
		return;
	}

	CMemFile data;
	data.Write(payload, sizeof(payload));
	CPacket *change = new CPacket(data, OP_EDONKEYPROT, OP_CHANGE_CLIENT_IP);
	theStats::AddUpOverheadOther(change->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_CHANGE_CLIENT_IP to " + GetFullIP());
	m_socket->SendPacket(change, true, true);
	m_pendingIPv6Change = false;
}
#endif

float CUpDownClient::TickDownloadAndMeasure()
{
	// lfroen: in daemon it actually can happen
	wxASSERT(m_socket);

	if (m_writeBufferBlocked && m_PendingBlocks_list.empty() && m_DownloadBlocks_list.empty() &&
		GetDownloadState() == DS_DOWNLOADING) {
		SendBlockRequests();
	}
	float kBpsClient = CalculateKBpsDown();

	if (m_socket) {
		// Wake the socket if it suspended last tick because the global
		// CDownloadBandwidthThrottler bucket was empty -- this is the per-tick poke that lets
		// paused reads retry against the freshly refilled budget.
		m_socket->WakeIfPaused();
	} else {
		AddLogLineNS(CFormat(LOG_DIAGNOSTIC(
				     "CAUGHT DEAD SOCKET IN TICKDOWNLOADANDMEASURE() WITH SPEED %f")) %
			     kBpsClient);
	}

	return kBpsClient;
}

void CUpDownClient::SetUserIDHybrid(uint32 nUserID)
{
	theApp->clientlist->UpdateClientID(this, nUserID);

	m_nUserIDHybrid = nUserID;
}

void CUpDownClient::SetIP(uint32 val)
{
	SetUserAddress(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(val));
}

#ifdef ENABLE_IPV6
void CUpDownClient::UpdateModIPv6(const CNetworkAddress &address)
{
	wxASSERT(address.IsGloballyRoutableIPv6());
	if (!address.IsGloballyRoutableIPv6()) {
		return;
	}
	md4cpy(m_modIPv6, address.GetOctets().data());
	m_hasModIPv6 = true;
	// The source's own word; the merge that takes one from a copy marks it again.
	m_modIPv6FromRecord = false;
}
#endif

CNetworkAddress CUpDownClient::GetAdvertisedIPv6() const
{
#ifdef ENABLE_IPV6
	if (m_hasModIPv6 && !m_modIPv6FromRecord) {
		return CNetworkAddress::FromIPv6Bytes(m_modIPv6);
	}
#endif
	return CNetworkAddress::Absent();
}

CNetworkAddress CUpDownClient::GetConductAddress() const
{
	return PeerAddressing::ConductAddress(
		m_socket != nullptr ? m_socket->GetPeerAddress() : CNetworkAddress::Absent(),
		GetUserAddress(),
		m_identityFromFallback);
}

CNetworkAddress CUpDownClient::GetDisplayIPv6() const
{
	return PeerAddressing::DisplayIPv6(
		m_socket != nullptr ? m_socket->GetPeerAddress() : CNetworkAddress::Absent(),
		GetUserAddress());
}

bool CUpDownClient::HasPeerIPv4() const
{
	// The user address stays absent until the peer's hello, so an outbound connection has to
	// ask the address it dialled, or it would advertise SecIdent v1 to an IPv4 peer.
	uint32 peerIPv4 = 0;
	return SecIdent::PeerIPv4(SecIdent::PeerAddressForV2(m_socket != nullptr ? m_socket->GetPeerAddress()
										 : CNetworkAddress::Absent(),
					  GetUserAddress(),
					  GetConnectAddress()),
		peerIPv4);
}

void CUpDownClient::SetUserAddress(const CNetworkAddress &address)
{
	const PeerAddressing::PeerIdentity moved =
		PeerAddressing::IdentityAfterMove({ m_userAddress, m_helloIPv6Alias }, address);
	theApp->clientlist->UpdateClientIP(this, moved.user);
	m_helloIPv6Alias = moved.alias;
	m_userAddress = moved.user;
	m_connectAddress = moved.user;
	m_FullUserIP = moved.user.ToIPv4NetworkOrderOrZero();
	// Here as well as in SetUserHash(): a hello sets the hash first and the address
	// last, so this is the point at which an inbound client knows both.
	AdoptProvisionalChatSession();
}

/**
 * Claim a provisional session waiting at this peer's route.
 *
 * A provisional session is keyed on a route because nothing better was known when the user opened
 * it. Promotion otherwise runs only from the client that carries the binding, which is the client
 * that dialled. A peer that identifies through any other object -- an inbound connection arriving
 * while our attempt is still pending, or after it failed -- would leave that session provisional
 * forever, and its first message would open a second transcript beside the tab the user is already
 * looking at. Both directions shared one tab before sessions were keyed on identity.
 *
 * The route is the only identity a provisional session has, so a stranger reaching the same
 * endpoint is adopted by it. That is the same trade the provisional state already makes, and it
 * ends the moment either side is identified. A session that carries a hash is never claimed here:
 * CChatPeer only compares routes when neither side has one.
 */
void CUpDownClient::AdoptProvisionalChatSession()
{
	if (!HasValidHash() || !m_chatPeer.IsEmpty() || theApp->chatsessions == nullptr) {
		return;
	}
	CChatPeer route(CMD4Hash(), GetUserAddress(), GetUserPort());
	if (route.IsEmpty() || !theApp->chatsessions->Find(route)) {
		return;
	}
	// Kept for the notification: promotion writes the hash into the handle above.
	const CChatPeer oldPeer(CMD4Hash(), route.Address(), route.Port());
	if (!theApp->chatsessions->Promote(route, GetUserHash())) {
		return;
	}
	m_chatPeer = route;
	Notify_ChatRekeySession(oldPeer, m_chatPeer);
}

void CUpDownClient::SetUserHash(const CMD4Hash &userhash)
{
	theApp->clientlist->UpdateClientHash(this, userhash);

	m_UserHash = userhash;

	ValidateHash();
	if (!m_chatPeer.IsEmpty() && HasValidHash() && theApp->chatsessions) {
		// Promotion mutates shared handles; preserve the route key for GUI tabs.
		const CChatPeer oldPeer(m_chatPeer.Hash(), m_chatPeer.Address(), m_chatPeer.Port());
		if (!theApp->chatsessions->Promote(m_chatPeer, userhash)) {
			// A stale friend route reached somebody else. Do not deliver the
			// queued text or attach the stranger to the friend's transcript.
			m_pendingMessage.Clear();
			Notify_ChatConnResult(false, m_chatPeer, "");
			SetChatState(MS_NONE);
			m_chatPeer = CChatPeer();
		} else if (oldPeer != m_chatPeer) {
			Notify_ChatRekeySession(oldPeer, m_chatPeer);
		}
	} else {
		// No binding, but the address may already be known: a client identified
		// after its route was learned reaches the provisional session from here.
		AdoptProvisionalChatSession();
	}
}

EUtf8Str CUpDownClient::GetUnicodeSupport() const
{
	return m_bUnicodeSupport ? utf8strRaw : utf8strNone;
}

void CUpDownClient::SetSpammer(bool bVal)
{
	if (bVal) {
		Ban();
	} else if (IsBanned() && m_fIsSpammer) {
		UnBan();
	}
	m_fIsSpammer = bVal;
}

uint8 CUpDownClient::GetSecureIdentState()
{
	if (m_SecureIdentState != IS_UNAVAILABLE) {
		if (!SecIdentSupRec) {
			// This can be caused by a 0.30x based client which sends the old style Hello packet
			// and the mule info packet, but sends a secure ident state packet between them, after
			// a hello but before we have the SUI capabilities. A misbehaving client, but it does
			// no harm to use this SUI state: if they report no SUI it will not be used, and if
			// they report using SUI on the mule info packet, it is fine to use it.

			AddDebugLogLineN(logClient,
				"A client sent secure ident state before telling us the SUI capabilities");
			AddDebugLogLineN(logClient, "Client info: " + GetClientFullInfo());
			AddDebugLogLineN(
				logClient, "This client won't be disconnected, but it should be. :P");
		}
	}

	return m_SecureIdentState;
}

void CUpDownClient::SendQueuedChat()
{
	if (GetChatState() == MS_CONNECTING) {
		if (ChatAwaitsPeer()) {
			return; // Called again after the hello, and after the signature.
		}
		SetChatState(MS_CHATTING);
	}
	if (GetChatState() == MS_CHATTING) {
		const wxString queued = m_pendingMessage;
		m_pendingMessage.Clear();
		const bool result = queued.IsEmpty() || SendChatMessage(queued);
		Notify_ChatConnResult(result, GetChatPeer(), queued);
	}
}

static void CountChatMessage(uint8 &count)
{
	if (count < 255) {
		++count;
	}
}

bool CUpDownClient::SendChatMessage(const wxString &message)
{
	if (GetChatCaptchaState() == CA_CAPTCHARECV) {
		m_nChatCaptchaState = CA_SOLUTIONSENT;
	} else if (GetChatCaptchaState() != CA_SOLUTIONSENT) {
		m_nChatCaptchaState = CA_ACCEPTING;
	}

	SetSpammer(false);
	CountChatMessage(m_chat.sent);
	// Already connecting?
	if (GetChatState() == MS_CONNECTING) {
		// Queue all messages till we're able to send them (or discard them)
		if (!m_pendingMessage.IsEmpty()) {
			m_pendingMessage += "\n";
		} else {
			// There must be a message to send
			// - except if we got disconnected. No need to assert therefore.
		}
		m_pendingMessage += message;
		return false;
	}
	if (IsConnected()) {
		if (HasWrongKeyOfFriend()) {
			return false;
		}
		if (ChatAwaitsPeer()) {
			m_pendingMessage = message;
			SetChatState(MS_CONNECTING);
			return false;
		}
		// If we are already connected when we send the first message,
		// we have to update the chat status.
		SetChatState(MS_CHATTING);
		CountChatMessage(m_connectionChat.sent);
		SendChatPacket(message);
		return true;
	} else {
		m_pendingMessage = message;
		SetChatState(MS_CONNECTING);
		// True to ignore "Too Many Connections"
		TryToConnect(true);
		return false;
	}
}

void CUpDownClient::SendChatPacket(const wxString &message)
{
	CMemFile data;
	data.WriteString(message, GetUnicodeSupport());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_MESSAGE);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_MESSAGE to " + GetFullIP());
	SendPacket(packet, true, true);
}

/* Kad stuff */

void CUpDownClient::SetBuddyID(const uint8_t *pucBuddyID, bool fromKad)
{
	m_bBuddyIdUseAmuleLayout = false;
	m_bBuddyCallbackUnanswered = false;
	m_bBuddyOtherLayoutTried = false;
	// A source published without a buddy hash reaches us as 16 zero bytes. Accepting that as an
	// ID sends the buddy route looking up the zero Kad ID, which belongs to no node.
	if (pucBuddyID == nullptr || CMD4Hash(pucBuddyID).IsEmpty()) {
		md4clr(m_achBuddyID);
		m_bBuddyIDValid = false;
		m_bBuddyIDFromKad = false;
		return;
	}
	m_bBuddyIDValid = true;
	m_bBuddyIDFromKad = fromKad;
	md4cpy(m_achBuddyID, pucBuddyID);
}

namespace
{
void MergeCountedSourceOrigins(unsigned &into, unsigned mask)
{
	if (MergeSourceOrigins(into, mask)) {
		theStats::AddSourceRouteEvent(ESourceRouteEvent::OriginGained);
	}
}
} // namespace

void CUpDownClient::AdoptSourceOrigins(unsigned mask)
{
	MergeCountedSourceOrigins(m_sourceFromMask, mask);
}

void CUpDownClient::AdoptSourceOriginsFor(const CPartFile *file, unsigned mask)
{
	// A client with no file restarts its origin when it takes this one (RestartSourceOrigin()).
	if (file != nullptr && m_reqfile == nullptr) {
		return;
	}
	if (file == nullptr || file == m_reqfile) {
		AdoptSourceOrigins(mask);
		return;
	}
	// No entry: this client is not queued for that file, so the channel is not this one's.
	const auto it = m_A4AF_list.find(const_cast<CPartFile *>(file));
	if (it != m_A4AF_list.end()) {
		MergeCountedSourceOrigins(it->second.sourceFromMask, mask);
	}
}

void CUpDownClient::AdoptKadBuddy(const CUpDownClient &duplicate)
{
	// Every merge ends in Safe_Delete() of the duplicate, and an incoming hello takes only this
	// much of it, so the channels it was seen on are taken here rather than with the routes.
	// This copy keeps its own ESourceFrom: the mask is the set, the field is where it came from.
	AdoptSourceOriginsFor(duplicate.GetRequestFile(), duplicate.GetSourceOriginMask());

	SSourceBuddy buddy = SourceBuddy();
	uint16 kadPort = GetKadPort();
	const SSourceBuddy incoming = duplicate.SourceBuddy();
	const SSourceBuddyMerge result = MergeSourceBuddy(buddy,
		kadPort,
		m_contact.failedRoutes,
		incoming,
		duplicate.GetKadPort(),
		duplicate.GetSourceFrom() == SF_KADEMLIA);
	const SKadBuddyMerge &merge = result.merge;
	if (result.tookKadEndpoint) {
		NatRendezvous::NoteKadEndpointChange(m_formerKadEndpoints,
			{ GetKadSourceIP(), GetKadPort() },
			{ duplicate.GetKadSourceIP(), duplicate.GetKadPort() });
	}
	if (merge.takeID) {
		SetBuddyID(buddy.id.data(), buddy.idFromKad);
	}
	m_nBuddyIP = buddy.ip;
	m_nBuddyPort = buddy.port;
	m_kadSourceIP = buddy.kadSourceIP;
	SetKadPort(kadPort);
	m_nBuddyCandidateIP = buddy.candidateIP;
	m_nBuddyCandidatePort = buddy.candidatePort;
	m_nBuddyCandidateKadIP = buddy.candidateKadIP;
	m_nBuddyCandidateKadPort = buddy.candidateKadPort;
	m_bBuddyCandidateIsFormer = buddy.candidateIsFormer;
	m_kadPointerMarked = buddy.pointerMarked;
	m_kadRecordIP = buddy.pointerRecordIP;
	m_kadRecordType = buddy.pointerRecordType;
	if (result.storedCandidate) {
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad buddy %s kept as a fallback for source %s, which uses %s") %
				Uint32_16toStringIP_Port(m_nBuddyCandidateIP, m_nBuddyCandidatePort) %
				GetUserHash().Encode() %
				Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()));
	}
	if (merge.takeID || merge.takeAddress) {
		wxString taken = "address";
		if (merge.takeID) {
			taken = merge.takeAddress ? "ID and address" : "ID";
		}
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad buddy %s taken from a duplicate of source %s, buddy now %s") % taken %
				GetUserHash().Encode() %
				Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()));
	}
}

std::vector<CDeadSourceKey> CUpDownClient::DeadSourceKeys() const
{
	// Stored fallbacks are left out: a route never tried may name another client now.
	std::vector<SStoredSourceRoute> failed;
#ifdef ENABLE_IPV6
	if (HasModIPv6() && m_unansweredIPv6Address.IsPresent() &&
		m_unansweredIPv6Address == CNetworkAddress::FromIPv6Bytes(m_modIPv6)) {
		SStoredSourceRoute advertised;
		advertised.address = m_unansweredIPv6Address;
		advertised.tcpPort = GetUserPort();
		advertised.kadPort = GetKadPort();
		failed.push_back(advertised);
	}
#endif
	return DeadSourceKeysFor(CurrentStoredRoute(), failed, m_formerDeadSourceKeys, m_otherHostKeys);
}

void CUpDownClient::AdoptContactRoutes(const CUpDownClient &duplicate)
{
	AdoptKadBuddy(duplicate);
	m_declaredNatTTransports |= duplicate.GetDeclaredNatTTransports();

	const SSourceRecord incomingRecord = duplicate.SourceRecord();
	const SStoredSourceRoute incomingRoute = StoredRouteOf(incomingRecord);
	SRouteMergeContext context;
	context.keptConnected = IsConnected();
	context.incomingFromOurServer =
		duplicate.GetSourceFrom() == SF_LOCAL_SERVER && theApp->serverconnect != nullptr &&
		theApp->serverconnect->IsLocalServer(duplicate.GetServerIP(), duplicate.GetServerPort());
#ifdef ENABLE_IPV6
	const CNetworkAddress &incoming = duplicate.GetUserAddress();
	context.keptHasAdvertisedIPv6 = HasModIPv6();
#endif
	const SSourceRouteMergeFacts facts = RouteMergeFactsOf(incomingRecord, context);

	// A chain may have moved this client to a fallback. The routes it goes back to after a failed
	// chain take the merge as decided on them, not on the fallback.
	std::optional<bool> startTakesAdvertisedIPv6;
	const std::optional<SSourceRoutes> chainStart = m_contact.chainStart.Routes();
	if (chainStart) {
		SSourceRoutes start = *chainStart;
		startTakesAdvertisedIPv6 = MergeSourceRoutes(start, facts, incomingRoute).takeAdvertisedIPv6;
		m_contact.chainStart.Update(start);
	}

	SSourceRecord record = SourceRecord();
	const SSourceRouteMerge merge = MergeRecordRoutes(record,
		incomingRecord,
		facts,
		chainStart ? &*chainStart : nullptr,
		m_contact.route,
		m_contact.refreshedRoutes);
	ApplySourceRecord(record);

	wxString taken;
	bool tookRoute = merge.takeServerRoute || merge.replaceWithHighID || merge.takeDirectCallback;
	bool keptFallback = merge.storeServerCandidate || merge.takeLastResortIPv4;
	if (merge.keepOldHighIDAsLastResort) {
		taken += " (old HighID kept as the last-resort IPv4)";
	}
	if (merge.keepOldServerRouteAsCandidate) {
		taken += " (old server route kept as a fallback)";
	}
	if (merge.takeServerRoute) {
		taken += " server callback";
	}
	if (merge.storeServerCandidate) {
		taken += " fallback server route";
	}
	if (merge.replaceWithHighID) {
		taken += " HighID address from our server";
	}
	if (merge.takeLastResortIPv4) {
		taken += " last-resort IPv4";
	}
	if (merge.takeDirectCallback) {
		taken += " direct callback";
	}
#ifdef ENABLE_IPV6
	// The advertised IPv6 outlives the chain, so the routes it started from decide it.
	if (startTakesAdvertisedIPv6.value_or(merge.takeAdvertisedIPv6)) {
		UpdateModIPv6(incoming);
		m_modIPv6FromRecord = true;
		taken += " IPv6";
		tookRoute = true;
	} else if (merge.takeLastResortIPv6) {
		taken += " last-resort IPv6";
		keptFallback = true;
	}
#endif
	// A taken route keeps the old one as a fallback, so a merge counts once.
	if (tookRoute) {
		theStats::AddSourceRouteEvent(ESourceRouteEvent::MergeTookRoute);
	} else if (keptFallback) {
		theStats::AddSourceRouteEvent(ESourceRouteEvent::MergeKeptFallback);
	}
	if (!taken.IsEmpty()) {
		AddDebugLogLineN(logSourceRoutes,
			CFormat("Contact routes taken from a duplicate of source %s:%s") %
				GetUserHash().Encode() % taken);
	}
}

uint8_t CUpDownClient::GetSourceExchangeOptions(bool peerDeclaresNatT) const
{
	return ExtSX::WithSourceNatT(GetCryptOptions(),
		m_modCapabilities.SupportsNatTraversal(),
		m_modCapabilities.SupportsNatTraversalQuic(),
		peerDeclaresNatT);
}

ExtSX::SRecord CUpDownClient::GetExtendedSourceRecord(
	const ExtSX::SAddressFilter &filter, bool peerDeclaresNatT) const
{
	ExtSX::SRecord record;
	record.hybridID = GetUserIDHybrid();
	record.port = GetUserPort();
	record.serverIP = GetServerIP();
	record.serverPort = GetServerPort();
	if (HasValidHash()) {
		record.userHash = GetUserHash();
	}
	// Only the address the source advertised itself in a hello; one from a third party, even one
	// taken from another source list, is not passed on.
	if (HasModIPv6() && !m_modIPv6FromRecord) {
		ExtSX::Bytes16 ipv6;
		std::copy_n(GetModIPv6(), ipv6.size(), ipv6.begin());
		record.ipv6 = ipv6;
	}
	const uint8_t connectOptions =
		static_cast<uint8_t>(GetSourceExchangeOptions(peerDeclaresNatT) |
				     (SupportsDirectUDPCallback() ? uint8_t{ 0x08 } : uint8_t{ 0 }));
	if (connectOptions != 0) {
		record.connectOptions = connectOptions;
	}
	if (HasLowID()) {
		if (SupportsDirectUDPCallback()) {
			record.callbackIP = GetIP();
			record.udpPort = GetUDPPort();
			record.kadPort = GetKadPort();
		}
		record.buddyIP = GetBuddyIP();
		record.buddyPort = GetBuddyPort();
		if (IsBuddyIDFromKad()) {
			ExtSX::Bytes16 id;
			std::copy_n(GetBuddyID(), id.size(), id.begin());
			record.buddyID = id;
		}
	}
	ExtSX::SanitizeRoute(record, filter);
	ExtSX::WriteNoIPv4AsSentinel(record);
	return record;
}

ExtSX::SAddressFilter MakeExtendedSourceAddressFilter()
{
	ExtSX::SAddressFilter filter;
	filter.acceptIPv4 = [](uint32_t ip) {
		return IsGoodIP(ip, thePrefs::FilterLanIPs()) && !theApp->ipfilter->IsFiltered(ip) &&
		       !theApp->clientlist->IsBannedClient(ip);
	};
	filter.acceptIPv6 = [](const ExtSX::Bytes16 &bytes) {
		const CNetworkAddress address = CNetworkAddress::FromIPv6Bytes(bytes.data());
		return PeerAddressing::IsUsableTagIdentity(address) &&
		       !theApp->clientlist->IsBannedClient(address);
	};
	return filter;
}

bool CUpDownClient::SwitchToBuddyCandidate()
{
	// A source with the pointer route has one buddy ID layout, so each buddy is asked once.
	const bool layoutsTried = m_bBuddyOtherLayoutTried || UsesKadPointerRoute();
	if (!ShouldSwitchToBuddyCandidate(m_nBuddyCandidateIP != 0,
		    m_bBuddyCallbackUnanswered,
		    m_bBuddyCandidateIsFormer,
		    layoutsTried)) {
		return false;
	}
	const bool returning = m_bBuddyCandidateIsFormer;
	AddDebugLogLineN(logKadBuddy,
		CFormat("Kad buddy %s of source %s did not pass on a callback, switching %s %s") %
			Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()) % GetUserHash().Encode() %
			(returning ? "back to" : "to") %
			Uint32_16toStringIP_Port(m_nBuddyCandidateIP, m_nBuddyCandidatePort));
	const uint32 leftIP = GetBuddyIP();
	const uint16 leftPort = GetBuddyPort();
	const uint32 leftKadIP = GetKadSourceIP();
	const uint16 leftKadPort = GetKadPort();
	SetBuddyIP(m_nBuddyCandidateIP);
	SetBuddyPort(m_nBuddyCandidatePort);
	// The source is where the record that named this buddy says it is.
	if (m_nBuddyCandidateKadIP != 0 && m_nBuddyCandidateKadPort != 0) {
		SetKadSourceIP(m_nBuddyCandidateKadIP);
		SetKadPort(m_nBuddyCandidateKadPort);
	}
	const bool keepLeft = KeepsFormerBuddy(returning, layoutsTried);
	m_nBuddyCandidateIP = keepLeft ? leftIP : 0;
	m_nBuddyCandidatePort = keepLeft ? leftPort : 0;
	m_nBuddyCandidateKadIP = keepLeft ? leftKadIP : 0;
	m_nBuddyCandidateKadPort = keepLeft ? leftKadPort : 0;
	m_bBuddyCandidateIsFormer = keepLeft;
	// The first try through the new buddy keeps the current buddy ID layout (#1835). Back on the
	// former buddy, that is the layout it was not asked in, and the last one left.
	m_bBuddyCallbackUnanswered = false;
	m_bBuddyOtherLayoutTried = returning;
	return true;
}

bool CUpDownClient::UsesKadPointerRoute() const
{
	return ::UsesKadPointerRoute(SourceRecord(), thePrefs::IsKadBuddyPointerEnabled());
}

bool CUpDownClient::TakeKadPointerRoute()
{
	const SKadPointerNext next = KadPointerLookup::Cache().Next(KadPointerLookup::KeyOf(GetUserHash()),
		m_kadPointerNext,
		GetBuddyIP(),
		GetBuddyPort(),
		static_cast<uint32_t>(time(nullptr)));
	switch (next.step) {
	case EKadPointerStep::Look:
		if (!KadPointerLookup::Start(GetUserHash(), m_kadRecordIP)) {
			return DeferKadPointerLookup();
		}
		[[fallthrough]];
	case EKadPointerStep::Wait:
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad buddy %s of source %s did not pass on a callback, waiting for its "
				"pointer") %
				Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()) %
				GetUserHash().Encode());
		m_kadPointerWaiting = true;
		// Shown as the time left; the lookup is checked on every tick until then.
		m_kadCallbackRetryTime = ::GetTickCount64() + SEC2MS(KAD_POINTER_LOOKUP_SECONDS);
		return true;
	case EKadPointerStep::Use:
		m_kadPointerNext = next.next;
		UseKadPointerBuddy(next.buddy, GetBuddyIP());
		return true;
	case EKadPointerStep::Exhausted:
		break;
	}
	return false;
}

void CUpDownClient::UseKadPointerBuddy(const SKadPointerBuddy &buddy, uint32 askedIP)
{
	if (GetBuddyIP() == 0) {
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad source %s, record type %u, asking %s from its pointer") %
				GetUserHash().Encode() % m_kadRecordType %
				Uint32_16toStringIP_Port(buddy.ip, buddy.port));
	} else {
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad buddy %s of source %s did not pass on a callback, asking %s from its "
				"pointer") %
				Uint32_16toStringIP_Port(GetBuddyIP(), GetBuddyPort()) %
				GetUserHash().Encode() % Uint32_16toStringIP_Port(buddy.ip, buddy.port));
	}
	SetBuddyIP(buddy.ip);
	SetBuddyPort(buddy.port);
	SetBuddyID(buddy.id.data(), true);
	m_kadPointerBuddyAsked = true;
	m_bBuddyIdUseAmuleLayout = false;
	m_bBuddyCallbackUnanswered = false;
	m_bBuddyOtherLayoutTried = false;
	m_nBuddyCandidateIP = 0;
	m_nBuddyCandidatePort = 0;
	m_nBuddyCandidateKadIP = 0;
	m_nBuddyCandidateKadPort = 0;
	m_bBuddyCandidateIsFormer = false;
	m_kadCallbackRetryTime = Kademlia::KadCallbackRetryTime(m_kadCallbackSentTime, buddy.ip == askedIP);
}

bool CUpDownClient::UpdateKadPointerWait()
{
	if (!m_kadPointerWaiting) {
		return true;
	}
	const SKadPointerNext next = KadPointerLookup::Cache().Next(KadPointerLookup::KeyOf(GetUserHash()),
		m_kadPointerNext,
		GetBuddyIP(),
		GetBuddyPort(),
		static_cast<uint32_t>(time(nullptr)));
	if (next.step == EKadPointerStep::Wait) {
		return true;
	}
	m_kadPointerWaiting = false;
	if (next.step == EKadPointerStep::Use) {
		m_kadPointerNext = next.next;
		UseKadPointerBuddy(next.buddy, GetBuddyIP());
		return true;
	}
	// The lookup ended with no buddy to ask.
	m_kadCallbackRetryTime = 0;
	return KeepAfterKadPointerGaveNone();
}

bool CUpDownClient::KeepAfterKadPointerGaveNone()
{
	// The publisher may have no buddy yet: look again later.
	if (KeepForKadPointerRetry()) {
		return true;
	}
	// Or the buddy route has failed, as after any other.
	AddDebugLogLineN(logKadBuddy,
		"No buddy from the pointer of source " + GetUserHash().Encode() + ", its buddy route failed");
	m_contact.route = ESourceRoute::KadBuddy;
	const bool keep = KeepAfterRouteFailed();
	if (!keep) {
		RestoreChainStart();
		ResetContactRoutes();
	}
	m_contact.route = ESourceRoute::None;
	return keep;
}

CUpDownClient::EKadPointerFirst CUpDownClient::TakeKadPointerRouteFirst()
{
	const SKadPointerNext next = KadPointerLookup::Cache().Next(KadPointerLookup::KeyOf(GetUserHash()),
		m_kadPointerNext,
		0,
		0,
		static_cast<uint32_t>(time(nullptr)));
	switch (next.step) {
	case EKadPointerStep::Look:
		if (!KadPointerLookup::Start(GetUserHash(), m_kadRecordIP)) {
			DeferKadPointerLookup();
			return EKadPointerFirst::Deferred;
		}
		[[fallthrough]];
	case EKadPointerStep::Wait:
		AddDebugLogLineN(logKadBuddy,
			CFormat("Kad source %s has no buddy of its own, record type %u: waiting for its "
				"pointer") %
				GetUserHash().Encode() % m_kadRecordType);
		m_kadPointerWaiting = true;
		m_kadCallbackRetryTime = ::GetTickCount64() + SEC2MS(KAD_POINTER_LOOKUP_SECONDS);
		return EKadPointerFirst::Waiting;
	case EKadPointerStep::Use:
		m_kadPointerNext = next.next;
		UseKadPointerBuddy(next.buddy, 0);
		return EKadPointerFirst::Ask;
	case EKadPointerStep::Exhausted:
		break;
	}
	return EKadPointerFirst::None;
}

bool CUpDownClient::KeepForKadPointerRetry()
{
	if (!UsesKadPointerRoute()) {
		return false;
	}
	// Every buddy the pointer named failed: the next round looks it up again.
	if (KadPointerLookup::Cache().Spent(
		    KadPointerLookup::KeyOf(GetUserHash()), static_cast<uint32_t>(time(nullptr)))) {
		AddDebugLogLineN(logKadBuddy,
			"No buddy the pointer of source " + GetUserHash().Encode() +
				" names passed on a callback: its pointer is looked up again");
	}
	if (!ShouldRetryKadPointer(m_kadPointerMisses)) {
		return false;
	}
	++m_kadPointerMisses;
	AddDebugLogLineN(logKadBuddy,
		CFormat("No buddy from the pointer of source %s, record type %u: looking it up again at "
			"its next reask (%u of %u)") %
			GetUserHash().Encode() % m_kadRecordType % m_kadPointerMisses %
			KAD_POINTER_MAX_MISSES);
	// The reask interval is also how long a miss is cached (KadPointerLookup::Finished()), so
	// the next lookup can start then.
	WaitForKadPointerLookup(thePrefs::GetSourceReaskTime());
	return true;
}

bool CUpDownClient::DeferKadPointerLookup()
{
	AddDebugLogLineN(logKadBuddy,
		CFormat("Pointer lookup for source %s not started now, record type %u: trying again in "
			"%u s") %
			GetUserHash().Encode() % m_kadRecordType % KAD_POINTER_LOOKUP_SECONDS);
	// About when a running lookup ends and leaves room for this one. Not a miss.
	WaitForKadPointerLookup(SEC2MS(KAD_POINTER_LOOKUP_SECONDS));
	return true;
}

void CUpDownClient::WaitForKadPointerLookup(uint64 delayMs)
{
	// Every route is tried again then, and the pointer before the buddy the record named, which
	// has not passed on a callback.
	ResetContactRoutes();
	SetBuddyIP(0);
	SetBuddyPort(0);
	m_nBuddyCandidateIP = 0;
	m_nBuddyCandidatePort = 0;
	m_nBuddyCandidateKadIP = 0;
	m_nBuddyCandidateKadPort = 0;
	m_bBuddyCandidateIsFormer = false;
	m_kadPointerBuddyAsked = false;
	m_contact.route = ESourceRoute::None;
	SetDownloadState(DS_NONE);
	ResetLastAskedTime();
	// Shown as "Waiting to ask".
	m_kadCallbackRetryTime = ::GetTickCount64() + delayMs;
}

// Kad added by me

bool CUpDownClient::SendBuddyPing()
{
	RecordBuddyPingSent();
	CPacket *buddyPing = new CPacket(OP_BUDDYPING, 0, OP_EMULEPROT);
	theStats::AddUpOverheadKad(buddyPing->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_BUDDYPING to " + GetFullIP());
	return SafeSendPacket(buddyPing);
}

void CUpDownClient::SendBuddyRefresh()
{
	const uint64 now = ::GetTickCount64();
	if (m_buddyKadKey.IsEmpty() || m_buddyKadUDPPort == 0 || !Kademlia::CKademlia::IsRunning() ||
		Kademlia::CKademlia::GetUDPListener() == nullptr || !m_buddyRefresh.Due(now)) {
		return;
	}
	m_buddyRefresh.Sent(now);
	Kademlia::CKademlia::GetUDPListener()->SendBuddyRefresh(
		wxUINT32_SWAP_ALWAYS(GetIP()), m_buddyKadUDPPort, m_buddyKadKey);
}

/* Statistics */

void CUpDownClient::UpdateStats()
{
	if (m_lastClientSoft != m_clientSoft || m_lastClientVersion != m_nClientVersion ||
		m_lastOSInfo != m_sClientOSInfo) {
		if (m_lastClientSoft == SO_UNKNOWN) {
			theStats::RemoveUnknownClient();
		} else if (m_lastClientSoft != (uint32)(-1)) {
			theStats::RemoveKnownClient(m_lastClientSoft, m_lastClientVersion, m_lastOSInfo);
		}

		m_lastClientSoft = m_clientSoft;
		m_lastClientVersion = m_nClientVersion;
		m_lastOSInfo = m_sClientOSInfo;

		if (m_clientSoft == SO_UNKNOWN) {
			theStats::AddUnknownClient();
		} else {
			theStats::AddKnownClient(this);
		}
	}
}

// All five go through GetCurrentIdentState(), which is the one place that decides what a
// missing credits object means (IS_NOTAVAILABLE). Testing `credits &&` here instead made
// the boolean set unable to express that state: with credits still NULL -- its value from
// construction until the peer's user hash resolves -- every predicate answered false,
// including SUINotSupported(), while the accessor on the same object reported exactly
// IS_NOTAVAILABLE.
//
// Only SUINotSupported() changes behaviour: for the other four the guard was redundant,
// since a NULL credits yields IS_NOTAVAILABLE, which already compares unequal to the state
// each asks about.
bool CUpDownClient::IsIdentified() const
{
	return GetCurrentIdentState() == IS_IDENTIFIED;
}

SecIdent::HashProof CUpDownClient::GetHashProof() const
{
	if (credits == nullptr) {
		return SecIdent::HashProof::Missing; // No hello yet, so not even a hash.
	}
	const bool keyKnown = theApp->CryptoAvailable() && GetCurrentIdentState() != IS_NOTAVAILABLE;
	const bool signatureDue =
		m_secIdentChallenge != 0 &&
		SecIdent::SignatureVersion(m_bySupportSecIdent, HasPeerIPv4()) != SecIdent::Unavailable &&
		!m_signatureGuard.IsRepeat(GetUserAddress());
	return SecIdent::ProofOfHash(keyKnown, HasProvenIdentity(), signatureDue);
}

bool CUpDownClient::HasFriendHash() const
{
	return theApp->friendlist->LookupFriend(GetUserHash(), GetIP(), GetUserPort()) != nullptr;
}

bool CUpDownClient::IsProvenFriend() const
{
	return GetHashProof() == SecIdent::HashProof::Given && HasFriendHash();
}

bool CUpDownClient::IsUnprovenFriend() const
{
	return GetHashProof() != SecIdent::HashProof::Given && HasFriendHash();
}

bool CUpDownClient::IsFriendOnceProven() const
{
	return GetHashProof() == SecIdent::HashProof::Pending && HasFriendHash();
}

bool CUpDownClient::FailedAsFriend() const
{
	return IsUnprovenFriend() && m_signatureGuard.IsRepeat(GetUserAddress());
}

bool CUpDownClient::ChatAwaitsPeer() const
{
	return m_identityProofIsOld || IsFriendOnceProven();
}

bool CUpDownClient::MaySeeShares() const
{
	if (thePrefs::CanSeeShares() != vsfaFriends) {
		return thePrefs::CanSeeShares() == vsfaEverybody;
	}
	if (IsProvenFriend()) {
		return true;
	}
	if (HasFriendHash()) {
		AddDebugLogLineN(logClient,
			CFormat("'%s' (%s) has the user hash of a friend, but did not prove its identity") %
				GetUserName() % GetFullIP());
	}
	return false;
}

bool CUpDownClient::MaySeeSharesOnceProven() const
{
	return thePrefs::CanSeeShares() == vsfaFriends && IsFriendOnceProven();
}

bool CUpDownClient::MessagesAwaitProof() const
{
	return (thePrefs::IsAdvancedSpamfilterEnabled() || thePrefs::MustFilterMessages()) &&
	       IsFriendOnceProven();
}

bool CUpDownClient::IsChatting() const
{
	return m_byChatstate == MS_CHATTING && (m_connectionChat.sent != 0 || !IsUnprovenFriend());
}

bool CUpDownClient::IsBadGuy() const
{
	return GetCurrentIdentState() == IS_IDBADGUY;
}

bool CUpDownClient::SUIFailed() const
{
	return GetCurrentIdentState() == IS_IDFAILED;
}

bool CUpDownClient::SUINeeded() const
{
	return GetCurrentIdentState() == IS_IDNEEDED;
}

bool CUpDownClient::SUINotSupported() const
{
	return GetCurrentIdentState() == IS_NOTAVAILABLE;
}

uint64 CUpDownClient::GetDownloadedTotal() const
{
	return credits ? credits->GetDownloadedTotal() : 0;
}

uint64 CUpDownClient::GetUploadedTotal() const
{
	return credits ? credits->GetUploadedTotal() : 0;
}

double CUpDownClient::GetScoreRatio() const
{
	return credits ? credits->GetScoreRatio(GetUserAddress(), theApp->CryptoAvailable()) : 0;
}

double CUpDownClient::GetCreditRatio() const
{
	return credits ? credits->GetCreditRatio() : 0;
}

const wxString CUpDownClient::GetServerName() const
{
	wxString ret;
	wxString srvaddr = Uint32toStringIP(GetServerIP());
	CServer *cserver = theApp->serverlist->GetServerByAddress(srvaddr, GetServerPort());
	if (cserver) {
		ret = cserver->GetListName();
	} else {
		ret = _("Unknown");
	}

	return ret;
}

bool CUpDownClient::WantsStreamObfuscation() const
{
	return HasValidHash() && SupportsCryptLayer() && thePrefs::IsClientCryptLayerSupported() &&
	       (RequestsCryptLayer() || thePrefs::IsClientCryptLayerRequested());
}

bool CUpDownClient::ShouldReceiveCryptUDPPackets() const
{
	if (!WantsStreamObfuscation()) {
		return false;
	}
	const CNetworkAddress peer = GetConnectAddress().Unmapped();
	if (peer.IsIPv6()) {
		// The IPv6 key holds our advertised IPv6, never an IPv4; with no socket nothing can be keyed.
		return theApp->clientudp != nullptr && theApp->clientudp->CanKeyClientUdp(peer);
	}
	// The key holds the IP this peer sees us at, else our public IP, else a verified stream's
	// (ClientUdpKeyIP()).
	return theApp->clientudp != nullptr ? theApp->clientudp->ClientKeyIP(GetConnectIP()) != 0
					    : theApp->GetPublicIP(true) != 0;
}

#ifdef AMULE_UTP_TRANSPORT
bool CUpDownClient::ShouldObfuscateUtpFrames() const
{
	return WantsStreamObfuscation() && theApp->clientudp != nullptr &&
	       theApp->clientudp->CanKeyNatTUdp(GetConnectAddress());
}
#endif

void CUpDownClient::ProcessCaptchaRequest(CMemFile *data)
{
	const CChatPeer peer = GetChatPeer();
	// A CAPTCHA answers a text that this client got on this connection.
	if (GetChatCaptchaState() != CA_ACCEPTING || m_connectionChat.sent == 0 ||
		GetChatState() == MS_NONE || !theApp->chatsessions || !theApp->chatsessions->Find(peer)) {
		AddDebugLogLineN(logClient, "Received unexpected chat CAPTCHA request from " + GetFullIP());
		return;
	}
	// Reserved tags precede the bitmap; CMemFile/CTag reject truncated packets.
	const uint8 count = data->ReadUInt8();
	for (uint32 i = 0; i < count; ++i) {
		CTag tag(*data, true);
	}
	const auto size = data->GetLength() - data->GetPosition();
	const auto *image = data->GetRawBuffer() + data->GetPosition();
	if (!theApp->chatsessions->AddCaptchaChallenge(peer, image, size)) {
		AddDebugLogLineN(logClient, "Rejected invalid chat CAPTCHA from " + GetFullIP());
		return;
	}
	m_nChatCaptchaState = CA_CAPTCHARECV;
	m_chatCaptchaId = theApp->chatsessions->LastMsgId();
#ifndef AMULE_DAEMON
	if (theApp->amuledlg->m_chatwnd->IsIdValid(peer)) {
		wxMemoryInputStream stream(image, size);
		wxImage bitmap(stream, wxBITMAP_TYPE_BMP);
		if (bitmap.IsOk()) {
			auto *dialog = new CCaptchaDialog(theApp->amuledlg, bitmap, peer, m_chatCaptchaId);
			dialog->Show();
		}
	}
#endif
}

void CUpDownClient::ProcessCaptchaReqRes(uint8 status)
{
	const CChatPeer peer = GetChatPeer();
	const bool expected = GetChatCaptchaState() == CA_SOLUTIONSENT && GetChatState() != MS_NONE;
	if (!expected || status > 2) {
		AddDebugLogLineN(logClient,
			CFormat("Received unexpected chat CAPTCHA result (%u) from %s") % status %
				GetFullIP());
		return;
	}
	m_nChatCaptchaState = CA_NONE;
	if (theApp->chatsessions) {
		theApp->chatsessions->AddCaptchaResult(peer, status);
	}
#ifndef AMULE_DAEMON
	if (theApp->amuledlg->m_chatwnd->IsIdValid(peer)) {
		theApp->amuledlg->m_chatwnd->ShowCaptchaResult(peer, status == 0);
	}
#endif
}

// The core applies the same chat protection in both builds, before recording any message.
// NOLINTNEXTLINE(performance-unnecessary-value-param)
void CUpDownClient::ProcessChatMessage(wxString message)
{
	if (!HasValidHash()) {
		AddDebugLogLineN(logClient, "Chat unavailable until the peer supplies a valid hash.");
		return;
	}
	if (IsMessageFiltered(message)) {
		AddLogLineC(CFormat(_("Message filtered from '%s' (IP:%s)")) % GetUserName() % GetFullIP());
		return;
	}

	// advanced spamfilter check
	if (thePrefs::IsAdvancedSpamfilterEnabled() && thePrefs::IsChatCaptchaEnabled() &&
		!IsProvenFriend()) {
		// captcha checks outrank any further checks - if the captcha has been solved, we assume it's
		// not spam first check if we need to send a captcha request to this client
		if (GetChatCount().sent == 0 && GetChatCount().received == 0 &&
			GetChatCaptchaState() != CA_CAPTCHASOLVED) {
			// we have never sent a message to this client, and no message from him has ever
			// passed our filters
			if (GetChatCaptchaState() != CA_CHALLENGESENT) {
				// we also aren't currently expecting a captcha response
				if (m_fSupportsCaptcha) {
					// and he supports captcha, so send him one and store the message
					// (without showing for now)
					if (m_cCaptchasSent < 3) { // no more than 3 tries
						m_strCaptchaPendingMsg = message;
						wxMemoryOutputStream memstr;
						memstr.PutC(0); // no tags, for future use
						CCaptchaGenerator captcha(4);
						if (captcha.WriteCaptchaImage(memstr)) {
							m_strCaptchaChallenge = captcha.GetCaptchaText();
							m_nChatCaptchaState = CA_CHALLENGESENT;
							m_cCaptchasSent++;
							CMemFile fileAnswer(
								(uint8_t *)memstr.GetOutputStreamBuffer()
									->GetBufferStart(),
								memstr.GetLength());
							CPacket *packet = new CPacket(
								fileAnswer, OP_EMULEPROT, OP_CHATCAPTCHAREQ);
							theStats::AddUpOverheadOther(packet->GetPacketSize());
							AddDebugLogLineN(logClient,
								CFormat("sent Captcha %s (%d)") %
									m_strCaptchaChallenge %
									packet->GetPacketSize());
							SafeSendPacket(packet);
						} else {
							wxFAIL;
						}
					}
				} else {
					// Client does not support captchas but we require them: tell
					// them it is not going to work out with an answer message (it
					// will not be shown and does not count as a sent message, so it
					// skips SendChatMessage(): that would lift the captcha and the
					// filters for their next message).
					if (m_cCaptchasSent < 1 && IsConnected()) { // send this once
						m_cCaptchasSent++;
						// always sent in english
						SendChatPacket("In order to avoid spam messages, this user "
							       "requires you to solve a captcha before you "
							       "can send a message to him. However your "
							       "client does not supports captchas, so you "
							       "will not be able to chat with this user.");
						AddDebugLogLineN(logClient,
							CFormat("Received message from client not supporting "
								"captchas, filtered and sent notifier (%s)") %
								GetClientFullInfo());
					} else {
						AddDebugLogLineN(logClient,
							CFormat("Received message from client not supporting "
								"captchas, filtered, didn't send notifier "
								"(%s)") %
								GetClientFullInfo());
					}
				}
				return;
			} else { // (GetChatCaptchaState() == CA_CHALLENGESENT)
				// this message must be the answer to the captcha request we sent him, let's
				// verify
				wxASSERT(!m_strCaptchaChallenge.IsEmpty());
				if (MatchesChatCaptchaAnswer(m_strCaptchaChallenge, message)) {
					// allright
					AddDebugLogLineN(logClient,
						CFormat("Captcha solved, showing withheld message (%s)") %
							GetClientFullInfo());
					m_nChatCaptchaState =
						CA_CAPTCHASOLVED; // this state isn't persitent, but the
								  // messagecounter will be used to determine
								  // later if the captcha has been solved
					// replace captchaanswer with withheld message and show it
					message = m_strCaptchaPendingMsg;
					m_strCaptchaPendingMsg.Clear();
					m_cCaptchasSent = 0;
					m_strCaptchaChallenge.Clear();
					CPacket *packet =
						new CPacket(OP_CHATCAPTCHARES, 1, OP_EMULEPROT, false);
					uint8_t statusResponse = 0; // status response
					packet->CopyToDataBuffer(0, &statusResponse, 1);
					theStats::AddUpOverheadOther(packet->GetPacketSize());
					SafeSendPacket(packet);
				} else { // wrong, cleanup and ignore
					AddDebugLogLineN(logClient,
						CFormat("Captcha answer failed (%s)") % GetClientFullInfo());
					m_nChatCaptchaState = CA_NONE;
					m_strCaptchaChallenge.Clear();
					m_strCaptchaPendingMsg.Clear();
					CPacket *packet =
						new CPacket(OP_CHATCAPTCHARES, 1, OP_EMULEPROT, false);
					uint8_t statusResponse =
						(m_cCaptchasSent < 3) ? 1 : 2; // status response
					packet->CopyToDataBuffer(0, &statusResponse, 1);
					theStats::AddUpOverheadOther(packet->GetPacketSize());
					SafeSendPacket(packet);
					return; // nothing more todo
				}
			}
		}
	}

	// friends are never spammer... (but what if two spammers are friends :P )
	if (thePrefs::IsAdvancedSpamfilterEnabled() && !IsProvenFriend()) {
		bool bIsSpam = m_fIsSpammer;
		if (!bIsSpam) {
			// First fixed criteria: a client that sends an URL in its first message before I
			// respond has a 99.9% chance of being some poor guy advertising his leech mod, or
			// selling you something.
			if (GetChatCount().sent == 0) {
				static wxArrayString urlindicators(wxStringTokenize(
					"http:|www.|.de |.net |.com |.org |.to |.tk |.cc |.fr "
					"|ftp:|ed2k:|https:|ftp.|.info|.biz|.uk|.eu|.es|.tv|.cn|.tw|.ws|.nu|."
					"jp",
					"|"));
				for (size_t pos = urlindicators.GetCount(); pos--;) {
					if (message.Find(urlindicators[pos]) != wxNOT_FOUND) {
						bIsSpam = true;
						break;
					}
				}
				// second fixed criteria: he sent me 4 or more messages and I didn't answer
				// him once
				if (GetChatCount().received > 3) {
					bIsSpam = true;
				}
			}
		}
		if (bIsSpam) {
			AddDebugLogLineN(
				logClient, CFormat("Message from '%s' blocked as spam") % GetUserName());
			// The chat and the address can be those of the friend whose hash this client has.
			if (!HasFriendHash()) {
				SetSpammer(true);
				theApp->clientlist->CloseChatSession(GetChatPeer());
			}
			return;
		}
	}

	wxString logMsg = CFormat(_("New message from '%s' (IP:%s)")) % GetUserName() % GetFullIP();
	if (thePrefs::ShowMessagesInLog()) {
		logMsg += ": " + message;
	}
	AddLogLineC(logMsg);
	CountChatMessage(m_chat.received);
	CountChatMessage(m_connectionChat.received);

	// Record in the core store BEFORE the GUI notify. Both builds reach this line -- it is the
	// single inbound choke point -- so this is what gives amulegui and amuleapi a transcript at
	// all, and what lets the local GUI and every EC client agree on one. Placed after the
	// filter / spammer branches above so a filtered message is not stored.
	if (theApp->chatsessions) {
		theApp->chatsessions->AddIncoming(
			GetChatPeer(), GetUserName(), message, GetUserAddress(), GetUserPort());
	}

	Notify_ChatProcessMsg(GetChatPeer(), GetUserName() + "|" + message);
}

// Prefs-based and GUI-free, so it's shared by both builds -- the daemon's
// read-only chat relay applies the same message filter the monolithic GUI does.
// Keep FilterSelectionSummary::Describe() in sync with changes to these filtering rules.
bool CUpDownClient::IsMessageFiltered(const wxString &message)
{
	bool filtered = false;
	// If we're chatting to the guy, we don't want to filter!
	//
	// MustFilterMessages() gates every rule below it: the friends-only and
	// unknown-client rules are presented as sub-options of that switch by both
	// the desktop dialog and the Web UI, which grey them out while it is off.
	if (!IsChatting() && thePrefs::MustFilterMessages()) {
		if (thePrefs::MsgOnlyFriends() && !IsProvenFriend()) {
			filtered = true;
		} else if (thePrefs::MsgOnlySecure() && GetUserName().IsEmpty()) {
			filtered = true;
		} else {
			filtered = thePrefs::IsMessageFiltered(message);
		}
	}
	// That bans the address, which can be the one of the friend too.
	if (filtered && !IsUnprovenFriend()) {
		SetSpammer(true);
	}
	return filtered;
}

void CUpDownClient::SendSharedDirectories()
{
	// This list will contain all (unique) folders.
	PathList foldersToSend;

	// The shared folders
	const unsigned folderCount = theApp->glob_prefs->shareddir_list.size();
	for (unsigned i = 0; i < folderCount; ++i) {
		foldersToSend.push_back(theApp->glob_prefs->shareddir_list[i]);
	}

	// ... the categories folders ... (category 0 -> incoming)
	for (unsigned i = 0; i < theApp->glob_prefs->GetCatCount(); ++i) {
		foldersToSend.push_back(theApp->glob_prefs->GetCategory(i)->path);
	}

	// Strip duplicates
	foldersToSend.sort();
	foldersToSend.unique();

	std::vector<wxString> names;
	for (const CPath &folder : foldersToSend) {
		// Note: the public shared name contains the 'raw' path, so we can recognize it again.
		//       the 'raw' path is determined using CPath::GetRaw()
		const wxString name = theApp->sharedfiles->GetPublicSharedDirName(folder);
		if (!name.IsEmpty()) {
			names.push_back(name);
		}
	}

	// Build packet
	CMemFile tempfile(80);
	tempfile.WriteUInt32(names.size() + 1); // + 1 for the incomplete files
	for (const wxString &name : names) {
		tempfile.WriteString(name, GetUnicodeSupport());
	}

	// ... and the Magic thing from the eDonkey Hybrids...
	tempfile.WriteString(OP_INCOMPLETE_SHARED_FILES, GetUnicodeSupport());

	// Send the packet.
	CPacket *replypacket = new CPacket(tempfile, OP_EDONKEYPROT, OP_ASKSHAREDDIRSANS);
	theStats::AddUpOverheadOther(replypacket->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_ASKSHAREDDIRSANS to " + GetFullIP());
	SendPacket(replypacket, true, true);
}

void CUpDownClient::WriteSharedFiles(CMemFile &packet, const std::vector<CKnownFile *> &files)
{
	const auto countPosition = static_cast<sint64>(packet.GetPosition());
	uint32 count = 0;
	packet.WriteUInt32(count);
	for (const CKnownFile *file : files) {
		if (file->IsLargeFile() && !SupportsLargeFiles()) {
			continue;
		}
		const uint64 end = packet.GetPosition();
		file->CreateOfferedFilePacket(&packet, nullptr, this);
		// The peer closes the connection on a larger packet, so a part of the list is better.
		if (packet.GetPosition() > MAX_PACKET_SIZE) {
			packet.SetLength(end);
			AddDebugLogLineN(logClient,
				CFormat("The list of %u shared files ends after %u, to fit in one packet") %
					files.size() % count);
			break;
		}
		++count;
	}
	packet.Seek(countPosition);
	packet.WriteUInt32(count);
	packet.Seek(0, wxFromEnd);
}

void CUpDownClient::SendSharedFilesOfDirectory(const wxString &strReqDir)
{
	CKnownFilePtrList list;

	if (strReqDir == OP_INCOMPLETE_SHARED_FILES) {
		// get all shared files from download queue
		int iQueuedFiles = theApp->downloadqueue->GetFileCount();
		for (int i = 0; i < iQueuedFiles; i++) {
			CPartFile *pFile = theApp->downloadqueue->GetFileByIndex(i);
			if (pFile == NULL || pFile->GetStatus(true) != PS_READY) {
				continue;
			}
			list.push_back(pFile);
		}
	} else {
		// get all shared files for the requested directory
		const CPath *sharedDir = theApp->sharedfiles->GetDirForPublicSharedDirName(strReqDir);
		if (sharedDir) {
			theApp->sharedfiles->GetSharedFilesByDirectory(sharedDir->GetRaw(), list);
		} else {
			AddLogLineC(CFormat(_("User %s (%u) requested sharedfiles-list for not existing "
					      "directory '%s' -> Ignored")) %
				    GetUserName() % GetUserIDHybrid() % strReqDir);
		}
	}

	CMemFile tempfile(80);
	tempfile.WriteString(strReqDir, GetUnicodeSupport());
	WriteSharedFiles(tempfile, { list.begin(), list.end() });

	CPacket *replypacket = new CPacket(tempfile, OP_EDONKEYPROT, OP_ASKSHAREDFILESDIRANS);
	theStats::AddUpOverheadOther(replypacket->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_ASKSHAREDFILESDIRANS to " + GetFullIP());
	SendPacket(replypacket, true, true);
}

void CUpDownClient::SendFirewallCheckUDPRequest()
{
	wxASSERT(GetKadState() == KS_FWCHECK_UDP);

	if (!Kademlia::CKademlia::IsRunning()) {
		SetKadState(KS_NONE);
		return;
	} else if (GetUploadState() != US_NONE || GetDownloadState() != DS_NONE ||
		   GetChatState() != MS_NONE || GetKadVersion() <= 5 || GetKadPort() == 0) {
		Kademlia::CUDPFirewallTester::SetUDPFWCheckResult(false,
			true,
			wxUINT32_SWAP_ALWAYS(GetIP()),
			0); // inform the tester that this test was cancelled
		SetKadState(KS_NONE);
		return;
	}

	CMemFile data;
	data.WriteUInt16(Kademlia::CKademlia::GetPrefs()->GetInternKadPort());
	data.WriteUInt16(Kademlia::CKademlia::GetPrefs()->GetExternalKadPort());
	data.WriteUInt32(Kademlia::CKademlia::GetPrefs()->GetUDPVerifyKey(GetConnectIP()));
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_FWCHECKUDPREQ);
	theStats::AddUpOverheadKad(packet->GetPacketSize());
	SafeSendPacket(packet);
}

void CUpDownClient::ProcessFirewallCheckUDPRequest(CMemFile *data)
{
	if (!Kademlia::CKademlia::IsRunning() || Kademlia::CKademlia::GetUDPListener() == NULL) {
		// DebugLogWarning(_T("Ignored Kad Firewallrequest UDP because Kad is not running (%s)"),
		// GetClientFullInfo());
		return;
	}

	// first search if we know this IP already, if so the result might be biased and we need tell the
	// requester
	bool errorAlreadyKnown = false;
	if (GetUploadState() != US_NONE || GetDownloadState() != DS_NONE || GetChatState() != MS_NONE) {
		errorAlreadyKnown = true;
	} else if (Kademlia::CKademlia::GetRoutingZone()->GetContact(
			   wxUINT32_SWAP_ALWAYS(GetConnectIP()), 0, false) != NULL) {
		errorAlreadyKnown = true;
	}

	uint16_t remoteInternPort = data->ReadUInt16();
	uint16_t remoteExternPort = data->ReadUInt16();
	uint32_t senderKey = data->ReadUInt32();
	if (remoteInternPort == 0) {
		// DebugLogError(_T("UDP Firewallcheck requested with Intern Port == 0 (%s)"),
		// GetClientFullInfo());
		return;
	}
	//	if (senderKey == 0)
	//		DebugLogWarning(_T("UDP Firewallcheck requested with SenderKey == 0 (%s)"),
	// GetClientFullInfo());

	CMemFile testPacket1;
	testPacket1.WriteUInt8(errorAlreadyKnown ? 1 : 0);
	testPacket1.WriteUInt16(remoteInternPort);
	DebugSend(Kad2FirewallUDP, wxUINT32_SWAP_ALWAYS(GetConnectIP()), remoteInternPort);
	Kademlia::CKademlia::GetUDPListener()->SendPacket(testPacket1,
		KADEMLIA2_FIREWALLUDP,
		wxUINT32_SWAP_ALWAYS(GetConnectIP()),
		remoteInternPort,
		Kademlia::CKadUDPKey(senderKey, theApp->GetPublicIP(false)),
		NULL);

	// if the client has a router with PAT (and therefore a different extern port than intern), test this
	// port too
	if (remoteExternPort != 0 && remoteExternPort != remoteInternPort) {
		CMemFile testPacket2;
		testPacket2.WriteUInt8(errorAlreadyKnown ? 1 : 0);
		testPacket2.WriteUInt16(remoteExternPort);
		DebugSend(Kad2FirewalledUDP, wxUINT32_SWAP_ALWAYS(GetConnectIP()), remoteExternPort);
		Kademlia::CKademlia::GetUDPListener()->SendPacket(testPacket2,
			KADEMLIA2_FIREWALLUDP,
			wxUINT32_SWAP_ALWAYS(GetConnectIP()),
			remoteExternPort,
			Kademlia::CKadUDPKey(senderKey, theApp->GetPublicIP(false)),
			NULL);
	}
	// DebugLog(_T("Answered UDP Firewallcheck request (%s)"), GetClientFullInfo());
}

void CUpDownClient::SetConnectOptions(uint8_t options, bool encryption, bool callback)
{
	SetCryptLayerSupport((options & EncryptionRequirement::kCryptSupported) != 0 && encryption);
	SetCryptLayerRequest((options & EncryptionRequirement::kCryptRequested) != 0 && encryption);
	SetCryptLayerRequires((options & EncryptionRequirement::kCryptRequired) != 0 && encryption);
	SetDirectUDPCallbackSupport(DirectCallbackOfOptions(options, callback));
}

#ifdef DEBUG_ZOMBIE_CLIENTS
void CUpDownClient::Unlink(const wxString &from)
{
	std::multiset<wxString>::iterator it = m_linkedFrom.find(from);
	if (it != m_linkedFrom.end()) {
		m_linkedFrom.erase(it);
	}
	m_linked--;
	if (!m_linked) {
		if (m_linkedDebug) {
			AddLogLineN(CFormat("Last reference to client %d %p unlinked, delete it.") % ECID() %
				    this);
		}
		delete this;
	}
}

#else

void CUpDownClient::Unlink()
{
	m_linked--;
	if (!m_linked) {
		delete this;
	}
}
#endif

// File_checked_for_headers
