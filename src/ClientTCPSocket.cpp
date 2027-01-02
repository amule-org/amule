//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )//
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

#include "ClientTCPSocket.h"
#include "HelloTieBreak.h" // Needed for the tie-break loser grace

#include <algorithm>
#include <set>

#ifdef ENABLE_NAT_TRAVERSAL
#include "NatTTransportPolicy.h" // Needed for NatTTransport::MayFinishAfterPeerHello
#endif

#include "BrowseManager.h"

#include <protocol/Protocols.h>
#include <protocol/ed2k/Client2Client/TCP.h>
#include <protocol/ed2k/Client2Client/UDP.h> // Sometimes we reply with UDP packets.
#include <protocol/ed2k/ClientSoftware.h>
#include <protocol/kad2/Client2Client/TCP.h>
#include <common/EventIDs.h>

#include "Preferences.h"                // Needed for thePrefs
#include "Packet.h"                     // Needed for CPacket
#include "Statistics.h"                 // Needed for theStats
#include "Logger.h"                     // Needed for logRemoteClient
#include "updownclient.h"               // Needed for CUpDownClient
#include <common/Format.h>              // Needed for CFormat
#include "amule.h"                      // Needed for theApp
#include "SharedFileList.h"             // Needed for CSharedFileList
#include "ClientList.h"                 // Needed for CClientList
#include "PeerAddressing.h"             // Needed for address admission policies
#include "UploadQueue.h"                // Needed for CUploadQueue
#include "ClientUDPSocket.h"            // Needed for CClientUDPSocket
#include "ServerConnect.h"              // Needed for the LowID check in NoteHelloForStatistics
#include "PartFile.h"                   // Needed for CPartFile
#include "MemFile.h"                    // Needed for CMemFile
#include "kademlia/kademlia/Kademlia.h" // Needed for CKademlia::Kademlia
#include "kademlia/kademlia/Prefs.h"    // Needed for CKademlia::CPrefs
#include "KadBuddyIdLayout.h"           // Needed for MatchesBuddyIdEitherLayout (#1835)
#include "KadFirewallCheckPolicy.h"     // Needed for ProvesOwnTcpPortReachable
#include "NatRendezvousProtocol.h"      // Needed for IsForwardedControl
#include "DownloadQueue.h"              // Needed for CDownloadQueue
#include "Server.h"                     // Needed for CServer
#include "ServerList.h"                 // Needed for CServerList
#include "SocketErrors.h"               // Needed for PeerStoppedAnswering
#include "IPFilter.h"                   // Needed for CIPFilter
#include "ListenSocket.h"               // Needed for CListenSocket
#include "GuiEvents.h"                  // Needed for Notify_*
#include "Proxy.h"                      // Needed for CProxyData
#include "UploadBandwidthThrottler.h"   // Needed for UploadBandwidthThrottler

// #define __PACKET_RECV_DUMP__

//------------------------------------------------------------------------------
// CClientTCPSocket
//------------------------------------------------------------------------------

CClientTCPSocket::CClientTCPSocket(
	CUpDownClient *in_client, const CProxyData *ProxyData, ConnectionCount count)
: CEMSocket(ProxyData)
{
	SetClient(in_client);
	if (in_client) {
		m_remoteip = wxUINT32_SWAP_ALWAYS(in_client->GetUserIDHybrid());
		m_opener = in_client->TakeConnectionOpener();
		// Asked here: the socket forgets its proxy once the proxy has connected it.
		m_viaProxy = ProxyData != nullptr && ProxyData->m_proxyEnable;
	} else {
		m_remoteip = 0;
	}
	m_remoteAddress = CNetworkAddress::FromIPv4NetworkOrderOrAbsent(m_remoteip);
#ifdef AMULE_NAT_TRAVERSAL
	if (in_client != nullptr && in_client->IsRendezvousDial()) {
		// Server-vouched dials carry a route address separately from peer identity until hello.
		// The route, not the identity: the hole-punch dial sets no user address before then.
		m_remoteAddress = in_client->GetConnectAddress().Unmapped();
		m_remoteip = m_remoteAddress.ToIPv4NetworkOrderOrZero();
	}
#endif
#ifdef ENABLE_IPV6
	// A native IPv6 peer has no IPv4 hybrid ID; OnReceive() filters on the address dialled.
	if (in_client) {
		const CNetworkAddress connectAddress = in_client->GetDialAddress();
		if (connectAddress.IsIPv6() && !connectAddress.IsIPv4Mapped()) {
			m_remoteAddress = connectAddress;
		}
	}
#endif

	ResetTimeOutTimer();

	Notify(true);

	theApp->listensocket->AddSocket(this);
	if (count == ConnectionCount::AtCreation) {
		theApp->listensocket->AddConnection();
	} else {
		m_connectionCountPending = true;
	}
}

std::uint8_t CClientTCPSocket::ConnectionRoute(bool contactInFlight, EContactRouteReport attempt)
{
	if (!m_connectionRoute) {
		SConnectionRouteFacts facts;
		facts.opener = m_opener;
		facts.contactInFlight = contactInFlight;
		facts.attempt = attempt;
		EConnectionTransport transport = EConnectionTransport::TCP;
		if (HasTransport()) {
			transport = GetTransport()->IsUtp() ? EConnectionTransport::UTP
							    : EConnectionTransport::QUIC;
		}
		const CNetworkAddress peer = GetPeerAddress();
		const bool overIPv6 = peer.IsIPv6() && !peer.IsIPv4Mapped();
		m_connectionRoute = PackConnectionRoute(DecideConnectionRoute(facts),
			transport,
			overIPv6,
			m_viaProxy && transport == EConnectionTransport::TCP);
	}
	return *m_connectionRoute;
}

CClientTCPSocket::~CClientTCPSocket()
{
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	UnpinVerifiedStreamKeyIP();
#endif
	if (m_client) {
		m_client->SetSocket(NULL);
	}
	m_client = NULL;

	if (theApp->listensocket && !theApp->listensocket->OnShutdown()) {
		theApp->listensocket->RemoveSocket(this);
	}
}

#ifdef AMULE_SESSION_TRAFFIC_STATS
void CClientTCPSocket::NoteHelloForStatistics()
{
	if (m_client == nullptr) {
		return;
	}
	// Two LowIDs meet over NAT traversal or IPv6, and NAT traversal also links a HighID to a
	// LowID: ConnectionEstablished() classifies that from the route.
	const bool weAreLowId = theApp->serverconnect != nullptr && theApp->serverconnect->IsConnected() &&
				theApp->serverconnect->IsLowID();
	m_client->NoteSessionTraffic(weAreLowId && m_client->HasLowID(), GetRemoteAddress().IsIPv6());
#ifdef AMULE_NAT_TRAVERSAL
	// A rendezvous ends on a uTP or QUIC stream, opened by either side.
	if (HasTransport() && theApp->clientudp != nullptr) {
		std::array<std::uint8_t, 16> peerHash{};
		std::copy_n(m_client->GetUserHash().GetHash(), peerHash.size(), peerHash.begin());
		const bool completedRendezvous = theApp->clientudp->NoteRendezvousHello(
			m_client->GetIP(), peerHash, GetRemoteAddress());
		// The source we requested a NAT callback for reached us; counted once per hello.
		if (m_client->TakeNatCallbackAnswered() && !completedRendezvous) {
			theStats::AddNatCallbackSuccess();
		}
	}
#endif
}
#endif

#ifdef AMULE_UTP_TRANSPORT
void CClientTCPSocket::ApplyUtpCryptParameters()
{
	if (!HasUtpTransport() || m_client == nullptr) {
		return;
	}
	const bool encrypt = m_client->ShouldObfuscateUtpFrames();
	// As the RC4 layer does on TCP, "require" holds for the whole stream: an obfuscated SYN must not
	// be followed by plain frames once the hello is read.
	if (!encrypt && thePrefs::IsClientCryptLayerRequired()) {
		throw wxString("uTP stream would continue unobfuscated, and obfuscation is required");
	}
	GetTransport()->SetCryptParameters(encrypt, encrypt ? m_client->GetUserHash().GetHash() : nullptr);
}

#endif

#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
void CClientTCPSocket::PinVerifiedStreamKeyIP()
{
	uint32 peerIP = 0;
	uint32 keyIP = 0;
	if (HasTransport() && m_client != nullptr && m_client->HasValidHash() &&
		theApp->clientudp != nullptr) {
		peerIP = GetTransport()->GetPeerAddress().ToIPv4NetworkOrderOrZero();
		// TLS makes every QUIC stream report itself obfuscated; its datagrams are obfuscated only
		// when keyed on the peer's hash.
		bool obfuscated = GetTransport()->IsUtp() && GetTransport()->ObfuscatesStream();
#ifdef AMULE_QUIC_TRANSPORT
		if (!GetTransport()->IsUtp()) {
			obfuscated = theApp->clientudp->HasQuicPeerKey(peerIP, GetTransport()->GetPeerPort());
		}
#endif
		// The key IP this stream's frames carry from now on. For QUIC, a hello while we know no IP
		// keeps the pin it finds. A uTP stream needs our IP for its crypt parameters
		// (ApplyUtpCryptParameters()).
		if (obfuscated) {
			keyIP = ClientUdpKeyIP(theApp->clientudp->NatKeyIPFor(peerIP),
				theApp->GetPublicIP(true),
				theApp->clientudp->StreamKeyIP(peerIP));
		}
	}
	// A second hello replaces the first pin.
	UnpinVerifiedStreamKeyIP();
	if (theApp->clientudp != nullptr && theApp->clientudp->PinStreamKeyIP(peerIP, keyIP)) {
		m_pinnedStreamPeerIP = peerIP;
	}
}

void CClientTCPSocket::UnpinVerifiedStreamKeyIP()
{
	if (m_pinnedStreamPeerIP != 0 && theApp->clientudp != nullptr) {
		theApp->clientudp->UnpinStreamKeyIP(m_pinnedStreamPeerIP);
	}
	m_pinnedStreamPeerIP = 0;
}
#endif

#ifdef AMULE_UTP_TRANSPORT
bool CClientTCPSocket::IsUtpInbound() const
{
	return HasUtpTransport() && GetTransport()->IsInbound();
}
#endif

bool CClientTCPSocket::InitNetworkData()
{
	wxASSERT(!m_remoteip);
	wxASSERT(!m_client);
	m_remoteAddress = GetPeerAddress().Unmapped();
	m_remoteip = m_remoteAddress.ToIPv4NetworkOrderOrZero();

	// An accept that produced no address at all is a socket-layer bug, not a peer we
	// are declining: it was a wxCHECK before native IPv6 made a non-IPv4 address
	// ordinary. Keep it loud in a debug build, and out of the admission refusals, which
	// would otherwise report it as the wrong thing entirely.
	MULE_CHECK(m_remoteAddress.IsPresent(), false);
	return true;
}

bool CClientTCPSocket::IsDownloadThrottled() const
{
	// Only download data counts against the cap, as in eMule. Anything else waits behind the
	// downloads when the cap is saturated: a LowID source calling us back gets its hello read
	// too late and the callback times out, and the server's HighID probe (#778) misses its timer.
	return m_client && m_client->GetDownloadState() == DS_DOWNLOADING;
}

size_t CClientTCPSocket::MaxUnreadAnswers() const
{
	static constexpr size_t MIB = 1024 * 1024;
	// While we wait for data of this peer, a pause would hold that back too. Two clients that browse
	// each other could even both wait. So then there is room for the lists of a very large share.
	const bool weWait = m_client && (m_client->GetDownloadState() == DS_DOWNLOADING ||
						theApp->browsemanager->SearchIdFor(m_client) != 0);
	return weWait ? 16 * MIB : 2 * MIB;
}

void CClientTCPSocket::ResetTimeOutTimer()
{
	timeout_timer = ::GetTickCount64();
}

