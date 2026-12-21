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

#ifndef MULEUDPSOCKET_H
#define MULEUDPSOCKET_H

#include "Types.h"            // Needed for uint16 and uint32
#include "ThrottledSocket.h"  // Needed for ThrottledControlSocket
#include "amuleIPV4Address.h" // Needed for amuleIPV4Address
#include "NetworkAddress.h"   // Needed for typed packet source addresses
#include "Logger.h"           // Needed for DebugType

#include <wx/thread.h> // Needed for wxMutex

class CEncryptedDatagramSocket;
class CProxyData;
class CPacket;

/**
 * A UBT-governed UDP socket.
 *
 * Created with the NOWAIT option, handling both INPUT and OUTPUT events. Over CDatagramSocketProxy
 * it adds UBT governance, automatic sending and receiving of packets, and fallover recovery for
 * when a socket becomes invalid (error 4).
 *
 * @see ThrottledControlSocket
 * @see CEncryptedDatagramSocket
 */
class CMuleUDPSocket : public ThrottledControlSocket
{

public:
	/**
	 * Opens a UDP socket at the specified address.
	 *
	 * @param name Name used when logging events.
	 * @param id The ID used for events.
	 * @param address The address the socket will listen on.
	 * @param ProxyData ProxyData associated with the socket.
	 * @param allowIPv6Widening Opt-in to the dual-stack IPv6 wildcard bind; the default false
	 * keeps every bind on the requested family. CClientUDPSocket passes true because Kad sends
	 * through it; CServerUDPSocket passes true under ENABLE_IPV6 for one status exchange with a
	 * server's IPv6.
	 */
	CMuleUDPSocket(const wxString &name,
		int id,
		const amuleIPV4Address &address,
		const CProxyData *ProxyData = nullptr,
		bool allowIPv6Widening = false);

	/**
	 * Safely closes the socket if opened.
	 */
	virtual ~CMuleUDPSocket();

	/**
	 * Opens the socket, bound to the address given to the constructor.
	 */
	void Open();
	/** Rebind this socket without replacing the socket-owning object. */
	bool Rebind(const amuleIPV4Address &address);

	/**
	 * Closes the socket. It can be reopened with Open(); closing an already closed socket is
	 * illegal.
	 */
	// Gating virtual would make class layout depend on a define in this widely included header.
	// The only other subclass, CServerUDPSocket, declares no Close().
	virtual void Close();

	/** This function is called by aMule when the socket may send. */
	virtual void OnSend(int errorCode);
	/** This function is called by aMule when there are data to be received. */
	virtual void OnReceive(int errorCode);
	/** This function is called by aMule when there is an error while receiving. */
	virtual void OnReceiveError(int errorCode, uint32 ip, uint16 port);
	/** This function is called when the socket is lost (see comments in func.) */
	virtual void OnDisconnected(int errorCode);
	/** The IPv4 @a ip sees us at, when it differs from our public IP; else 0. */
	virtual uint32 ClientCryptKeyIP(uint32 ip);
	/** The key IP of a verified, obfuscated stream to @a ip; else 0. */
	virtual uint32 StreamKeyIP(uint32 ip);
	/** The IP our client UDP key toward @a ip holds (ClientUdpKeyIP()); 0 when none is known. */
	uint32 ClientKeyIP(uint32 ip);
	/**
	 * Whether a client datagram to @a peer can be keyed now. IPv4: ClientKeyIP() is known. IPv6: our
	 * advertised IPv6 is a global unicast address without scope (the key is over that, never over an
	 * IPv4 or zero).
	 */
	bool CanKeyClientUdp(const CNetworkAddress &peer);
	/**
	 * The same for a NAT-T datagram. IPv4: as CanKeyClientUdp(). IPv6: PeerAddressing::NatTSourceIPv6()
	 * of our advertised IPv6 and the chosen local one can carry a key, so a host that advertises none
	 * can still key and pin on the address it chose.
	 */
	bool CanKeyNatTUdp(const CNetworkAddress &peer);

