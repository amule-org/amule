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

#include "ClientUDPSocket.h" // Interface declarations

#include <algorithm>
#include <array>

#include <protocol/Protocols.h>
#include <protocol/ed2k/Client2Client/TCP.h> // Sometimes we reply with TCP packets.
#include <protocol/ed2k/Client2Client/UDP.h>
#include <protocol/kad2/Client2Client/UDP.h>
#include <common/EventIDs.h>
#include <common/Format.h>          // Needed for CFormat
#include <protocol/kad/Constants.h> // Needed for KADEMLIAREPUBLISHTIMES

#include "Preferences.h"          // Needed for CPreferences
#include "PartFile.h"             // Needed for CPartFile
#include "updownclient.h"         // Needed for CUpDownClient
#include "UploadQueue.h"          // Needed for CUploadQueue
#include "Packet.h"               // Needed for CPacket
#include "SharedFileList.h"       // Needed for CSharedFileList
#include "DownloadQueue.h"        // Needed for CDownloadQueue
#include "Statistics.h"           // Needed for theStats
#include "amule.h"                // Needed for theApp
#include "ClientList.h"           // Needed for clientlist (buddy support)
#include "KadServedBuddyPolicy.h" // Needed for MaxReaskRelaySize
#include "ClientTCPSocket.h"      // Needed for CClientTCPSocket
#include "MemFile.h"              // Needed for CMemFile
#include "Logger.h"
#include "kademlia/kademlia/Kademlia.h"
#include "kademlia/kademlia/Prefs.h"
#include "kademlia/utils/KadUDPKey.h"
#include <zlib.h>
#include "EncryptedDatagramSocket.h"
#ifdef AMULE_UTP_TRANSPORT
#include "UtpLibraryAdapter.h"
#include "UtpStreamAcceptor.h"
#endif
#include "NatRendezvousProtocol.h" // Needed for ParseRendezvousEnvelope, BuildForwardedRendezvous
#include "NatTTransportPolicy.h"   // Needed for NatTTransport::PeerNamesTransport
#include "ListenSocket.h"          // Needed for AdmitInbound, TooManySockets
#include "UdpObfuscationPolicy.h"  // Needed for ClientCryptHash, ServerUdpReceiveKeys
#include "NetworkFunctions.h"      // Needed for IsGoodIP, IsHintableServedIP
#include "LibSocket.h"             // Needed for GetSocketAdvertisedIPv6, GetSocketLocalIPv6
#ifdef AMULE_QUIC_TRANSPORT
#include "QuicTls.h"
#include "QuicNgtcp2Adapter.h"
#include "QuicSocketTransport.h"
#include "QuicNattProtocol.h"
#include "NatRendezvousPolicy.h"
#include "QuicCapsRequestLedger.h"
#include "QuicCapabilityCache.h"
#endif
#include "GlobalSourceQueue.h" // Needed for AwaitsFirstServerStatus
#include "IPFilter.h"          // Needed for IsFiltered
#ifdef ENABLE_NAT_TRAVERSAL
#include "NatCallback.h"        // Needed for IsServerWayDatagramFromOurServer, ParseForwardedCallback
#include "NatCallbackLog.h"     // Needed for LogForwardedCallback
#include "ServerConnect.h"      // Needed for CServerConnect
#include "Server.h"             // Needed for CServer, and transitively OP_NAT_CALLBACKREQUESTED_UDP
#include "ServerList.h"         // Needed for theApp->serverlist->GetServerByAddress
#include "NatServerHolePunch.h" // Needed for expected punch endpoints
#include "ClientRef.h"          // Needed for a safe temporary dial client
#endif

//
// CClientUDPSocket -- Extended eMule UDP socket
//

namespace
{
#ifdef AMULE_UTP_TRANSPORT
constexpr bool kUtpBuilt = true;
#else
constexpr bool kUtpBuilt = false;
#endif
#ifdef AMULE_QUIC_TRANSPORT
constexpr bool kQuicBuilt = true;
#else
constexpr bool kQuicBuilt = false;
#endif

//! The peer as the log lines have always named it: dotted quad for IPv4. Pair it with
//! AddressWithPort() so an IPv6 one is bracketed.
static wxString PeerAddressText(const CNetworkAddress &source)
{
	return source.IsIPv4() ? Uint32toStringIP(source.ToIPv4NetworkOrderOrZero())
			       : wxString(source.ToString());
}

NatRendezvous::UserHash OwnUserHash()
{
	NatRendezvous::UserHash hash;
	std::copy_n(thePrefs::GetUserHash().GetHash(), hash.size(), hash.begin());
	return hash;
}
} // namespace

#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
bool CClientUDPSocket::NatTObfuscationAvailable(PeerAddressing::PeerIp ip)
{
	// Either family, decided by the address itself: an IPv4 needs a key IP (ClientKeyIP()), a native
	// IPv6 needs one we can pin. Narrowing a native IPv6 to zero would make ClientKeyIP(0) fall back
	// to our own verified public IPv4 and report obfuscation available.
	return NatTObfuscationAvailable(ip.ToNetworkAddress());
}

bool CClientUDPSocket::NatTObfuscationAvailable(const CNetworkAddress &peer)
{
	return thePrefs::IsClientCryptLayerSupported() && CanKeyNatTUdp(peer);
}

bool CClientUDPSocket::SendNatKeyFrame(uint32_t ip, uint16_t port, const NatKeyFrame::Hash &key)
{
	return SendNatKeyFrame(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), port, key);
}

bool CClientUDPSocket::SendNatKeyFrame(
	const CNetworkAddress &peer, uint16_t port, const NatKeyFrame::Hash &key)
{
	CPacket *packet = new CPacket(
		OP_NATT_FRAME_KEY, static_cast<uint32_t>(NatKeyFrame::kHashBytes), OP_UDPRESERVEDPROT2);
	NatKeyFrame::Hash userHash{};
	std::copy_n(thePrefs::GetUserHash().GetHash(), userHash.size(), userHash.begin());
	const auto payload = NatKeyFrame::BuildPayload(userHash);
	packet->CopyToDataBuffer(0, payload.data(), static_cast<unsigned int>(payload.size()));
	return TrySendObfuscatedPacket(packet, peer, port, key.data(), true);
}

namespace
{
//! Our login address, or 0 between server logins, where GetPublicIP() falls back to Kad's view
//! or the LAN address and would drop every key IP.
uint32_t LoginIP()
{
	return theApp->IsConnectedED2K() ? theApp->GetPublicIP(true) : 0;
}
} // namespace

void CClientUDPSocket::ExpectNatTPeer(
	uint32_t ip, uint16_t udpPort, const std::array<uint8_t, 16> *vouchedHash)
{
	ExpectNatTPeer(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), udpPort, vouchedHash);
}

void CClientUDPSocket::ExpectNatTPeer(
	const CNetworkAddress &address, uint16_t udpPort, const std::array<uint8_t, 16> *vouchedHash)
{
	const CNetworkAddress peer = address.Unmapped();
	// The punch and key-IP registries are IPv4-only; the uTP and QUIC ones take a native IPv6.
	const bool isIPv4 = !peer.IsIPv6();
	const uint32_t ip = peer.ToIPv4NetworkOrderOrZero();
	std::optional<NatKeyFrame::Hash> hash;
	if (vouchedHash != nullptr) {
		hash = *vouchedHash;
	}
	const std::uint64_t now = ::GetTickCount64();
#ifdef AMULE_UTP_TRANSPORT
	m_utpExpectedPeers.Expect(PeerAddressing::PeerIp(peer), udpPort, now, hash);
#endif
#ifdef AMULE_QUIC_TRANSPORT
	if (m_keyFrames.ExpectPeer(peer, udpPort, now, hash)) {
		AddDebugLogLineN(logClient,
			CFormat("NAT-T: rendezvous named different peers for %s; QUIC refuses it for 30 s") %
				AddressWithPort(peer.ToWxString(), udpPort));
	}
#endif
	if (!isIPv4) {
		return;
	}
	m_punchedPeers.Punched(ip, udpPort, hash, now);
	m_natTDialPeers.Note(ip, now);
	if (m_serverSeenUdpIP != 0) {
		std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
		m_natKeyIPs.Set(ip, m_serverSeenUdpIP, LoginIP(), NatSourceEcho::CKeyIps::From::Server, now);
	}
}

bool CClientUDPSocket::IsExpectedNatTPeer(uint32_t ip, uint16_t port) const
{
#ifdef AMULE_UTP_TRANSPORT
	return m_utpExpectedPeers.IsExpectedAllowingMovedPort(ip, port, ::GetTickCount64());
#else
	return m_keyFrames.IsExpectedPeer(ip, port, ::GetTickCount64());
#endif
}

bool CClientUDPSocket::IsExpectedNatTPeer(const CNetworkAddress &address, uint16_t port) const
{
	const CNetworkAddress peer = address.Unmapped();
	if (!peer.IsIPv6()) {
		return IsExpectedNatTPeer(peer.ToIPv4NetworkOrderOrZero(), port);
	}
	const std::uint64_t now = ::GetTickCount64();
	bool expected = false;
#ifdef AMULE_UTP_TRANSPORT
	expected = m_utpExpectedPeers.IsExpectedAllowingMovedPort(PeerAddressing::PeerIp(peer), port, now);
#endif
#ifdef AMULE_QUIC_TRANSPORT
	expected = expected || m_keyFrames.IsExpectedPeer(peer, port, now);
#endif
	return expected;
}

bool CClientUDPSocket::AdmitsNatTDial(const CNetworkAddress &address, uint16_t port)
{
	const CNetworkAddress peer = address.Unmapped();
	const uint64_t now = ::GetTickCount64();
	PeerAddressing::NatTDialAdmission facts;
	if (peer.IsIPv6()) {
#ifdef AMULE_UTP_TRANSPORT
		facts.transportExpectsPeer = m_utpExpectedPeers.IsExpectedAllowingMovedPort(
			PeerAddressing::PeerIp(peer), port, now);
#endif
#ifdef AMULE_QUIC_TRANSPORT
		facts.transportExpectsPeer =
			facts.transportExpectsPeer || m_keyFrames.IsExpectedPeer(peer, port, now);
#endif
	} else {
		facts.ipv4Rendezvous = m_natTDialPeers.Admits(peer, now);
		facts.callbackWindow = now < m_natCallbackDialUntil;
		facts.inviteWindow = now < m_directNatTInvitedUntil;
	}
	// Type 6 now: a record from before a restart may be stored, and our next store may be hours away.
	return PeerAddressing::AdmitsNatTDialPeer(peer, facts, [this] {
		const EKadSourcePublish mode =
			DecideKadSourcePublish(CSharedFileList::CurrentKadIPv4PublishFacts());
		return InvitesDirectNatTDial(mode, KadSourceConnectOptions(mode, 0, ServedNatTTransports()));
	});
}

void CClientUDPSocket::MarkRendezvousStream(
	CClientTCPSocket &socket, const CNetworkAddress &address, uint16_t port) const
{
	if (IsExpectedNatTPeer(address, port)) {
		socket.MarkRendezvousStream(RendezvousStreamOpener(address));
	}
}

EConnectionOpener CClientUDPSocket::RendezvousStreamOpener(
	[[maybe_unused]] const CNetworkAddress &address) const
{
#ifdef AMULE_NAT_TRAVERSAL
	return NatPunch::AcceptedRendezvousOpener(
		m_rendezvousOutcomes.LatestPath(address, ::GetTickCount64()));
#else
	return EConnectionOpener::AcceptedRendezvous;
#endif
}

uint32_t CClientUDPSocket::NatKeyIPFor(uint32_t peerIp)
{
	std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
	return m_natKeyIPs.Lookup(peerIp, LoginIP(), ::GetTickCount64()).value_or(0);
}

uint32 CClientUDPSocket::StreamKeyIP(uint32 ip)
{
	std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
	return m_streamKeyIPs.Lookup(ip);
}

bool CClientUDPSocket::PinStreamKeyIP(uint32_t peerIp, uint32_t keyIP)
{
	std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
	return m_streamKeyIPs.Pin(peerIp, keyIP);
}

void CClientUDPSocket::UnpinStreamKeyIP(uint32_t peerIp)
{
	std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
	m_streamKeyIPs.Unpin(peerIp);
}

#ifdef AMULE_QUIC_TRANSPORT
bool CClientUDPSocket::HasQuicPeerKey(uint32_t ip, uint16_t port)
{
	return m_keyFrames.HasPeerKey(ip, port, ::GetTickCount64());
}
#endif

uint32_t CClientUDPSocket::IdentUdpIP() const
{
	// The server's view belongs to its login: between logins only Kad's is current.
	const uint32_t login = LoginIP();
	return NatSourceEcho::IdentUdpIP(login != 0 ? m_serverSeenUdpIP : 0,
		wxUINT32_SWAP_ALWAYS(Kademlia::CKademlia::GetIPAddress()),
		login);
}

#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_NAT_TRAVERSAL)
namespace
{
// Kad's port only while contacts confirm it: our NAT may have moved it since.
uint16_t VerifiedKadUdpPort(uint64_t now)
{
	const Kademlia::CPrefs *prefs = Kademlia::CKademlia::GetPrefs();
	return prefs != nullptr && prefs->IsExternKadPortFresh(now) ? prefs->GetVerifiedExternKadPort() : 0;
}

bool KadUdpPortsDisagree()
{
	return Kademlia::CKademlia::IsConnected() && Kademlia::CKademlia::GetPrefs()->GetUseExternKadPort() &&
	       Kademlia::CKademlia::GetPrefs()->ExternKadPortsDisagree();
}
} // namespace

void CClientUDPSocket::NoteServerSeenUdpPort(uint16_t port, uint64_t now)
{
	m_serverSeenUdpPort.Note(port, now);
	if (port == 0) {
		return;
	}
	const uint16_t kadPort = VerifiedKadUdpPort(now);
	const bool kadPortsDisagree = KadUdpPortsDisagree();
	switch (CompareUdpPortObservers(kadPort, port, kadPortsDisagree)) {
	case EUdpMappingEvidence::Unknown:
		AddDebugLogLineN(logServer,
			CFormat("Our UDP port: the server saw %u; Kad has no verified port") % port);
		break;
	case EUdpMappingEvidence::OnePort:
		AddDebugLogLineN(logServer, CFormat("Our UDP port: the server and Kad saw %u") % port);
		break;
	case EUdpMappingEvidence::PortPerDestination:
		if (kadPortsDisagree) {
			AddDebugLogLineN(logServer,
				CFormat("Our UDP port: the server saw %u, Kad's nodes saw different ports; "
					"our NAT maps a port per destination") %
					port);
		} else {
			AddDebugLogLineN(logServer,
				CFormat("Our UDP port: the server saw %u, Kad %u; "
					"our NAT maps a port per destination") %
					port % kadPort);
		}
		break;
	}
}

uint16_t CClientUDPSocket::ExternalUdpPortForPeers(uint64_t now) const
{
	const uint16_t kadPort = VerifiedKadUdpPort(now);
	const uint16_t serverSeenPort = m_serverSeenUdpPort.Current(now);
	return ::ExternalUdpPortForPeers(kadPort,
		serverSeenPort,
		CompareUdpPortObservers(kadPort, serverSeenPort, KadUdpPortsDisagree()));
}
#endif

void CClientUDPSocket::MaybeSendSourceEcho(
	uint32_t ip, uint16_t port, uint8_t firstByte, size_t length, bool decrypted)
{
	if (!NatTObfuscationAvailable(ip)) {
		return;
	}
	// Sent obfuscated, so it has no fixed plain signature. The split side can decode it: only its
	// own key is wrong.
	const std::uint64_t now = ::GetTickCount64();
	const std::optional<NatKeyFrame::Hash> hash =
		m_punchedPeers.TakeEcho(ip, port, firstByte, length, decrypted, now);
	if (!hash) {
		return;
	}
	const auto payload = NatSourceEcho::BuildPayload({ ip, port });
	CPacket *packet = new CPacket(OP_NATT_SOURCE_ECHO, static_cast<uint32>(payload.size()), OP_EMULEPROT);
	packet->CopyToDataBuffer(0, payload.data(), static_cast<unsigned int>(payload.size()));
	const uint32 packetSize = packet->GetPacketSize();
	if (TrySendObfuscatedPacket(packet, ip, port, hash->data())) {
		theStats::AddUpOverheadOther(packetSize);
		AddDebugLogLineN(logClientUDP,
			CFormat("NAT-T source echo to %s: its datagram failed every key") %
				Uint32_16toStringIP_Port(ip, port));
	} else {
		m_punchedPeers.EchoNotSent(ip, port, now);
	}
}

int CClientUDPSocket::DecryptWithNamedKeyIP(uint32_t ip,
	uint8_t *buffer,
	size_t length,
	uint8_t **decrypted,
	uint32_t *receiverVerifyKey,
	uint32_t *senderVerifyKey)
{
	const uint64_t now = ::GetTickCount64();
	std::optional<uint32_t> namedIP;
	{
		std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
		namedIP = m_senderKeyIPs.Lookup(ip, now);
	}
	if (!namedIP) {
		return static_cast<int>(length);
	}
	// Only the ed2k key mixes in the sender's own IPv4. A failed try leaves the buffer as it was.
	const int packetLen = CEncryptedDatagramSocket::DecryptReceivedClient(buffer,
		static_cast<int>(length),
		decrypted,
		*namedIP,
		receiverVerifyKey,
		senderVerifyKey,
		true);
	if (*decrypted == buffer) {
		return packetLen;
	}
	bool first;
	{
		std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
		first = m_senderKeyIPs.Decoded(ip, now);
	}
	if (first) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Decoded a datagram from %s with the IP %s it named in its rendezvous") %
				Uint32toStringIP(ip) % Uint32toStringIP(*namedIP));
	}
	return packetLen;
}

void CClientUDPSocket::HandleSourceEcho(
	const uint8_t *payload, size_t length, uint32_t ip, uint16_t port, bool obfuscated)
{
	const std::uint64_t now = ::GetTickCount64();
	const std::optional<NatSourceEcho::Source> seen = NatSourceEcho::ParsePayload(payload, length);
	if (!seen || !NatSourceEcho::AcceptsEcho(
			     m_punchedPeers, ip, port, IsGoodIP(seen->ip, true), obfuscated, now)) {
		return;
	}
	{
		std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
		m_natKeyIPs.Set(ip, seen->ip, LoginIP(), NatSourceEcho::CKeyIps::From::Peer, now);
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("NAT-T source echo from %s: it sees our UDP at %s") %
			Uint32_16toStringIP_Port(ip, port) % Uint32_16toStringIP_Port(seen->ip, seen->port));
}
#endif

#ifdef AMULE_QUIC_TRANSPORT
namespace
{
std::array<uint8_t, 16> QuicLocalIdentityFromUserHash();

uint8_t QuicLocalCapabilityOptions()
{
#ifdef AMULE_UTP_TRANSPORT
	constexpr bool utpBuiltIn = true;
#else
	constexpr bool utpBuiltIn = false;
#endif
	const bool directCallback = (Kademlia::CPrefs::GetMyConnectOptions(false, true) &
					    QuicNatt::EAQC_CAP_DIRECT_CALLBACK) != 0;
	return QuicNatt::EaqcCapabilityOptions(true, directCallback, utpBuiltIn);
}
} // namespace

bool CClientUDPSocket::SendQuicCapsRequest(const std::array<uint8_t, 16> &peer,
	const CNetworkAddress &address,
	uint16_t udpPort,
	const std::array<uint8_t, 16> &fileHash)
{
	wxASSERT(wxIsMainThread());
	const auto zero = std::array<uint8_t, 16>{};
	if (peer == zero || !PeerAddressing::CanDialQuic(address, udpPort, CanKeyNatTUdp(address)) || !Ok())
		return false;
	const auto frame = QuicNatt::EncodeEaqcFrame(
		QuicLocalCapabilityOptions(), QuicLocalIdentityFromUserHash(), peer, fileHash);
	auto packet = std::make_unique<CPacket>(
		OP_NATT_FRAME_CAPS, static_cast<uint32>(frame.size()), OP_UDPRESERVEDPROT2);
	packet->CopyToDataBuffer(0, frame.data(), static_cast<unsigned int>(frame.size()));
	if (!SendNatTPacket(packet.release(), address, udpPort, peer)) {
		return false;
	}
	m_capsRequestLedger.Add(peer, address, udpPort, fileHash, ::GetTickCount64());
#ifdef AMULE_NAT_TRAVERSAL
	// The punch hold is an IPv4 rendezvous record.
	if (!address.Unmapped().IsIPv6()) {
		HoldPunches(address.ToIPv4NetworkOrderOrZero(), udpPort, ::GetTickCount64(), false);
	}
#endif
	return true;
}

bool CClientUDPSocket::SendQuicFrame(
	const uint8_t *payload, size_t length, const CNetworkAddress &address, uint16_t port)
{
	wxASSERT(wxIsMainThread());
	const uint64_t now = ::GetTickCount64();
	const bool sent = m_keyFrames.SendDatagram(payload, length, address, port, now);
#ifdef AMULE_NAT_TRAVERSAL
	// Each datagram holds the punch steps there, a retransmitted Initial as well. The punch
	// schedule is an IPv4 rendezvous record, so a native IPv6 peer has none to hold.
	if (sent && !address.Unmapped().IsIPv6()) {
		HoldPunches(address.ToIPv4NetworkOrderOrZero(), port, now, false);
	}
#endif
	return sent;
}

