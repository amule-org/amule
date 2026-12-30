//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program contributed by third-party developers are copyrighted
// by their respective authors.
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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
//

#include "QuicGnuTlsSession.h"
#include "QuicNattProtocol.h"
#include "QuicNgtcp2Adapter.h"
#include "updownclient.h"
#include "ClientRef.h"
#include "QuicSocketTransport.h"
#include "QuicStreamAcceptor.h"

#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_gnutls.h>

#include <gnutls/crypto.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <utility>
#include <vector>

namespace
{
// ngtcp2_accept() owns the RFC 9000 server acceptance rules (Initial type, datagram of at
// least 1200 bytes, token-less destination CID of at least 8 bytes, empty source CID allowed).
// It only flags a clear fixed bit; section 17.2 requires discarding it, because grease_quic_bit
// cannot have been negotiated before the first Initial.
bool ParseInitialMetadata(const uint8_t *data, size_t length, CQuicInitialMetadata &metadata)
{
	if (data == nullptr || length == 0)
		return false;
	ngtcp2_pkt_hd header;
	if (ngtcp2_accept(&header, data, length) != 0 || header.version != NGTCP2_PROTO_VER_V1 ||
		(header.flags & NGTCP2_PKT_FLAG_FIXED_BIT_CLEAR) != 0)
		return false;
	metadata.version = header.version;
	metadata.destinationCid.assign(reinterpret_cast<const char *>(header.dcid.data), header.dcid.datalen);
	metadata.sourceCid.assign(reinterpret_cast<const char *>(header.scid.data), header.scid.datalen);
	metadata.token.clear();
	if (header.tokenlen > 0) {
		metadata.token.assign(reinterpret_cast<const char *>(header.token), header.tokenlen);
	}
	return true;
}

// The largest QUIC datagram we send, and the largest we ask the peer to send. With the 2-byte
// envelope and the 8-byte obfuscation header it fits the IPv6 minimum link (1280 - 40 - 8 = 1232
// bytes of UDP), as uTP's does (UtpUdpMtu()). Our UDP socket sets no DF, so PMTUD's probes pass by
// fragmenting, and a path that then drops some fragments loses that share of every larger packet.
constexpr size_t kMaxUdpPayload = 1222;
constexpr int kMaxFlushPacketsPerCall = 16;
// Without these, handle_expiry() never ends a connection on its own, and a peer that goes
// silent would hold its admission slot permanently.
constexpr uint64_t kHandshakeTimeoutMs = 10000; // 10s: generous even over a slow real path.
constexpr uint64_t kIdleTimeoutMs = 60000;      // 60s of silence after that is a dead peer.
// A PING after this long with nothing sent or received keeps a quiet path's NAT mapping, and tells
// the peer which port a moved mapping gave us (CQuicContext follows it). No more often than RFC 8085
// section 3.1.1 allows.
constexpr uint64_t kKeepAliveMs = 15000;
// Peer PINGs reset the idle timer, so it alone cannot reclaim a slot.
constexpr uint64_t kStreamOfferTimeoutMs = 20000; // From the first datagram to the proven stream.
constexpr uint64_t kClosedStreamLingerMs = 10000; // From our FIN or reset to the peer's.
// A dial resends its last long-header datagram every 250 ms, as eMuleAI and eMuleQt do, and up to
// 12 times after each one ngtcp2 writes, as eMuleAI does. As eMuleQt, it stops at the first
// datagram from the peer. The first Initial can reach the peer's NAT before the peer's punch opens
// it, and ngtcp2's own retransmit waits about 1 s.
constexpr uint64_t kHandshakeResendMs = 250;
constexpr int kHandshakeResendMax = 12;
// A client repeats its Initial with the token until its own handshake timeout.
constexpr uint64_t kRetryTokenLifetimeMs = kHandshakeTimeoutMs;

//! ngtcp2 errors after which no CONNECTION_CLOSE may, or need, be sent.
bool IsSilentClose(int liberr)
{
	switch (liberr) {
	case NGTCP2_ERR_DRAINING:
	case NGTCP2_ERR_CLOSING:
	case NGTCP2_ERR_DROP_CONN:
	case NGTCP2_ERR_IDLE_CLOSE:
	case NGTCP2_ERR_HANDSHAKE_TIMEOUT:
	case NGTCP2_ERR_RETRY:
	case NGTCP2_ERR_RECV_VERSION_NEGOTIATION:
		return true;
	default:
		return false;
	}
}

ngtcp2_tstamp NanosecondsFromMs(uint64_t nowMs)
{
	return nowMs * UINT64_C(1000000);
}

// ngtcp2_path_storage_zero() leaves sa_family unset, which crashes ngtcp2's own sockaddr_eq()
// the moment it compares two paths -- confirmed under ASan/UBSan, not assumed; ngtcp2's own test
// suite never actually uses a zeroed family either, despite naming its equivalent "null_path".
// A real, if address-less, AF_INET endpoint is what a "no real path" has to mean here.
void InitZeroPath(ngtcp2_path_storage &path)
{
	ngtcp2_sockaddr_in addr = {};
	addr.sin_family = NGTCP2_AF_INET;
	ngtcp2_path_storage_init(&path,
		reinterpret_cast<ngtcp2_sockaddr *>(&addr),
		sizeof(addr),
		reinterpret_cast<ngtcp2_sockaddr *>(&addr),
		sizeof(addr),
		nullptr);
}

// ngtcp2 decrypts a packet before it drops a duplicate, so a success proves only that the packet
// is the peer's, not that it is new. The callback has no connection argument; a read is
// synchronous, so Read() takes the count for its own connection.
thread_local unsigned t_decryptedPackets = 0;

int CountingDecrypt(uint8_t *dest,
	const ngtcp2_crypto_aead *aead,
	const ngtcp2_crypto_aead_ctx *aeadCtx,
	const uint8_t *ciphertext,
	size_t ciphertextLength,
	const uint8_t *nonce,
	size_t nonceLength,
	const uint8_t *aad,
	size_t aadLength)
{
	const int rv = ngtcp2_crypto_decrypt_cb(
		dest, aead, aeadCtx, ciphertext, ciphertextLength, nonce, nonceLength, aad, aadLength);
	if (rv == 0) {
		++t_decryptedPackets;
	}
	return rv;
}

bool AssignCid(ngtcp2_cid &cid, const std::string &value)
{
	if (value.size() > NGTCP2_MAX_CIDLEN) {
		return false;
	}
	cid.datalen = value.size();
	std::memcpy(cid.data, value.data(), cid.datalen);
	return true;
}

// A Retry token binds these bytes, so one endpoint must always give the same ones.
bool TokenAddress(const CNetworkAddress &address,
	uint16_t port,
	ngtcp2_sockaddr_union &remote,
	ngtcp2_socklen &remoteLength)
{
	std::memset(&remote, 0, sizeof(remote));
	const uint8_t portBytes[2] = { static_cast<uint8_t>(port >> 8), static_cast<uint8_t>(port) };
	uint32_t ipv4 = 0;
	if (address.ToIPv4NetworkOrder(ipv4)) {
		remote.in.sin_family = NGTCP2_AF_INET;
		std::memcpy(&remote.in.sin_port, portBytes, sizeof(portBytes));
		std::memcpy(&remote.in.sin_addr, &ipv4, sizeof(ipv4));
		remoteLength = sizeof(remote.in);
		return true;
	}
	uint8_t ipv6[16];
	if (!address.ToIPv6Bytes(ipv6)) {
		return false;
	}
	remote.in6.sin6_family = NGTCP2_AF_INET6;
	std::memcpy(&remote.in6.sin6_port, portBytes, sizeof(portBytes));
	std::memcpy(&remote.in6.sin6_addr, ipv6, sizeof(ipv6));
	remoteLength = sizeof(remote.in6);
	return true;
}

bool IsRetryToken(const std::string &token)
{
	return !token.empty() && static_cast<uint8_t>(token[0]) == NGTCP2_CRYPTO_TOKEN_MAGIC_RETRY;
}

void Ngtcp2Random(uint8_t *dest, size_t destlen, const ngtcp2_rand_ctx *)
{
	std::random_device random;
	for (size_t i = 0; i < destlen; ++i) {
		dest[i] = static_cast<uint8_t>(random());
	}
}

// Peer identity on a dialed connection, same as on an accepted one, comes from the EAQN1 proof
// exchanged over the stream once the handshake completes (CQuicGnuTlsSession's own comment on
// the server side of this same contract) -- never from the TLS certificate either side presents.
// This engine therefore requests no server certificate verification of its own.
int AcceptAnyCertificate(gnutls_session_t)
{
	return 0;
}

int Ngtcp2NewConnectionId(ngtcp2_conn *, ngtcp2_cid *cid, uint8_t *token, size_t cidlen, void *)
{
	if (cidlen > NGTCP2_MAX_CIDLEN) {
		return NGTCP2_ERR_CALLBACK_FAILURE;
	}
	cid->datalen = cidlen;
	Ngtcp2Random(cid->data, cid->datalen, nullptr);
	Ngtcp2Random(token, NGTCP2_STATELESS_RESET_TOKENLEN, nullptr);
	return 0;
}

// Every connection needs a distinct server-issued SCID: a fixed value would collide across
// concurrent peers and break the OwnsConnectionId() uniqueness this engine promises.
std::string RandomServerCid()
{
	uint8_t bytes[8];
	Ngtcp2Random(bytes, sizeof(bytes), nullptr);
	return std::string(reinterpret_cast<const char *>(bytes), sizeof(bytes));
}

// Bridges ngtcp2_crypto_conn_ref back to the ngtcp2_conn that owns it: user_data is simply that
// conn, set once right after ngtcp2_conn_server_new() succeeds. GnuTLS's handshake/secret
// functions (installed by ngtcp2_crypto_gnutls_configure_server_session()) use this to reach the
// connection they are driving, given only the gnutls_session_t.
ngtcp2_conn *GetConnFromRef(ngtcp2_crypto_conn_ref *ref)
{
	return static_cast<ngtcp2_conn *>(ref->user_data);
}

//! A bare client-side GnuTLS session for CProductionNgtcp2Engine::CreateClient(): no certificate
//! of its own, and no verification of the peer's (AcceptAnyCertificate above) -- see that
//! function's comment for why. CQuicGnuTlsSession cannot serve this role: it is hard-wired to
//! GNUTLS_SERVER.
class CQuicGnuTlsClientSession final : public IQuicNgtcp2TlsSession
{
public:
	~CQuicGnuTlsClientSession() override
	{
		if (m_session != nullptr) {
			gnutls_deinit(m_session);
		}
		if (m_credentials != nullptr) {
			gnutls_certificate_free_credentials(m_credentials);
		}
	}

