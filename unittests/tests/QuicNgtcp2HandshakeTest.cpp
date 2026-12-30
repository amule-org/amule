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

// A genuine two-endpoint QUIC + TLS 1.3 handshake against the real production engine. Every
// other QUIC test either injects a fake IQuicNgtcp2Engine or exercises the real one from only
// one side (a single Initial, proven to be rejected or admitted). None of them can prove a
// handshake actually completes, because none of them has a QUIC client to complete it with --
// this file is that client, built from raw ngtcp2 + GnuTLS calls, existing only to drive this
// one test.

#include <muleunit/test.h>
#include <libs/common/Format.h>
#include <NetworkAddress.h>
#include <QuicContext.h>
#include <QuicGnuTlsSession.h>
#include <QuicNattProtocol.h>
#include <QuicNgtcp2Adapter.h>
#include <QuicSocketTransport.h>
#include <QuicStreamAcceptor.h>

#include <gnutls/crypto.h>
#include <gnutls/gnutls.h>
#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_gnutls.h>

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace muleunit;
DECLARE_SIMPLE(QuicNgtcp2Handshake)

namespace
{
const CNetworkAddress kPeer = CNetworkAddress::FromString("192.0.2.1");
//! Arbitrary: the server never checks the sender's half of the proof against anything it
//! already expected (QuicNgtcp2Adapter.cpp's TryExchangeEaqn1Proof() passes a null
//! expectedPeerHash -- there is no prior rendezvous context for an inbound connection).
const std::array<uint8_t, 16> kTestClientIdentity{
	101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116
};
const std::array<uint8_t, 16> kTestServerIdentity{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

void EnsureGnuTlsInitialized()
{
	static std::once_flag flag;
	std::call_once(flag, [] { gnutls_global_init(); });
}

int AcceptAnyCertificate(gnutls_session_t)
{
	return 0;
}

ngtcp2_conn *GetConnFromRef(ngtcp2_crypto_conn_ref *ref)
{
	return static_cast<ngtcp2_conn *>(ref->user_data);
}

void Ngtcp2Random(uint8_t *dest, size_t destlen, const ngtcp2_rand_ctx *)
{
	gnutls_rnd(GNUTLS_RND_NONCE, dest, destlen);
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

// Mirrors InitZeroPath() in QuicNgtcp2Adapter.cpp: ngtcp2's sockaddr_eq() aborts on an unset
// sa_family, so "no real path" still has to be a real, zero-address AF_INET endpoint.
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

struct ForeignVerifier : IQuicTlsVerifier
{
};

// CQuicNgtcp2Factory::CreateInbound() only checks this for non-nullness before admitting a
// connection -- the real per-connection GnuTLS session CProductionNgtcp2Engine::CreateServer()
// actually uses comes from policy.credentials, not this field. Any non-null value satisfies it.
struct ForeignSession : IQuicNgtcp2TlsSession
{
	uint8_t token = 0;
	gnutls_session_t NativeGnuTlsSession() const override
	{
		return reinterpret_cast<gnutls_session_t>(const_cast<uint8_t *>(&token));
	}
	bool ConfigureTls13Alpn(
		const IQuicTlsCredentials &, const IQuicTlsVerifier *, const uint8_t *, size_t, bool) override
	{
		return true;
	}
};

std::string ExtractInitialDcid(const std::vector<uint8_t> &datagram)
{
	ngtcp2_pkt_hd header;
	if (ngtcp2_accept(&header, datagram.data(), datagram.size()) != 0) {
		return {};
	}
	return std::string(reinterpret_cast<const char *>(header.dcid.data), header.dcid.datalen);
}

struct CollectingSink : IQuicDatagramSink
{
	std::vector<std::vector<uint8_t>> sent;
	std::vector<uint16_t> ports;
	bool SendDatagram(const uint8_t *p, size_t n, const CNetworkAddress &, uint16_t port) override
	{
		sent.emplace_back(p, p + n);
		ports.push_back(port);
		return true;
	}
};

constexpr size_t kTestMaxUdpPayload = 1452;
constexpr int kMaxPacketsPerPump = 16;

//! Everything @p conn currently has to send, as separate datagrams, in order.
std::vector<std::vector<uint8_t>> PumpDatagrams(ngtcp2_conn *conn, uint64_t nowMs)
{
	std::vector<std::vector<uint8_t>> out;
	const ngtcp2_tstamp ts = nowMs * UINT64_C(1000000);
	for (int round = 0; round < kMaxPacketsPerPump; ++round) {
		uint8_t buf[kTestMaxUdpPayload];
		ngtcp2_path_storage path;
		InitZeroPath(path);
		ngtcp2_pkt_info pi = {};
		const ngtcp2_ssize written = ngtcp2_conn_writev_stream(
			conn, &path.path, &pi, buf, sizeof(buf), nullptr, 0, -1, nullptr, 0, ts);
		if (written <= 0) {
			break;
		}
		out.emplace_back(buf, buf + written);
	}
	return out;
}

//! Sends what fits of @p payload on @p streamId, as separate datagrams; @p accepted is how much.
std::vector<std::vector<uint8_t>> SendStreamData(ngtcp2_conn *conn,
	int64_t streamId,
	const std::vector<uint8_t> &payload,
	uint64_t nowMs,
	bool fin,
	size_t *accepted = nullptr)
{
	std::vector<std::vector<uint8_t>> out;
	const ngtcp2_tstamp ts = nowMs * UINT64_C(1000000);
	const uint32_t flags = fin ? NGTCP2_WRITE_STREAM_FLAG_FIN : NGTCP2_WRITE_STREAM_FLAG_NONE;
	size_t sent = 0;
	bool dataSent = payload.empty();
	for (int round = 0; round < kMaxPacketsPerPump; ++round) {
		uint8_t buf[kTestMaxUdpPayload];
		ngtcp2_path_storage path;
		InitZeroPath(path);
		ngtcp2_pkt_info pi = {};
		const ngtcp2_vec vec{ const_cast<uint8_t *>(payload.data()) + sent, payload.size() - sent };
		ngtcp2_ssize dataLen = 0;
		const ngtcp2_ssize written = ngtcp2_conn_writev_stream(conn,
			&path.path,
			&pi,
			buf,
			sizeof(buf),
			&dataLen,
			flags,
			streamId,
			dataSent ? nullptr : &vec,
			dataSent ? 0 : 1,
			ts);
		if (written <= 0) {
			break;
		}
		if (dataLen > 0) {
			sent += static_cast<size_t>(dataLen);
			dataSent = sent == payload.size();
		}
		out.emplace_back(buf, buf + written);
	}
	if (accepted != nullptr) {
		*accepted = sent;
	}
	return out;
}

// The minimal QUIC client this codebase otherwise has none of: real GnuTLS session and
// credentials, real ngtcp2_conn, driven only far enough to prove a handshake with the real
// server engine completes.
class CTestQuicClient
{
public:
	//! @p allowPeerStream lets the server open one stream of its own, as an aMule dial since #2572,
	//! eMuleAI and eMuleQt do; false makes the client a dialler that allows none, as aMule 3.2.0.
	bool Init(size_t streamWindow = CQuicSocketTransport::kReadWindow,
		size_t connectionWindow = CQuicSocketTransport::kReadWindow,
		bool allowPeerStream = true)
	{
		EnsureGnuTlsInitialized();
		if (gnutls_certificate_allocate_credentials(&m_credentials) != GNUTLS_E_SUCCESS) {
			return false;
		}
		gnutls_certificate_set_verify_function(m_credentials, AcceptAnyCertificate);
		if (gnutls_init(&m_session, GNUTLS_CLIENT) != GNUTLS_E_SUCCESS) {
			return false;
		}
		// GnuTLS's defaults, compat mode and no server name: the server must still take them.
		if (gnutls_priority_set_direct(m_session, "NORMAL:-VERS-ALL:+VERS-TLS1.3", nullptr) !=
			GNUTLS_E_SUCCESS) {
			return false;
		}
		if (gnutls_credentials_set(m_session, GNUTLS_CRD_CERTIFICATE, m_credentials) !=
			GNUTLS_E_SUCCESS) {
			return false;
		}
		const auto *alpnBytes = reinterpret_cast<const unsigned char *>(QuicNatt::QUIC_NATT_ALPN);
		const gnutls_datum_t alpn{ const_cast<unsigned char *>(alpnBytes),
			static_cast<unsigned>(sizeof(QuicNatt::QUIC_NATT_ALPN) - 1) };
		if (gnutls_alpn_set_protocols(m_session, &alpn, 1, GNUTLS_ALPN_MANDATORY) !=
			GNUTLS_E_SUCCESS) {
			return false;
		}
		if (ngtcp2_crypto_gnutls_configure_client_session(m_session) != 0) {
			return false;
		}

		ngtcp2_cid dcid = {};
		ngtcp2_cid scid = {};
		dcid.datalen = 8;
		scid.datalen = 8;
		Ngtcp2Random(dcid.data, dcid.datalen, nullptr);
		Ngtcp2Random(scid.data, scid.datalen, nullptr);

		ngtcp2_path_storage path;
		InitZeroPath(path);

		ngtcp2_callbacks callbacks = {};
		callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
		callbacks.recv_retry = ngtcp2_crypto_recv_retry_cb;
		callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
		callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
		callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
		callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
		callbacks.rand = Ngtcp2Random;
		callbacks.get_new_connection_id = Ngtcp2NewConnectionId;
		callbacks.update_key = ngtcp2_crypto_update_key_cb;
		callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
		callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
		callbacks.get_path_challenge_data = ngtcp2_crypto_get_path_challenge_data_cb;
		// ngtcp2 1.9.1 has no getter for handshake confirmation (RFC 9000 section 4.1.2: both
		// endpoints agree the handshake has finished) -- only this callback.
		callbacks.handshake_confirmed = [](ngtcp2_conn *, void *userData) -> int {
			static_cast<CTestQuicClient *>(userData)->m_handshakeConfirmed = true;
			return 0;
		};
		// Lets this test prove the server's real WriteStream()/WriteStreamData() path by reading
		// back what the server actually sent, not just that the client accepted the datagram.
		callbacks.recv_stream_data = [](ngtcp2_conn *,
						     uint32_t,
						     int64_t streamId,
						     uint64_t,
						     const uint8_t *data,
						     size_t datalen,
						     void *userData,
						     void *) -> int {
			auto *self = static_cast<CTestQuicClient *>(userData);
			self->m_receivedOn = streamId;
			self->m_received.insert(self->m_received.end(), data, data + datalen);
			return 0;
		};

		ngtcp2_settings settings = {};
		ngtcp2_settings_default(&settings);
		ngtcp2_transport_params params = {};
		ngtcp2_transport_params_default(&params);
		// ngtcp2_transport_params_default() leaves every flow-control window at 0, so the real
		// server could send nothing back. Match CProductionNgtcp2Engine's own windows
		// (QuicNgtcp2Adapter.cpp): the reply lands on the server's stream (_bidi_remote), or on
		// this client's (_bidi_local) when allowPeerStream is false.
		params.initial_max_stream_data_bidi_local = streamWindow;
		params.initial_max_data = connectionWindow;
		if (allowPeerStream) {
			params.initial_max_streams_bidi = 1;
			params.initial_max_stream_data_bidi_remote = streamWindow;
		}

		if (ngtcp2_conn_client_new(&m_conn,
			    &dcid,
			    &scid,
			    &path.path,
			    NGTCP2_PROTO_VER_V1,
			    &callbacks,
			    &settings,
			    &params,
			    nullptr,
			    this) != 0 ||
			m_conn == nullptr) {
			return false;
		}
		ngtcp2_conn_set_tls_native_handle(m_conn, m_session);
		m_connRef.get_conn = GetConnFromRef;
		m_connRef.user_data = m_conn;
		gnutls_session_set_ptr(m_session, &m_connRef);
		return true;
	}

	~CTestQuicClient()
	{
		if (m_conn != nullptr) {
			ngtcp2_conn_del(m_conn);
		}
		if (m_session != nullptr) {
			gnutls_deinit(m_session);
		}
		if (m_credentials != nullptr) {
			gnutls_certificate_free_credentials(m_credentials);
		}
	}

	//! Everything this client currently has to send, as separate datagrams, in order.
	std::vector<std::vector<uint8_t>> Pump(uint64_t nowMs) { return PumpDatagrams(m_conn, nowMs); }

	bool Receive(const std::vector<uint8_t> &datagram, uint64_t nowMs)
	{
		ngtcp2_path_storage path;
		InitZeroPath(path);
		const ngtcp2_tstamp ts = nowMs * UINT64_C(1000000);
		return ngtcp2_conn_read_pkt(
			       m_conn, &path.path, nullptr, datagram.data(), datagram.size(), ts) == 0;
	}

	//! Opens this client's one bidirectional stream on first use, then sends @p payload on it,
	//! as separate outgoing datagrams. The server answers on a stream of its own, or on this one
	//! when Init() allowed it none. @p fin marks this as the last data this client will ever send
	//! on the stream (NGTCP2_STREAM_DATA_FLAG_FIN on the server's receiving end).
	std::vector<std::vector<uint8_t>> SendOnStream(
		const std::vector<uint8_t> &payload, uint64_t nowMs, bool fin = false)
	{
		if (m_streamId < 0 && ngtcp2_conn_open_bidi_stream(m_conn, &m_streamId, nullptr) != 0) {
			return {};
		}
		return SendStreamData(m_conn, m_streamId, payload, nowMs, fin);
	}

	bool HandshakeConfirmed() const { return m_handshakeConfirmed; }
	//! The max_udp_payload_size transport parameter the server sent.
	uint64_t PeerMaxUdpPayload() const
	{
		return ngtcp2_conn_get_remote_transport_params(m_conn)->max_udp_payload_size;
	}
	//! True once a CONNECTION_CLOSE from the server has been read.
	bool Draining() const { return ngtcp2_conn_in_draining_period(m_conn) != 0; }
	const std::vector<uint8_t> &Received() const { return m_received; }
	void ClearReceived() { m_received.clear(); }
	//! The stream the server's last bytes came on, -1 before any; OwnStream() is this client's.
	int64_t ReceivedOn() const { return m_receivedOn; }
	int64_t OwnStream() const { return m_streamId; }
	//! How much more this client may send on its stream: the peer's window less what it sent.
	uint64_t SendCredit() const
	{
		return std::min(ngtcp2_conn_get_max_stream_data_left(m_conn, m_streamId),
			ngtcp2_conn_get_max_data_left(m_conn));
	}
	//! The real-world equivalent of an application finishing a Read() and reopening that much
	//! credit -- CQuicSocketTransport::ExtendReadWindow()'s counterpart on this side, needed to
	//! recover from a stream this client itself blocked by advertising a small window.
	void ExtendReadWindow(size_t bytes)
	{
		ngtcp2_conn_extend_max_stream_offset(
			m_conn, m_receivedOn >= 0 ? m_receivedOn : m_streamId, bytes);
		ngtcp2_conn_extend_max_offset(m_conn, bytes);
	}

private:
	gnutls_certificate_credentials_t m_credentials = nullptr;
	gnutls_session_t m_session = nullptr;
	ngtcp2_conn *m_conn = nullptr;
	ngtcp2_crypto_conn_ref m_connRef{};
	bool m_handshakeConfirmed = false;
	int64_t m_streamId = -1;
	int64_t m_receivedOn = -1;
	std::vector<uint8_t> m_received;
};

// The legacy_session_id length of the last ClientHello a CTestOwnStreamServer read, -1 for none.
int g_clientHelloSessionIdLength = -1;

// GnuTLS passes the message body: legacy_version (2 bytes), random (32), then the session ID's
// length.
int RecordClientHello(
	gnutls_session_t, unsigned htype, unsigned, unsigned incoming, const gnutls_datum_t *msg)
{
	if (htype == GNUTLS_HANDSHAKE_CLIENT_HELLO && incoming != 0 && msg != nullptr && msg->size > 34 &&
		msg->data[0] == 3 && msg->data[1] == 3) {
		g_clientHelloSessionIdLength = msg->data[34];
	}
	return 0;
}

// A raw ngtcp2 server that answers a dial the way eMuleAI and eMuleQt do: its proof and data go
// on a stream it opens itself, and it reads the dialler's stream.
class CTestOwnStreamServer
{
public:
	bool Accept(const std::vector<uint8_t> &initial, uint64_t nowMs)
	{
		ngtcp2_pkt_hd header;
		if (m_credentials.NativeGnuTlsCredentials() == nullptr ||
			ngtcp2_accept(&header, initial.data(), initial.size()) != 0) {
			return false;
		}
		const auto *alpn = reinterpret_cast<const uint8_t *>(QuicNatt::QUIC_NATT_ALPN);
		if (!m_tls.ConfigureTls13Alpn(
			    m_credentials, nullptr, alpn, sizeof(QuicNatt::QUIC_NATT_ALPN) - 1, true) ||
			ngtcp2_crypto_gnutls_configure_server_session(m_tls.NativeGnuTlsSession()) != 0) {
			return false;
		}
		g_clientHelloSessionIdLength = -1;
		gnutls_handshake_set_hook_function(m_tls.NativeGnuTlsSession(),
			GNUTLS_HANDSHAKE_CLIENT_HELLO,
			GNUTLS_HOOK_PRE,
			RecordClientHello);
		ngtcp2_cid scid = {};
		scid.datalen = 8;
		Ngtcp2Random(scid.data, scid.datalen, nullptr);
		ngtcp2_path_storage path;
		InitZeroPath(path);

		ngtcp2_callbacks callbacks = {};
		callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
		callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
		callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
		callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
		callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
		callbacks.rand = Ngtcp2Random;
		callbacks.get_new_connection_id = Ngtcp2NewConnectionId;
		callbacks.update_key = ngtcp2_crypto_update_key_cb;
		callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
		callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
		callbacks.get_path_challenge_data = ngtcp2_crypto_get_path_challenge_data_cb;
		callbacks.handshake_completed = [](ngtcp2_conn *, void *userData) -> int {
			static_cast<CTestOwnStreamServer *>(userData)->m_handshakeDone = true;
			return 0;
		};
		callbacks.recv_stream_data = [](ngtcp2_conn *,
						     uint32_t,
						     int64_t streamId,
						     uint64_t,
						     const uint8_t *data,
						     size_t datalen,
						     void *userData,
						     void *) -> int {
			auto *self = static_cast<CTestOwnStreamServer *>(userData);
			self->m_receivedOn = streamId;
			self->m_received.insert(self->m_received.end(), data, data + datalen);
			return 0;
		};

		ngtcp2_settings settings = {};
		ngtcp2_settings_default(&settings);
		settings.initial_ts = nowMs * UINT64_C(1000000);
		ngtcp2_transport_params params = {};
		ngtcp2_transport_params_default(&params);
		params.initial_max_streams_bidi = 1;
		params.initial_max_stream_data_bidi_remote = CQuicSocketTransport::kReadWindow;
		params.initial_max_data = CQuicSocketTransport::kReadWindow;
		params.original_dcid = header.dcid;
		params.original_dcid_present = 1;
		if (ngtcp2_conn_server_new(&m_conn,
			    &header.scid,
			    &scid,
			    &path.path,
			    header.version,
			    &callbacks,
			    &settings,
			    &params,
			    nullptr,
			    this) != 0) {
			return false;
		}
		ngtcp2_conn_set_tls_native_handle(m_conn, m_tls.NativeGnuTlsSession());
		m_connRef.get_conn = GetConnFromRef;
		m_connRef.user_data = m_conn;
		gnutls_session_set_ptr(m_tls.NativeGnuTlsSession(), &m_connRef);
		return Receive(initial, nowMs);
	}

	~CTestOwnStreamServer()
	{
		if (m_conn != nullptr) {
			ngtcp2_conn_del(m_conn);
		}
	}

	bool Receive(const std::vector<uint8_t> &datagram, uint64_t nowMs)
	{
		ngtcp2_path_storage path;
		InitZeroPath(path);
		return ngtcp2_conn_read_pkt(m_conn,
			       &path.path,
			       nullptr,
			       datagram.data(),
			       datagram.size(),
			       nowMs * UINT64_C(1000000)) == 0;
	}

	std::vector<std::vector<uint8_t>> Pump(uint64_t nowMs) { return PumpDatagrams(m_conn, nowMs); }

	//! Opens this server's own stream on first use. Empty if the dialler allows it no stream.
	std::vector<std::vector<uint8_t>> SendOnOwnStream(const std::vector<uint8_t> &payload,
		uint64_t nowMs,
		bool fin = false,
		size_t *accepted = nullptr)
	{
		if (m_streamId < 0 && ngtcp2_conn_open_bidi_stream(m_conn, &m_streamId, nullptr) != 0) {
			return {};
		}
		return SendStreamData(m_conn, m_streamId, payload, nowMs, fin, accepted);
	}

	//! The dialler's stream, which a dial does not read.
	std::vector<std::vector<uint8_t>> SendOnDiallerStream(
		const std::vector<uint8_t> &payload, uint64_t nowMs, size_t *accepted)
	{
		return SendStreamData(m_conn, 0, payload, nowMs, false, accepted);
	}

	bool HandshakeDone() const { return m_handshakeDone; }
	//! The server name the dialler sent, empty if none.
	std::string ServerName() const
	{
		char name[256] = {};
		size_t size = sizeof(name) - 1;
		unsigned type = 0;
		if (gnutls_server_name_get(m_tls.NativeGnuTlsSession(), name, &size, &type, 0) !=
				GNUTLS_E_SUCCESS ||
			type != GNUTLS_NAME_DNS) {
			return {};
		}
		return std::string(name);
	}
	int64_t OwnStream() const { return m_streamId; }
	int64_t ReceivedOn() const { return m_receivedOn; }
	const std::vector<uint8_t> &Received() const { return m_received; }

private:
	CQuicEphemeralCredentials m_credentials;
	CQuicGnuTlsSession m_tls;
	ngtcp2_conn *m_conn = nullptr;
	ngtcp2_crypto_conn_ref m_connRef{};
	bool m_handshakeDone = false;
	int64_t m_streamId = -1;
	int64_t m_receivedOn = -1;
	std::vector<uint8_t> m_received;
};

// Shared by every test here: drives Initial exchange through handshake confirmation against the
// real production engine. Bounded by kMaxRounds so a genuine protocol regression fails fast and
// deterministically instead of hanging.
bool DriveHandshake(CTestQuicClient &client,
	CQuicNgtcp2Factory &factory,
	CollectingSink &sink,
	std::unique_ptr<IQuicConnection> &connection,
	uint64_t &nowMs)
{
	bool confirmed = false;
	constexpr int kMaxRounds = 20;
	for (int round = 0; round < kMaxRounds && !confirmed; ++round, nowMs += 10) {
		for (const auto &datagram : client.Pump(nowMs)) {
			if (!connection) {
				const std::string dcid = ExtractInitialDcid(datagram);
				if (dcid.empty()) {
					return false;
				}
				connection = factory.CreateInbound(
					datagram.data(), datagram.size(), kPeer, 4672, dcid, nowMs);
				if (!connection) {
					return false;
				}
			}
			if (!connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs)) {
				return false;
			}
		}
		for (const auto &datagram : sink.sent) {
			if (!client.Receive(datagram, nowMs)) {
				return false;
			}
		}
		sink.sent.clear();
		confirmed = client.HandshakeConfirmed();
	}
	return confirmed;
}

//! eMuleAI's EAQN1 hand-off (QuicNattProtocol.h, NgTcp2GnuTlsBridge.cpp:711-828): the client's
//! proof must be the first bytes on the stream, before any application data, and the server's
//! own proof must come back before either side treats the stream as ready. Every real-engine
//! test needs this immediately after DriveHandshake() and before sending anything else -- a
//! stream that opens without it never gets past CQuicNgtcp2Connection::TryExchangeEaqn1Proof().
bool ExchangeEaqn1Proof(CTestQuicClient &client,
	std::unique_ptr<IQuicConnection> &connection,
	CollectingSink &sink,
	uint64_t &nowMs)
{
	// Target left zero (nullptr): this is the client's first contact, so it does not yet know
	// which server identity it is confirming -- ValidateEaqn1Proof() accepts that explicitly.
	const auto clientProof = QuicNatt::BuildEaqn1Proof(kTestClientIdentity, nullptr);
	for (const auto &datagram :
		client.SendOnStream(std::vector<uint8_t>(clientProof.begin(), clientProof.end()), nowMs)) {
		if (!connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs)) {
			return false;
		}
	}
	// On its own stream the server's proof can wait for a Tick() (pacing).
	for (int round = 0; round < 20; ++round, nowMs += 10) {
		for (const auto &datagram : sink.sent) {
			if (!client.Receive(datagram, nowMs)) {
				return false;
			}
		}
		sink.sent.clear();
		if (client.Received().size() >= QuicNatt::EAQN1_PROOF_SIZE) {
			break;
		}
		connection->Tick(nowMs);
	}
	if (client.Received().size() < QuicNatt::EAQN1_PROOF_SIZE) {
		return false;
	}
	// The server's own proof, already validated by construction (CProductionNgtcp2Engine really
	// sent it, or TryExchangeEaqn1Proof() would have closed the connection instead) -- cleared so
	// the tests that follow compare Received() against application data alone.
	client.ClearReceived();
	return true;
}

//! Admits every offered stream and keeps the transport, the same shape CQuicStreamAcceptor
//! gives a caller on success -- without theApp, which the real acceptor's admission policy
//! needs and no unit test here constructs.
struct AcceptingAcceptor : IQuicStreamAcceptor
{
	std::unique_ptr<IStreamTransport> accepted;
	CNetworkAddress lastAddress;
	uint16_t lastPort = 0;