NatKeyFrame::Callbacks CClientUDPSocket::KeyFrameCallbacks()
{
	NatKeyFrame::Callbacks callbacks;
	callbacks.obfuscationOn = [this](const CNetworkAddress &peer) {
		return NatTObfuscationAvailable(peer);
	};
	callbacks.sendKeyFrame =
		[this](const CNetworkAddress &peer, uint16_t port, const NatKeyFrame::Hash &key) -> bool {
		return SendNatKeyFrame(peer, port, key);
	};
	callbacks.sendDatagram = [this](const uint8_t *payload,
					 size_t length,
					 const CNetworkAddress &peer,
					 uint16_t port,
					 const NatKeyFrame::Hash *key) -> bool {
		CPacket *packet =
			new CPacket(OP_NATT_FRAME_QUIC, static_cast<uint32_t>(length), OP_UDPRESERVEDPROT2);
		if (length != 0) {
			packet->CopyToDataBuffer(0, payload, static_cast<unsigned int>(length));
		}
		return TrySendTransportPacket(packet,
			peer,
			port,
			key != nullptr,
			key != nullptr ? key->data() : nullptr,
			thePrefs::IsClientCryptLayerRequired());
	};
	return callbacks;
}

void CClientUDPSocket::HandleNatKeyFrame(
	const uint8_t *payload, size_t length, const CNetworkAddress &peer, uint16_t port)
{
	switch (m_keyFrames.OnKeyFrame(payload, length, peer, port, ::GetTickCount64())) {
	case NatKeyFrame::KeyFrameResult::Learned:
		AddDebugLogLineN(logClientUDP,
			CFormat("NAT-T key frame from %s: obfuscating replies with its hash") %
				AddressWithPort(PeerAddressText(peer), port));
		break;
	case NatKeyFrame::KeyFrameResult::Malformed:
		if (m_truncatedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Dropping malformed NAT-T key frame from %s (%u further "
					"occurrences suppressed)") %
					AddressWithPort(PeerAddressText(peer), port) %
					m_truncatedFrameLog.TakeSuppressedCount());
		}
		break;
	case NatKeyFrame::KeyFrameResult::Unexpected:
	case NatKeyFrame::KeyFrameResult::Held:
		break;
	}
}

QuicCapabilityResult CClientUDPSocket::KnownQuicCaps(const std::array<uint8_t, 16> &peer)
{
	return m_capabilityCache.Lookup(peer, ::GetTickCount64());
}

bool CClientUDPSocket::IsQuicDialPending(const CUpDownClient *client) const
{
	if (m_quic.HasDialFor(client)) {
		return true;
	}
#ifdef AMULE_NAT_TRAVERSAL
	return m_quicCapsHoldoffs.Holds(
		[client](const CClientRef &owner) { return owner.GetClient() == client; });
#else
	return false;
#endif
}

bool CClientUDPSocket::TryQuicDial(const std::array<uint8_t, 16> &peer,
	const CNetworkAddress &address,
	uint16_t udpPort,
	const std::array<uint8_t, 16> &fileHash,
	CUpDownClient *owner)
{
	const uint64_t now = ::GetTickCount64();
	const auto result = m_capabilityCache.Lookup(peer, now);
	if (result.state == QuicCapabilityState::Unknown) {
		[[maybe_unused]] const bool capsSent = SendQuicCapsRequest(peer, address, udpPort, fileHash);
#ifdef AMULE_NAT_TRAVERSAL
		// Only rendezvous dials pass an owner: the answer, or the lack of one, picks their transport.
		if (HoldsDialForCapsAnswer(owner != nullptr, capsSent)) {
			m_quicCapsHoldoffs.Add({ peer, address, udpPort, fileHash },
				now,
				CCLIENTREF(owner, "CClientUDPSocket::quicCapsHoldoff"),
				owner->HasNatTUtpFallback());
			return true;
		}
#endif
		return false;
	}
	if (result.state != QuicCapabilityState::Compatible ||
		!PeerAddressing::CanDialQuic(address, udpPort, CanKeyNatTUdp(address)) || !Ok())
		return false;
	if (m_quic.Dial(address, udpPort, peer, now, owner))
		return true;
	m_capabilityCache.RememberFailure(peer, now, kQuicDialFailureCooldownMs);
	return false;
}

#ifdef AMULE_NAT_TRAVERSAL
CQuicCapsHoldoffs<CClientRef>::SCallbacks CClientUDPSocket::QuicCapsHoldoffCallbacks()
{
	using Target = CQuicCapsHoldoffs<CClientRef>::STarget;
	return { [](CClientRef &owner) { return owner.GetClientChecked() != nullptr; },
		[this](const std::array<uint8_t, 16> &peer, uint64_t nowMs) {
			return m_capabilityCache.Lookup(peer, nowMs);
		},
		[this](const Target &target) {
			SendQuicCapsRequest(
				target.peer, target.ip.ToNetworkAddress(), target.udpPort, target.fileHash);
		},
		[this](const Target &target, CClientRef &owner, uint64_t nowMs) {
			const CNetworkAddress address = target.ip.ToNetworkAddress();
			return PeerAddressing::CanDialQuic(address, target.udpPort, CanKeyNatTUdp(address)) &&
			       Ok() &&
			       m_quic.Dial(
				       address, target.udpPort, target.peer, nowMs, owner.GetClientChecked());
		},
		[this](const Target &target, CClientRef &owner, uint64_t nowMs) {
			m_capabilityCache.RememberFailure(target.peer, nowMs, kQuicDialFailureCooldownMs);
			owner.GetClientChecked()->QuicDialFailed();
		},
		[](CClientRef &owner) { owner.GetClientChecked()->QuicDialFailed(); },
#ifdef AMULE_UTP_TRANSPORT
		[](CClientRef &owner) { owner.GetClientChecked()->MoveUtpDialToQuic(); } };
#else
		// Only a uTP dial is watched.
		[](CClientRef &) {} };
#endif
}

#ifdef AMULE_UTP_TRANSPORT
void CClientUDPSocket::WatchQuicCapsDuringUtpDial(const std::array<uint8_t, 16> &peer,
	const CNetworkAddress &address,
	uint16_t udpPort,
	const std::array<uint8_t, 16> &fileHash,
	CUpDownClient *owner)
{
	if (SendQuicCapsRequest(peer, address, udpPort, fileHash)) {
		m_quicCapsHoldoffs.Watch({ peer, address, udpPort, fileHash },
			::GetTickCount64(),
			CCLIENTREF(owner, "CClientUDPSocket::quicCapsWatch"));
	}
}
#endif
#endif

namespace
{
//! What CQuicNgtcp2Factory asserts as "who we are" in the EAQN1 proof exchange
//! (QuicNattProtocol.h) every inbound QUIC stream goes through before being handed off.
std::array<uint8_t, 16> QuicLocalIdentityFromUserHash()
{
	std::array<uint8_t, 16> identity{};
	std::copy_n(thePrefs::GetUserHash().GetHash(), identity.size(), identity.begin());
	return identity;
}

//! Hands a QUIC datagram to CClientUDPSocket::SendQuicFrame(), which wraps it as an
//! OP_NATT_FRAME_QUIC reserved-protocol frame. The datagram's TLS 1.3 protection does not depend on
//! the ed2k UDP obfuscation layer; the layer only hides the Initial and its ALPN from the path.
class CQuicUdpSink final : public IQuicDatagramSink
{
public:
	explicit CQuicUdpSink(CClientUDPSocket &socket)
	: m_socket(socket)
	{
	}

	bool SendDatagram(
		const uint8_t *payload, size_t length, const CNetworkAddress &address, uint16_t port) override
	{
		// Maximum IPv4 UDP payload, less the aMule envelope -- the same bound
		// QueueUtpDatagram() enforces for the same reason; IPv6's is not smaller.
		if (!PeerAddressing::CanAdmitQuicPeer(address) || length > 65507 - 2 ||
			(length != 0 && payload == nullptr)) {
			return false;
		}
		return m_socket.SendQuicFrame(payload, length, address, port);
	}

private:
	CClientUDPSocket &m_socket;
};
} // namespace
#endif

CClientUDPSocket::CClientUDPSocket(const amuleIPV4Address &address, const CProxyData *ProxyData)
// Explicit opt-in: Kad sends through this socket (CKademliaUDPListener::SendPacket calls
// TrySendPacket on it), so it must keep widening under the dual-stack family policy.
: CMuleUDPSocket("Client UDP-Socket", ID_CLIENTUDPSOCKET_EVENT, address, ProxyData, true)
#ifdef AMULE_UTP_TRANSPORT
, m_utp(CreateUtpLibrary(), *this)
#endif
#ifdef AMULE_NAT_TRAVERSAL
, m_punchFineTick(CORE_TIMER_PERIOD)
, m_punchFineTimer(theApp, ID_PUNCH_TIMER_EVENT)
#endif
#ifdef AMULE_QUIC_TRANSPORT
, m_quicCredentials(CreateProductionQuicCredentials())
, m_quicSink(std::make_shared<CQuicUdpSink>(*this))
, m_quicEngine(CreateProductionQuicNgtcp2Engine())
, m_quicFactory(std::make_unique<CQuicNgtcp2Factory>(
	  CQuicTlsPolicy{ m_quicCredentials.get() },
	  m_quicSink,
	  m_quicEngine,
	  QuicLocalIdentityFromUserHash(),
	  nullptr,
	  [](CUpDownClient *owner, std::unique_ptr<IStreamTransport> transport) -> CQuicSocketTransport * {
		  if (owner == nullptr)
			  return nullptr;
		  auto *raw = dynamic_cast<CQuicSocketTransport *>(transport.get());
		  if (raw == nullptr)
			  return nullptr;
		  // The QUIC handoff must not let the socket constructor silently orphan a
		  // disconnected TCP/uTP socket. Remove that owner link first; the constructor
		  // then installs the new socket through the normal SetClient path.
		  if (!owner->ReplaceSocket(nullptr))
			  return nullptr;
		  auto *socket = new CClientTCPSocket(owner, thePrefs::GetProxyData());
		  socket->AttachTransport(std::move(transport));
		  return raw;
	  },
	  [this](CUpDownClient *owner, const std::array<uint8_t, 16> &peer) {
		  m_capabilityCache.RememberFailure(peer, ::GetTickCount64(), kQuicDialFailureCooldownMs);
		  if (owner != nullptr)
			  owner->QuicDialFailed();
	  }))
, m_quic(m_quicFactory.get())
#ifdef AMULE_NAT_TRAVERSAL
, m_quicCapsHoldoffs(QuicCapsHoldoffCallbacks())
#endif
, m_quicFineTick(CORE_TIMER_PERIOD)
, m_quicFineTimer(theApp, ID_QUIC_TIMER_EVENT)
#endif
{
	if (!thePrefs::IsUDPDisabled()) {
		Open();
	}
#ifdef AMULE_UTP_TRANSPORT
	// Arm the service before the first outbound dial, not only after ingress.
	m_utp.Configure();
	m_utp.SetAcceptor(&m_utpAcceptor);
#endif
#ifdef AMULE_QUIC_TRANSPORT
	m_quicFactory->SetAcceptor(&m_quicAcceptor);
	m_quic.SetInboundGate([this](const CNetworkAddress &address, uint16_t port) {
		// A conflict is refused here, before a Retry is spent on it.
		return theApp->listensocket != nullptr &&
		       theApp->listensocket->AdmitInbound(EStreamTransport::QUIC, address, port, true) ==
			       EStreamAdmission::Admit &&
		       !m_keyFrames.InboundVouch(address, port, ::GetTickCount64()).conflicted;
	});
	m_quicFactory->SetInboundVouch([this](const CNetworkAddress &address, uint16_t port) {
		const auto vouch = m_keyFrames.InboundVouch(address, port, ::GetTickCount64());
		return CQuicNgtcp2Factory::SInboundVouch{ vouch.hash, vouch.conflicted };
	});
	// Every dial, the one after a CAPS answer too: a moved port has no key from the rendezvous.
	m_quic.SetDialObserver(
		[this](const CNetworkAddress &address,
			uint16_t port,
			const std::array<uint8_t, 16> &peer,
			uint64_t nowMs) { m_keyFrames.NoteDialled(address, port, peer, nowMs); });
	m_quic.SetMoveObserver([this](const CNetworkAddress &address,
				       uint16_t oldPort,
				       uint16_t newPort,
				       EQuicReadProof proof) {
		// Our datagrams to the new port must stay obfuscated, or "require" drops them.
		m_keyFrames.FollowPeer(address, oldPort, newPort, ::GetTickCount64());
		theStats::AddQuicConnectionMove();
		AddDebugLogLineN(logClient,
			CFormat("QUIC: moved the connection to %s from port %u to port %u (%s)") %
				address.ToWxString() % oldPort % newPort %
				(proof == EQuicReadProof::Progress ? "new data" : "old port silent"));
	});
#endif
}

void CClientUDPSocket::AwaitNatCallbackDial()
{
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	m_natCallbackDialUntil = ::GetTickCount64() + NatKeyFrame::kNatCallbackDialWaitMs;
#endif
}

void CClientUDPSocket::NoteDirectNatTInvitation()
{
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	// Our record outlives the state that published it: its storers keep it until they expire it.
	m_directNatTInvitedUntil = ::GetTickCount64() + SEC2MS(static_cast<uint64_t>(KADEMLIAREPUBLISHTIMES));
#endif
}

bool CClientUDPSocket::Rebind(const amuleIPV4Address &address)
{
	// UDP can be disabled in preferences while the client socket object remains
	// alive. Keep its future bind address up to date without opening a socket.
	if (thePrefs::IsUDPDisabled()) {
		Close();
		return SetBindAddressIfClosed(address);
	}
	return CMuleUDPSocket::Rebind(address);
}

#ifdef AMULE_UTP_TRANSPORT
void CClientUDPSocket::Close()
{
	wxASSERT(wxIsMainThread());
	// The uTP context is not destroyed here. Close() and Open() are how a lost
	// Kad connection is recovered, and libutp does not own this socket: it only
	// asks us to send. Destroying the context would end every live uTP stream
	// for a reconnect that leaves TCP peers untouched.
	CMuleUDPSocket::Close();
}

CClientUDPSocket::~CClientUDPSocket()
{
	m_utp.Destroy();
}

void CClientUDPSocket::TickUtp()
{
	wxASSERT(wxIsMainThread());
	m_utp.Tick();
}

void CClientUDPSocket::SendUtpDatagram(const uint8_t *payload,
	size_t length,
	const CNetworkAddress &peer,
	uint16_t port,
	bool encrypt,
	const uint8_t *userHash)
{
	wxASSERT(wxIsMainThread());
	// The crypt parameters arrive with the datagram, carried down from the
	// socket that produced it.
	//
	// They are not derived here, and deriving them here is what the removed
	// FindClientByIP(ip, port) did wrong: it matched GetUserPort(), the ed2k
	// TCP port, against the peer's UDP port, so with the aMule defaults of 4662
	// and 4672 it never matched and the answer was "no encryption" by accident.
	// Worse, it could match a different peer at the same address that happened
	// to listen on a TCP port equal to the UDP port being dialled, keying the
	// datagram on that client's hash so the real recipient could not decrypt.
	//
	// Not counted as overhead: the client socket counts the stream bytes, as for TCP.
	//
	// Both families go out whole, through the transport send the QUIC frames use.
	QueueUtpDatagram<CPacket>(*this, payload, length, peer, port, encrypt, userHash);
#ifdef ENABLE_NAT_TRAVERSAL
	// Each datagram holds the punch steps there, a SYN retransmit 3 s on as well. The punch
	// schedule is an IPv4 rendezvous record, so a native IPv6 peer has none to hold, as for QUIC.
	if (!peer.Unmapped().IsIPv6()) {
		HoldPunches(PeerAddressing::PeerIp(peer), port, ::GetTickCount64(), false);
	}
#endif
}

void CClientUDPSocket::SendUtpKeyFrame(PeerAddressing::PeerIp ip, uint16_t port, const uint8_t *peerHash)
{
	wxASSERT(wxIsMainThread());
	const std::uint64_t now = ::GetTickCount64();
	if (!NatTObfuscationAvailable(ip) || !m_utpKeyFrameGate.TryAcquire(ip, port, now)) {
		return;
	}
	NatKeyFrame::Hash key{};
	std::copy_n(peerHash, key.size(), key.begin());
	if (!SendNatKeyFrame(ip.ToNetworkAddress(), port, key)) {
		m_utpKeyFrameGate.Forget(ip, port);
	}
}

void CClientUDPSocket::OnUtpStreamMoved()
{
	theStats::AddUtpStreamMove();
}

void CClientUDPSocket::HandleUtpKeyFrame(
	const uint8_t *payload, size_t length, PeerAddressing::PeerIp ip, uint16_t port)
{
	const std::optional<NatKeyFrame::Hash> announced = NatKeyFrame::ParsePayload(payload, length);
	if (!announced) {
		return;
	}
	const std::optional<NatKeyFrame::Hash> key = NatKeyFrame::AcceptUtpKeyFrame(
		m_utpExpectedPeers, m_utpHeldKeys, ip, port, *announced, ::GetTickCount64());
	if (key && NatTObfuscationAvailable(ip) && m_utp.ApplyAnnouncedKey(ip, port, key->data())) {
		AddDebugLogLineN(logClientUDP,
			CFormat("NAT-T key frame from %s: obfuscating our uTP dial with its hash") %
				AddressWithPort(PeerAddressText(ip.ToNetworkAddress()), port));
	}
}

NatKeyFrame::UtpSynPlan CClientUDPSocket::PrepareUtpSynReply(
	PeerAddressing::PeerIp ip, uint16_t port, bool synObfuscated)
{
	const std::uint64_t now = ::GetTickCount64();
	NatKeyFrame::UtpSynPlan plan = NatKeyFrame::PlanUtpSyn(m_utpExpectedPeers,
		m_utpHeldKeys,
		m_utpKeyFrameGate,
		ip,
		port,
		synObfuscated,
		NatTObfuscationAvailable(ip),
		now);
	if (plan.sendKeyFrame && !SendNatKeyFrame(ip.ToNetworkAddress(), port, *plan.key)) {
		m_utpKeyFrameGate.Forget(ip, port);
	}
	return plan;
}
#endif

#ifdef AMULE_QUIC_TRANSPORT
void CClientUDPSocket::TickQuic()
{
	wxASSERT(wxIsMainThread());
	const uint64_t nowMs = ::GetTickCount64();
	m_quic.Tick(nowMs);
#ifdef AMULE_NAT_TRAVERSAL
	m_quicCapsHoldoffs.Service(nowMs);
#endif
	ScheduleQuicFineTick(nowMs);
}

void CClientUDPSocket::TickQuicFine()
{
	wxASSERT(wxIsMainThread());
	const uint64_t nowMs = ::GetTickCount64();
	m_quic.Tick(nowMs);
	ScheduleQuicFineTick(nowMs);
}

void CClientUDPSocket::ScheduleQuicFineTick(uint64_t nowMs)
{
	switch (m_quicFineTick.Update(m_quic.NextExpiryMs(), nowMs)) {
	case CFineTick::EAction::Start:
		if (!m_quicFineTimer.Start(static_cast<int>(kQuicFineTickMs))) {
			m_quicFineTick.StartFailed(nowMs);
		}
		break;
	case CFineTick::EAction::Stop:
		m_quicFineTimer.Stop();
		break;
	case CFineTick::EAction::None:
		break;
	}
}
#endif

void CClientUDPSocket::OnReceive(int errorCode)
{
	CMuleUDPSocket::OnReceive(errorCode);
#ifdef AMULE_UTP_TRANSPORT
	if (m_utpAckBatch.AfterDatagram(HasQueuedDatagram())) {
		m_utp.IssueDeferredAcks();
	}
#endif

	// TODO: A better solution is needed.
	if (thePrefs::IsUDPDisabled()) {
		Close();
	}
}