	bool ConfigureTls13Alpn(const IQuicTlsCredentials &,
		const IQuicTlsVerifier *,
		const uint8_t *alpn,
		size_t alpnLength,
		bool) override
	{
		if (gnutls_certificate_allocate_credentials(&m_credentials) != GNUTLS_E_SUCCESS) {
			return false;
		}
		gnutls_certificate_set_verify_function(m_credentials, AcceptAnyCertificate);
		if (gnutls_init(&m_session, GNUTLS_CLIENT) != GNUTLS_E_SUCCESS) {
			return false;
		}
		if (gnutls_priority_set_direct(m_session, kQuicTlsPriority, nullptr) != GNUTLS_E_SUCCESS ||
			gnutls_server_name_set(m_session,
				GNUTLS_NAME_DNS,
				QuicNatt::QUIC_NATT_SERVER_NAME,
				sizeof(QuicNatt::QUIC_NATT_SERVER_NAME) - 1) != GNUTLS_E_SUCCESS) {
			return false;
		}
		if (gnutls_credentials_set(m_session, GNUTLS_CRD_CERTIFICATE, m_credentials) !=
			GNUTLS_E_SUCCESS) {
			return false;
		}
		const gnutls_datum_t protocol{ const_cast<unsigned char *>(
						       reinterpret_cast<const unsigned char *>(alpn)),
			static_cast<unsigned>(alpnLength) };
		if (gnutls_alpn_set_protocols(m_session, &protocol, 1, GNUTLS_ALPN_MANDATORY) !=
			GNUTLS_E_SUCCESS) {
			return false;
		}
		return ngtcp2_crypto_gnutls_configure_client_session(m_session) == 0;
	}
	gnutls_session_t NativeGnuTlsSession() const override { return m_session; }

private:
	gnutls_certificate_credentials_t m_credentials = nullptr;
	gnutls_session_t m_session = nullptr;
};

class CQuicNgtcp2Connection final : public IQuicConnection, public IQuicStreamOperations
{
public:
	CQuicNgtcp2Connection(std::shared_ptr<IQuicNgtcp2Engine> engine,
		std::shared_ptr<IQuicDatagramSink> sink,
		IQuicNgtcp2Engine::Handle handle,
		const CNetworkAddress &address,
		uint16_t port,
		const std::string &issuedCid,
		IQuicStreamAcceptor *acceptor,
		const std::array<uint8_t, 16> &localIdentity,
		std::function<uint64_t()> transportClock,
		const std::array<uint8_t, 16> *expectedPeerIdentity = nullptr,
		CUpDownClient *owner = nullptr,
		CQuicNgtcp2Factory::OutboundHandoff outboundHandoff = nullptr,
		CQuicDialFailure dialFailure = nullptr)
	: m_engine(std::move(engine))
	, m_sink(std::move(sink))
	, m_handle(handle)
	, m_address(address)
	, m_port(port)
	, m_issuedCid(issuedCid)
	, m_acceptor(acceptor)
	, m_localIdentity(localIdentity)
	, m_transportClock(std::move(transportClock))
	, m_hasExpectedPeerIdentity(expectedPeerIdentity != nullptr)
	, m_expectedPeerIdentity(
		  expectedPeerIdentity != nullptr ? *expectedPeerIdentity : std::array<uint8_t, 16>{})
	, m_ownerRef(CCLIENTREF(owner, "CQuicNgtcp2Connection"))
	, m_outboundHandoff(std::move(outboundHandoff))
	, m_dialFailure(std::move(dialFailure))
	{
	}

	// Silent: the sink's socket may already be partly destroyed.
	~CQuicNgtcp2Connection() override { Finish(false); }

	void CloseForShutdown() override
	{
		m_suppressDialFailure = true;
		Finish(false);
	}

	bool ProcessDatagram(const uint8_t *data, size_t length, uint64_t nowMs) override
	{
		return ReadDatagram(data, length, nowMs) && CompleteDatagram(nowMs);
	}

	bool ReadDatagram(const uint8_t *data, size_t length, uint64_t nowMs) override
	{
		if (m_closed || data == nullptr || length == 0)
			return false;
		NoteTime(nowMs);
		if (!m_engine->Read(m_handle, data, length, nowMs)) {
			Close();
			return false;
		}
		return true;
	}

	bool CompleteDatagram(uint64_t nowMs) override
	{
		if (m_closed) {
			return false;
		}
		if (!m_engine->Flush(m_handle, *m_sink, m_address, m_port, nowMs)) {
			Close();
			return false;
		}
		m_flushOwed = false;
		OfferStreamIfJustOpened();
		EndConnectionIfStreamEnded();
		if (!m_closed) {
			m_engine->NotifyWritable(m_handle);
		}
		return true;
	}

	bool IsClosed() const override { return m_closed; }

	//! An inbound connection's peer, as a rendezvous vouched for it: its proof must come from
	//! that peer, and ours names it. Before the first datagram.
	void BindToVouchedPeer(const std::array<uint8_t, 16> &peer) { m_vouchedPeer = peer; }

	bool IsDialFor(const CUpDownClient *owner) override
	{
		return !m_closed && !m_streamOffered && owner != nullptr &&
		       m_ownerRef.GetClientChecked() == owner;
	}

	bool OwnsConnectionId(const std::string &cid) const override
	{
		return !m_closed && m_engine->OwnsConnectionId(m_handle, cid);
	}

	std::string GetIssuedConnectionId() const override { return m_closed ? std::string() : m_issuedCid; }

	EQuicReadProof LastReadProof() const override
	{
		return m_closed ? EQuicReadProof::None : m_engine->LastReadProof(m_handle);
	}

	void MoveTo(const CNetworkAddress &address, uint16_t port) override
	{
		m_address = address;
		m_port = port;
		// A later hello looks the peer's key up by this port (PinVerifiedStreamKeyIP()).
		if (m_attachedTransport != nullptr) {
			m_attachedTransport->MovePeerPort(port);
		}
	}

	std::vector<uint8_t> DrainStreamData() override
	{
		return m_closed ? std::vector<uint8_t>() : m_engine->DrainStreamData(m_handle);
	}

	void ExtendStreamReadWindow(size_t bytes) override
	{
		if (!m_closed) {
			m_engine->ExtendStreamReadWindow(m_handle, bytes);
			// The engine's Tick() writes nothing while no timer is due, and a sender blocked
			// on this window has nothing to send that would make us answer.
			m_flushOwed = true;
		}
	}

	void Tick(uint64_t nowMs) override
	{
		if (m_closed) {
			return;
		}
		NoteTime(nowMs);
		if (DeadlinePassed(nowMs)) {
			Close();
			return;
		}
		if (!m_engine->Tick(m_handle, *m_sink, m_address, m_port, nowMs)) {
			Close();
			return;
		}
		if (m_flushOwed) {
			m_flushOwed = false;
			if (!m_engine->Flush(m_handle, *m_sink, m_address, m_port, nowMs)) {
				Close();
				return;
			}
		}
		// A pending proof write deferred by pacing/congestion (TryExchangeEaqn1Proof()) has no
		// transport yet for IQuicNgtcp2Engine::NotifyWritable() to reach -- this tick, the same
		// moment that congestion easing or a loss-detection retransmit would otherwise be
		// noticed, is this connection's own equivalent retry point.
		OfferStreamIfJustOpened();
		EndConnectionIfStreamEnded();
		if (!m_closed) {
			m_engine->NotifyWritable(m_handle);
		}
	}

	// The handshake deadline is seconds away, so the core tick serves it.
	uint64_t NextExpiryMs() const override
	{
		if (m_closed) {
			return UINT64_MAX;
		}
		if (m_flushOwed) {
			return 0;
		}
		return m_engine->NextExpiryMs(m_handle);
	}

	// IQuicStreamOperations: CQuicSocketTransport's handle is this connection's own
	// IQuicNgtcp2Engine::Handle, but it is never read back here -- this connection already
	// knows which engine handle and stream it is. @p nowMs is CQuicSocketTransport's own injected
	// clock, read fresh in Flush(), not m_lastNowMs: this can run long after the last datagram/
	// tick this connection actually saw (the application writing on its own schedule), and
	// ngtcp2_conn_writev_stream()'s pacing/RTT math needs the real time of this call.
	std::ptrdiff_t WriteStream(
		IQuicStreamOperations::Handle, const uint8_t *data, size_t length, uint64_t nowMs) override
	{
		if (m_closed) {
			return -1;
		}
		return m_engine->WriteStreamData(m_handle, data, length, *m_sink, m_address, m_port, nowMs);
	}

	//! @p nowMs: see WriteStream().
	void CloseStream(IQuicStreamOperations::Handle, uint64_t nowMs) override
	{
		if (!m_closed) {
			// The transport is the one closing itself here -- detach before shutting the stream
			// down, so a byte that arrives in the gap is buffered (DrainStreamData()) rather than
			// delivered to a transport that just asked to stop hearing from this connection.
			m_engine->AttachTransport(m_handle, nullptr);
			m_attachedTransport = nullptr;
			NoteStreamClosing();
			// Graceful, not ShutdownStream()'s reset: a transport-initiated close is always a
			// voluntary one (CQuicSocketTransport::Close(), itself already having had its own
			// chance to flush anything queued) -- there is nothing here that justifies discarding
			// whatever the engine has already accepted and is still waiting to confirm.
			m_engine->CloseStreamGracefully(m_handle, *m_sink, m_address, m_port, nowMs);
			m_closedGracefully = true;
		}
	}

	void AbortStream(IQuicStreamOperations::Handle) override
	{
		if (!m_closed) {
			// Unlike CloseStream(): a write that failed outright means nothing about this stream
			// can be trusted enough to try preserving, so this resets it instead of asking for a
			// graceful FIN.
			m_engine->AttachTransport(m_handle, nullptr);
			m_attachedTransport = nullptr;
			NoteStreamClosing();
			m_engine->ShutdownStream(m_handle);
		}
	}

	void ExtendReadWindow(IQuicStreamOperations::Handle, size_t bytes) override
	{
		ExtendStreamReadWindow(bytes);
	}

