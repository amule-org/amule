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

#ifndef SERVERUDPSOCKET_H
#define SERVERUDPSOCKET_H

#include "MuleUDPSocket.h"
#include "ServerUDPPacketQueue.h"

class CPacket;
class CServer;
class CMemFile;
class CNetworkAddress;

class CServerUDPSocket : public CMuleUDPSocket
{
public:
	CServerUDPSocket(amuleIPV4Address &addr, const CProxyData *ProxyData = NULL);

	void SendPacket(CPacket *packet, CServer *host, bool delPacket, bool rawpacket, uint16 port_offset);
	void OnHostnameResolved(uint32 ip);
	void OnReceiveError(int errorCode, uint32 ip, uint16 port) override;
#ifdef ENABLE_IPV6
	/**
	 * Sends the plain OP_GLOBSERVSTATREQ @a packet, which carries @a challenge, to the connected
	 * server's IPv6 @a address; takes ownership. The IPv4 request goes the usual way; this one
	 * does not use the DNS queue. False when it was not queued.
	 */
	bool SendStatusRequestIPv6(
		CPacket *packet, const CNetworkAddress &address, uint16 port, uint32 challenge);
	//! Forgets the IPv6 request in flight, so a late answer to it is refused.
	void ClearStatusChallengeIPv6() { m_statusChallengeIPv6 = 0; }
#endif

private:
	void OnPacketReceived(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length) override;
	void ProcessPacket(CMemFile &packet, uint8 opcode, uint32 ip, uint16 port);
#ifdef ENABLE_IPV6
	//! A datagram from an IPv6 source: only the connected server's status answer is taken.
	void OnIPv6PacketReceived(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length);
#endif
	void SendQueue();
	//! Removes the front item without sending it; the queue owns its packet.
	void DropQueuedPacket();

	CServerUDPPacketQueue m_queue;
#ifdef ENABLE_IPV6
	//! The challenge of the IPv6 status request in flight, 0 if none. Apart from CServer's,
	//! which the IPv4 answer clears: whichever answer came second would otherwise be refused.
	uint32 m_statusChallengeIPv6 = 0;
#endif
};

#endif // SERVERUDPSOCKET_H
// File_checked_for_headers
