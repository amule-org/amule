//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2011-2026 Stu Redman ( https://amule-org.github.io )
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

#ifndef LIBSOCKET_H
#define LIBSOCKET_H

#include "StreamTransport.h" // IStreamTransport and its event sink
#include "Types.h"
#include <atomic> // The transport's receive-event latch
#include <memory> // shared_ptr for CAsioUDPSocketImpl ownership
class amuleIPV4Address;
class CMuleUDPSocket;

// Socket flags (unused in ASIO implementation, just provide the names)
enum
{
	MULE_SOCKET_NONE,
	MULE_SOCKET_NOWAIT_READ,
	MULE_SOCKET_NOWAIT_WRITE,
	MULE_SOCKET_NOWAIT,
	MULE_SOCKET_WAITALL_READ,
	MULE_SOCKET_WAITALL_WRITE,
	MULE_SOCKET_WAITALL,
	MULE_SOCKET_BLOCK,
	MULE_SOCKET_REUSEADDR,
	MULE_SOCKET_BROADCAST,
	MULE_SOCKET_NOBIND
};
typedef int muleSocketFlags;

// Socket events (used for proxy notification)
enum
{
	MULE_SOCKET_CONNECTION,
	MULE_SOCKET_INPUT,
	MULE_SOCKET_OUTPUT,
	MULE_SOCKET_LOST
};

// Which address families a listening socket binds for. Scoped so a string literal passed for the
// bind-interface overload of CLibSocketServer cannot convert to it.
enum class ListenerFamilies
{
	FromAddress, // Exactly the family of the given address
	FromPolicy   // Widen the IPv4 wildcard per AddressFamilyPolicy::Configured()
};

// Abstraction class for a library TCP socket: either a wxSocket or an ASIO socket.

// Client TCP socket
class CLibSocket : public IStreamTransportEvents
{
	friend class CAsioSocketImpl;
	friend class CAsioSocketServerImpl;

public:
	CLibSocket(int flags = 0);
	virtual ~CLibSocket();

	// wx Stuff
	void Notify(bool);
	bool Connect(const amuleIPV4Address &adr, bool wait);
#ifdef ENABLE_IPV6
	// IPv4 and IPv4-mapped targets are refused here; they keep using Connect().
	bool ConnectIPv6(const CNetworkAddress &target, uint16 port, bool wait);
#endif
	// Bound the synchronous connect to `ms` milliseconds (0 = no bound, the default). Only
	// affects the blocking connect path used by the synchronous EC clients (amulecmd); the
	// async path is unaffected.
	void SetConnectTimeout(int ms);
	bool IsConnected() const;
	bool IsOk() const;
	void SetLocal(const amuleIPV4Address &local);
	uint32 Read(void *buffer, uint32 nbytes);
	uint32 Write(const void *buffer, uint32 nbytes);
	void Close();
	void Destroy();

	// Swap in a fresh asio socket impl on this same wrapper, so the socket can be re-connected
	// after a loss WITHOUT recreating the CLibSocket -- and therefore without invalidating any
	// pointer the app still holds to us, the remote GUI pinning its CRemoteConnect in every
	// container. The outgoing impl is detached race-safely first.
	void ResetForReconnect();

	// Get last error, 0 == no error
	int LastError() const;

	// not supported
	void SetFlags(int) {}
	void Discard() {}
	bool WaitOnConnect(long, long) { return true; }
	bool WaitForWrite(long, long) { return true; }
	bool WaitForRead(long, long) { return true; }

	// new Stuff

	// Check if socket is currently blocking for read or write
	bool BlocksRead() const;
	bool BlocksWrite() const;
	// Milliseconds since the send that refused a write finished, once; 0 if none did or for a
	// transport.
	uint64 TakeSendWakeDelay();

	// Show we're ready for another event
	void EventProcessed();

	// Get IP of client
	const wxChar *GetIP() const;

	// True if Destroy() has been called for socket
	bool IsDestroying() const;

	// Get/set proxy state
	bool GetProxyState() const;
	void SetProxyState(bool state, const amuleIPV4Address *adr = 0);

	// Get peer address (better API than wx)
	wxString GetPeer();
	// Socket ingress canonicalizes mapped IPv4; native IPv6 retains its scope.
	CNetworkAddress GetPeerAddress();
	// Legacy ed2k IPv4 narrowing; native IPv6 has no uint32 representation.
	uint32 GetPeerInt();