	void Close() override { Finish(true); }

private:
	//! @p notifyPeer sends CONNECTION_CLOSE, unless the engine's own error forbids it, so a
	//! refused dial falls back at once rather than after the peer's idle timeout.
	void Finish(bool notifyPeer)
	{
		if (m_closed)
			return;
		m_closed = true;
		// The handed-off transport is owned by the caller and may outlive this connection.  Detach
		// it before destroying the engine handle so its destructor cannot call back through a
		// dangling IQuicStreamOperations reference.
		if (m_attachedTransport != nullptr) {
			// Invalidate the transport's copy of the handle before destroying the engine
			// handle.  Detaching only the engine callback leaves a handed-off transport
			// holding this connection as its IQuicStreamOperations reference; its destructor
			// would otherwise call CloseStream() through this object after it has gone away.
			m_attachedTransport->OnEnded();
			m_engine->AttachTransport(m_handle, nullptr);
			m_attachedTransport = nullptr;
		}
		if (notifyPeer) {
			m_engine->EndConnection(m_handle, *m_sink, m_address, m_port, m_lastNowMs);
		} else {
			m_engine->Destroy(m_handle);
		}
		m_handle = nullptr;
		CUpDownClient *owner = m_ownerRef.GetClientChecked();
		if (!m_suppressDialFailure && owner != nullptr && !m_streamOffered &&
			m_dialFailure != nullptr)
			m_dialFailure(owner, m_expectedPeerIdentity);
	}

	void NoteTime(uint64_t nowMs)
	{
		m_lastNowMs = nowMs;
		if (!m_firstSeenMs) {
			m_firstSeenMs = nowMs;
		}
	}

	void NoteStreamClosing()
	{
		if (!m_streamClosingSinceMs) {
			m_streamClosingSinceMs = m_lastNowMs;
		}
	}

	bool DeadlinePassed(uint64_t nowMs) const
	{
		if (!m_streamOffered) {
			return m_firstSeenMs && nowMs - *m_firstSeenMs >= kStreamOfferTimeoutMs;
		}
		return m_streamClosingSinceMs && nowMs - *m_streamClosingSinceMs >= kClosedStreamLingerMs;
	}

	// The point a connection has something worth handing to the rest of aMule: the stream we
	// write on has opened -- for a dial once OnExtendMaxLocalStreamsBidi() lets it open, for an
	// inbound connection once its handshake completes or, when the dialler allows none, once its
	// first data arrives (PickAcceptedWriteStream()).
	// Checked after every successful ProcessDatagram() and from Tick(), since either is a place
	// a stream can newly open.
	void OfferStreamIfJustOpened()
	{
		CUpDownClient *owner = m_ownerRef.GetClientChecked();
		if (m_streamOffered || (m_acceptor == nullptr && owner == nullptr) ||
			!m_engine->HasOpenStream(m_handle)) {
			return;
		}
		if (!m_proofExchanged && !TryExchangeEaqn1Proof()) {
			return;
		}
		auto owned = std::make_unique<CQuicSocketTransport>(*this,
			m_handle,
			m_address,
			m_port,
			nullptr,
			!m_hasExpectedPeerIdentity,
			m_transportClock);
		CQuicSocketTransport *raw = owned.get();
		std::unique_ptr<IStreamTransport> transport(std::move(owned));
		if (owner != nullptr) {
			if (m_outboundHandoff == nullptr || (m_outboundTransport = m_outboundHandoff(owner,
								     std::move(transport))) == nullptr) {
				// Refused (e.g. the owner already has a live connected socket): nothing will
				// ever make this handoff succeed later, so there is no reason to keep this
				// connection open until the idle timeout. Close() is safe to call from here:
				// it does not delete this connection object, and its own dial-failure
				// callback is itself harmless against an owner that is already connected
				// (TryToContact()'s live- socket guard makes that a no-op).
				Close();
				return;
			}
		} else if (!m_acceptor->AcceptStream(transport, m_address, m_port)) {
			// Refused: the transport the acceptor declined is still ours to destroy, exactly as
			// CUtpLibraryAdapter does for a refused uTP stream. Kept open, the connection would
			// be offered again on every tick.
			Close();
			return;
		}
		m_streamOffered = true;
		// Before the bytes below: the connect event sends our hello, and they may hold the peer's
		// (eMuleAI greets on a stream it accepts). Sent after our answer to that one, our hello
		// would reopen the handshake, and the peer's next packet would be refused. An accepted
		// stream gets no connect event: its peer speaks first.
		if (owner != nullptr) {
			raw->MarkConnected();
		} else {
			raw->MarkAccepted();
		}
		// Deliver whatever arrived after the proof (held back from the stream buffer while this
		// connection was still waiting on TryExchangeEaqn1Proof()), then everything from here on
		// goes straight to it (see AttachTransport()'s contract).
		if (!m_proofBuffer.empty()) {
			raw->OnPayload(m_proofBuffer.data(), m_proofBuffer.size());
			m_proofBuffer.clear();
		}
		const std::vector<uint8_t> buffered = m_engine->DrainStreamData(m_handle);
		if (!buffered.empty()) {
			raw->OnPayload(buffered.data(), buffered.size());
		}
		m_engine->AttachTransport(m_handle, raw);
		m_attachedTransport = raw;
	}

	//! The peer we called, or the one a rendezvous vouched for; null if we know neither.
	const std::array<uint8_t, 16> *ExpectedPeer() const
	{
		if (m_hasExpectedPeerIdentity) {
			return &m_expectedPeerIdentity;
		}
		return m_vouchedPeer ? &*m_vouchedPeer : nullptr;
	}

	//! The EAQN1 exchange (QuicNattProtocol.h): each side writes its proof (EAQN1, its hash, the
	//! hash it is calling) as the first bytes on the stream it writes on, and checks the peer's
	//! before the connection counts as made. Both sides lead, as eMuleAI and eMuleQt do: they queue
	//! their proof once the handshake completes (NgTcp2GnuTlsBridge.cpp OnHandshakeCompleted(),
	//! QuicNatConnection.cpp openLocalStream()), without waiting for ours. A dial names the peer
	//! it called, and an inbound connection the peer a rendezvous vouched for (ExpectedPeer());
	//! with neither, that hash stays zero, which every implementation's check accepts.
	//!
	//! Returns true once both sides of the exchange are done and the connection is ready to be
	//! handed to the acceptor; false to keep waiting, either for ours (m_ourProof) to finish going
	//! out or for more of the peer's proof. ngtcp2 pacing can defer our write (0 bytes accepted)
	//! when it comes at the same ts as the handshake-completion flush. That is "not yet", never a
	//! failure: the write is retried from ProcessDatagram()/Tick(). Only a failed validation or a
	//! fatal write error closes the connection.
	bool TryExchangeEaqn1Proof()
	{
		// Ours goes out before we read: a side that waits for the other to speak first waits
		// forever.
		if (!m_proofInitiated) {
			const auto proof = QuicNatt::BuildEaqn1Proof(m_localIdentity, ExpectedPeer());
			m_ourProof.assign(proof.begin(), proof.end());
			m_proofInitiated = true;
		}
		if (!m_ourProof.empty()) {
			const std::ptrdiff_t written = m_engine->WriteStreamData(m_handle,
				m_ourProof.data(),
				m_ourProof.size(),
				*m_sink,
				m_address,
				m_port,
				m_lastNowMs);
			if (written < 0) {
				// A fatal connection error (flow control, congestion and pacing report 0):
				// fail closed, as every other RFC 9000 admission check here does.
				Close();
				return false;
			}
			if (written > 0) {
				m_ourProof.erase(m_ourProof.begin(), m_ourProof.begin() + written);
			}
			if (!m_ourProof.empty()) {
				return false;
			}
		}
		if (!m_peerProofValidated) {
			const std::vector<uint8_t> drained = m_engine->DrainStreamData(m_handle);
			m_proofBuffer.insert(m_proofBuffer.end(), drained.begin(), drained.end());
			if (m_proofBuffer.size() < QuicNatt::EAQN1_PROOF_SIZE) {
				return false;
			}
			// The proof must be meant for us and, when we know the peer, come from it.
			if (!QuicNatt::ValidateEaqn1Proof(m_proofBuffer.data(),
				    m_proofBuffer.size(),
				    m_localIdentity,
				    ExpectedPeer())) {
				Close();
				return false;
			}
			m_proofBuffer.erase(
				m_proofBuffer.begin(), m_proofBuffer.begin() + QuicNatt::EAQN1_PROOF_SIZE);
			m_peerProofValidated = true;
		}
		m_proofExchanged = true;
		return true;
	}

	//! The session's stream ending -- cleanly (stream_close) or by reset (stream_reset), from
	//! either side -- leaves nothing left to use this connection for. Without this, a connection whose
	//! stream ended stays alive doing nothing until CQuicContext::kIdleTimeoutMs finally reclaims it:
	//! every finished eD2k session would hold one of CQuicContext::kMaxConnectionsPerScope's slots for up
	//! to a minute after it had nothing left to do. Through Close(), so a stream that ends before it is
	//! offered still reports the dial as failed.
	// After our FIN, the peer's ACK of all we sent is enough: eMuleAI never answers a FIN, and
	// eMuleQt ends its own side the same way, once its data is acknowledged.
	void EndConnectionIfStreamEnded()
	{
		if (!m_closed && (m_engine->IsStreamEnded(m_handle) ||
					 (m_closedGracefully && m_engine->IsSendAcked(m_handle)))) {
			Close();
		}
	}

	std::shared_ptr<IQuicNgtcp2Engine> m_engine;
	std::shared_ptr<IQuicDatagramSink> m_sink;
	IQuicNgtcp2Engine::Handle m_handle;
	CNetworkAddress m_address;
	uint16_t m_port;
	std::string m_issuedCid;
	IQuicStreamAcceptor *m_acceptor;
	const std::array<uint8_t, 16> m_localIdentity;
	std::function<uint64_t()> m_transportClock;
	const bool m_hasExpectedPeerIdentity;
	const std::array<uint8_t, 16> m_expectedPeerIdentity;
	std::optional<std::array<uint8_t, 16>> m_vouchedPeer;
	CClientRef m_ownerRef;
	CQuicSocketTransport *m_outboundTransport = nullptr;
	CQuicSocketTransport *m_attachedTransport = nullptr;
	CQuicNgtcp2Factory::OutboundHandoff m_outboundHandoff;
	CQuicDialFailure m_dialFailure;
	//! Accumulated until it reaches EAQN1_PROOF_SIZE: a peer's proof can in principle arrive
	//! split across more than one recv_stream_data() delivery, and nothing shorter than the
	//! full proof is safe to validate.
	std::vector<uint8_t> m_proofBuffer;
	bool m_peerProofValidated = false;
	//! The remainder of our own proof still waiting to go out, trimmed from the front as
	//! WriteStreamData() accepts bytes of it -- empty after a full write, with
	//! m_proofInitiated distinguishing that state from not yet being queued.
	std::vector<uint8_t> m_ourProof;
	// Our proof is built once: a drained one is not rebuilt while the peer's is pending.
	bool m_proofInitiated = false;
	bool m_proofExchanged = false;
	uint64_t m_lastNowMs = 0;
	std::optional<uint64_t> m_firstSeenMs;
	std::optional<uint64_t> m_streamClosingSinceMs;
	bool m_closedGracefully = false; // CloseStream() asked for our FIN
	bool m_flushOwed = false;
	bool m_streamOffered = false;
	bool m_closed = false;
	bool m_suppressDialFailure = false;
};

class CProductionNgtcp2Engine final : public IQuicNgtcp2Engine
{
public:
	CProductionNgtcp2Engine()
	: m_retrySecretReady(gnutls_rnd(GNUTLS_RND_KEY, m_retrySecret.data(), m_retrySecret.size()) == 0)
	{
	}

