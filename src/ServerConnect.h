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

// Client to Server communication

#ifndef SERVERCONNECT_H
#define SERVERCONNECT_H

// AMULE_UTP_TRANSPORT, AMULE_QUIC_TRANSPORT and AMULE_NAT_TRAVERSAL change this header and are
// defined only for amule and amuled. A shared library unit would see another layout than the
// binary it links into.
#ifdef AMULE_LIBRARY_UNIT
#error "ServerConnect.h depends on the amule/amuled transport defines; compile this unit in those targets"
#endif

#include "amuleIPV4Address.h" // Needed for amuleIPV4Address
#include "Timer.h"            // Needed for CTimer
#ifdef ENABLE_NAT_TRAVERSAL
#include "NatServerHolePunch.h" // Needed for the 0x61 policy state
#include "NatCallback.h"        // Needed for ForwardedCallback in the pending wakes
#endif

#include <map> // Needed for std::map
#if defined(ENABLE_IPV6) || defined(ENABLE_NAT_TRAVERSAL)
#include <optional> // Needed for std::optional
#endif

class CServerList;
class CServerSocket;
class CServer;
class CPacket;
class CServerUDPSocket;
#ifdef ENABLE_IPV6
class CNetworkAddress;
struct SServerIPv6UpdateDecision;
#endif

#define CS_FATALERROR -5
#define CS_DISCONNECTED -4
#define CS_SERVERDEAD -3
#define CS_ERROR -2
#define CS_SERVERFULL -1
#define CS_NOTCONNECTED 0
#define CS_CONNECTING 1
#define CS_CONNECTED 2
#define CS_WAITFORLOGIN 3
#define CS_RETRYCONNECTTIME 30 // seconds

typedef std::multimap<uint64, CServerSocket *> ServerSocketMap; // two can start in one tick

class CServerConnect
{
public:
	CServerConnect(CServerList *in_serverlist, amuleIPV4Address &address);
	~CServerConnect();

	void ConnectionFailed(CServerSocket *sender);
	void ConnectionEstablished(CServerSocket *sender);

	void ConnectToAnyServer(bool prioSort = true, bool bNoCrypt = false);
	void ConnectToServer(CServer *toconnect, bool multiconnect = false, bool bNoCrypt = false);
	void StopConnectionTry();
	void CheckForTimeout();
	bool RebindServerUDPSocket(const amuleIPV4Address &address);
	void InitServerUDPSocket(amuleIPV4Address &address);

	// safe socket closure and destruction
	void DestroySocket(CServerSocket *pSck);
	bool SendPacket(CPacket *packet, bool delpacket = true, CServerSocket *to = 0);

	// Creteil Begin
	bool IsUDPSocketAvailable() const { return serverudpsocket != NULL; }
	// Creteil End

	// Host the server UDP socket is actually bound to ("[::]" for the dual-stack bind);
	// empty while the lazily created socket does not exist yet.
	wxString ServerUDPSocketBoundHost();

	bool SendUDPPacket(CPacket *packet,
		CServer *host,
		bool delpacket,
		bool rawpacket = false,
		uint16 port_offset = 4);
	bool Disconnect();
	bool IsConnecting() { return connecting; }
	bool IsConnected() { return connected; }
	uint32 GetClientID() { return clientid; }
	CServer *GetCurrentServer();
	// Whether server, a server-list entry, is the one we are connected to.
	bool IsCurrentServer(const CServer *server);
	// The server being connected to while exactly one attempt is running, else nullptr: a
	// multi-server connect tries several at once.
	CServer *GetConnectingServer() const;
	uint32 clientid;
	bool IsLowID() { return ::IsLowID(clientid); }
	void SetClientID(uint32 newid);
	bool IsLocalServer(uint32 dwIP, uint16 nPort);

	void TryAnotherConnectionrequest();
	bool IsSingleConnect() { return singleconnecting; }
	CServerSocket *GetConnectedSocket() const { return connected ? connectedsocket : nullptr; }
	void KeepConnectionAlive();