	bool AcceptStream(std::unique_ptr<IStreamTransport> &transport,
		const CNetworkAddress &address,
		uint16_t port) override
	{
		accepted = std::move(transport);
		lastAddress = address;
		lastPort = port;
		return true;
	}
};
} // namespace

TEST(QuicNgtcp2Handshake, ARealClientAndTheRealServerEngineCompleteTheHandshake)
{
	CQuicEphemeralCredentials credentials;
	ASSERT_TRUE(credentials.NativeGnuTlsCredentials() != nullptr);
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	// Not CQuicContext: it owns connections privately and exposes no way to reach one again,
	// which this test needs to drain the stream data it is about to prove arrives. There is
	// only one connection here, so the routing CQuicContext would otherwise do is unnecessary --
	// every datagram after the first just goes straight to it.
	std::unique_ptr<IQuicConnection> connection;
	uint64_t nowMs = 0;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(connection != nullptr);

	// Proves the stream path end to end, not just the handshake: real payload, sent on the
	// client's real stream, delivered through the real engine's recv_stream_data callback.
	const std::vector<uint8_t> payload{ 'h', 'i' };
	for (const auto &datagram : client.SendOnStream(payload, nowMs)) {
		ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();

	const std::vector<uint8_t> received = connection->DrainStreamData();
	ASSERT_TRUE(received == payload);

	// Proves ExtendStreamReadWindow() reaches ngtcp2_conn_extend_max_stream_offset()/
	// extend_max_offset() without crashing once a real stream exists -- the actual point of
	// calling it, as opposed to the no-op default every IQuicConnection has before one does.
	connection->ExtendStreamReadWindow(received.size());

	// Proves the reply path too: CQuicNgtcp2Connection implements IQuicStreamOperations
	// directly (QuicNgtcp2Adapter.cpp), the same object as the IQuicConnection above. A real
	// CClientTCPSocket-attached CQuicSocketTransport would reach WriteStream() through that
	// interface; this test reaches it the same way, without needing a transport at all.
	auto *streamOps = dynamic_cast<IQuicStreamOperations *>(connection.get());
	ASSERT_TRUE(streamOps != nullptr);
	const std::vector<uint8_t> reply{ 'o', 'k' };
	const std::ptrdiff_t written = streamOps->WriteStream(nullptr, reply.data(), reply.size(), nowMs);
	ASSERT_EQUALS(static_cast<std::ptrdiff_t>(reply.size()), written);
	ASSERT_TRUE(!sink->sent.empty());

	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();

	ASSERT_TRUE(client.Received() == reply);
}

TEST(QuicNgtcp2Handshake, AcceptedStreamHandsOffToARealTransportThatReadsAndWritesThroughIt)
{
	// Proves the hand-off CQuicNgtcp2Connection::OfferStreamIfJustOpened() performs once the
	// client's proof arrives: a real CQuicSocketTransport constructed, offered to the acceptor, and
	// -- once accepted -- every further stream byte delivered to it (AttachTransport()) instead
	// of DrainStreamData()'s buffer, with writes on the transport reaching the real client the
	// same way the direct-engine test above proved WriteStream() does.
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	// Shared with the transport this factory hands off: its Flush()/Close() must read the same
	// synthetic clock as the ProcessDatagram()/Tick() calls below, not the real one
	// (QuicSocketTransport.h's own clock injection).
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(connection != nullptr);
	// Only the handshake has completed, so the hand-off cannot have happened before the client
	// sends its proof.
	ASSERT_TRUE(acceptor.accepted == nullptr);

	// The exchange itself completes the hand-off: CQuicNgtcp2Connection::OfferStreamIfJustOpened()
	// offers the transport to the acceptor in the same call that TryExchangeEaqn1Proof() succeeds
	// in, since the proof is already everything the connection needed to consider this peer worth
	// handing off.
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_TRUE(acceptor.lastAddress == kPeer);
	ASSERT_EQUALS(4672u, acceptor.lastPort);
	ASSERT_TRUE(acceptor.accepted->IsConnected());

	const std::vector<uint8_t> payload{ 'h', 'i' };
	for (const auto &datagram : client.SendOnStream(payload, nowMs)) {
		ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();

	uint8_t buf[64] = {};
	const uint32_t readBytes = acceptor.accepted->Read(buf, sizeof(buf));
	ASSERT_EQUALS(static_cast<uint32_t>(payload.size()), readBytes);
	ASSERT_TRUE(std::vector<uint8_t>(buf, buf + readBytes) == payload);

	// DrainStreamData() must now be empty: the bytes above went straight to the transport
	// (AttachTransport()'s whole point), never into the connection's own buffer.
	ASSERT_TRUE(connection->DrainStreamData().empty());

	const std::vector<uint8_t> reply{ 'o', 'k' };
	const uint32_t writtenBytes =
		acceptor.accepted->Write(reply.data(), static_cast<uint32_t>(reply.size()));
	ASSERT_EQUALS(static_cast<uint32_t>(reply.size()), writtenBytes);
	acceptor.accepted->Flush();
	ASSERT_TRUE(!sink->sent.empty());

	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();

	ASSERT_TRUE(client.Received() == reply);
}

namespace
{
//! A factory with the real engine, an acceptor that takes every stream, and a client that has
//! completed its handshake with it.
struct AcceptedPair
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	std::shared_ptr<CollectingSink> sink = std::make_shared<CollectingSink>();
	std::shared_ptr<IQuicNgtcp2Engine> engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory{ policy, sink, engine, kTestServerIdentity, [this] { return nowMs; } };
	AcceptingAcceptor acceptor;
	CTestQuicClient client;
	std::unique_ptr<IQuicConnection> connection;

	bool Start(bool allowPeerStream)
	{
		factory.SetAcceptor(&acceptor);
		return client.Init(CQuicSocketTransport::kReadWindow,
			       CQuicSocketTransport::kReadWindow,
			       allowPeerStream) &&
		       DriveHandshake(client, factory, *sink, connection, nowMs);
	}

	//! Ticks the server and hands the client what it sends, until the client has @p bytes.
	bool AwaitReceived(size_t bytes)
	{
		for (int round = 0; round < 20 && client.Received().size() < bytes; ++round, nowMs += 10) {
			connection->Tick(nowMs);
			for (const auto &datagram : sink->sent) {
				if (!client.Receive(datagram, nowMs)) {
					return false;
				}
			}
			sink->sent.clear();
		}
		return client.Received().size() >= bytes;
	}
};
} // namespace

// eMuleAI and eMuleQt answer a dial on a stream they open, and so does an accepted connection here
// when the dialler lets it open one: the proof and the data come on the server's stream.
TEST(QuicNgtcp2Handshake, AnAcceptedConnectionAnswersOnAStreamOfItsOwn)
{
	AcceptedPair pair;
	ASSERT_TRUE(pair.Start(true));
	ASSERT_TRUE(pair.AwaitReceived(QuicNatt::EAQN1_PROOF_SIZE));
	ASSERT_TRUE(ExchangeEaqn1Proof(pair.client, pair.connection, *pair.sink, pair.nowMs));
	ASSERT_TRUE(pair.acceptor.accepted != nullptr);
	// A server-initiated bidirectional stream ID ends in binary 01 (RFC 9000 section 2.1).
	ASSERT_EQUALS(int64_t{ 1 }, pair.client.ReceivedOn() & 3);

	const std::vector<uint8_t> reply{ 'o', 'k' };
	ASSERT_EQUALS(static_cast<uint32_t>(reply.size()),
		pair.acceptor.accepted->Write(reply.data(), static_cast<uint32_t>(reply.size())));
	pair.acceptor.accepted->Flush();
	ASSERT_TRUE(pair.AwaitReceived(reply.size()));
	ASSERT_TRUE(pair.client.Received() == reply);
	ASSERT_EQUALS(int64_t{ 1 }, pair.client.ReceivedOn() & 3);
	pair.acceptor.accepted.reset();
}

// Both sides lead with their proof: the accepted side sends its own before the dialler's has come,
// with no peer named in it, and hands the stream off only once the dialler's proof arrives.
TEST(QuicNgtcp2Handshake, AnAcceptedConnectionSendsItsProofFirst)
{
	AcceptedPair pair;
	ASSERT_TRUE(pair.Start(true));
	ASSERT_TRUE(pair.AwaitReceived(QuicNatt::EAQN1_PROOF_SIZE));
	ASSERT_TRUE(pair.acceptor.accepted == nullptr);
	const std::vector<uint8_t> proof = pair.client.Received();
	ASSERT_TRUE(QuicNatt::ValidateEaqn1Proof(
		proof.data(), proof.size(), kTestClientIdentity, &kTestServerIdentity));
	ASSERT_TRUE(std::all_of(proof.begin() + 21, proof.begin() + 37, [](uint8_t b) { return b == 0; }));

	ASSERT_TRUE(ExchangeEaqn1Proof(pair.client, pair.connection, *pair.sink, pair.nowMs));
	ASSERT_TRUE(pair.acceptor.accepted != nullptr);
	pair.acceptor.accepted.reset();
}

// A dialler that lets the peer open no stream, as aMule did before #2572, reads only its own:
// the accepted side answers there.
TEST(QuicNgtcp2Handshake, ADiallerThatAllowsNoStreamGetsItsAnswerOnItsOwnStream)
{
	AcceptedPair pair;
	ASSERT_TRUE(pair.Start(false));
	ASSERT_TRUE(ExchangeEaqn1Proof(pair.client, pair.connection, *pair.sink, pair.nowMs));
	ASSERT_TRUE(pair.acceptor.accepted != nullptr);
	ASSERT_EQUALS(pair.client.OwnStream(), pair.client.ReceivedOn());
	pair.acceptor.accepted.reset();
}

// eMuleQt binds an accepted connection to the peer a rendezvous vouched for: our proof names it,
// and its proof is taken.
TEST(QuicNgtcp2Handshake, AnAcceptedConnectionNamesTheVouchedPeerAndTakesItsProof)
{
	AcceptedPair pair;
	pair.factory.SetInboundVouch([](const CNetworkAddress &, uint16_t) {
		return CQuicNgtcp2Factory::SInboundVouch{ kTestClientIdentity, false };
	});
	ASSERT_TRUE(pair.Start(true));
	ASSERT_TRUE(pair.AwaitReceived(QuicNatt::EAQN1_PROOF_SIZE));
	const std::vector<uint8_t> proof = pair.client.Received();
	ASSERT_TRUE(std::equal(proof.begin() + 21, proof.begin() + 37, kTestClientIdentity.begin()));
	ASSERT_TRUE(ExchangeEaqn1Proof(pair.client, pair.connection, *pair.sink, pair.nowMs));
	ASSERT_TRUE(pair.acceptor.accepted != nullptr);
	pair.acceptor.accepted.reset();
}

// A proof from another peer than the vouched one closes the connection before any hand-off.
TEST(QuicNgtcp2Handshake, AnAcceptedConnectionRefusesAProofFromAnotherPeerThanTheVouchedOne)
{
	AcceptedPair pair;
	std::array<uint8_t, 16> other{};
	other.fill(0x5A);
	pair.factory.SetInboundVouch([other](const CNetworkAddress &, uint16_t) {
		return CQuicNgtcp2Factory::SInboundVouch{ other, false };
	});
	ASSERT_TRUE(pair.Start(true));
	ExchangeEaqn1Proof(pair.client, pair.connection, *pair.sink, pair.nowMs);
	ASSERT_TRUE(pair.acceptor.accepted == nullptr);
	ASSERT_TRUE(pair.connection->IsClosed());
}

// Two rendezvous vouched different peers for the endpoint: no connection.
TEST(QuicNgtcp2Handshake, AConflictingVouchRefusesTheConnection)
{
	AcceptedPair pair;
	pair.factory.SetInboundVouch([](const CNetworkAddress &, uint16_t) {
		return CQuicNgtcp2Factory::SInboundVouch{ std::nullopt, true };
	});
	ASSERT_FALSE(pair.Start(true));
	ASSERT_TRUE(pair.connection == nullptr);
}

TEST(QuicNgtcp2Handshake, LostFirstAttemptIsRetransmittedWithoutCorruptingTheReply)
{
	// ngtcp2_conn_writev_stream() documents that the bytes covered by its *pdatalen must stay
	// intact until acked_stream_data_offset() confirms them: a lost packet makes ngtcp2 read the
	// same bytes again to retransmit. This drops the server's first reply datagram on the floor
	// instead of delivering it -- the one case CollectingSink's always-delivered loopback never
	// exercises elsewhere in this file -- and proves the retransmission still carries the right
	// bytes (and, under ASan, that nothing reads freed memory to produce it).
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	uint64_t nowMs = 0; // see the clock comment in the previous test
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(connection != nullptr);
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// Through the real transport, not a direct IQuicStreamOperations call: CQuicSocketTransport's
	// Write()+Flush() is what frees its own copy of the data the instant WriteStream() returns
	// (QuicSocketTransport.cpp's Flush(), pop_front() right after the call) -- a direct call with
	// a test-local std::vector would keep that buffer alive for the rest of this function
	// regardless of what the engine does, proving nothing about the engine's own retention.
	const std::vector<uint8_t> payload{ 'h', 'i' };
	for (const auto &datagram : client.SendOnStream(payload, nowMs)) {
		ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();

	const std::vector<uint8_t> reply2{ 'o', 'k' };
	const uint32_t writtenBytes =
		acceptor.accepted->Write(reply2.data(), static_cast<uint32_t>(reply2.size()));
	ASSERT_EQUALS(static_cast<uint32_t>(reply2.size()), writtenBytes);
	acceptor.accepted->Flush();
	ASSERT_TRUE(!sink->sent.empty());

	// Dropped, not delivered: this is the packet loss. The transport's own copy is already gone
	// (Flush() just freed it); the only copy left anywhere is whatever WriteStreamData() retained
	// internally.
	sink->sent.clear();

	// Ticks until ngtcp2's own loss-detection timer retransmits, delivering every datagram that
	// produces as it goes: the first one after a loss is not necessarily the retransmission
	// itself (a PTO probe can go out first, carrying no STREAM frame at all) -- only once the
	// client has actually seen reply2's bytes does this stop. Fails loudly instead of hanging if
	// a real protocol regression means that never happens.
	for (int i = 0; i < 200 && client.Received() != reply2; ++i) {
		nowMs += 25;
		connection->Tick(nowMs);
		for (const auto &datagram : sink->sent) {
			ASSERT_TRUE(client.Receive(datagram, nowMs));
		}
		sink->sent.clear();
	}

	ASSERT_TRUE(client.Received() == reply2);
}

// With exactly one stream per connection by design, the connection must end promptly when that
// stream ends, rather than occupying one of CQuicContext::kMaxConnectionsPerScope's slots until
// the idle timeout catches up with it.
TEST(QuicNgtcp2Handshake, TheStreamEndingClosesTheWholeConnection)
{
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity);
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	uint64_t nowMs = 0;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_TRUE(!connection->IsClosed());

	// fin=true: the client declares it will never send anything else on this stream, the same
	// as eD2k closing its half of a TCP connection would.
	const std::vector<uint8_t> payload{ 'b', 'y', 'e' };
	for (const auto &datagram : client.SendOnStream(payload, nowMs, /*fin=*/true)) {
		connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs);
	}

	ASSERT_TRUE(connection->IsClosed());
}