	// Turn on TCP keepalive with per-socket timings, so a half-open connection (peer gone,
	// FIN/RST lost or never sent) is torn down at the TCP layer instead of sitting idle
	// forever. Used by the EC sockets on both ends, the eD2k server socket and Kad buddy links. Effective
	// only on POSIX (TCP_KEEPIDLE / TCP_KEEPINTVL / TCP_KEEPCNT) and Windows
	// (SIO_KEEPALIVE_VALS, where only idle and interval are settable). No-op if the
	// underlying socket is not open.
	void EnableTcpKeepalive(int idleSec, int probeIntervalSec, int probeCount);

	// Turn off Nagle. Every TCP socket gets this once connected or accepted: aMule writes whole
	// messages, and with Nagle the last part-filled segment of each one waits until the peer
	// acknowledges the rest, which the peer's delayed-ACK timer holds back. On a download that
	// costs about a round trip per 180 KB block. No-op if the underlying socket is not open.
	void EnableTcpNoDelay();
	//! Whether Nagle is off; false if the socket is not open.
	bool GetTcpNoDelay() const;

	// Bytes the kernel still holds for this TCP socket: written but not yet acknowledged by the
	// peer, unsent ones included. False for an attached transport and where the platform has no
	// such query (Linux, macOS and the BSDs with FIONWRITE have one; Windows does not).
	bool GetQueuedSendBytes(uint64 &bytes) const;

	// Handlers
	virtual void OnConnect(int) {}
	virtual void OnSend(int) {}
	virtual void OnReceive(int) {}
	// The int argument is unused: it exists to give the CLibSocket-layer hook a different
	// signature from CECSocket::OnLost(), so a class multi-inheriting from both (CECMuleSocket)
	// can override this one unambiguously and forward. Without that, the Asio reactor's EOF-on-
	// read dispatch lands on the empty CLibSocket::OnLost{} instead of the real overrides.
	virtual void OnLost(int) {}
	virtual void OnProxyEvent(int) {}

	/**
	 * Hands this socket's stream over to a transport that is not asio.
	 *
	 * Every stream accessor below then answers from it. That has to be all of
	 * them: none are virtual here, in CEncryptedStreamSocket or in CEMSocket,
	 * so one left unrouted resolves statically to the asio socket and reports
	 * on a stream nobody is using -- which is how CEMSocket::Send()'s !IsOk()
	 * arm would stay dead after wiring.
	 */
	void AttachTransport(std::unique_ptr<IStreamTransport> transport);

	//! True while a transport owns this socket's stream.
	bool HasTransport() const { return m_transport != nullptr; }

	//! Turns stream events into the socket events aMule already raises.
	//! Offers an attached transport's queue. Main thread only.
	void FlushTransport();

	//! The attached transport, or null. For owners that must configure it.
	IStreamTransport *GetTransport() const { return m_transport.get(); }

	void OnStreamConnected() override;
	void OnStreamReadable() override;
	void OnStreamWritable() override;
	void OnStreamLost() override;
	void OnFlushRequested() override;

#ifdef ENABLE_IPV6

protected:
	// For a subclass that refuses an IPv6 connect itself, so the refusal still reaches OnConnect().
	bool RefuseConnectIPv6(const CNetworkAddress &target, uint16 port);
#endif

private:
	// Replace the internal socket. Takes ownership of the passed shared_ptr.
	void LinkSocketImpl(std::shared_ptr<class CAsioSocketImpl>);

	// Owned: outlives nothing and is closed by Destroy() before the asio
	// wrapper goes, so a libutp callback cannot arrive after teardown.
	std::unique_ptr<IStreamTransport> m_transport;
	// GetIP() hands back a borrowed pointer, so the text has to outlive the
	// call. Written once at attach; never from a const accessor.
	wxString m_peerText;
	// A transport has no asio buffer to re-announce, so the bridge posts the next receive event
	// itself, once at a time, as the asio socket does.
	void PostTransportReadEvent();
	std::atomic<bool> m_transportReadEventPending{ false };
	//! The transport ended with bytes still unread; the reader learns of the end after them.
	std::atomic<bool> m_transportLostDeferred{ false };

