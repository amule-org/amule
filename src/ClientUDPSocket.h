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

#ifndef CLIENTUDPSOCKET_H
#define CLIENTUDPSOCKET_H

// AMULE_UTP_TRANSPORT, AMULE_QUIC_TRANSPORT and AMULE_NAT_TRAVERSAL change this header and are
// defined only for amule and amuled. A shared library unit would see another layout than the
// binary it links into.
#ifdef AMULE_LIBRARY_UNIT
#error "ClientUDPSocket.h depends on the amule/amuled transport defines; compile this unit in those targets"
#endif

class CUpDownClient;
class CServer;
class CMD4Hash;

#include "DirectNatTPolicy.h" // Needed for SServedStats
#include "KadCallbackCrypt.h" // Needed for Pending, SentReasks
#include "MuleUDPSocket.h"
#include "NatRendezvousProtocol.h"  // Needed for CSentEndpointHints
#include "ReservedProtocolFrames.h" // Needed for CFrameLogThrottle
#include "SourceRoutePolicy.h"      // Needed for EConnectionOpener

#include <array>
#include <initializer_list>
#include <memory>
#include <cstdint>

// NAT-T over IPv6, for either transport: both registries of expected peers take a native IPv6.
#if defined(ENABLE_IPV6) && defined(AMULE_NAT_TRAVERSAL)
#define AMULE_NAT_IPV6_PUNCH
#endif
#ifdef AMULE_NAT_TRAVERSAL
#include "NatCallback.h"
#include "NatRendezvousPolicy.h" // Needed for CServedRendezvousGate
#include "NatPunch.h"            // Needed for VouchedPeer, RendezvousPath
// Needed for AdmitsRendezvousPeer, IPv6PunchBursts, and the 0x11 handoff: its rule, its builder,
// IPv6HandoffRepeats and IPv6HandoffDue, which the declarations below name.
#include "NatPunchIPv6.h"
#endif

#ifdef AMULE_UTP_TRANSPORT
#include "UtpContext.h"
#include "UtpStreamAcceptor.h"
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_NAT_TRAVERSAL)
#include "UtpDialPolicy.h" // Needed for ServerSeenUdpPort
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
#include "NatKeyFrame.h"
#include "NatSourceEcho.h"
#include "UdpObfuscationPolicy.h" // Needed for CVerifiedStreamKeyIPs
#include <mutex>
#endif
#ifdef AMULE_QUIC_TRANSPORT
#include "QuicContext.h"
#include "QuicNgtcp2Adapter.h"
#include "NatRendezvousPolicy.h"
#include "QuicStreamAcceptor.h"
#include "QuicCapsRequestLedger.h"
#include "QuicCapabilityCache.h"
#endif
#if defined(AMULE_QUIC_TRANSPORT) || defined(AMULE_NAT_TRAVERSAL)
#include "FineTick.h"
#include "Timer.h"
#endif
#if defined(AMULE_NAT_TRAVERSAL) && defined(AMULE_QUIC_TRANSPORT)
#include "ClientRef.h" // Needed for a safe CAPS-holdoff owner reference
#include <vector>
#endif
#ifdef ENABLE_NAT_TRAVERSAL
namespace NatCallback
{
struct ForwardedCallback;
}
#endif
class CClientTCPSocket;

class CClientUDPSocket : public CMuleUDPSocket
#ifdef AMULE_UTP_TRANSPORT
,
			 private IUtpDatagramSink
