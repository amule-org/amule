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

#include <wx/wx.h>
#include <algorithm>

#include "MuleUDPSocket.h" // Interface declarations

#include <protocol/ed2k/Constants.h>

#include "amule.h"                  // Needed for theApp
#include "GetTickCount.h"           // Needed for GetTickCount64()
#include "Packet.h"                 // Needed for CPacket
#include <common/StringFunctions.h> // Needed for unicode2char
#include "Proxy.h"                  // Needed for CDatagramSocketProxy
#include "Logger.h"                 // Needed for AddDebugLogLine{C,N}
#include "UploadBandwidthThrottler.h"
#include "EncryptedDatagramSocket.h"
#include "OtherFunctions.h"
#include "kademlia/kademlia/Prefs.h"
#include "ClientList.h"
#include "PeerAddressing.h"
#include "Preferences.h"
#include "UdpObfuscationPolicy.h"
#include "UdpThrottleCharge.h"

namespace
{
//! Our IPv6 a datagram is keyed on and pinned to, from the socket layer's snapshots.
CNetworkAddress OwnIPv6Snapshot(bool natT)
{
	return PeerAddressing::OwnIPv6ForDatagram(natT, GetSocketAdvertisedIPv6(), GetSocketLocalIPv6());
}
} // namespace

CMuleUDPSocket::CMuleUDPSocket(const wxString &name,
	int id,
	const amuleIPV4Address &address,
	const CProxyData *ProxyData,
	bool allowIPv6Widening)
: m_busy(false)
, m_name(name)
, m_id(id)
, m_addr(address)
, m_proxy(ProxyData)
, m_allowIPv6Widening(allowIPv6Widening)
, m_socket(NULL)
{
}

CMuleUDPSocket::~CMuleUDPSocket()
{
	theApp->uploadBandwidthThrottler->RemoveFromAllQueues(this);

	wxMutexLocker lock(m_mutex);
	DestroySocket();
}

void CMuleUDPSocket::CreateSocket()
{
	wxCHECK_RET(!m_socket, "Socket already opened.");

	m_socket =
		new CEncryptedDatagramSocket(m_addr, MULE_SOCKET_NOWAIT, m_proxy, this, m_allowIPv6Widening);
	m_socket->Notify(true);

	if (!m_socket->IsOk()) {
		AddDebugLogErrorC(logMuleUDP, "Failed to create valid " + m_name);
		DestroySocket();
	} else {
		// One template rather than concatenation: translators need to be able to reorder
		// the name and the port. m_name is a construction-time identifier ("Server UDP-
		// Socket"), left untranslated on purpose.
		AddLogLineN(CFormat(_("Created %s at port %u")) % m_name % m_addr.Service());
	}
}

void CMuleUDPSocket::DestroySocket()
{
	if (m_socket) {
		AddDebugLogLineN(logMuleUDP, "Shutting down " + m_name);
		m_socket->Close();
		m_socket->Destroy();
		m_socket = NULL;
	}
}

void CMuleUDPSocket::Open()
{
	wxMutexLocker lock(m_mutex);

	CreateSocket();
}

bool CMuleUDPSocket::Rebind(const amuleIPV4Address &address)
{
	wxMutexLocker lock(m_mutex);

	// Keep the CMuleUDPSocket instance alive: server DNS lookups retain its
	// address as callback data. Prepare the replacement before retiring the
	// current socket.
	amuleIPV4Address bindAddress = address;
	CEncryptedDatagramSocket *replacement = new CEncryptedDatagramSocket(
		bindAddress, MULE_SOCKET_NOWAIT, m_proxy, this, m_allowIPv6Widening);
	replacement->Notify(true);
	if (!replacement->IsOk()) {
		replacement->Close();
		replacement->Destroy();
		return false;
	}

	if (m_socket) {
		m_socket->Close();
		m_socket->Destroy();
	}
	m_addr = address;
	m_socket = replacement;
	return true;
}