void CClientUDPSocket::OnPacketReceived(
	const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length)
{
	wxCHECK_RET(length >= 2, "Invalid packet.");

	// Ingress already unmaps a v4-mapped source, so an IPv6 one here is native. IPv4 keeps its
	// legacy handlers, all keyed on a 32-bit address. A global unicast IPv6 source is decrypted with
	// the 35-byte ed2k key and reaches only the ed2k client opcodes; every IPv4-only branch below
	// refuses it explicitly, so a 0 is never standing in for an IPv6 peer.
	const CNetworkAddress source = address.Unmapped();
	const bool ipv6Source = source.IsIPv6();
	uint32 ip = 0;
	if (ipv6Source) {
		if (!GetUsableIPv6PacketAddress(source, logClientUDP, "client")) {
			return;
		}
	} else if (!GetIPv4PacketAddress(address, ip, logClientUDP, "client")) {
		return;
	}

#ifdef ENABLE_NAT_TRAVERSAL
	if (ipv6Source) {
#ifdef AMULE_NAT_IPV6_PUNCH
		if (TryProcessForeignNatCallbackIPv6(source, buffer, length)) {
			return;
		}
#endif
	} else {
		if (TryProcessServerWayNatCallback(ip, buffer, length)) {
			return;
		}
#ifdef AMULE_NAT_TRAVERSAL
		if (TryProcessForeignNatCallback(ip, buffer, length)) {
			return;
		}
#endif
	}
#endif

	uint8_t *decryptedBuffer;
	uint32_t receiverVerifyKey;
	uint32_t senderVerifyKey;
	int packetLen;
	if (ipv6Source) {
		packetLen = CEncryptedDatagramSocket::DecryptReceivedClient(buffer,
			static_cast<int>(length),
			&decryptedBuffer,
			source,
			&receiverVerifyKey,
			&senderVerifyKey);
	} else {
		packetLen = CEncryptedDatagramSocket::DecryptReceivedClient(buffer,
			static_cast<int>(length),
			&decryptedBuffer,
			ip,
			&receiverVerifyKey,
			&senderVerifyKey);
	}
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	// The named-key retry is the NAT-T path and stays on the 32-bit key IP.
	if (!ipv6Source && NatSourceEcho::FailedEveryKey(buffer[0], length, decryptedBuffer != buffer)) {
		packetLen = DecryptWithNamedKeyIP(
			ip, buffer, length, &decryptedBuffer, &receiverVerifyKey, &senderVerifyKey);
	}
#endif

	uint8_t protocol = decryptedBuffer[0];
	uint8_t opcode = decryptedBuffer[1];

	if (packetLen >= 1) {
		try {
			switch (protocol) {
			case OP_EMULEPROT:
				// Needs protocol + opcode before any payload; a 1-byte packet would
				// make packetLen - 2 underflow to a huge length.
				if (packetLen >= 2) {
					if (ipv6Source) {
						ProcessIPv6Packet(decryptedBuffer + 2,
							packetLen - 2,
							opcode,
							source,
							port,
							decryptedBuffer != buffer);
						break;
					}
					ProcessPacket(decryptedBuffer + 2,
						packetLen - 2,
						opcode,
						ip,
						port,
						decryptedBuffer != buffer);
				} else {
					throw wxString("eMule UDP packet too short");
				}
				break;

			case OP_KADEMLIAHEADER:
				if (ipv6Source) {
					AddDebugLogLineN(logClientUDP,
						"Client UDP socket: rejected Kad packet from IPv6 source " +
							wxString(source.ToString()) + " (Kad is IPv4 only)");
					theStats::AddDownOverheadKad(length);
					break;
				}
				theStats::AddDownOverheadKad(length);
				if (packetLen >= 2) {
					Kademlia::CKademlia::ProcessPacket(decryptedBuffer,
						packetLen,
						wxUINT32_SWAP_ALWAYS(ip),
						port,
						(Kademlia::CPrefs::GetUDPVerifyKey(ip) == receiverVerifyKey),
						Kademlia::CKadUDPKey(
							senderVerifyKey, theApp->GetPublicIP(false)));
				} else {
					throw wxString("Kad packet too short");
				}
				break;

			case OP_KADEMLIAPACKEDPROT:
				if (ipv6Source) {
					AddDebugLogLineN(logClientUDP,
						"Client UDP socket: rejected compressed Kad packet from IPv6 "
						"source " +
							wxString(source.ToString()) + " (Kad is IPv4 only)");
					theStats::AddDownOverheadKad(length);
					break;
				}
				theStats::AddDownOverheadKad(length);
				if (packetLen >= 2) {
					uint32_t newSize = packetLen * 10 + 300; // Should be enough...
					std::vector<uint8_t> unpack(newSize);
					uLongf unpackedsize = newSize - 2;
					uint16_t result = uncompress(&(unpack[2]),
						&unpackedsize,
						decryptedBuffer + 2,
						packetLen - 2);
					if (result == Z_OK) {
						AddDebugLogLineN(logClientKadUDP,
							"Correctly uncompressed Kademlia packet");
						unpack[0] = OP_KADEMLIAHEADER;
						unpack[1] = opcode;
						Kademlia::CKademlia::ProcessPacket(&(unpack[0]),
							unpackedsize + 2,
							wxUINT32_SWAP_ALWAYS(ip),
							port,
							(Kademlia::CPrefs::GetUDPVerifyKey(ip) ==
								receiverVerifyKey),
							Kademlia::CKadUDPKey(
								senderVerifyKey, theApp->GetPublicIP(false)));
					} else {
						AddDebugLogLineN(logClientKadUDP,
							"Failed to uncompress Kademlia packet");
					}
				} else {
					throw wxString("Kad packet (compressed) too short");
				}
				break;

			case OP_UDPRESERVEDPROT2: {
				const SReservedProt2Frame reservedFrame =
					ClassifyReservedProt2Frame(decryptedBuffer + 1, packetLen - 1);
				// An IPv6 source may deliver the QUIC and uTP frames and the key frame,
				// nothing else.
				if (ipv6Source && !(reservedFrame.disposition == RP2_KNOWN_TYPE &&
							  PeerAddressing::MayDeliverReservedProt2FromIPv6(
								  reservedFrame.type))) {
					AddDebugLogLineN(logClientUDP,
						"Client UDP socket: rejected NAT-T frame from IPv6 source " +
							wxString(source.ToString()) +
							" (only QUIC and uTP frames over IPv6)");
					// Refused, so no transport counts its stream bytes: counted here.
					theStats::AddDownOverheadOther(length);
					break;
				}
				// eMuleAI NAT traversal. Not an eD2k opcode: the byte after the
				// protocol byte is a frame type, so it is dispatched here rather
				// than through ProcessPacket(), whose second argument is an opcode.
				//
				// Counted as overhead like every sibling branch: these bytes cross
				// the wire whether or not we can serve the frame, and leaving them
				// out makes aMule's own figures disagree with what the link shows.
				// The exception is a frame of a transport this build runs: the
				// client socket counts its stream bytes, as for TCP.
				//
				// This branch still reaches no *packet* accounting, which is what
				// keeps a dropped frame from feeding a ban: CPacketTracking is only
				// entered from the Kad listener, and an eMuleAI peer's NAT-T
				// traffic would otherwise read as malformed. Statistics and bans are
				// separate subsystems; only the second one must stay out of reach.
				if (!IsBuiltTransportFrame(reservedFrame, kUtpBuilt, kQuicBuilt)) {
					theStats::AddDownOverheadOther(length);
				}
				ProcessReservedProt2Frame(decryptedBuffer + 1,
					packetLen - 1,
					source,
					port,
					decryptedBuffer != buffer);
				break;
			}

			default:
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
				if (ipv6Source) {
					AddDebugLogLineN(logClientUDP,
						"Client UDP socket: no source echo for IPv6 source " +
							wxString(source.ToString()) + " (IPv4 only)");
				} else {
					MaybeSendSourceEcho(
						ip, port, protocol, length, decryptedBuffer != buffer);
				}
#endif
				AddDebugLogLineN(logClientUDP,
					CFormat("Unknown opcode on received packet: 0x%x") % protocol);
			}
		} catch (const wxString &e) {
			AddDebugLogLineN(logClientUDP, "Error while parsing UDP packet: " + e);
		} catch (const CInvalidPacket &e) {
			AddDebugLogLineN(logClientUDP, "Invalid UDP packet encountered: " + e.what());
		} catch (const CEOFException &e) {
			AddDebugLogLineN(logClientUDP,
				"Malformed packet encountered while parsing UDP packet: " + e.what());
		}
	}
}

#ifdef ENABLE_NAT_TRAVERSAL
namespace
{
//! The body of a 0xA7 (OP_NAT_CALLBACKREQUESTED_UDP); null for another opcode.
struct SServerWayCallback
{
	const uint8_t *data = nullptr;
	size_t size = 0;
};

// A server-way datagram, decrypted in place with the first of @a keys that works. Nothing when none
// does: it is not from that server and goes on to the client path. Once one does it is the server's,
// never a client's, so another opcode is logged and dropped.
template <typename Keys>
std::optional<SServerWayCallback> DecryptServerWayCallback(
	const CNetworkAddress &source, uint8_t *buffer, size_t length, const Keys &keys)
{
	uint8_t *decrypted = buffer;
	// Only named in a log line; 0 for an IPv6 server.
	const uint32 ip = source.ToIPv4NetworkOrderOrZero();
	const int decryptedLen =
		DecryptWithServerUdpKeys(keys, static_cast<int>(length), [&](std::uint32_t key) {
			return CEncryptedDatagramSocket::DecryptReceivedServer(
				buffer, static_cast<int>(length), &decrypted, key, ip);
		});
	// Every non-decrypting path returns the input length unchanged; a decrypt strips the header.
	if (decryptedLen >= static_cast<int>(length) || decrypted == nullptr || decryptedLen < 2) {
		return std::nullopt;
	}
	if (decrypted[0] != OP_EDONKEYPROT || decrypted[1] != OP_NAT_CALLBACKREQUESTED_UDP) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Unexpected server UDP packet 0x%02x/0x%02x from %s on the client socket") %
				decrypted[0] % decrypted[1] % PeerAddressText(source));
		return SServerWayCallback{};
	}
	return SServerWayCallback{ decrypted + 2, static_cast<size_t>(decryptedLen - 2) };
}
} // namespace

bool CClientUDPSocket::TryProcessServerWayNatCallback(uint32 ip, uint8_t *buffer, size_t length)
{
	if (theApp->serverconnect == nullptr) {
		return false;
	}
	CServer *server = theApp->serverconnect->GetCurrentServer();
	if (server == nullptr) {
		return false;
	}
	// Before the server-list lookup, which scans the list: this runs for every client datagram.
	const NatCallback::ServerWayDatagramFacts facts{ ip, server->GetIP(), server->IsNatCallbackActive() };
	if (!NatCallback::IsServerWayDatagramFromOurServer(facts)) {
		return false;
	}
	// The server UDP fields are updated on the server-list entry, not on cur_server's snapshot.
	CServer *serverListEntry =
		theApp->serverlist->GetServerByAddress(server->GetAddress(), server->GetPort());
	if (serverListEntry == nullptr) {
		return false;
	}

	const std::optional<SServerWayCallback> body =
		DecryptServerWayCallback(CNetworkAddress::FromIPv4NetworkOrder(ip),
			buffer,
			length,
			ServerUdpReceiveKeys(serverListEntry->GetCryptPingReplyPending(),
				serverListEntry->GetChallenge(),
				serverListEntry->GetServerKeyUDP()));
	if (!body || body->data == nullptr) {
		return body.has_value();
	}
	const NatCallback::ForwardedCallback callback =
		NatCallback::ParseForwardedCallback(body->data, body->size);
	NatCallback::DispatchForwardedCallback(
		callback, [this, server](const NatCallback::ForwardedCallback &forwarded) {
			NatCallback::LogForwardedCallback(
				logClientUDP, "OP_NAT_CALLBACKREQUESTED_UDP", forwarded);
#ifdef AMULE_NAT_TRAVERSAL
			// A cross-server wake comes by UDP right after our own callback request.
			if (NatServerHolePunch::ShouldAnswerWakeWithKeepalive(
				    NatServerHolePunch::EWakeChannel::Udp,
				    theApp->serverconnect->IsWakeKeepaliveActive(),
				    forwarded.requesterId,
				    server->SupportsLowIdHolePunch())) {
				AnswerWakeWithKeepalive(forwarded);
			} else {
				DialNatCallbackPeer(forwarded);
			}
#endif
		});
	return true;
}
#endif

void CClientUDPSocket::ProcessReservedProt2Frame(const uint8_t *frame,
	size_t frameLength,
	const CNetworkAddress &source,
	uint16 port,
	[[maybe_unused]] bool obfuscated)
{
	// The FAILED branch is IPv4 only: OnPacketReceived() never hands it an IPv6 source. uTP is
	// keyed by PeerIp and takes either family.
	[[maybe_unused]] const uint32 ip = source.ToIPv4NetworkOrderOrZero();
	// Built only by the rate-limited log lines that name the peer, not for every datagram.
	[[maybe_unused]] const auto peerText = [&source, port]() {
		return AddressWithPort(PeerAddressText(source), port);
	};
	const SReservedProt2Frame classified = ClassifyReservedProt2Frame(frame, frameLength);

	switch (classified.disposition) {
	case RP2_TRUNCATED:
		// Nothing but the protocol byte arrived, so there is no type byte to read. Dropped
		// without reading the window -- the guard is the point, this being the shortest
		// datagram that can reach here.
		if (m_truncatedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Dropping truncated NAT-T datagram from %s (%u further "
					"occurrences suppressed)") %
					peerText() % m_truncatedFrameLog.TakeSuppressedCount());
		}
		return;

	case RP2_UNKNOWN_TYPE:
		// A frame type this protocol does not define. Dropped, and deliberately not counted
		// anywhere: see the OP_UDPRESERVEDPROT2 comment in OnPacketReceived().
		if (m_unknownFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Dropping NAT-T frame of unknown type 0x%02X from %s (%u further "
					"occurrences suppressed)") %
					classified.type % peerText() %
					m_unknownFrameLog.TakeSuppressedCount());
		}
		return;

	case RP2_KNOWN_TYPE:
		break;
	}

	// Keep each registered type's handling in its own case: transports and capability
	// negotiation are independently compile-gated, and unsupported types remain inert.
	switch (classified.type) {
	case OP_NATT_FRAME_UTP: {
#ifdef AMULE_UTP_TRANSPORT
		wxASSERT(wxIsMainThread());
		// Classified before libutp sees it, because libutp answers a non-SYN frame
		// that matches no connection with an unsolicited RST to whatever source
		// address the datagram claimed (utp_internal.cpp, the flags != ST_SYN
		// branch). That makes this host a reflector for a forged source, and tells
		// a stranger who never connected that a uTP peer lives here. A SYN is the
		// one kind that may arrive from someone we do not know; everything else has
		// to come from an endpoint that already holds a socket.
		const EUtpFrameKind kind = ClassifyUtpFrame(classified.payload, classified.payloadLength);
		const std::uint64_t nowMs = ::GetTickCount64();
		// The family-neutral key: a native IPv6 source is a distinct, non-truncated key.
		const PeerAddressing::PeerIp utpPeer(source);
		const bool fromKnownPeer = m_utp.HasRegisteredPeer(utpPeer, port);
		const bool fromExpectedHandshakePeer = kind == EUtpFrameKind::Existing &&
						       m_utp.HasExpectedPortRemapPeer(utpPeer, port, nowMs);
		// A connected stream whose NAT moved the source port keeps talking from a port nothing is
		// registered at yet, so the adapter may still own the frame: it is admitted only when exactly
		// one connected stream on that address is within the remap window. Non-SYN only, because a
		// SYN asks for a new connection and must never be handed a live stream's tuple. The answer is
		// a predicate, so it grants no attempt and spends none of the adapter's move budget.
		const bool fromRepointedPeer = kind == EUtpFrameKind::Existing && !fromKnownPeer &&
					       m_utp.HasRepointCandidate(utpPeer, port);
		if (kind != EUtpFrameKind::Malformed &&
			(kind == EUtpFrameKind::Syn || fromKnownPeer || fromExpectedHandshakePeer ||
				fromRepointedPeer)) {
			NatKeyFrame::UtpSynPlan synReply;
			if (kind == EUtpFrameKind::Syn) {
				synReply = PrepareUtpSynReply(utpPeer, port, obfuscated);
			}
			if (ProcessUtpFrame(m_utp,
				    classified,
				    utpPeer,
				    port,
				    nowMs,
				    obfuscated,
				    synReply.key ? synReply.key->data() : nullptr)) {
				return;
			}
			// The adapter refused it: a reset that answers no frame of ours, or a frame a
			// handshake or a moved stream could own that did not prove itself.
			if (m_utpUnprovenFrameLog.ShouldLog(::GetTickCount64())) {
				AddDebugLogLineN(logClientUDP,
					CFormat("Dropping uTP frame from %s: it does not prove it is "
						"for one of our streams (%u further occurrences "
						"suppressed)") %
						peerText() % m_utpUnprovenFrameLog.TakeSuppressedCount());
			}
			break;
		} else if (kind == EUtpFrameKind::Existing) {
			// The genuinely unmatched case, which used to leave as an RST with no
			// line anywhere because libutp had already reported it handled.
			if (m_utpUnmatchedFrameLog.ShouldLog(::GetTickCount64())) {
				AddDebugLogLineN(logClientUDP,
					CFormat("Dropping uTP frame from %s: no uTP socket for that "
						"peer (%u further occurrences suppressed)") %
						peerText() % m_utpUnmatchedFrameLog.TakeSuppressedCount());
			}
			break;
		}
		// Reached only for a frame ClassifyUtpFrame() calls malformed: shorter than a uTP
		// header, longer than kMaxUtpFrameBytes, or a version libutp does not implement.
		if (m_utpMalformedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Dropping malformed uTP frame from %s: too short, too long or "
					"an unsupported version (%u further occurrences suppressed)") %
					peerText() % m_utpMalformedFrameLog.TakeSuppressedCount());
		}
#else
		if (m_unservedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignoring uTP NAT-T frame from %s: no uTP transport in this "
					"build (%u further occurrences suppressed)") %
					peerText() % m_unservedFrameLog.TakeSuppressedCount());
		}
#endif
		break;
	}

	case OP_NATT_FRAME_QUIC:
#ifdef AMULE_QUIC_TRANSPORT
		if (m_quic.ProcessDatagram(
			    classified.payload, classified.payloadLength, source, port, ::GetTickCount64())) {
#ifdef AMULE_NAT_TRAVERSAL
			// An IPv4 rendezvous statistic: a native IPv6 peer has no record in it.
			if (!source.IsIPv6() &&
				NatKeyFrame::IsQuicLongHeader(classified.payload, classified.payloadLength)) {
				NoteRendezvousDialIn(ip, port);
			}
#endif
			// While it runs, the fine tick checks every deadline itself.
			if (!m_quicFineTick.IsRunning()) {
				ScheduleQuicFineTick(::GetTickCount64());
			}
			return;
		}
		if (m_unservedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignoring QUIC NAT-T frame from %s: QUIC context declined "
					"datagram (%u further occurrences suppressed)") %
					peerText() % m_unservedFrameLog.TakeSuppressedCount());
		}
#else
		if (m_unservedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignoring QUIC NAT-T frame from %s: no QUIC transport in this "
					"build (%u further occurrences suppressed)") %
					peerText() % m_unservedFrameLog.TakeSuppressedCount());
		}
#endif
		break;

	case OP_NATT_FRAME_CAPS:
#ifdef AMULE_QUIC_TRANSPORT
	{
		QuicNatt::EaqcFrame request{};
		const auto localHash = QuicLocalIdentityFromUserHash();
		if (!QuicNatt::DecodeEaqcFrame(
			    classified.payload, classified.payloadLength, localHash, request)) {
			break;
		}
		const auto now = ::GetTickCount64();
		// The ACK carries our user hash: only a peer a rendezvous announced may learn it.
		if (!m_keyFrames.IsExpectedPeer(source, port, now) || theApp->ipfilter->IsFiltered(source)) {
			break;
		}
		if (!m_capsAckLimiter.Admit(source, now)) {
			break;
		}
#ifdef AMULE_NAT_TRAVERSAL
		// Its Initial follows from the same port. IPv4 rendezvous statistic only.
		if (!source.IsIPv6()) {
			NoteRendezvousDialIn(ip, port);
		}
#endif
		const auto ack = QuicNatt::BuildEaqcCapsAck(request, localHash, QuicLocalCapabilityOptions());
		auto response = std::make_unique<CPacket>(
			OP_NATT_FRAME_CAPS_ACK, static_cast<uint32>(ack.size()), OP_UDPRESERVEDPROT2);
		response->CopyToDataBuffer(0, ack.data(), static_cast<unsigned int>(ack.size()));
		SendNatTPacket(response.release(), source, port, request.senderUserHash);
	}
#else
		if (m_unservedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignoring NAT-T CAPS from %s: no QUIC transport in this "
					"build (%u further occurrences suppressed)") %
					peerText() % m_unservedFrameLog.TakeSuppressedCount());
		}
#endif
	break;

	case OP_NATT_FRAME_CAPS_ACK:
#ifdef AMULE_QUIC_TRANSPORT
	{
		QuicNatt::EaqcFrame ack{};
		const auto now = ::GetTickCount64();
		if (!QuicNatt::DecodeEaqcFrame(classified.payload,
			    classified.payloadLength,
			    QuicLocalIdentityFromUserHash(),
			    ack))
			break;
		const auto zero = std::array<uint8_t, 16>{};
		if (ack.senderUserHash == zero || ack.options == 0 ||
			!m_capsRequestLedger.Consume(ack.senderUserHash, source, port, ack.fileHash, now))
			break;
		m_capabilityCache.Remember(ack.senderUserHash, ack.options, now, 29 * 60 * 1000);
	}
