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

#ifndef CLIENTTCPSOCKET_H
#define CLIENTTCPSOCKET_H

// AMULE_UTP_TRANSPORT and AMULE_QUIC_TRANSPORT change this header and are defined only for
// amule and amuled. A shared library unit would see another layout than the binary it links into.
#ifdef AMULE_LIBRARY_UNIT
#error "ClientTCPSocket.h depends on the amule/amuled transport defines; compile this unit in those targets"
#endif

#include "EMSocket.h" // Needed for CEMSocket
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
#include "UtpDialPolicy.h" // Needed for the incoming SYN winner token
#endif
#include "SessionTrafficStats.h" // Needed for AMULE_SESSION_TRAFFIC_STATS
#include "SourceRoutePolicy.h"   // Needed for EConnectionOpener

#include <atomic>
#include <optional>
#include <vector>

class CProxyData;

// CClientTCPSocket

class CUpDownClient;
class CPacket;
class CTimerWnd;

class CClientTCPSocket : public CEMSocket
{
public:
	//! When the socket counts against the connections-per-five-seconds limit.
	enum class ConnectionCount
	{
		AtCreation,
		//! An accepted uTP stream: a SYN proves no address, so only its peer's first data counts.
		AtFirstData
	};

	CClientTCPSocket(CUpDownClient *in_client = nullptr,
		const CProxyData *ProxyData = nullptr,
		ConnectionCount count = ConnectionCount::AtCreation);
	virtual ~CClientTCPSocket();

	void Disconnect(const wxString &strReason);

	//! Records the accepted peer's address; false when the socket layer gave none. Whether to take the
	//! stream is CListenSocket::AdmitInbound()'s decision.
	bool InitNetworkData();
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	//! Once a hello has crossed an obfuscated uTP or QUIC stream, its frames keep the key IP that
	//! carried it, while we know no IP of ours.
	void PinVerifiedStreamKeyIP();
	void UnpinVerifiedStreamKeyIP();
#endif
#ifdef AMULE_UTP_TRANSPORT
	//! Hands this peer's obfuscation preference and hash to an attached stream.
	void ApplyUtpCryptParameters();
	bool HasUtpTransport() const { return HasTransport() && GetTransport()->IsUtp(); }
	//! The stream got as far as connecting: a dial's SYN was answered.
	bool HasStreamConnected() const { return m_streamConnected; }
	bool IsUtpInbound() const;
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	//! uTP or QUIC.
	bool IsTransportInbound() const { return HasTransport() && GetTransport()->IsInbound(); }
	void SetUtpIncomingSynWinner(uint32_t peerToken) { m_utpIncomingSynWinner.Select(peerToken); }
	bool ConsumeUtpIncomingSynWinner(uint32_t peerToken)
	{
		return m_utpIncomingSynWinner.Consume(peerToken);
	}
	uint32_t TakeUtpIncomingSynWinner() { return m_utpIncomingSynWinner.Take(); }
	void ClearUtpIncomingSynWinner() { m_utpIncomingSynWinner.Clear(); }
	//! Leaves the stream the hello tie-break gave up: detached, deaf, and closed only after
	//! kTieBreakLoserGraceMs. Its peer may still hold a client on it, and a close reaching
	//! the peer before the hello on the stream kept would cost the peer that source. A uTP dial
	//! that is not connected yet holds none, and is closed at once.
	void AbandonAfterTieBreak();
#endif

	bool CheckTimeOut();

	//! An accepted stream from a peer a rendezvous announced, with RendezvousStreamOpener()'s opener.
	void MarkRendezvousStream(EConnectionOpener opener) { m_opener = opener; }
	//! Who opened this connection.
	EConnectionOpener Opener() const noexcept { return m_opener; }
	//! PackConnectionRoute() for this connection, decided at its first hello and kept after.
	std::uint8_t ConnectionRoute(bool contactInFlight, EContactRouteReport attempt);

	void Safe_Delete();
	void Safe_Delete_Client();

	void OnConnect(int nErrorCode) override;
	void OnSend(int nErrorCode) override;
	void OnReceive(int nErrorCode) override;

	void OnClose(int nErrorCode) override;
	void OnError(int nErrorCode) override;