#endif
{
public:
	CClientUDPSocket(const amuleIPV4Address &address, const CProxyData *ProxyData = NULL);
	bool Rebind(const amuleIPV4Address &address);
	//! We sent a server a NAT callback request (0xA6): its target dials us, perhaps before we are
	//! told who it is, so AdmitsNatTDial() takes any IPv4 dial for a while.
	void AwaitNatCallbackDial();
	//! We sent a Kad node a type 6 record that invites a direct uTP or QUIC dial
	//! (InvitesDirectNatTDial()): AdmitsNatTDial() takes any IPv4 dial for as long as the node keeps it.
	void NoteDirectNatTInvitation();
	//! A control message our own Kad buddy forwarded in OP_REASKCALLBACKTCP, from the requester the
	//! buddy saw at @a ip (network order) and @a udpPort. @a body starts at the all-zero file hash
	//! that stands where a reask has its file hash; the opcode after it says what it is: 0xA0 a
	//! rendezvous, 0xAD the crypt fields of a Kad callback. Any other is dropped.
	void HandleForwardedControl(uint32 ip, uint16 udpPort, const uint8_t *body, size_t size);
	//! An OP_CALLBACK from our buddy, for the requester at @a ip (network order) and @a tcpPort.
	//! @a body is the whole OP_CALLBACK; @a buddyRelays: the buddy set bit 12, so a callback without
	//! the crypt fields means the requester sent none.
	void AnswerKadCallback(uint32 ip, uint16 tcpPort, const uint8_t *body, size_t size, bool buddyRelays);
	//! As a requester that requires obfuscation, or of a target that does: the 0xAD reask with our
	//! crypt fields, through the target's buddy, which may rebuild the callback request without
	//! them. Sent before the request. @a buddyID is the stored form; @a targetIPs (network order, 0
	//! for none) let the OP_FILENOTFOUND a target without the extension answers keep the source.
	void SendKadCallbackCrypt(const uint8_t *buddyID,
		uint32 buddyIP,
		uint16 buddyPort,
		const CMD4Hash &fileHash,
		std::initializer_list<uint32> targetIPs);
	//! The NAT-T transport bits (0x80 uTP, 0x40 QUIC) this node serves a forwarded rendezvous with.
	//! Our 0x51 (KADEMLIA_FINDBUDDY_REQ) declares exactly these and HandleForwardedRendezvous()
	//! arms exactly these, so we never claim a transport the handler would drop. 0 without NAT
	//! traversal or while the socket is closed; uTP only while it is available.
	uint8_t ServedNatTTransports();
	//! The IPv6 source and port our NAT-T datagrams leave from. Nullopt behind a proxy, and without
	//! an IPv6, a transport that runs over it, or the IPv6 punch in this build.
	std::optional<NatRendezvous::RequesterEndpointHint> OwnNatTEndpointIPv6();
	//! What our buddy passes on to a requester with its hint: our IPv6 NAT-T endpoint. Empty
	//! without one.
	std::vector<uint8_t> OwnServedBlock();
	//! An OP_DIRECTCALLBACKREQ (0x95) from @a ip, @a udpPort whose options byte names the NAT-T
	//! transports in @a sharedTransports that we serve: no TCP dial-back. Counted under
	//! natt.direct.served in every build; only a build with the punch schedule acts on it: it
	//! expects the sender and punches its packet source, and the sender dials.
	//! @a userHash points at the 16 bytes the sender claims; @a connectOptions is its options byte.
	void HandleDirectNatTCallback(uint32 ip,
		uint16 udpPort,
		const uint8_t *userHash,
		uint8_t connectOptions,
		uint8_t sharedTransports);
	const DirectNatT::SServedStats &DirectServedStats() const { return m_directServedStats; }
	const DirectNatT::SRequestedStats &DirectRequestedStats() const { return m_directRequestedStats; }
	//! A refresh moved @a served's UDP port: requesters we hinted it to in the last 3 s get the new
	//! one (ModderMule/emule-qt#281).
	void ResendMovedEndpointHints(const CUpDownClient &served);
#ifdef AMULE_UTP_TRANSPORT
	~CClientUDPSocket() override;
	void Close() override;
	void TickUtp();
	IUtpContext *GetUtpContext() { return &m_utp; }
#endif
#ifdef AMULE_NAT_TRAVERSAL
	//! @a kadRendezvous: the endpoint came from a rendezvous we asked a Kad source's buddy for.
	bool DialRendezvousPeer(uint32 ip,
		uint16 tcpPort,
		uint16 udpPort,
		const NatPunch::VouchedPeer &peer,
		bool kadRendezvous = false);
	//! Dials a Kad rendezvous target at @a ip and @a udpPort: where its punch came from, or one of
	//! the endpoints it is known at.
	bool DialKadRendezvousTarget(
		const NatRendezvous::SKadRendezvousTarget &target, uint32 ip, uint16 udpPort);
	//! Starts the punch schedule for one peer and sends what is already due: the endpoint a 0x61, a
	//! cross-server 0xA7 answer, a keepalive wake or a Kad rendezvous named, every 100 ms for 0.5 s,
	//! then @a knownPorts and the port sweep one port per step (PunchScheduleSet). The hash of
	//! @a peer, when the rendezvous named one, lets the peer's hello end the schedule; its crypt
	//! options decide how the punches leave (SendNatTPacket()). None starts under "require" when
	//! they cannot be obfuscated. Returns whether the schedule started.
	bool StartPunchSchedule(const NatPunch::IPv4 &peerIP,
		uint16 udpPort,
		uint64 now,
		NatPunch::RendezvousPath path,
		const NatPunch::VouchedPeer &peer,
		const std::vector<uint16> &knownPorts = {},
		bool inheritedSweep = false);
	//! PunchScheduleSet::TransferableSweep() of this endpoint's schedule, for a path that replaces it.
	bool TransferableLowIdHolePunchSweep(const NatPunch::IPv4 &peerIP, uint16 udpPort) const
	{
		return m_punchSchedules.TransferableSweep(peerIP, udpPort);
	}
#ifdef AMULE_NAT_IPV6_PUNCH
	//! Starts the burst of OP_HOLEPUNCH to the IPv6 endpoint @a path's rendezvous named, replacing
	//! the one that endpoint had, and sends what is already due. No sweep: an IPv6 address has no
	//! port to remap. Nothing starts for an endpoint NatPunch::ShouldPunchIPv6() refuses. The hash
	//! of @a peer, when the rendezvous named one, keys the punches as it does the IPv4 ones.
	void StartIPv6Punch(const CNetworkAddress &address,
		uint16 port,
		uint64 now,
		NatPunch::RendezvousPath path,
		const NatPunch::VouchedPeer &peer);
	//! The requester's NAT-T dial to the IPv6 endpoint a 0x61 or a 0x11 handoff named, which needs
	//! no TCP port: the temporary client has the address and a LowID. Only the requester calls it. True
	//! when the dial started: NatPunch::IPv6DialRefusalOf() let it through and
	//! CUpDownClient::TryNatTDial() then began it.
	bool DialRendezvousPeerIPv6(
		const CNetworkAddress &address, uint16 udpPort, const NatPunch::VouchedPeer &peer);
	//! The served node's handoff to the IPv6 endpoint a forwarded 0xA0 named: when
	//! NatPunch::IPv6HandoffRefusalOf() lets it through, the endpoint is expected and punched as
	//! the IPv4 handling does, and a 0x11 (OP_NATT_FRAME_IPV6HANDOFF) frame naming our own IPv6
	//! endpoint repeats every NatPunch::IPv6HandoffRepeats::kHandoffIntervalMs until the
	//! requester's link, QUIC or uTP, comes up or the punch window ends. @a requesterIPv4 is the network
	//! order the buddy saw the requester at; @a sharedTransports is what both sides declared. We
	//! never dial it.
	void StartIPv6Handoff(const CNetworkAddress &address,
		uint16 port,
		uint64 now,
		uint32 requesterIPv4,
		uint8_t sharedTransports,
		const NatPunch::VouchedPeer &peer);
	//! Sends one due 0x11 handoff frame to @a due, keyed with its crypt hash when it has one, and
	//! counts it under buddy.own.rendezvous.
	void SendIPv6Handoff(const NatPunch::IPv6HandoffDue &due);
#endif
	//! The punch schedule's own tick, every kPunchTimerPeriodMs while a punch is owed sooner than
	//! the next core tick.
	void TickPunchFine();
	//! Sends and expires our NAT callback and Kad rendezvous requests. Called from every
	//! CamuleApp::OnCoreTimer tick.
	void TickNatT();
	//! Starts the requester side of a Kad buddy rendezvous for @a target: expects and punches its
	//! Kad endpoint, then asks its buddy (0x94 carrying 0xA0) now and twice more, 5 s apart. False
	//! when the target is not allowed, or an attempt, a cooldown or a no-rendezvous mark holds it.
	bool StartKadRendezvous(const NatRendezvous::SKadRendezvousTarget &target);
	//! One OP_DIRECTCALLBACKREQ to a type 6 source of a direct attempt, with the shared NAT-T bits.
	void SendDirectNatTRequest(const NatRendezvous::SKadRendezvousTarget &target);
	//! Sends what the requester attempts owe: the repeats of the ask, the one dial of the target's
	//! Kad endpoint when no punch came, and the end of an attempt that took too long.
	void TickKadRendezvous(uint64 now);
	//! A hint (0xAA) from @a ip, @a port: when it is the buddy of a target we asked for, the
	//! target's endpoint moves to the hinted one, which we expect and punch (emule-qt#281).
	void HandleEndpointHint(uint32 ip, uint16 port, const uint8_t *data, size_t size);
	//! An OP_NATT_FRAME_FAILED from @a ip, @a port: when it answers one of our requester attempts,
	//! that attempt ends now instead of timing out, and its punches stop.
	void HandleNatTFailure(const uint8_t *payload, size_t length, uint32 ip, uint16 port);
	//! Sends the punches and sweeps that have come due. Called from every OnCoreTimer tick.
	void SendDuePunches(uint64 now);
	//! Forgets the punches the server paths owe; the sweep budget is kept, so a server cannot buy
	//! more sweeps by dropping us.
	void ResetServerPunchSchedules();
	//! Dials the forwarded endpoint, unless ChooseForwardedCallbackAction() says otherwise.
	//! Returns whether a dial started.
	bool DialNatCallbackPeer(const NatCallback::ForwardedCallback &callback);
	//! A TCP 0x37 forward: a wake answered with our keepalive when ShouldAnswerWakeWithKeepalive()
	//! says so, anywhere else the NAT callback, dialled at once.
	void HandleForwardedCallback(const NatCallback::ForwardedCallback &callback);
	bool IsNatCallbackCoolingDown(const NatCallback::CallbackFailureKey &key);
	void RecordNatCallbackFailure(const NatCallback::CallbackFailureKey &key);
	void ClearNatCallbackFailure(const NatCallback::CallbackFailureKey &key);
	bool IsNatCallbackRendezvousActive(const NatCallback::CallbackFailureKey &key) const;
	void CompleteNatCallbackRendezvous(const NatCallback::CallbackFailureKey &key);
	//! Statistics: a server-coordinated rendezvous we act on, counted once per peer.
	void NoteRendezvousAttempt(NatPunch::RendezvousPath path,
		uint32 ip,
		const std::array<std::uint8_t, 16> *peerHash,
		bool countAttempt = true);
	//! The IPv6 address of a rendezvous just noted, so a stream accepted from it names that rendezvous.
	void NoteRendezvousIPv6(NatPunch::RendezvousPath path,
		const std::array<std::uint8_t, 16> &peerHash,
		const CNetworkAddress &address)
	{
		m_rendezvousOutcomes.NoteIPv6(path, peerHash, address);
	}
	//! Statistics: we sent a NAT callback request for this target, which counted the attempt.
	void NoteNatCallbackRequested(uint32 targetId);
	//! No reverse forward from @a targetId has answered our latest request for it yet.
	bool AwaitsReverseNatCallback(uint32 targetId) const;
	//! Sends our endpoint back to @a key's requester, a reverse OP_NAT_CALLBACKREQUEST, through the
	//! server's pacer and ahead of our own requests.
	NatCallback::ERequestSend SendNatCallbackRequest(const NatCallback::CallbackFailureKey &key);
	//! Statistics: a verified hello on a stream to or from a rendezvous peer, on either side.
	//! Returns whether it completed a rendezvous, which was then counted. @a streamPeer is the
	//! stream's own remote address: the hello's hash is self-reported, so it keys the IPv6 handoff
	//! repeats the hello stops — the requester's own IPv4 (@a ip) or the vouched IPv6 host — and a
	//! peer claiming a vouched requester's hash from another address stops none of that requester's.
	bool NoteRendezvousHello(
		uint32 ip, const std::array<std::uint8_t, 16> &peerHash, const CNetworkAddress &streamPeer);
	//! A uTP stream, a QUIC CAPS request we answer or a QUIC handshake from @a ip:@a port reached
	//! us: PunchScheduleSet::CancelDialIn().
	void NoteRendezvousDialIn(uint32 ip, uint16 port);
	//! Asks a LowID source's own server, not ours, to wake it (ed2k-server 0.9.86). False when our
	//! per-server limit, a pending request or the target's cooldown holds it back.
	bool SendForeignNatCallbackRequest(CServer *server,
		uint32 targetId,
		uint8_t ourCrypt,
		uint16 sourceTcpPort,
		const std::optional<NatPunch::Hash> &knownHash,
		unsigned maxTargets = NatCallback::kForeignTargetsPerWindow);
#endif
#ifdef AMULE_NAT_IPV6_PUNCH
	//! The same request over IPv6, to the address @a server describes. False too while the key for our
	//! /64 is missing (CServerConnect::PrepareForeignCallbackIPv6()).
	bool SendForeignNatCallbackRequestIPv6(const CServer &server,
		uint32 targetId,
		uint8_t ourCrypt,
		const std::optional<NatPunch::Hash> &knownHash);
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	//! A rendezvous says this peer is about to contact us from this UDP endpoint; only such an
	//! endpoint may announce a QUIC key frame, or be answered with ours. When supplied, its
	//! server-vouched hash is authoritative.
	void ExpectNatTPeer(
		uint32_t ip, uint16_t udpPort, const std::array<uint8_t, 16> *vouchedHash = nullptr);
	//! As above for a peer that may be native IPv6; the uTP and QUIC registries record such a peer.
	void ExpectNatTPeer(const CNetworkAddress &address,
		uint16_t udpPort,
		const std::array<uint8_t, 16> *vouchedHash = nullptr);
	//! Whether a rendezvous announced this endpoint in the last 30 s, so its stream is one we
	//! asked for.
	bool IsExpectedNatTPeer(uint32_t ip, uint16_t port) const;
	//! As above for a peer of either family: an IPv4 as above, a native IPv6 from either registry.
	bool IsExpectedNatTPeer(const CNetworkAddress &address, uint16_t port) const;
	//! Who may open a uTP or QUIC stream to us. An IPv4: an IP a rendezvous named in the last 3 min,
	//! at any port; anyone while our own NAT callback request waits for its dial
	//! (AwaitNatCallbackDial()); anyone while we are type 6 with NAT-T bits (InvitesDirectNatTDial()),
	//! and while such a record of ours may still be stored (NoteDirectNatTInvitation()). A native
	//! IPv6: only an endpoint a rendezvous named, at @a port or, when its address has one live
	//! entry, a moved port; never those windows, which exist because someone invited a dial to our
	//! IPv4. A mapped IPv4 takes the IPv4 rules.
	bool AdmitsNatTDial(const CNetworkAddress &address, uint16_t port);
	//! Who opened a stream accepted from @a address, an expected peer: the latest rendezvous with it.
	EConnectionOpener RendezvousStreamOpener(const CNetworkAddress &address) const;
	//! Marks an accepted uTP or QUIC stream as its rendezvous's own, when one announced the endpoint.
	void MarkRendezvousStream(
		CClientTCPSocket &socket, const CNetworkAddress &address, uint16_t port) const;
	//! The server saw our UDP at @a ip (a 36-byte 0x61): the key IP toward peers punched in this
	//! login. 0 forgets it.
	void NoteServerSeenUdpIP(uint32_t ip) { m_serverSeenUdpIP = ip; }
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_NAT_TRAVERSAL)
	//! Our UDP port as the server saw it in that 0x61, logged against Kad's; 0 forgets it.
	void NoteServerSeenUdpPort(uint16_t port, uint64_t now);
	//! Our UDP port as a peer should see it, for the simultaneous-open tie-break and the port a Kad
	//! rendezvous names; 0 when unknown.
	uint16_t ExternalUdpPortForPeers(uint64_t now) const;