	// shared_ptr so the asio impl can outlive this wrapper for as long as any in-flight async
	// callback still holds a shared_from_this() ref. Required to fix the wake-from-sleep use-
	// after-free crash (issue #384).
	std::shared_ptr<class CAsioSocketImpl> m_aSocket;
	void LastCount();   // No. We don't have this. We return it directly with Read() and Write()
	bool Error() const; // Only use LastError
};

// TCP socket server
class CLibSocketServer
{
public:
	CLibSocketServer(const amuleIPV4Address &adr,
		int flags,
		ListenerFamilies families = ListenerFamilies::FromAddress);
	// Bind the acceptor to a specific network interface (empty = any), independent of the
	// global bind-to-interface pin set via SetSocketBindInterface(). Used by the EC listener so
	// external-control traffic can live on a different interface than ed2k/Kad.
	CLibSocketServer(const amuleIPV4Address &adr, int flags, const wxString &bindInterface);
	virtual ~CLibSocketServer();
	// Accepts an incoming connection request, and creates a new CLibSocket object which represents the
	// server-side of the connection.
	CLibSocket *Accept(bool wait = true);
	// Accept an incoming connection using the specified socket object.
	bool AcceptWith(CLibSocket &socket, bool wait);

	virtual void OnAccept() {}

	bool IsOk() const;
	// Host the acceptor is actually bound to ("[::]" for IPv6, dotted quad for IPv4, empty when
	// not listening); a policy-following listener can bind a different family than requested.
	wxString BoundHost() const;
	// Replace only the listening acceptor. Existing accepted CLibSocket instances remain
	// independent and continue their connections.
	bool Rebind(const amuleIPV4Address &adr);

	void Close();

	// Not needed here
	void Discard() {}
	bool Notify(bool) { return true; }

	// new Stuff

	// Do we have a socket available if AcceptWith() is called ?
	bool SocketAvailable();

private:
	// shared_ptr for the same reason as CLibSocket::m_aSocket -- pending
	// async_accept completions must keep the impl alive past wrapper death.
	std::shared_ptr<class CAsioSocketServerImpl> m_aServer;
	// Kept here because Rebind() replaces m_aServer.
	ListenerFamilies m_listenerFamilies;
};

// UDP socket
class CLibUDPSocket
{
	friend class CAsioUDPSocketImpl;

public:
	// The handler comes in here because the first read is posted before the constructor returns.
	// allowIPv6Widening is an opt-in (default false): a socket that needs the dual-stack IPv6
	// wildcard bind the family policy would otherwise allow passes true (CClientUDPSocket does,
	// because Kad sends through it); CServerUDPSocket does not, ed2k servers being IPv4-only.
	CLibUDPSocket(amuleIPV4Address &address,
		int flags,
		CMuleUDPSocket *handler,
		bool allowIPv6Widening = false);
	virtual ~CLibUDPSocket();

	// wx Stuff
	bool IsOk() const;
	//! The receive buffer the system granted, in bytes, as asio reports it (on Linux, without
	//! the kernel's doubling); 0 if unknown.
	int GetReceiveBufferBytes() const;
	//! Host the socket is actually bound to ("[::]" for the dual-stack bind, dotted quad for
	//! IPv4, empty when not up); a policy-following bind can use a different family than
	//! requested.
	wxString BoundHost() const;
	virtual uint32 RecvFrom(CNetworkAddress &addr, uint16 &port, void *buf, uint32 nBytes);
	//! Whether a received datagram waits for the next RecvFrom().
	bool HasQueuedDatagram();
	virtual uint32 SendTo(const amuleIPV4Address &addr, const void *buf, uint32 nBytes);
	//! Sends to a destination of either family, straight to the socket: a native IPv6 target goes
	//! out of an IPv6 bind as it is. Not an overload of SendTo(), which CDatagramSocketProxy
	//! overrides and so hides, and it does not pass through a SOCKS5 relay, which carries IPv4 only:
	//! the caller must not use it for IPv6 over a proxy (CMuleUDPSocket::SendTo() does not).
	//! Returns the bytes taken, 0 for an absent address.
	//! @a pinnedSource, when present and the destination is IPv6, is the source the datagram must
	//! leave with (IPV6_PKTINFO ancillary data, per datagram), because the receiver derives the
	//! obfuscation key from it. If the system cannot send from it, the datagram is dropped and
	//! logged, never sent from another source. Absent: the system chooses, as it always did.
	uint32 SendToAddress(const CNetworkAddress &address,
		uint16 port,
		const void *buf,
		uint32 nBytes,
		const CNetworkAddress &pinnedSource = CNetworkAddress::Absent());
	int LastError() const;
	void Close();
	void Destroy();