bool CMuleUDPSocket::SetBindAddressIfClosed(const amuleIPV4Address &address)
{
	wxMutexLocker lock(m_mutex);
	if (m_socket) {
		return false;
	}
	m_addr = address;
	return true;
}

void CMuleUDPSocket::Close()
{
	wxMutexLocker lock(m_mutex);

	DestroySocket();
}

void CMuleUDPSocket::OnSend(int errorCode)
{
	if (errorCode) {
		return;
	}

	{
		wxMutexLocker lock(m_mutex);
		m_busy = false;
		if (m_queue.empty()) {
			return;
		}
	}

	theApp->uploadBandwidthThrottler->QueueForSendingControlPacket(this);
}

void CMuleUDPSocket::OnReceive(int errorCode)
{
	AddDebugLogLineN(logMuleUDP,
		CFormat("Got UDP callback for read: Error %i Socket state %i") % errorCode % Ok());

	char buffer[UDP_BUFFER_SIZE];
	CNetworkAddress addr;
	uint16 port = 0;
	unsigned length = 0;
	bool error = false;
	int lastError = 0;

	{
		wxMutexLocker lock(m_mutex);

		if (errorCode || (m_socket == NULL) || !m_socket->IsOk()) {
			DestroySocket();
			CreateSocket();

			return;
		}

		length = m_socket->RecvFrom(addr, port, buffer, UDP_BUFFER_SIZE);
		lastError = m_socket->LastError();
		error = lastError != 0;
	}

	// The encrypted/Kad packet handlers still require the legacy IPv4 representation; retain it
	// only at those explicit protocol boundaries. The socket callback carries the full address.
	const uint32 ip = addr.ToIPv4NetworkOrderOrZero();
	const wxString source(addr.ToString());
	if (error) {
		OnReceiveError(lastError, ip, port);
	} else if (length < 2) {
		// 2 bytes (protocol and opcode) is the smallets possible packet.
		AddDebugLogLineN(logMuleUDP, m_name + ": Invalid Packet received");
	} else if (addr.IsAbsent() || addr.IsUnspecified()) {
		// wxFAIL;
		AddDebugLogLineN(logMuleUDP, "Unknown ip receiving a UDP packet! Ignoring: '" + source + "'");
	} else if (!port) {
		// wxFAIL;
		AddDebugLogLineN(logMuleUDP, "Unknown port receiving a UDP packet! Ignoring");
	} else if (theApp->clientlist->IsBannedClient(addr)) {
		AddDebugLogLineN(logMuleUDP, m_name + ": Dropped packet from banned IP " + source);
	} else {
		AddDebugLogLineN(logMuleUDP,
			(m_name + ": Packet received (") << source << ":" << port << "): " << length << "b");
		OnPacketReceived(addr, port, (uint8_t *)buffer, length);
	}
}

void CMuleUDPSocket::OnReceiveError(int errorCode, uint32 WXUNUSED(ip), uint16 WXUNUSED(port))
{
	AddDebugLogLineN(logMuleUDP, (m_name + ": Error while reading: ") << errorCode);
}

bool CMuleUDPSocket::GetIPv4PacketAddress(
	const CNetworkAddress &address, uint32_t &ip, DebugType logType, const wxString &packetKind) const
{
	ip = address.ToIPv4NetworkOrderOrZero();
	if (ip) {
		return true;
	}
	AddDebugLogLineN(
		logType, "Ignoring " + packetKind + " UDP packet from " + wxString(address.ToString()));
	return false;
}

bool CMuleUDPSocket::GetUsableIPv6PacketAddress(
	const CNetworkAddress &address, DebugType logType, const wxString &packetKind) const
{
	if (address.IsIPv6() && !address.IsIPv4Mapped() &&
		PeerAddressing::SupportsEd2kUdpObfuscation(address)) {
		return true;
	}
	AddDebugLogLineN(logType,
		"Ignoring " + packetKind + " UDP packet from " + wxString(address.ToString()) +
			": not a global unicast IPv6 source");
	return false;
}