#endif
	//! The IPv4 @a peerIp sees our UDP at, when it differs from our public IP; else 0.
	uint32_t NatKeyIPFor(uint32_t peerIp);
	//! Our UDP's IPv4 for a secure ident check on a uTP or QUIC stream (NatSourceEcho::IdentUdpIP).
	uint32_t IdentUdpIP() const;
	uint32 ClientCryptKeyIP(uint32 ip) override { return NatKeyIPFor(ip); }
	uint32 StreamKeyIP(uint32 ip) override;
	//! A verified, obfuscated stream to @a peerIp keeps @a keyIP for when we know no IP, until it
	//! is unpinned. False, and nothing to unpin, without a key IP.
	bool PinStreamKeyIP(uint32_t peerIp, uint32_t keyIP);
	void UnpinStreamKeyIP(uint32_t peerIp);
#ifdef AMULE_QUIC_TRANSPORT
	//! Whether our QUIC datagrams to this endpoint are keyed on the peer's hash.
	bool HasQuicPeerKey(uint32_t ip, uint16_t port);
#endif
#endif
	//! Whether a rendezvous may punch or dial this IPv4: what a server or peer names is checked
	//! like any contact, against the LAN, the IP filter and our bans.
	static bool IsRendezvousPeerAllowed(uint32 ip);