#else
		if (m_unservedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignoring NAT-T CAPS_ACK from %s: no QUIC transport in this "
					"build (%u further occurrences suppressed)") %
					peerText() % m_unservedFrameLog.TakeSuppressedCount());
		}
#endif
	break;

	case OP_NATT_FRAME_FAILED:
#ifdef AMULE_NAT_TRAVERSAL
		HandleNatTFailure(classified.payload, classified.payloadLength, ip, port);
#endif
		break;

	case OP_NATT_FRAME_KEY:
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
#ifdef AMULE_UTP_TRANSPORT
		// The uTP key registries are PeerIp-keyed, so a native IPv6 peer's key frame counts too.
		HandleUtpKeyFrame(
			classified.payload, classified.payloadLength, PeerAddressing::PeerIp(source), port);
#endif
#ifdef AMULE_QUIC_TRANSPORT
		HandleNatKeyFrame(classified.payload, classified.payloadLength, source, port);
#endif
#else
		if (m_unservedFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignoring NAT-T key frame from %s: no NAT traversal in this "
					"build (%u further occurrences suppressed)") %
					peerText() % m_unservedFrameLog.TakeSuppressedCount());
		}
#endif
		break;

	case OP_NATT_FRAME_IPV6HANDOFF: {
#ifdef AMULE_NAT_IPV6_PUNCH
		// The served side hands us its own IPv6 endpoint: parse it strictly, dial its source
		// only while the rendezvous we sent with our 0x01 is pending, the frame names that
		// target's hash, and this is the first source the attempt accepted (a spoofed source
		// would otherwise make us send QUIC Initials to a third party), admit the source once per
		// window, and expect the peer so its frames are recognised. DialRendezvousPeerIPv6
		// re-checks the refusal facts itself.
		const auto handoff = NatPunch::ParseIPv6Handoff(classified.payload, classified.payloadLength);
		const uint64 now = ::GetTickCount64();
		if (handoff && IsRendezvousPeerAllowed(source) &&
			m_kadRendezvousRequests.NoteHandoffSource(handoff->userHash, source, now) &&
			m_ipv6HandoffLimiter.Admit(source, now)) {
			ExpectNatTPeer(source, port, &handoff->userHash);
			DialRendezvousPeerIPv6(source,
				port,
				NatPunch::VouchedPeer{ handoff->userHash,
					handoff->connectOptions,
					NatPunch::IPv6HandoffTransports(*handoff) });
		} else if (!handoff && m_ipv6HandoffFrameLog.ShouldLog(now)) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Dropping NAT-T frame 0x11 from %s: it does not parse (%u further "
					"occurrences suppressed)") %
					peerText() % m_ipv6HandoffFrameLog.TakeSuppressedCount());
		}
		break;
#else
		// A 0x11 handoff frame: without the punch build there is no IPv6 handoff to answer, so it
		// is dropped here with its own line rather than the unknown-type one. Rate-limited as the
		// others are.
		if (m_ipv6HandoffFrameLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Dropping NAT-T frame 0x11 from %s: we do not read it yet (%u "
					"further occurrences suppressed)") %
					peerText() % m_ipv6HandoffFrameLog.TakeSuppressedCount());
		}
		break;
#endif
	}

	default:
		// Unreachable: ClassifyReservedProt2Frame only reports RP2_KNOWN_TYPE for the seven
		// cases above. Kept so that adding a type there without a case here fails loudly
		// rather than silently taking the drop path.
		wxFAIL;
		break;
	}
}

uint8_t CClientUDPSocket::ServedNatTTransports()
{
#ifdef AMULE_NAT_TRAVERSAL
#ifdef AMULE_UTP_TRANSPORT
	const bool utpAvailable = m_utp.IsAvailable();
#else
	const bool utpAvailable = false;
#endif
#ifdef AMULE_QUIC_TRANSPORT
	const bool quicBuilt = true;
#else
	const bool quicBuilt = false;
#endif
	if (!Ok()) {
		return 0;
	}
	return Kademlia::NatTConnectOptionsFor(utpAvailable, quicBuilt);
#else
	return 0;
#endif
}

std::optional<NatRendezvous::RequesterEndpointHint> CClientUDPSocket::OwnNatTEndpointIPv6()
{
#ifdef AMULE_NAT_IPV6_PUNCH
	// The proxy carries no IPv6, so naming ours would only show the address it hides.
	if (thePrefs::GetProxyData()->m_proxyEnable) {
		return std::nullopt;
	}
	// The source StartIPv6Handoff() pins, and the bound port, as IPv6 is not translated.
	const CNetworkAddress own =
		PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6());
	if (!own.IsAbsent() && NatRendezvous::NatTTransportsOverIPv6(ServedNatTTransports()) != 0) {
		return NatRendezvous::RequesterEndpointHint{ own, thePrefs::GetEffectiveUDPPort() };
	}
#endif
	return std::nullopt;
}

std::vector<uint8_t> CClientUDPSocket::OwnServedBlock()
{
	std::vector<uint8_t> block;
	if (const auto endpoint = OwnNatTEndpointIPv6()) {
		NatRendezvous::AppendExtensionUdp6(block, NatRendezvous::kExtServedUdp6, *endpoint);
	}
	return block;
}

bool CClientUDPSocket::SendNatTPacket(
	CPacket *packet, uint32 ip, uint16 port, const std::optional<NatRendezvous::UserHash> &cryptHash)
{
	return SendNatTPacket(packet, CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), port, cryptHash);
}

bool CClientUDPSocket::SendNatTPacket(CPacket *packet,
	const CNetworkAddress &address,
	uint16 port,
	const std::optional<NatRendezvous::UserHash> &cryptHash)
{
	const bool keyed = cryptHash && *cryptHash != NatRendezvous::UserHash{};
	return TrySendClientPacket(packet,
		address,
		port,
		keyed ? cryptHash->data() : nullptr,
		thePrefs::IsClientCryptLayerRequired(),
		true);
}

void CClientUDPSocket::SendHolePunch(
	uint32 ip, uint16 port, const std::optional<NatRendezvous::UserHash> &cryptHash)
{
	SendHolePunch(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), port, cryptHash);
}

void CClientUDPSocket::SendHolePunch(
	const CNetworkAddress &address, uint16 port, const std::optional<NatRendezvous::UserHash> &cryptHash)
{
	CPacket *packet = new CPacket(OP_HOLEPUNCH, 0, OP_EMULEPROT);
	const uint32 packetSize = packet->GetPacketSize();
	if (SendNatTPacket(packet, address, port, cryptHash)) {
		theStats::AddUpOverheadOther(packetSize);
	}
}

void CClientUDPSocket::SendEndpointHint(uint32 ip,
	uint16 port,
	const NatRendezvous::EndpointHint &hint,
	const std::optional<NatRendezvous::UserHash> &requesterCryptHash)
{
	const auto bytes = NatRendezvous::BuildEndpointHint(hint);
	CMemFile data(bytes.data(), bytes.size());
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_NATT_ENDPOINT_HINT);
	const uint32 packetSize = packet->GetPacketSize();
	if (!SendNatTPacket(packet, ip, port, requesterCryptHash)) {
		return;
	}
	theStats::AddUpOverheadOther(packetSize);
	AddDebugLogLineN(logKadBuddy,
		CFormat("Endpoint hint to %s: the served node is at %s") %
			Uint32_16toStringIP_Port(ip, port) %
			Uint32_16toStringIP_Port(hint.ipv4, hint.udpPort));
}

void CClientUDPSocket::SendNatTFailure(uint32 ip,
	uint16 port,
	const NatRendezvous::UserHash &id,
	NatRendezvous::ENatTFailure reason,
	const std::optional<NatRendezvous::UserHash> &requesterCryptHash)
{
	// The address may be forged, or only named by our buddy: only one a rendezvous may punch gets one.
	if (!IsRendezvousPeerAllowed(ip)) {
		return;
	}
	// The request's source can be forged: one frame per address every 3 s.
	if (!m_natTFailureLimiter.Admit(
		    CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), ::GetTickCount64())) {
		return;
	}
	const auto payload = NatRendezvous::BuildNatTFailure({ id, static_cast<std::uint8_t>(reason) });
	CPacket *packet =
		new CPacket(OP_NATT_FRAME_FAILED, static_cast<uint32>(payload.size()), OP_UDPRESERVEDPROT2);
	packet->CopyToDataBuffer(0, payload.data(), static_cast<unsigned int>(payload.size()));
	const uint32 packetSize = packet->GetPacketSize();
	if (!SendNatTPacket(packet, ip, port, requesterCryptHash)) {
		return;
	}
	theStats::AddUpOverheadOther(packetSize);
	AddDebugLogLineN(logClientUDP,
		CFormat("NAT-T failure to %s: %s") % Uint32_16toStringIP_Port(ip, port) %
			NatRendezvous::NatTFailureText(static_cast<std::uint8_t>(reason)));
}

void CClientUDPSocket::SendRendezvousFailure(uint32 ip,
	uint16 port,
	const NatRendezvous::RendezvousEnvelope &rendezvous,
	NatRendezvous::ENatTFailure reason)
{
	SendNatTFailure(ip,
		port,
		rendezvous.servingBuddyId,
		reason,
		ClientCryptHash(rendezvous.request.requesterHash, rendezvous.request.connectOptions));
}

void CClientUDPSocket::ResendMovedEndpointHints(const CUpDownClient &served)
{
	NatRendezvous::UserHash target;
	std::copy_n(served.GetUserHash().GetHash(), target.size(), target.begin());
	for (const auto &sent : m_sentEndpointHints.TakeMoved(
		     target, served.GetServedUdpPort(), ::GetTickCount64(), served.GetServedBlock())) {
		SendEndpointHint(sent.requesterIP, sent.requesterPort, sent.hint, sent.requesterCryptHash);
	}
}

void CClientUDPSocket::HandleDirectNatTCallback([[maybe_unused]] uint32 ip,
	[[maybe_unused]] uint16 udpPort,
	[[maybe_unused]] const uint8_t *userHash,
	[[maybe_unused]] uint8_t connectOptions,
	[[maybe_unused]] uint8_t sharedTransports)
{
#ifdef AMULE_NAT_TRAVERSAL
	const wxString sender = Uint32_16toStringIP_Port(ip, udpPort);
	if (udpPort == 0 || !IsRendezvousPeerAllowed(ip)) {
		AddDebugLogLineN(
			logClientUDP, "Ignored a direct NAT-T request from " + sender + ": not allowed");
		return;
	}
	const uint64 now = ::GetTickCount64();
	std::array<std::uint8_t, 16> requesterHash;
	std::copy_n(userHash, requesterHash.size(), requesterHash.begin());
	if (!m_directRendezvousBudget.Admit(now)) {
		AddDebugLogLineN(logClientUDP,
			"Direct NAT-T request from " + sender + " held back by the global limit");
		SendNatTFailure(ip,
			udpPort,
			OwnUserHash(),
			NatRendezvous::ENatTFailure::Refused,
			ClientCryptHash(requesterHash, connectOptions));
		return;
	}
	++m_directServedStats.accepted;
	AddDebugLogLineN(logClientUDP,
		CFormat("Direct NAT-T request: punching %s, NAT-T 0x%02x; the requester dials") % sender %
			sharedTransports);
	NoteRendezvousAttempt(NatPunch::RendezvousPath::DirectUdp, ip, &requesterHash);
	// Recorded before the punch: we answer the sender's CAPS and admit its stream from an expected
	// endpoint. The hash is the sender's claim; its hello decides which client the stream is.
	ExpectNatTPeer(ip, udpPort, &requesterHash);
	NatPunch::IPv4 peerIP{};
	PokeUInt32(peerIP.data(), ip);
	StartPunchSchedule(peerIP,
		udpPort,
		now,
		NatPunch::RendezvousPath::DirectUdp,
		NatPunch::VouchedPeer{ requesterHash, connectOptions });
#else
	wxFAIL_MSG("A direct NAT-T request was accepted with no NAT-T transport built in");
#endif
}

void CClientUDPSocket::HandleForwardedControl(uint32 ip, uint16 udpPort, const uint8_t *body, size_t size)
{
	const uint8_t opcode = size > NatRendezvous::kHashSize ? body[NatRendezvous::kHashSize] : 0;
	switch (opcode) {
	case NatRendezvous::OP_RENDEZVOUS:
		HandleForwardedRendezvous(ip, udpPort, body, size);
		break;
	case KadCallbackCrypt::OP_KADCALLBACK_CRYPT:
		HandleKadCallbackCrypt(ip, body, size);
		break;
	default:
		AddDebugLogLineN(logKadBuddy,
			CFormat("Dropped a control message 0x%02x our buddy forwarded for %s") % opcode %
				Uint32_16toStringIP_Port(ip, udpPort));
		break;
	}
}

void CClientUDPSocket::HandleKadCallbackCrypt(uint32 ip, const uint8_t *body, size_t size)
{
	const std::optional<KadCallbackCrypt::CryptReask> reask =
		KadCallbackCrypt::ParseCryptReask(body, size);
	if (!reask) {
		AddDebugLogLineN(logKadBuddy,
			"Dropped a malformed 0xAD our buddy forwarded for " + Uint32toStringIP(ip));
		return;
	}
	// The same check as the OP_CALLBACK it serves: a file we share or download.
	const CMD4Hash fileHash(reask->fileHash.data());
	if (theApp->sharedfiles->GetFileByID(fileHash) == nullptr &&
		theApp->downloadqueue->GetFileByID(fileHash) == nullptr) {
		AddDebugLogLineN(logKadBuddy,
			"Dropped a 0xAD for a file we do not have, from " +
				Uint32_16toStringIP_Port(ip, reask->tcpPort));
		return;
	}
	const wxString requester = Uint32_16toStringIP_Port(ip, reask->tcpPort);
	switch (m_kadCallbackCrypt.NoteReask(ip, reask->tcpPort, reask->fields, ::GetTickCount64())) {
	case KadCallbackCrypt::EReaskAction::Keep:
		AddDebugLogLineN(
			logKadBuddy, "0xAD from " + requester + ": its crypt fields wait for its callback");
		break;
	case KadCallbackCrypt::EReaskAction::DialWaiting:
		AddDebugLogLineN(
			logKadBuddy, "0xAD from " + requester + ": dialling the callback that waited for it");
		DialKadCallbackRequester(ip, reask->tcpPort, reask->fields);
		break;
	case KadCallbackCrypt::EReaskAction::DialAgain: {
		const CUpDownClient *answered = theApp->clientlist->FindCallbackClient(
			CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), reask->tcpPort);
		if (answered != nullptr && answered->IsConnected()) {
			break;
		}
		AddDebugLogLineN(logKadBuddy,
			"0xAD from " + requester + ": dialling its callback again, with its hash");
		DialKadCallbackRequester(ip, reask->tcpPort, reask->fields);
		break;
	}
	}
}

void CClientUDPSocket::AnswerKadCallback(
	uint32 ip, uint16 tcpPort, const uint8_t *body, size_t size, bool buddyRelays)
{
	const uint64 now = ::GetTickCount64();
	std::optional<KadCallbackCrypt::CryptFields> fields =
		KadCallbackCrypt::ParseCallbackCrypt(body, size);
	if (!fields) {
		fields = m_kadCallbackCrypt.TakeFields(ip, tcpPort, now);
	}
	KadCallbackCrypt::CallbackDialFacts facts;
	facts.haveFields = fields.has_value();
	facts.weRequire = thePrefs::IsClientCryptLayerRequired();
	facts.buddyRelays = buddyRelays;
	const CUpDownClient *known = theApp->clientlist->FindCallbackClient(
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), tcpPort);
	facts.knownClientDials =
		known != nullptr && known->HasValidHash() && !known->CryptSettingsForbidDial();
	const wxString requester = Uint32_16toStringIP_Port(ip, tcpPort);
	switch (KadCallbackCrypt::DecideCallbackDial(facts)) {
	case KadCallbackCrypt::ECallbackDial::WithHash:
		DialKadCallbackRequester(ip, tcpPort, *fields);
		break;
	case KadCallbackCrypt::ECallbackDial::Plain:
		m_kadCallbackCrypt.NotePlainAnswer(ip, tcpPort, now);
		theApp->clientlist->AnswerCallback(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip),
			tcpPort,
			std::nullopt,
			EConnectionOpener::AnswerKadCallback,
			false,
			true);
		break;
	case KadCallbackCrypt::ECallbackDial::WaitForReask:
		AddDebugLogLineN(logKadBuddy,
			"Kad callback for " + requester +
				" names no hash and we require obfuscation: waiting for its 0xAD");
		m_kadCallbackCrypt.Wait(ip, tcpPort, now);
		break;
	case KadCallbackCrypt::ECallbackDial::None:
		AddDebugLogLineN(logKadBuddy,
			"No dial for the Kad callback for " + requester +
				": it names no hash and we require obfuscation");
		break;
	}
}

void CClientUDPSocket::DialKadCallbackRequester(
	uint32 ip, uint16 tcpPort, const KadCallbackCrypt::CryptFields &fields)
{
	theApp->clientlist->AnswerCallback(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip),
		tcpPort,
		SCallbackCrypt{ fields.cryptOptions, CMD4Hash(fields.userHash.data()) },
		EConnectionOpener::AnswerKadCallback,
		false,
		true);
}

void CClientUDPSocket::SendKadCallbackCrypt(const uint8_t *buddyID,
	uint32 buddyIP,
	uint16 buddyPort,
	const CMD4Hash &fileHash,
	std::initializer_list<uint32> targetIPs)
{
	KadCallbackCrypt::Hash buddy;
	std::copy_n(buddyID, buddy.size(), buddy.begin());
	KadCallbackCrypt::Hash file;
	std::copy_n(fileHash.GetHash(), file.size(), file.begin());
	KadCallbackCrypt::CryptFields fields;
	fields.cryptOptions = Kademlia::CPrefs::GetMyConnectOptions(true, false);
	fields.userHash = OwnUserHash();
	const std::vector<uint8_t> body =
		KadCallbackCrypt::BuildCryptReask(buddy, fields, file, thePrefs::GetPort());
	CMemFile data(body.data(), body.size());
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_REASKCALLBACKUDP);
	AddDebugLogLineN(logClientUDP,
		"Client UDP socket: send OP_REASKCALLBACKUDP carrying 0xAD to " +
			Uint32_16toStringIP_Port(buddyIP, buddyPort));
	theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
	SendPacket(packet, buddyIP, buddyPort, false, nullptr, true, 0);
	const uint64 now = ::GetTickCount64();
	for (const uint32 ip : targetIPs) {
		m_kadCallbackCryptSent.Note(ip, now);
	}
}

void CClientUDPSocket::HandleForwardedRendezvous(uint32 ip, uint16 udpPort, const uint8_t *body, size_t size)
{
	Kademlia::CBuddyStats::Own::Rendezvous &counts = theApp->clientlist->GetBuddyStats().own.rendezvous;
	++counts.received;
	const wxString requester = Uint32_16toStringIP_Port(ip, udpPort);
	const uint8_t localTransports = ServedNatTTransports();
	const PeerAddressing::UdpEndpoint observed{ CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip),
		udpPort };
	const NatRendezvous::ServedRendezvousDecision decision =
		NatRendezvous::DecideServedRendezvous(observed, body, size, localTransports);
	switch (decision.outcome) {
	case NatRendezvous::EServedRendezvous::Malformed:
		++counts.malformed;
		AddDebugLogLineN(
			logKadBuddy, "Dropped a malformed rendezvous our buddy forwarded for " + requester);
		return;
	case NatRendezvous::EServedRendezvous::NoSharedTransport:
		++counts.noSharedTransport;
		AddDebugLogLineN(logKadBuddy,
			CFormat("Dropped a rendezvous for %s: it declared NAT-T 0x%02x, we have 0x%02x") %
				requester % NatRendezvous::RequesterTransports(decision.request) %
				localTransports);
		SendNatTFailure(ip,
			udpPort,
			OwnUserHash(),
			NatRendezvous::ENatTFailure::NoSharedTransport,
			ClientCryptHash(decision.request.requesterHash, decision.request.connectOptions));
		return;
	case NatRendezvous::EServedRendezvous::Punch:
		break;
	}