// NGTCP2_ERR_STREAM_DATA_BLOCKED is non-fatal: the stream is flow-control blocked, not the
// connection, and a peer extending its window must still resolve it. Also proves
// CQuicSocketTransport's write path does not busy-loop while blocked, and that
// IQuicNgtcp2Engine::NotifyWritable() is
// what resumes it once the peer's extended window makes room again.
TEST(QuicNgtcp2Handshake, FlowControlBlockDoesNotLoseTheStreamAndRecoversOnceUnblocked)
{
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	uint64_t nowMs = 0; // see the clock comment in AcceptedStreamHandsOffToARealTransport...
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	// A small window, deliberately: real peers do not have to advertise
	// CQuicSocketTransport::kReadWindow, and this is what makes the block happen "after a few
	// bytes" instead of needing to push 256KiB of data to prove the same thing.
	constexpr size_t kSmallWindow = 100;
	CTestQuicClient client;
	ASSERT_TRUE(client.Init(kSmallWindow));

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// kSmallWindow minus the 37-byte EAQN1 proof the server already sent on this same stream
	// (ExchangeEaqn1Proof) leaves 63 bytes of window before the client has read any of this.
	const std::vector<uint8_t> payload(200, 'A');
	const uint32_t writtenBytes =
		acceptor.accepted->Write(payload.data(), static_cast<uint32_t>(payload.size()));
	ASSERT_EQUALS(static_cast<uint32_t>(payload.size()), writtenBytes);
	acceptor.accepted->Flush();
	ASSERT_TRUE(!sink->sent.empty());
	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();
	// Only part of it fit in the window: proves the first Flush() call did make some progress,
	// the premise the rest of this test depends on.
	ASSERT_TRUE(client.Received().size() < payload.size());
	ASSERT_TRUE(!client.Received().empty());
	const size_t firstChunkSize = client.Received().size();

	// Now fully blocked: nothing left of the window to write into. Flush()'s own fix (only
	// re-request a flush when something actually went out) means nothing happens automatically
	// from here -- a real event loop would wait for OnWritable(), which only NotifyWritable()
	// (via a later Tick()/ProcessDatagram()) ever calls.
	acceptor.accepted->Flush();
	ASSERT_TRUE(sink->sent.empty());
	// The stream (and the transport built on it) must still be alive: STREAM_DATA_BLOCKED is not
	// a reason to lose it.
	ASSERT_TRUE(!connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted->IsOk());

	// The real-world unblock: the peer reads what it has, extends its window, and that reaches
	// the server as an ordinary datagram (MAX_STREAM_DATA/MAX_DATA frames, carried on whatever
	// Pump() next produces -- no stream data of its own needed).
	client.ExtendReadWindow(firstChunkSize);
	bool progressed = false;
	for (int i = 0; i < 50 && !progressed; ++i) {
		nowMs += 10;
		for (const auto &datagram : client.Pump(nowMs)) {
			ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
		for (const auto &datagram : sink->sent) {
			ASSERT_TRUE(client.Receive(datagram, nowMs));
		}
		sink->sent.clear();
		progressed = client.Received().size() > firstChunkSize;
	}
	ASSERT_TRUE(progressed);
}

// A server that reads as fast as data arrives uses up a quarter of its window within two round
// trips, so ngtcp2 doubles the window, up to kMaxReadWindow. A fixed window holds every peer to
// kReadWindow per round trip.
TEST(QuicNgtcp2Handshake, AReaderThatKeepsUpGrowsItsWindowPastTheInitialOne)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	const std::vector<uint8_t> chunk(64 * 1024, 'w');
	std::vector<uint8_t> drained(chunk.size());
	uint64_t largestCredit = 0;
	for (int round = 0; round < 400 && largestCredit <= CQuicSocketTransport::kReadWindow; ++round) {
		nowMs += 1;
		for (const auto &datagram : client.SendOnStream(chunk, nowMs)) {
			ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
		while (acceptor.accepted->Read(drained.data(), static_cast<uint32_t>(drained.size())) > 0) {
		}
		connection->Tick(nowMs);
		for (const auto &datagram : sink->sent) {
			ASSERT_TRUE(client.Receive(datagram, nowMs));
		}
		sink->sent.clear();
		largestCredit = std::max(largestCredit, client.SendCredit());
	}
	CFormat format("largest credit %llu, initial window %u");
	const wxString detail = format % static_cast<unsigned long long>(largestCredit) %
				static_cast<unsigned>(CQuicSocketTransport::kReadWindow);
	ASSERT_TRUE_M(largestCredit > CQuicSocketTransport::kReadWindow, detail);
}

// Against a peer that grants more, the server keeps more than kReadWindow unacknowledged once its
// congestion window allows: each round sends a burst with no acknowledgement reaching the server,
// so the stream bytes in the burst are what it holds in flight.
TEST(QuicNgtcp2Handshake, ASenderKeepsMoreThanTheInitialWindowInFlightWhenThePeerGrantsIt)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	constexpr size_t kGrant = 64 * 1024 * 1024;
	CTestQuicClient client;
	ASSERT_TRUE(client.Init(kGrant, kGrant));
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	client.ClearReceived();

	// The largest write the transport takes at once (its write bound equals kReadWindow).
	const std::vector<uint8_t> chunk(CQuicSocketTransport::kReadWindow, 's');
	size_t largestBurst = 0;
	for (int round = 0; round < 40 && largestBurst <= CQuicSocketTransport::kReadWindow; ++round) {
		client.ClearReceived();
		for (int flush = 0; flush < 2000; ++flush) {
			acceptor.accepted->Write(chunk.data(), static_cast<uint32_t>(chunk.size()));
			const size_t before = sink->sent.size();
			acceptor.accepted->Flush();
			if (sink->sent.size() == before) {
				break;
			}
		}
		for (const auto &datagram : sink->sent) {
			ASSERT_TRUE(client.Receive(datagram, nowMs));
		}
		sink->sent.clear();
		largestBurst = std::max(largestBurst, client.Received().size());
		nowMs += 10;
		for (const auto &datagram : client.Pump(nowMs)) {
			ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
	}
	CFormat format("largest burst %u, initial window %u");
	const wxString detail = format % static_cast<unsigned>(largestBurst) %
				static_cast<unsigned>(CQuicSocketTransport::kReadWindow);
	ASSERT_TRUE_M(largestBurst > CQuicSocketTransport::kReadWindow, detail);
}

// A clean eD2k close must not silently drop data still queued in the transport's own buffer:
// Close() must give it one last chance to go out first.
TEST(QuicNgtcp2Handshake, CloseFlushesQueuedDataBeforeEndingTheStreamCleanly)
{
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	uint64_t nowMs = 0; // see the clock comment in AcceptedStreamHandsOffToARealTransport...
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// Write(), then Close() immediately -- no Flush() in between, the exact gap that used to
	// lose this data: Close() itself must be the one giving it a chance to go out.
	const std::vector<uint8_t> payload{ 'd', 'o', 'n', 'e' };
	const uint32_t writtenBytes =
		acceptor.accepted->Write(payload.data(), static_cast<uint32_t>(payload.size()));
	ASSERT_EQUALS(static_cast<uint32_t>(payload.size()), writtenBytes);
	acceptor.accepted->Close();
	ASSERT_TRUE(!sink->sent.empty());

	for (const auto &datagram : sink->sent) {
		ASSERT_TRUE(client.Receive(datagram, nowMs));
	}
	sink->sent.clear();

	ASSERT_TRUE(client.Received() == payload);
}

// eMuleAI never answers our FIN. Once the peer has acknowledged all we sent, the connection ends
// with a CONNECTION_CLOSE instead of holding its slot for the whole linger.
TEST(QuicNgtcp2Handshake, AClosedStreamEndsTheConnectionOnceThePeerAcknowledgesIt)
{
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	uint64_t nowMs = 0; // see the clock comment in AcceptedStreamHandsOffToARealTransport...
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	const std::vector<uint8_t> payload{ 'd', 'o', 'n', 'e' };
	ASSERT_EQUALS(static_cast<uint32_t>(payload.size()),
		acceptor.accepted->Write(payload.data(), static_cast<uint32_t>(payload.size())));
	acceptor.accepted->Close();

	// The client reads and acknowledges everything, and never sends a FIN of its own. Its read of
	// the CONNECTION_CLOSE fails by design (draining), so these reads are not asserted.
	const uint64_t closedAtMs = nowMs;
	for (int round = 0; round < 20 && !connection->IsClosed(); ++round, nowMs += 30) {
		for (const auto &datagram : sink->sent) {
			client.Receive(datagram, nowMs);
		}
		sink->sent.clear();
		for (const auto &datagram : client.Pump(nowMs)) {
			connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs);
		}
		connection->Tick(nowMs);
	}
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_TRUE(nowMs - closedAtMs < 1000);
	for (const auto &datagram : sink->sent) {
		client.Receive(datagram, nowMs);
	}
	ASSERT_TRUE(client.Received() == payload);
	ASSERT_TRUE(client.Draining());
}