#ifdef AMULE_NAT_TRAVERSAL
	//! As above for a peer of either family: an IPv4 one (mapped too) takes the policy above, a
	//! native IPv6 one the IP filter and our bans.
	static bool IsRendezvousPeerAllowed(const CNetworkAddress &address);
#endif
#ifdef ENABLE_NAT_TRAVERSAL
	//! Queues @a packet encrypted the server way, from this socket so the server sees the UDP port
	//! peers must punch. Takes ownership; returns the bytes queued, for the caller's statistics.
	uint32 SendServerWayObfuscated(CPacket *packet, uint32 serverIp, uint16 port, uint32 serverKeyUdp);
#endif
#ifdef AMULE_NAT_IPV6_PUNCH
	//! As above to an IPv6 server, encrypted with the /64 key of its IPv6 status answer and pinned
	//! to PeerAddressing::NatTSourceIPv6(), the source the server stores as our IPv6 endpoint.
	//! Takes ownership; returns the bytes queued, or 0 when the socket dropped it, for the
	//! caller's statistics.
	uint32 SendServerWayObfuscatedIPv6(
		CPacket *packet, const CNetworkAddress &destination, uint16 port, uint32 serverKeyUDP64);
#endif
#ifdef AMULE_QUIC_TRANSPORT
	//! Services every live QUIC connection's RFC 9002 timers, independently of any inbound
	//! datagram. Without this a connection that stops receiving ACKs would never retransmit
	//! and never time out.
	void TickQuic();
	//! The ngtcp2 part of TickQuic(), every kQuicFineTickMs while a connection has a deadline
	//! sooner than the next core tick.
	void TickQuicFine();
	//! Sends one QUIC datagram, obfuscated with the peer's hash when it is known. A long header
	//! is preceded by our key frame, so the peer can obfuscate its replies the same way.
	bool SendQuicFrame(
		const uint8_t *payload, size_t length, const CNetworkAddress &address, uint16_t port);
	bool SendQuicCapsRequest(const std::array<uint8_t, 16> &peer,
		const CNetworkAddress &address,
		uint16_t udpPort,
		const std::array<uint8_t, 16> &fileHash);
	//! Sends CAPS for an unknown peer, but only dials QUIC for a cached compatible peer.
	//! For a server-vouched LowID NAT-T dial (owner non-null) an unknown peer instead holds
	//! the transport choice open -- see the CAPS holdoff serviced by TickQuic() -- and this
	//! returns true for that case too, the same as a successful synchronous dial, but false when
	//! the CAPS could not be sent.
	bool TryQuicDial(const std::array<uint8_t, 16> &peer,
		const CNetworkAddress &address,
		uint16_t udpPort,
		const std::array<uint8_t, 16> &fileHash,
		CUpDownClient *owner = nullptr);
	//! The CAPS answer we hold from @a peer, if any.
	QuicCapabilityResult KnownQuicCaps(const std::array<uint8_t, 16> &peer);
	//! @a client has a QUIC dial that has not handed off its stream, or waits on a CAPS answer.
	bool IsQuicDialPending(const CUpDownClient *client) const;