bool CClientTCPSocket::CheckTimeOut()
{
	uint64 uTimeout = GetTimeOut();
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	if (m_abandonedAt != 0) {
		if (::GetTickCount64() - m_abandonedAt > kTieBreakLoserGraceMs) {
			Disconnect("Lost the hello tie-break");
			return true;
		}
		return false;
	}
	if (HasTransport() && !GetTransport()->IsConnected()) {
		// Ends an accepted stream whose peer never sends data, and an unanswered
		// rendezvous dial, sooner. The half-open expiry runs only on a new SYN.
		uTimeout = std::min<uint64>(uTimeout, CONNECTION_TIMEOUT / 2);
	}
#endif
	if (m_client) {

		if (m_client->GetKadState() == KS_CONNECTED_BUDDY) {
			// Outgoing pings and relayed callbacks reset the ordinary socket timer.
			// Only received packets prove a buddy is still responding.
			if (m_client->HasBuddyTimedOut()) {
				theApp->clientlist->RecordBuddyTimeout(m_client);
				Disconnect("Buddy receive timeout");
				return true;
			}
			return false;
		}

		if (m_client->GetChatState() != MS_NONE) {
			uTimeout += CONNECTION_TIMEOUT;
		}
	}

	// The timer first: a reset on the throttler thread after reading the clock would wrap.
	const uint64 timerStart = timeout_timer;
	const uint64 now = std::max<uint64>(::GetTickCount64(), timerStart);
	TrackUploadSendQueue(timerStart, now);
	if (now - LastUploadDrain(timerStart) > uTimeout) {
		timeout_timer = now;
		Disconnect("Timeout");
		return true;
	}

	return false;
}

// A slow peer can take minutes to drain a send buffer that Linux sized to megabytes, and we
// can't write until it drains, so a shrinking kernel queue counts as activity too.
void CClientTCPSocket::TrackUploadSendQueue(uint64 timerStart, uint64 now)
{
	uint64 queued = 0;
	if (!m_client || m_client->GetUploadState() != US_UPLOADING || !GetQueuedSendBytes(queued)) {
		m_drainTracked = false;
		return;
	}
	if (!m_drainTracked || m_drainTimer != timerStart) {
		// A write or a packet reset the timer: start over from it.
		m_drainTracked = true;
		m_drainTimer = timerStart;
		m_lastDrain = timerStart;
	} else if (queued < m_drainQueued) {
		m_lastDrain = now;
	}
	m_drainQueued = queued;
}

uint64 CClientTCPSocket::LastUploadDrain(uint64 timerStart) const
{
	return m_drainTracked && m_drainTimer == timerStart ? m_lastDrain : timerStart;
}

void CClientTCPSocket::SetClient(CUpDownClient *pClient)
{
	m_client = pClient;
	if (m_client) {
		m_client->SetSocket(this);
	}
}

void CClientTCPSocket::OnClose(int nErrorCode)
{
	wxASSERT(theApp->listensocket->IsValidSocket(this));
	CEMSocket::OnClose(nErrorCode);
	if (nErrorCode) {
		Disconnect(CFormat("Closed: %u") % nErrorCode);
	} else if (m_client && m_client->GetKadState() == KS_CONNECTED_BUDDY &&
		   PeerStoppedAnswering(LastError())) {
		// TCP keepalive ends the link before the receive timeout does.
		theApp->clientlist->RecordBuddyTimeout(m_client);
		Disconnect("Buddy stopped answering");
	} else {
		Disconnect("Close");
	}
}

void CClientTCPSocket::Disconnect(const wxString &strReason)
{
	byConnected = ES_DISCONNECTED;
	if (m_client) {
#ifdef AMULE_NAT_TRAVERSAL
#ifdef AMULE_UTP_TRANSPORT
		// A rendezvous dial goes on over QUIC when the peer sends no packet over uTP. eMuleAI takes
		// the stream and then resets it once it has prepared QUIC for us.
		if (HasUtpTransport() && !IsUtpInbound() && !m_packetReceived &&
			m_client->UtpDialFailed(this)) {
			m_client = nullptr;
			Safe_Delete();
			return;
		}
#endif
		m_client->EndNatTDialOnFailure();
#endif
		if (m_client->Disconnected(strReason, true)) {
			// Safe_Delete() can be reached from Disconnected(), or anything else
			// that sets m_client to NULL, so check m_client first.
			if (m_client) {
				m_client->SetSocket(NULL);
				m_client->Safe_Delete();
			}
		}
		m_client = NULL;
	}

	Safe_Delete();
}

void CClientTCPSocket::Safe_Delete()
{
	// More paranoia - make sure client is unlinked in any case
	if (m_client) {
		m_client->SetSocket(NULL);
		m_client = NULL;
	}

	// Destroy may be called several times
	byConnected = ES_DISCONNECTED;
	Destroy();
}

#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
void CClientTCPSocket::AbandonAfterTieBreak()
{
	// The peer holds no client on a uTP dial that is not connected yet. If it stayed open, its next
	// SYN could pass the peer's NAT and leave an empty stream there.
	if (HasTransport() && GetTransport()->IsUtp() && !GetTransport()->IsConnected()) {
		Safe_Delete();
		return;
	}
	if (m_client) {
		m_client->SetSocket(nullptr);
		m_client = nullptr;
	}
	theApp->uploadBandwidthThrottler->RemoveFromAllQueues(this);
	m_abandonedAt = ::GetTickCount64();
}
#endif

void CClientTCPSocket::Safe_Delete_Client()
{
	if (m_client) {
		m_client->Safe_Delete();
		m_client = NULL;
	}
}

#ifdef AMULE_NAT_TRAVERSAL
namespace
{
// A 0x61 that names both families gets a dial to each: the one answered first ends the other,
// which may still be dialling a dead path, whichever family it is on.
void EndRendezvousDialsAnsweredElsewhere(const CUpDownClient &answered)
{
	if (!answered.HasValidHash()) {
		return;
	}
	for (const CClientRef &ref : theApp->clientlist->GetClientsByHash(answered.GetUserHash())) {
		CUpDownClient *const client = ref.GetClient();
		if (client != nullptr && client != &answered) {
			client->EndRendezvousDialAnsweredElsewhere(answered.GetUserIDHybrid());
		}
	}
}

std::optional<NatTTransport::ETransport> TransportOf(const CClientTCPSocket *socket)
{
	if (socket == nullptr || !socket->HasTransport()) {
		return std::nullopt;
	}
	return socket->GetTransport()->IsUtp() ? NatTTransport::ETransport::Utp
					       : NatTTransport::ETransport::Quic;
}

// The peer said hello on @a stream, its own: our dials to it end, or may only finish the try that is out
// (NatTTransport::MayFinishAfterPeerHello()).
//
// A hello's hash is only a claim, so only a dial to the address it came from counts. One for a NAT
// callback without a hash is known by the ID that the server gave.
void SettleRendezvousDialsToGreeter(const CUpDownClient &greeter, const CClientTCPSocket &stream)
{
	const uint32 id = greeter.GetUserIDHybrid();
	const CNetworkAddress &address = stream.GetRemoteAddress();
	CClientList::SourceList dials = theApp->clientlist->GetClientsByHash(greeter.GetUserHash());
	for (const CClientRef &ref : theApp->clientlist->GetClientsByIP(address)) {
		const CUpDownClient *const client = ref.GetClient();
		if (client != nullptr && client->IsNatCallbackDial() && !client->HasValidHash() && id != 0 &&
			client->GetNatCallbackFailureKey().requesterId == id) {
			dials.push_back(ref);
		}
	}
	for (const CClientRef &ref : dials) {
		CUpDownClient *const client = ref.GetClient();
		if (client == nullptr || client == &greeter ||
			!PeerAddressing::IsSameHostAddress(
				client->GetConnectAddress(), address, CNetworkAddress::Absent())) {
			continue;
		}
		// A QUIC dial has no socket until its stream opens.
		const NatTTransport::ETransport dial =
			TransportOf(client->GetSocket()).value_or(NatTTransport::ETransport::Quic);
		if (client->IsConnected() ||
			NatTTransport::MayFinishAfterPeerHello(
				TransportOf(&stream), dial, thePrefs::IsUtpPreferredForNatT())) {
			client->LimitDialToCurrentTry(id);
		} else {
			client->EndRendezvousDialAnsweredElsewhere(id);
		}
	}
}
} // namespace
#endif

bool CClientTCPSocket::HoldUntilSigned(const uint8_t *packet, uint32 size, uint8 opcode)
{
	// A friend asks as soon as it is connected, before its signature can be here. Within this limit it
	// can even ask for every folder by then.
	static constexpr size_t MAX_HELD_BYTES = 1024 * 1024;
	const size_t bytes = size + sizeof(SHeldPacket);
	if (m_heldBytes + bytes > MAX_HELD_BYTES) {
		return false;
	}
	m_heldBytes += bytes;
	m_heldPackets.push_back({ opcode, { packet, packet + size } });
	return true;
}