	//! Asks the connected server to test our TCP port again when something says that it is open and
	//! we have a LowID. Called once a second from CamuleApp::OnCoreTimer.
	void ProcessPortRecheck();
	//! Asks for that test now, in place of the new login that would bring it, unless the server has just
	//! answered one. False when we need the login; it also follows when the server does not answer.
	bool RecheckPortInsteadOfLogin();

	bool AwaitingTestFromIP(uint32 ip);
	bool IsConnectedObfuscated() const;
	//! A login to this server is under way.
	bool IsLoggingInTo(uint32 dwIP, uint16 nPort) const;

#ifdef ENABLE_NAT_TRAVERSAL
	//! Sends OP_NATT_KEEPALIVE from the client UDP socket when connected to a server that
	//! announced SRV_TCPFLG_LOWID_HOLEPUNCH. Called every ~60 s
	//! from CamuleApp::OnCoreTimer -- no new thread.
	//! `regular` is false for the wake burst: only a regular one leaves an IPv6 copy pending (the
	//! server's IPv6 slot lasts 600 s), sent seconds later by ProcessPunchesAndWakes().
	void TrySendLowIdHolePunchKeepalive(bool regular = true);

	//! Target IDs are scoped to a server session, so a reconnect resets this state.
	NatServerHolePunch::PendingRequestSet &LowIdHolePunchPendingRequests()
	{
		return m_lowIdHolePunchPendingRequests;
	}
	NatServerHolePunch::DialBackSchedule &LowIdHolePunchDialBacks() { return m_lowIdHolePunchDialBacks; }
	NatServerHolePunch::IPv6FallbackDialSchedule &LowIdHolePunchIPv6Fallbacks()
	{
		return m_lowIdHolePunchIPv6Fallbacks;
	}
	NatPunch::RecentDuplicates<NatPunch::Hash> &LowIdHolePunchDuplicates()
	{
		return m_lowIdHolePunchDuplicates;
	}
	NatPunch::ActionRateLimiter &RendezvousActionLimiter() { return m_rendezvousActionLimiter; }
	//! Our own 0x60, kept across logins like the shared budget: a server cannot buy more by
	//! dropping us.
	NatPunch::ActionRateLimiter &LowIdHolePunchRequestLimiter() { return m_lowIdHolePunchRequestLimiter; }
	NatServerHolePunch::ExpectedEndpointRegistry &LowIdHolePunchExpectedEndpoints()
	{
		return m_lowIdHolePunchExpectedEndpoints;
	}
	//! Clears the pending requests, expected endpoints and waiting dial backs: called on a new
	//! login, since a previous connection's target IDs mean nothing on a different server.
	void ResetLowIdHolePunchState();
	//! The listed server at that TCP address, when it is not ours, nor one we are logging in to, and
	//! takes a cross-server NAT callback request from us
	//! (NatCallback::ServerTakesForeignCallback()). A server that
	//! lacks only its UDP key is not returned, but its key is recovered for a later request. The
	//! LowID source check calls it too, so a source from such a server, dropped until the key
	//! exists, also brings that server's status ping forward. @a awaitsKey, when given, tells a server
	//! that would take the request once that key exists.
	CServer *ForeignCallbackServer(uint32 serverIp, uint16 serverPort, bool *awaitsKey = nullptr);
	//! Paces every OP_NAT_CALLBACKREQUEST to this server: our requests, their copies and our reverse
	//! callbacks. A server counts them per requester, across all targets.
	NatCallback::ServerRequestPacer &NatCallbackRequestPacer() { return m_natCallbackRequestPacer; }
	//! We announced the wake keepalive at login and this server waits for it, having also
	//! answered our NAT callback opt-in, whose 0x37 it wakes a target with.
	bool IsWakeKeepaliveActive();
	//! 0x37 wakes answered with our keepalive, each waiting for the 0x61 that names its requester.
	NatServerHolePunch::PendingWakeSet<NatCallback::ForwardedCallback> &PendingWakes()
	{
		return m_pendingWakes;
	}
	//! A woken target sends 0x9F at 0, 0.5 and 1 s so the server learns its current UDP port.
	void StartWakeKeepalives();
#ifdef AMULE_NAT_TRAVERSAL
	//! Dials back each punched peer whose delay ran out without a stream from it, and the IPv6
	//! endpoint of each 0x61 whose IPv4 dial brought none. Called about once a second from
	//! CamuleApp::OnCoreTimer.
	void ProcessLowIdHolePunchDialBacks();
	//! Sends the due wake keepalives, and dials the NAT callback way for each wake no 0x61 answered.
	//! Called from every CamuleApp::OnCoreTimer tick, which the 0.5 s burst needs.
	void ProcessPunchesAndWakes();
#endif
#endif