#if defined(AMULE_NAT_TRAVERSAL) && defined(AMULE_UTP_TRANSPORT)
	//! Sends CAPS while @a owner's uTP SYN is out; an answer without uTP moves its dial to QUIC.
	void WatchQuicCapsDuringUtpDial(const std::array<uint8_t, 16> &peer,
		const CNetworkAddress &address,
		uint16_t udpPort,
		const std::array<uint8_t, 16> &fileHash,
		CUpDownClient *owner);
#endif
#endif

protected:
	void OnReceive(int errorCode) override;

private:
	//! A 0xA0 (rendezvous) from the requester the buddy saw at @a ip (network order) and @a udpPort.
	//! Counted under buddy.own.rendezvous in every build; only a build with the punch schedule acts
	//! on it: it expects the requester and punches that endpoint, and the requester dials.
	void HandleForwardedRendezvous(uint32 ip, uint16 udpPort, const uint8_t *body, size_t size);
	//! A 0xAD from the requester at @a ip (network order): keeps its crypt fields for the callback
	//! that follows, and answers a callback that waits for them.
	void HandleKadCallbackCrypt(uint32 ip, const uint8_t *body, size_t size);
	void DialKadCallbackRequester(uint32 ip, uint16 tcpPort, const KadCallbackCrypt::CryptFields &fields);
	KadCallbackCrypt::Pending m_kadCallbackCrypt;
	KadCallbackCrypt::SentReasks m_kadCallbackCryptSent;