bool CClientTCPSocket::ProcessPacket(const uint8_t *buffer, uint32 size, uint8 opcode)
{
#ifdef __PACKET_RECV_DUMP__
	DumpMem(buffer, size);
#endif
	if (!m_client && opcode != OP_HELLO) {
		throw wxString("Asks for something without saying hello");
	} else if (m_client && opcode != OP_HELLO && opcode != OP_HELLOANSWER) {
		m_client->CheckHandshakeFinished();
	}

	switch (opcode) {
	case OP_HELLOANSWER: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_HELLOANSWER from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		m_client->ProcessHelloAnswer(buffer, size);
#ifdef AMULE_NAT_TRAVERSAL
		// The answer establishes identity for this server-vouched temporary dial: attach it to
		// an already-known peer, as an incoming hello does, so any pending source request follows
		// the verified peer onto this stream.
		if (m_client->EndNatTDialOnHello(m_client->GetUserIDHybrid())) {
			CUpDownClient *const dialled = m_client;
			bool senderDiscarded = false;
			if (theApp->clientlist->AttachToAlreadyKnown(
				    &m_client, this, &senderDiscarded, true)) {
				if (senderDiscarded) {
					return false;
				}
				if (m_client != dialled) {
					m_client->ProcessHelloAnswer(buffer, size);
					// Maybe another of our dials to this peer: this stream ends it.
					m_client->EndNatTDialOnHello(m_client->GetUserIDHybrid());
				}
			}
			EndRendezvousDialsAnsweredElsewhere(*m_client);
		}
#endif
#ifdef AMULE_SESSION_TRAFFIC_STATS
		NoteHelloForStatistics();
#endif
#ifdef ENABLE_IPV6
		m_client->MarkIPv6ChangeConnectionReady();
#endif
#ifdef AMULE_UTP_TRANSPORT
		// The answer refreshes both the peer's hash and crypt preferences.
		// Apply them before secure identification queues any reply.
		ApplyUtpCryptParameters();
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
		PinVerifiedStreamKeyIP();
#endif

		// Start secure identification once both info packets have arrived:
		// OP_EMULEINFO + OP_HELLOANSWER (old eMule), or eMule-OP_HELLOANSWER (new).
		if (m_client->GetInfoPacketsReceived() == IP_BOTH) {
			m_client->InfoPacketsReceived();
		}

		// Socket might die because of sending in InfoPacketsReceived, so check
		if (m_client) {
			m_client->ConnectionEstablished();
		}

#ifndef CLIENT_GUI
		// A peer we dialled answers with HELLOANSWER and never sends a hello, so its callback
		// answer is admitted here.
		if (m_client) {
			theApp->uploadqueue->AdmitUploadCallbackAnswer(m_client);
		}
#endif

		// Socket might die on ConnectionEstablished somehow. Check it.
		if (m_client) {
			Notify_SharedCtrlRefreshClient(m_client->ECID(), AVAILABLE_SOURCE);
		}

		break;
	}
	case OP_HELLO: { // 0.43b

		theStats::AddDownOverheadOther(size);
		bool bNewClient = !m_client;
		if (bNewClient) {
			m_client = new CUpDownClient(this);
		}

		// Do not move up!
		AddDebugLogLineN(logRemoteClient, "Remote Client: OP_HELLO from " + m_client->GetFullIP());

		bool bIsMuleHello = false;

		try {
			bIsMuleHello = m_client->ProcessHelloPacket(buffer, size);
		} catch (...) {
			if (bNewClient && m_client) {
				// Don't let CUpDownClient::Disconnected be processed for a client which is
				// not in the list of clients.
				m_client->Safe_Delete();
				m_client = NULL;
			}
			throw;
		}

		if (thePrefs::ParanoidFilter() &&
			PeerAddressing::ParanoidHelloMismatch(m_remoteAddress,
				IsLowID(m_client->GetUserIDHybrid()),
				wxUINT32_SWAP_ALWAYS(m_client->GetUserIDHybrid()))) {
			wxString reason = "Client claims a different IP from the one we received the hello "
					  "packet from: ";
			reason += Uint32toStringIP(wxUINT32_SWAP_ALWAYS(m_client->GetUserIDHybrid())) +
				  " / " + Uint32toStringIP(GetRemoteIP());
			AddDebugLogLineN(logClient, reason);
			if (bNewClient) {
				m_client->Safe_Delete();
				m_client = NULL;
			}
			Disconnect("Paranoid disconnecting: " + reason);
			return false;
		}

		// if IP is filtered, dont reply but disconnect...
		if (theApp->ipfilter->IsFiltered(m_client->GetUserAddress())) {
			if (bNewClient) {
				m_client->Safe_Delete();
				m_client = NULL;
			}
			Disconnect("IPFilter");
			return false;
		}

		bool dialEnded = false;
#ifdef AMULE_NAT_TRAVERSAL
		// A hello on our dial's own stream ends the dial, as OP_HELLOANSWER does.
		dialEnded = m_client->EndNatTDialOnHello(m_client->GetUserIDHybrid());
#endif
		wxASSERT(m_client);

		// If we already know this client the socket is attached to the known one, the new
		// client is deleted and m_client points at the known one; otherwise the freshly
		// constructed one is kept. A dial's client is listed under the peer's address and
		// hash: it must not match itself, or the stream never reaches the source.
		bool senderDiscarded = false;
		if (theApp->clientlist->AttachToAlreadyKnown(&m_client, this, &senderDiscarded, dialEnded)) {
			if (senderDiscarded) {
				// Simultaneous uTP dials, and the tie-break kept the other
				// socket. This one is detached and on its way out.
				return false;
			}
			bIsMuleHello = m_client->ProcessHelloPacket(buffer, size);
#ifdef AMULE_NAT_TRAVERSAL
			// It may be our dial to this peer, still in its handshake: the peer's own stream
			// reached us first, and ends that dial. A dial may have a client of its own too.
			m_client->EndNatTDialOnHello(m_client->GetUserIDHybrid());
			SettleRendezvousDialsToGreeter(*m_client, *this);
#endif
		} else {
			theApp->clientlist->AddClient(m_client);
			m_client->SetCommentDirty();
		}
#ifdef AMULE_SESSION_TRAFFIC_STATS
		NoteHelloForStatistics();
#endif
#ifdef AMULE_UTP_TRANSPORT
		// After the attach above, which may have replaced the client this keys
		// on. Outbound streams also refresh their parameters on HELLOANSWER.
		ApplyUtpCryptParameters();
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
		PinVerifiedStreamKeyIP();
#endif
		Notify_SharedCtrlRefreshClient(m_client->ECID(), AVAILABLE_SOURCE);
		if ((m_client->GetHashType() == SO_EMULE) && !bIsMuleHello) {
			m_client->SendMuleInfoPacket(false);
		}

		// Client might die from Sending in SendMuleInfoPacket, so check
		if (m_client) {
			m_client->SendHelloAnswer();
		}

#ifdef ENABLE_IPV6
		if (m_client) {
			m_client->MarkIPv6ChangeConnectionReady();
		}
#endif

		// Send OS_INFO if the other side supports it. Sending may kill the client,
		// so it is re-checked.
		if (m_client && m_client->GetOSInfoSupport()) {
			m_client->SendMuleInfoPacket(
				false, true); // Send the OS Info tag on the recycled Mule Info
		}

		// Start secure identification if we have received an eMule OP_HELLO (new eMule). Before
		// ConnectionEstablished(), which holds the text for a friend while its signature is due.
		if (m_client && m_client->GetInfoPacketsReceived() == IP_BOTH) {
			m_client->InfoPacketsReceived();
		}

		// Client might die from sending, so check
		if (m_client) {
			m_client->ConnectionEstablished();
		}

#ifndef CLIENT_GUI
		// After the hello answer and the handshake's own traffic: a queue ranking or an accept
		// reaching the peer first would make it drop the connection.
		if (m_client) {
			theApp->uploadqueue->AdmitUploadCallbackAnswer(m_client);
		}
#endif

		break;
	}
	case OP_REQUESTFILENAME: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REQUESTFILENAME from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		// IP banned, no answer for this request
		if (m_client->IsBanned()) {
			break;
		}
		if (size >= 16) {
			if (!m_client->GetWaitStartTime()) {
				m_client->SetWaitStartTime();
			}
			CMemFile data_in(buffer, size);
			CMD4Hash reqfilehash = data_in.ReadHash();
			CKnownFile *reqfile = theApp->sharedfiles->GetFileByID(reqfilehash);
			if (reqfile == NULL) {
				reqfile = theApp->downloadqueue->GetFileByID(reqfilehash);
				if (!(reqfile != NULL && reqfile->GetFileSize() > PARTSIZE)) {
					break;
				}
			}
			// if we are downloading this file, this could be a new source
			// no passive adding of files with only one part
			if (reqfile->IsPartFile() && reqfile->GetFileSize() > PARTSIZE) {
				if (thePrefs::GetMaxSourcePerFile() >
					static_cast<CPartFile *>(reqfile)->GetSourceCount()) {
					theApp->downloadqueue->CheckAndAddKnownSource(
						static_cast<CPartFile *>(reqfile), m_client);
				}
			}

			if (m_client->GetUploadFileID() != reqfilehash) {
				m_client->SetCommentDirty();
			}

			m_client->SetUploadFileID(reqfile);
			m_client->ProcessExtendedInfo(&data_in, reqfile);

			CMemFile data_out(128);
			data_out.WriteHash(reqfile->GetFileHash());

			// Since it's for somebody else to see, we need to send the prettified
			// filename, rather than the (possibly) mangled actual filename.
			data_out.WriteString(
				reqfile->GetFileName().GetPrintable(), m_client->GetUnicodeSupport());

			CPacket *packet = new CPacket(data_out, OP_EDONKEYPROT, OP_REQFILENAMEANSWER);
			theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_REQFILENAMEANSWER to " + m_client->GetFullIP());
			SendPacket(packet, true);

			// SendPacket might kill the socket, so check
			if (m_client)
				m_client->SendCommentInfo(reqfile);

			break;
		}
		throw wxString("Invalid OP_REQUESTFILENAME packet size");
		break;
	}
	case OP_SETREQFILEID: { // 0.43b EXCEPT track of bad clients
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_SETREQFILEID from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		if (m_client->IsBanned()) {
			break;
		}

		if (size == 16) {
			if (!m_client->GetWaitStartTime()) {
				m_client->SetWaitStartTime();
			}

			const CMD4Hash fileID(buffer);
			CKnownFile *reqfile = theApp->sharedfiles->GetFileByID(fileID);
			if (reqfile == NULL) {
				reqfile = theApp->downloadqueue->GetFileByID(fileID);
				if (!(reqfile != NULL && reqfile->GetFileSize() > PARTSIZE)) {
					CPacket *replypacket =
						new CPacket(OP_FILEREQANSNOFIL, 16, OP_EDONKEYPROT);
					replypacket->Copy16ToDataBuffer(fileID.GetHash());
					theStats::AddUpOverheadFileRequest(replypacket->GetPacketSize());
					AddDebugLogLineN(logLocalClient,
						"Local Client: OP_FILERE to " + m_client->GetFullIP());
					SendPacket(replypacket, true);
					break;
				}
			}

			if (m_client->GetUploadFileID() != fileID) {
				m_client->SetCommentDirty();
			}

			m_client->SetUploadFileID(reqfile);
			CMemFile data(16 + 16);
			data.WriteHash(reqfile->GetFileHash());
			reqfile->WritePartStatus(&data);
			CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_FILESTATUS);
			theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
			AddDebugLogLineN(
				logLocalClient, "Local Client: OP_FILESTATUS to " + m_client->GetFullIP());
			SendPacket(packet, true);
			break;
		}
		throw wxString("Invalid OP_FILEREQUEST packet size");
		break;
	}

	case OP_FILEREQANSNOFIL: { // 0.43b protocol, lacks ZZ's download manager on swap
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_FILEREQANSNOFIL from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		if (size == 16) {
			// if that client does not have my file maybe has another different
			CPartFile *reqfile = theApp->downloadqueue->GetFileByID(CMD4Hash(buffer));
			if (reqfile) {
				reqfile->AddDeadSource(m_client);
			} else {
				break;
			}

			// we try to swap to another file ignoring no needed parts files
			switch (m_client->GetDownloadState()) {
			case DS_CONNECTED:
			case DS_ONQUEUE:
			case DS_NONEEDEDPARTS:
				if (!m_client->SwapToAnotherFile(true, true, true, NULL)) {
					theApp->downloadqueue->RemoveSource(m_client);
				}
				break;
			}
			break;
		}
		throw wxString("Invalid OP_FILEREQUEST packet size");
		break;
	}

	case OP_REQFILENAMEANSWER: { // 0.43b except check for bad clients
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REQFILENAMEANSWER from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		CMemFile data(buffer, size);
		CMD4Hash hash = data.ReadHash();
		const CPartFile *file = theApp->downloadqueue->GetFileByID(hash);
		m_client->ProcessFileInfo(&data, file);
		break;
	}

	case OP_FILESTATUS: { // 0.43b except check for bad clients
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_FILESTATUS from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		CMemFile data(buffer, size);
		CMD4Hash hash = data.ReadHash();
		const CPartFile *file = theApp->downloadqueue->GetFileByID(hash);
		m_client->ProcessFileStatus(false, &data, file);
		break;
	}

	case OP_STARTUPLOADREQ: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_STARTUPLOADREQ from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		if (!m_client->CheckHandshakeFinished()) {
			break;
		}

		m_client->CheckForAggressive();
		if (m_client->IsBanned()) {
			break;
		}

		if (size == 16) {
			const CMD4Hash fileID(buffer);
			CKnownFile *reqfile = theApp->sharedfiles->GetFileByID(fileID);
			if (reqfile) {
				if (m_client->GetUploadFileID() != fileID) {
					m_client->SetCommentDirty();
				}
				m_client->SetUploadFileID(reqfile);
				m_client->SendCommentInfo(reqfile);

				// Socket might die because of SendCommentInfo, so check
				if (m_client)
					theApp->uploadqueue->AddClientToQueue(m_client);
			}
		}
		break;
	}

	case OP_QUEUERANK: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_QUEUERANK from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		CMemFile data(buffer, size);
		uint32 rank = data.ReadUInt32();

		m_client->SetRemoteQueueRank(rank);
		break;
	}

	case OP_ACCEPTUPLOADREQ: { // 0.42e (xcept khaos stats)
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_ACCEPTUPLOADREQ from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		if (m_client->GetRequestFile() && !m_client->GetRequestFile()->IsStopped() &&
			(m_client->GetRequestFile()->GetStatus() == PS_READY ||
				m_client->GetRequestFile()->GetStatus() == PS_EMPTY)) {
			// A source waiting in DS_NONE for its paced ask still has us in its queue.
			const uint8 state = m_client->GetDownloadState();
			if (state == DS_ONQUEUE || state == DS_NONE) {
				m_client->SetDownloadState(DS_DOWNLOADING);
				m_client->SetLastPartAsked(
					0xffff); // Reset current downloaded Chunk // Maella -Enhanced Chunk
						 // Selection- (based on jicxicmic)
				m_client->SendBlockRequests();
			}
		} else {
			if (!m_client->GetSentCancelTransfer()) {
				CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
				theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
				AddDebugLogLineN(logLocalClient,
					"Local Client: OP_CANCELTRANSFER to " + m_client->GetFullIP());
				m_client->SendPacket(packet, true, true);

				// SendPacket can cause the socket to die, so check
				if (m_client)
					m_client->SetSentCancelTransfer(1);
			}

			if (m_client)
				m_client->SetDownloadState((m_client->GetRequestFile() == NULL ||
								   m_client->GetRequestFile()->IsStopped())
								   ? DS_NONE
								   : DS_ONQUEUE);
		}
		break;
	}

	case OP_REQUESTPARTS: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REQUESTPARTS from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		m_client->ProcessRequestPartsPacket(buffer, size, false);

		break;
	}

	case OP_CANCELTRANSFER: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_CANCELTRANSFER from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		theApp->uploadqueue->RemoveFromUploadQueue(m_client, "peer canceled");
		AddDebugLogLineN(
			logClient, m_client->GetUserName() + ": Upload session ended due canceled transfer.");
		break;
	}

	case OP_END_OF_DOWNLOAD: { // 0.43b except check for bad clients
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_END_OF_DOWNLOAD from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		if (size >= 16 && m_client->GetUploadFileID() == CMD4Hash(buffer)) {
			theApp->uploadqueue->RemoveFromUploadQueue(m_client, "peer finished");
			AddDebugLogLineN(logClient,
				m_client->GetUserName() + ": Upload session ended due ended transfer.");
		}
		break;
	}

	case OP_HASHSETREQUEST: { // 0.43b except check for bad clients
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_HASHSETREQUEST from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		if (size != 16) {
			throw wxString("Invalid OP_HASHSETREQUEST packet size");
		}
		m_client->SendHashsetPacket(CMD4Hash(buffer));
		break;
	}

	case OP_HASHSETANSWER: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_HASHSETANSWER from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		m_client->ProcessHashSet(buffer, size);
		break;
	}

	case OP_SENDINGPART: { // 0.47a
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_SENDINGPART from " + m_client->GetFullIP());

		if (m_client->GetRequestFile() && !m_client->GetRequestFile()->IsStopped() &&
			(m_client->GetRequestFile()->GetStatus() == PS_READY ||
				m_client->GetRequestFile()->GetStatus() == PS_EMPTY)) {

			m_client->ProcessBlockPacket(buffer, size, false, false);

			if (m_client && (m_client->GetRequestFile()->IsStopped() ||
						m_client->GetRequestFile()->GetStatus() == PS_PAUSED ||
						m_client->GetRequestFile()->GetStatus() == PS_ERROR)) {
				if (!m_client->GetSentCancelTransfer()) {
					CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
					theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
					AddDebugLogLineN(logLocalClient,
						"Local Client: OP_CANCELTRANSFER to " +
							m_client->GetFullIP());
					m_client->SendPacket(packet, true, true);

					// Socket might die because of SendPacket, so check
					if (m_client)
						m_client->SetSentCancelTransfer(1);
				}

				if (m_client)
					m_client->SetDownloadState(m_client->GetRequestFile()->IsStopped()
									   ? DS_NONE
									   : DS_ONQUEUE);
			}
		} else {
			if (!m_client->GetSentCancelTransfer()) {
				CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
				theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
				AddDebugLogLineN(logLocalClient,
					"Local Client: OP_CANCELTRANSFER to " + m_client->GetFullIP());
				m_client->SendPacket(packet, true, true);

				// Socket might die because of SendPacket, so check
				m_client->SetSentCancelTransfer(1);
			}
			m_client->SetDownloadState((m_client->GetRequestFile() == NULL ||
							   m_client->GetRequestFile()->IsStopped())
							   ? DS_NONE
							   : DS_ONQUEUE);
		}
		break;
	}

	case OP_OUTOFPARTREQS: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_OUTOFPARTREQS from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);
		if (m_client->GetDownloadState() == DS_DOWNLOADING) {
			m_client->SetDownloadState(DS_ONQUEUE);
		}
		break;
	}

	case OP_CHANGE_CLIENT_ID: { // Kad reviewed
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_CHANGE_CLIENT_ID from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		CMemFile data(buffer, size);
		uint32 nNewUserID = data.ReadUInt32();
		uint32 nNewServerIP = data.ReadUInt32();

		const CServer *newServer = theApp->serverlist->GetServerByIP(nNewServerIP);
		SSourceRecord record = m_client->SourceRecord();
		ApplyClientIdChange(record,
			nNewUserID,
			nNewServerIP,
			newServer != nullptr ? std::optional<uint16>(newServer->GetPort()) : std::nullopt);
		m_client->ApplySourceRecord(record);

		break;
	}