	~CProductionNgtcp2Engine() override
	{
		for (auto &connection : m_connections) {
			ngtcp2_conn_del(connection.second.conn);
		}
	}

	EQuicInitialAddress ValidateInitialAddress(const CQuicInitialMetadata &metadata,
		const CNetworkAddress &address,
		uint16_t port,
		IQuicDatagramSink &sink,
		uint64_t nowMs) override
	{
		ngtcp2_sockaddr_union remote;
		ngtcp2_socklen remoteLength = 0;
		ngtcp2_cid clientScid = {};
		ngtcp2_cid clientDcid = {};
		if (!m_retrySecretReady || !TokenAddress(address, port, remote, remoteLength) ||
			!AssignCid(clientScid, metadata.sourceCid) ||
			!AssignCid(clientDcid, metadata.destinationCid)) {
			return EQuicInitialAddress::Refused;
		}
		uint8_t packet[kMaxUdpPayload];
		ngtcp2_ssize written = -1;
		if (IsRetryToken(metadata.token)) {
			ngtcp2_cid originalDcid = {};
			if (VerifyRetryToken(metadata, remote, remoteLength, nowMs, originalDcid)) {
				return EQuicInitialAddress::Proven;
			}
			// The client follows one Retry only; without the close it waits out its timeout.
			written = ngtcp2_crypto_write_connection_close(packet,
				sizeof(packet),
				metadata.version,
				&clientScid,
				&clientDcid,
				NGTCP2_INVALID_TOKEN,
				nullptr,
				0);
		} else {
			written = WriteRetry(packet,
				sizeof(packet),
				metadata.version,
				clientScid,
				clientDcid,
				remote,
				remoteLength,
				nowMs);
		}
		if (written <= 0 || !sink.SendDatagram(packet, static_cast<size_t>(written), address, port)) {
			return EQuicInitialAddress::Refused;
		}
		return EQuicInitialAddress::Answered;
	}

	// One eD2k byte stream per connection. Each side writes on a stream it opens and reads the
	// first stream the peer sends on, as eMuleAI and eMuleQt do. Data on any other stream is
	// ignored. An accepted connection opens its stream once the handshake completes; a dialler
	// that lets us open none (aMule before #2572) gets its answer on its own stream.
	static int OnHandshakeCompleted(ngtcp2_conn *conn, void *userData)
	{
		auto *engine = static_cast<CProductionNgtcp2Engine *>(userData);
		auto it = engine->m_connections.find(conn);
		if (it != engine->m_connections.end()) {
			PickAcceptedWriteStream(it->second);
		}
		return 0;
	}

	static int OnRecvStreamData(ngtcp2_conn *conn,
		uint32_t flags,
		int64_t streamId,
		uint64_t,
		const uint8_t *data,
		size_t datalen,
		void *userData,
		void *)
	{
		auto *engine = static_cast<CProductionNgtcp2Engine *>(userData);
		auto it = engine->m_connections.find(conn);
		if (it == engine->m_connections.end()) {
			return 0;
		}
		++it->second.progress;
		if (it->second.readStreamId < 0) {
			it->second.readStreamId = streamId;
			PickAcceptedWriteStream(it->second);
		}
		if (it->second.readStreamId != streamId) {
			// Unread, but its credit goes back: it must not use up the connection window.
			ngtcp2_conn_extend_max_stream_offset(conn, streamId, datalen);
			ngtcp2_conn_extend_max_offset(conn, datalen);
			return 0;
		}
		// Once a transport is attached (AttachTransport()), bytes go straight to it: buffering
		// them in receivedData too would silently duplicate everything DrainStreamData() already
		// handed to whoever attached the transport in the first place.
		if (it->second.transport != nullptr) {
			it->second.transport->OnPayload(data, datalen);
		} else {
			it->second.receivedData.insert(it->second.receivedData.end(), data, data + datalen);
		}
		// The peer will send no more on this stream -- IsStreamEnded() picks this up the same way
		// it does stream_close/stream_reset below, from the earliest signal rather than waiting on
		// confirmation that both sides are fully done.
		if (flags & NGTCP2_STREAM_DATA_FLAG_FIN) {
			it->second.streamEnded = true;
		}

		return 0;
	}

	// stream_close is not called if the connection itself closes first -- irrelevant here, since
	// that only happens once this same streamEnded flag has already made EndConnection() do
	// exactly that.
	static int OnStreamClose(
		ngtcp2_conn *conn, uint32_t, int64_t streamId, uint64_t, void *userData, void *)
	{
		auto *engine = static_cast<CProductionNgtcp2Engine *>(userData);
		auto it = engine->m_connections.find(conn);
		if (it != engine->m_connections.end() && it->second.IsSessionStream(streamId)) {
			it->second.streamEnded = true;
		}
		return 0;
	}

	static int OnStreamReset(
		ngtcp2_conn *conn, int64_t streamId, uint64_t, uint64_t, void *userData, void *)
	{
		auto *engine = static_cast<CProductionNgtcp2Engine *>(userData);
		auto it = engine->m_connections.find(conn);
		if (it != engine->m_connections.end() && it->second.IsSessionStream(streamId)) {
			it->second.streamEnded = true;
		}
		return 0;
	}

	// The client's own CreateClient() opens no stream eagerly: right after ngtcp2_conn_client_new()
	// the peer's transport parameters have not arrived, so the local bidi stream limit is still 0
	// and ngtcp2_conn_open_bidi_stream() would fail with NGTCP2_ERR_STREAM_ID_BLOCKED. This
	// callback fires once the handshake raises that limit (max_streams > 0), which is the first
	// point opening a stream can succeed; CQuicNgtcp2Connection::OfferStreamIfJustOpened(), called
	// right after Read()/Flush() in ProcessDatagram() and again from Tick(), notices the open
	// stream and sends the EAQN1 proof. Only this connection's own one stream is ever opened, so
	// the existing streamId guard below also protects against ngtcp2 calling back again.
	static int OnExtendMaxLocalStreamsBidi(ngtcp2_conn *conn, uint64_t maxStreams, void *userData)
	{
		if (maxStreams == 0) {
			return 0;
		}
		auto *engine = static_cast<CProductionNgtcp2Engine *>(userData);
		auto it = engine->m_connections.find(conn);
		if (it == engine->m_connections.end() || it->second.streamId >= 0) {
			return 0;
		}
		int64_t streamId = -1;
		if (ngtcp2_conn_open_bidi_stream(conn, &streamId, nullptr) == 0) {
			it->second.streamId = streamId;
		}
		return 0;
	}

	//! See ConnectionInfo::unackedSendChunks: this is what makes it safe for WriteStreamData()'s
	//! caller to free its own copy the instant that call returns -- it erases our copy instead,
	//! once (and only once) ngtcp2 will never need to read it again.
	static int OnAckedStreamData(
		ngtcp2_conn *conn, int64_t streamId, uint64_t, uint64_t datalen, void *userData, void *)
	{
		auto *engine = static_cast<CProductionNgtcp2Engine *>(userData);
		auto it = engine->m_connections.find(conn);
		if (it == engine->m_connections.end()) {
			return 0;
		}
		++it->second.progress;
		if (it->second.streamId != streamId) {
			return 0;
		}
		ConnectionInfo &info = it->second;
		// Sequential, non-overlapping, gap-free per the ngtcp2 contract, but not necessarily
		// aligned to our own chunk boundaries (one acked_stream_data_offset() call can cover
		// several chunks, or only part of one): walk the front, consuming as we go, and only ever
		// pop_front() a chunk once it is acknowledged in full. A chunk still owes bytes ngtcp2
		// might read again for retransmission right up until that point, so its buffer must never
		// move or shrink before then.
		size_t remaining = datalen;
		while (remaining > 0 && !info.unackedSendChunks.empty()) {
			const size_t frontSize = info.unackedSendChunks.front().size();
			const size_t available = frontSize - info.frontChunkAcked;
			const size_t consumed = std::min(remaining, available);
			info.frontChunkAcked += consumed;
			remaining -= consumed;
			info.unackedSendBytes -= consumed;
			if (info.frontChunkAcked == frontSize) {
				info.unackedSendChunks.pop_front();
				info.frontChunkAcked = 0;
			}
		}
		return 0;
	}

