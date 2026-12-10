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

#include "ListenSocket.h" // Interface declarations

#include <common/EventIDs.h>

#include "ClientTCPSocket.h" // Needed for CClientRequestSocket
#include "ClientList.h"      // Needed for IsBannedClient
#include "ClientUDPSocket.h" // Needed for AdmitsNatTDial, IsExpectedNatTPeer
#include "IPFilter.h"        // Needed for IsFiltered
#include "Logger.h"          // Needed for AddLogLineM
#include "PeerAddressing.h"  // Needed for CanAdmitTcpPeer
#include "Statistics.h"      // Needed for theStats
#include "Preferences.h"     // Needed for CPreferences
#include "amule.h"           // Needed for theApp
#include "ServerConnect.h"   // Needed for CServerConnect
#include <common/Format.h>   // Needed for CFormat

// CListenSocket
//
// The socket listening for incoming connections on aMule's TCP port. On detecting a connection it
// creates a CClientTCPSocket to accept and handle it.

CListenSocket::CListenSocket(amuleIPV4Address &addr, const CProxyData *ProxyData, ListenerFamilies families)
: // wxSOCKET_NOWAIT    - means non-blocking i/o
  // wxSOCKET_REUSEADDR - means we can reuse the socket immediately (wx-2.5.3)
	CSocketServerProxy(addr, MULE_SOCKET_NOWAIT | MULE_SOCKET_REUSEADDR, ProxyData, families)
{
	// 0.42e - vars not used by us
	m_pending = false;
	shutdown = false;
	m_OpenSocketsInterval = 0;
	totalconnectionchecks = 0;
	averageconnections = 0.0;
	memset(m_ConnectionStates, 0, 3 * sizeof(m_ConnectionStates[0]));
	// Set the listen socket event handler -- The handler is written in amule.cpp
	if (IsOk()) {
		Notify(true);

		AddLogLineNS(_("ListenSocket: Ok."));
	} else {
		AddLogErrorCS(_("ERROR: Could not listen to TCP port."));
	}
}

CListenSocket::~CListenSocket()
{
	shutdown = true;
	Discard();
	Close();

#ifdef __DEBUG__
	// No new sockets should have been opened by now
	for (SocketSet::iterator it = socket_list.begin(); it != socket_list.end(); ++it) {
		wxASSERT((*it)->IsDestroying());
	}
#endif

	KillAllSockets();
}

void CListenSocket::OnAccept()
{
	m_pending = theApp->IsRunning(); // just do nothing if we are shutting down
	// If the client is still at maxconnections this allows it to go above the limit -- but
	// without that, you get a lowID on all servers.
	while (m_pending && (theApp->serverconnect->IsConnecting() || !TooManySockets())) {
		if (!SocketAvailable()) {
			m_pending = false;
		} else {
			// Create a new socket to deal with the connection
			CClientTCPSocket *newclient = new CClientTCPSocket();
			// Accept the connection and give it to the newly created socket
			if (!AcceptWith(*newclient, false)) {
				newclient->Safe_Delete();
				m_pending = false;
			} else {
				if (!newclient->InitNetworkData() ||
					AdmitInbound(EStreamTransport::TCP,
						newclient->GetRemoteAddress(),
						0,
						false) != EStreamAdmission::Admit) {
					newclient->Safe_Delete();
				}
			}
		}
	}
	if (m_pending) {
		theStats::AddMaxConnectionLimitReached();
	}
}

void CListenSocket::AddConnection()
{
	m_OpenSocketsInterval++;
}

void CListenSocket::Process()
{
	// 042e + Kry changes for Destroy
	m_OpenSocketsInterval = 0;
	SocketSet::iterator it = socket_list.begin();
	while (it != socket_list.end()) {
		CClientTCPSocket *cur_socket = *it++;
		if (!cur_socket->IsDestroying()) {
			cur_socket->CheckTimeOut();
		}
	}

	// SocketAvailable() as well as m_pending: the socket layer arms one async accept at a time
	// and only re-arms it from AcceptWith(), so a connection it accepted but we then declined
	// to take -- OnAccept() bails out when the app is not running yet -- leaves the acceptor
	// idle with m_pending clear. Nothing would ever call AcceptWith() again and the listen
	// socket would stay deaf for the rest of the session, with the kernel still completing
	// handshakes into a backlog no one reads. Taking it here re-arms the acceptor.
	if (m_pending || SocketAvailable()) {
		OnAccept();
	}
}