void CMuleUDPSocket::OnDisconnected(int WXUNUSED(errorCode))
{
	/* Due to bugs in wxWidgets, UDP sockets will sometimes be closed. This is caused by wx
	 * treating zero-length datagrams as EOF, which is only the case for streaming sockets.
	 *
	 * Reported as patch #1885472:
	 * http://sourceforge.net/tracker/index.php?func=detail&aid=1885472&group_id=9863&atid=309863
	 */
	AddDebugLogWarningC(logMuleUDP, m_name + "Socket died, recreating.");
	DestroySocket();
	CreateSocket();
}

void CMuleUDPSocket::SendPacket(CPacket *packet,
	uint32 IP,
	uint16 port,
	bool bEncrypt,
	const uint8 *pachTargetClientHashORKadID,
	bool bKad,
	uint32 nReceiverVerifyKey)
{
	(void)TrySendPacket(
		packet, IP, port, bEncrypt, pachTargetClientHashORKadID, bKad, nReceiverVerifyKey);
}

void CMuleUDPSocket::SendPacket(CPacket *packet,
	const CNetworkAddress &address,
	uint16 port,
	bool bEncrypt,
	const uint8 *pachTargetClientHashORKadID,
	bool bKad,
	uint32 nReceiverVerifyKey)
{
	(void)TrySendPacket(
		packet, address, port, bEncrypt, pachTargetClientHashORKadID, bKad, nReceiverVerifyKey);
}

// The uint32 overloads build the destination as the old uint32 chain read it: an IPv4 in ed2k order,
// zero meaning no destination (QueuePacket() discards it).
bool CMuleUDPSocket::TrySendPacket(CPacket *packet,
	uint32 IP,
	uint16 port,
	bool bEncrypt,
	const uint8 *pachTargetClientHashORKadID,
	bool bKad,
	uint32 nReceiverVerifyKey)
{
	return TrySendPacket(packet,
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(IP),
		port,
		bEncrypt,
		pachTargetClientHashORKadID,
		bKad,
		nReceiverVerifyKey);
}

bool CMuleUDPSocket::TrySendPacket(CPacket *packet,
	const CNetworkAddress &address,
	uint16 port,
	bool bEncrypt,
	const uint8 *pachTargetClientHashORKadID,
	bool bKad,
	uint32 nReceiverVerifyKey,
	bool natT)
{
	return QueuePacket(packet,
		address,
		port,
		bEncrypt,
		pachTargetClientHashORKadID,
		bKad,
		nReceiverVerifyKey,
		false,
		false,
		natT);
}

bool CMuleUDPSocket::DiscardUnobfuscatable(CPacket *packet, const CNetworkAddress &address, uint16 port)
{
	AddDebugLogLineN(logMuleUDP,
		(m_name + ": Packet discarded, it cannot be obfuscated (")
			<< AddressWithPort(address.ToWxString(), port) << "): " << packet->GetPacketSize()
			<< "b");
	delete packet;
	return false;
}

bool CMuleUDPSocket::TrySendClientPacket(
	CPacket *packet, uint32 IP, uint16 port, const uint8 *targetClientHash, bool requireObfuscation)
{
	return TrySendClientPacket(packet,
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(IP),
		port,
		targetClientHash,
		requireObfuscation);
}

bool CMuleUDPSocket::TrySendClientPacket(CPacket *packet,
	const CNetworkAddress &address,
	uint16 port,
	const uint8 *targetClientHash,
	bool requireObfuscation,
	bool natT)
{
	wxCHECK_MSG(packet, false, "Invalid packet.");
	const CNetworkAddress peer = address.Unmapped();
	if (!CanSendClientPacket(peer, targetClientHash, requireObfuscation, natT)) {
		return DiscardUnobfuscatable(packet, peer, port);
	}
	return QueuePacket(packet,
		peer,
		port,
		targetClientHash != nullptr,
		targetClientHash,
		false,
		0,
		requireObfuscation,
		false,
		natT);
}