	Handle CreateServer(const CQuicTlsPolicy &policy,
		const CNetworkAddress &address,
		uint16_t port,
		const CQuicInitialMetadata &metadata,
		uint64_t nowMs) override
	{
		// Each connection gets its own GnuTLS session: a gnutls_session_t holds one handshake's
		// worth of state and cannot be shared across connections. policy.credentials -- a
		// certificate and key -- is the only part of the policy actually read here, and is safe
		// to share across every connection this engine ever creates.
		if (policy.credentials == nullptr) {
			return nullptr;
		}
		auto tlsSession = std::make_unique<CQuicGnuTlsSession>();
		const auto *alpn = reinterpret_cast<const uint8_t *>(QuicNatt::QUIC_NATT_ALPN);
		const size_t alpnLength = sizeof(QuicNatt::QUIC_NATT_ALPN) - 1;
		if (!tlsSession->ConfigureTls13Alpn(*policy.credentials, nullptr, alpn, alpnLength, true)) {
			return nullptr;
		}
		if (ngtcp2_crypto_gnutls_configure_server_session(tlsSession->NativeGnuTlsSession()) != 0) {
			return nullptr;
		}

		ngtcp2_cid dcid = {};
		if (!AssignCid(dcid, metadata.sourceCid)) {
			return nullptr;
		}

		// With a token, the client's first DCID is the one in the token, and this Initial's DCID
		// is our Retry's SCID (RFC 9000 section 7.3).
		const bool retried = !metadata.token.empty();
		ngtcp2_cid originalDcid = {};
		ngtcp2_cid retryScid = {};
		if (retried) {
			ngtcp2_sockaddr_union remote;
			ngtcp2_socklen remoteLength = 0;
			if (!m_retrySecretReady || !IsRetryToken(metadata.token) ||
				!TokenAddress(address, port, remote, remoteLength) ||
				!VerifyRetryToken(metadata, remote, remoteLength, nowMs, originalDcid) ||
				!AssignCid(retryScid, metadata.destinationCid)) {
				return nullptr;
			}
		} else if (!AssignCid(originalDcid, metadata.destinationCid)) {
			return nullptr;
		}

		ngtcp2_cid scid = {};
		if (!AssignCid(scid, RandomServerCid())) {
			return nullptr;
		}

		ngtcp2_path_storage path;
		InitZeroPath(path);

		// ngtcp2's own GnuTLS crypto helpers replace the fail-closed stand-ins this engine used
		// before a real TLS session existed: they drive the actual TLS 1.3 handshake, key
		// installation and AEAD operations through the session configured above.
		ngtcp2_callbacks callbacks = MakeCallbacks();
		callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
		callbacks.handshake_completed = OnHandshakeCompleted;

		ngtcp2_settings settings = MakeSettings(nowMs);
		if (retried) {
			settings.token = reinterpret_cast<const uint8_t *>(metadata.token.data());
			settings.tokenlen = metadata.token.size();
			settings.token_type = NGTCP2_TOKEN_TYPE_RETRY;
		}

		ngtcp2_transport_params params = {};
		ngtcp2_transport_params_default(&params);
		params.max_udp_payload_size = kMaxUdpPayload;
		// ngtcp2_transport_params_default() leaves this at 0 (disabled): handle_expiry() would
		// then never end a quiescent connection on its own, and a peer that goes silent would
		// hold its admission slot for good.
		params.max_idle_timeout = NanosecondsFromMs(kIdleTimeoutMs);
		params.original_dcid = originalDcid;
		params.original_dcid_present = 1;
		if (retried) {
			params.retry_scid = retryScid;
			params.retry_scid_present = 1;
		}
		// We read the dialler's stream, so only the remote-initiated windows matter: what the dialler
		// writes on our own stream is ignored. ExtendReadWindow() reopens these as the application
		// drains its read buffer, once a real stream exists.
		params.initial_max_stream_data_bidi_remote = CQuicSocketTransport::kReadWindow;
		params.initial_max_stream_data_uni = CQuicSocketTransport::kReadWindow;
		params.initial_max_data = CQuicSocketTransport::kReadWindow;
		// ngtcp2_transport_params_default() leaves this at 0, meaning "the peer may open no
		// bidirectional stream at all". The dialler needs exactly one.
		params.initial_max_streams_bidi = 1;

		ngtcp2_conn *conn = nullptr;
		if (ngtcp2_conn_server_new(&conn,
			    &dcid,
			    &scid,
			    &path.path,
			    metadata.version,
			    &callbacks,
			    &settings,
			    &params,
			    nullptr,
			    this) != 0 ||
			conn == nullptr) {
			return nullptr;
		}
		return RegisterConnection(conn, scid, std::move(tlsSession), nowMs);
	}

	// This endpoint dials out and opens its one local application stream first. It sends the
	// EAQN1 proof on that stream; the peer's proof arrives on the first stream the peer sends on
	// (OnRecvStreamData()).
	Handle CreateClient(const CQuicTlsPolicy &,
		const CNetworkAddress &,
		uint16_t,
		const std::array<uint8_t, 16> &expectedPeerIdentity,
		uint64_t nowMs) override
	{
		auto tlsSession = std::make_unique<CQuicGnuTlsClientSession>();
		const auto *alpn = reinterpret_cast<const uint8_t *>(QuicNatt::QUIC_NATT_ALPN);
		const size_t alpnLength = sizeof(QuicNatt::QUIC_NATT_ALPN) - 1;
		IQuicTlsCredentials noCredentials; // Unused: see CQuicGnuTlsClientSession's own comment.
		if (!tlsSession->ConfigureTls13Alpn(noCredentials, nullptr, alpn, alpnLength, true)) {
			return nullptr;
		}

		ngtcp2_cid dcid = {};
		ngtcp2_cid scid = {};
		dcid.datalen = 8;
		scid.datalen = 8;
		Ngtcp2Random(dcid.data, dcid.datalen, nullptr);
		Ngtcp2Random(scid.data, scid.datalen, nullptr);

		ngtcp2_path_storage path;
		InitZeroPath(path);

		ngtcp2_callbacks callbacks = MakeCallbacks();
		callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
		callbacks.recv_retry = ngtcp2_crypto_recv_retry_cb;
		// A dial opens its stream here; an accepted connection opens its own in
		// PickAcceptedWriteStream(). See OnExtendMaxLocalStreamsBidi's own comment.
		callbacks.extend_max_local_streams_bidi = OnExtendMaxLocalStreamsBidi;

		ngtcp2_settings settings = MakeSettings(nowMs);

		ngtcp2_transport_params params = {};
		ngtcp2_transport_params_default(&params);
		params.max_udp_payload_size = kMaxUdpPayload;
		params.max_idle_timeout = NanosecondsFromMs(kIdleTimeoutMs);
		// The peer answers on our stream (_bidi_local) or on one stream of its own (_bidi_remote).
		params.initial_max_stream_data_bidi_local = CQuicSocketTransport::kReadWindow;
		params.initial_max_stream_data_bidi_remote = CQuicSocketTransport::kReadWindow;
		params.initial_max_streams_bidi = 1;
		params.initial_max_data = CQuicSocketTransport::kReadWindow;

		ngtcp2_conn *conn = nullptr;
		if (ngtcp2_conn_client_new(&conn,
			    &dcid,
			    &scid,
			    &path.path,
			    NGTCP2_PROTO_VER_V1,
			    &callbacks,
			    &settings,
			    &params,
			    nullptr,
			    this) != 0 ||
			conn == nullptr) {
			return nullptr;
		}
		Handle handle = RegisterConnection(conn, scid, std::move(tlsSession), nowMs);
		m_connections.at(handle).dial = true;
		return handle;
	}