#ifdef AMULE_NAT_TRAVERSAL
	if (!IsRendezvousPeerAllowed(ip)) {
		AddDebugLogLineN(logKadBuddy, "Ignored a rendezvous for " + requester + ": not allowed");
		return;
	}
	const uint64 now = ::GetTickCount64();
	switch (m_servedRendezvous.Admit(decision.target, now)) {
	case NatRendezvous::EServedAdmission::Start:
		break;
	case NatRendezvous::EServedAdmission::Join:
		AddDebugLogLineN(
			logKadBuddy, "Rendezvous resend for " + requester + " joins the one in flight");
		return;
	case NatRendezvous::EServedAdmission::RequesterLimited:
		AddDebugLogLineN(
			logKadBuddy, "Rendezvous for " + requester + " held back by its address limit");
		SendNatTFailure(ip,
			udpPort,
			OwnUserHash(),
			NatRendezvous::ENatTFailure::Refused,
			ClientCryptHash(decision.request.requesterHash, decision.request.connectOptions));
		return;
	case NatRendezvous::EServedAdmission::OverGlobalLimit:
		AddDebugLogLineN(
			logKadBuddy, "Rendezvous for " + requester + " held back by the global limit");
		SendNatTFailure(ip,
			udpPort,
			OwnUserHash(),
			NatRendezvous::ENatTFailure::Refused,
			ClientCryptHash(decision.request.requesterHash, decision.request.connectOptions));
		return;
	}
	++counts.accepted;
	AddDebugLogLineN(logKadBuddy,
		CFormat("Rendezvous from our buddy: punching %s, NAT-T 0x%02x; the requester dials") %
			requester % decision.sharedTransports);
	// Our buddy may have hinted our UDP port to the requester; a refresh corrects a moved one.
	if (CUpDownClient *buddy = theApp->clientlist->GetBuddy()) {
		buddy->SendBuddyRefresh();
	}
	const std::array<std::uint8_t, 16> &requesterHash = decision.request.requesterHash;
	NoteRendezvousAttempt(NatPunch::RendezvousPath::KadBuddy, ip, &requesterHash);
	// Recorded before the punch: we answer the requester's CAPS only from an expected peer. No
	// server vouches for the hash; the requester's hello decides which client the stream is.
	ExpectNatTPeer(ip, udpPort, &requesterHash);
	if (decision.request.requesterHint) {
		// eMuleAI names Kad's IP here and, with no server, keys its datagrams with it, stale or not.
		std::lock_guard<std::mutex> lock(m_natKeyIPsMutex);
		m_senderKeyIPs.Set(
			ip, decision.request.requesterHint->address.ToIPv4NetworkOrderOrZero(), now);
	}
	NatPunch::IPv4 peerIP{};
	PokeUInt32(peerIP.data(), ip);
	StartPunchSchedule(peerIP,
		udpPort,
		now,
		NatPunch::RendezvousPath::KadBuddy,
		NatPunch::VouchedPeer{ requesterHash, decision.request.connectOptions });
#ifdef AMULE_NAT_IPV6_PUNCH
	// The 0x01 extension's IPv6 endpoint, when the handoff goes ahead: punch it, expect it, and
	// hand our own IPv6 endpoint to it with 0x11 frames until its link, QUIC or uTP, comes up. We never
	// dial it.
	if (decision.request.requesterUdp6) {
		StartIPv6Handoff(decision.request.requesterUdp6->address,
			decision.request.requesterUdp6->port,
			now,
			ip,
			decision.sharedTransports,
			NatPunch::VouchedPeer{ requesterHash, decision.request.connectOptions });
	}
#endif
#else
	wxFAIL_MSG("A rendezvous was accepted with no NAT-T transport built in");
#endif
}

bool CClientUDPSocket::IsRendezvousPeerAllowed(uint32 ip)
{
	return IsGoodIP(ip, thePrefs::FilterLanIPs()) && !theApp->ipfilter->IsFiltered(ip) &&
	       !theApp->clientlist->IsBannedClient(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip));
}

#ifdef AMULE_NAT_TRAVERSAL
bool CClientUDPSocket::IsRendezvousPeerAllowed(const CNetworkAddress &address)
{
	return NatPunch::AdmitsRendezvousPeer(
		address,
		[&] {
			uint32 ip = 0;
			return address.Unmapped().ToIPv4NetworkOrder(ip) && IsRendezvousPeerAllowed(ip);
		},
		[&] { return theApp->ipfilter->IsFiltered(address); },
		[&] { return theApp->clientlist->IsBannedClient(address); });
}
#endif

#ifdef ENABLE_NAT_TRAVERSAL
#ifdef AMULE_NAT_TRAVERSAL
bool CClientUDPSocket::StartPunchSchedule(const NatPunch::IPv4 &peerIP,
	uint16 udpPort,
	uint64 now,
	NatPunch::RendezvousPath path,
	const NatPunch::VouchedPeer &peer,
	const std::vector<uint16> &knownPorts,
	bool inheritedSweep)
{
	// Every path checks its target first; this is the backstop for the next one.
	if (udpPort == 0 || !IsRendezvousPeerAllowed(PeekUInt32(peerIP.data()))) {
		return false;
	}
	const std::optional<NatPunch::Hash> cryptHash = peer.CryptHash();
	const NatPunch::IPv4PunchRefusal refusal = NatPunch::IPv4PunchRefusalOf(
		thePrefs::IsClientCryptLayerRequired(),
		cryptHash.has_value(),
		CanKeyNatTUdp(CNetworkAddress::FromIPv4NetworkOrderOrAbsent(PeekUInt32(peerIP.data()))));
	if (refusal != NatPunch::IPv4PunchRefusal::None) {
		AddDebugLogLineN(logClientUDP,
			"No punches to " + Uint32_16toStringIP_Port(PeekUInt32(peerIP.data()), udpPort) +
				": " + NatPunch::IPv4PunchRefusalText(refusal));
		return false;
	}
	m_punchSchedules.Start(
		peerIP, udpPort, now, path, peer.userHash, knownPorts, inheritedSweep, cryptHash);
	// The first punch is due now, so it leaves with this tick rather than the next one.
	SendDuePunches(now);
	return true;
}

void CClientUDPSocket::SendDuePunches(uint64 now)
{
	if (!Ok()) {
		// Nothing can leave, so the punch timer need not run for it; the core tick retries.
		SchedulePunchFineTick(UINT64_MAX, now);
		return;
	}
	// One sweep per destination address every five minutes, ten a minute overall, for each of four
	// budgets: the server paths, the Kad buddy's served side, our own Kad rendezvous and the direct
	// requests we serve. Asked before any of the sweep's ports leaves.
	const auto admit = [this, now](const NatPunch::IPv4 &peerIP, NatPunch::RendezvousPath path) {
		return NatPunch::SweepBudgetFor(
			path, m_punchSweeps, m_kadBuddyHolePunchSweeps, m_kadRequesterHolePunchSweeps)
			.Admit(peerIP, now);
	};
	for (const NatPunch::PunchDue &due : m_punchSchedules.TakeDue(now, admit)) {
		switch (due.kind) {
		case NatPunch::PunchDue::Endpoint:
		case NatPunch::PunchDue::KnownPort:
		case NatPunch::PunchDue::SweepPort:
			SendHolePunch(PeekUInt32(due.peerIP.data()), due.port, due.cryptHash);
			break;
		case NatPunch::PunchDue::SweepStart: {
			const wxString peer = Uint32toStringIP(PeekUInt32(due.peerIP.data()));
			if (due.admitted) {
				AddDebugLogLineN(logClientUDP,
					CFormat("Punch sweep to %s around %u: one port every %u ms, nearest "
						"first") %
						peer % due.udpPort %
						static_cast<unsigned>(NatPunch::kPortSweepStepMs));
			} else {
				AddDebugLogLineN(logClientUDP,
					"Punch sweep to " + peer + " refused by the sweep budget");
			}
			break;
		}
		}
	}
	uint64 nextDueAt = m_punchSchedules.NextDueAt();
#ifdef AMULE_NAT_IPV6_PUNCH
	for (const NatPunch::IPv6PunchDue &due : m_ipv6Punches.TakeDue(now)) {
		SendHolePunch(due.address, due.port, due.cryptHash);
	}
	nextDueAt = std::min(nextDueAt, m_ipv6Punches.NextDueAt());
	for (const NatPunch::IPv6HandoffDue &due : m_ipv6Handoffs.TakeDue(now)) {
		SendIPv6Handoff(due);
	}
	nextDueAt = std::min(nextDueAt, m_ipv6Handoffs.NextDueAt());
#endif
	SchedulePunchFineTick(nextDueAt, now);
}

#ifdef AMULE_NAT_IPV6_PUNCH
void CClientUDPSocket::StartIPv6Punch(const CNetworkAddress &address,
	uint16 port,
	uint64 now,
	NatPunch::RendezvousPath path,
	const NatPunch::VouchedPeer &peer)
{
	const std::optional<NatPunch::Hash> cryptHash = peer.CryptHash();
	const NatPunch::IPv6PunchFacts facts{
		CanKeyNatTUdp(address), thePrefs::IsClientCryptLayerRequired(), cryptHash.has_value()
	};
	if (!NatPunch::ShouldPunchIPv6(address, port, facts)) {
		AddDebugLogLineN(logClientUDP,
			"No punches to " + AddressWithPort(address.ToWxString(), port) +
				": it has no port, no global address, or we cannot key or obfuscate them");
		return;
	}
	m_ipv6Punches.Start(address, port, now, cryptHash, path);
	// The first punch is due now, so it leaves with this tick rather than the next one.
	SendDuePunches(now);
}

void CClientUDPSocket::StartIPv6Handoff(const CNetworkAddress &address,
	uint16 port,
	uint64 now,
	uint32 requesterIPv4,
	uint8_t sharedTransports,
	const NatPunch::VouchedPeer &peer)
{
	NatPunch::IPv6HandoffFacts facts;
	// The address came from a forwarded request and may point at a third party: the same filter
	// and ban list as the IPv4 handling, before anything is sent.
	facts.peerAllowed = IsRendezvousPeerAllowed(address);
	// The frame names the source our datagrams pin to; with none, there is nothing to hand over.
	facts.haveOwnIPv6 =
		!PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6()).IsAbsent();
	// The frame arms what runs over IPv6 for us. Gate on what both sides declared, not only on what
	// we serve: a shared set with none of it refuses the handoff.
	facts.ipv6TransportShared = NatRendezvous::NatTTransportsOverIPv6(sharedTransports) != 0;
	// The frames are keyed with the requester's hash when its crypt options take obfuscation, and
	// go plain otherwise. With obfuscation required and no key, every frame would only be dropped
	// at send time, so the handoff is refused up front, as both punch schedules refuse it.
	facts.cryptRequired = thePrefs::IsClientCryptLayerRequired();
	facts.hasCryptHash = peer.CryptHash().has_value();
	const NatPunch::IPv6HandoffRefusal refusal = NatPunch::IPv6HandoffRefusalOf(address, port, facts);
	if (refusal != NatPunch::IPv6HandoffRefusal::None) {
		AddDebugLogLineN(logClientUDP,
			"No IPv6 handoff to " + AddressWithPort(address.ToWxString(), port) + ": " +
				NatPunch::IPv6HandoffRefusalText(refusal));
		return;
	}
	++theApp->clientlist->GetBuddyStats().own.rendezvous.ipv6Endpoint;
	AddDebugLogLineN(logClientUDP,
		"IPv6 handoff to " + AddressWithPort(address.ToWxString(), port) +
			": our endpoint; the requester dials");
	// The datagram from this endpoint is recognised, and the punch burst goes to it, as the IPv4
	// handling above does for the endpoint the buddy saw.
	ExpectNatTPeer(address, port, &peer.userHash);
	NoteRendezvousIPv6(NatPunch::RendezvousPath::KadBuddy, peer.userHash, address);
	NatPunch::IPv4 requester{};
	PokeUInt32(requester.data(), requesterIPv4);
	StartIPv6Punch(address, port, now, NatPunch::RendezvousPath::KadBuddy, peer);
	m_ipv6Handoffs.Start(address, port, now, peer.userHash, requester, peer.CryptHash());
	// The first handoff is due now, so it leaves with this tick rather than the next one.
	SendDuePunches(now);
}

void CClientUDPSocket::SendIPv6Handoff(const NatPunch::IPv6HandoffDue &due)
{
	// The payload is rebuilt from what is true now: our client id, hash, TCP port and IPv6 source
	// can move within the window, and the datagram pins to the source the frame names.
	const uint32 clientId = theApp->serverconnect != nullptr ? theApp->serverconnect->GetClientID() : 0;
	const CNetworkAddress ownIPv6 =
		PeerAddressing::NatTSourceIPv6(GetSocketAdvertisedIPv6(), GetSocketLocalIPv6());
	const NatPunch::IPv6Handoff handoff{ clientId,
		OwnUserHash(),
		NatPunch::IPv6HandoffOptions(
			Kademlia::CPrefs::GetMyConnectOptions(true, false), ServedNatTTransports()),
		thePrefs::GetPort(),
		ownIPv6.IsAbsent() ? std::nullopt : std::optional<CNetworkAddress>(ownIPv6) };
	const auto payload = NatPunch::BuildIPv6Handoff(handoff);
	CPacket *packet = new CPacket(
		OP_NATT_FRAME_IPV6HANDOFF, static_cast<uint32>(payload.size()), OP_UDPRESERVEDPROT2);
	packet->CopyToDataBuffer(0, payload.data(), static_cast<unsigned int>(payload.size()));
	const uint32 packetSize = packet->GetPacketSize();
	if (!SendNatTPacket(packet, due.address, due.port, due.cryptHash)) {
		return;
	}
	++theApp->clientlist->GetBuddyStats().own.rendezvous.handoffsSent;
	theStats::AddUpOverheadOther(packetSize);
}
#endif

void CClientUDPSocket::TickPunchFine()
{
	wxASSERT(wxIsMainThread());
	SendDuePunches(::GetTickCount64());
}

void CClientUDPSocket::HoldPunches(PeerAddressing::PeerIp ip, uint16 port, uint64 now, bool punch)
{
	NatPunch::IPv4 peerIP{};
	// The punch schedule is an IPv4 rendezvous record and every caller skips a native IPv6, so the
	// narrowed value is the address.
	PokeUInt32(peerIP.data(), ip.IPv4NetworkOrderOrZero());
	m_punchSchedules.Hold(peerIP, port, now, NatPunch::kPunchHoldMs, punch);
	// Only the punch is new. A hold moves the rest later, and the punch timer finds that itself.
	if (punch) {
		SendDuePunches(now);
	}
}

void CClientUDPSocket::SchedulePunchFineTick(uint64 nextDueAt, uint64 now)
{
	switch (m_punchFineTick.Update(nextDueAt, now)) {
	case CFineTick::EAction::Start:
		if (!m_punchFineTimer.Start(static_cast<int>(NatPunch::kPunchTimerPeriodMs))) {
			m_punchFineTick.StartFailed(now);
		}
		break;
	case CFineTick::EAction::Stop:
		m_punchFineTimer.Stop();
		break;
	case CFineTick::EAction::None:
		break;
	}
}

bool CClientUDPSocket::StartKadRendezvous(const NatRendezvous::SKadRendezvousTarget &target)
{
	const uint64 now = ::GetTickCount64();
	if (!Ok() || target.udpPort == 0 || !IsRendezvousPeerAllowed(target.ip) ||
		!m_kadRendezvousRequests.Start(target, now)) {
		return false;
	}
	// Recorded before the punch, as on every path: we answer the target's CAPS only from an
	// expected peer, and the hash lets its hello find this attempt.
	ExpectNatTPeer(target.ip, target.udpPort, &target.hash);
	NatPunch::IPv4 peerIP{};
	PokeUInt32(peerIP.data(), target.ip);
	// The source punches from where it is now, and our NAT drops it from a port we never sent to.
	// Earlier ports at its address are tried in its schedule; one at another address gets its own.
	for (const NatRendezvous::SKadEndpoint &former : target.former) {
		if (former.port == 0 || !IsRendezvousPeerAllowed(former.ip)) {
			continue;
		}
		ExpectNatTPeer(former.ip, former.port, &target.hash);
	}
	const NatPunch::VouchedPeer peer = target.Peer();
	StartPunchSchedule(peerIP,
		target.udpPort,
		now,
		NatPunch::RendezvousPath::KadRequester,
		peer,
		target.FormerPortsAtAddress());
	for (const NatRendezvous::SKadEndpoint &former : target.former) {
		if (former.port == 0 || former.ip == target.ip || !IsRendezvousPeerAllowed(former.ip)) {
			continue;
		}
		NatPunch::IPv4 formerIP{};
		PokeUInt32(formerIP.data(), former.ip);
		StartPunchSchedule(formerIP, former.port, now, NatPunch::RendezvousPath::KadRequester, peer);
	}
	if (!target.former.empty()) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Rendezvous for %s: also punching %u endpoint(s) earlier records named") %
				Uint32_16toStringIP_Port(target.ip, target.udpPort) %
				static_cast<unsigned>(target.former.size()));
	}
	if (target.direct) {
		++m_directRequestedStats.started;
	} else {
		++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.started;
	}
	TickKadRendezvous(now);
	return true;
}

void CClientUDPSocket::SendDirectNatTRequest(const NatRendezvous::SKadRendezvousTarget &target)
{
	// The stock OP_DIRECTCALLBACKREQ layout; the shared NAT-T bits ask for a punch, not a TCP
	// dial-back (eMuleQt "Direct UDP").
	CMemFile data;
	data.WriteUInt16(thePrefs::GetPort());
	data.WriteHash(thePrefs::GetUserHash());
	data.WriteUInt8(DirectNatT::DirectRequestOptions(
		Kademlia::CPrefs::GetMyConnectOptions(true, false), target.sharedTransports));
	AddDebugLogLineN(logClientUDP,
		CFormat("Client UDP socket: send OP_DIRECTCALLBACKREQ with NAT-T 0x%02x to %s") %
			target.sharedTransports % Uint32_16toStringIP_Port(target.ip, target.udpPort));
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_DIRECTCALLBACKREQ);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	SendPacket(packet, target.ip, target.udpPort, target.obfuscate, target.hash.data(), false, 0);
	++m_directRequestedStats.sent;
}

void CClientUDPSocket::TickKadRendezvous(uint64 now)
{
	for (const NatRendezvous::SKadRendezvousAction &action : m_kadRendezvousRequests.TakeDue(now)) {
		const NatRendezvous::SKadRendezvousTarget &target = action.target;
		switch (action.kind) {
		case NatRendezvous::SKadRendezvousAction::Send: {
			if (target.direct) {
				SendDirectNatTRequest(target);
				if (action.repeat) {
					HoldPunches(target.ip, target.udpPort, now, true);
				}
				break;
			}
			const uint8_t localTransports = ServedNatTTransports();
			const std::vector<std::uint8_t> envelope =
				NatRendezvous::BuildRendezvousEnvelope(target.buddyID,
					OwnUserHash(),
					NatRendezvous::RequesterConnectOptions(
						Kademlia::CPrefs::GetMyConnectOptions(), localTransports),
					target.fileHash,
					// 0 while we do not know it, not our local address.
					theApp->GetPublicIP(true),
					NatRendezvous::RequesterUdpPort(ExternalUdpPortForPeers(now),
						thePrefs::GetEffectiveUDPPort()),
					NatRendezvous::RequesterTransportHint(localTransports),
					OwnNatTEndpointIPv6());
			CMemFile data(envelope.data(), envelope.size());
			CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_REASKCALLBACKUDP);
			AddDebugLogLineN(logClientUDP,
				"Client UDP socket: send OP_REASKCALLBACKUDP carrying a rendezvous for " +
					Uint32_16toStringIP_Port(target.ip, target.udpPort));
			theStats::AddUpOverheadOther(packet->GetPacketSize());
			SendPacket(packet, target.buddyIP, target.buddyPort, false, nullptr, true, 0);
			++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.sent;
			if (action.repeat) {
				// The source punches again once the buddy relays this: its endpoint must be
				// the last port we sent to when that punch comes.
				HoldPunches(target.ip, target.udpPort, now, true);
			}
			break;
		}
		case NatRendezvous::SKadRendezvousAction::FallbackDial:
			AddDebugLogLineN(logClientUDP,
				"No punch from the source yet: dialling " +
					Uint32_16toStringIP_Port(target.ip, target.udpPort));
			DialKadRendezvousTarget(target, target.ip, target.udpPort);
			if (target.direct) {
				++m_directRequestedStats.fallbackDials;
			} else {
				++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.fallbackDials;
			}
			break;
		case NatRendezvous::SKadRendezvousAction::Expired:
			AddDebugLogLineN(logClientUDP,
				"Rendezvous for " + Uint32_16toStringIP_Port(target.ip, target.udpPort) +
					" timed out");
			if (target.direct) {
				++m_directRequestedStats.timedOut;
			} else {
				++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.timedOut;
			}
			break;
		}
	}
}

void CClientUDPSocket::HandleNatTFailure(const uint8_t *payload, size_t length, uint32 ip, uint16 port)
{
	const uint64 now = ::GetTickCount64();
	const auto failure = NatRendezvous::ParseNatTFailure(payload, length);
	const bool refused =
		failure && failure->reason == static_cast<std::uint8_t>(NatRendezvous::ENatTFailure::Refused);
	const auto taken = failure ? m_kadRendezvousRequests.TakeFailure(ip, port, failure->id, refused, now)
				   : std::nullopt;
	if (!taken) {
		if (m_ignoredFailureLog.ShouldLog(now)) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Ignored a NAT-T failure from %s: it matches none of our attempts "
					"(%u further occurrences suppressed)") %
					Uint32_16toStringIP_Port(ip, port) %
					m_ignoredFailureLog.TakeSuppressedCount());
		}
		return;
	}
	const NatRendezvous::SKadRendezvousTarget &target = taken->target;
	const wxString endpoint = Uint32_16toStringIP_Port(target.ip, target.udpPort);
	if (!taken->ended) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Rendezvous for %s refused for now by %s; the next request tries again") %
				endpoint % Uint32_16toStringIP_Port(ip, port));
		return;
	}
	// No punch will come, so ours have nothing left to open.
	const auto cancelPunches = [this, &target](uint32 address) {
		NatPunch::IPv4 peer{};
		PokeUInt32(peer.data(), address);
		m_punchSchedules.CancelPeer(peer, target.hash);
	};
	cancelPunches(target.ip);
	for (const NatRendezvous::SKadEndpoint &former : target.former) {
		if (former.ip != target.ip) {
			cancelPunches(former.ip);
		}
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("Rendezvous for %s ended by %s: %s") % endpoint % Uint32_16toStringIP_Port(ip, port) %
			NatRendezvous::NatTFailureText(failure->reason));
	if (target.direct) {
		++m_directRequestedStats.failed;
	} else {
		++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.failed;
	}
	// The source's step is over: its next step need not wait out the rest of the window.
	const EContactRouteReport step =
		target.direct ? EContactRouteReport::DirectNatT : EContactRouteReport::KadBuddy;
	for (const CClientRef &ref : theApp->clientlist->GetClientsByHash(CMD4Hash(target.hash.data()))) {
		ref.GetClient()->KadStepRefused(step);
	}
}