#ifdef AMULE_UTP_TRANSPORT
	void SendUtpDatagram(const uint8_t *payload,
		size_t length,
		const CNetworkAddress &peer,
		uint16_t port,
		bool encrypt,
		const uint8_t *userHash) override;
	void SendUtpKeyFrame(PeerAddressing::PeerIp ip, uint16_t port, const uint8_t *peerHash) override;
	void OnUtpStreamMoved() override;
	void HandleUtpKeyFrame(
		const uint8_t *payload, size_t length, PeerAddressing::PeerIp ip, uint16_t port);
	//! How to key the reply to a uTP SYN, having sent our key frame first when the plan says so.
	NatKeyFrame::UtpSynPlan PrepareUtpSynReply(
		PeerAddressing::PeerIp ip, uint16_t port, bool synObfuscated);
	CUtpContext m_utp;
	CUtpAckBatch m_utpAckBatch;
	CUtpStreamAcceptor m_utpAcceptor;
	NatKeyFrame::CExpectedPeers m_utpExpectedPeers{ 256, NatKeyFrame::kExpectedPeerTtlMs };
	NatKeyFrame::CHeldKeys m_utpHeldKeys{ 256, NatKeyFrame::kHeldKeyTtlMs };
	NatKeyFrame::CSendGate m_utpKeyFrameGate{ 256, NatKeyFrame::kKeyFrameIntervalMs };
#endif
#ifdef AMULE_NAT_TRAVERSAL
	NatCallback::CallbackFailureMemory m_natCallbackFailures;
	NatPunch::RecentDuplicates<NatCallback::CallbackFailureKey> m_natCallbackDuplicates;
	NatCallback::CCallbackRendezvous m_natCallbackRendezvous;
	NatPunch::RendezvousOutcomes m_rendezvousOutcomes;
	//! The punches owed to each peer address, cancelled by a punch from it or by our dial
	//! connecting.
	NatPunch::PunchScheduleSet m_punchSchedules;
#ifdef AMULE_NAT_IPV6_PUNCH
	//! The OP_HOLEPUNCH bursts owed to IPv6 endpoints; a server login clears the server-path ones,
	//! as it does the schedules'.
	NatPunch::IPv6PunchBursts m_ipv6Punches;
	//! The 0x11 handoff repeats owed to IPv6 endpoints, as long as the punch bursts are.
	NatPunch::IPv6HandoffRepeats m_ipv6Handoffs;
	//! Admits each source of a received 0x11 handoff once per window.
	NatRendezvous::CRequesterLimiter m_ipv6HandoffLimiter;
#endif
	// Not reset with the session: a server must not be able to buy more sweeps by dropping us.
	NatPunch::SweepBudget m_punchSweeps;
	// The Kad buddy's sweeps spend a budget of their own: a rendezvous a buddy relays can be forged,
	// and must not use up the sweeps the server paths are owed.
	NatPunch::SweepBudget m_kadBuddyHolePunchSweeps;
	// Our own rendezvous through a source's buddy: kept apart from the forged-prone served side.
	NatPunch::SweepBudget m_kadRequesterHolePunchSweeps;
	NatCallback::RequestedCallbackTargets m_requestedCallbackTargets;
	NatCallback::ForeignCallbackRequests m_foreignCallbacks;
	NatCallback::ForeignCallbackRequestsIPv6 m_foreignCallbacksIPv6;
	// The Kad buddy's rendezvous limits, apart from the server paths' action budget.
	NatRendezvous::CServedRendezvousGate m_servedRendezvous;
	// The served OP_DIRECTCALLBACKREQ: 20 punch schedules a minute. The stock per-IP limit
	// (CClientList::AllowCallbackRequest) already stops repeats.
	NatPunch::ActionRateLimiter m_directRendezvousBudget;
	// The rendezvous we ask for ourselves, through the buddy of a firewalled Kad source.
	NatRendezvous::CKadRendezvousRequests m_kadRendezvousRequests;
	//! We sent to @a ip:@a port: PunchScheduleSet::Hold() for kPunchHoldMs.
	void HoldPunches(PeerAddressing::PeerIp ip, uint16 port, uint64 now, bool punch);
	//! Starts or stops the punch timer for the next punch owed, at @a nextDueAt.
	void SchedulePunchFineTick(uint64 nextDueAt, uint64 now);
	CFineTick m_punchFineTick;
	CTimer m_punchFineTimer;
#endif
#ifdef AMULE_QUIC_TRANSPORT
	// Declaration order is construction order: each of these is built from the ones before it,
	// so none may move above whichever it depends on.
	std::shared_ptr<IQuicTlsCredentials> m_quicCredentials; // the real, shared server certificate
	std::shared_ptr<IQuicDatagramSink> m_quicSink;
	std::shared_ptr<IQuicNgtcp2Engine> m_quicEngine;
	std::unique_ptr<CQuicNgtcp2Factory> m_quicFactory;
	CQuicContext m_quic;
	CQuicStreamAcceptor m_quicAcceptor;
	NatRendezvous::CRequesterLimiter m_capsAckLimiter;
	CQuicCapsRequestLedger m_capsRequestLedger{ 256 };
	CQuicCapabilityCache m_capabilityCache{ 256 };
	NatKeyFrame::CKeyFrameService m_keyFrames{ KeyFrameCallbacks() };
#ifdef AMULE_NAT_TRAVERSAL
	// Punch-dial temporary clients drop their last CClientRef once the dial starts and have no
	// socket until the handoff; the holdoff's reference is the only thing keeping them alive.
	CQuicCapsHoldoffs<CClientRef> m_quicCapsHoldoffs;
	CQuicCapsHoldoffs<CClientRef>::SCallbacks QuicCapsHoldoffCallbacks();