bool CMuleUDPSocket::CanSendClientPacket(
	const CNetworkAddress &address, const uint8 *targetClientHash, bool requireObfuscation, bool natT)
{
	if (!requireObfuscation) {
		return true;
	}
	const CNetworkAddress peer = address.Unmapped();
	const bool toIPv6 = peer.IsIPv6();
	return ClientPacketObfuscatable(targetClientHash != nullptr,
		thePrefs::IsClientCryptLayerSupported(),
		toIPv6,
		toIPv6 && PeerAddressing::CanKeyEd2kUdpOnIPv6(OwnIPv6Snapshot(natT)),
		toIPv6 ? 0 : ClientKeyIP(peer.ToIPv4NetworkOrderOrZero()));
}

bool CMuleUDPSocket::TrySendTransportPacket(CPacket *packet,
	uint32 IP,
	uint16 port,
	bool bEncrypt,
	const uint8 *targetClientHash,
	bool requireObfuscation)
{
	return TrySendTransportPacket(packet,
		CNetworkAddress::FromIPv4NetworkOrderOrAbsent(IP),
		port,
		bEncrypt,
		targetClientHash,
		requireObfuscation);
}

bool CMuleUDPSocket::TrySendTransportPacket(CPacket *packet,
	const CNetworkAddress &address,
	uint16 port,
	bool bEncrypt,
	const uint8 *targetClientHash,
	bool requireObfuscation)
{
	wxCHECK_MSG(packet, false, "Invalid packet.");
	// A keyless QUIC datagram: refused now, so its connection fails rather than times out.
	if (requireObfuscation && !bEncrypt) {
		return DiscardUnobfuscatable(packet, address, port);
	}
	return QueuePacket(
		packet, address, port, bEncrypt, targetClientHash, false, 0, requireObfuscation, true, true);
}

void CMuleUDPSocket::SendTransportPacket(CPacket *packet,
	const CNetworkAddress &address,
	uint16 port,
	bool bEncrypt,
	const uint8 *targetClientHash)
{
	(void)TrySendTransportPacket(packet,
		address,
		port,
		bEncrypt,
		targetClientHash,
		TransportFrameRequiresObfuscation(
			bEncrypt, targetClientHash != nullptr, thePrefs::IsClientCryptLayerRequired()));
}