	/**
	 * Queues a packet for sending, taking ownership of it.
	 *
	 * @param packet The packet to send.
	 * @param IP The target IP address.
	 * @param port The target port.
	 * @param bEncrypt Whether the packet must be encrypted.
	 * @param pachTargetClientHashORKadID The client hash or Kad ID.
	 */
	void SendPacket(CPacket *packet,
		uint32 IP,
		uint16 port,
		bool bEncrypt,
		const uint8 *pachTargetClientHashORKadID,
		bool bKad,
		uint32 nReceiverVerifyKey);
	/**
	 * The same for a destination of either family; the uint32 overload forwards here. Kad is IPv4
	 * only: an IPv6 @a address with @a bKad is discarded. A mapped IPv4 address is sent as IPv4.
	 */
	void SendPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		bool bEncrypt,
		const uint8 *pachTargetClientHashORKadID,
		bool bKad,
		uint32 nReceiverVerifyKey);
	/** Queues a packet if the destination and socket are usable, taking ownership either way. */
	bool TrySendPacket(CPacket *packet,
		uint32 IP,
		uint16 port,
		bool bEncrypt,
		const uint8 *pachTargetClientHashORKadID,
		bool bKad,
		uint32 nReceiverVerifyKey);
	//! A @a natT datagram leaves from PeerAddressing::NatTSourceIPv6() to an IPv6 destination.
	bool TrySendPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		bool bEncrypt,
		const uint8 *pachTargetClientHashORKadID,
		bool bKad,
		uint32 nReceiverVerifyKey,
		bool natT = false);
	/**
	 * Queues a client packet, taking ownership either way: obfuscated for @a targetClientHash when
	 * we can key it, else plain, or dropped if @a requireObfuscation. False when dropped now; one
	 * that must be obfuscated is also dropped at send time if obfuscation lapses before then.
	 */
	bool TrySendClientPacket(CPacket *packet,
		uint32 IP,
		uint16 port,
		const uint8 *targetClientHash,
		bool requireObfuscation);
	/**
	 * The same for a destination of either family. An IPv6 one is keyed over our advertised IPv6
	 * (CanKeyClientUdp()): with none, @a requireObfuscation drops it and otherwise it goes plain.
	 * A @a natT datagram is keyed and pinned over PeerAddressing::NatTSourceIPv6() instead
	 * (CanKeyNatTUdp()); only the NAT-T senders set it.
	 */
	bool TrySendClientPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		const uint8 *targetClientHash,
		bool requireObfuscation,
		bool natT = false);
	/**
	 * Whether TrySendClientPacket() would queue a packet with these arguments rather than refuse it
	 * (ClientPacketObfuscatable()). It reads what the send reads, and the key IP only under "require".
	 */
	bool CanSendClientPacket(const CNetworkAddress &address,
		const uint8 *targetClientHash,
		bool requireObfuscation,
		bool natT = false);
	//! A client packet that must never leave plain.
	bool TrySendObfuscatedPacket(CPacket *packet, uint32 IP, uint16 port, const uint8 *targetClientHash)
	{
		return TrySendClientPacket(packet, IP, port, targetClientHash, true);
	}
	bool TrySendObfuscatedPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		const uint8 *targetClientHash,
		bool natT = false)
	{
		return TrySendClientPacket(packet, address, port, targetClientHash, true, natT);
	}
	/**
	 * Queues a uTP or QUIC datagram (a NAT-T datagram), taking ownership either way. Its stream bytes
	 * were charged to the upload throttler when the client socket wrote them, so sending it charges
	 * nothing again. False, and dropped, when @a requireObfuscation holds and it has no key.
	 */
	bool TrySendTransportPacket(CPacket *packet,
		uint32 IP,
		uint16 port,
		bool bEncrypt,
		const uint8 *targetClientHash,
		bool requireObfuscation);
	//! The same for a destination of either family.
	bool TrySendTransportPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		bool bEncrypt,
		const uint8 *targetClientHash,
		bool requireObfuscation);
	//! A uTP datagram: "require" holds for a stream that started obfuscated.
	void SendTransportPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		bool bEncrypt,
		const uint8 *targetClientHash);

	/**
	 * True if the socket is Ok. @see wxSocketBase::Ok
	 */
	bool Ok();

	/**
	 * Host the socket is actually bound to ("[::]" for the dual-stack bind, dotted quad for
	 * IPv4, empty when the socket is not up); a policy-following bind can use a different
	 * family than requested.
	 */
	wxString BoundHost();

	/** Read buffer size */
	static const unsigned UDP_BUFFER_SIZE = 16384;

