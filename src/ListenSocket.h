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

// Handling incoming connections (up or downloadrequests)

#ifndef LISTENSOCKET_H
#define LISTENSOCKET_H

#include "Proxy.h"                  // Needed for CProxyData, CSocketServerProxy
#include "ReservedProtocolFrames.h" // Needed for CFrameLogThrottle
#include "StreamAdmission.h"        // Needed for EStreamAdmission

#include <set>

class CClientTCPSocket;
class CNetworkAddress;

// CListenSocket command target
class CListenSocket : public CSocketServerProxy
{
public:
	CListenSocket(amuleIPV4Address &addr,
		const CProxyData *ProxyData = nullptr,
		ListenerFamilies families = ListenerFamilies::FromAddress);
	~CListenSocket();
	void OnAccept();
	void Process();
	void RemoveSocket(CClientTCPSocket *todel);
	void AddSocket(CClientTCPSocket *toadd);
	uint32 GetOpenSockets() { return socket_list.size(); }
	void KillAllSockets();
	bool TooManySockets(bool bIgnoreInterval = false);
	/**
	 * Whether an inbound stream may be taken, by the same rules over every transport
	 * (DecideStreamAdmission()); a refusal is logged here. @a dial: a uTP SYN or a QUIC Initial,
	 * before the stream exists, the only stage that asks who may dial; its refusals are logged at
	 * most once a minute. @a halfOpen: uTP streams waiting for their first data.
	 */
	EStreamAdmission AdmitInbound(EStreamTransport transport,
		const CNetworkAddress &address,
		uint16 port,
		bool dial,
		std::size_t halfOpen = 0);
	bool IsValidSocket(CClientTCPSocket *totest);
	void AddConnection();
	void RecalculateStats();
	void UpdateConnectionsStatus();

	float GetMaxConperFiveModifier();
	uint32 GetTotalConnectionChecks() { return totalconnectionchecks; }
	float GetAverageConnections() { return averageconnections; }

	bool OnShutdown() { return shutdown; }

private:
	typedef std::set<CClientTCPSocket *> SocketSet;
	SocketSet socket_list;

	bool shutdown;
	bool m_pending;

	uint16 m_OpenSocketsInterval;
	uint16 m_ConnectionStates[3];
	uint32 totalconnectionchecks;
	float averageconnections;
	CFrameLogThrottle m_refusedDialLog{ 60 * 1000 };
};

#endif // LISTENSOCKET_H
// File_checked_for_headers