#endif
	//! Starts or stops the fine tick for the connections' earliest deadline.
	void ScheduleQuicFineTick(uint64_t nowMs);
	//! Also how late a paced packet can leave.
	static constexpr uint64_t kQuicFineTickMs = 5;
	CFineTick m_quicFineTick;
	CTimer m_quicFineTimer;
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	//! Our user hash may only leave obfuscated, where the user allows the crypt layer and we know the
	//! IP @a ip sees us at, which the key holds (ClientKeyIP()).
	bool NatTObfuscationAvailable(PeerAddressing::PeerIp ip);
	//! As above for a peer of either family: an IPv6 one is keyed on NatTSourceIPv6().
	bool NatTObfuscationAvailable(const CNetworkAddress &peer);
	//! Our key frame, obfuscated with @a key; false when the packet was not queued.
	bool SendNatKeyFrame(uint32_t ip, uint16_t port, const NatKeyFrame::Hash &key);
	bool SendNatKeyFrame(const CNetworkAddress &peer, uint16_t port, const NatKeyFrame::Hash &key);
	//! A datagram from a punched endpoint that no key decoded: tell it the source we saw.
	void MaybeSendSourceEcho(
		uint32_t ip, uint16_t port, uint8_t firstByte, size_t length, bool decrypted);
	void HandleSourceEcho(
		const uint8_t *payload, size_t length, uint32_t ip, uint16_t port, bool obfuscated);
	NatSourceEcho::CPunchedPeers m_punchedPeers{ NatSourceEcho::kMaxPunchedPeers };
	// Read when a datagram is queued, which is not always on the main thread.
	std::mutex m_natKeyIPsMutex;
	NatSourceEcho::CKeyIps m_natKeyIPs{ NatSourceEcho::kMaxKeyIps, NatSourceEcho::kKeyIpIdleMs };
	CVerifiedStreamKeyIPs m_streamKeyIPs; // Under m_natKeyIPsMutex.
	NatSourceEcho::CSenderKeyIps m_senderKeyIPs{ NatSourceEcho::kMaxKeyIps,
		NatSourceEcho::kKeyIpIdleMs }; // Under m_natKeyIPsMutex.
	//! Decodes a datagram that failed every key with the IPv4 its sender named in a rendezvous.
	int DecryptWithNamedKeyIP(uint32_t ip,
		uint8_t *buffer,
		size_t length,
		uint8_t **decrypted,
		uint32_t *receiverVerifyKey,
		uint32_t *senderVerifyKey);
	uint32_t m_serverSeenUdpIP = 0;
	NatKeyFrame::CNatTDialPeers m_natTDialPeers{ 256, NatKeyFrame::kNatTDialWindowMs };
	uint64_t m_natCallbackDialUntil = 0;
	uint64_t m_directNatTInvitedUntil = 0;
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_NAT_TRAVERSAL)
	ServerSeenUdpPort m_serverSeenUdpPort;
#endif
#endif
#ifdef AMULE_QUIC_TRANSPORT
	NatKeyFrame::Callbacks KeyFrameCallbacks();
	void HandleNatKeyFrame(
		const uint8_t *payload, size_t length, const CNetworkAddress &peer, uint16_t port);
#endif
	void OnPacketReceived(
		const CNetworkAddress &address, uint16 port, uint8_t *buffer, size_t length) override;
	void ProcessPacket(
		uint8_t *packet, int16 size, int8 opcode, uint32 host, uint16 port, bool obfuscated);
	//! OP_REASKFILEPING, OP_QUEUEFULL, OP_REASKACK and OP_FILENOTFOUND from a source of either family:
	//! the one implementation both ProcessPacket() (IPv4) and ProcessIPv6Packet() call. Peers are
	//! found by \p source and every answer goes to it, so no 32-bit host stands in for an IPv6 peer.
	//! The NAT-T rendezvous check of OP_FILENOTFOUND runs for an IPv4 source only.
	void ProcessReaskPacket(
		uint8_t *packet, int16 size, int8 opcode, const CNetworkAddress &source, uint16 port);
	//! The ed2k client opcodes under OP_EMULEPROT for a global unicast IPv6 source: the reask opcodes
	//! take the shared ProcessReaskPacket(); every opcode whose handling or answer needs a 32-bit
	//! host is refused with a log, never run on a 0.
	void ProcessIPv6Packet(uint8_t *packet,
		int16 size,
		int8 opcode,
		const CNetworkAddress &source,
		uint16 port,
		bool obfuscated);
	DirectNatT::SServedStats m_directServedStats;
	DirectNatT::SRequestedStats m_directRequestedStats;
#ifdef ENABLE_NAT_TRAVERSAL
	//! The forwarded NAT callback (0xA7), server-way encrypted on this client socket
	//! (S6.4). Returns true -- and has already logged -- only once the datagram actually
	//! decrypted server-way and carried OP_NAT_CALLBACKREQUESTED_UDP; otherwise \p buffer is left
	//! untouched for the normal client-way path below.
	bool TryProcessServerWayNatCallback(uint32 ip, uint8_t *buffer, size_t length);
#ifdef AMULE_NAT_TRAVERSAL
	//! A foreign server's 0xA7 answer to our cross-server request: true once it decrypted with that
	//! server's key, whether or not it matched a pending request.
	bool TryProcessForeignNatCallback(uint32 ip, uint8_t *buffer, size_t length);