// A single prior write still unacknowledged must not abort the stream over a second write
// ngtcp2 can split across many packets: only the current packet's worth of room matters, not
// the whole offered chunk against the remaining budget. Proves a large
// write survives when something small is already unacknowledged, rather than ending the stream.
TEST(QuicNgtcp2Handshake, LargeWriteWithUnackedDataPendingIsOfferedPartiallyInsteadOfAbortingTheStream)
{
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	uint64_t nowMs = 0; // see the clock comment in AcceptedStreamHandsOffToARealTransport...
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// A small first write, never acknowledged, leaves unackedSendBytes non-zero -- the
	// precondition the bug needed.
	const std::vector<uint8_t> first(100, 'a');
	ASSERT_EQUALS(static_cast<uint32_t>(first.size()),
		acceptor.accepted->Write(first.data(), static_cast<uint32_t>(first.size())));
	acceptor.accepted->Flush();
	ASSERT_TRUE(!sink->sent.empty());
	sink->sent.clear(); // Dropped: never delivered to the client, so it stays unacknowledged.

	// The largest single write the transport itself ever allows (CQuicSocketTransport::
	// kReadWindow is also its kWriteBound). With unackedSendBytes already non-zero, the old
	// check would abort here even though ngtcp2 only needed to accept one packet's worth of it.
	std::vector<uint8_t> big(CQuicSocketTransport::kReadWindow, 'b');
	ASSERT_EQUALS(static_cast<uint32_t>(big.size()),
		acceptor.accepted->Write(big.data(), static_cast<uint32_t>(big.size())));
	acceptor.accepted->Flush();

	ASSERT_TRUE(acceptor.accepted->IsConnected());
	ASSERT_TRUE(acceptor.accepted->IsOk());
	ASSERT_TRUE(!sink->sent.empty());
}