	//! Legacy IPv4 accessor; use GetRemoteAddress() for the authoritative peer identity.
	uint32 GetRemoteIP() const { return m_remoteip; }
	//! Accepted socket peer: mapped IPv4 is canonicalized to plain IPv4 at ingress;
	//! native IPv6 retains its family and scope. Use IndexKey() for client identity.
	const CNetworkAddress &GetRemoteAddress() const { return m_remoteAddress; }

	CUpDownClient *GetClient() { return m_client; }

	void SendPacket(CPacket *packet,
		bool delpacket = true,
		bool controlpacket = true,
		uint32 actualPayloadSize = 0) override;
	SocketSentBytes SendControlData(
		uint32 maxNumberOfBytesToSend, uint32 overchargeMaxBytesToSend) override;
	SocketSentBytes SendFileAndControlData(
		uint32 maxNumberOfBytesToSend, uint32 overchargeMaxBytesToSend) override;

	// Bypass the global download bandwidth throttler when the inbound peer is really the ed2k
	// server's HighID-callback probe (#778). CServerSocket already opts out by overriding to
	// false; this extends the same shape to inbound peer connections whose source IP matches
	// the connected (or currently connecting) server, so a saturated peer-side budget does not
	// delay the probe past the server's verification timer and leave us in permanent LowID.
	// Implemented out of line in the .cpp because it needs theApp / CServerConnect, which the
	// header cannot see.
	bool IsDownloadThrottled() const override;
	size_t MaxUnreadAnswers() const override;

protected:
	bool PacketReceived(CPacket *packet) override;

private:
	CUpDownClient *m_client;
	uint32 m_pinnedStreamPeerIP = 0;
	struct SHeldPacket
	{
		uint8 opcode;
		std::vector<uint8_t> payload;
	};
	std::vector<SHeldPacket> m_heldPackets;
	size_t m_heldBytes = 0;
	bool m_connectionCountPending = false;
	EConnectionOpener m_opener = EConnectionOpener::Accepted;
	bool m_viaProxy = false;
	std::optional<std::uint8_t> m_connectionRoute;
#ifdef AMULE_SESSION_TRAFFIC_STATS
	//! A hello was processed: classify the session's traffic and complete a rendezvous with it.
	void NoteHelloForStatistics();
#endif
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	SUtpIncomingSynWinner m_utpIncomingSynWinner;
	uint64 m_abandonedAt = 0;
#endif
#ifdef AMULE_UTP_TRANSPORT
	bool m_streamConnected = false;
	bool m_packetReceived = false;
#endif

	bool ProcessPacket(const uint8_t *packet, uint32 size, uint8 opcode);
	bool ProcessExtPacket(const uint8_t *packet, uint32 size, uint8 opcode);
	// Answers OP_REQUESTSOURCES(2) for file, which is null when we have no such file.
	void AnswerSourceRequest(
		CKnownFile *file, uint8 requestedVersion, uint16 requestedOptions, bool setUploadFile);
	bool ProcessED2Kv2Packet(const uint8_t *packet, uint32 size, uint8 opcode);
	//! Keeps a packet until the signature of the client is here. False if there is no room for it.
	bool HoldUntilSigned(const uint8_t *packet, uint32 size, uint8 opcode);
	void ResetTimeOutTimer();
	void SetClient(CUpDownClient *client);
	void TrackUploadSendQueue(uint64 timerStart, uint64 now);
	//! When the kernel last took data off this upload socket's send queue, or timerStart.
	uint64 LastUploadDrain(uint64 timerStart) const;

	// atomic: the main and throttler threads both reset it
	std::atomic<uint64> timeout_timer;
	// Kernel send queue of an upload socket at the last timeout check, and when it last shrank.
	// Only valid for the timeout_timer value they were taken under. Main thread only.
	uint64 m_drainTimer = 0;
	uint64 m_drainQueued = 0;
	uint64 m_lastDrain = 0;
	bool m_drainTracked = false;
	uint32 m_remoteip;
	CNetworkAddress m_remoteAddress; // Dial target, or the peer captured at accepted TCP ingress.
};

#endif // CLIENTTCPSOCKET_H
// File_checked_for_headers