bool CMuleUDPSocket::QueuePacket(CPacket *packet,
	const CNetworkAddress &destination,
	uint16 port,
	bool bEncrypt,
	const uint8 *pachTargetClientHashORKadID,
	bool bKad,
	uint32 nReceiverVerifyKey,
	bool bRequireEncrypt,
	bool bChargedToStream,
	bool natT)
{
	wxCHECK_MSG(packet, false, "Invalid packet.");
	/*wxCHECK_RET(port, "Invalid port.");
	wxCHECK_RET(IP, "Invalid IP.");
	*/

	// A mapped IPv4 is an IPv4: it keeps the IPv4 key and the IPv4 path.
	const CNetworkAddress address = destination.Unmapped();
	const wxString target = AddressWithPort(address.ToWxString(), port);

	if (!port || !address.IsPresent() || address.IsUnspecified()) {
		AddDebugLogLineN(logMuleUDP,
			(m_name + ": Packet discarded, no destination (")
				<< target << "): " << packet->GetPacketSize() << "b");
		delete packet;

		return false;
	}

	// Kad has no IPv6: its keys and verify keys are IPv4 ones.
	if (bKad && address.IsIPv6()) {
		AddDebugLogLineN(logMuleUDP,
			(m_name + ": Kad packet discarded, Kad does not reach IPv6 (")
				<< target << "): " << packet->GetPacketSize() << "b");
		delete packet;

		return false;
	}

	// A destination we could not key is one whose replies we refuse (GetUsableIPv6PacketAddress()):
	// unique-local, link-local, documentation or scoped. Refused whether or not it is obfuscated, so
	// the source goes to TCP at once.
	if (address.IsIPv6() && !PeerAddressing::CanKeyEd2kUdpOnIPv6(address)) {
		AddDebugLogLineN(logMuleUDP,
			(m_name + ": Packet discarded, IPv6 destination cannot be keyed (")
				<< target << "): " << packet->GetPacketSize() << "b");
		delete packet;

		return false;
	}

	if (!Ok()) {
		AddDebugLogLineN(logMuleUDP,
			(m_name + ": Packet discarded, socket not Ok (")
				<< target << "): " << packet->GetPacketSize() << "b");
		delete packet;

		return false;
	}

	AddDebugLogLineN(logMuleUDP,
		(m_name + ": Packet queued (") << target << "): " << packet->GetPacketSize() << "b");

	// The IPv4 key hooks take the uint32; an IPv6 destination has none (its key is read at send time).
	const uint32 ipv4 = address.ToIPv4NetworkOrderOrZero();

	UDPPack newpending;
	newpending.address = address;
	newpending.port = port;
	newpending.packet = packet;
	newpending.time = GetTickCount64();
	newpending.bEncrypt = ObfuscateQueuedPacket(bEncrypt,
		pachTargetClientHashORKadID != nullptr,
		bKad,
		nReceiverVerifyKey,
		thePrefs::IsClientCryptLayerSupported());
	newpending.bRequireEncrypt = bRequireEncrypt;
	newpending.bChargedToStream = bChargedToStream;
	newpending.natT = natT;
	newpending.bKad = bKad;
	newpending.nReceiverVerifyKey = nReceiverVerifyKey;
	newpending.keyIP = (newpending.bEncrypt && !bKad) ? ClientCryptKeyIP(ipv4) : 0;
	newpending.streamKeyIP = (newpending.bEncrypt && !bKad) ? StreamKeyIP(ipv4) : 0;
	if (newpending.bEncrypt && pachTargetClientHashORKadID != NULL) {
		md4cpy(newpending.pachTargetClientHashORKadID, pachTargetClientHashORKadID);
	} else {
		md4clr(newpending.pachTargetClientHashORKadID);
	}

	{
		wxMutexLocker lock(m_mutex);
		m_queue.push_back(newpending);
	}

	theApp->uploadBandwidthThrottler->QueueForSendingControlPacket(this);
	return true;
}

uint32 CMuleUDPSocket::ClientCryptKeyIP(uint32)
{
	return 0;
}

uint32 CMuleUDPSocket::StreamKeyIP(uint32)
{
	return 0;
}

uint32 CMuleUDPSocket::ClientKeyIP(uint32 ip)
{
	return ClientUdpKeyIP(ClientCryptKeyIP(ip), theApp->GetPublicIP(true), StreamKeyIP(ip));
}

bool CMuleUDPSocket::CanKeyClientUdp(const CNetworkAddress &peer)
{
	const CNetworkAddress address = peer.Unmapped();
	if (address.IsIPv6()) {
		return PeerAddressing::CanKeyEd2kUdpOnIPv6(OwnIPv6Snapshot(false));
	}
	return ClientKeyIP(address.ToIPv4NetworkOrderOrZero()) != 0;
}

bool CMuleUDPSocket::CanKeyNatTUdp(const CNetworkAddress &peer)
{
	const CNetworkAddress address = peer.Unmapped();
	if (address.IsIPv6()) {
		return PeerAddressing::CanKeyEd2kUdpOnIPv6(OwnIPv6Snapshot(true));
	}
	return CanKeyClientUdp(address);
}

bool CMuleUDPSocket::Ok()
{
	wxMutexLocker lock(m_mutex);

	return m_socket && m_socket->IsOk();
}