#ifdef ENABLE_IPV6
	case OP_CHANGE_CLIENT_IP: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_CHANGE_CLIENT_IP from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		const CNetworkAddress address = PeerAddressing::DecodeChangeClientIPv6(buffer, size);
		if (address.IsPresent()) {
			m_client->UpdateModIPv6(address);
		}
		break;
	}
#endif

	case OP_CHANGE_SLOT: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_CHANGE_SLOT from " + m_client->GetFullIP());

		// sometimes sent by Hybrid
		theStats::AddDownOverheadOther(size);
		break;
	}

	case OP_MESSAGE: { // 0.43b
		AddDebugLogLineN(logRemoteClient, "Remote Client: OP_MESSAGE from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);

		if (size < 2) {
			throw wxString("invalid message packet");
		}
		CMemFile message_file(buffer, size);
		uint16 length = message_file.ReadUInt16();
		if (length + 2u != size) {
			throw wxString("invalid message packet");
		}

		if (m_client->MessagesAwaitProof() && HoldUntilSigned(buffer, size, opcode)) {
			break;
		}

		static const uint16 MAX_CLIENT_MSG_LEN = 450;

		if (length > MAX_CLIENT_MSG_LEN) {
			AddDebugLogLineN(logRemoteClient,
				CFormat("Message from '%s' (IP:%s) exceeds limit by %u chars, truncated.") %
					m_client->GetUserName() % m_client->GetFullIP() %
					(length - MAX_CLIENT_MSG_LEN));
			length = MAX_CLIENT_MSG_LEN;
		}

		wxString message =
			message_file.ReadOnlyString((m_client->GetUnicodeSupport() != utf8strNone), length);
		m_client->ProcessChatMessage(message);

		break;
	}

	case OP_ASKSHAREDFILES: { // 0.43b (well, er, it does the same, but in our own way)
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_ASKSHAREDFILES from " + m_client->GetFullIP());

		// client wants to know what we have in share, let's see if we allow him to know that
		theStats::AddDownOverheadOther(size);
		// IP banned, no answer for this request
		if (m_client->IsBanned()) {
			break;
		}

		if (m_client->MaySeeSharesOnceProven() && HoldUntilSigned(buffer, size, opcode)) {
			break;
		}
		if (m_client->MaySeeShares()) {
			AddLogLineC(CFormat(_("User %s (%u) requested your sharedfiles-list -> Accepted")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid());

			std::vector<CKnownFile *> list;
			theApp->sharedfiles->CopyFileList(list);
			CMemFile tempfile(80);
			m_client->WriteSharedFiles(tempfile, list);

			CPacket *replypacket = new CPacket(tempfile, OP_EDONKEYPROT, OP_ASKSHAREDFILESANSWER);
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_ASKSHAREDFILESANSWER to " + m_client->GetFullIP());
			theStats::AddUpOverheadOther(replypacket->GetPacketSize());
			SendPacket(replypacket, true, true);
		} else {
			AddLogLineC(CFormat(_("User %s (%u) requested your sharedfiles-list -> Denied")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid());

			CPacket *replypacket = new CPacket(OP_ASKSHAREDDENIEDANS, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadOther(replypacket->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_ASKSHAREDDENIEDANS to " + m_client->GetFullIP());
			SendPacket(replypacket, true, true);
		}

		break;
	}

	case OP_ASKSHAREDFILESANSWER: { // 0.43b
		AddDebugLogLineN(logRemoteClient,
			"Remote Client: OP_ASKSHAREDFILESANSWER from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		wxString EmptyStr;
		// The whole share in one packet. ProcessSharedFileList completes the browse from
		// the outstanding count, so this form needs no terminal mark of its own.
		m_client->ProcessSharedFileList(buffer, size, EmptyStr);
		break;
	}

	case OP_ASKSHAREDDIRS: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_ASKSHAREDDIRS from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		// IP banned, no answer for this request
		if (m_client->IsBanned()) {
			break;
		}
		if (m_client->MaySeeSharesOnceProven() && HoldUntilSigned(buffer, size, opcode)) {
			break;
		}
		if (m_client->MaySeeShares()) {
			AddLogLineC(
				CFormat(_("User %s (%u) requested your shareddirectories-list -> Accepted")) %
				m_client->GetUserName() % m_client->GetUserIDHybrid());
			m_client->SendSharedDirectories();
		} else {
			AddLogLineC(
				CFormat(_("User %s (%u) requested your shareddirectories-list -> Denied")) %
				m_client->GetUserName() % m_client->GetUserIDHybrid());

			CPacket *replypacket = new CPacket(OP_ASKSHAREDDENIEDANS, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadOther(replypacket->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_ASKSHAREDDENIEDANS to " + m_client->GetFullIP());
			SendPacket(replypacket, true, true);
		}

		break;
	}

	case OP_ASKSHAREDFILESDIR: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_ASKSHAREDFILESDIR from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		// IP banned, no answer for this request
		if (m_client->IsBanned()) {
			break;
		}
		CMemFile data(buffer, size);

		wxString strReqDir = data.ReadString((m_client->GetUnicodeSupport() != utf8strNone));
		if (m_client->MaySeeSharesOnceProven() && HoldUntilSigned(buffer, size, opcode)) {
			break;
		}
		if (m_client->MaySeeShares()) {
			AddLogLineC(CFormat(_("User %s (%u) requested your sharedfiles-list for directory "
					      "'%s' -> accepted")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid() % strReqDir);
			if (data.GetPosition() != data.GetLength()) {
				// eMule mods routinely append extra tag blocks at the end of OP
				// packets so older clients can ignore them. Log and continue
				// (#708).
				AddDebugLogLineN(logRemoteClient,
					CFormat("OP_ASKSHAREDFILESDIR: %u trailing byte(s) ignored from %s") %
						(unsigned)(data.GetLength() - data.GetPosition()) %
						m_client->GetFullIP());
			}
			m_client->SendSharedFilesOfDirectory(strReqDir);
		} else {
			AddLogLineC(CFormat(_("User %s (%u) requested your sharedfiles-list for directory "
					      "'%s' -> denied")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid() % strReqDir);

			CPacket *replypacket = new CPacket(OP_ASKSHAREDDENIEDANS, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadOther(replypacket->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_ASKSHAREDDENIEDANS to " + m_client->GetFullIP());
			SendPacket(replypacket, true, true);
		}
		break;
	}

	case OP_ASKSHAREDDIRSANS: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_ASKSHAREDDIRSANS from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		// Once per browse: a peer replaying its directory list would otherwise
		// re-ask for every directory and keep the browse alive indefinitely.
		if (theApp->browsemanager->AwaitingDirectoryList(m_client)) {
			CMemFile data(buffer, size);
			uint32 uDirs = data.ReadUInt32();
			for (uint32 i = 0; i < uDirs; i++) {
				wxString strDir =
					data.ReadString((m_client->GetUnicodeSupport() != utf8strNone));
				AddLogLineC(CFormat(_("User %s (%u) shares directory '%s'")) %
					    m_client->GetUserName() % m_client->GetUserIDHybrid() % strDir);

				CMemFile tempfile(80);
				tempfile.WriteString(strDir, m_client->GetUnicodeSupport());
				CPacket *replypacket =
					new CPacket(tempfile, OP_EDONKEYPROT, OP_ASKSHAREDFILESDIR);
				theStats::AddUpOverheadOther(replypacket->GetPacketSize());
				AddDebugLogLineN(logLocalClient,
					"Local Client: OP_ASKSHAREDFILESDIR to " + m_client->GetFullIP());
				SendPacket(replypacket, true, true);
			}
			if (data.GetPosition() != data.GetLength()) {
				// eMule mods routinely append extra tag blocks at the end of OP
				// packets so older clients can ignore them. Log and continue
				// (#708).
				AddDebugLogLineN(logRemoteClient,
					CFormat("OP_ASKSHAREDDIRSANS: %u trailing byte(s) ignored from %s") %
						(unsigned)(data.GetLength() - data.GetPosition()) %
						m_client->GetFullIP());
			}
			// Drives the progress percent, and completes the browse outright when the
			// peer says it has none -- which used to set the counter to 0 with nothing
			// marking it, leaving the browse at 0% forever.
			theApp->browsemanager->OnDirectoryList(
				m_client, static_cast<int>(uDirs), ::GetTickCount64());
		} else {
			AddLogLineC(CFormat(_("User %s (%u) sent unrequested shared dirs.")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid());
		}
		break;
	}

	case OP_ASKSHAREDFILESDIRANS: { // 0.43b
		AddDebugLogLineN(logRemoteClient,
			"Remote Client: OP_ASKSHAREDFILESDIRANS from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		CMemFile data(buffer, size);
		wxString strDir = data.ReadString((m_client->GetUnicodeSupport() != utf8strNone));

		if (theApp->browsemanager->SearchIdFor(m_client) != 0) {
			AddLogLineC(CFormat(_("User %s (%u) sent sharedfiles-list for directory '%s'")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid() % strDir);

			m_client->ProcessSharedFileList(
				buffer + data.GetPosition(), size - data.GetPosition(), strDir);
			if (theApp->browsemanager->SearchIdFor(m_client) == 0) {
				AddLogLineC(CFormat(_("User %s (%u) finished sending sharedfiles-list")) %
					    m_client->GetUserName() % m_client->GetUserIDHybrid());
			}
		} else {
			AddLogLineC(CFormat(_("User %s (%u) sent unwanted sharedfiles-list")) %
				    m_client->GetUserName() % m_client->GetUserIDHybrid());
		}
		break;
	}

	case OP_ASKSHAREDDENIEDANS:
		AddDebugLogLineN(logRemoteClient,
			"Remote Client: OP_ASKSHAREDDENIEDANS from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);
		AddLogLineC(CFormat(_("User %s (%u) denied access to shared directories/files list")) %
			    m_client->GetUserName() % m_client->GetUserIDHybrid());

		theApp->browsemanager->Fail(m_client);
		break;

	default:
		theStats::AddDownOverheadOther(size);
		AddDebugLogLineN(logRemoteClient,
			CFormat("Edonkey packet: unknown opcode: %i %x from %s") % opcode % opcode %
				m_client->GetFullIP());
		return false;
	}

	return true;
}

bool CClientTCPSocket::ProcessExtPacket(const uint8_t *buffer, uint32 size, uint8 opcode)
{
#ifdef __PACKET_RECV_DUMP__
	DumpMem(buffer, size);
#endif

	if (!m_client) {
		throw wxString("Unknown clients sends extended protocol packet");
	}
	/*
	if (!client->CheckHandshakeFinished()) {
		throw wxString("Client send extended packet before finishing handshake");
	}
	*/
	switch (opcode) {
	case OP_MULTIPACKET_EXT:
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_MULTIPACKET_EXT from " + m_client->GetFullIP());
	/* fall through */
	case OP_MULTIPACKET: {
		if (opcode == OP_MULTIPACKET)
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: OP_MULTIPACKET from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		if (m_client->IsBanned()) {
			break;
		}

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_MULTIPACKET before finishing handshake");
		}

		CMemFile data_in(buffer, size);
		CMD4Hash reqfilehash = data_in.ReadHash();
		uint64 nSize = (opcode == OP_MULTIPACKET_EXT) ? data_in.ReadUInt64() : 0;

		bool file_not_found = false;
		CKnownFile *reqfile = theApp->sharedfiles->GetFileByID(reqfilehash);
		if (reqfile == NULL) {
			reqfile = theApp->downloadqueue->GetFileByID(reqfilehash);
			if (!(reqfile != NULL && reqfile->GetFileSize() > PARTSIZE)) {
				AddDebugLogLineN(
					logRemoteClient, "Remote client asked for a non-shared file");
				file_not_found = true;
			}
		}

		if (!file_not_found && reqfile->IsLargeFile() && !m_client->SupportsLargeFiles()) {
			AddDebugLogLineN(logRemoteClient,
				"Remote client asked for a large file but doesn't support them");
			file_not_found = true;
		}

		if (!file_not_found && nSize && (reqfile->GetFileSize() != nSize)) {
			AddDebugLogLineN(
				logRemoteClient, "Remote client asked for a file but specified wrong size");
			file_not_found = true;
		}

		if (file_not_found) {
			CPacket *replypacket = new CPacket(OP_FILEREQANSNOFIL, 16, OP_EDONKEYPROT);
			replypacket->Copy16ToDataBuffer(reqfilehash.GetHash());
			theStats::AddUpOverheadFileRequest(replypacket->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_FILEREQANSNOFIL to " + m_client->GetFullIP());
			SendPacket(replypacket, true);
			break;
		}

		if (!m_client->GetWaitStartTime()) {
			m_client->SetWaitStartTime();
		}
		// if we are downloading this file, this could be a new source
		// no passive adding of files with only one part
		if (reqfile->IsPartFile() && reqfile->GetFileSize() > PARTSIZE) {
			if (thePrefs::GetMaxSourcePerFile() >
				static_cast<CPartFile *>(reqfile)->GetSourceCount()) {
				theApp->downloadqueue->CheckAndAddKnownSource(
					static_cast<CPartFile *>(reqfile), m_client);
			}
		}
		if (m_client->GetUploadFileID() != reqfilehash) {
			m_client->SetCommentDirty();
		}
		m_client->SetUploadFileID(reqfile);
		CMemFile data_out(128);
		data_out.WriteHash(reqfile->GetFileHash());
		// Clients ask each thing once. Answering every repeat turns a small packet into megabytes.
		std::set<uint8> answered;
		const auto answerOnce = [&answered](uint8 request) {
			if (!answered.insert(request).second) {
				throw wxString("Client repeats a request in OP_MULTIPACKET");
			}
		};
		while (data_in.GetLength() - data_in.GetPosition()) {
			if (!m_client) {
				throw wxString("Client suddenly disconnected");
			}
			uint8 opcode_in = data_in.ReadUInt8();
			switch (opcode_in) {
			case OP_REQUESTFILENAME: {
				answerOnce(opcode_in);
				AddDebugLogLineN(logRemoteClient,
					"Remote Client: OP_MULTIPACKET has OP_REQUESTFILENAME");
				m_client->ProcessExtendedInfo(&data_in, reqfile);
				data_out.WriteUInt8(OP_REQFILENAMEANSWER);

				// Since it's for somebody else to see, we need to send the prettified
				// filename, rather than the (possibly) mangled actual filename
				data_out.WriteString(
					reqfile->GetFileName().GetPrintable(), m_client->GetUnicodeSupport());
				break;
			}
			case OP_AICHFILEHASHREQ: {
				answerOnce(opcode_in);
				AddDebugLogLineN(logRemoteClient,
					"Remote Client: OP_MULTIPACKET has OP_AICHFILEHASHANS");
				if (m_client->IsSupportingAICH() &&
					reqfile->GetAICHHashset()->GetStatus() == AICH_HASHSETCOMPLETE &&
					reqfile->GetAICHHashset()->HasValidMasterHash()) {
					data_out.WriteUInt8(OP_AICHFILEHASHANS);
					reqfile->GetAICHHashset()->GetMasterHash().Write(&data_out);
				}
				break;
			}
			case OP_SETREQFILEID: {
				answerOnce(opcode_in);
				AddDebugLogLineN(
					logRemoteClient, "Remote Client: OP_MULTIPACKET has OP_SETREQFILEID");
				data_out.WriteUInt8(OP_FILESTATUS);
				reqfile->WritePartStatus(&data_out);
				break;
			}
			// We still send the source packet separately..
			// We could send it within this packet.. If agreeded, I will fix it..
			case OP_REQUESTSOURCES2:
			case OP_REQUESTSOURCES: {
				answerOnce(opcode_in);
				AddDebugLogLineN(logRemoteClient,
					"Remote Client: OP_MULTIPACKET has OP_REQUESTSOURCES(2)");
				uint8 byRequestedVersion = 0;
				uint16 byRequestedOptions = 0;
				if (opcode_in ==
					OP_REQUESTSOURCES2) { // SX2 requests contains additional data
					byRequestedVersion = data_in.ReadUInt8();
					byRequestedOptions = data_in.ReadUInt16();
				}

				AnswerSourceRequest(reqfile, byRequestedVersion, byRequestedOptions, false);
				break;
			}
			}
		}
		if (data_out.GetLength() > 16) {
			CPacket *reply = new CPacket(data_out, OP_EMULEPROT, OP_MULTIPACKETANSWER);
			theStats::AddUpOverheadFileRequest(reply->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_MULTIPACKETANSWER to " + m_client->GetFullIP());
			SendPacket(reply, true);
		}
		break;
	}

	case OP_MULTIPACKETANSWER: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_MULTIPACKETANSWER from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		if (m_client->IsBanned()) {
			break;
		}

		// See ProcessHelloTypePacket(): zero is not an address Kad can bootstrap
		// from, and asking it to burns the throttle that paces real attempts.
		if (m_client->GetIP() != 0 && m_client->GetKadPort() && m_client->GetKadVersion() > 1) {
			Kademlia::CKademlia::Bootstrap(
				wxUINT32_SWAP_ALWAYS(m_client->GetIP()), m_client->GetKadPort());
		}

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_MULTIPACKETANSWER before finishing handshake");
		}

		CMemFile data_in(buffer, size);
		CMD4Hash reqfilehash = data_in.ReadHash();
		const CPartFile *reqfile = theApp->downloadqueue->GetFileByID(reqfilehash);
		if (!reqfile) {
			throw wxString(" Wrong File ID: (OP_MULTIPACKETANSWER; reqfile==NULL)");
		}
		if (!m_client->GetRequestFile()) {

			throw wxString(" Wrong File ID: OP_MULTIPACKETANSWER; client->reqfile==NULL)");
		}
		if (reqfile != m_client->GetRequestFile()) {
			throw wxString(" Wrong File ID: OP_MULTIPACKETANSWER; reqfile!=client->reqfile)");
		}
		while (data_in.GetLength() - data_in.GetPosition()) {
			// Some of the cases down there can actually send a packet and lose the client
			if (!m_client) {
				throw wxString("Client suddenly disconnected");
			}
			uint8 opcode_in = data_in.ReadUInt8();
			switch (opcode_in) {
			case OP_REQFILENAMEANSWER: {
				if (!m_client) {
					throw wxString("Client suddenly disconnected");
				} else {
					m_client->ProcessFileInfo(&data_in, reqfile);
				}
				break;
			}
			case OP_FILESTATUS: {
				if (!m_client) {
					throw wxString("Client suddenly disconnected");
				} else {
					m_client->ProcessFileStatus(false, &data_in, reqfile);
				}
				break;
			}
			case OP_AICHFILEHASHANS: {
				if (!m_client) {
					throw wxString("Client suddenly disconnected");
				} else {
					m_client->ProcessAICHFileHash(&data_in, reqfile);
				}
				break;
			}
			}
		}

		break;
	}

	case OP_EMULEINFO: { // 0.43b
		theStats::AddDownOverheadOther(size);

		if (!m_client->ProcessMuleInfoPacket(buffer, size)) {
			AddDebugLogLineN(
				logRemoteClient, "Remote Client: OP_EMULEINFO from " + m_client->GetFullIP());

			// Not an OS Info packet, so an old client. Start secure identification if
			// we have received both eD2K and eMule info (old eMule).
			if (m_client->GetInfoPacketsReceived() == IP_BOTH) {
				m_client->InfoPacketsReceived();
			}
			m_client->SendMuleInfoPacket(true);
		} else {
			AddDebugLogLineN(logRemoteClient, "Remote Client: OP_EMULEINFO is an OS_INFO");
		}
		break;
	}
	case OP_EMULEINFOANSWER: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_EMULEINFOANSWER from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);

		m_client->ProcessMuleInfoPacket(buffer, size);
		// start secure identification, if
		//  - we have received eD2K and eMule info (old eMule)

		if (m_client->GetInfoPacketsReceived() == IP_BOTH) {
			m_client->InfoPacketsReceived();
		}

		break;
	}

	case OP_SECIDENTSTATE: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_SECIDENTSTATE from " + m_client->GetFullIP());

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_SECIDENTSTATE before finishing handshake");
		}
		m_client->ProcessSecIdentStatePacket(buffer, size);
		// ProcessSecIdentStatePacket() might cause the socket to die, so check
		if (m_client) {
			int SecureIdentState = m_client->GetSecureIdentState();
			if (SecureIdentState == IS_SIGNATURENEEDED) {
				m_client->SendSignaturePacket();
			} else if (SecureIdentState == IS_KEYANDSIGNEEDED) {
				m_client->SendPublicKeyPacket();
				// SendPublicKeyPacket() might cause the socket to die, so check
				if (m_client) {
					m_client->SendSignaturePacket();
				}
			}
		}
		break;
	}

	case OP_PUBLICKEY: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_PUBLICKEY from " + m_client->GetFullIP());

		if (m_client->IsBanned()) {
			break;
		}

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_PUBLICKEY before finishing handshake");
		}

		m_client->ProcessPublicKeyPacket(buffer, size);
		break;
	}
	case OP_SIGNATURE: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_SIGNATURE from " + m_client->GetFullIP());

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_COMPRESSEDPART before finishing handshake");
		}

		m_client->ProcessSignaturePacket(buffer, size);
		if (m_client->GetHashProof() == SecIdent::HashProof::Pending) {
			break; // Not a valid packet, so the signature is still due.
		}
		m_client->SendQueuedChat();
		std::vector<SHeldPacket> held;
		held.swap(m_heldPackets);
		m_heldBytes = 0;
		for (const SHeldPacket &waiting : held) {
			if (!m_client) {
				break;
			}
			ProcessPacket(waiting.payload.data(), waiting.payload.size(), waiting.opcode);
		}
		break;
	}
	case OP_SENDINGPART_I64:
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_SENDINGPART_I64 from " + m_client->GetFullIP());
	/* fall through */
	case OP_COMPRESSEDPART_I64:
		if (opcode == OP_COMPRESSEDPART_I64)
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: OP_COMPRESSEDPART_I64 from " + m_client->GetFullIP());
	/* fall through */
	case OP_COMPRESSEDPART: { // 0.47a
		if (opcode == OP_COMPRESSEDPART)
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: OP_COMPRESSEDPART from " + m_client->GetFullIP());

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_COMPRESSEDPART before finishing handshake");
		}

		if (m_client->GetRequestFile() && !m_client->GetRequestFile()->IsStopped() &&
			(m_client->GetRequestFile()->GetStatus() == PS_READY ||
				m_client->GetRequestFile()->GetStatus() == PS_EMPTY)) {

			m_client->ProcessBlockPacket(buffer,
				size,
				(opcode != OP_SENDINGPART_I64),
				(opcode == OP_COMPRESSEDPART_I64) || (opcode == OP_SENDINGPART_I64));

			if (m_client && (m_client->GetRequestFile()->IsStopped() ||
						m_client->GetRequestFile()->GetStatus() == PS_PAUSED ||
						m_client->GetRequestFile()->GetStatus() == PS_ERROR)) {
				if (!m_client->GetSentCancelTransfer()) {
					CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
					theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
					AddDebugLogLineN(logLocalClient,
						"Local Client: OP_CANCELTRANSFER to " +
							m_client->GetFullIP());
					m_client->SendPacket(packet, true, true);

					if (m_client) {
						m_client->SetSentCancelTransfer(1);
					}
				}

				if (m_client) {
					m_client->SetDownloadState(m_client->GetRequestFile()->IsStopped()
									   ? DS_NONE
									   : DS_ONQUEUE);
				}
			}
		} else {
			if (!m_client->GetSentCancelTransfer()) {
				CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
				theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
				AddDebugLogLineN(logLocalClient,
					"Local Client: OP_CANCELTRANSFER to " + m_client->GetFullIP());
				m_client->SendPacket(packet, true, true);

				if (m_client) {
					m_client->SetSentCancelTransfer(1);
				}
			}

			if (m_client) {
				m_client->SetDownloadState((m_client->GetRequestFile() == NULL ||
								   m_client->GetRequestFile()->IsStopped())
								   ? DS_NONE
								   : DS_ONQUEUE);
			}
		}
		break;
	}
	case OP_REQUESTPARTS_I64: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REQUESTPARTS_I64 from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		m_client->ProcessRequestPartsPacket(buffer, size, true);

		break;
	}
	case OP_QUEUERANKING: { // 0.43b
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_QUEUERANKING from " + m_client->GetFullIP());

		theStats::AddDownOverheadOther(size);

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_QUEUERANKING before finishing handshake");
		}

		if (size != 12) {
			throw wxString("Invalid size (OP_QUEUERANKING)");
		}

		uint16 newrank = PeekUInt16(buffer);
		m_client->SetRemoteQueueFull(false);
		m_client->SetRemoteQueueRank(newrank);
		break;
	}
	case OP_REQUESTSOURCES2:
	case OP_REQUESTSOURCES: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REQUESTSOURCES from " + m_client->GetFullIP());

		theStats::AddDownOverheadSourceExchange(size);

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_REQUESTSOURCES before finishing handshake");
		}

		// SX2 prefixes the file hash with a version byte and two option bytes.
		if (size != (opcode == OP_REQUESTSOURCES2 ? 19u : 16u)) {
			throw wxString("Invalid size (OP_REQUESTSOURCES)");
		}

		uint8 byRequestedVersion = 0;
		uint16 byRequestedOptions = 0;
		CMemFile data_in(buffer, size);
		if (opcode == OP_REQUESTSOURCES2) { // SX2 requests contains additional data
			byRequestedVersion = data_in.ReadUInt8();
			byRequestedOptions = data_in.ReadUInt16();
		}

		// first check shared file list, then download list
		const CMD4Hash fileID = data_in.ReadHash();
		CKnownFile *file = theApp->sharedfiles->GetFileByID(fileID);
		if (!file) {
			file = theApp->downloadqueue->GetFileByID(fileID);
		}
		AnswerSourceRequest(file, byRequestedVersion, byRequestedOptions, true);
		break;
	}
	case OP_ANSWERSOURCES: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_ANSWERSOURCES from " + m_client->GetFullIP());

		theStats::AddDownOverheadSourceExchange(size);

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_ANSWERSOURCES before finishing handshake");
		}

		CMemFile data(buffer, size);
		CMD4Hash hash = data.ReadHash();
		CKnownFile *file = theApp->downloadqueue->GetFileByID(hash);
		if (file) {
			if (file->IsPartFile()) {
				static_cast<CPartFile *>(file)->SetLastAnsweredTime();
				static_cast<CPartFile *>(file)->AddClientSources(&data,
					SF_SOURCE_EXCHANGE,
					m_client->GetSourceExchange1Version(),
					false,
					m_client);
			}
		}
		break;
	}
	case OP_ANSWERSOURCES2: {
		theStats::AddDownOverheadSourceExchange(size);

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_ANSWERSOURCES2 before finishing handshake");
		}

		CMemFile data(buffer, size);
		uint8 byVersion = data.ReadUInt8();
		CMD4Hash hash = data.ReadHash();
		CKnownFile *file = theApp->downloadqueue->GetFileByID(hash);
		if (file) {
			if (file->IsPartFile()) {
				static_cast<CPartFile *>(file)->SetLastAnsweredTime();
				static_cast<CPartFile *>(file)->AddClientSources(
					&data, SF_SOURCE_EXCHANGE, byVersion, true, m_client);
			}
		}
		break;
	}
	case OP_FILEDESC: { // 0.43b
		AddDebugLogLineN(logRemoteClient, "Remote Client: OP_FILEDESC from " + m_client->GetFullIP());

		theStats::AddDownOverheadFileRequest(size);

		if (!m_client->CheckHandshakeFinished()) {
			throw wxString("Client send OP_FILEDESC before finishing handshake");
		}

		m_client->ProcessMuleCommentPacket(buffer, size);
		break;
	}

	// Unsupported
	case OP_REQUESTPREVIEW: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REQUESTPREVIEW  from " + m_client->GetFullIP());
		break;
	}
	// Unsupported
	case OP_PREVIEWANSWER: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_PREVIEWANSWER from " + m_client->GetFullIP());
		break;
	}

	case OP_PUBLICIP_ANSWER: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_PUBLICIP_ANSWER from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		m_client->ProcessPublicIPAnswer(buffer, size);
		break;
	}
	case OP_PUBLICIP_REQ: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_PUBLICIP_REQ from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		// The answer carries four bytes, so a peer with no ed2k wire form has no
		// answer to give. Zero is not one: it names nobody, and a peer that took it
		// for its public address would advertise 0.0.0.0 to everyone else. Staying
		// silent is what the field already means by absent.
		if (m_client->GetIP() == 0) {
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: OP_PUBLICIP_REQ unanswerable, no IPv4 form for " +
					m_client->GetUserAddress().ToWxString());
			break;
		}
		CPacket *pPacket = new CPacket(OP_PUBLICIP_ANSWER, 4, OP_EMULEPROT);
		pPacket->CopyUInt32ToDataBuffer(m_client->GetIP());
		theStats::AddUpOverheadOther(pPacket->GetPacketSize());
		AddDebugLogLineN(
			logLocalClient, "Local Client: OP_PUBLICIP_ANSWER to" + m_client->GetFullIP());
		SendPacket(pPacket);
		break;
	}
	case OP_AICHANSWER: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_AICHANSWER from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		m_client->ProcessAICHAnswer(buffer, size);
		break;
	}
	case OP_AICHREQUEST: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_AICHREQUEST from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		// Each OP_AICHREQUEST reads a hash set from known2.met (an indexed seek, see
		// CAICHHashSet::LoadHashSet) and builds recovery data. Unlimited, a hostile peer
		// can hammer this with 16-byte packets and burn the seeder's disk and CPU, so treat
		// repeats like the file-request paths.
		m_client->CheckForAggressive();
		if (m_client->IsBanned()) {
			break;
		}
		m_client->ProcessAICHRequest(buffer, size);
		break;
	}
	case OP_AICHFILEHASHANS: {
		// those should not be received normally, since we should only get those in MULTIPACKET
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_AICHFILEHASHANS from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		CMemFile data(buffer, size);
		m_client->ProcessAICHFileHash(&data, NULL);
		break;
	}
	case OP_AICHFILEHASHREQ: {
		// those should not be received normally, since we should only get those in MULTIPACKET
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_AICHFILEHASHREQ from " + m_client->GetFullIP());
		CMemFile data(buffer, size);
		CMD4Hash hash = data.ReadHash();
		CKnownFile *pPartFile = theApp->sharedfiles->GetFileByID(hash);
		if (pPartFile == NULL) {
			break;
		}

		if (m_client->IsSupportingAICH() &&
			pPartFile->GetAICHHashset()->GetStatus() == AICH_HASHSETCOMPLETE &&
			pPartFile->GetAICHHashset()->HasValidMasterHash()) {
			CMemFile data_out;
			data_out.WriteHash(hash);
			pPartFile->GetAICHHashset()->GetMasterHash().Write(&data_out);
			CPacket *packet = new CPacket(data_out, OP_EMULEPROT, OP_AICHFILEHASHANS);
			theStats::AddUpOverheadOther(packet->GetPacketSize());
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_AICHFILEHASHANS to" + m_client->GetFullIP());
			SendPacket(packet);
		}
		break;
	}
	case OP_CALLBACK: {
		AddDebugLogLineN(logRemoteClient, "Remote Client: OP_CALLBACK from " + m_client->GetFullIP());
		theStats::AddDownOverheadFileRequest(size);
		if (!Kademlia::CKademlia::IsRunning()) {
			break;
		}
		CMemFile data(buffer, size);
		CUInt128 check = data.ReadUInt128();
		uint8_t receivedBytes[16];
		check.ToByteArray(receivedBytes);
		// Our buddy ID is the inverse of our own Kad ID; the relayed ID may carry either
		// layout, depending on the requester and the buddy that relayed it (#1835).
		CUInt128 ownBuddyID(true);
		ownBuddyID ^= Kademlia::CKademlia::GetPrefs()->GetKadID();
		uint8_t expectedBytes[16];
		ownBuddyID.ToByteArray(expectedBytes);
		if (!Kademlia::MatchesBuddyIdEitherLayout(receivedBytes, expectedBytes)) {
			break;
		}
		++theApp->clientlist->GetBuddyStats().own.callbacksReceived;
		CUInt128 fileid = data.ReadUInt128();
		uint8_t fileid2[16];
		fileid.ToByteArray(fileid2);
		const CMD4Hash fileHash(fileid2);
		if (theApp->sharedfiles->GetFileByID(fileHash) == NULL) {
			if (theApp->downloadqueue->GetFileByID(fileHash) == NULL) {
				break;
			}
		}

		// The buddy relays the IPv4 it saw in Kad's host order. Read apart: the swap macro
		// evaluates its argument once per byte.
		const uint32 kadIP = data.ReadUInt32();
		const uint32 ip = wxUINT32_SWAP_ALWAYS(kadIP);
		const uint16 tcp = data.ReadUInt16();
		theApp->clientudp->AnswerKadCallback(
			ip, tcp, buffer, size, m_client->GetModCapabilities().RelaysKadCallbackCrypt());
		break;
	}

	case OP_BUDDYPING: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_BUDDYPING from " + m_client->GetFullIP());
		theStats::AddDownOverheadKad(size);

		if (!theApp->clientlist->IsServedBuddyLinked(m_client) || m_client->GetKadVersion() == 0 ||
			!m_client->AllowIncomingBuddyPing()) {
			// This ping was not from our buddy or wrong version or packet sent to fast. Ignore
			break;
		}

		m_client->RecordBuddyPingReceived();
		CPacket *replypacket = new CPacket(OP_BUDDYPONG, 0, OP_EMULEPROT);
		theStats::AddUpOverheadKad(replypacket->GetPacketSize());
		AddDebugLogLineN(logLocalClient, "Local Client: OP_BUDDYPONG to " + m_client->GetFullIP());
		SendPacket(replypacket);
		break;
	}
	case OP_BUDDYPONG: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_BUDDYPONG from " + m_client->GetFullIP());
		theStats::AddDownOverheadKad(size);

		CUpDownClient *buddy = theApp->clientlist->GetBuddy();
		if (buddy != m_client || m_client->GetKadVersion() == 0) {
			// This pong was not from our buddy or wrong version. Ignore
			break;
		}
		m_client->RecordBuddyPongReceived();
		break;
	}
	case OP_REASKCALLBACKTCP: {
		theStats::AddDownOverheadFileRequest(size);
		CUpDownClient *buddy = theApp->clientlist->GetBuddy();
		if (buddy != m_client) {
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: OP_REASKCALLBACKTCP from " + m_client->GetFullIP() +
					" which is not our buddy!");
			// This callback was not from our buddy.. Ignore.
			break;
		}
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_REASKCALLBACKTCP from " + m_client->GetFullIP());
		CMemFile data_in(buffer, size);
		uint32 destip = data_in.ReadUInt32();
		if (destip == 0xFFFFFFFF) {
			// eMuleAI and eMule-Qt send an IPv6 requester as this plus 16 address bytes and the
			// port. We serve no such requester, and reading it as IPv4 would aim at
			// 255.255.255.255.
			constexpr size_t kIPv6RequesterSize = 16 + 2;
			const size_t controlOffset = data_in.GetPosition() + kIPv6RequesterSize;
			if (size >= controlOffset && NatRendezvous::IsForwardedControl(
							     buffer + controlOffset, size - controlOffset)) {
				// A rendezvous, not a reask: counted as received and ignored, as the IPv4
				// ones that cannot be acted on.
				++theApp->clientlist->GetBuddyStats().own.rendezvous.received;
			} else {
				++theApp->clientlist->GetBuddyStats().own.reasksReceived;
			}
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: OP_REASKCALLBACKTCP for an IPv6 requester from " +
					m_client->GetFullIP() + ", ignored");
			break;
		}
		uint16 destport = data_in.ReadUInt16();
		const uint64 controlOffset = data_in.GetPosition();
		// Where a reask has its file hash, a forwarded control payload has 16 zero bytes and an
		// opcode. It is no reask: answering it with OP_FILENOTFOUND would make the requester drop us.
		if (NatRendezvous::IsForwardedControl(buffer + controlOffset, size - controlOffset)) {
			theApp->clientudp->HandleForwardedControl(
				destip, destport, buffer + controlOffset, size - controlOffset);
			break;
		}
		++theApp->clientlist->GetBuddyStats().own.reasksReceived;
		CMD4Hash hash = data_in.ReadHash();
		CKnownFile *reqfile = theApp->sharedfiles->GetFileByID(hash);

		bool bSenderMultipleIpUnknown = false;
		CUpDownClient *sender = theApp->uploadqueue->GetWaitingClientByIP_UDP(
			CNetworkAddress::FromIPv4NetworkOrderOrAbsent(destip),
			destport,
			true,
			&bSenderMultipleIpUnknown);
		if (!reqfile) {
			AddDebugLogLineN(
				logLocalClient, "Local Client: OP_FILENOTFOUND to " + m_client->GetFullIP());
			CPacket *response = new CPacket(OP_FILENOTFOUND, 0, OP_EMULEPROT);
			theStats::AddUpOverheadFileRequest(response->GetPacketSize());
			if (sender) {
				theApp->clientudp->SendPacket(response,
					destip,
					destport,
					sender->ShouldReceiveCryptUDPPackets(),
					sender->GetUserHash().GetHash(),
					false,
					0);
			} else {
				theApp->clientudp->SendPacket(
					response, destip, destport, false, NULL, false, 0);
			}
			break;
		}

		if (sender) {
			// Make sure we are still thinking about the same file
			if (hash == sender->GetUploadFileID()) {
				sender->AddAskedCount();
				sender->SetLastUpRequest();
				// UDPVersion has to be checked because the first version of
				// extended UDP info did not go through ProcessExtendedInfo. Later
				// changes to the extended info need no change here.
				if (sender->GetUDPVersion() > 3) {
					sender->ProcessExtendedInfo(&data_in, reqfile);
				} else if (sender->GetUDPVersion() > 2) {
					uint16 nCompleteCountLast = sender->GetUpCompleteSourcesCount();
					uint16 nCompleteCountNew = data_in.ReadUInt16();
					sender->SetUpCompleteSourcesCount(nCompleteCountNew);
					if (nCompleteCountLast != nCompleteCountNew) {
						reqfile->UpdatePartsInfo();
					}
				}

				CMemFile data_out(128);
				if (sender->GetUDPVersion() > 3) {
					reqfile->WritePartStatus(&data_out);
				}

				data_out.WriteUInt16(sender->GetUploadQueueWaitingPosition());
				CPacket *response = new CPacket(data_out, OP_EMULEPROT, OP_REASKACK);
				theStats::AddUpOverheadFileRequest(response->GetPacketSize());
				AddDebugLogLineN(logLocalClient,
					"Local Client UDP: OP_REASKACK to " + m_client->GetFullIP());
				theApp->clientudp->SendPacket(response,
					destip,
					destport,
					sender->ShouldReceiveCryptUDPPackets(),
					sender->GetUserHash().GetHash(),
					false,
					0);
			} else {
				AddDebugLogLineN(logListenSocket,
					"Client UDP socket; OP_REASKCALLBACKTCP; reqfile does not match");
			}
		} else {
			if (!bSenderMultipleIpUnknown) {
				if ((theStats::GetWaitingUserCount() + 50) > thePrefs::GetQueueSize()) {
					AddDebugLogLineN(logLocalClient,
						"Local Client: OP_QUEUEFULL to " + m_client->GetFullIP());
					CPacket *response = new CPacket(OP_QUEUEFULL, 0, OP_EMULEPROT);
					theStats::AddUpOverheadFileRequest(response->GetPacketSize());
					theApp->clientudp->SendPacket(
						response, destip, destport, false, NULL, false, 0);
				}
			} else {
				AddDebugLogLineN(logRemoteClient,
					CFormat("OP_REASKCALLBACKTCP Packet received - multiple clients with "
						"the same IP but different UDP port found. Possible UDP "
						"Portmapping problem, enforcing TCP connection. IP: %s, "
						"Port: %u") %
						Uint32toStringIP(destip) % destport);
			}
		}
		break;
	}
	case OP_CHATCAPTCHAREQ: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_CHATCAPTCHAREQ from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		CMemFile data_in(buffer, size);
		m_client->ProcessCaptchaRequest(&data_in);
		break;
	}
	case OP_CHATCAPTCHARES: {
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_CHATCAPTCHARES from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		if (size) {
			m_client->ProcessCaptchaReqRes(buffer[0]);
		}
		break;
	}
	case OP_FWCHECKUDPREQ: { // Support required for Kadversion >= 6
		AddDebugLogLineN(
			logRemoteClient, "Remote Client: OP_FWCHECKUDPREQ from " + m_client->GetFullIP());
		theStats::AddDownOverheadOther(size);
		CMemFile data_in(buffer, size);
		m_client->ProcessFirewallCheckUDPRequest(&data_in);
		break;
	}
	case OP_KAD_FWTCPCHECK_ACK: { // Support required for Kadversion >= 7
		AddDebugLogLineN(logRemoteClient,
			"Remote Client: OP_KAD_FWTCPCHECK_ACK from " + m_client->GetFullIP());
		if (!ProvesOwnTcpPortReachable(m_opener, HasTransport())) {
			// Not taken from the request list, so it doesn't use up that checker's reply.
			AddDebugLogLineN(logRemoteClient,
				"Ignored OP_KAD_FWTCPCHECK_ACK from " + m_client->GetFullIP() +
					": the connection doesn't prove our TCP port");
		} else if (theApp->clientlist->TakeKadFirewallReply(
				   m_client->GetIP(), Kademlia::CFirewallCheckRequests::Reply::Reachable)) {
			if (Kademlia::CKademlia::IsRunning()) {
				Kademlia::CKademlia::GetPrefs()->IncFirewalled();
			}
		} else {
			AddDebugLogLineN(logListenSocket,
				"Received unrequested OP_KAD_FWTCPCHECK_ACK packet from " +
					m_client->GetFullIP());
		}
		break;
	}
	default:
		theStats::AddDownOverheadOther(size);
		AddDebugLogLineN(logRemoteClient,
			CFormat("eMule packet : unknown opcode: %i %x from %s") % opcode % opcode %
				m_client->GetFullIP());
		break;
	}

	return true;
}