	//! Records that a server's hostname resolved during the current sweep.
	void NoteHostnameResolved() { m_hostnameResolvedThisSweep = true; }

	/**
	 * Whether a resolver has answered since the current sweep began.
	 *
	 * A server whose hostname does not resolve is the commonest way an eD2k server dies, and
	 * pruning it is the point of "remove dead servers" -- but with the link down nothing
	 * resolves, and blaming the whole list for that is what emptied it (issue #887). One server
	 * failing to resolve while others answered is the case that says something about that
	 * server, and this is what separates the two.
	 *
	 * Only a lookup that actually ran counts: most of server.met carries an address already,
	 * and going straight to connect proves nothing about the resolver. Cleared by
	 * StopConnectionTry(), which every sweep ends at, so a connect made outside one is never
	 * judged on an earlier sweep's link.
	 */
	bool HostnameResolvedThisSweep() const { return m_hostnameResolvedThisSweep; }

	/**
	 * Called when a socket has been DNS resolved.
	 *
	 * @param socket The socket object requesting DNS resolution. May or may not refer to a
	 * valid
	 *               object, so check before use.
	 * @param ip The found IP, or zero on error.
	 */
	void OnServerHostnameResolved(void *socket, uint32 ip);

#ifdef ENABLE_IPV6
	//! Sends OP_IPV6_UPDATE on the current server connection when DecideServerIPv6Update() says
	//! to, and keeps CServerSocket::GetLoginIPv6() in step with what was actually sent.
	void UpdateAdvertisedIPv6(const std::optional<CNetworkAddress> &advertised);
	//! A gateway opened an inbound IPv6 pinhole. If the server's dial-back of our address already
	//! failed, the next UpdateAdvertisedIPv6() sends the same address again so that it dials once more.
	void NoteIPv6PinholeOpened();
	//! A gateway closed our pinhole. If the server verified our address, withdraw and resend it so
	//! that it dials again.
	void NoteIPv6PinholeLost();
	//! The connected server's ST_IPV6 (Absent when none is connected or it announced none).
	CNetworkAddress GetConnectedServerIPv6() const;
	//! Sends one OP_GLOBSERVSTATREQ to the IPv6 of @a server, if it is the connected server and
	//! ShouldPingServerOverIPv6() allows. Plain with @a challenge to TCP + 4, or, when
	//! ChooseStatusRoute() says so, the raw crypt ping to TCP + 12 with a challenge of its own.
	//! Besides the IPv4 request, never instead. @a plainFallback
	//! forces the plain fallback route when the 5 s tick asks it, because the connected server's
	//! crypt ping is past its window and unanswered: the tick's clock, before the full window
	//! check of IPv6ObfuscatedCryptPingTimedOut() could flip it.
	void PingServerOverIPv6(const CServer *server, uint32 challenge, bool plainFallback = false);
	//! Whether @a server, not ours, takes a cross-server NAT callback request over IPv6 and we have an
	//! IPv6 to ask from. Asks it for the key of our /64 when that is missing or old, and first for its
	//! description when it gave none yet: true too while that answer is awaited.
	bool PrepareForeignCallbackIPv6(CServer &server);
	//! Whether the IPv6 obfuscated crypt ping in flight went unanswered past its ~20 s window --
	//! the window the IPv4 obfuscated ping gets before its plain fallback (ServerList.cpp). False
	//! when no crypt ping is in flight. ChooseStatusRoute() reads it as the route fallback.
	bool IPv6ObfuscatedCryptPingTimedOut() const;
	//! The 5 s tick's own plain fallback for the connected server's crypt ping: past its window
	//! unanswered and with no plain request in flight, send one plain request (plainFallback).
	void FallbackIPv6CryptPingIfPastWindow();
#endif

#if defined(ENABLE_IPV6) && defined(ENABLE_NAT_TRAVERSAL)
	//! Asks the connected server for its IPv6 status when the obfuscated IPv6 0x9F is due but for
	//! its /64 key or port: one status request over IPv6, at most once per
	//! UDPSERVSTATMINREASKTIME. The keepalive route calls it, and a login arms the route right
	//! away, so the ask also covers the start.
	void TryReaskIPv6ServerStatus(
		const NatServerHolePunch::IPv6KeepaliveFacts &facts, const CServer &server);
#endif

private:
	//! Whether the connected server takes OP_RECHECKFIREWALL and can turn our LowID into a HighID.
	bool MayRecheckPort();
	void SendPortRecheck();