wxString CMuleUDPSocket::BoundHost()
{
	wxMutexLocker lock(m_mutex);

	return m_socket ? m_socket->BoundHost() : wxString();
}

bool CMuleUDPSocket::HasQueuedDatagram()
{
	wxMutexLocker lock(m_mutex);

	return m_socket && m_socket->HasQueuedDatagram();
}

// Runs on the upload throttler thread. Lock order: m_mutex (held here), then the leaf mutex behind
// GetSocketAdvertisedIPv6() and GetSocketLocalIPv6() (the same one, taken one after the other, never
// nested); it is never held while taking m_mutex, so the two cannot deadlock.
SocketSentBytes CMuleUDPSocket::SendControlData(uint32 maxNumberOfBytesToSend, uint32 WXUNUSED(minFragSize))
{
	wxMutexLocker lock(m_mutex);
	uint32 chargedBytes = 0;
	while (!m_queue.empty() && !m_busy && (chargedBytes < maxNumberOfBytesToSend)) {
		UDPPack item = m_queue.front();
		CPacket *packet = item.packet;
		const bool ipv6 = item.address.IsIPv6();
		// IPv4: the IP the IPv4 key holds. IPv6: our advertised IPv6 (a NAT-T datagram: the source
		// NatTSourceIPv6() picks), one snapshot for the decision, the key and the pin, so they cannot
		// disagree if it changes meanwhile. Never an IPv4 or zero.
		const uint32 ipv4 = item.address.ToIPv4NetworkOrderOrZero();
		const CNetworkAddress ownIPv6 = ipv6 ? OwnIPv6Snapshot(item.natT) : CNetworkAddress::Absent();
		const uint32 keyIP =
			ipv6 ? 0 : ClientUdpKeyIP(item.keyIP, theApp->GetPublicIP(true), item.streamKeyIP);
		const UdpSendPlan plan =
			ipv6 ? DecideUdpSendPlanIPv6(item.bEncrypt, item.bRequireEncrypt, ownIPv6)
			     : UdpSendPlan();
		const EUdpSendForm form =
			ipv6 ? plan.form
			     : DecideUdpSendForm(item.bEncrypt, item.bRequireEncrypt, item.bKad, keyIP);
		if (form == EUdpSendForm::Drop) {
			AddDebugLogLineN(logMuleUDP,
				(m_name + ": Packet discarded, obfuscation lapsed before sending (")
					<< AddressWithPort(item.address.ToWxString(), item.port) << ")");
			m_queue.pop_front();
			delete packet;
		} else if (GetTickCount64() - item.time < UDPMAXQUEUETIME) {
			uint32_t len = packet->GetPacketSize() + 2;
			uint8_t *sendbuffer = new uint8_t[len];
			memcpy(sendbuffer, packet->GetUDPHeader(), 2);
			memcpy(sendbuffer + 2, packet->GetDataBuffer(), packet->GetPacketSize());

			if (form == EUdpSendForm::Obfuscated) {
				if (ipv6) {
					len = CEncryptedDatagramSocket::EncryptSendClientIPv6(&sendbuffer,
						static_cast<int>(len),
						item.pachTargetClientHashORKadID,
						plan.keyAddress);
					if (len == 0) {
						// Cannot happen after the decision above; but a datagram
						// decided obfuscated is never sent plain in its place.
						AddDebugLogLineN(logMuleUDP,
							(m_name + ": Packet discarded, no IPv6 key (")
								<< AddressWithPort(item.address.ToWxString(),
									   item.port)
								<< ")");
						delete[] sendbuffer;
						m_queue.pop_front();
						delete packet;
						continue;
					}
				} else {
					len = CEncryptedDatagramSocket::EncryptSendClient(&sendbuffer,
						static_cast<int>(len),
						item.pachTargetClientHashORKadID,
						item.bKad,
						item.nReceiverVerifyKey,
						(item.bKad ? Kademlia::CPrefs::GetUDPVerifyKey(ipv4) : 0),
						keyIP);
				}
			}

			// Every IPv6 datagram leaves from the source the plan holds (the snapshot, not a
			// re-read): the advertised IPv6, or a NAT-T datagram's NatTSourceIPv6(). The key of
			// an obfuscated one depends on it, and the peer matches a plain one against the
			// address it recorded for us.
			const CNetworkAddress &pinnedSource = plan.pinnedSource;
			if (SendTo(sendbuffer, len, item.address, item.port, pinnedSource)) {
				chargedBytes += ThrottledUdpBytes(item.bChargedToStream, len);
				m_queue.pop_front();
				delete packet;
				delete[] sendbuffer;
			} else {
				// TODO: Needs better error handling, see SentTo
				delete[] sendbuffer;
				break;
			}
		} else {
			m_queue.pop_front();
			delete packet;
		}
	}
	if (!m_busy && !m_queue.empty()) {
		theApp->uploadBandwidthThrottler->QueueForSendingControlPacket(this);
	}
	SocketSentBytes returnVal = { true, 0, chargedBytes };

	return returnVal;
}