	bool Read(Handle handle, const uint8_t *data, size_t length, uint64_t nowMs) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return false;
		}
		it->second.heardPeer = true;
		it->second.handshakeResendsLeft = 0;
		it->second.handshakeResend.clear();
		const ngtcp2_tstamp ts = AdvanceTime(it->second, nowMs);
		ngtcp2_path_storage path;
		InitZeroPath(path);
		// RFC 9000 never requires this engine to know the peer's real address to process a
		// packet correctly: both endpoints of the path are left zero on every call, so ngtcp2
		// never observes a path change and never attempts connection migration. The actual
		// peer address this connection talks to is CQuicNgtcp2Connection's own m_address/m_port,
		// used when flushing output -- not anything ngtcp2 derives from this path. CQuicContext
		// moves it to the port a peer's NAT moved to (DecideQuicMove()).
		const uint64_t progressBefore = it->second.progress;
		t_decryptedPackets = 0;
		const int rv = ngtcp2_conn_read_pkt(it->second.conn, &path.path, nullptr, data, length, ts);
		if (rv != 0) {
			it->second.closeError = rv;
		}
		EQuicReadProof proof = EQuicReadProof::None;
		if (rv == 0 && it->second.progress != progressBefore) {
			proof = EQuicReadProof::Progress;
		} else if (rv == 0 && t_decryptedPackets != 0) {
			proof = EQuicReadProof::Authenticated;
		}
		it->second.lastReadProof = proof;
		return rv == 0;
	}

	EQuicReadProof LastReadProof(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		return it != m_connections.end() ? it->second.lastReadProof : EQuicReadProof::None;
	}

	bool Flush(Handle handle,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t nowMs) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return false;
		}
		const ngtcp2_tstamp ts = AdvanceTime(it->second, nowMs);
		return FlushConnection(it->second, sink, address, port, ts);
	}

	bool Tick(Handle handle,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t nowMs) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return false;
		}
		// First, so the expiry below includes the pacing deadline of the burst it closes.
		const ngtcp2_tstamp ts = AdvanceTime(it->second, nowMs);
		ResendHandshakeIfDue(it->second, sink, address, port, nowMs);
		// "Nothing due yet" is the overwhelmingly common case on every tick: UINT64_MAX means no
		// timer is armed at all, and an unexpired one is simply not this tick's problem.
		if (ngtcp2_conn_get_expiry(it->second.conn) > ts) {
			return true;
		}
		// Fatal here means the timer handling itself concluded the connection is over (RFC 9000
		// section 10.1: the idle timeout elapsed) -- not that a send failed, which FlushConnection()
		// below still reports on its own.
		const int rv = ngtcp2_conn_handle_expiry(it->second.conn, ts);
		if (rv != 0) {
			it->second.closeError = rv;
			return false;
		}
		return FlushConnection(it->second, sink, address, port, ts);
	}

	uint64_t NextExpiryMs(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return UINT64_MAX;
		}
		// Until a Tick() closes the burst, ngtcp2 has not paced it, so its expiry would not
		// include the burst's own pacing deadline.
		if (it->second.burstOpen) {
			return it->second.burstTs / UINT64_C(1000000);
		}
		const ngtcp2_tstamp expiry = ngtcp2_conn_get_expiry(it->second.conn);
		const uint64_t expiryMs =
			expiry == UINT64_MAX ? UINT64_MAX : (expiry + UINT64_C(999999)) / UINT64_C(1000000);
		if (it->second.handshakeResendsLeft > 0) {
			return std::min(expiryMs, it->second.nextHandshakeResendMs);
		}
		return expiryMs;
	}

	bool OwnsConnectionId(Handle handle, const std::string &cid) const override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return false;
		}

		const size_t count = ngtcp2_conn_get_scid(it->second.conn, nullptr);
		std::vector<ngtcp2_cid> scids(count);
		ngtcp2_conn_get_scid(it->second.conn, scids.data());
		for (const ngtcp2_cid &scid : scids) {
			if (cid.size() == scid.datalen &&
				std::memcmp(cid.data(), scid.data, scid.datalen) == 0) {
				return true;
			}
		}
		return false;
	}

	std::string GetIssuedConnectionId(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		return it == m_connections.end() ? std::string() : it->second.issuedCid;
	}

	uint64_t GetAdvertisedReadWindow(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return 0;
		}
		return ngtcp2_conn_get_local_transport_params(it->second.conn)->initial_max_data;
	}

	std::vector<uint8_t> DrainStreamData(Handle handle) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return {};
		}
		std::vector<uint8_t> data;
		data.swap(it->second.receivedData);
		return data;
	}

	void ExtendStreamReadWindow(Handle handle, size_t bytes) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return;
		}
		const int64_t readStream =
			it->second.readStreamId >= 0 ? it->second.readStreamId : it->second.streamId;
		if (readStream < 0) {
			return;
		}
		ngtcp2_conn_extend_max_stream_offset(it->second.conn, readStream, bytes);
		ngtcp2_conn_extend_max_offset(it->second.conn, bytes);
	}

	bool HasOpenStream(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		return it != m_connections.end() && it->second.streamId >= 0;
	}

	bool OpenLocalBidiStream(Handle handle) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end() || it->second.streamId >= 0) {
			return false;
		}
		int64_t streamId = -1;
		if (ngtcp2_conn_open_bidi_stream(it->second.conn, &streamId, nullptr) != 0) {
			return false;
		}
		it->second.streamId = streamId;
		return true;
	}

	void AttachTransport(Handle handle, CQuicSocketTransport *transport) override
	{
		auto it = m_connections.find(handle);
		if (it != m_connections.end()) {
			it->second.transport = transport;
		}
	}

	std::ptrdiff_t WriteStreamData(Handle handle,
		const uint8_t *data,
		size_t length,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t nowMs) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end() || it->second.streamId < 0) {
			return -1;
		}
		ConnectionInfo &info = it->second;
		const ngtcp2_tstamp ts = AdvanceTime(info, nowMs);
		// Packet after packet in the one burst NoteBurstWrite() keeps open, until ngtcp2 takes
		// nothing more (pacing, congestion, flow control) or the data runs out. Bounded like
		// FlushConnection(), so a caller with a large queue cannot hold this thread indefinitely.
		size_t accepted = 0;
		for (int round = 0; round < kMaxFlushPacketsPerCall && accepted < length; ++round) {
			bool packetSent = false;
			const std::ptrdiff_t n = WriteStreamPacket(info,
				data + accepted,
				length - accepted,
				sink,
				address,
				port,
				ts,
				packetSent);
			if (n < 0) {
				return -1;
			}
			// A packet of ACKs or retransmissions with no room left for new data is progress too.
			if (n == 0 && !packetSent) {
				break;
			}
			accepted += static_cast<size_t>(n);
		}
		return static_cast<std::ptrdiff_t>(accepted);
	}

	void ShutdownStream(Handle handle) override
	{
		auto it = m_connections.find(handle);
		if (it != m_connections.end() && it->second.streamId >= 0) {
			ngtcp2_conn_shutdown_stream(it->second.conn, 0, it->second.streamId, 0);
		}
	}

	void CloseStreamGracefully(Handle handle,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t nowMs) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end() || it->second.streamId < 0) {
			return;
		}
		const ngtcp2_tstamp ts = AdvanceTime(it->second, nowMs);
		if (!TryWriteGracefulFin(it->second, sink, address, port, ts)) {
			// Pacing/congestion kept this from fitting into a packet right now: ngtcp2 does not
			// record the FIN until it actually serializes, so retry on the next real
			// FlushConnection() call instead of giving up here.
			it->second.pendingGracefulFin = true;
		}
	}

	bool IsStreamEnded(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		return it != m_connections.end() && it->second.streamEnded;
	}

	bool IsSendAcked(Handle handle) const override
	{
		auto it = m_connections.find(handle);
		return it != m_connections.end() && !it->second.pendingGracefulFin &&
		       it->second.unackedSendChunks.empty();
	}

	void EndConnection(Handle handle,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t nowMs) override
	{
		auto it = m_connections.find(handle);
		if (it == m_connections.end()) {
			return;
		}
		const int closeError = it->second.closeError;
		if (!IsSilentClose(closeError)) {
			uint8_t buf[kMaxUdpPayload];
			ngtcp2_path_storage path;
			InitZeroPath(path);
			ngtcp2_pkt_info pi = {};
			ngtcp2_ccerr ccerr;
			if (closeError == NGTCP2_ERR_CRYPTO) {
				ngtcp2_ccerr_set_tls_alert(
					&ccerr, ngtcp2_conn_get_tls_alert(it->second.conn), nullptr, 0);
			} else if (closeError != 0) {
				ngtcp2_ccerr_set_liberr(&ccerr, closeError, nullptr, 0);
			} else {
				ngtcp2_ccerr_default(&ccerr);
			}
			const ngtcp2_tstamp ts = AdvanceTime(it->second, nowMs);
			// A best-effort courtesy, not a requirement for correctness on this side: Destroy()
			// below reclaims the slot either way, whether or not the peer ever sees this.
			const ngtcp2_ssize written = ngtcp2_conn_write_connection_close(
				it->second.conn, &path.path, &pi, buf, sizeof(buf), &ccerr, ts);
			if (written > 0) {
				sink.SendDatagram(buf, static_cast<size_t>(written), address, port);
			}
		}
		Destroy(handle);
	}

	void NotifyWritable(Handle handle) override
	{
		auto it = m_connections.find(handle);
		if (it != m_connections.end() && it->second.transport != nullptr) {
			it->second.transport->OnWritable();
		}
	}

	void Destroy(Handle handle) override
	{
		auto it = m_connections.find(handle);
		if (it != m_connections.end()) {
			// A transport can still be attached if the connection ends on its own (e.g. a
			// protocol error, or the peer closing) rather than through the transport's own
			// Close(): tell it the stream it was built on is gone before the handle it holds
			// becomes dangling.
			if (it->second.transport != nullptr) {
				it->second.transport->OnEnded();
			}
			ngtcp2_conn_del(it->second.conn);
			m_connections.erase(it);
		}
	}