	bool connecting;
	bool singleconnecting;
	bool connected;
	int8 max_simcons;
	bool m_bTryObfuscated;
	bool m_recurseTryAnotherConnectionrequest;
	//! See HostnameResolvedThisSweep(); reset as each sweep starts.
	bool m_hostnameResolvedThisSweep;
	CServerSocket *connectedsocket;
	CServerList *used_list;
	CServerUDPSocket *serverudpsocket;

	// list of currently opened sockets
	typedef std::list<CServerSocket *> SocketsList;
	SocketsList m_lstOpenSockets;
	CTimer m_idRetryTimer;

	ServerSocketMap connectionattemps;

#ifdef ENABLE_NAT_TRAVERSAL
	NatServerHolePunch::PendingRequestSet m_lowIdHolePunchPendingRequests;
	NatServerHolePunch::DialBackSchedule m_lowIdHolePunchDialBacks;
	NatServerHolePunch::IPv6FallbackDialSchedule m_lowIdHolePunchIPv6Fallbacks;
	NatPunch::RecentDuplicates<NatPunch::Hash> m_lowIdHolePunchDuplicates;
	NatPunch::ActionRateLimiter m_rendezvousActionLimiter;
	NatPunch::ActionRateLimiter m_lowIdHolePunchRequestLimiter{
		NatServerHolePunch::kMaxRequestsPerWindow
	};
	NatServerHolePunch::ExpectedEndpointRegistry m_lowIdHolePunchExpectedEndpoints;
	NatServerHolePunch::PendingWakeSet<NatCallback::ForwardedCallback> m_pendingWakes;
	NatServerHolePunch::KeepaliveBurst m_holePunchKeepaliveBurst;
	NatCallback::ServerRequestPacer m_natCallbackRequestPacer =
		NatCallback::MakeNatCallbackRequestPacer();
	//! Last IPv4 proof 0x9F and the IPv6 copy owed to a regular one. Reset by
	//! ResetLowIdHolePunchState() (every login) and by Disconnect().
	std::optional<uint64> m_lastIPv4ProofKeepaliveMs;
	bool m_ipv6KeepalivePending = false;
	//! When the IPv6 status reask for the /64 key last went out (GetTickCount64()), empty when
	//! none this login: ResetLowIdHolePunchState() resets it, so the first keepalive after a login
	//! asks at once, and UDPSERVSTATMINREASKTIME paces the asks between them.
	std::optional<uint64> m_lastIPv6StatusReaskMs;
	void TrySendPendingIPv6Keepalive(uint64 now);
	NatServerHolePunch::KeepaliveFacts CurrentKeepaliveFacts(const CServer &server);
	bool m_holePunchKeepaliveAwaitsServerKey = false;
	uint64 m_nextAwaitedServerKeyCheck = 0;
	//! Sends the keepalive again, obfuscated, once the server's missing UDP key arrives.
	void RetryKeepaliveAwaitingServerKey();
	// Fixed at login, so a setting changed mid-session cannot claim what the server was not told.
	bool m_announcedWakeKeepalive = false;
#endif
#ifdef ENABLE_IPV6
	//! ShouldPingServerOverIPv6() for a server at @a serverIPv6, ours or another.
	bool CanPingServerIPv6(const CNetworkAddress &serverIPv6) const;
	void SendIPv6Update(const SServerIPv6UpdateDecision &decision);
#endif
};

#endif // SERVERCONNECT_H
// File_checked_for_headers