void CListenSocket::RecalculateStats()
{
	// 0.42e
	memset(m_ConnectionStates, 0, 3 * sizeof(m_ConnectionStates[0]));
	for (SocketSet::iterator it = socket_list.begin(); it != socket_list.end();) {
		CClientTCPSocket *cur_socket = *it++;
		switch (cur_socket->GetConState()) {
		case ES_DISCONNECTED:
			m_ConnectionStates[0]++;
			break;
		case ES_NOTCONNECTED:
			m_ConnectionStates[1]++;
			break;
		case ES_CONNECTED:
			m_ConnectionStates[2]++;
			break;
		}
	}
}

void CListenSocket::AddSocket(CClientTCPSocket *toadd)
{
	wxASSERT(toadd);
	socket_list.insert(toadd);
	theStats::AddActiveConnection();
}

void CListenSocket::RemoveSocket(CClientTCPSocket *todel)
{
	wxASSERT(todel);
	socket_list.erase(todel);
	theStats::RemoveActiveConnection();
}

void CListenSocket::KillAllSockets()
{
	// 0.42e reviewed -- they use delete, but Destroy is safer. Not Safe_Delete: that only MARKS
	// for deletion, and we need to delete it.
	for (SocketSet::iterator it = socket_list.begin(); it != socket_list.end();) {
		CClientTCPSocket *cur_socket = *it++;
		if (cur_socket->GetClient()) {
			cur_socket->Safe_Delete_Client();
		} else {
			cur_socket->Safe_Delete();
			cur_socket->Destroy();
		}
	}
}

bool CListenSocket::TooManySockets(bool bIgnoreInterval)
{
	if (GetOpenSockets() > thePrefs::GetMaxConnections() ||
		(!bIgnoreInterval && m_OpenSocketsInterval >
					     (thePrefs::GetMaxConperFive() * GetMaxConperFiveModifier()))) {
		return true;
	} else {
		return false;
	}
}

namespace
{
const char *TransportName(EStreamTransport transport)
{
	switch (transport) {
	case EStreamTransport::UTP:
		return "uTP";
	case EStreamTransport::QUIC:
		return "QUIC";
	case EStreamTransport::TCP:
		break;
	}
	return "TCP";
}

bool IsUsableAddress(EStreamTransport transport, const CNetworkAddress &address)
{
	switch (transport) {
	case EStreamTransport::UTP:
		return PeerAddressing::CanAdmitUtpPeer(address);
	case EStreamTransport::QUIC:
		return PeerAddressing::CanAdmitQuicPeer(address);
	case EStreamTransport::TCP:
		break;
	}
#ifndef ENABLE_IPV6
	if (address.IsIPv6()) {
		return false;
	}
#endif
	return PeerAddressing::CanAdmitTcpPeer(address);
}

const char *RefusalReason(EStreamAdmission decision)
{
	switch (decision) {
	case EStreamAdmission::NotNatTPeer:
		return "no rendezvous named it";
	case EStreamAdmission::TooManySockets:
		return "too many connections";
	case EStreamAdmission::TooManyHalfOpen:
		return "too many streams wait for their first data";
	case EStreamAdmission::NoAddress:
		return "unusable address";
	case EStreamAdmission::Filtered:
		return "Filtered IP";
	case EStreamAdmission::Banned:
		return "Banned IP";
	case EStreamAdmission::Admit:
	case EStreamAdmission::ShuttingDown:
		break;
	}
	return "";
}
} // namespace