private:
	struct ConnectionInfo
	{
		ngtcp2_conn *conn = nullptr;
		std::string issuedCid;
		//! CQuicGnuTlsSession for a server (CreateServer()) connection, CQuicGnuTlsClientSession
		//! for a client (CreateClient()) one -- held by base pointer since nothing else in this
		//! struct cares which.
		std::unique_ptr<IQuicNgtcp2TlsSession> tlsSession;
		ngtcp2_crypto_conn_ref connRef{};
		//! The stream we write on: our own, or the dialler's when it let us open none
		//! (PickAcceptedWriteStream()).
		int64_t streamId = -1;
		//! The stream the peer writes on: the first one it sends data on.
		int64_t readStreamId = -1;
		std::vector<uint8_t> receivedData;
		//! Non-owning: set by AttachTransport() once the caller has handed the stream off. The
		//! caller is responsible for keeping it alive and for calling AttachTransport(handle,
		//! nullptr) before the transport is destroyed.
		CQuicSocketTransport *transport = nullptr;
		//! ngtcp2_conn_writev_stream() requires the bytes covered by its returned *pdatalen to stay
		//! intact until acked_stream_data_offset() confirms them or the stream closes: it keeps the
		//! raw pointer from the ngtcp2_vec it was given and reads from it again to retransmit, it
		//! does not copy. WriteStreamData()'s caller (CQuicSocketTransport::Flush()) frees its own
		//! copy the moment that call returns, so the ngtcp2_vec must point here instead -- one
		//! std::vector per accepted WriteStreamData() call, so a chunk's address never moves while
		//! unacknowledged (unlike erasing from the front of one shared buffer, which would). Each
		//! is resized down, never up, to whatever ngtcp2 actually consumed, and only ever erased
		//! whole, from the front, once OnAckedStreamData() confirms it in full.
		std::deque<std::vector<uint8_t>> unackedSendChunks;
		size_t unackedSendBytes = 0; //!< Sum of unackedSendChunks sizes; the size cap reads this.
		size_t frontChunkAcked = 0; //!< Bytes of unackedSendChunks.front() acked_stream_data_offset()
					    //!< already confirmed.
		//! Set by OnRecvStreamData()'s FIN flag, OnStreamClose(), or OnStreamReset() -- whichever
		//! notices first that the session's stream is done.
		bool streamEnded = false;
		//! The fatal ngtcp2 error from Read() or Tick(), or 0; EndConnection() reports it.
		int closeError = 0;
		//! Counts stream data received and data acknowledged: ngtcp2 reports either only for a
		//! packet it did not drop as a duplicate.
		uint64_t progress = 0;
		EQuicReadProof lastReadProof = EQuicReadProof::None;
		//! CloseStreamGracefully() asked for a FIN that writev_stream() could not fit into a
		//! packet right then (pacing/congestion: ngtcp2 does not record the FIN internally unless
		//! the frame actually got serialized, so a blocked attempt is not retried on its own).
		//! FlushConnection() clears this once a real FlushConnection() call -- with a later,
		//! genuinely advanced ts -- gets it out.
		bool pendingGracefulFin = false;
		//! The latest time given to ngtcp2 for this connection. See AdvanceTime().
		ngtcp2_tstamp lastTs = 0;
		//! The write burst still open: everything written at burstTs since the last
		//! ngtcp2_conn_update_pkt_tx_time(). See NoteBurstWrite().
		bool burstOpen = false;
		ngtcp2_tstamp burstTs = 0;
		//! A dial's last long-header datagram, resent every kHandshakeResendMs until the first
		//! datagram from the peer (RememberHandshakeDatagram(), ResendHandshakeIfDue()).
		bool dial = false;
		bool heardPeer = false;
		std::vector<uint8_t> handshakeResend;
		int handshakeResendsLeft = 0;
		uint64_t nextHandshakeResendMs = 0;

		bool IsSessionStream(int64_t id) const
		{
			return id >= 0 && (id == streamId || id == readStreamId);
		}
	};

	static ngtcp2_callbacks MakeCallbacks()
	{
		ngtcp2_callbacks callbacks = {};
		callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
		callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
		callbacks.decrypt = CountingDecrypt;
		callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
		callbacks.rand = Ngtcp2Random;
		callbacks.get_new_connection_id = Ngtcp2NewConnectionId;
		callbacks.update_key = ngtcp2_crypto_update_key_cb;
		callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
		callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
		callbacks.get_path_challenge_data = ngtcp2_crypto_get_path_challenge_data_cb;
		callbacks.recv_stream_data = OnRecvStreamData;
		callbacks.acked_stream_data_offset = OnAckedStreamData;
		callbacks.stream_close = OnStreamClose;
		callbacks.stream_reset = OnStreamReset;
		return callbacks;
	}

	static ngtcp2_settings MakeSettings(uint64_t nowMs)
	{
		ngtcp2_settings settings = {};
		ngtcp2_settings_default(&settings);
		// Every packet at kMaxUdpPayload, the size of Flush()'s stack buffer. Without the shaping
		// flag ngtcp2 sends 1200 until PMTUD finds more, and there is nothing above it to find.
		settings.max_tx_udp_payload_size = kMaxUdpPayload;
		settings.no_tx_udp_payload_size_shaping = 1;
		settings.no_pmtud = 1;
		settings.max_stream_window = CQuicSocketTransport::kMaxReadWindow;
		settings.max_window = CQuicSocketTransport::kMaxReadWindow;
		// BBR, as eMuleAI and eMuleQt: with random loss, CUBIC's rate falls to almost zero.
		settings.cc_algo = NGTCP2_CC_ALGO_BBR;
		// ngtcp2_settings_default() leaves this at UINT64_MAX (no timeout): the deadline is
		// initial_ts + handshake_timeout, so initial_ts must be this connection's own creation
		// time, not whatever ngtcp2_settings_default() left there (0) -- relative to that, a
		// 10s deadline would already be in the past for any connection created after this
		// process's first few seconds of life, failing its very next Tick().
		settings.initial_ts = NanosecondsFromMs(nowMs);
		settings.handshake_timeout = NanosecondsFromMs(kHandshakeTimeoutMs);
		return settings;
	}

	Handle RegisterConnection(ngtcp2_conn *conn,
		const ngtcp2_cid &scid,
		std::unique_ptr<IQuicNgtcp2TlsSession> tlsSession,
		uint64_t nowMs)
	{
		ngtcp2_conn_set_tls_native_handle(conn, tlsSession->NativeGnuTlsSession());
		ngtcp2_conn_set_keep_alive_timeout(conn, NanosecondsFromMs(kKeepAliveMs));

		Handle handle = conn;
		ConnectionInfo info;
		info.conn = conn;
		info.lastTs = NanosecondsFromMs(nowMs);
		info.issuedCid.assign(reinterpret_cast<const char *>(scid.data), scid.datalen);
		info.tlsSession = std::move(tlsSession);
		info.connRef.get_conn = GetConnFromRef;
		info.connRef.user_data = conn;
		auto inserted = m_connections.emplace(handle, std::move(info));
		// gnutls_session_set_ptr() needs the ref's final, stable address: the map node, not the
		// local `info` this function already moved from.
		gnutls_session_set_ptr(inserted.first->second.tlsSession->NativeGnuTlsSession(),
			&inserted.first->second.connRef);
		return handle;
	}

	// See the stream rule above OnHandshakeCompleted().
	static void PickAcceptedWriteStream(ConnectionInfo &info)
	{
		if (info.streamId >= 0 || !ngtcp2_conn_is_server(info.conn) ||
			!ngtcp2_conn_get_handshake_completed(info.conn)) {
			return;
		}
		int64_t streamId = -1;
		if (ngtcp2_conn_get_streams_bidi_left(info.conn) > 0 &&
			ngtcp2_conn_open_bidi_stream(info.conn, &streamId, nullptr) == 0) {
			info.streamId = streamId;
		} else if (info.readStreamId >= 0) {
			info.streamId = info.readStreamId;
		}
	}

	//! The time for the next ngtcp2 call on @p connection, never earlier than the last one, as
	//! ngtcp2 requires. A stream takes the current time and a datagram the time it came, so they
	//! can cross. Closes the open burst once time has moved on: update_pkt_tx_time() takes the
	//! burst's own timestamp.
	static ngtcp2_tstamp AdvanceTime(ConnectionInfo &connection, uint64_t nowMs)
	{
		connection.lastTs = std::max(connection.lastTs, NanosecondsFromMs(nowMs));
		if (connection.burstOpen && connection.lastTs > connection.burstTs) {
			ngtcp2_conn_update_pkt_tx_time(connection.conn, connection.burstTs);
			connection.burstOpen = false;
		}
		return connection.lastTs;
	}

	//! Every writev_stream() at one timestamp is one burst, which ngtcp2 paces as a whole once
	//! AdvanceTime() ends it. Ending it after each packet instead means the next packet at
	//! that timestamp is always paced on ngtcp2 1.13 and later, which leaves this engine one
	//! packet per datagram or tick. Not capped at the send quantum: this engine runs on a datagram
	//! or a tick, never at the pacing deadline, so the cap would allow one quantum per event.
	static void NoteBurstWrite(ConnectionInfo &connection, ngtcp2_tstamp ts)
	{
		connection.burstOpen = true;
		connection.burstTs = ts;
	}

	//! One packet of WriteStreamData(): the stream bytes ngtcp2 took (0 if none fit), or -1 on a
	//! fatal error. @p packetSent: whether a packet went out, with or without stream data.
	std::ptrdiff_t WriteStreamPacket(ConnectionInfo &info,
		const uint8_t *data,
		size_t length,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		ngtcp2_tstamp ts,
		bool &packetSent)
	{
		// A peer that stops ACKing is already a dead connection from this engine's point of view,
		// so refusing to grow past the largest window CQuicSocketTransport ever grants
		// (kMaxReadWindow) is a bound, not a behaviour change for any peer actually speaking QUIC.
		// Offer only what still fits, the same way ngtcp2 itself accepting less than
		// offered is already handled below -- @p length is the caller's whole queued chunk (up to
		// CQuicSocketTransport::kWriteBound, also 256KiB), not what ngtcp2 is actually about to
		// accept (one packet's worth), so treating the full length as what must fit would abort the
		// stream over a single byte still outstanding, not an actual lack of room.
		if (info.unackedSendBytes >= CQuicSocketTransport::kMaxReadWindow) {
			return 0;
		}
		// One STREAM frame never carries more than a packet, so copying more only inflates the
		// retained capacity of unackedSendChunks.
		const size_t offeredLength = std::min({ length,
			CQuicSocketTransport::kMaxReadWindow - info.unackedSendBytes,
			kMaxUdpPayload });
		// Our own copy, created before ngtcp2 ever sees it: the ngtcp2_vec below must point at
		// memory we control for as long as ngtcp2 might still need it (ConnectionInfo::
		// unackedSendChunks's comment has the full contract), not the caller's -- which
		// CQuicSocketTransport::Flush() frees the instant this call returns.
		info.unackedSendChunks.emplace_back(data, data + offeredLength);
		uint8_t *ours = info.unackedSendChunks.back().data();
		info.unackedSendBytes += offeredLength;

		uint8_t buf[kMaxUdpPayload];
		ngtcp2_path_storage path;
		InitZeroPath(path);
		ngtcp2_pkt_info pi = {};
		const ngtcp2_vec vec{ ours, offeredLength };
		ngtcp2_ssize dataLen = 0;
		// ngtcp2_conn_writev_stream() both accepts stream data and may produce a packet in the
		// same call: there is no separate "queue it for later" step to split this into, unlike
		// CUtpSocketTransport's push model over libutp's own internal timer.
		const ngtcp2_ssize written = ngtcp2_conn_writev_stream(info.conn,
			&path.path,
			&pi,
			buf,
			sizeof(buf),
			&dataLen,
			NGTCP2_WRITE_STREAM_FLAG_NONE,
			info.streamId,
			&vec,
			1,
			ts);
		NoteBurstWrite(info, ts);
		std::ptrdiff_t result;
		if (written < 0) {
			// Nothing was sent, so nothing of this chunk is actually pending retransmission.
			info.unackedSendBytes -= offeredLength;
			info.unackedSendChunks.pop_back();
			// STREAM_DATA_BLOCKED is documented as non-fatal: the stream is flow-control blocked,
			// not the connection -- the peer extending the window (or NotifyWritable() noticing
			// congestion eased) is what unblocks it, not tearing anything down. Every other
			// negative return here is a genuine, fatal error.
			result = written == NGTCP2_ERR_STREAM_DATA_BLOCKED ? 0 : -1;
		} else {
			// ngtcp2 can take less than the full chunk (e.g. congestion-limited): shrink our copy
			// down to exactly what it consumed, or drop it if it took nothing. Shrinking a vector
			// never moves its buffer, so this cannot invalidate a pointer ngtcp2 is still holding
			// onto the portion it did accept. The untaken tail is never ngtcp2's concern: the
			// caller (CQuicSocketTransport::Flush(), via its own front-offset tracking) still has
			// it and will offer it again on the next Flush().
			const size_t accepted = dataLen > 0 ? static_cast<size_t>(dataLen) : 0;
			if (accepted < offeredLength) {
				info.unackedSendBytes -= (offeredLength - accepted);
				if (accepted == 0) {
					info.unackedSendChunks.pop_back();
				} else {
					info.unackedSendChunks.back().resize(accepted);
				}
			}
			packetSent = written > 0;
			result = (written > 0 &&
					 !sink.SendDatagram(buf, static_cast<size_t>(written), address, port))
					 ? -1
					 : (dataLen < 0 ? 0 : static_cast<std::ptrdiff_t>(dataLen));
		}
		return result;
	}

	//! Returns true once the FIN frame was actually serialized -- not just that some packet
	//! went out, since ngtcp2_conn_writev_stream() documents that other frames (e.g. an ACK)
	//! can fill the packet instead, leaving *pdatalen at -1 and the FIN unsent despite
	//! `written > 0`. A FIN-only call with no data serializes as *pdatalen == 0 on success.
	bool TryWriteGracefulFin(ConnectionInfo &connection,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		ngtcp2_tstamp ts)
	{
		uint8_t buf[kMaxUdpPayload];
		ngtcp2_path_storage path;
		InitZeroPath(path);
		ngtcp2_pkt_info pi = {};
		ngtcp2_ssize dataLen = 0;
		// No vec at all, not an empty one: an empty ngtcp2_vec would still count as "stream data
		// was offered", which is not what a close with nothing left to send should claim.
		const ngtcp2_ssize written = ngtcp2_conn_writev_stream(connection.conn,
			&path.path,
			&pi,
			buf,
			sizeof(buf),
			&dataLen,
			NGTCP2_WRITE_STREAM_FLAG_FIN,
			connection.streamId,
			nullptr,
			0,
			ts);
		NoteBurstWrite(connection, ts);
		if (written > 0) {
			sink.SendDatagram(buf, static_cast<size_t>(written), address, port);
		}
		return written > 0 && dataLen == 0;
	}

	// Shared by Flush() (an inbound datagram may need an immediate reply) and Tick() (a timer
	// firing with nothing freshly received still needs to retransmit or probe): both end in
	// exactly the same bounded send loop.
	bool FlushConnection(ConnectionInfo &connection,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		ngtcp2_tstamp ts)
	{
		if (connection.pendingGracefulFin) {
			if (TryWriteGracefulFin(connection, sink, address, port, ts)) {
				connection.pendingGracefulFin = false;
			}
			// Whether or not it fit this time, the loop below still services this connection's
			// own retransmission/ACK traffic the same as any other call -- a pending FIN is not a
			// reason to skip that.
		}
		// A bounded number of packets per flush, not an unbounded drain-until-0 loop: a
		// connection that always has more to send (e.g. a peer that never acknowledges) must
		// not be able to make one flush call monopolize this thread indefinitely.
		bool ok = true;
		for (int round = 0; round < kMaxFlushPacketsPerCall; ++round) {
			uint8_t buf[kMaxUdpPayload];
			ngtcp2_path_storage path;
			InitZeroPath(path);
			ngtcp2_pkt_info pi = {};
			// stream_id -1, no data: this call only flushes what ngtcp2 itself needs to send
			// (handshake CRYPTO frames, ACKs, retransmissions, probes). Application data goes
			// out through WriteStreamData() instead, which can itself produce a packet in the
			// same call.
			const ngtcp2_ssize written = ngtcp2_conn_writev_stream(connection.conn,
				&path.path,
				&pi,
				buf,
				sizeof(buf),
				nullptr,
				NGTCP2_WRITE_STREAM_FLAG_NONE,
				-1,
				nullptr,
				0,
				ts);
			NoteBurstWrite(connection, ts);
			if (written < 0) {
				ok = false;
				break;
			}
			if (written == 0) {
				break;
			}
			if (!sink.SendDatagram(buf, static_cast<size_t>(written), address, port)) {
				ok = false;
				break;
			}
			RememberHandshakeDatagram(connection, buf, static_cast<size_t>(written), ts);
		}
		return ok;
	}

	// See kHandshakeResendMs. Each long-header datagram ngtcp2 writes, at about 0, 1, 3 and 7 s,
	// starts a new run, as in eMuleAI. Nothing goes out from about 6 to 7 s.
	static void RememberHandshakeDatagram(
		ConnectionInfo &connection, const uint8_t *data, size_t length, ngtcp2_tstamp ts)
	{
		if (!connection.dial || connection.heardPeer || length == 0 || (data[0] & 0x80) == 0) {
			return;
		}
		connection.handshakeResend.assign(data, data + length);
		connection.handshakeResendsLeft = kHandshakeResendMax;
		connection.nextHandshakeResendMs = ts / UINT64_C(1000000) + kHandshakeResendMs;
	}

	static void ResendHandshakeIfDue(ConnectionInfo &connection,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t nowMs)
	{
		if (connection.handshakeResendsLeft == 0 || nowMs < connection.nextHandshakeResendMs) {
			return;
		}
		--connection.handshakeResendsLeft;
		connection.nextHandshakeResendMs = nowMs + kHandshakeResendMs;
		// The same bytes: a peer that already has them drops the copy as a duplicate packet.
		sink.SendDatagram(
			connection.handshakeResend.data(), connection.handshakeResend.size(), address, port);
	}

	bool VerifyRetryToken(const CQuicInitialMetadata &metadata,
		const ngtcp2_sockaddr_union &remote,
		ngtcp2_socklen remoteLength,
		uint64_t nowMs,
		ngtcp2_cid &originalDcid) const
	{
		ngtcp2_cid dcid = {};
		return AssignCid(dcid, metadata.destinationCid) &&
		       ngtcp2_crypto_verify_retry_token(&originalDcid,
			       reinterpret_cast<const uint8_t *>(metadata.token.data()),
			       metadata.token.size(),
			       m_retrySecret.data(),
			       m_retrySecret.size(),
			       metadata.version,
			       &remote.sa,
			       remoteLength,
			       &dcid,
			       NanosecondsFromMs(kRetryTokenLifetimeMs),
			       NanosecondsFromMs(nowMs)) == 0;
	}

	ngtcp2_ssize WriteRetry(uint8_t *packet,
		size_t capacity,
		uint32_t version,
		const ngtcp2_cid &clientScid,
		const ngtcp2_cid &clientDcid,
		const ngtcp2_sockaddr_union &remote,
		ngtcp2_socklen remoteLength,
		uint64_t nowMs) const
	{
		ngtcp2_cid retryScid = {};
		if (!AssignCid(retryScid, RandomServerCid())) {
			return -1;
		}
		uint8_t token[NGTCP2_CRYPTO_MAX_RETRY_TOKENLEN];
		const ngtcp2_ssize tokenLength = ngtcp2_crypto_generate_retry_token(token,
			m_retrySecret.data(),
			m_retrySecret.size(),
			version,
			&remote.sa,
			remoteLength,
			&retryScid,
			&clientDcid,
			NanosecondsFromMs(nowMs));
		if (tokenLength < 0) {
			return -1;
		}
		return ngtcp2_crypto_write_retry(packet,
			capacity,
			version,
			&clientScid,
			&retryScid,
			&clientDcid,
			token,
			static_cast<size_t>(tokenLength));
	}

	std::map<Handle, ConnectionInfo> m_connections;
	//! Keys the Retry tokens of this process only.
	std::array<uint8_t, 32> m_retrySecret{};
	const bool m_retrySecretReady;
};
} // namespace