bool CClientTCPSocket::ProcessED2Kv2Packet(const uint8_t *buffer, uint32 size, uint8 opcode)
{
#ifdef __PACKET_RECV_DUMP__
	DumpMem(buffer, size);
#endif

	if (!m_client) {
		throw wxString("Unknown clients sends extended ED2Kv2 protocol packet");
	}

	CMemFile data(buffer, size);
	try {
		switch (opcode) {
		case OP_QUEUERANK: {
			AddDebugLogLineN(logRemoteClient,
				"Remote Client: ED2Kv2 OP_QUEUERANK from " + m_client->GetFullIP());

			// The tag count. Only the first tag, the rank, is read.
			data.ReadUInt8();
			m_client->SetRemoteQueueRank(data.GetIntTagValue());

			theStats::AddDownOverheadFileRequest(size);
			break;
		}

		default:
			theStats::AddDownOverheadOther(size);
			AddDebugLogLineN(logRemoteClient,
				CFormat("ED2Kv2 packet : unknown opcode: %i %x from %s") % opcode % opcode %
					m_client->GetFullIP());
		}
	} catch (...) {
		AddDebugLogLineN(logRemoteClient,
			CFormat("ED2Kv2 packet is corrupt at pos %i! opcode: %i %x from %s") %
				data.GetPosition() % opcode % opcode % m_client->GetFullIP());
		throw;
	}

	return true;
}