// Same audit as above: CQuicSocketTransport::Close() called WriteStream() through Flush() at
// most once, handing ngtcp2 a single packet's worth regardless of how much was queued (up to
// kWriteBound, 256KiB) -- CloseFlushesQueuedDataBeforeEndingTheStreamCleanly above never caught
// this because its payload fit in one packet. Proves a payload spanning many packets still
// arrives in full from one Write() immediately followed by Close(), with no Flush() between.
TEST(QuicNgtcp2Handshake, CloseDrainsAQueueSpanningManyPacketsBeforeEndingTheStreamCleanly)
{
	CQuicEphemeralCredentials credentials;
	ForeignSession session;
	ForeignVerifier verifier;
	CQuicTlsPolicy policy{ &credentials };

	uint64_t nowMs = 0; // see the clock comment in AcceptedStreamHandsOffToARealTransport...
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());

	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	std::vector<uint8_t> payload(50 * 1024);
	for (size_t i = 0; i < payload.size(); ++i) {
		payload[i] = static_cast<uint8_t>(i);
	}
	ASSERT_EQUALS(static_cast<uint32_t>(payload.size()),
		acceptor.accepted->Write(payload.data(), static_cast<uint32_t>(payload.size())));
	acceptor.accepted->Close();
	ASSERT_TRUE(!sink->sent.empty());

	// kMaxUdpPayload-sized packets exceed ngtcp2's initial congestion window well before this
	// payload is fully out: what Close() could not get through its own bounded loop keeps
	// draining asynchronously afterward (CQuicSocketTransport::m_draining), driven by
	// NotifyWritable() once real ACKs -- delivered back to the server below -- free up room.
	// Round-trips, not a one-shot delivery, are what exercise that path.
	constexpr int kMaxDrainRounds = 50;
	for (int round = 0; round < kMaxDrainRounds && client.Received().size() < payload.size();
		++round, nowMs += 20) {
		for (const auto &datagram : sink->sent) {
			ASSERT_TRUE(client.Receive(datagram, nowMs));
		}
		sink->sent.clear();
		for (const auto &datagram : client.Pump(nowMs)) {
			ASSERT_TRUE(connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
		connection->Tick(nowMs);
	}

	ASSERT_EQUALS(payload.size(), client.Received().size());
	ASSERT_TRUE(client.Received() == payload);
}

TEST(QuicNgtcp2Handshake, FlushesAtOneTimestampSendABurstNotOnePacket)
{
	// ngtcp2 1.13 and later always pace a packet written at the same timestamp after
	// ngtcp2_conn_update_pkt_tx_time(). The engine called it after every packet, so it got one
	// packet out per datagram or tick: about a hundredth of the throughput older ngtcp2 gave.
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	const std::vector<uint8_t> data(32 * 1024, 0x5a);
	ASSERT_EQUALS(static_cast<uint32_t>(data.size()),
		acceptor.accepted->Write(data.data(), static_cast<uint32_t>(data.size())));
	// What the socket's flush requests do within one event: flush again while that gets
	// something out. nowMs does not move.
	for (int round = 0; round < 64; ++round) {
		const size_t before = sink->sent.size();
		acceptor.accepted->Flush();
		if (sink->sent.size() == before) {
			break;
		}
	}
	// The initial congestion window alone admits about ten full packets.
	ASSERT_TRUE(sink->sent.size() >= 5);
}

TEST(QuicNgtcp2Handshake, DatagramsBothWaysFitTheIpv6MinimumLink)
{
	// A mobile path dropped 12.5% of 1452-byte datagrams for good: our UDP socket sets no DF, so
	// PMTUD's probes got through by fragmenting. With the 2-byte envelope and the 8-byte
	// obfuscation header, a datagram must fit 1280 - 40 - 8 bytes of UDP.
	constexpr size_t kBudget = 1280 - 40 - 8 - 2 - 8;
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	// The peer is told to send no more either.
	ASSERT_EQUALS(static_cast<uint64_t>(kBudget), client.PeerMaxUdpPayload());

	sink->sent.clear();
	const std::vector<uint8_t> data(32 * 1024, 0x5a);
	ASSERT_EQUALS(static_cast<uint32_t>(data.size()),
		acceptor.accepted->Write(data.data(), static_cast<uint32_t>(data.size())));
	for (int round = 0; round < 64; ++round) {
		const size_t before = sink->sent.size();
		acceptor.accepted->Flush();
		if (sink->sent.size() == before) {
			break;
		}
	}
	ASSERT_TRUE(!sink->sent.empty());
	size_t largest = 0;
	for (const auto &datagram : sink->sent) {
		largest = std::max(largest, datagram.size());
	}
	// A full packet takes the whole budget, from the first one on.
	ASSERT_EQUALS(kBudget, largest);
}

TEST(QuicNgtcp2Handshake, NextExpiryIsDueWhileABurstIsOpenAndSetWhileDataIsInFlight)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	const std::vector<uint8_t> data(32 * 1024, 0x5a);
	ASSERT_EQUALS(static_cast<uint32_t>(data.size()),
		acceptor.accepted->Write(data.data(), static_cast<uint32_t>(data.size())));
	const size_t before = sink->sent.size();
	acceptor.accepted->Flush();
	ASSERT_TRUE(sink->sent.size() > before);
	// ngtcp2 paces the burst only once a later tick closes it, so the burst itself is due.
	ASSERT_TRUE(connection->NextExpiryMs() <= nowMs);

	nowMs += 1;
	connection->Tick(nowMs);
	// Unacknowledged data keeps the loss-detection timer armed.
	ASSERT_TRUE(connection->NextExpiryMs() != UINT64_MAX);

	connection->Close();
	ASSERT_EQUALS(UINT64_MAX, connection->NextExpiryMs());
}