void CClientUDPSocket::HandleEndpointHint(uint32 ip, uint16 port, const uint8_t *data, size_t size)
{
	const wxString from = Uint32_16toStringIP_Port(ip, port);
	const auto hint = NatRendezvous::ParseEndpointHint(data, size);
	if (!hint || !IsRendezvousPeerAllowed(hint->ipv4)) {
		AddDebugLogLineN(logClientUDP, "Dropped an endpoint hint from " + from);
		return;
	}
	const uint64 now = ::GetTickCount64();
	bool tookIPv6 = false;
#ifdef AMULE_NAT_IPV6_PUNCH
	// Our punch to it opens our firewall for the source's 0x11, whose endpoint we then dial.
	const auto hintedIPv6 = NatRendezvous::ParseExtensionUdp6(
		hint->block.data(), hint->block.size(), NatRendezvous::kExtServedUdp6);
	if (hintedIPv6 && IsRendezvousPeerAllowed(hintedIPv6->address)) {
		if (const auto source = m_kadRendezvousRequests.TakeHintedIPv6(ip,
			    port,
			    hint->buddyId,
			    hint->target,
			    hint->fileHash,
			    hintedIPv6->address,
			    hintedIPv6->port,
			    now)) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Endpoint hint from the buddy at %s: punching the source at %s") %
					from %
					AddressWithPort(hintedIPv6->address.ToWxString(), hintedIPv6->port));
			ExpectNatTPeer(hintedIPv6->address, hintedIPv6->port, &source->hash);
			StartIPv6Punch(hintedIPv6->address,
				hintedIPv6->port,
				now,
				NatPunch::RendezvousPath::KadRequester,
				source->Peer());
			tookIPv6 = true;
		}
	}
#endif
	const auto target = m_kadRendezvousRequests.TakeEndpointHint(
		ip, port, hint->buddyId, hint->target, hint->fileHash, { hint->ipv4, hint->udpPort }, now);
	if (!target) {
		// The source is often at the hinted IPv4 endpoint already.
		if (!tookIPv6) {
			AddDebugLogLineN(logClientUDP, "Ignored an endpoint hint from " + from);
		}
		return;
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("Endpoint hint from the buddy at %s: the source is at %s, punching it") % from %
			Uint32_16toStringIP_Port(target->ip, target->udpPort));
	ExpectNatTPeer(target->ip, target->udpPort, &target->hash);
	NatPunch::IPv4 peerIP{};
	PokeUInt32(peerIP.data(), target->ip);
	// One schedule per address for the source: the ports its records named move into the hinted
	// endpoint's, tried after it. A sweep already admitted for one of them carries over, once, so
	// more hints buy no more sweeps of one address.
	const std::vector<uint16> formerPorts = target->FormerPortsAtAddress();
	bool inheritedSweep = false;
	for (const uint16 port : formerPorts) {
		inheritedSweep = inheritedSweep || m_punchSchedules.TransferableSweep(peerIP, port);
		m_punchSchedules.DropEndpoint(peerIP, port);
	}
	StartPunchSchedule(peerIP,
		target->udpPort,
		now,
		NatPunch::RendezvousPath::KadRequester,
		target->Peer(),
		formerPorts,
		inheritedSweep);
}

void CClientUDPSocket::TickNatT()
{
	wxASSERT(wxIsMainThread());
	TickNatCallbackRendezvous();
	TickKadRendezvous(::GetTickCount64());
}

void CClientUDPSocket::ResetServerPunchSchedules()
{
	m_punchSchedules.ClearServerPaths();
#ifdef AMULE_NAT_IPV6_PUNCH
	// The server session ends its own paths' bursts; a Kad rendezvous' IPv6 half keeps running, as
	// its IPv4 schedule does. Every handoff repeat is on the Kad path, so none is cleared.
	m_ipv6Punches.ClearServerPaths();
#endif
}
#endif

uint32 CClientUDPSocket::SendServerWayObfuscated(
	CPacket *packet, uint32 serverIp, uint16 port, uint32 serverKeyUdp)
{
	// Encrypted as CServerUDPSocket::SendPacket does, but sent from this socket: the server reads
	// the source port peers must punch.
	uint16 rawSize = static_cast<uint16>(packet->GetPacketSize() + 2);
	uint8_t *raw = new uint8_t[rawSize];
	memcpy(raw, packet->GetUDPHeader(), 2);
	memcpy(raw + 2, packet->GetDataBuffer(), packet->GetPacketSize());
	delete packet;
	rawSize =
		static_cast<uint16>(CEncryptedDatagramSocket::EncryptSendServer(&raw, rawSize, serverKeyUdp));
	CMemFile encryptedData(raw + 2, rawSize - 2);
	CPacket *encrypted = new CPacket(encryptedData, raw[0], raw[1]);
	delete[] raw;
	const uint32 queuedBytes = encrypted->GetPacketSize();
	SendPacket(encrypted, serverIp, port, false, nullptr, false, 0);
	return queuedBytes;
}
#endif

#ifdef AMULE_NAT_IPV6_PUNCH
uint32 CClientUDPSocket::SendServerWayObfuscatedIPv6(
	CPacket *packet, const CNetworkAddress &destination, uint16 port, uint32 serverKeyUDP64)
{
	// Encrypted as SendServerWayObfuscated() does, with the /64 key of the server's IPv6 status
	// answer as the base key, and pinned to NatTSourceIPv6() like every other NAT-T datagram: the
	// server reads the source port peers must punch, and matches the source address against the
	// IPv6 endpoint it stores for us.
	uint16 rawSize = static_cast<uint16>(packet->GetPacketSize() + 2);
	uint8_t *raw = new uint8_t[rawSize];
	memcpy(raw, packet->GetUDPHeader(), 2);
	memcpy(raw + 2, packet->GetDataBuffer(), packet->GetPacketSize());
	delete packet;
	rawSize = static_cast<uint16>(
		CEncryptedDatagramSocket::EncryptSendServer(&raw, rawSize, serverKeyUDP64));
	CMemFile encryptedData(raw + 2, rawSize - 2);
	CPacket *encrypted = new CPacket(encryptedData, raw[0], raw[1]);
	delete[] raw;
	const uint32 queuedBytes = encrypted->GetPacketSize();
	// natT: the source is the one the punches use, which the server hands to our peers.
	const bool queued = TrySendPacket(encrypted, destination, port, false, nullptr, false, 0, true);
	return queued ? queuedBytes : 0;
}
#endif

#ifdef AMULE_NAT_TRAVERSAL
namespace
{
// What a rendezvous vouched for. The hash lets the dial use CAPS and QUIC
// (TryNatTDial()); the crypt options let it be obfuscated from its first frame,
// and a peer that requires obfuscation accept it. Set before AddClient(), so the client list indexes
// the hash at once, as for OP_DIRECTCALLBACKREQ.
void SetVouchedIdentity(
	CUpDownClient &client, const NatPunch::Hash &hash, std::optional<std::uint8_t> cryptOptions)
{
	client.SetUserHash(CMD4Hash(hash.data()));
	if (cryptOptions) {
		client.SetConnectOptions(*cryptOptions, true, false);
	}
}

//! A temporary dial client whose dial could not start.
void DeleteTemporaryClient(CClientRef &ref)
{
	if (CUpDownClient *client = ref.GetClientChecked()) {
		client->Safe_Delete();
	}
}
} // namespace

bool CClientUDPSocket::CanPunchRendezvous(uint32 ip)
{
	return ServedNatTTransports() != 0 && IsRendezvousPeerAllowed(ip);
}

bool CClientUDPSocket::CanDialRendezvous(uint32 ip)
{
	return CanPunchRendezvous(ip) && !theApp->listensocket->TooManySockets();
}

bool CClientUDPSocket::DialRendezvousPeer(
	uint32 ip, uint16 tcpPort, uint16 udpPort, const NatPunch::VouchedPeer &peer, bool kadRendezvous)
{
	if (tcpPort == 0 || udpPort == 0 || !CanDialRendezvous(ip)) {
		return false;
	}
	// This temporary client is not a download source. OP_HELLO, not server-supplied
	// INFO fields, decides which existing LowID source the new stream belongs to.
	CUpDownClient *client = new CUpDownClient(tcpPort, HybridIDOfIPv4(ip), 0, 0, nullptr, false, false);
	// An all-zero hash (a dial with no 0x61 in hand) is not a real one: skip it rather than running
	// the hash-list/chat-adoption machinery in SetUserHash() for nothing. The crypt options come from
	// a 30-byte 0x61, a NAT callback answer or the Kad source's record.
	if (peer.userHash != NatPunch::Hash{}) {
		SetVouchedIdentity(*client, peer.userHash, peer.cryptOptions);
	}
	theApp->clientlist->AddClient(client);
	CClientRef ref{ client CLIENT_DEBUGSTRING("Rendezvous dial") };
	client->SetUDPPort(udpPort);
	client->MarkRendezvousDial(kadRendezvous);
	const bool started = client->TryNatTDial();
	if (!started) {
		DeleteTemporaryClient(ref);
	}
	return started;
}

#ifdef AMULE_NAT_IPV6_PUNCH
bool CClientUDPSocket::DialRendezvousPeerIPv6(
	const CNetworkAddress &address, uint16 udpPort, const NatPunch::VouchedPeer &peer)
{
	NatPunch::IPv6DialFacts facts;
	facts.canKey = CanKeyNatTUdp(address);
	// The address came from the server or from a 0x11 handoff for a rendezvous we sent, and may
	// point at a third party: the same filter and ban list as the IPv4 dial, before anything is
	// sent.
	facts.peerAllowed = IsRendezvousPeerAllowed(address);
	facts.ipv6TransportServed = NatRendezvous::NatTTransportsOverIPv6(ServedNatTTransports()) != 0;
	facts.peerNamesTransport = NatTTransport::PeerNamesTransport(
		peer.ipv6Transports, NatRendezvous::NatTTransportsOverIPv6(ServedNatTTransports()));
	facts.socketRoom = !theApp->listensocket->TooManySockets();
	facts.hasHash = peer.userHash != NatPunch::Hash{};
	const NatPunch::IPv6DialRefusal refusal = NatPunch::IPv6DialRefusalOf(address, udpPort, facts);
	if (refusal != NatPunch::IPv6DialRefusal::None) {
		AddDebugLogLineN(logClientUDP,
			"No NAT-T dial to " + AddressWithPort(address.ToWxString(), udpPort) + ": " +
				NatPunch::IPv6DialRefusalText(refusal));
		return false;
	}
	// ID 1, as an IPv6 source from a server record (ServerSocket.cpp): an ID of 0 means "no ID"
	// to the rest of the client. No TCP port: the stream is QUIC, over UDP. checkfriend is false
	// as in the IPv4 dial: it would look a friend up by an empty hash and an IPv4 this client
	// lacks.
	CUpDownClient *client = new CUpDownClient(0, 1, 0, 0, nullptr, false, false);
	// There is no IPv4 ID to carry the address, so SetUserAddress() sets it: after the hash, which
	// AdoptProvisionalChatSession() needs valid, and before AddClient(), which lists the client
	// under it (CClientList::UpdateClientIP() does nothing for a client not yet listed).
	if (facts.hasHash) {
		SetVouchedIdentity(*client, peer.userHash, peer.cryptOptions);
	}
	client->SetUserAddress(address);
	theApp->clientlist->AddClient(client);
	CClientRef ref{ client CLIENT_DEBUGSTRING("Rendezvous dial IPv6") };
	client->SetUDPPort(udpPort);
	client->MarkRendezvousDial(false);
	if (peer.ipv6Transports) {
		client->SetNatTNamedTransports(*peer.ipv6Transports);
	}
	// As for IPv4, TryNatTDial() follows the usual transport order: the preferred transport first,
	// unless the peer is known to lack it (NextTransport()).
	const bool started = client->TryNatTDial();
	if (!started) {
		DeleteTemporaryClient(ref);
	}
	return started;
}
#endif

bool CClientUDPSocket::DialKadRendezvousTarget(
	const NatRendezvous::SKadRendezvousTarget &target, uint32 ip, uint16 udpPort)
{
	return DialRendezvousPeer(ip, target.tcpPort, udpPort, target.Peer(), true);
}

bool CClientUDPSocket::IsNatCallbackCoolingDown(const NatCallback::CallbackFailureKey &key)
{
	return m_natCallbackFailures.IsCoolingDown(key, ::GetTickCount64());
}

void CClientUDPSocket::RecordNatCallbackFailure(const NatCallback::CallbackFailureKey &key)
{
	m_natCallbackFailures.RecordFailure(key, ::GetTickCount64());
}

void CClientUDPSocket::ClearNatCallbackFailure(const NatCallback::CallbackFailureKey &key)
{
	m_natCallbackFailures.Clear(key);
}

bool CClientUDPSocket::IsNatCallbackRendezvousActive(const NatCallback::CallbackFailureKey &key) const
{
	return m_natCallbackRendezvous.IsActive(key);
}

void CClientUDPSocket::CompleteNatCallbackRendezvous(const NatCallback::CallbackFailureKey &key)
{
	m_natCallbackRendezvous.Complete(key);
}

void CClientUDPSocket::NoteRendezvousAttempt(NatPunch::RendezvousPath path,
	uint32 ip,
	const std::array<std::uint8_t, 16> *peerHash,
	bool countAttempt)
{
	std::optional<NatPunch::Hash> hash;
	if (peerHash != nullptr) {
		hash = *peerHash;
	}
	if (!m_rendezvousOutcomes.NoteAttempt(path, ip, hash, ::GetTickCount64()) || !countAttempt) {
		return;
	}
	switch (path) {
	case NatPunch::RendezvousPath::ServerPunch:
		theStats::AddServerHolePunchAttempt();
		break;
	case NatPunch::RendezvousPath::NatCallback:
		theStats::AddNatCallbackAttempt();
		break;
	case NatPunch::RendezvousPath::KadBuddy:
		// Counted as buddy.own.rendezvous.accepted by the handler, which also counts the drops.
		break;
	case NatPunch::RendezvousPath::KadRequester:
		// Counted as buddy.own.requested_rendezvous by StartKadRendezvous(); never noted here.
		break;
	case NatPunch::RendezvousPath::DirectUdp:
		// Counted as natt.direct.served.accepted by the handler, which also counts the drops.
		break;
	}
}

void CClientUDPSocket::NoteNatCallbackRequested(uint32 targetId)
{
	m_requestedCallbackTargets.Note(targetId, ::GetTickCount64());
}

bool CClientUDPSocket::AwaitsReverseNatCallback(uint32 targetId) const
{
	return m_requestedCallbackTargets.Awaits(targetId, ::GetTickCount64());
}

bool CClientUDPSocket::SendForeignNatCallbackRequest(CServer *server,
	uint32 targetId,
	uint8_t ourCrypt,
	uint16 sourceTcpPort,
	const std::optional<NatPunch::Hash> &knownHash,
	unsigned maxTargets)
{
	if (server == nullptr || !Ok() ||
		!m_foreignCallbacks.TryStart(server->GetIP(),
			server->GetServerKeyUDP(),
			targetId,
			sourceTcpPort,
			knownHash,
			::GetTickCount64(),
			maxTargets)) {
		return false;
	}
	const auto payload = NatCallback::BuildForeignCallbackRequest(targetId, ourCrypt, OwnUserHash());
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST);
	AddDebugLogLineN(logClientUDP,
		CFormat("Client UDP socket: cross-server OP_NAT_CALLBACKREQUEST for source %u to %s") %
			targetId %
			Uint32_16toStringIP_Port(server->GetIP(), server->GetObfuscationPortUDP()));
	theStats::AddUpOverheadOther(SendServerWayObfuscated(
		packet, server->GetIP(), server->GetObfuscationPortUDP(), server->GetServerKeyUDP()));
	AwaitNatCallbackDial();
	return true;
}

bool CClientUDPSocket::TryProcessForeignNatCallback(uint32 ip, uint8_t *buffer, size_t length)
{
	const std::uint64_t now = ::GetTickCount64();
	// Decrypted with the key each request was sent with.
	const std::optional<SServerWayCallback> body =
		DecryptServerWayCallback(CNetworkAddress::FromIPv4NetworkOrder(ip),
			buffer,
			length,
			m_foreignCallbacks.PendingKeysFrom(ip, now));
	if (!body || body->data == nullptr) {
		return body.has_value();
	}
	const std::optional<NatCallback::ForeignCallbackAnswer> answer =
		NatCallback::ParseForeignCallbackAnswer(body->data, body->size);
	if (!answer || !m_foreignCallbacks.AnswersPending(ip, answer->targetId, answer->targetHash, now)) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Dropped a cross-server 0xA7 from %s: not an answer to a pending request") %
				Uint32toStringIP(ip));
		return true;
	}
	// The pending request stays: a foreign server names the target, and we punch only a target
	// we would contact anyway.
	if (!IsRendezvousPeerAllowed(answer->targetIp)) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Ignored a cross-server 0xA7 from %s: target %s is not allowed") %
				Uint32toStringIP(ip) % Uint32toStringIP(answer->targetIp));
		return true;
	}
	// Checked before the answer is taken: a refusal here leaves the request for the server's resend.
	CServerConnect *connect = theApp->serverconnect;
	if (connect == nullptr || !connect->RendezvousActionLimiter().Admit(now)) {
		return true;
	}
	const std::optional<NatCallback::ForeignCallbackRequests::Pending> pending =
		m_foreignCallbacks.TakeAnswer(ip, answer->targetId, answer->targetHash, now);
	if (!pending) {
		return true;
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("Cross-server answer from %s: source %u at %s; dialling") % Uint32toStringIP(ip) %
			answer->targetId % Uint32_16toStringIP_Port(answer->targetIp, answer->targetUdpPort));
	// Both sides punch; the requester holds the target's hash, so it dials, obfuscated from the start.
	ExpectNatTPeer(answer->targetIp, answer->targetUdpPort, &answer->targetHash);
	NatPunch::IPv4 targetIP{};
	PokeUInt32(targetIP.data(), answer->targetIp);
	const NatPunch::VouchedPeer peer = answer->Peer();
	StartPunchSchedule(targetIP, answer->targetUdpPort, now, NatPunch::RendezvousPath::NatCallback, peer);
	// The server names the port the target's NAT uses towards it. A NAT that maps a port per
	// destination punches us from another one, which HandleHolePunch() dials.
	NatServerHolePunch::ExpectedEndpointRegistry &expected = connect->LowIdHolePunchExpectedEndpoints();
	expected.Register(targetIP, answer->targetUdpPort, pending->sourceTcpPort, now, peer);
	if (DialRendezvousPeer(answer->targetIp, pending->sourceTcpPort, answer->targetUdpPort, peer)) {
		expected.NoteDialled(targetIP, answer->targetUdpPort);
	}
	return true;
}

#ifdef AMULE_NAT_IPV6_PUNCH
bool CClientUDPSocket::SendForeignNatCallbackRequestIPv6(const CServer &server,
	uint32 targetId,
	uint8_t ourCrypt,
	const std::optional<NatPunch::Hash> &knownHash)
{
	const uint32 key = server.GetDescribedServerKeyUDP64();
	const uint16 port = server.GetObfuscationPortUDP64();
	if (!Ok() || key == 0 || port == 0 ||
		!m_foreignCallbacksIPv6.TryStart(
			server.GetDescribedIPv6(), key, targetId, 0, knownHash, ::GetTickCount64())) {
		return false;
	}
	const auto payload = NatCallback::BuildForeignCallbackRequestIPv6(targetId, ourCrypt, OwnUserHash());
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST);
	AddDebugLogLineN(logClientUDP,
		CFormat("Client UDP socket: cross-server OP_NAT_CALLBACKREQUEST for source %u to %s") %
			targetId % AddressWithPort(server.GetDescribedIPv6().ToWxString(), port));
	theStats::AddUpOverheadOther(
		SendServerWayObfuscatedIPv6(packet, server.GetDescribedIPv6(), port, key));
	return true;
}