void CClientTCPSocket::OnConnect(int nErrorCode)
{
	if (nErrorCode) {
		OnError(nErrorCode);
		return;
	}
#ifdef AMULE_UTP_TRANSPORT
	m_streamConnected = true;
#endif
	if (!m_client) {
		AddDebugLogLineN(logClient, "Couldn't send hello packet (Client deleted!)");
	} else if (!m_client->SendHelloPacket()) {
		AddDebugLogLineN(
			logClient, "Couldn't send hello packet (Client deleted by SendHelloPacket!)");
	} else {
		ResetTimeOutTimer();
	}
}

void CClientTCPSocket::OnSend(int nErrorCode)
{
	ResetTimeOutTimer();
	CEMSocket::OnSend(nErrorCode);
}

void CClientTCPSocket::OnReceive(int nErrorCode)
{
	ResetTimeOutTimer();
	if (m_connectionCountPending) {
		// The first read event of a deferred socket follows its peer's first data.
		m_connectionCountPending = false;
		theApp->listensocket->AddConnection();
	}
	// We might have updated ipfilter
	wxASSERT(m_remoteAddress.IsPresent());

	if (theApp->ipfilter->IsFiltered(m_remoteAddress)) {
		if (m_client) {
			m_client->Safe_Delete();
		}
		Safe_Delete();
		AddDebugLogLineN(
			logIPFilter, "A connected client was dropped by IPFilter on new packet received");
	} else {
		CEMSocket::OnReceive(nErrorCode);
	}
}