TEST(QuicNgtcp2Handshake, AFlushOwedToAReopenedWindowIsDue)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	uint64_t nowMs = 0;
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));
	// Let the handshake's own bursts and ACK timers settle, until nothing is due now.
	for (int round = 0; round < 100 && connection->NextExpiryMs() <= nowMs; ++round) {
		nowMs += 1;
		connection->Tick(nowMs);
	}
	ASSERT_TRUE(connection->NextExpiryMs() > nowMs);

	connection->ExtendStreamReadWindow(1024);
	// The peer may be blocked on this window, and nothing else would make us tell it.
	ASSERT_TRUE(connection->NextExpiryMs() <= nowMs);
}

void QuicClientRefTestForget(CUpDownClient *client);

// The real client engine (CQuicNgtcp2Factory::CreateOutboundForClient(), not a fake, and not
// the hand-rolled CTestQuicClient above, which only opens its stream after DriveHandshake()
// completes) must not open its local stream before the peer's transport parameters, which
// raise the local stream limit from 0, have arrived -- ngtcp2_conn_open_bidi_stream() fails
// with NGTCP2_ERR_STREAM_ID_BLOCKED otherwise. Both sides here are the real production engine:
// this drives the real client all the way to a real server and back, proving the EAQN1 handoff
// actually completes.
TEST(QuicNgtcp2Handshake, RealClientDialsARealServerAndCompletesTheHandoff)
{
	// Shared with both transports this test writes through after the handoff: their Flush()
	// otherwise defaults to the real wall clock, which ngtcp2 refuses to accept once this same
	// connection has already been driven with this test's own small, synthetic nowMs values
	// (conn_update_timestamp() asserts its clock is monotonic).
	uint64_t nowMs = 0;
	CQuicEphemeralCredentials serverCredentials;
	ASSERT_TRUE(serverCredentials.NativeGnuTlsCredentials() != nullptr);
	CQuicTlsPolicy serverPolicy{ &serverCredentials };
	auto serverSink = std::make_shared<CollectingSink>();
	auto serverEngine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory serverFactory(
		serverPolicy, serverSink, serverEngine, kTestServerIdentity, [&nowMs] { return nowMs; });
	// The server's own OfferStreamIfJustOpened() needs an acceptor (or owner) to proceed past its
	// own early-return guard at all -- without one, it would never call TryExchangeEaqn1Proof()
	// and the client's proof would never get a reply.
	AcceptingAcceptor serverAcceptor;
	serverFactory.SetAcceptor(&serverAcceptor);

	// CreateClient() never reads policy.credentials (see its own comment in QuicNgtcp2Adapter.cpp);
	// only the server side needs a real certificate.
	CQuicTlsPolicy clientPolicy{ nullptr };
	auto clientSink = std::make_shared<CollectingSink>();
	auto clientEngine = CreateProductionQuicNgtcp2Engine();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicSocketTransport *handedOffRaw = nullptr;
	CQuicNgtcp2Factory clientFactory(
		clientPolicy,
		clientSink,
		clientEngine,
		kTestClientIdentity,
		[&nowMs] { return nowMs; },
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			handedOffRaw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOff = std::move(transport);
			return handedOffRaw;
		});

	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	std::unique_ptr<IQuicConnection> clientConnection =
		clientFactory.CreateOutboundForClient(kPeer, 4672, kTestServerIdentity, nowMs, owner);
	ASSERT_TRUE(clientConnection != nullptr);

	// Drives both real engines the same way CQuicContext::Tick() and CQuicContext::ProcessDatagram()
	// do in production: the client's periodic Tick() is what sends its first Initial and, later,
	// opens its local stream once OnExtendMaxLocalStreamsBidi() lets it -- nothing here forces that
	// open the way the old, now-removed eager call did.
	std::unique_ptr<IQuicConnection> serverConnection;
	constexpr int kMaxRounds = 40;
	for (int round = 0; round < kMaxRounds && !handedOff; ++round, nowMs += 10) {
		clientConnection->Tick(nowMs);
		for (const auto &datagram : clientSink->sent) {
			if (!serverConnection) {
				const std::string dcid = ExtractInitialDcid(datagram);
				ASSERT_TRUE(!dcid.empty());
				serverConnection = serverFactory.CreateInbound(
					datagram.data(), datagram.size(), kPeer, 4672, dcid, nowMs);
				ASSERT_TRUE(serverConnection != nullptr);
			}
			ASSERT_TRUE(
				serverConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
		clientSink->sent.clear();
		if (serverConnection) {
			for (const auto &datagram : serverSink->sent) {
				ASSERT_TRUE(clientConnection->ProcessDatagram(
					datagram.data(), datagram.size(), nowMs));
			}
			serverSink->sent.clear();
		}
	}

	ASSERT_TRUE(serverConnection != nullptr);
	ASSERT_TRUE(!clientConnection->IsClosed());
	ASSERT_TRUE(!serverConnection->IsClosed());
	// The handoff itself is the proof the local stream actually opened: OfferStreamIfJustOpened()
	// only reaches it once HasOpenStream() is true and the EAQN1 proof exchange has completed in
	// both directions.
	ASSERT_TRUE(handedOff != nullptr);
	ASSERT_TRUE(serverAcceptor.accepted != nullptr);

	// Real application bytes, through the real engines on both sides: a write on one side must
	// arrive intact on the other's accepted transport, and BlocksRead() must track "did the last
	// Read() find anything", not "is the buffer currently empty".
	IStreamTransport *serverTransport = serverAcceptor.accepted.get();
	const std::vector<uint8_t> clientToServer{ 'h', 'i' };
	ASSERT_EQUALS(static_cast<uint32_t>(clientToServer.size()),
		handedOffRaw->Write(clientToServer.data(), static_cast<uint32_t>(clientToServer.size())));
	handedOffRaw->Flush();
	for (const auto &datagram : clientSink->sent) {
		ASSERT_TRUE(serverConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	clientSink->sent.clear();
	uint8_t buf[64] = {};
	const uint32_t readBytes = serverTransport->Read(buf, sizeof(buf));
	ASSERT_EQUALS(static_cast<uint32_t>(clientToServer.size()), readBytes);
	ASSERT_TRUE(std::vector<uint8_t>(buf, buf + readBytes) == clientToServer);
	ASSERT_TRUE(!serverTransport->BlocksRead());
	// Nothing left to read: the fixed socket semantics now correctly report blocking here.
	ASSERT_EQUALS(0u, serverTransport->Read(buf, sizeof(buf)));
	ASSERT_TRUE(serverTransport->BlocksRead());

	const std::vector<uint8_t> serverToClient{ 'o', 'k' };
	ASSERT_EQUALS(static_cast<uint32_t>(serverToClient.size()),
		serverTransport->Write(serverToClient.data(), static_cast<uint32_t>(serverToClient.size())));
	serverTransport->Flush();
	for (const auto &datagram : serverSink->sent) {
		ASSERT_TRUE(clientConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	serverSink->sent.clear();
	uint8_t buf2[64] = {};
	const uint32_t readBytes2 = handedOffRaw->Read(buf2, sizeof(buf2));
	ASSERT_EQUALS(static_cast<uint32_t>(serverToClient.size()), readBytes2);
	ASSERT_TRUE(std::vector<uint8_t>(buf2, buf2 + readBytes2) == serverToClient);

	QuicClientRefTestForget(owner);
}

// eMuleAI and eMuleQt answer a dial on a stream they open themselves. The dial must allow that
// stream, take the proof and data from it, extend its read window, and end when it ends.
TEST(QuicNgtcp2Handshake, RealClientReadsAServerThatAnswersOnItsOwnStream)
{
	uint64_t nowMs = 0;
	CQuicTlsPolicy clientPolicy{ nullptr };
	auto clientSink = std::make_shared<CollectingSink>();
	auto clientEngine = CreateProductionQuicNgtcp2Engine();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicSocketTransport *handedOffRaw = nullptr;
	CQuicNgtcp2Factory clientFactory(
		clientPolicy,
		clientSink,
		clientEngine,
		kTestClientIdentity,
		[&nowMs] { return nowMs; },
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			handedOffRaw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOff = std::move(transport);
			return handedOffRaw;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	std::unique_ptr<IQuicConnection> clientConnection =
		clientFactory.CreateOutboundForClient(kPeer, 4672, kTestServerIdentity, nowMs, owner);
	ASSERT_TRUE(clientConnection != nullptr);

	CTestOwnStreamServer server;
	bool accepted = false;
	bool proofSent = false;
	const auto proof = QuicNatt::BuildEaqn1Proof(kTestServerIdentity, &kTestClientIdentity);
	const auto toClient = [&](const std::vector<std::vector<uint8_t>> &datagrams) {
		for (const auto &datagram : datagrams) {
			ASSERT_TRUE(
				clientConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
	};
	const auto toServer = [&]() {
		for (const auto &datagram : clientSink->sent) {
			if (accepted) {
				ASSERT_TRUE(server.Receive(datagram, nowMs));
			} else {
				accepted = server.Accept(datagram, nowMs);
				ASSERT_TRUE(accepted);
			}
		}
		clientSink->sent.clear();
	};
	for (int round = 0; round < 40 && !handedOff; ++round, nowMs += 10) {
		clientConnection->Tick(nowMs);
		toServer();
		toClient(server.Pump(nowMs));
		if (server.HandshakeDone() && !proofSent) {
			const auto datagrams = server.SendOnOwnStream(
				std::vector<uint8_t>(proof.begin(), proof.end()), nowMs);
			proofSent = !datagrams.empty();
			toClient(datagrams);
		}
	}
	ASSERT_TRUE(proofSent);
	// RFC 9001 section 8.4: a QUIC client must not request TLS 1.3 compatibility mode, so the
	// dial's ClientHello has an empty legacy_session_id. Its server name is aMule's own.
	ASSERT_EQUALS(0, g_clientHelloSessionIdLength);
	ASSERT_EQUALS(std::string(QuicNatt::QUIC_NATT_SERVER_NAME), server.ServerName());
	ASSERT_TRUE(handedOff != nullptr);
	ASSERT_TRUE(server.OwnStream() == 1);
	ASSERT_TRUE(server.ReceivedOn() == 0);
	ASSERT_TRUE(QuicNatt::ValidateEaqn1Proof(server.Received().data(),
		server.Received().size(),
		kTestServerIdentity,
		&kTestClientIdentity));

	const std::vector<uint8_t> hello{ 'h', 'i' };
	ASSERT_EQUALS(static_cast<uint32_t>(hello.size()),
		handedOffRaw->Write(hello.data(), static_cast<uint32_t>(hello.size())));
	handedOffRaw->Flush();
	toServer();
	const auto proofEnd =
		server.Received().begin() + static_cast<std::ptrdiff_t>(QuicNatt::EAQN1_PROOF_SIZE);
	ASSERT_TRUE(std::vector<uint8_t>(proofEnd, server.Received().end()) == hello);

	// Bytes on the dialler's stream are ignored, but their credit must come back: a window of
	// them would otherwise use up the connection window.
	const std::vector<uint8_t> ignored(CQuicSocketTransport::kReadWindow, 0x5A);
	size_t ignoredSent = 0;
	for (int round = 0; round < 200 && ignoredSent < ignored.size(); ++round, nowMs += 10) {
		size_t taken = 0;
		toClient(server.SendOnDiallerStream(
			std::vector<uint8_t>(
				ignored.begin() + static_cast<std::ptrdiff_t>(ignoredSent), ignored.end()),
			nowMs,
			&taken));
		ignoredSent += taken;
		clientConnection->Tick(nowMs);
		toServer();
		toClient(server.Pump(nowMs));
	}
	ASSERT_TRUE(ignoredSent == ignored.size());

	// More than one read window: the dial must reopen credit on the server's stream.
	std::vector<uint8_t> bulk(CQuicSocketTransport::kReadWindow + 4096);
	for (size_t i = 0; i < bulk.size(); ++i) {
		bulk[i] = static_cast<uint8_t>(i * 7);
	}
	size_t offered = 0;
	std::vector<uint8_t> got;
	for (int round = 0; round < 400 && got.size() < bulk.size(); ++round, nowMs += 10) {
		if (offered < bulk.size()) {
			size_t taken = 0;
			toClient(server.SendOnOwnStream(
				std::vector<uint8_t>(
					bulk.begin() + static_cast<std::ptrdiff_t>(offered), bulk.end()),
				nowMs,
				false,
				&taken));
			offered += taken;
		}
		uint8_t buf[16384];
		for (;;) {
			const uint32_t n = handedOffRaw->Read(buf, sizeof(buf));
			if (n == 0) {
				break;
			}
			got.insert(got.end(), buf, buf + n);
		}
		clientConnection->Tick(nowMs);
		toServer();
		toClient(server.Pump(nowMs));
	}
	ASSERT_TRUE(got == bulk);

	toClient(server.SendOnOwnStream({}, nowMs, /*fin=*/true));
	clientConnection->Tick(nowMs);
	ASSERT_TRUE(clientConnection->IsClosed());

	QuicClientRefTestForget(owner);
}

// A refused or failed connection must tell the peer at once, so a dialler falls back to uTP
// instead of waiting out its idle timeout.
TEST(QuicNgtcp2Handshake, ClosingAnOpenConnectionTellsThePeer)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity);
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	uint64_t nowMs = 0;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));

	connection->Close();
	ASSERT_TRUE(!sink->sent.empty());
	for (const auto &datagram : sink->sent) {
		client.Receive(datagram, nowMs);
	}
	ASSERT_TRUE(client.Draining());
	acceptor.accepted.reset();
}

// A transport closes its stream at the current time, and the connection can end after that at the time
// of the datagram it is working on, which is earlier. ngtcp2 takes no time that goes backwards.
TEST(QuicNgtcp2Handshake, AConnectionMayEndAtAnEarlierTimeThanItsStream)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	uint64_t nowMs = 0;
	uint64_t streamMs = 0;
	CQuicNgtcp2Factory factory(
		policy, sink, engine, kTestServerIdentity, [&streamMs] { return streamMs; });
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));
	ASSERT_TRUE(ExchangeEaqn1Proof(client, connection, *sink, nowMs));

	streamMs = nowMs + 1;
	acceptor.accepted->Close();
	connection->Close();
	ASSERT_TRUE(!sink->sent.empty());
	for (const auto &datagram : sink->sent) {
		client.Receive(datagram, streamMs);
	}
	ASSERT_TRUE(client.Draining());
	acceptor.accepted.reset();
}

TEST(QuicNgtcp2Handshake, ShutdownEndsAConnectionWithoutSending)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity);
	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	uint64_t nowMs = 0;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));

	connection->CloseForShutdown();
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_TRUE(sink->sent.empty());
}