protected:
	//! Whether OnReceive() will be called again for a datagram already received.
	bool HasQueuedDatagram();
	/** Update the stored address of a socket that is currently closed. */
	bool SetBindAddressIfClosed(const amuleIPV4Address &address);

	/**
	 * Called when a packet has been received.
	 *
	 * @param addr The address the data came from.
	 * @param buffer The data received.
	 * @param length The length of the data buffer.
	 */
	virtual void OnPacketReceived(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length) = 0;

	/** See ThrottledControlSocket::SendControlData */
	SocketSentBytes SendControlData(uint32 maxNumberOfBytesToSend, uint32 minFragSize);

	bool GetIPv4PacketAddress(const CNetworkAddress &address,
		uint32_t &ip,
		DebugType logType,
		const wxString &packetKind) const;

	/**
	 * Whether @a address is an IPv6 source an ed2k client datagram can be keyed on: a global unicast
	 * address without interface scope (see PeerAddressing::SupportsEd2kUdpObfuscation()). Anything
	 * else -- link-local, loopback, unique-local, documentation, multicast, absent -- is logged and
	 * refused, so no key is ever derived from it. An IPv4 address is not an IPv6 source and is
	 * refused here too: IPv4 goes through GetIPv4PacketAddress().
	 */
	bool GetUsableIPv6PacketAddress(
		const CNetworkAddress &address, DebugType logType, const wxString &packetKind) const;

private:
	/**
	 * Sends a packet to the specified address.
	 *
	 * @param buffer The data to be sent.
	 * @param length The length of the data buffer.
	 * @param ip The target IP address.
	 * @param port The target port.
	 */
	bool SendTo(uint8_t *buffer, uint32_t length, uint32_t ip, uint16_t port);
	/**
	 * The same for either family. An IPv4 one goes the way the uint32 overload always did, so its
	 * bytes on the wire are unchanged; an IPv6 one goes through CLibUDPSocket::SendToAddress(), and is
	 * discarded, logged, when the socket is not an IPv6 bind or a SOCKS5 proxy is in use (its relay
	 * carries IPv4 only). Called with m_mutex held.
	 *
	 * @param pinnedSource The source an IPv6 datagram must leave with: the address its ed2k key was
	 *        derived from, which the receiver derives it from again. Absent: the system chooses.
	 *        Ignored for an IPv4 destination.
	 */
	bool SendTo(uint8_t *buffer,
		uint32_t length,
		const CNetworkAddress &address,
		uint16_t port,
		const CNetworkAddress &pinnedSource = CNetworkAddress::Absent());

	/**
	 * Creates a new socket. Calling this when one already exists is illegal.
	 */
	void CreateSocket();

	//! Deletes @a packet, which "require" keeps from leaving plain; false.
	bool DiscardUnobfuscatable(CPacket *packet, const CNetworkAddress &address, uint16 port);
	bool QueuePacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		bool bEncrypt,
		const uint8 *pachTargetClientHashORKadID,
		bool bKad,
		uint32 nReceiverVerifyKey,
		bool bRequireEncrypt,
		bool bChargedToStream,
		bool natT = false);

	/**
	 * Destroys the current socket, if any.
	 */
	void DestroySocket();

	//! Specifies if the last write attempt would cause the socket to block.
	bool m_busy;
	//! The name of the socket, used for debugging messages.
	wxString m_name;
	//! The socket-ID, used for event-handling.
	int m_id;
	//! The address at which the socket is currently bound.
	amuleIPV4Address m_addr;
	//! Proxy settings used by the socket ...
	const CProxyData *m_proxy;
	//! Whether this socket opts in to the dual-stack IPv6 wildcard bind.
	bool m_allowIPv6Widening;
	//! Mutex needed due to the use of the UBT.
	wxMutex m_mutex;
	//! The currently opened socket, if any.
	CEncryptedDatagramSocket *m_socket;

	//! Storage struct used for queueing packets.
	struct UDPPack
	{
		//! The packet, which at this point is owned by CMuleUDPSocket.
		CPacket *packet;
		//! The timestamp of when the packet was queued.
		uint64 time;
		//! Target address, of either family; IPv4 for every caller of a uint32 overload.
		CNetworkAddress address;
		//! Target port.
		uint16 port;
		//! If the packet is encrypted.
		bool bEncrypt;
		//! Dropped rather than sent plain.
		bool bRequireEncrypt;
		//! A transport datagram whose stream bytes the throttler already charged.
		bool bChargedToStream;
		//! A NAT-T datagram: to an IPv6 peer it is keyed and pinned over NatTSourceIPv6().
		bool natT = false;
		//! Is it a kad packet?
		bool bKad;
		// The verification key for RC4 encryption.
		uint32 nReceiverVerifyKey;
		// The IPv4 the target sees us at, for the ed2k key; 0 for our public IP. Unused for IPv6,
		// whose key is over our advertised IPv6, read when the packet is sent.
		uint32 keyIP;
		// A verified stream's key IP toward the target, for when we know no IP (ClientUdpKeyIP()).
		uint32 streamKeyIP;
		// Client hash or kad ID.
		uint8 pachTargetClientHashORKadID[16];
	};

	//! The queue of packets waiting to be sent.
	std::list<UDPPack> m_queue;
};

#endif // CLIENTUDPSOCKET_H
// File_checked_for_headers