EStreamAdmission CListenSocket::AdmitInbound(EStreamTransport transport,
	const CNetworkAddress &address,
	uint16 port,
	bool dial,
	std::size_t halfOpen)
{
	SStreamAdmissionFacts facts;
	facts.running = theApp->IsRunning();
	// TCP's limits were applied before the accept, with their exception while we connect to a
	// server (OnAccept()). A uTP or QUIC stream a rendezvous asked for is not one a flood may crowd
	// out: no five-second interval, no half-open budget.
	if (transport != EStreamTransport::TCP) {
		bool rendezvous = false;
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
		const uint32_t ip = address.ToIPv4NetworkOrderOrZero();
		CClientUDPSocket *udp = theApp->clientudp;
		// Only at the dial: a stream exists only because its SYN or Initial passed, and a QUIC
		// handshake may end after the window that admitted its Initial has closed.
		facts.natTDialAllowed = facts.running && udp != nullptr && (!dial || udp->AdmitsNatTDial(ip));
		rendezvous = facts.natTDialAllowed && udp->IsExpectedNatTPeer(ip, port);
#else
		facts.natTDialAllowed = false;
#endif
		facts.tooManySockets = facts.natTDialAllowed && TooManySockets(rendezvous);
		facts.halfOpen = rendezvous ? 0 : halfOpen;
	}
	facts.usableAddress = IsUsableAddress(transport, address);
	// Each lookup only once the facts before it pass, in the order the decision reads them.
	const bool lookUp = facts.running && facts.natTDialAllowed && !facts.tooManySockets &&
			    facts.halfOpen < kMaxHalfOpenUtpStreams && facts.usableAddress;
	facts.filtered = lookUp && theApp->ipfilter->IsFiltered(address);
	facts.banned = lookUp && !facts.filtered && theApp->clientlist->IsBannedClient(address);

	const EStreamAdmission decision = DecideStreamAdmission(facts);
	if (decision == EStreamAdmission::ShuttingDown || (dial && decision == EStreamAdmission::Admit)) {
		return decision;
	}
	const wxString peer =
		port != 0 ? wxString(CFormat("%s:%u") % address.ToWxString() % port) : address.ToWxString();
	if (decision == EStreamAdmission::Admit) {
		AddDebugLogLineN(
			logClient, CFormat("Accepted %s stream from %s") % TransportName(transport) % peer);
		return decision;
	}
	if (dial) {
		// A sender resends its SYN or Initial until it gives up: one line a minute is enough.
		if (m_refusedDialLog.ShouldLog(::GetTickCount64())) {
			AddDebugLogLineN(logClient,
				CFormat("Refused %s dial from %s (%s; %u further refusals suppressed)") %
					TransportName(transport) % peer % RefusalReason(decision) %
					m_refusedDialLog.TakeSuppressedCount());
		}
		return decision;
	}
	if (decision == EStreamAdmission::TooManySockets) {
		// Per stream: a uTP or QUIC stream arrives alone, with no accept burst to fold.
		theStats::AddMaxConnectionLimitReached();
	} else {
		AddDebugLogLineN(logClient,
			CFormat("Denied %s stream from %s (%s)") % TransportName(transport) % peer %
				RefusalReason(decision));
	}
	return decision;
}

bool CListenSocket::IsValidSocket(CClientTCPSocket *totest)
{
	// 0.42e
	return socket_list.find(totest) != socket_list.end();
}

void CListenSocket::UpdateConnectionsStatus()
{
	// 0.42e xcept for the khaos stats
	if (theApp->IsConnected()) {
		totalconnectionchecks++;
		float percent;
		percent = (float)(totalconnectionchecks - 1) / (float)totalconnectionchecks;
		if (percent > .99f) {
			percent = .99f;
		}
		averageconnections =
			(averageconnections * percent) + (float)GetOpenSockets() * (1.0f - percent);
	}
}

float CListenSocket::GetMaxConperFiveModifier()
{
	float SpikeSize = GetOpenSockets() - averageconnections;
	if (SpikeSize < 1) {
		return 1;
	}

	float SpikeTolerance = 2.5f * thePrefs::GetMaxConperFive();
	if (SpikeSize > SpikeTolerance) {
		return 0;
	}

	return 1.0f - (SpikeSize / SpikeTolerance);
}
// File_checked_for_headers