// The client completes the handshake but never opens a stream: its slot is freed at the
// offer deadline, not after the idle timeout, and it is told.
TEST(QuicNgtcp2Handshake, AHandshakeThatNeverOpensAStreamIsReclaimed)
{
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{ &credentials };
	auto sink = std::make_shared<CollectingSink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(policy, sink, engine, kTestServerIdentity);
	AcceptingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	CTestQuicClient client;
	ASSERT_TRUE(client.Init());
	std::unique_ptr<IQuicConnection> connection;
	uint64_t nowMs = 0;
	ASSERT_TRUE(DriveHandshake(client, factory, *sink, connection, nowMs));

	for (; nowMs < 20000; nowMs += 1000) {
		for (const auto &datagram : client.Pump(nowMs)) {
			connection->ProcessDatagram(datagram.data(), datagram.size(), nowMs);
		}
		connection->Tick(nowMs);
		ASSERT_TRUE(!connection->IsClosed());
		for (const auto &datagram : sink->sent) {
			client.Receive(datagram, nowMs);
		}
		sink->sent.clear();
	}
	connection->Tick(nowMs);
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted == nullptr);
	for (const auto &datagram : sink->sent) {
		client.Receive(datagram, nowMs);
	}
	ASSERT_TRUE(client.Draining());
}