bool CClientUDPSocket::TryProcessForeignNatCallbackIPv6(
	const CNetworkAddress &source, uint8_t *buffer, size_t length)
{
	const std::uint64_t now = ::GetTickCount64();
	const std::optional<SServerWayCallback> body = DecryptServerWayCallback(
		source, buffer, length, m_foreignCallbacksIPv6.PendingKeysFrom(source, now));
	if (!body || body->data == nullptr) {
		return body.has_value();
	}
	const std::optional<NatCallback::ForeignCallbackAnswer> answer =
		NatCallback::ParseForeignCallbackAnswerIPv6(body->data, body->size);
	if (!answer ||
		!m_foreignCallbacksIPv6.AnswersPending(source, answer->targetId, answer->targetHash, now)) {
		AddDebugLogLineN(logClientUDP,
			"Dropped a cross-server 0xA7 from " + PeerAddressText(source) +
				": not an answer to a pending request");
		return true;
	}
	// The checks of the IPv4 answer, in its order: a refusal leaves the request for the resend.
	const wxString target = AddressWithPort(answer->targetIPv6.ToWxString(), answer->targetUdpPort);
	if (!IsRendezvousPeerAllowed(answer->targetIPv6)) {
		AddDebugLogLineN(logClientUDP,
			"Ignored a cross-server 0xA7 from " + PeerAddressText(source) + ": target " + target +
				" is not allowed");
		return true;
	}
	// The IPv4 dial can still have brought its stream since the request: nothing is left to do.
	const bool connected = theApp->clientlist->IsConnectedByHash(CMD4Hash(answer->targetHash.data()));
	CServerConnect *connect = theApp->serverconnect;
	if (connect == nullptr || (!connected && !connect->RendezvousActionLimiter().Admit(now))) {
		return true;
	}
	if (!m_foreignCallbacksIPv6.TakeAnswer(source, answer->targetId, answer->targetHash, now) ||
		connected) {
		return true;
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("Cross-server answer from %s: source %u at %s; dialling") % PeerAddressText(source) %
			answer->targetId % target);
	// Both sides punch and the requester dials, as over IPv4.
	const NatPunch::VouchedPeer peer = answer->Peer();
	ExpectNatTPeer(answer->targetIPv6, answer->targetUdpPort, &answer->targetHash);
	StartIPv6Punch(
		answer->targetIPv6, answer->targetUdpPort, now, NatPunch::RendezvousPath::NatCallback, peer);
	DialRendezvousPeerIPv6(answer->targetIPv6, answer->targetUdpPort, peer);
	return true;
}
#endif

void CClientUDPSocket::NoteRendezvousDialIn(uint32 ip, uint16 port)
{
	NatPunch::IPv4 source{};
	PokeUInt32(source.data(), ip);
	m_punchSchedules.CancelDialIn(source, port);
}

bool CClientUDPSocket::NoteRendezvousHello(
	uint32 ip, const std::array<std::uint8_t, 16> &peerHash, const CNetworkAddress &streamPeer)
{
	// The peer is connected, so its punches have nothing left to reach.
	NatPunch::IPv4 peer{};
	PokeUInt32(peer.data(), ip);
	m_punchSchedules.CancelPeer(peer, peerHash);
#ifdef AMULE_NAT_IPV6_PUNCH
	// The IPv4 dial of a 0x61 with an IPv6 endpoint brought this stream: no IPv6 dial follows.
	if (theApp->serverconnect != nullptr) {
		theApp->serverconnect->LowIdHolePunchIPv6Fallbacks().CancelPeer(peer, peerHash);
	}
	// A verified hello from the vouched endpoint's own host, or from the requester's own IPv4 the
	// buddy saw, is the link the 0x11 handoffs waited for: every repeat owed to an endpoint vouched
	// for that hash stops. The hello names its own hash, so keying by the hash alone would let any
	// peer claiming a vouched requester's hash stop that requester's handoffs. A native IPv6 stream is
	// QUIC or uTP; an IPv4 one from another address, or one from another host, cancels nothing.
	m_ipv6Handoffs.CancelPeer(peerHash, peer, streamPeer);
#endif
	if (const auto done = m_kadRendezvousRequests.Complete(ip, peerHash, &streamPeer)) {
		if (done->direct) {
			++m_directRequestedStats.connected;
		} else {
			++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.connected;
		}
		return true;
	}
	const uint64 now = ::GetTickCount64();
	// A stream over IPv6, as a dial to the IPv6 endpoint of a 0x61, has no IPv4 to match.
	const std::optional<NatPunch::RendezvousPath> path =
		streamPeer.IsIPv6() ? m_rendezvousOutcomes.TakeSuccessByHash(peerHash, now)
				    : m_rendezvousOutcomes.TakeSuccess(ip, peerHash, now);
	if (!path) {
		return false;
	}
	switch (*path) {
	case NatPunch::RendezvousPath::ServerPunch:
		theStats::AddServerHolePunchSuccess();
		break;
	case NatPunch::RendezvousPath::NatCallback:
		theStats::AddNatCallbackSuccess();
		break;
	case NatPunch::RendezvousPath::KadBuddy:
		++theApp->clientlist->GetBuddyStats().own.rendezvous.connected;
		break;
	case NatPunch::RendezvousPath::KadRequester:
		// Ended by m_kadRendezvousRequests.Complete() above; never noted as an outcome.
		break;
	case NatPunch::RendezvousPath::DirectUdp:
		++m_directServedStats.connected;
		break;
	}
	return true;
}

NatCallback::ERequestSend CClientUDPSocket::SendNatCallbackRequest(const NatCallback::CallbackFailureKey &key)
{
	using NatCallback::ERequestSend;
	if (theApp->serverconnect == nullptr || !Ok()) {
		return ERequestSend::NotSent;
	}
	CServer *server = theApp->serverconnect->GetCurrentServer();
	if (server == nullptr) {
		return ERequestSend::NotSent;
	}
	CServer *serverListEntry =
		theApp->serverlist->GetServerByAddress(server->GetAddress(), server->GetPort());
	if (serverListEntry == nullptr) {
		return ERequestSend::NotSent;
	}
	const NatCallback::CallbackRequestFacts facts{ theApp->serverconnect->GetClientID(),
		key.requesterId,
		server->GetIP() == key.serverIp && server->GetPort() == key.serverPort,
		server->IsNatCallbackActive(),
		thePrefs::IsServerCryptLayerUDPEnabled(),
		serverListEntry->GetServerKeyUDP(),
		serverListEntry->SupportsObfuscationUDP(),
		AwaitsFirstServerStatus(serverListEntry->IsUDPStatusKnown(),
			serverListEntry->GetLastPingedTime(),
			serverListEntry->GetRealLastPingedTime(),
			time(nullptr)) };
	if (!NatCallback::ShouldRequestNatCallback(facts)) {
		if (!NatCallback::NatCallbackAwaitsServerKey(facts)) {
			return ERequestSend::NotSent;
		}
		theApp->serverlist->RecoverServerKeyUDP(serverListEntry);
		return ERequestSend::AwaitsServerKey;
	}
	// A reverse may take the slots our own requests leave free.
	if (!theApp->serverconnect->NatCallbackRequestPacer().TryTake(::GetTickCount64())) {
		return ERequestSend::Paced;
	}
	const NatCallback::CallbackRequest request{ key.requesterId, theApp->serverconnect->GetClientID() };
	const auto payload = NatCallback::BuildCallbackRequest(request);
	CMemFile data(payload.data(), payload.size());
	CPacket *packet = new CPacket(data, OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST);
	AddDebugLogLineN(logClientUDP,
		CFormat("Client UDP socket: reverse OP_NAT_CALLBACKREQUEST for requester %u") %
			key.requesterId);
	theStats::AddUpOverheadOther(SendServerWayObfuscated(packet,
		server->GetIP(),
		serverListEntry->GetObfuscationPortUDP(),
		serverListEntry->GetServerKeyUDP()));
	return ERequestSend::Sent;
}

void CClientUDPSocket::SendReverseNatCallback(const NatCallback::CallbackFailureKey &key)
{
	const NatCallback::ERequestSend sent = SendNatCallbackRequest(key);
	if (sent == NatCallback::ERequestSend::Paced) {
		m_natCallbackRendezvous.OweReverse(key);
	} else if (sent == NatCallback::ERequestSend::AwaitsServerKey) {
		m_natCallbackRendezvous.OweReverse(
			key, ::GetTickCount64() + NatCallback::CCallbackRendezvous::ServerKeyCheckMs);
	} else {
		m_natCallbackRendezvous.SettleReverse(key);
	}
}

void CClientUDPSocket::TickNatCallbackRendezvous()
{
	// An owed reverse goes with the next free slot. The pacer is asked first, so one it holds back
	// looks no server up.
	CServerConnect *connect = theApp->serverconnect;
	const std::uint64_t now = ::GetTickCount64();
	for (const NatCallback::CallbackFailureKey &key : m_natCallbackRendezvous.OwedReverses(now)) {
		if (connect == nullptr || !connect->NatCallbackRequestPacer().Ready(now)) {
			break;
		}
		SendReverseNatCallback(key);
	}
	const auto scheduled = [this](uint32 ip, uint16 udpPort) {
		NatPunch::IPv4 peerIP{};
		PokeUInt32(peerIP.data(), ip);
		return m_punchSchedules.Runs(peerIP, udpPort);
	};
	for (const NatCallback::CallbackRendezvousAction &action :
		m_natCallbackRendezvous.Tick(::GetTickCount64(), scheduled)) {
		if (Ok()) {
			SendHolePunch(action.ip, action.udpPort, action.cryptHash);
		}
	}
}

void CClientUDPSocket::HandleForwardedCallback(const NatCallback::ForwardedCallback &callback)
{
	CServerConnect *connect = theApp->serverconnect;
	const CServer *server = connect != nullptr ? connect->GetCurrentServer() : nullptr;
	if (server != nullptr &&
		NatServerHolePunch::ShouldAnswerWakeWithKeepalive(NatServerHolePunch::EWakeChannel::Tcp,
			connect->IsWakeKeepaliveActive(),
			callback.requesterId,
			server->SupportsLowIdHolePunch())) {
		AnswerWakeWithKeepalive(callback);
	} else {
		DialNatCallbackPeer(callback);
	}
}

bool CClientUDPSocket::AnswerWakeWithKeepalive(const NatCallback::ForwardedCallback &callback)
{
	CServerConnect *connect = theApp->serverconnect;
	CServer *server = connect->GetCurrentServer();
	if (server == nullptr ||
		!NatCallback::ShouldDialForwardedCallback(callback, server->IsNatCallbackActive()) ||
		!CanPunchRendezvous(callback.seenIp)) {
		return false;
	}
	// A wake already waiting for this requester's 0x61 gets its 0x9F burst again, since the 0x9F is
	// what releases the 0x61, but no second punch: that would spend the action budget the other
	// rendezvous share.
	if (connect->PendingWakes().Contains(callback.requesterId)) {
		connect->StartWakeKeepalives();
		return true;
	}
	const std::uint64_t now = ::GetTickCount64();
	if (!connect->RendezvousActionLimiter().Admit(now)) {
		return false;
	}
	const NatCallback::CallbackDialTarget target = NatCallback::BuildCallbackDialTarget(callback);
	ExpectNatTPeer(target.ip, target.udpPort, callback.hasObfuscation ? &callback.userHash : nullptr);
	// Punch now and refresh our port; the dial waits for the 0x61's role, as on any wake-keepalive
	// server, and no reverse callback is needed when the 0x61 gives both sides the endpoints.
	connect->PendingWakes().Add(callback.requesterId, callback, now);
	if (callback.requesterId == 0) {
		// A cross-server requester dials us and no 0x61 follows: its hello is this rendezvous's
		// success.
		NoteRendezvousAttempt(NatPunch::RendezvousPath::NatCallback, target.ip, nullptr);
	}
	connect->StartWakeKeepalives();
	NatPunch::IPv4 targetIP{};
	PokeUInt32(targetIP.data(), target.ip);
	if (StartPunchSchedule(
		    targetIP, target.udpPort, now, NatPunch::RendezvousPath::ServerPunch, callback.Peer())) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Wake keepalive for requester %u: OP_HOLEPUNCH every 100 ms, then the port "
				"sweep, to %s") %
				callback.requesterId % Uint32_16toStringIP_Port(target.ip, target.udpPort));
	}
	return true;
}

bool CClientUDPSocket::DialNatCallbackPeer(const NatCallback::ForwardedCallback &callback)
{
	CServerConnect *connect = theApp->serverconnect;
	CServer *server = connect != nullptr ? connect->GetCurrentServer() : nullptr;
	if (server == nullptr || !connect->IsConnected()) {
		return false;
	}
	if (!NatCallback::ShouldDialForwardedCallback(callback, server->IsNatCallbackActive()) ||
		!CanDialRendezvous(callback.seenIp)) {
		return false;
	}

	// The forwarded endpoint is a route hint, not an identity; OP_HELLO supplies the peer ID.
	const NatCallback::CallbackDialTarget target = NatCallback::BuildCallbackDialTarget(callback);
	const NatCallback::CallbackFailureKey failureKey{
		server->GetIP(), server->GetPort(), callback.requesterId, target.ip, target.udpPort
	};
	const NatCallback::EForwardedCallbackAction action = NatCallback::ChooseForwardedCallbackAction(
		m_natCallbackRendezvous.IsActive(failureKey), IsNatCallbackCoolingDown(failureKey));
	const std::uint64_t now = ::GetTickCount64();
	// Only a dial spends the shared budget. A repeat starts no punch and no dial: it sends our 0xA6
	// again, which the request pacer limits, and its rendezvous spent an action on its dial.
	if (action == NatCallback::EForwardedCallbackAction::Ignore ||
		m_natCallbackDuplicates.Seen(failureKey, now) ||
		(action == NatCallback::EForwardedCallbackAction::Dial &&
			!connect->RendezvousActionLimiter().Admit(now))) {
		return false;
	}
	m_natCallbackDuplicates.Record(failureKey, now);
	ExpectNatTPeer(target.ip, target.udpPort, callback.hasObfuscation ? &callback.userHash : nullptr);
	if (action == NatCallback::EForwardedCallbackAction::RepeatReverse) {
		RepeatReverseNatCallback(failureKey);
		return false;
	}
	// Punched before the dial, as on the other paths. This replaces the schedule of a wake that no
	// 0x61 answered, so the two never run for one peer. Its admitted sweep carries over: it ran
	// before the requester had our endpoint, which this dial's reverse brings.
	NatPunch::IPv4 targetIP{};
	PokeUInt32(targetIP.data(), target.ip);
	StartPunchSchedule(targetIP,
		target.udpPort,
		::GetTickCount64(),
		NatPunch::RendezvousPath::NatCallback,
		callback.Peer(),
		{},
		m_punchSchedules.TransferableSweep(targetIP, target.udpPort));

	CUpDownClient *client = new CUpDownClient(
		0, target.provisionalUserId, server->GetIP(), server->GetPort(), nullptr, true, false);
	client->SetUserAddress(CNetworkAddress::FromIPv4NetworkOrder(target.ip));
	// Only the 27-byte forward carries a hash; a shorter one leaves the client HasValidHash()
	// false, same as before, so CAPS/QUIC stay gated on an actually-known identity.
	if (callback.hasObfuscation) {
		SetVouchedIdentity(*client, callback.userHash, callback.obfuscationSettings);
	}
	theApp->clientlist->AddClient(client);
	CClientRef ref{ client CLIENT_DEBUGSTRING("NAT callback dial") };
	client->SetUDPPort(target.udpPort);
	client->MarkRendezvousDial();
	const bool ownRequest = m_requestedCallbackTargets.Take(callback.requesterId, ::GetTickCount64());
	client->MarkNatCallbackDial(failureKey, ownRequest);
	if (!ownRequest) {
		client->NoteCallbackAnswer(EConnectionOpener::AnswerNatCallback);
	}
	// A reverse callback for our own request still records the rendezvous, for its success, but
	// the request already counted the attempt.
	NoteRendezvousAttempt(NatPunch::RendezvousPath::NatCallback,
		target.ip,
		callback.hasObfuscation ? &callback.userHash : nullptr,
		!ownRequest);
	const bool started = NatCallback::RunCallbackDialApplication(
		failureKey,
		[client]() { return client->TryNatTDial(); },
		[this](const NatCallback::CallbackFailureKey &key) { RecordNatCallbackFailure(key); },
		[this, &failureKey, &target, &callback](std::uint32_t) {
			// The requester's dial is now the only one. The rendezvous keeps our mapping open for
			// it, owes a reverse that is held back, and sends it again on a copy.
			m_natCallbackRendezvous.Start(failureKey,
				target.ip,
				target.udpPort,
				::GetTickCount64(),
				callback.Peer().CryptHash());
			SendReverseNatCallback(failureKey);
		},
		[&ref]() { DeleteTemporaryClient(ref); },
		ownRequest);
	if (started) {
		m_natCallbackRendezvous.Start(failureKey,
			target.ip,
			target.udpPort,
			::GetTickCount64(),
			callback.Peer().CryptHash());
		// After the dial, so our NAT already maps towards the requester when the server hands
		// it our endpoint. Our first dial rarely gets through a NAT, so waiting gains nothing.
		if (NatCallback::ShouldRequestReverseCallback(callback.requesterId, ownRequest)) {
			SendReverseNatCallback(failureKey);
		}
	}
	return started;
}

void CClientUDPSocket::RepeatReverseNatCallback(const NatCallback::CallbackFailureKey &key)
{
	const bool ownRequest = m_requestedCallbackTargets.Take(key.requesterId, ::GetTickCount64());
	if (!NatCallback::ShouldRequestReverseCallback(key.requesterId, ownRequest)) {
		return;
	}
	AddDebugLogLineN(logClientUDP,
		CFormat("NAT callback forward from requester %u while our rendezvous with it runs: no second "
			"dial, the reverse goes again") %
			key.requesterId);
	SendReverseNatCallback(key);
}

void CClientUDPSocket::HandleHolePunch(uint32 host, uint16 port)
{
	NatPunch::IPv4 source{};
	PokeUInt32(source.data(), host);
	// A punch from the peer is what its schedule was for, whatever path started it.
	m_punchSchedules.Cancel(source, port);
	// A Kad rendezvous we asked for needs no server: the target's punch is the dial's cue.
	NatRendezvous::SKadRendezvousPunch punch;
	const auto target = m_kadRendezvousRequests.TakePunch(host, port, ::GetTickCount64(), &punch);
	// Counted on the attempt's first punch, even when a fallback already dialled that endpoint.
	if (punch.first) {
		if (punch.direct) {
			++m_directRequestedStats.punched;
		} else {
			++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.punched;
		}
	}
	if (target) {
		AddDebugLogLineN(logClientUDP,
			"OP_HOLEPUNCH from " + Uint32_16toStringIP_Port(host, port) +
				" answers our rendezvous; dialling");
		DialKadRendezvousTarget(*target, host, port);
		return;
	}
	// An endpoint is expected only after a server's 0x61, or its answer to our own cross-server
	// request, for which we need no session with a server of our own.
	CServerConnect *connect = theApp->serverconnect;
	if (connect == nullptr || thePrefs::GetEffectiveUDPPort() == 0 || !IsRendezvousPeerAllowed(host)) {
		return;
	}
	const std::uint64_t now = ::GetTickCount64();
	const NatServerHolePunch::PunchAction action =
		connect->LowIdHolePunchExpectedEndpoints().Take(source, port, now);
	if (action.kind == NatServerHolePunch::PunchAction::DialNow) {
		if (connect->RendezvousActionLimiter().Admit(now)) {
			AddDebugLogLineN(logClientUDP,
				CFormat("OP_HOLEPUNCH from %s; dialling its observed UDP port") %
					Uint32_16toStringIP_Port(host, port));
			// OP_HOLEPUNCH carries no user hash; the 0x61 that announced this endpoint does.
			DialRendezvousPeer(host, action.tcpPort, port, action.peer);
		}
	} else if (action.kind == NatServerHolePunch::PunchAction::DialLater) {
		connect->LowIdHolePunchDialBacks().Schedule(source, action.tcpPort, port, now, action.peer);
	}
}
#endif

