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
#ifdef ENABLE_IPV6
#include "ServerUDPIPv6.h" // Needed for StatusChallenges
#endif

class CPacket;
class CServer;
class CMemFile;
class CNetworkAddress;

class CServerUDPSocket : public CMuleUDPSocket
{
public:
	CServerUDPSocket(amuleIPV4Address &addr, const CProxyData *ProxyData = NULL);

	void SendPacket(CPacket *packet, CServer *host, bool delPacket, bool rawpacket, uint16 port_offset);
	//! Asks @a server for its name, description and what else OP_SERVER_DESC_RES carries.
	void RequestDescription(CServer &server);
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
	/**
	 * Sends @a packet, the raw crypt ping that carries @a challenge (see BuildCryptPing()), to the
	 * connected server's IPv6 @a address at its obfuscation port; takes ownership. Same pinning as
	 * SendStatusRequestIPv6(), and its challenge has a slot of its own. False when it was not queued.
	 */
	bool SendCryptPingIPv6(
		CPacket *packet, const CNetworkAddress &address, uint16 port, uint32 challenge);
	/**
	 * Sends @a packet, the raw crypt ping that carries @a challenge, to the IPv6 that @a server, which
	 * we are not connected to, describes; takes ownership. Its answer brings the key for our /64
	 * (CServer::GetDescribedServerKeyUDP64()). False when it was not queued.
	 */
	bool SendForeignKeyPing(CPacket *packet, const CServer &server, uint32 challenge);
	//! Whether no such ping to @a server is awaited, and it left few enough unanswered.
	bool MaySendForeignKeyPing(const CServer &server) const;
	//! Forgets the IPv6 requests in flight, so a late answer to either is refused.
	void ClearStatusChallengeIPv6() { m_statusChallengesIPv6.Clear(); }
	//! When SendCryptPingIPv6() armed the obfuscated slot (GetTickCount64(); 0 when none is in
	//! flight), so the crypt ping gets the same ~20 s answer window the IPv4 obfuscated ping has
	//! before its plain fallback.
	std::uint64_t GetIPv6ObfuscatedChallengeSentMs() const
	{
		return m_statusChallengesIPv6.obfuscatedSentMs;
	}
	//! Whether a plain request is in flight: the tick's once-ness for the plain fallback.
	bool IPv6PlainRequestInFlight() const { return m_statusChallengesIPv6.plain != 0; }
#endif

private:
	void OnPacketReceived(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length) override;
	void ProcessPacket(CMemFile &packet, uint8 opcode, uint32 ip, uint16 port);
#ifdef ENABLE_IPV6
	//! The answer to a SendForeignKeyPing(): true once it decrypted with that ping's challenge.
	bool TakeForeignKeyAnswer(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length);
	//! A datagram from an IPv6 source: only the connected server's status answer is taken, and the
	//! answer to a SendForeignKeyPing().
	void OnIPv6PacketReceived(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length);
#endif
	void SendQueue();
	//! Removes the front item without sending it; the queue owns its packet.
	void DropQueuedPacket();

	CServerUDPPacketQueue m_queue;
#ifdef ENABLE_IPV6
	//! The challenges of the IPv6 plain request and crypt ping in flight, 0 if none. Apart from
	//! CServer's, which the IPv4 answer clears: whichever answer came second would otherwise be
	//! refused, and apart from each other, so one request never disarms the other.
	ServerUDPIPv6::StatusChallenges m_statusChallengesIPv6;
	ServerUDPIPv6::ForeignKeyPings m_foreignKeyPings;
#endif
};

#endif // SERVERUDPSOCKET_H
// File_checked_for_headers