void CClientTCPSocket::OnError(int nErrorCode)
{
	// 0.42e + Kry changes for handling of socket lost events
	wxString strError;

	if ((nErrorCode == 0) || (nErrorCode == 7) || (nErrorCode == 0xFEFF)) {
		if (m_client) {
			if (!m_client->GetUserName().IsEmpty()) {
				strError = "Client '" + m_client->GetUserName() + "'";
			} else {
				strError = "An unnamed client";
			}
			strError += " (IP:" + m_client->GetFullIP() + ") ";
		} else {
			strError = "A client ";
		}
		if (nErrorCode == 0) {
			strError += "closed connection.";
		} else if (nErrorCode == 0xFEFF) {
			strError += " caused a wxSOCKET_LOST event.";
		} else {
			strError += "caused a socket blocking error.";
		}
	} else {
		if (theLogger.IsEnabled(logClient) && nErrorCode != 107) {
			// 0    -> No Error / Disconnect
			// 107  -> Transport endpoint is not connected
			if (m_client) {
				if (!m_client->GetUserName().IsEmpty()) {
					strError = CFormat("OnError: Client '%s' (IP:%s) caused an error: "
							   "%u. Disconnecting client!") %
						   m_client->GetUserName() % m_client->GetFullIP() %
						   nErrorCode;
				} else {
					strError = CFormat("OnError: Unknown client (IP:%s) caused an error: "
							   "%u. Disconnecting client!") %
						   m_client->GetFullIP() % nErrorCode;
				}
			} else {
				strError = CFormat("OnError: A client caused an error or did something bad "
						   "(error %u). Disconnecting client !") %
					   nErrorCode;
			}
		} else {
			strError = "Error 107 (Transport endpoint is not connected)";
		}
	}

	Disconnect(strError);
}