void CClientUDPSocket::ProcessReaskPacket(
	uint8_t *packet, int16 size, int8 opcode, const CNetworkAddress &source, uint16 port)
{
	switch (opcode) {
	case OP_REASKFILEPING: {
		AddDebugLogLineN(logClientUDP, "Client UDP socket: OP_REASKFILEPING");
		theStats::AddDownOverheadFileRequest(size);

		// A reask always carries the 16-byte file hash. Log a shorter datagram here
		// rather than through the reader's end-of-buffer exception.
		if (size < 16) {
			AddDebugLogLineN(logClientUDP,
				CFormat("Client UDP socket: rejected short OP_REASKFILEPING (%u bytes) from "
					"%s:%u") %
					static_cast<unsigned>(size) % PeerAddressText(source) %
					static_cast<unsigned>(port));
			break;
		}

		CMemFile data_in(packet, size);
		CMD4Hash reqfilehash = data_in.ReadHash();
		CKnownFile *reqfile = theApp->sharedfiles->GetFileByID(reqfilehash);
		bool bSenderMultipleIpUnknown = false;
		CUpDownClient *sender = theApp->uploadqueue->GetWaitingClientByIP_UDP(
			source, port, true, &bSenderMultipleIpUnknown);

		if (!reqfile) {
			CPacket *response = new CPacket(OP_FILENOTFOUND, 0, OP_EMULEPROT);
			theStats::AddUpOverheadFileRequest(response->GetPacketSize());
			if (sender) {
				// "Require obfuscation" holds for the reply: it is refused, not sent plain.
				(void)TrySendClientPacket(response,
					source,
					port,
					sender->WantsStreamObfuscation() ? sender->GetUserHash().GetHash()
									 : nullptr,
					thePrefs::IsClientCryptLayerRequired());
			} else {
				SendPacket(response, source, port, false, nullptr, false, 0);
			}

			break;
		}

		if (sender) {
			const uint8 *replyKey =
				sender->WantsStreamObfuscation() ? sender->GetUserHash().GetHash() : nullptr;
			// A reask we cannot answer is not scored: the peer asks over TCP for want of an
			// answer, and that ask is scored, counted and recorded instead. Scoring both would
			// push a peer that only follows the protocol towards a ban.
			if (!CanSendClientPacket(source, replyKey, thePrefs::IsClientCryptLayerRequired())) {
				AddDebugLogLineN(logClientUDP,
					CFormat("Client UDP socket: OP_REASKFILEPING from %s left alone: its "
						"answer cannot be obfuscated") %
						AddressWithPort(PeerAddressText(source), port));
				break;
			}
			sender->CheckForAggressive();
			if (sender->IsBanned()) {
				// CheckForAggressive can call Ban() on score >= 10. Mirror the TCP
				// file-request path at ClientTCPSocket.cpp:539 and short-circuit,
				// so a freshly banned client cannot keep the seeder processing UDP
				// file-info packets.
				break;
			}

			// Make sure we are still thinking about the same file
			if (reqfilehash == sender->GetUploadFileID()) {
				sender->AddAskedCount();
				sender->SetUDPPort(port);
				sender->SetLastUpRequest();

				if (sender->GetUDPVersion() > 3) {
					sender->ProcessExtendedInfo(&data_in, reqfile);
				} else if (sender->GetUDPVersion() > 2) {
					// Legacy reask layout is file hash (16) + complete-source count (2).
					if (size < 18) {
						AddDebugLogLineN(logClientUDP,
							CFormat("Client UDP socket: rejected short "
								"OP_REASKFILEPING source count (%u bytes) "
								"from %s:%u") %
								static_cast<unsigned>(size) %
								PeerAddressText(source) %
								static_cast<unsigned>(port));
						break;
					}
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
				AddDebugLogLineN(logClientUDP,
					"Client UDP socket: OP_REASKACK to " + sender->GetFullIP());
				// "Require obfuscation" holds for the reply: it is refused, not sent plain.
				(void)TrySendClientPacket(response,
					source,
					port,
					replyKey,
					thePrefs::IsClientCryptLayerRequired());
			} else {
				AddDebugLogLineN(logClientUDP,
					"Client UDP socket; ReaskFilePing; reqfile does not match");
			}
		} else {
			if (!bSenderMultipleIpUnknown) {
				if ((theStats::GetWaitingUserCount() + 50) > thePrefs::GetQueueSize()) {
					CPacket *response = new CPacket(OP_QUEUEFULL, 0, OP_EMULEPROT);
					theStats::AddUpOverheadFileRequest(response->GetPacketSize());
					SendPacket(response,
						source,
						port,
						false,
						nullptr,
						false,
						0); // we cannot answer this one encrypted since we dont know
						    // this client
				}
			} else {
				AddDebugLogLineN(logClientUDP,
					CFormat("UDP Packet received - multiple clients with the same IP but "
						"different UDP port found. Possible UDP Portmapping problem, "
						"enforcing TCP connection. IP: %s, Port: %u") %
						PeerAddressText(source) % port);
			}
		}
		break;
	}
	case OP_QUEUEFULL: {
		AddDebugLogLineN(logClientUDP, "Client UDP socket: OP_QUEUEFULL");
		theStats::AddDownOverheadOther(size);
		CUpDownClient *sender = theApp->downloadqueue->GetDownloadClientByIP_UDP(source, port, true);
		if (sender && !sender->UDPReaskQueueFull()) {
			AddDebugLogLineN(logClientUDP,
				"Client UDP socket: OP_QUEUEFULL though we are queued: the TCP ask follows");
		}
		break;
	}
	case OP_REASKACK: {
		theStats::AddDownOverheadFileRequest(size);
		CUpDownClient *sender = theApp->downloadqueue->GetDownloadClientByIP_UDP(source, port, true);
		if (sender) {
			CMemFile data_in(packet, size);
			if (sender->GetUDPVersion() > 3) {
				sender->ProcessFileStatus(true, &data_in, sender->GetRequestFile());
			}
			if (data_in.GetAvailable() < 2) {
				AddDebugLogLineN(logClientUDP,
					CFormat("Client UDP socket: rejected OP_REASKACK without queue rank "
						"from %s:%u") %
						PeerAddressText(source) % static_cast<unsigned>(port));
				break;
			}
			uint16 nRank = data_in.ReadUInt16();
			AddDebugLogLineN(logClientUDP,
				CFormat("Client UDP socket: OP_REASKACK from %s, queue rank %u") %
					AddressWithPort(PeerAddressText(source), port) % nRank);
			sender->SetRemoteQueueFull(false);
			sender->UDPReaskACK(nRank);
			// UDP cannot carry the hashset request.
			if (sender->GetRequestFile() && sender->GetRequestFile()->IsHashSetNeeded()) {
				sender->AskAgainSoon();
			}
		}
		break;
	}
	case OP_FILENOTFOUND: {
		AddDebugLogLineN(logClientUDP, "Client UDP socket: OP_FILENOTFOUND");
		theStats::AddDownOverheadFileRequest(size);
		// The rendezvous check below is about the source at exactly this endpoint.
		CUpDownClient *sender = theApp->downloadqueue->GetDownloadClientByIP_UDP(source, port, false);
#ifdef AMULE_NAT_TRAVERSAL
		// A target that read our 0xA0 as a reask for a zero file hash does not speak the
		// rendezvous. The source is not dead: leave it, and never ask it this way again. A known
		// source at exactly this endpoint is the target only with the attempt's hash: a target
		// that connected before keeps its address. Any other one answers its own reask.
		// The relayed rendezvous is an IPv4 path: an IPv6 source skips it.
		if (source.IsIPv4()) {
			const uint32 host = source.ToIPv4NetworkOrderOrZero();
			std::optional<NatRendezvous::KadRendezvousHash> senderHash;
			if (sender != nullptr) {
				senderHash.emplace();
				std::copy_n(sender->GetUserHash().GetHash(),
					senderHash->size(),
					senderHash->begin());
			}
			if (m_kadRendezvousRequests.NoRendezvous(host, port, senderHash)) {
				AddDebugLogLineN(logClientUDP,
					"No rendezvous at " + Uint32_16toStringIP_Port(host, port) +
						": it answered not found");
				++theApp->clientlist->GetBuddyStats().own.requestedRendezvous.noRendezvous;
				break;
			}
		} else {
			AddDebugLogLineN(logClientUDP,
				"Client UDP socket: OP_FILENOTFOUND from IPv6 source " +
					PeerAddressText(source) +
					": the NAT-T rendezvous check is IPv4 only");
		}
#endif
		// A target without the Kad callback extension read our 0xAD as a reask for a zero file
		// hash. The source is not dead.
		if (source.IsIPv4() && m_kadCallbackCryptSent.TakeNotFound(
					       source.ToIPv4NetworkOrderOrZero(), ::GetTickCount64())) {
			AddDebugLogLineN(logClientUDP,
				"Client UDP socket: OP_FILENOTFOUND from " + PeerAddressText(source) +
					" answers our 0xAD; the source stays");
			break;
		}
		if (sender == nullptr) {
			sender = theApp->downloadqueue->GetDownloadClientByIP_UDP(source, port, true);
		}
		if (sender) {
			sender->UDPReaskFNF(); // may delete 'sender'!
			sender = NULL;
		}
		break;
	}
	default:
		break;
	}
}

void CClientUDPSocket::ProcessIPv6Packet(uint8_t *packet,
	int16 size,
	int8 opcode,
	const CNetworkAddress &source,
	uint16 port,
	[[maybe_unused]] bool obfuscated)
{
#ifdef AMULE_NAT_IPV6_PUNCH
	// Only the endpoint a rendezvous expects, and it needs no dial from us yet: its punch ends our
	// burst to it. A handoff we owe it goes now, since its firewall may have dropped the ones before;
	// the repeats go on until its hello.
	const auto opcodeByte = static_cast<uint8_t>(opcode);
	const auto frameSize = static_cast<std::size_t>(size);
	const auto expected = [&] { return IsExpectedNatTPeer(source, port); };
	if (NatPunch::AdmitsIPv6HolePunch(opcodeByte, frameSize, expected)) {
		theStats::AddDownOverheadOther(size);
		m_ipv6Punches.Cancel(source, port);
		AddDebugLogLineN(logClientUDP,
			"OP_HOLEPUNCH from " + AddressWithPort(source.ToWxString(), port) +
				": the expected IPv6 endpoint answered; its punches stop");
		const uint64 now = ::GetTickCount64();
		if (m_ipv6Handoffs.Hurry(source, port, now)) {
			SendDuePunches(now);
		}
		return;
	}
#endif
	switch (opcode) {
	case OP_REASKFILEPING:
	case OP_QUEUEFULL:
	case OP_REASKACK:
	case OP_FILENOTFOUND:
		// Found by CNetworkAddress and answered through the CNetworkAddress send path, so an IPv6
		// peer can never match a client whose IPv4 is 0: the IPv4 handling, not a copy of it.
		ProcessReaskPacket(packet, size, opcode, source, port);
		break;
	default:
#ifdef AMULE_NAT_IPV6_PUNCH
		// OP_NATT_SOURCE_ECHO, OP_NATT_ENDPOINT_HINT, OP_REASKCALLBACKUDP and OP_DIRECTCALLBACKREQ
		// among them, all keyed or answered by a 32-bit address, and an OP_HOLEPUNCH that is not
		// empty or comes from an endpoint no rendezvous expects.
#else
		// OP_NATT_SOURCE_ECHO, OP_HOLEPUNCH, OP_NATT_ENDPOINT_HINT, OP_REASKCALLBACKUDP and
		// OP_DIRECTCALLBACKREQ among them: all keyed or answered by a 32-bit address.
#endif
		theStats::AddDownOverheadOther(size);
		AddDebugLogLineN(logClientUDP,
			CFormat("Client UDP socket: rejected opcode 0x%02x from IPv6 source %s:%u: NAT-T, "
#ifdef AMULE_NAT_IPV6_PUNCH
				"relay and callback opcodes are IPv4 only, and an OP_HOLEPUNCH needs an "
				"empty frame from an expected endpoint") %
#else
				"relay and callback opcodes are IPv4 only") %
#endif
				static_cast<unsigned>(static_cast<uint8_t>(opcode)) %
				wxString(source.ToString()) % static_cast<unsigned>(port));
		break;
	}
}

void CClientUDPSocket::ProcessPacket(
	uint8_t *packet, int16 size, int8 opcode, uint32 host, uint16 port, [[maybe_unused]] bool obfuscated)
{
	switch (opcode) {
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	case OP_NATT_SOURCE_ECHO:
		theStats::AddDownOverheadOther(size);
		HandleSourceEcho(packet, size, host, port, obfuscated);
		break;
#endif
#ifdef AMULE_NAT_TRAVERSAL
	case OP_HOLEPUNCH:
		theStats::AddDownOverheadOther(size);
		if (size == 0) {
			HandleHolePunch(host, port);
		}
		break;
	case OP_NATT_ENDPOINT_HINT:
		theStats::AddDownOverheadOther(size);
		HandleEndpointHint(host, port, packet, size);
		break;
#endif
	case OP_REASKCALLBACKUDP: {
		AddDebugLogLineN(logClientUDP, "Client UDP socket; OP_REASKCALLBACKUDP");
		theStats::AddDownOverheadOther(size);
		Kademlia::CBuddyRelayCounts &relays = theApp->clientlist->GetBuddyStats().serving.relays;
		// It is relayed whole and its source can be forged, so nothing larger than a reask can be
		// is relayed.
		if (size < 17 || static_cast<std::size_t>(size) > Kademlia::MaxReaskRelaySize) {
			++relays.reasksMalformed;
			break;
		}
		// A rendezvous we do not forward gets OP_NATT_FRAME_FAILED, so its requester stops waiting.
		const auto rendezvous = NatRendezvous::ParseRendezvousEnvelope(packet, size);
		CUpDownClient *buddy = theApp->clientlist->FindServedBuddy(packet);
		if (buddy == nullptr || buddy->GetSocket() == nullptr) {
			if (buddy == nullptr) {
				theApp->clientlist->RecordBuddyRelayDrop(false, packet);
			}
			if (rendezvous) {
				SendRendezvousFailure(
					host, port, *rendezvous, NatRendezvous::ENatTFailure::UnknownTarget);
			}
			break;
		}
		CMemFile mem_packet;
		std::optional<NatRendezvous::EndpointHint> hint;
		std::optional<NatRendezvous::UserHash> requesterCryptHash;
		NatRendezvous::HintReader hintReader;
		if (size > NatRendezvous::kRendezvousPrefixSize &&
			packet[NatRendezvous::kRendezvousPrefixSize] == NatRendezvous::OP_RENDEZVOUS &&
			std::all_of(packet + NatRendezvous::kHashSize,
				packet + NatRendezvous::kRendezvousPrefixSize,
				[](uint8 byte) { return byte == 0; })) {
			// A rendezvous is checked and rebuilt: only elements of an unknown type go as
			// received.
			if (!rendezvous) {
				++relays.reasksMalformed;
				break;
			}
			if (!Kademlia::ForwardsRendezvous(buddy->GetServedBuddyOptions(),
				    NatRendezvous::RequesterTransports(rendezvous->request))) {
				++relays.rendezvousNoSharedTransport;
				SendRendezvousFailure(host,
					port,
					*rendezvous,
					NatRendezvous::ENatTFailure::NoSharedTransport);
				break;
			}
			const std::vector<std::uint8_t> body = NatRendezvous::BuildForwardedRendezvous(
				rendezvous->request, NatRendezvous::UnknownExtensionElements(packet, size));
			mem_packet.WriteUInt32(host);
			mem_packet.WriteUInt16(port);
			mem_packet.Write(body.data(), body.size());
			// A hint names where the served node is: only for a requester we may punch.
			if ((rendezvous->request.connectOptions & NatRendezvous::kEndpointHintBit) != 0 &&
				rendezvous->request.fileHash && IsRendezvousPeerAllowed(host)) {
				NatRendezvous::UserHash target;
				std::copy_n(buddy->GetUserHash().GetHash(), target.size(), target.begin());
				const uint32 servedIP = buddy->GetIP();
				hint = NatRendezvous::MakeServedEndpointHint(target,
					rendezvous->servingBuddyId,
					*rendezvous->request.fileHash,
					servedIP,
					IsHintableServedIP(servedIP, thePrefs::FilterLanIPs()),
					buddy->GetServedUdpPort(),
					buddy->GetKadPort(),
					buddy->GetCryptOptions(),
					buddy->GetServedBuddyOptions());
				hintReader = NatRendezvous::HintReaderOf(rendezvous->request);
				if (hint) {
					hint->block =
						NatRendezvous::HintBlock(buddy->GetServedBlock(), hintReader);
				}
				requesterCryptHash = ClientCryptHash(rendezvous->request.requesterHash,
					rendezvous->request.connectOptions);
			}
		} else {
			/* The packet starts with a 16-byte key for the buddy. It is currently
			   unused, so the transformation discards the first 10 bytes below and
			   overwrites the other 6 with ip/port. */
			mem_packet.Write(packet + 10, size - 10);
			// Change the ip and port while leaving the rest untouched
			mem_packet.Seek(0, wxFromStart);
			mem_packet.WriteUInt32(host);
			mem_packet.WriteUInt16(port);
		}
		CPacket *response = new CPacket(mem_packet, OP_EMULEPROT, OP_REASKCALLBACKTCP);
		const uint32 responseSize = response->GetPacketSize();
		if (!theApp->clientlist->HasBuddyRelayBudget(buddy, responseSize)) {
			delete response;
			++relays.reasksOverBudget;
			if (rendezvous) {
				SendRendezvousFailure(
					host, port, *rendezvous, NatRendezvous::ENatTFailure::Refused);
			}
			break;
		}
		AddDebugLogLineN(logClientUDP, "Client UDP socket: send OP_REASKCALLBACKTCP");
		theStats::AddUpOverheadFileRequest(responseSize);
		buddy->GetSocket()->SendPacket(response);
		theApp->clientlist->RecordBuddyRelay(buddy, false, responseSize);
		if (hint) {
			// One punch with it, as eMuleQt's buddy sends.
			SendEndpointHint(host, port, *hint, requesterCryptHash);
			SendHolePunch(host, port, requesterCryptHash);
			m_sentEndpointHints.Record(
				host, port, *hint, ::GetTickCount64(), requesterCryptHash, hintReader);
		}
		break;
	}
	case OP_REASKFILEPING:
	case OP_QUEUEFULL:
	case OP_REASKACK:
	case OP_FILENOTFOUND:
		// The same handling as an IPv6 source gets, with the IPv4 peer as a CNetworkAddress.
		ProcessReaskPacket(
			packet, size, opcode, CNetworkAddress::FromIPv4NetworkOrderOrAbsent(host), port);
		break;
	case OP_DIRECTCALLBACKREQ: {
		AddDebugLogLineN(logClientUDP, "Client UDP socket: OP_DIRECTCALLBACKREQ");
		theStats::AddDownOverheadOther(size);
		if (!theApp->clientlist->AllowCallbackRequest(host)) {
			AddDebugLogLineN(logClientUDP,
				"Ignored DirectCallback Request because this IP (" + Uint32toStringIP(host) +
					") has sent too many requests within a short time");
			break;
		}
		// do we accept callbackrequests at all?
		const bool firewalled =
			Kademlia::CKademlia::IsRunning() && Kademlia::CKademlia::IsFirewalled();
		if (firewalled) {
			theApp->clientlist->AddTrackCallbackRequests(host);
			// Short requests consume the same per-address cooldown as parser failures.
			// Layout is TCP port (2) + user hash (16) + connect options (1).
			if (size < 19) {
				AddDebugLogLineN(logClientUDP,
					CFormat("Client UDP socket: rejected short "
						"OP_DIRECTCALLBACKREQ (%u bytes) from %s:%u") %
						static_cast<unsigned>(size) % Uint32toStringIP(host) %
						static_cast<unsigned>(port));
				break;
			}
			CMemFile data(packet, size);
			uint16_t remoteTCPPort = data.ReadUInt16();
			CMD4Hash userHash(data.ReadHash());
			uint8_t connectOptions = data.ReadUInt8();
			// A NAT-T bit we serve asks for a punch, not a TCP dial-back; otherwise the request
			// is handled as it always was.
			const DirectNatT::SDirectCallbackDecision direct =
				DirectNatT::DecideDirectCallback(connectOptions, ServedNatTTransports());
			DirectNatT::NoteDecision(m_directServedStats, direct);
			if (direct.outcome == DirectNatT::EDirectCallback::DirectNatT) {
				HandleDirectNatTCallback(host,
					port,
					userHash.GetHash(),
					connectOptions,
					direct.sharedTransports);
				break;
			}
			CUpDownClient *requester = NULL;
			CClientList::SourceList clients = theApp->clientlist->GetClientsByHash(userHash);
			for (CClientList::SourceList::iterator it = clients.begin(); it != clients.end();
				++it) {
				if ((host == 0 || it->GetIP() == host) &&
					(remoteTCPPort == 0 || it->GetUserPort() == remoteTCPPort)) {
					requester = it->GetClient();
					break;
				}
			}
			if (requester == NULL) {
				requester = new CUpDownClient(
					remoteTCPPort, HybridIDOfIPv4(host), 0, 0, nullptr, false, true);
				requester->SetUserHash(CMD4Hash(userHash));
				theApp->clientlist->AddClient(requester);
			}
			requester->SetConnectOptions(connectOptions, true, false);
			requester->SetDirectUDPCallbackSupport(false);
			requester->SetIP(host);
			requester->SetUserPort(remoteTCPPort);
			AddDebugLogLineN(logClientUDP,
				"Accepting incoming DirectCallback Request from " + Uint32toStringIP(host));
			requester->NoteCallbackAnswer(EConnectionOpener::AnswerDirectCallback);
			requester->TryToConnect();
		} else {
			AddDebugLogLineN(logClientUDP,
				"Ignored DirectCallback Request because we do not accept Direct Callbacks at "
				"all (" +
					Uint32toStringIP(host) + ")");
		}
		break;
	}
	default:
		theStats::AddDownOverheadOther(size);
	}
}
// File_checked_for_headers