CQuicNgtcp2Factory::CQuicNgtcp2Factory(const CQuicTlsPolicy &policy,
	std::shared_ptr<IQuicDatagramSink> sink,
	std::shared_ptr<IQuicNgtcp2Engine> engine,
	const std::array<uint8_t, 16> &localIdentity,
	std::function<uint64_t()> transportClock,
	CQuicNgtcp2Factory::OutboundHandoff outboundHandoff,
	CQuicDialFailure dialFailure)
: m_policy(policy)
, m_sink(std::move(sink))
, m_localIdentity(localIdentity)
, m_engine(std::move(engine))
, m_transportClock(std::move(transportClock))
, m_outboundHandoff(std::move(outboundHandoff))
, m_dialFailure(std::move(dialFailure))
{
}

void CQuicNgtcp2Factory::SetAcceptor(IQuicStreamAcceptor *acceptor)
{
	m_acceptor = acceptor;
}

EQuicInitialAddress CQuicNgtcp2Factory::ValidateInitialAddress(
	const uint8_t *data, size_t length, const CNetworkAddress &address, uint16_t port, uint64_t nowMs)
{
	CQuicInitialMetadata metadata;
	if (m_policy.credentials == nullptr || m_sink == nullptr || m_engine == nullptr ||
		!ParseInitialMetadata(data, length, metadata)) {
		return EQuicInitialAddress::Refused;
	}
	return m_engine->ValidateInitialAddress(metadata, address, port, *m_sink, nowMs);
}

std::unique_ptr<IQuicConnection> CQuicNgtcp2Factory::CreateInbound(const uint8_t *data,
	size_t length,
	const CNetworkAddress &address,
	uint16_t port,
	const std::string &cid,
	uint64_t nowMs)
{
	CQuicInitialMetadata metadata;
	if (m_policy.credentials == nullptr || m_sink == nullptr || m_engine == nullptr || cid.empty() ||
		cid.size() > 20 || !ParseInitialMetadata(data, length, metadata) ||
		metadata.destinationCid != cid) {
		return nullptr;
	}
	const SInboundVouch vouch = m_inboundVouch ? m_inboundVouch(address, port) : SInboundVouch{};
	// Two rendezvous named different peers here: whichever answers, we cannot tell it is the one.
	// The inbound gate refuses this first; the check covers a factory with no gate.
	if (vouch.conflicted) {
		return nullptr;
	}
	IQuicNgtcp2Engine::Handle handle = m_engine->CreateServer(m_policy, address, port, metadata, nowMs);
	if (handle == nullptr)
		return nullptr;
	std::string issuedCid = m_engine->GetIssuedConnectionId(handle);
	auto connection = std::make_unique<CQuicNgtcp2Connection>(m_engine,
		m_sink,
		handle,
		address,
		port,
		issuedCid,
		m_acceptor,
		m_localIdentity,
		m_transportClock);
	if (vouch.peer) {
		connection->BindToVouchedPeer(*vouch.peer);
	}
	return connection;
}

std::unique_ptr<IQuicConnection> CQuicNgtcp2Factory::CreateOutbound(const CNetworkAddress &address,
	uint16_t port,
	const std::array<uint8_t, 16> &expectedPeerIdentity,
	uint64_t nowMs)
{
	if (m_sink == nullptr || m_engine == nullptr) {
		return nullptr;
	}
	IQuicNgtcp2Engine::Handle handle =
		m_engine->CreateClient(m_policy, address, port, expectedPeerIdentity, nowMs);
	if (handle == nullptr)
		return nullptr;
	// The local stream opens later, from OnExtendMaxLocalStreamsBidi() once the handshake raises
	// the peer-advertised limit above 0 -- not here, before the peer's transport parameters have
	// even arrived.
	//
	// A fresh client connection has nothing scheduled yet (ngtcp2_conn_get_expiry() -- see its
	// own doc comment -- returns this connection's settings.handshake_timeout deadline, not an
	// imminent one), so CQuicContext::Tick()'s own expiry-gated send would otherwise never fire
	// before that whole deadline elapses: this dial would just time out having sent nothing.
	// Flush the first Initial/ClientHello flight unconditionally, exactly as ProcessDatagram()
	// already does for every later exchange.
	if (!m_engine->Flush(handle, *m_sink, address, port, nowMs)) {
		m_engine->Destroy(handle);
		return nullptr;
	}
	std::string issuedCid = m_engine->GetIssuedConnectionId(handle);
	return std::make_unique<CQuicNgtcp2Connection>(m_engine,
		m_sink,
		handle,
		address,
		port,
		issuedCid,
		m_acceptor,
		m_localIdentity,
		m_transportClock,
		&expectedPeerIdentity);
}

std::unique_ptr<IQuicConnection> CQuicNgtcp2Factory::CreateOutboundForClient(const CNetworkAddress &address,
	uint16_t port,
	const std::array<uint8_t, 16> &expectedPeerIdentity,
	uint64_t nowMs,
	CUpDownClient *owner)
{
	if (m_sink == nullptr || m_engine == nullptr || owner == nullptr)
		return nullptr;
	IQuicNgtcp2Engine::Handle handle =
		m_engine->CreateClient(m_policy, address, port, expectedPeerIdentity, nowMs);
	if (handle == nullptr) {
		return nullptr;
	}
	// Same as CreateOutbound() above: the local stream opens later, from
	// OnExtendMaxLocalStreamsBidi(), once the handshake actually permits it. Same reason for the
	// unconditional first flush, too: see CreateOutbound()'s own comment.
	if (!m_engine->Flush(handle, *m_sink, address, port, nowMs)) {
		m_engine->Destroy(handle);
		return nullptr;
	}
	return std::make_unique<CQuicNgtcp2Connection>(m_engine,
		m_sink,
		handle,
		address,
		port,
		m_engine->GetIssuedConnectionId(handle),
		nullptr,
		m_localIdentity,
		m_transportClock,
		&expectedPeerIdentity,
		owner,
		m_outboundHandoff,
		m_dialFailure);
}

std::shared_ptr<IQuicNgtcp2Engine> CreateProductionQuicNgtcp2Engine()
{
	return std::make_shared<CProductionNgtcp2Engine>();
}