	// Not needed here
	bool Notify(bool) { return true; }

	// Check whether the socket is currently blocking for write. We apparently have block in wx,
	// at least we handle it in MuleUDPSocket, but it makes no sense: a packet is sent to an IP
	// in the background, and either that works after some time or it does not. There is no
	// block.
	bool BlocksWrite() const { return false; }

private:
	// shared_ptr so the asio impl can outlive this wrapper for as long as any in-flight async
	// callback still holds a shared_from_this() ref. Required to fix the wake-from-sleep use-
	// after-free crash (issue #384).
	std::shared_ptr<class CAsioUDPSocketImpl> m_aSocket;
	void LastCount();   // block this
	bool Error() const; // Only use LastError
};

// ASIO event loop
class CAsioService
{
public:
	CAsioService();
	~CAsioService();
	void Stop();

private:
	class CAsioServiceThread *m_threads;
};

// Set the network interface every socket binds its egress to (empty = system default). Pushed in by
// the core from thePrefs::GetNetworkInterface() so this socket library stays independent of
// CPreferences. Takes effect for sockets opened after the call.
void SetSocketBindInterface(const wxString &iface);

// Whether a listener that follows the address-family policy may widen the IPv4 wildcard to IPv6.
// The core turns it off when a configured bind address did not parse and the wildcard is only the
// fallback: binding every IPv6 address would be wider than the user asked.
void SetListenerWidening(bool allowed);

#ifdef ENABLE_IPV6
// Set the IPv6 address we advertise to peers (absent = none), which outbound IPv6 connections then
// leave from; see PeerAddressing::OutboundIPv6Source(). Pushed in by the core for the same reason as
// SetSocketBindInterface(). Takes effect for connections started after the call.
void SetSocketAdvertisedIPv6(const CNetworkAddress &advertised);
// Set the local IPv6 the core chose (SelectedLocalIPv6(), absent = none), which NAT-T datagrams are
// keyed on and pinned to when nothing is advertised (PeerAddressing::NatTSourceIPv6()). Independent of
// the advertised one.
void SetSocketLocalIPv6(const CNetworkAddress &chosen);
#endif
// The address last set, absent if none or without ENABLE_IPV6. Safe from any thread: the throttler
// thread reads it to key client UDP, under CMuleUDPSocket::m_mutex (a leaf lock, see its definition).
// Unlike the core's AdvertisedIPv6ForPeers() it has no side effect: no log, no server notice.
CNetworkAddress GetSocketAdvertisedIPv6();
// The address last set by SetSocketLocalIPv6(); absent if none or without ENABLE_IPV6. Safe from any
// thread, under the same leaf lock as GetSocketAdvertisedIPv6().
CNetworkAddress GetSocketLocalIPv6();

// Outcome of validating the configured bind interface, so the core can report
// it once at startup instead of discovering it silently per socket.
enum BindInterfaceStatus
{
	BindIface_Empty,      // no interface configured (default)
	BindIface_OK,         // resolves and binds
	BindIface_NotFound,   // name/index does not match any interface
	BindIface_Denied,     // bind needs a privilege we don't have (Linux CAP_NET_RAW)
	BindIface_Unsupported // platform can't bind, or another error
};

// Validate the configured bind interface on a throwaway socket. Lets the core warn the user (not
// found, permission denied) before any real socket opens, rather than leaving traffic silently
// unbound.
BindInterfaceStatus TestSocketBindInterface(const wxString &iface);

// Bind an already-open raw socket to the given interface, reusing the exact same per-platform logic
// as aMule's own sockets -- for non-asio sockets such as libcurl's, via CURLOPT_SOCKOPTFUNCTION.
// The fd is passed as uintptr_t so a Windows SOCKET survives without truncation.
bool BindRawSocketToInterface(uintptr_t fd, const wxString &iface);

#endif /* LIBSOCKET_H */