bool CMuleUDPSocket::SendTo(uint8_t *buffer, uint32_t length, uint32_t ip, uint16_t port)
{
	return SendTo(buffer, length, CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ip), port);
}

bool CMuleUDPSocket::SendTo(uint8_t *buffer,
	uint32_t length,
	const CNetworkAddress &address,
	uint16_t port,
	const CNetworkAddress &pinnedSource)
{
	// Just pretend that we sent the packet in order to avoid infinite loops.
	if (!(m_socket && m_socket->IsOk())) {
		return true;
	}

	const wxString target = AddressWithPort(address.ToWxString(), port);
	const bool ipv6 = address.IsIPv6();
	if (ipv6) {
		// Refused rather than sent the wrong way: an IPv4-only bind cannot carry it, and the SOCKS5
		// relay of CDatagramSocketProxy carries IPv4 only, so going round it would leak the datagram
		// past the proxy. Pretend sent, as for any error below, so the queue does not stall.
		if (m_proxy != nullptr && m_proxy->m_proxyEnable) {
			AddDebugLogLineN(logMuleUDP,
				(m_name + ": Packet to ")
					<< target << " discarded, the proxy cannot relay IPv6");
			return true;
		}
		if (!m_socket->BoundHost().StartsWith("[")) {
			AddDebugLogLineN(logMuleUDP,
				(m_name + ": Packet to ")
					<< target << " discarded, the socket is not an IPv6 bind");
			return true;
		}
	}

	// We better clear this flag here, status might have been changed
	// between the U.B.T. addition and the real sending happening later
	m_busy = false;
	bool sent = false;
	if (ipv6) {
		m_socket->SendToAddress(address, port, buffer, length, pinnedSource);
	} else {
		// Exactly as the uint32 chain always did.
		amuleIPV4Address addr;
		addr.Hostname(address.ToIPv4NetworkOrderOrZero());
		addr.Service(port);
		m_socket->SendTo(addr, buffer, length);
	}
	if (m_socket->BlocksWrite()) {
		// The socket is busy and cannot send this data now, so return not-sent and set the
		// wouldblock flag, and it is resent when the socket is ready.
		m_busy = true;
	} else if (uint32 error = m_socket->LastError()) {
		// An error which we can't handle happened, so we drop
		// the packet rather than risk entering an infinite loop.
		AddLogLineN(
			CFormat(_("WARNING! %s: Packet to %s discarded due to error (%s) while sending.")) %
			m_name % target % error);
		sent = true;
	} else {
		AddDebugLogLineN(
			logMuleUDP, (m_name + ": Packet sent (") << target << "): " << length << "b");
		sent = true;
	}

	return sent;
}

// File_checked_for_headers