namespace
{
const CNetworkAddress kServer = CNetworkAddress::FromString("192.0.2.2");
constexpr uint16_t kServerPort = 4662;
constexpr uint16_t kClientPort = 4672;

//! Long header type 3, QUIC v1 (RFC 9000 section 17.2.5).
bool IsRetryPacket(const std::vector<uint8_t> &datagram)
{
	return !datagram.empty() && (datagram[0] & 0xF0) == 0xF0;
}

bool IsInitialPacket(const std::vector<uint8_t> &datagram)
{
	return !datagram.empty() && (datagram[0] & 0xF0) == 0xC0;
}

// As eMuleAI and eMuleQt, a dial resends every 250 ms, so an Initial that hit the peer's
// still-closed NAT does not wait for ngtcp2's own retransmits (about 1, 3 and 7 s). As eMuleQt, it
// stops at the first datagram from the peer.
TEST(QuicNgtcp2Handshake, ADialResendsItsFirstFlightUntilItHearsThePeer)
{
	uint64_t nowMs = 0;
	CQuicTlsPolicy clientPolicy{ nullptr };
	auto clientSink = std::make_shared<CollectingSink>();
	auto clientEngine = CreateProductionQuicNgtcp2Engine();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicNgtcp2Factory clientFactory(
		clientPolicy,
		clientSink,
		clientEngine,
		kTestClientIdentity,
		[&nowMs] { return nowMs; },
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			auto *raw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOff = std::move(transport);
			return raw;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	std::unique_ptr<IQuicConnection> dial =
		clientFactory.CreateOutboundForClient(kPeer, 4672, kTestServerIdentity, nowMs, owner);
	ASSERT_TRUE(dial != nullptr);
	dial->Tick(nowMs);
	ASSERT_EQUALS(1u, clientSink->sent.size());
	const std::vector<uint8_t> first = clientSink->sent.front();
	ASSERT_TRUE(IsInitialPacket(first));

	// Everything is lost for 5 s. The same bytes go out again at about 250, 500 and 750 ms, before
	// ngtcp2's own retransmit, and the resends go on every 250 ms past the first run of 12. Ticks
	// 7 ms apart move each resend off the 250 ms grid, as real ticks do, so ngtcp2's second
	// retransmit (about 3 s) comes just before the 12th resend: it must still start a new run.
	std::vector<std::vector<uint8_t>> lost = clientSink->sent;
	clientSink->sent.clear();
	uint64_t lastSentMs = 0;
	uint64_t widestGapMs = 0;
	for (nowMs = 7; nowMs <= 5000; nowMs += 7) {
		ASSERT_TRUE(dial->NextExpiryMs() <= lastSentMs + 250);
		dial->Tick(nowMs);
		if (!clientSink->sent.empty()) {
			widestGapMs = std::max(widestGapMs, nowMs - lastSentMs);
			lastSentMs = nowMs;
			lost.insert(lost.end(), clientSink->sent.begin(), clientSink->sent.end());
			clientSink->sent.clear();
		}
	}
	ASSERT_TRUE(widestGapMs < 250 + 7);
	ASSERT_TRUE(lastSentMs > 4700);
	ASSERT_TRUE(lost.size() > 4 && lost[1] == first && lost[2] == first && lost[3] == first);

	// Every copy reaches the peer at last. It drops the repeats of a packet as duplicates, and its
	// answer stops the resends. The handshake goes on.
	CTestOwnStreamServer server;
	ASSERT_TRUE(server.Accept(lost.front(), nowMs));
	for (size_t i = 1; i < lost.size(); ++i) {
		ASSERT_TRUE(server.Receive(lost[i], nowMs));
	}
	for (const auto &datagram : server.Pump(nowMs)) {
		ASSERT_TRUE(dial->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	for (int round = 0; round < 100 && !server.HandshakeDone(); ++round, nowMs += 10) {
		dial->Tick(nowMs);
		for (const auto &datagram : clientSink->sent) {
			ASSERT_TRUE(std::find(lost.begin(), lost.end(), datagram) == lost.end());
			ASSERT_TRUE(server.Receive(datagram, nowMs));
		}
		clientSink->sent.clear();
		for (const auto &datagram : server.Pump(nowMs)) {
			ASSERT_TRUE(dial->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
	}
	ASSERT_TRUE(server.HandshakeDone());
}

//! A real dialler and a real server, each behind its own CQuicContext as in CClientUDPSocket.
struct CRetryRig
{
	uint64_t nowMs = 0;
	CQuicEphemeralCredentials serverCredentials;
	std::shared_ptr<CollectingSink> serverSink = std::make_shared<CollectingSink>();
	std::shared_ptr<CollectingSink> clientSink = std::make_shared<CollectingSink>();
	AcceptingAcceptor serverAcceptor;
	std::unique_ptr<IStreamTransport> handedOff;
	unsigned dialFailures = 0;
	CUpDownClient *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	CQuicNgtcp2Factory serverFactory;
	CQuicNgtcp2Factory clientFactory;
	CQuicContext serverContext;
	CQuicContext clientContext;

	CRetryRig()
	: serverFactory(CQuicTlsPolicy{ &serverCredentials },
		  serverSink,
		  CreateProductionQuicNgtcp2Engine(),
		  kTestServerIdentity,
		  [this] { return nowMs; })
	, clientFactory(
		  CQuicTlsPolicy{ nullptr },
		  clientSink,
		  CreateProductionQuicNgtcp2Engine(),
		  kTestClientIdentity,
		  [this] { return nowMs; },
		  [this](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			  auto *raw = static_cast<CQuicSocketTransport *>(transport.get());
			  handedOff = std::move(transport);
			  return raw;
		  },
		  [this](CUpDownClient *, const std::array<uint8_t, 16> &) { ++dialFailures; })
	, serverContext(&serverFactory)
	, clientContext(&clientFactory)
	{
		serverFactory.SetAcceptor(&serverAcceptor);
	}

	~CRetryRig() { QuicClientRefTestForget(owner); }

	bool Dial() { return clientContext.Dial(kServer, kServerPort, kTestServerIdentity, nowMs, owner); }

	void ToServer(uint16_t clientPort = kClientPort)
	{
		const auto datagrams = std::move(clientSink->sent);
		clientSink->sent.clear();
		for (const auto &datagram : datagrams) {
			serverContext.ProcessDatagram(
				datagram.data(), datagram.size(), kPeer, clientPort, nowMs);
		}
	}

	void ToClient()
	{
		const auto datagrams = std::move(serverSink->sent);
		serverSink->sent.clear();
		for (const auto &datagram : datagrams) {
			clientContext.ProcessDatagram(
				datagram.data(), datagram.size(), kServer, kServerPort, nowMs);
		}
	}

	void RunUntilHandedOff()
	{
		for (int round = 0; round < 40 && !(handedOff && serverAcceptor.accepted); ++round) {
			nowMs += 10;
			clientContext.Tick(nowMs);
			serverContext.Tick(nowMs);
			ToServer();
			ToClient();
		}
	}
};
} // namespace

TEST(QuicNgtcp2Handshake, ADiallerFollowsARetryAndCompletesTheHandoff)
{
	CRetryRig rig;
	ASSERT_TRUE(rig.Dial());
	ASSERT_TRUE(!rig.clientSink->sent.empty());

	const size_t initials = rig.clientSink->sent.size();
	rig.ToServer();
	ASSERT_EQUALS(0u, rig.serverContext.ConnectionCount());
	ASSERT_EQUALS(initials, rig.serverSink->sent.size());
	for (const auto &datagram : rig.serverSink->sent) {
		ASSERT_TRUE(IsRetryPacket(datagram));
	}

	rig.RunUntilHandedOff();
	ASSERT_TRUE(rig.handedOff != nullptr);
	ASSERT_TRUE(rig.serverAcceptor.accepted != nullptr);
	ASSERT_TRUE(rig.serverAcceptor.lastAddress == kPeer);
	ASSERT_EQUALS(kClientPort, rig.serverAcceptor.lastPort);
	ASSERT_EQUALS(1u, rig.serverContext.ConnectionCount());
	ASSERT_EQUALS(0u, rig.dialFailures);
}

TEST(QuicNgtcp2Handshake, ARetryTokenFromAnotherPortEndsTheDialAtOnce)
{
	CRetryRig rig;
	ASSERT_TRUE(rig.Dial());
	rig.ToServer();
	rig.ToClient();
	ASSERT_TRUE(!rig.clientSink->sent.empty());

	rig.ToServer(kClientPort + 1);
	ASSERT_EQUALS(0u, rig.serverContext.ConnectionCount());
	ASSERT_EQUALS(1u, rig.serverSink->sent.size());
	ASSERT_TRUE(IsInitialPacket(rig.serverSink->sent.front()));

	rig.ToClient();
	ASSERT_EQUALS(0u, rig.clientContext.ConnectionCount());
	ASSERT_EQUALS(1u, rig.dialFailures);
}

TEST(QuicNgtcp2Handshake, AnExpiredRetryTokenEndsTheDialAtOnce)
{
	CRetryRig rig;
	ASSERT_TRUE(rig.Dial());
	rig.ToServer();
	rig.ToClient();
	ASSERT_TRUE(!rig.clientSink->sent.empty());

	// Longer than the dialler's whole handshake.
	rig.nowMs += 10001;
	rig.ToServer();
	ASSERT_EQUALS(0u, rig.serverContext.ConnectionCount());
	ASSERT_EQUALS(1u, rig.serverSink->sent.size());
	ASSERT_TRUE(IsInitialPacket(rig.serverSink->sent.front()));

	rig.ToClient();
	ASSERT_EQUALS(0u, rig.clientContext.ConnectionCount());
	ASSERT_EQUALS(1u, rig.dialFailures);
}

// What a read proves decides whether a connection follows its peer to a new port (DecideQuicMove()):
// fresh data or a fresh acknowledgement proves a new packet, a replay only decrypts, garbage proves
// nothing. Real engines on both sides, as the dial above.
TEST(QuicNgtcp2Handshake, AReadProvesFreshDataButNotAReplayAndAMovedConnectionSendsToItsNewPort)
{
	uint64_t nowMs = 0;
	CQuicEphemeralCredentials serverCredentials;
	ASSERT_TRUE(serverCredentials.NativeGnuTlsCredentials() != nullptr);
	CQuicTlsPolicy serverPolicy{ &serverCredentials };
	auto serverSink = std::make_shared<CollectingSink>();
	auto serverEngine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory serverFactory(
		serverPolicy, serverSink, serverEngine, kTestServerIdentity, [&nowMs] { return nowMs; });
	AcceptingAcceptor serverAcceptor;
	serverFactory.SetAcceptor(&serverAcceptor);

	CQuicTlsPolicy clientPolicy{ nullptr };
	auto clientSink = std::make_shared<CollectingSink>();
	auto clientEngine = CreateProductionQuicNgtcp2Engine();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicSocketTransport *handedOffRaw = nullptr;
	CQuicNgtcp2Factory clientFactory(
		clientPolicy,
		clientSink,
		clientEngine,
		kTestClientIdentity,
		[&nowMs] { return nowMs; },
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			handedOffRaw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOff = std::move(transport);
			return handedOffRaw;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	std::unique_ptr<IQuicConnection> clientConnection =
		clientFactory.CreateOutboundForClient(kPeer, 4672, kTestServerIdentity, nowMs, owner);
	ASSERT_TRUE(clientConnection != nullptr);

	std::unique_ptr<IQuicConnection> serverConnection;
	constexpr int kMaxRounds = 40;
	for (int round = 0; round < kMaxRounds && !handedOff; ++round, nowMs += 10) {
		clientConnection->Tick(nowMs);
		for (const auto &datagram : clientSink->sent) {
			if (!serverConnection) {
				const std::string dcid = ExtractInitialDcid(datagram);
				ASSERT_TRUE(!dcid.empty());
				serverConnection = serverFactory.CreateInbound(
					datagram.data(), datagram.size(), kPeer, 4672, dcid, nowMs);
				ASSERT_TRUE(serverConnection != nullptr);
			}
			ASSERT_TRUE(
				serverConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		}
		clientSink->sent.clear();
		if (serverConnection) {
			for (const auto &datagram : serverSink->sent) {
				ASSERT_TRUE(clientConnection->ProcessDatagram(
					datagram.data(), datagram.size(), nowMs));
			}
			serverSink->sent.clear();
		}
	}
	ASSERT_TRUE(handedOff != nullptr);
	ASSERT_TRUE(serverAcceptor.accepted != nullptr);
	serverSink->ports.clear();

	// Fresh stream data proves a new packet from the peer.
	const std::vector<uint8_t> clientToServer{ 'h', 'i' };
	ASSERT_EQUALS(static_cast<uint32_t>(clientToServer.size()),
		handedOffRaw->Write(clientToServer.data(), static_cast<uint32_t>(clientToServer.size())));
	handedOffRaw->Flush();
	ASSERT_TRUE(!clientSink->sent.empty());
	const std::vector<uint8_t> fresh = clientSink->sent.back();
	clientSink->sent.clear();
	ASSERT_TRUE(serverConnection->ProcessDatagram(fresh.data(), fresh.size(), nowMs));
	ASSERT_TRUE(serverConnection->LastReadProof() == EQuicReadProof::Progress);

	// The same packet again decrypts, and ngtcp2 then drops it as a duplicate.
	ASSERT_TRUE(serverConnection->ProcessDatagram(fresh.data(), fresh.size(), nowMs));
	ASSERT_TRUE(serverConnection->LastReadProof() == EQuicReadProof::Authenticated);

	// The server's connection ID, but nothing that decrypts.
	const std::string serverCid = serverConnection->GetIssuedConnectionId();
	ASSERT_TRUE(!serverCid.empty());
	std::vector<uint8_t> garbage{ 0x40 };
	garbage.insert(garbage.end(), serverCid.begin(), serverCid.end());
	garbage.resize(garbage.size() + 40, 0x5a);
	ASSERT_TRUE(serverConnection->ProcessDatagram(garbage.data(), garbage.size(), nowMs));
	ASSERT_TRUE(serverConnection->LastReadProof() == EQuicReadProof::None);
	ASSERT_TRUE(!serverConnection->IsClosed());

	// The peer's NAT moved it: from now on the server sends to the new port, and its stream
	// reports that port.
	serverSink->sent.clear();
	serverSink->ports.clear();
	serverConnection->MoveTo(kPeer, 5000);
	IStreamTransport *serverTransport = serverAcceptor.accepted.get();
	ASSERT_EQUALS(5000, serverTransport->GetPeerPort());
	const std::vector<uint8_t> serverToClient{ 'o', 'k' };
	ASSERT_EQUALS(static_cast<uint32_t>(serverToClient.size()),
		serverTransport->Write(serverToClient.data(), static_cast<uint32_t>(serverToClient.size())));
	serverTransport->Flush();
	ASSERT_TRUE(!serverSink->ports.empty());
	for (uint16_t port : serverSink->ports) {
		ASSERT_EQUALS(5000, port);
	}
	for (const auto &datagram : serverSink->sent) {
		ASSERT_TRUE(clientConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
	}
	serverSink->sent.clear();

	// A fresh acknowledgement of the server's data proves a new packet too.
	nowMs += 100;
	clientConnection->Tick(nowMs);
	ASSERT_TRUE(!clientSink->sent.empty());
	bool acknowledged = false;
	for (const auto &datagram : clientSink->sent) {
		ASSERT_TRUE(serverConnection->ProcessDatagram(datagram.data(), datagram.size(), nowMs));
		acknowledged |= serverConnection->LastReadProof() == EQuicReadProof::Progress;
	}
	ASSERT_TRUE(acknowledged);

	QuicClientRefTestForget(owner);
}