#ifdef AMULE_NAT_IPV6_PUNCH
	bool TryProcessForeignNatCallbackIPv6(const CNetworkAddress &source, uint8_t *buffer, size_t length);
#endif
	void HandleHolePunch(uint32 host, uint16 port);
	bool AnswerWakeWithKeepalive(const NatCallback::ForwardedCallback &callback);
	//! Whether a rendezvous can punch @a ip now: the socket is up, and @a ip is an address we may
	//! contact. A dial also needs room for its socket (CanDialRendezvous()).
	bool CanPunchRendezvous(uint32 ip);
	bool CanDialRendezvous(uint32 ip);
	//! A forward for @a key while its rendezvous runs: the reverse callback goes again, if any.
	void RepeatReverseNatCallback(const NatCallback::CallbackFailureKey &key);
	//! Asks for the reverse callback of a rendezvous that runs, which owes it while it is held back.
	void SendReverseNatCallback(const NatCallback::CallbackFailureKey &key);
	void TickNatCallbackRendezvous();
#endif
#endif

	/**
	 * OP_UDPRESERVEDPROT2: no opcode, a frame type byte instead.
	 *
	 * @param frame  points at the frame type byte.
	 * @param frameLength  bytes available from there. Zero is a datagram that carried nothing
	 * but the
	 *                     protocol byte.
	 * @param obfuscated  whether the datagram arrived under the UDP obfuscation layer.
	 */
	void ProcessReservedProt2Frame(const uint8_t *frame,
		size_t frameLength,
		const CNetworkAddress &source,
		uint16 port,
		bool obfuscated);

	//! One unknown-frame line per minute, with a suppressed count. A peer speaking a frame type
	//! this build does not know retries, so the useful information is that it happened plus how
	//! often.
	// One throttle per reason rather than one for the branch: a peer flooding
	// any single kind of frame must not be able to silence the diagnostics for
	// the others. The uTP case keeps its own because it is the line a developer
	// is usually looking for, meaning libutp saw the datagram and disclaimed it.
	CFrameLogThrottle m_truncatedFrameLog{ 60 * 1000 };
	CFrameLogThrottle m_unknownFrameLog{ 60 * 1000 };
	CFrameLogThrottle m_unservedFrameLog{ 60 * 1000 };
	CFrameLogThrottle m_utpUnmatchedFrameLog{ 60 * 1000 };
	// Separate from the unmatched one: a frame nobody can parse and a frame from
	// a peer we have no socket for are different problems, and sharing a
	// throttle would let a flood of one hide the other entirely.
	CFrameLogThrottle m_utpMalformedFrameLog{ 60 * 1000 };
	// Frames the uTP adapter refused as unproven, such as a reset that answers nothing we sent.
	CFrameLogThrottle m_utpUnprovenFrameLog{ 60 * 1000 };
	// Failure frames that answer no attempt of ours: a forged one costs a line a minute at most.
	CFrameLogThrottle m_ignoredFailureLog{ 60 * 1000 };
	// 0x11 handoff frames that do not parse, or that this build does not read.
	CFrameLogThrottle m_ipv6HandoffFrameLog{ 60 * 1000 };

	/**
	 * A NAT-T packet to a peer, taking ownership: obfuscated with @a cryptHash, the peer's user hash
	 * (ClientCryptHash()), when we can key it, else plain, and dropped under "require". False when
	 * dropped now.
	 */
	bool SendNatTPacket(CPacket *packet,
		uint32 ip,
		uint16 port,
		const std::optional<NatRendezvous::UserHash> &cryptHash);
	//! As above for a peer of either family.
	bool SendNatTPacket(CPacket *packet,
		const CNetworkAddress &address,
		uint16 port,
		const std::optional<NatRendezvous::UserHash> &cryptHash);
	void SendHolePunch(uint32 ip, uint16 port, const std::optional<NatRendezvous::UserHash> &cryptHash);
	//! As above for a peer of either family.
	void SendHolePunch(const CNetworkAddress &address,
		uint16 port,
		const std::optional<NatRendezvous::UserHash> &cryptHash);
	//! As a buddy: sends @a hint to the requester, keyed with @a requesterCryptHash.
	void SendEndpointHint(uint32 ip,
		uint16 port,
		const NatRendezvous::EndpointHint &hint,
		const std::optional<NatRendezvous::UserHash> &requesterCryptHash);
	NatRendezvous::CSentEndpointHints m_sentEndpointHints;
	//! Tells the requester at @a ip, @a port that its request naming @a id will not be served
	//! (OP_NATT_FRAME_FAILED), keyed with @a requesterCryptHash. At most one per address every 3 s,
	//! and none to an address a rendezvous may not punch (IsRendezvousPeerAllowed()).
	void SendNatTFailure(uint32 ip,
		uint16 port,
		const NatRendezvous::UserHash &id,
		NatRendezvous::ENatTFailure reason,
		const std::optional<NatRendezvous::UserHash> &requesterCryptHash);
	//! As a buddy: SendNatTFailure() for a 0xA0 we do not forward, naming its serving buddy ID.
	void SendRendezvousFailure(uint32 ip,
		uint16 port,
		const NatRendezvous::RendezvousEnvelope &rendezvous,
		NatRendezvous::ENatTFailure reason);
	NatRendezvous::CRequesterLimiter m_natTFailureLimiter;
};

#endif // CLIENTUDPSOCKET_H
// File_checked_for_headers