bool CClientTCPSocket::PacketReceived(CPacket *packet)
{
	bool bResult = false;
	uint32 uRawSize = packet->GetPacketSize();
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	if (m_abandonedAt != 0) {
		// Whatever the peer still sends here, it sends again on the stream kept.
		theStats::AddDownOverheadOther(uRawSize);
		return true;
	}
#endif
#ifdef AMULE_UTP_TRANSPORT
	m_packetReceived = true;
#endif

	AddDebugLogLineN(logRemoteClient,
		CFormat("Packet with protocol %x, opcode %x, size %u received from %s") %
			packet->GetProtocol() % packet->GetOpCode() % packet->GetPacketSize() %
			(m_client ? m_client->GetFullIP() : "Unknown Client"));

	if (m_client) {
		m_client->ForgetOldIdentityProof();
	}

	wxString exception;

	try {
		bool process = true;

		if ((packet->GetProtocol() == OP_PACKEDPROT) ||
			(packet->GetProtocol() == OP_ED2KV2PACKEDPROT)) {

			if (!packet->UnPackPacket()) {
				AddDebugLogLineN(logZLib, "Failed to decompress client TCP packet.");
				bResult = false;
				process = false;
			} else {
				AddDebugLogLineN(logRemoteClient,
					CFormat("Packet unpacked, new protocol %x, opcode %x, size %u") %
						packet->GetProtocol() % packet->GetOpCode() %
						packet->GetPacketSize());
			}
		}

		if (process) {
			switch (packet->GetProtocol()) {
			case OP_EDONKEYPROT:
				bResult =
					ProcessPacket(packet->GetDataBuffer(), uRawSize, packet->GetOpCode());
				break;
			case OP_EMULEPROT:
				bResult = ProcessExtPacket(packet->GetDataBuffer(),
					packet->GetPacketSize(),
					packet->GetOpCode());
				break;
			case OP_ED2KV2HEADER:
				bResult = ProcessED2Kv2Packet(packet->GetDataBuffer(),
					packet->GetPacketSize(),
					packet->GetOpCode());
				break;
			case OP_ED2KV2PACKEDPROT:
			case OP_PACKEDPROT:
				// Packed inside packed?
				wxFAIL;
				break;
			default: {
				theStats::AddDownOverheadOther(uRawSize);
				if (m_client) {
					m_client->SetDownloadState(DS_ERROR);
				}
				Disconnect("Unknown protocol");
				bResult = false;
			}
			}
		}
	} catch (const CEOFException &err) {
		exception = "EOF exception: " + err.what();
	} catch (const CInvalidPacket &err) {
		exception = "InvalidPacket exception: " + err.what();
	} catch (const wxString &error) {
		exception = "error: " + (error.IsEmpty() ? wxString("Unknown error") : error);
	} catch (const CHelloFromOtherHost &otherHost) {
		// Not an error of this source: its route led elsewhere, so the next route is tried.
		Disconnect(otherHost.reason);
		return false;
	}

	if (!exception.IsEmpty()) {
#ifdef __DEBUG__
		AddDebugLogLineN(logPacketErrors,
			CFormat("Caught %s\nOn packet with protocol %x, opcode %x, size %u\tClientData: "
				"%s\n") %
				exception % packet->GetProtocol() % packet->GetOpCode() %
				packet->GetPacketSize() %
				(m_client ? m_client->GetClientFullInfo() : "Unknown"));

#endif
		if (m_client) {
			m_client->SetDownloadState(DS_ERROR);
		}

		AddDebugLogLineN(logClient,
			CFormat("Client '%s' (IP: %s) caused an error (%s). Disconnecting client!") %
				(m_client ? m_client->GetUserName() : wxString("Unknown")) %
				(m_client ? m_client->GetFullIP() : wxString("Unknown")) % exception);

		Disconnect("Caught exception on CClientTCPSocket::ProcessPacket\n");
	}

	if (bResult && exception.IsEmpty() && m_client && m_client->GetKadState() == KS_CONNECTED_BUDDY) {
		m_client->RecordBuddyPacketReceived();
	}
	return bResult;
}

SocketSentBytes CClientTCPSocket::SendControlData(
	uint32 maxNumberOfBytesToSend, uint32 overchargeMaxBytesToSend)
{
	SocketSentBytes returnStatus =
		CEMSocket::SendControlData(maxNumberOfBytesToSend, overchargeMaxBytesToSend);

	if (returnStatus.success &&
		(returnStatus.sentBytesControlPackets > 0 || returnStatus.sentBytesStandardPackets > 0)) {
		ResetTimeOutTimer();
	}

	return returnStatus;
}

SocketSentBytes CClientTCPSocket::SendFileAndControlData(
	uint32 maxNumberOfBytesToSend, uint32 overchargeMaxBytesToSend)
{
	SocketSentBytes returnStatus =
		CEMSocket::SendFileAndControlData(maxNumberOfBytesToSend, overchargeMaxBytesToSend);

	if (returnStatus.success &&
		(returnStatus.sentBytesControlPackets > 0 || returnStatus.sentBytesStandardPackets > 0)) {
		ResetTimeOutTimer();
	}

	return returnStatus;
}

void CClientTCPSocket::AnswerSourceRequest(
	CKnownFile *file, uint8 requestedVersion, uint16 requestedOptions, bool setUploadFile)
{
	theStats::AddPublishEvent(EPublishEvent::SourceRequestReceived);
	// Just in case a mod messes with version numbers.
	if (requestedVersion == 0 && m_client->GetSourceExchange1Version() < 1) {
		theStats::AddPublishEvent(EPublishEvent::SourceRequestUnsupported);
		return;
	}
	if (!file) {
		theStats::AddPublishEvent(EPublishEvent::SourceRequestUnknownFile);
		return;
	}
	if (setUploadFile) {
		// Some clients do not follow the OP_REQUESTFILENAME, OP_SETREQFILEID,
		// OP_REQUESTSOURCES sequence. Those get a random set of sources rather than the
		// optimal one, because we do not know their download part status -- which
		// SetUploadFileID may clear.
		m_client->SetUploadFileID(file);
	}
	// A rare part file may be asked again after 40 minutes, anything else after 90.
	const bool rare = file->IsPartFile() && static_cast<CPartFile *>(file)->GetSourceCount() <= RARE_FILE;
	const uint64 interval = rare ? SOURCECLIENTREASKS : SOURCECLIENTREASKS * MINCOMMONPENALTY;
	const uint64 passed = ::GetTickCount64() - m_client->GetLastSrcReqTime() + CONNECTION_LATENCY;
	if (m_client->GetLastSrcReqTime() != 0 && passed <= interval) {
		theStats::AddPublishEvent(EPublishEvent::SourceRequestTooSoon);
		return;
	}
	m_client->SetLastSrcReqTime();
	CPacket *tosend = file->CreateSrcInfoPacket(m_client, requestedVersion, requestedOptions);
	if (!tosend) {
		theStats::AddPublishEvent(EPublishEvent::SourceRequestNoSources);
		return;
	}
	theStats::AddPublishEvent(EPublishEvent::SourceRequestAnswered);
	theStats::AddUpOverheadSourceExchange(tosend->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_ANSWERSOURCES to " + m_client->GetFullIP());
	SendPacket(tosend, true);
}

void CClientTCPSocket::SendPacket(
	CPacket *packet, bool delpacket, bool controlpacket, uint32 actualPayloadSize)
{
	ResetTimeOutTimer();
	CEMSocket::SendPacket(packet, delpacket, controlpacket, actualPayloadSize);
}
// File_checked_for_headers
