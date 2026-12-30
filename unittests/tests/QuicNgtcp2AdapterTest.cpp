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

#include <muleunit/test.h>
#include <QuicGnuTlsSession.h>
#include <QuicNattProtocol.h>
#include <QuicNgtcp2Adapter.h>
#include <QuicSocketTransport.h>
#include <QuicStreamAcceptor.h>
#include <NetworkAddress.h>

#include <ngtcp2/ngtcp2.h>

#include <memory>
#include <string>
#include <vector>
using namespace muleunit;
DECLARE_SIMPLE(QuicNgtcp2Adapter)

void QuicClientRefTestForget(CUpDownClient *client);

namespace
{
struct Session : IQuicNgtcp2TlsSession
{
	uint8_t token = 1;
	gnutls_session_t native = reinterpret_cast<gnutls_session_t>(&token);
	bool ConfigureTls13Alpn(
		const IQuicTlsCredentials &, const IQuicTlsVerifier *, const uint8_t *, size_t, bool) override
	{
		return true;
	}
	gnutls_session_t NativeGnuTlsSession() const override { return native; }
};
struct Credentials : IQuicTlsCredentials
{
};
struct Verifier : IQuicTlsVerifier
{
};
struct Sink : IQuicDatagramSink
{
	std::vector<uint8_t> sent;
	bool SendDatagram(const uint8_t *p, size_t n, const CNetworkAddress &, uint16_t) override
	{
		sent.assign(p, p + n);
		return true;
	}
};
struct Engine : IQuicNgtcp2Engine
{
	bool create = true;
	bool read = true;
	bool flush = true;
	unsigned flushes = 0;
	unsigned created = 0;
	unsigned destroyed = 0;
	unsigned reads = 0;
	CNetworkAddress lastAddress;
	uint16_t lastPort = 0;
	CQuicInitialMetadata lastMetadata{};
	uint8_t token = 7;
	Handle CreateServer(const CQuicTlsPolicy &,
		const CNetworkAddress &,
		uint16_t,
		const CQuicInitialMetadata &metadata,
		uint64_t) override
	{
		lastMetadata = metadata;
		++created;
		return create ? &token : nullptr;
	}
	unsigned clientCreated = 0;
	std::array<uint8_t, 16> lastExpectedIdentity{};
	Handle CreateClient(const CQuicTlsPolicy &,
		const CNetworkAddress &address,
		uint16_t port,
		const std::array<uint8_t, 16> &expectedIdentity,
		uint64_t) override
	{
		++clientCreated;
		lastAddress = address;
		lastPort = port;
		lastExpectedIdentity = expectedIdentity;
		return create ? &token : nullptr;
	}
	bool Read(Handle handle, const uint8_t *, size_t, uint64_t) override
	{
		if (handle == nullptr) {
			return false;
		}
		++reads;
		return read;
	}
	bool Flush(Handle handle,
		IQuicDatagramSink &sink,
		const CNetworkAddress &address,
		uint16_t port,
		uint64_t) override
	{
		if (handle == nullptr) {
			return false;
		}
		lastAddress = address;
		lastPort = port;
		++flushes;
		uint8_t p = 9;
		return flush && sink.SendDatagram(&p, 1, address, port);
	}
	std::string issuedCid;
	bool OwnsConnectionId(Handle handle, const std::string &cid) const override
	{
		return handle != nullptr && cid == issuedCid;
	}
	std::string GetIssuedConnectionId(Handle handle) const override
	{
		return handle != nullptr ? issuedCid : std::string();
	}
	std::vector<uint8_t> streamData;
	std::vector<uint8_t> DrainStreamData(Handle handle) override
	{
		if (handle == nullptr) {
			return {};
		}
		std::vector<uint8_t> data;
		data.swap(streamData);
		return data;
	}
	unsigned extendedReadWindowBytes = 0;
	void ExtendStreamReadWindow(Handle handle, size_t bytes) override
	{
		if (handle != nullptr) {
			extendedReadWindowBytes += static_cast<unsigned>(bytes);
		}
	}
	bool tickResult = true;
	unsigned ticks = 0;
	bool Tick(Handle handle, IQuicDatagramSink &, const CNetworkAddress &, uint16_t, uint64_t) override
	{
		if (handle == nullptr) {
			return false;
		}
		++ticks;
		return tickResult;
	}
	uint64_t GetAdvertisedReadWindow(Handle handle) const override { return handle != nullptr ? 1u : 0u; }
	bool hasOpenStream = false;
	bool HasOpenStream(Handle handle) const override { return handle != nullptr && hasOpenStream; }
	bool OpenLocalBidiStream(Handle handle) override
	{
		if (handle == nullptr || hasOpenStream) {
			return false;
		}
		hasOpenStream = true;
		return true;
	}
	CQuicSocketTransport *attachedTransport = nullptr;
	void AttachTransport(Handle handle, CQuicSocketTransport *transport) override
	{
		if (handle != nullptr) {
			attachedTransport = transport;
		}
	}
	//! Lets a test simulate pacing/congestion/flow control deferring a write (WriteStreamData()'s
	//! own 0-byte, not negative, contract -- STREAM_DATA_BLOCKED, pacing, and a flow-control
	//! window are all reported identically): each of the first blockedWriteCount calls accepts
	//! nothing, after which writes succeed in full.
	unsigned blockedWriteCount = 0;
	unsigned writeStreamDataCalls = 0;
	std::ptrdiff_t WriteStreamData(Handle handle,
		const uint8_t *,
		size_t length,
		IQuicDatagramSink &,
		const CNetworkAddress &,
		uint16_t,
		uint64_t) override
	{
		if (handle == nullptr) {
			return -1;
		}
		++writeStreamDataCalls;
		if (blockedWriteCount > 0) {
			--blockedWriteCount;
			return 0;
		}
		return static_cast<std::ptrdiff_t>(length);
	}
	unsigned shutdownStreamCalls = 0;
	void ShutdownStream(Handle handle) override
	{
		if (handle != nullptr) {
			++shutdownStreamCalls;
		}
	}
	unsigned closeStreamGracefullyCalls = 0;
	void CloseStreamGracefully(
		Handle handle, IQuicDatagramSink &, const CNetworkAddress &, uint16_t, uint64_t) override
	{
		if (handle != nullptr) {
			++closeStreamGracefullyCalls;
		}
	}
	bool streamEnded = false;
	bool IsStreamEnded(Handle handle) const override { return handle != nullptr && streamEnded; }
	bool sendAcked = false;
	bool IsSendAcked(Handle handle) const override { return handle != nullptr && sendAcked; }
	unsigned endConnectionCalls = 0;
	void EndConnection(
		Handle handle, IQuicDatagramSink &, const CNetworkAddress &, uint16_t, uint64_t) override
	{
		// The real engine destroys the handle here too.
		if (handle != nullptr) {
			++endConnectionCalls;
			++destroyed;
		}
	}
	unsigned notifyWritableCalls = 0;
	void NotifyWritable(Handle handle) override
	{
		if (handle != nullptr) {
			++notifyWritableCalls;
		}
	}
	void Destroy(Handle handle) override
	{
		if (handle != nullptr) {
			++destroyed;
		}
	}
};
const std::string kDcid = "BBBBBBBB";
const CNetworkAddress kPeer = CNetworkAddress::FromString("192.0.2.1");
const std::array<uint8_t, 16> kTestIdentity{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
const std::array<uint8_t, 16> kTestPeerIdentity{
	101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116
};

//! Admits every offered stream, mirroring QuicNgtcp2HandshakeTest.cpp's AcceptingAcceptor:
//! TryExchangeEaqn1Proof()'s retry logic is what this file's own tests need to observe, not
//! admission policy.
struct StubAcceptor : IQuicStreamAcceptor
{
	std::unique_ptr<IStreamTransport> accepted;
	bool AcceptStream(
		std::unique_ptr<IStreamTransport> &transport, const CNetworkAddress &, uint16_t) override
	{
		accepted = std::move(transport);
		return true;
	}
};

struct RefusingAcceptor : IQuicStreamAcceptor
{
	unsigned offers = 0;
	bool AcceptStream(std::unique_ptr<IStreamTransport> &, const CNetworkAddress &, uint16_t) override
	{
		++offers;
		return false;
	}
};

std::vector<uint8_t> Initial(const std::string &dcid = kDcid,
	const std::string &scid = "\x99",
	const std::string &token = std::string(),
	size_t datagram = 1200)
{
	std::vector<uint8_t> p = { 0xc0, 0, 0, 0, 1 };
	p.push_back(static_cast<uint8_t>(dcid.size()));
	p.insert(p.end(), dcid.begin(), dcid.end());
	p.push_back(static_cast<uint8_t>(scid.size()));
	p.insert(p.end(), scid.begin(), scid.end());
	p.push_back(static_cast<uint8_t>(token.size()));
	p.insert(p.end(), token.begin(), token.end());
	const size_t remainder = datagram > p.size() + 2 ? datagram - p.size() - 2 : 1;
	p.push_back(static_cast<uint8_t>(0x40 | (remainder >> 8)));
	p.push_back(static_cast<uint8_t>(remainder & 0xff));
	p.resize(p.size() + remainder);
	return p;
}
CQuicTlsPolicy Policy(Session &, Credentials &c, Verifier &)
{
	return { &c };
}

// CProductionNgtcp2Engine::CreateServer() builds its own real GnuTLS session per connection
// from policy.credentials, so the production-engine tests need real credentials there.
CQuicTlsPolicy ProductionPolicy(Session &, CQuicEphemeralCredentials &c, Verifier &)
{
	return { &c };
}
} // namespace

TEST(QuicNgtcp2Adapter, MissingDependenciesFailClosed)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	auto p = Initial();
	CQuicTlsPolicy policy = Policy(s, c, v);

	CQuicTlsPolicy noCredentials = policy;
	noCredentials.credentials = nullptr;
	ASSERT_TRUE(!CQuicNgtcp2Factory(noCredentials, sink, engine, kTestIdentity)
			     .CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0));
	ASSERT_EQUALS(0u, engine->created);

	ASSERT_TRUE(!CQuicNgtcp2Factory(policy, nullptr, engine, kTestIdentity)
			     .CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0));
	ASSERT_TRUE(!CQuicNgtcp2Factory(policy, sink, nullptr, kTestIdentity)
			     .CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0));
	ASSERT_EQUALS(0u, engine->created);
}

TEST(QuicNgtcp2Adapter, OutboundFactoryCreatesAnAuthenticatedClient)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);

	auto connection = factory.CreateOutbound(kPeer, 4672, kTestPeerIdentity, 0);
	ASSERT_TRUE(connection != nullptr);
	ASSERT_EQUALS(1u, engine->clientCreated);
	ASSERT_TRUE(engine->lastAddress == kPeer);
	ASSERT_EQUALS(4672u, engine->lastPort);
	for (size_t i = 0; i < kTestPeerIdentity.size(); ++i) {
		ASSERT_EQUALS((int)kTestPeerIdentity[i], (int)engine->lastExpectedIdentity[i]);
	}
}

TEST(QuicNgtcp2Adapter, OutboundOwnerHandoffAttachesTransport)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicSocketTransport *handedOffRaw = nullptr;
	unsigned handoffCount = 0;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			++handoffCount;
			handedOffRaw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOff = std::move(transport);
			return handedOffRaw;
		});
	// The adapter uses an injected handoff seam; this test does not link the TCP socket hierarchy.
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	engine->hasOpenStream = true;
	const auto matchingProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(matchingProof.begin(), matchingProof.end());

	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_TRUE(engine->attachedTransport != nullptr);
	ASSERT_TRUE(engine->attachedTransport == handedOffRaw);
	ASSERT_EQUALS(1u, handoffCount);
}

// The client list keeps a socketless client only while this holds.
TEST(QuicNgtcp2Adapter, IsDialForEndsAtHandoff)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			auto *raw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOff = std::move(transport);
			return raw;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto *other = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(2));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	ASSERT_TRUE(connection->IsDialFor(owner));
	ASSERT_FALSE(connection->IsDialFor(other));
	ASSERT_FALSE(connection->IsDialFor(nullptr));

	engine->hasOpenStream = true;
	const auto matchingProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(matchingProof.begin(), matchingProof.end());
	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_TRUE(handedOff != nullptr);
	ASSERT_FALSE(connection->IsDialFor(owner));
	QuicClientRefTestForget(owner);
}

TEST(QuicNgtcp2Adapter, IsDialForEndsWithTheOwnerOrTheConnection)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto forgotten = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	auto closed = factory.CreateOutboundForClient(kPeer, 4673, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(forgotten != nullptr && closed != nullptr);
	ASSERT_TRUE(closed->IsDialFor(owner));

	closed->Close();
	ASSERT_FALSE(closed->IsDialFor(owner));

	ASSERT_TRUE(forgotten->IsDialFor(owner));
	QuicClientRefTestForget(owner);
	ASSERT_FALSE(forgotten->IsDialFor(owner));
}

TEST(QuicNgtcp2Adapter, LateReadFailureAfterOwnerDeletionDoesNotInvokeDialFailure)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	unsigned failures = 0;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		nullptr,
		[&](CUpDownClient *, const std::array<uint8_t, 16> &) { ++failures; });
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	QuicClientRefTestForget(owner);
	engine->read = false;
	ASSERT_TRUE(!connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_EQUALS(0u, failures);
}

// A late failure with the owner still alive is QuicDialFailed()'s (BaseClient.cpp) entire
// trigger to resume uTP; that resumption itself needs the full CUpDownClient/CClientUDPSocket/
// IUtpContext graph this isolated adapter target does not link. Proves what this adapter is
// responsible for instead: exactly one dial-failure callback, naming the right owner and peer
// identity.
TEST(QuicNgtcp2Adapter, LateReadFailureBeforeHandoffInvokesDialFailureExactlyOnce)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	unsigned failures = 0;
	CUpDownClient *failedOwner = nullptr;
	std::array<uint8_t, 16> failedPeerIdentity{};
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		nullptr,
		[&](CUpDownClient *owner, const std::array<uint8_t, 16> &peer) {
			++failures;
			failedOwner = owner;
			failedPeerIdentity = peer;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	engine->read = false;
	ASSERT_TRUE(!connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_EQUALS(1u, failures);
	ASSERT_TRUE(failedOwner == owner);
	for (size_t i = 0; i < kTestPeerIdentity.size(); ++i) {
		ASSERT_EQUALS((int)kTestPeerIdentity[i], (int)failedPeerIdentity[i]);
	}
	QuicClientRefTestForget(owner);
}

// MarkConnected() must reach the handed-off transport's events listener exactly once, even
// across more datagrams/ticks after the handoff has already happened.
TEST(QuicNgtcp2Adapter, OutboundHandoffSignalsConnectedExactlyOnce)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	struct CountingEvents : IStreamTransportEvents
	{
		unsigned connectedCount = 0;
		void OnStreamConnected() override { ++connectedCount; }
		void OnStreamReadable() override {}
		void OnStreamWritable() override {}
		void OnStreamLost() override {}
		void OnFlushRequested() override {}
	} events;
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicSocketTransport *handedOffRaw = nullptr;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			handedOffRaw = static_cast<CQuicSocketTransport *>(transport.get());
			handedOffRaw->SetEvents(&events);
			handedOff = std::move(transport);
			return handedOffRaw;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	engine->hasOpenStream = true;
	const auto matchingProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(matchingProof.begin(), matchingProof.end());

	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_TRUE(handedOffRaw != nullptr);
	ASSERT_EQUALS(1u, events.connectedCount);

	// Further datagrams/ticks after the handoff must not signal a second connect: m_streamOffered
	// guards OfferStreamIfJustOpened() itself, so this never reaches MarkConnected() again.
	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	connection->Tick(0);
	ASSERT_EQUALS(1u, events.connectedCount);
	QuicClientRefTestForget(owner);
}

// The connect event sends our hello, so it must come before the peer's first bytes are read:
// eMuleAI greets on a stream it accepts, at times in the same datagram as its proof.
TEST(QuicNgtcp2Adapter, ADialIsConnectedBeforeThePeersFirstBytesAreReadable)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	struct OrderedEvents : IStreamTransportEvents
	{
		std::string order;
		void OnStreamConnected() override { order += 'c'; }
		void OnStreamReadable() override { order += 'r'; }
		void OnStreamWritable() override { order += 'w'; }
		void OnStreamLost() override {}
		void OnFlushRequested() override {}
	} events;
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			auto *raw = static_cast<CQuicSocketTransport *>(transport.get());
			raw->SetEvents(&events);
			handedOff = std::move(transport);
			return raw;
		});
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	engine->hasOpenStream = true;
	const auto matchingProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(matchingProof.begin(), matchingProof.end());
	engine->streamData.insert(engine->streamData.end(), { 0xE3, 0x01, 0x00, 0x00, 0x00, 0x01 });

	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_EQUALS(std::string("cwr"), events.order);
	uint8_t buffer[16];
	ASSERT_EQUALS(6u, handedOff->Read(buffer, sizeof(buffer)));
	handedOff->SetEvents(nullptr);
	QuicClientRefTestForget(owner);
}

TEST(QuicNgtcp2Adapter, OutboundProofIsNotResentWhilePeerProofIsPending)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	auto connection = factory.CreateOutbound(kPeer, 4672, kTestPeerIdentity, 0);
	ASSERT_TRUE(connection != nullptr);
	engine->hasOpenStream = true;

	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_EQUALS(1u, engine->writeStreamDataCalls);
	connection->Tick(1);
	connection->Tick(2);
	ASSERT_EQUALS(1u, engine->writeStreamDataCalls);
	ASSERT_TRUE(acceptor.accepted == nullptr);

	const auto matchingProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(matchingProof.begin(), matchingProof.end());
	connection->Tick(3);
	ASSERT_TRUE(!connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_EQUALS(1u, engine->writeStreamDataCalls);
	acceptor.accepted.reset();
}

TEST(QuicNgtcp2Adapter, OutboundMatchingProofIsAccepted)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	auto connection = factory.CreateOutbound(kPeer, 4672, kTestPeerIdentity, 0);
	ASSERT_TRUE(connection != nullptr);
	const auto matchingProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(matchingProof.begin(), matchingProof.end());
	engine->hasOpenStream = true;
	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_TRUE(!connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted != nullptr);
	acceptor.accepted.reset();
}

TEST(QuicNgtcp2Adapter, OutboundMismatchingProofIsRejectedBeforeAcceptance)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	auto connection = factory.CreateOutbound(kPeer, 4672, kTestPeerIdentity, 0);
	ASSERT_TRUE(connection != nullptr);
	const auto mismatchingProof = QuicNatt::BuildEaqn1Proof(kTestIdentity, &kTestIdentity);
	engine->streamData.assign(mismatchingProof.begin(), mismatchingProof.end());
	engine->hasOpenStream = true;
	ASSERT_TRUE(connection->ProcessDatagram(Initial().data(), Initial().size(), 0));
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted == nullptr);
}

TEST(QuicNgtcp2Adapter, InitialMetadataIsCaptured)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	auto p = Initial();
	auto connection = CQuicNgtcp2Factory(Policy(s, c, v), sink, engine, kTestIdentity)
				  .CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);
	ASSERT_EQUALS(1u, engine->lastMetadata.version);
	ASSERT_EQUALS(kDcid, engine->lastMetadata.destinationCid);
	ASSERT_EQUALS(std::string("\x99", 1), engine->lastMetadata.sourceCid);
}

TEST(QuicNgtcp2Adapter, InitialAcceptanceFollowsRfc9000)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	auto accepts = [&](const std::vector<uint8_t> &p, const std::string &dcid) {
		return factory.CreateInbound(p.data(), p.size(), kPeer, 2, dcid, 0) != nullptr;
	};

	ASSERT_TRUE(!accepts(Initial(kDcid, "\x99", "", 1199), kDcid));
	ASSERT_TRUE(accepts(Initial(kDcid, "\x99", "", 1200), kDcid));

	auto p = Initial();
	p[0] = 0x40;
	ASSERT_TRUE(!accepts(p, kDcid));
	p = Initial();
	p[0] = 0x80;
	ASSERT_TRUE(!accepts(p, kDcid));
	p = Initial();
	p[0] = 0xd0;
	ASSERT_TRUE(!accepts(p, kDcid));
	p = Initial();
	p[0] = 0xe0;
	ASSERT_TRUE(!accepts(p, kDcid));
	p = Initial();
	p[4] = 2;
	ASSERT_TRUE(!accepts(p, kDcid));

	ASSERT_TRUE(!accepts(Initial("DDDDDDD"), "DDDDDDD"));
	ASSERT_TRUE(!accepts(Initial(""), ""));
	ASSERT_TRUE(accepts(Initial("DDDDDDD", "\x99", "retry-token"), "DDDDDDD"));
	ASSERT_TRUE(accepts(Initial(kDcid, ""), kDcid));
	ASSERT_EQUALS(std::string(), engine->lastMetadata.sourceCid);

	ASSERT_TRUE(!accepts(Initial(std::string(21, 'd')), std::string(21, 'd')));
	ASSERT_TRUE(!accepts(Initial(kDcid, std::string(21, 's')), kDcid));
	ASSERT_TRUE(accepts(Initial(std::string(20, 'd'), std::string(20, 's')), std::string(20, 'd')));
	ASSERT_EQUALS(4u, engine->created);
}

TEST(QuicNgtcp2Adapter, MalformedInitialAndEngineCreationFailureFailClosed)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);

	p[4] = 2;
	ASSERT_TRUE(!factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0));
	p = Initial();
	ASSERT_TRUE(!factory.CreateInbound(p.data(), p.size(), kPeer, 2, "", 0));
	ASSERT_TRUE(!factory.CreateInbound(p.data(), p.size(), kPeer, 2, "CCCCCCCC", 0));
	ASSERT_TRUE(!factory.CreateInbound(p.data(), p.size(), kPeer, 2, std::string(21, 'x'), 0));
	ASSERT_TRUE(!factory.CreateInbound(nullptr, p.size(), kPeer, 2, kDcid, 0));
	ASSERT_EQUALS(0u, engine->created);

	engine->create = false;
	ASSERT_TRUE(!factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0));
	ASSERT_EQUALS(1u, engine->created);
}

TEST(QuicNgtcp2Adapter, OwnsEngineAndFlushesOutput)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	{
		auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
		ASSERT_TRUE(connection != nullptr);
		ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 0));
		ASSERT_EQUALS(1u, engine->reads);
		ASSERT_EQUALS(1u, sink->sent.size());
		ASSERT_EQUALS(9u, sink->sent[0]);
		ASSERT_TRUE(engine->lastAddress == kPeer);
		ASSERT_EQUALS(2u, engine->lastPort);
		connection->Close();
		connection->Close();
		ASSERT_EQUALS(1u, engine->destroyed);
		ASSERT_TRUE(!connection->ProcessDatagram(p.data(), p.size(), 0));
	}
	ASSERT_EQUALS(1u, engine->destroyed);
}

TEST(QuicNgtcp2Adapter, ReadFailureCloses)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	engine->read = false;
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(!connection->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, engine->destroyed);
	ASSERT_TRUE(!connection->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_EQUALS(1u, engine->destroyed);
}

TEST(QuicNgtcp2Adapter, FlushFailureCloses)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	engine->flush = false;
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(!connection->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, engine->destroyed);
	ASSERT_TRUE(sink->sent.empty());
}

TEST(QuicNgtcp2Adapter, ProductionEngineCreatesConnection)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);
}

TEST(QuicNgtcp2Adapter, ProductionEngineOwnsIssuedScid)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);
	const std::string issuedCid = connection->GetIssuedConnectionId();
	ASSERT_TRUE(!issuedCid.empty());
	ASSERT_TRUE(connection->OwnsConnectionId(issuedCid));
}

TEST(QuicNgtcp2Adapter, ProductionEngineOwnsNoConnectionIdAfterClose)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);
	const std::string issuedCid = connection->GetIssuedConnectionId();
	connection->Close();
	ASSERT_TRUE(!connection->OwnsConnectionId(issuedCid));
}

TEST(QuicNgtcp2Adapter, ProductionEngineTickServicesRealExpiryTimersWithoutCrashing)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);

	// Nothing is due immediately after creation; ngtcp2's own PTO/loss-detection timer should
	// still be armed well before an incomplete handshake would ever be abandoned.
	connection->Tick(0);
	ASSERT_TRUE(!connection->IsClosed());
}

// Without a handshake timeout, handle_expiry() never ends a connection stuck at Initial, so
// spoofed Initials could occupy admission slots permanently. Proves CreateServer() actually
// configures one.
TEST(QuicNgtcp2Adapter, ProductionEngineTimesOutAHandshakeThatNeverCompletes)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);

	// Still well within the timeout: the handshake stalling this long is not itself the bug
	// under test, only that the slot it occupies is not held forever.
	connection->Tick(5000);
	ASSERT_TRUE(!connection->IsClosed());

	connection->Tick(11000);
	ASSERT_TRUE(connection->IsClosed());
}

TEST(QuicNgtcp2Adapter, ProductionEngineFailsClosedWithoutCredentials)
{
	CQuicInitialMetadata metadata;
	metadata.version = NGTCP2_PROTO_VER_V1;
	metadata.destinationCid = kDcid;
	metadata.sourceCid = std::string("\x99", 1);
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicTlsPolicy policy{};
	auto handle = engine->CreateServer(policy, kPeer, 2, metadata, 0);
	ASSERT_TRUE(handle == nullptr);
}

TEST(QuicNgtcp2Adapter, ProductionEngineFailsClosedWithNonGnuTlsCredentials)
{
	Session s;
	Credentials c; // not GnuTLS-backed
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection == nullptr);
}

TEST(QuicNgtcp2Adapter, ProductionEngineAdvertisesTheSocketTransportReadWindow)
{
	CQuicInitialMetadata metadata;
	metadata.version = NGTCP2_PROTO_VER_V1;
	metadata.destinationCid = kDcid;
	metadata.sourceCid = std::string("\x99", 1);
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicEphemeralCredentials credentials;
	CQuicTlsPolicy policy{};
	policy.credentials = &credentials;
	auto handle = engine->CreateServer(policy, kPeer, 2, metadata, 0);
	ASSERT_TRUE(handle != nullptr);
	ASSERT_EQUALS(static_cast<uint64_t>(CQuicSocketTransport::kReadWindow),
		engine->GetAdvertisedReadWindow(handle));
	engine->Destroy(handle);
}

TEST(QuicNgtcp2Adapter, ProductionEngineReadRejectsAnUnencryptedInitial)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	auto p = Initial();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);
	// Initial() is structurally valid enough for ngtcp2_accept()'s admission check, but carries
	// no real CRYPTO frame or AEAD protection -- a genuine handshake needs an actual TLS 1.3
	// ClientHello, which this codebase has no client implementation to produce. The real engine
	// must reject it through ngtcp2_conn_read_pkt() rather than crash; this is what ASan
	// verifies, not just the boolean result.
	ASSERT_TRUE(!connection->ProcessDatagram(p.data(), p.size(), 0));
}

TEST(QuicNgtcp2Adapter, ProductionEngineIssuesDistinctScidsPerConnection)
{
	Session s;
	CQuicEphemeralCredentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = CreateProductionQuicNgtcp2Engine();
	CQuicNgtcp2Factory factory(ProductionPolicy(s, c, v), sink, engine, kTestIdentity);

	auto p1 = Initial(kDcid, "\x01");
	auto connection1 = factory.CreateInbound(p1.data(), p1.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection1 != nullptr);

	const std::string kOtherDcid = "CCCCCCCC";
	auto p2 = Initial(kOtherDcid, "\x02");
	auto connection2 = factory.CreateInbound(p2.data(), p2.size(), kPeer, 2, kOtherDcid, 0);
	ASSERT_TRUE(connection2 != nullptr);

	const std::string cid1 = connection1->GetIssuedConnectionId();
	const std::string cid2 = connection2->GetIssuedConnectionId();
	ASSERT_TRUE(!cid1.empty());
	ASSERT_TRUE(!cid2.empty());
	ASSERT_TRUE(cid1 != cid2);
	ASSERT_TRUE(!connection1->OwnsConnectionId(cid2));
	ASSERT_TRUE(!connection2->OwnsConnectionId(cid1));
}

TEST(QuicNgtcp2Adapter, IssuedConnectionIdsComeFromEngineUntilClosed)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	engine->issuedCid = "SSSSSSSS";
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);
	ASSERT_TRUE(connection->OwnsConnectionId("SSSSSSSS"));
	ASSERT_TRUE(!connection->OwnsConnectionId(kDcid));
	connection->Close();
	ASSERT_TRUE(!connection->OwnsConnectionId("SSSSSSSS"));
}

// A deferred (0-byte) write of our EAQN1 proof, e.g. gated by ngtcp2 pacing at a realistic RTT,
// must be retried rather than close the connection, and the hand-off completes once it goes out.
TEST(QuicNgtcp2Adapter, ZeroByteProofWriteIsRetriedNotClosed)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	auto p = Initial();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);

	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection != nullptr);

	// nullptr target: this connection has no prior rendezvous context, same as every real
	// inbound connection (QuicNgtcp2Adapter.cpp's TryExchangeEaqn1Proof() comment).
	const auto peerProof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, nullptr);
	engine->streamData.assign(peerProof.begin(), peerProof.end());
	engine->hasOpenStream = true;
	// The first two attempts to write our own proof are deferred (pacing/congestion/flow
	// control -- indistinguishable by this contract); the third succeeds.
	engine->blockedWriteCount = 2;

	ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(!connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted == nullptr);
	ASSERT_EQUALS(1u, engine->writeStreamDataCalls);

	connection->Tick(1);
	ASSERT_TRUE(!connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted == nullptr);
	ASSERT_EQUALS(2u, engine->writeStreamDataCalls);

	// Third attempt: blockedWriteCount has run out, the write finally goes through in full, and
	// the stream -- already validated on the peer's side two ticks ago -- is offered right away.
	connection->Tick(2);
	ASSERT_TRUE(!connection->IsClosed());
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_EQUALS(3u, engine->writeStreamDataCalls);

	// QuicSocketTransport.h's own documented contract: the caller must detach the transport
	// (AttachTransport(handle, nullptr)) before destroying it, not after the connection whose
	// handle it holds is already gone -- CQuicSocketTransport::Close() reaches back into
	// m_operations (this connection) to send a graceful FIN, which would otherwise run on a
	// dangling reference once connection's own destructor has already run.
	acceptor.accepted.reset();
}

namespace
{
//! An inbound connection whose stream is open and whose peer proof is already buffered.
std::unique_ptr<IQuicConnection> InboundWithProof(CQuicNgtcp2Factory &factory, Engine &engine)
{
	const auto p = Initial();
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	engine.hasOpenStream = true;
	const auto proof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine.streamData.assign(proof.begin(), proof.end());
	return connection;
}
} // namespace

TEST(QuicNgtcp2Adapter, ARefusedInboundStreamClosesTheConnection)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	RefusingAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	auto connection = InboundWithProof(factory, *engine);
	ASSERT_TRUE(connection != nullptr);

	const auto p = Initial();
	connection->ProcessDatagram(p.data(), p.size(), 0);
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, acceptor.offers);
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
	connection->Tick(1);
	ASSERT_EQUALS(1u, acceptor.offers);
}

TEST(QuicNgtcp2Adapter, AnInboundStreamIsMarkedInboundAndADialledOneIsNot)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	const auto p = Initial();

	auto inbound = InboundWithProof(factory, *engine);
	ASSERT_TRUE(inbound->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_TRUE(acceptor.accepted->IsInbound());
	ASSERT_FALSE(acceptor.accepted->IsUtp());
	acceptor.accepted.reset();

	engine->hasOpenStream = false;
	auto outbound = factory.CreateOutbound(kPeer, 4672, kTestPeerIdentity, 0);
	const auto proof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(proof.begin(), proof.end());
	engine->hasOpenStream = true;
	ASSERT_TRUE(outbound->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_FALSE(acceptor.accepted->IsInbound());
	acceptor.accepted.reset();
}

// An accepted stream gets no connect event, only the writable one. With a connect event, a peer
// hello read before that event was answered and then followed by our own hello, and the peer's
// next packet was refused as sent before the handshake finished.
TEST(QuicNgtcp2Adapter, AnAcceptedStreamGetsNoConnectEvent)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	struct CountingEvents : IStreamTransportEvents
	{
		unsigned connected = 0;
		unsigned writable = 0;
		void OnStreamConnected() override { ++connected; }
		void OnStreamReadable() override {}
		void OnStreamWritable() override { ++writable; }
		void OnStreamLost() override {}
		void OnFlushRequested() override {}
	} events;
	struct ListeningAcceptor : IQuicStreamAcceptor
	{
		IStreamTransportEvents *events = nullptr;
		std::unique_ptr<IStreamTransport> accepted;
		bool AcceptStream(std::unique_ptr<IStreamTransport> &transport,
			const CNetworkAddress &,
			uint16_t) override
		{
			transport->SetEvents(events);
			accepted = std::move(transport);
			return true;
		}
	} acceptor;
	acceptor.events = &events;
	factory.SetAcceptor(&acceptor);
	const auto p = Initial();

	auto inbound = InboundWithProof(factory, *engine);
	ASSERT_TRUE(inbound->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_TRUE(acceptor.accepted->IsConnected());
	ASSERT_EQUALS(0u, events.connected);
	ASSERT_EQUALS(1u, events.writable);
	acceptor.accepted->SetEvents(nullptr);
	acceptor.accepted.reset();
}

// An accept and a dial in one factory, on the same peer endpoint: our dial is in flight when the
// peer's Initial arrives. The fake Engine keeps one stream buffer for both connections, so they
// are driven one after the other. Which of the two streams survives is decided later, in
// CClientList::AttachToAlreadyKnown(), not here.
TEST(QuicNgtcp2Adapter, AnAcceptAndADialCoexistAndTheAcceptedStreamStaysConnected)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	std::unique_ptr<IStreamTransport> handedOff;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		[&](CUpDownClient *, std::unique_ptr<IStreamTransport> transport) {
			handedOff = std::move(transport);
			return static_cast<CQuicSocketTransport *>(handedOff.get());
		});
	struct ListeningAcceptor : IQuicStreamAcceptor
	{
		std::unique_ptr<IStreamTransport> accepted;
		bool AcceptStream(std::unique_ptr<IStreamTransport> &transport,
			const CNetworkAddress &,
			uint16_t) override
		{
			accepted = std::move(transport);
			return true;
		}
	} acceptor;
	factory.SetAcceptor(&acceptor);
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));

	auto outbound = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(outbound != nullptr);
	const auto p = Initial();
	auto inbound = factory.CreateInbound(p.data(), p.size(), kPeer, 4672, kDcid, 0);
	ASSERT_TRUE(inbound != nullptr);
	// Both connections live in one factory: neither is lost while the other is driven.
	ASSERT_TRUE(!outbound->IsClosed());
	ASSERT_TRUE(!inbound->IsClosed());

	// The peer's proof, buffered for whichever connection is driven first.
	engine->hasOpenStream = true;
	const auto proof = QuicNatt::BuildEaqn1Proof(kTestPeerIdentity, &kTestIdentity);
	engine->streamData.assign(proof.begin(), proof.end());
	ASSERT_TRUE(inbound->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// The dial's proof: its handoff leaves the accepted transport open and connected, which is
	// what ReplaceSocket()'s guard reads.
	engine->streamData.assign(proof.begin(), proof.end());
	ASSERT_TRUE(outbound->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(handedOff != nullptr);
	ASSERT_TRUE(acceptor.accepted != nullptr);
	ASSERT_TRUE(acceptor.accepted->IsOk());
	ASSERT_TRUE(acceptor.accepted->IsConnected());
	ASSERT_TRUE(!outbound->IsClosed());
	ASSERT_TRUE(!inbound->IsClosed());

	// Detach the accepted transport before its connection goes away, per QuicSocketTransport.h's
	// contract, then release the dial's owner reference.
	acceptor.accepted->SetEvents(nullptr);
	acceptor.accepted.reset();
	QuicClientRefTestForget(owner);
}

TEST(QuicNgtcp2Adapter, AStreamEndedBeforeTheHandoffReportsTheDialAsFailed)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	unsigned failures = 0;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		nullptr,
		[&](CUpDownClient *, const std::array<uint8_t, 16> &) { ++failures; });
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	ASSERT_TRUE(connection != nullptr);
	engine->streamEnded = true;

	const auto p = Initial();
	ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 0));
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, failures);
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
	QuicClientRefTestForget(owner);
}

TEST(QuicNgtcp2Adapter, AReopenedReadWindowIsFlushedOnTheNextTick)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	const auto p = Initial();
	auto connection = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 0));
	engine->flushes = 0;

	connection->Tick(1);
	ASSERT_EQUALS(0u, engine->flushes);
	connection->ExtendStreamReadWindow(100);
	connection->Tick(2);
	ASSERT_EQUALS(1u, engine->flushes);
	connection->Tick(3);
	ASSERT_EQUALS(1u, engine->flushes);
}

TEST(QuicNgtcp2Adapter, CloseTellsThePeerButShutdownAndDestructionDoNot)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	const auto p = Initial();

	auto closed = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	closed->Close();
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
	ASSERT_EQUALS(1u, engine->destroyed);

	auto shutDown = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	shutDown->CloseForShutdown();
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
	ASSERT_EQUALS(2u, engine->destroyed);

	auto destroyed = factory.CreateInbound(p.data(), p.size(), kPeer, 2, kDcid, 0);
	destroyed.reset();
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
	ASSERT_EQUALS(3u, engine->destroyed);
}

// Peer PINGs keep the idle timer alive, so only these deadlines free the slot.
TEST(QuicNgtcp2Adapter, ADialWithNoProvenStreamIsClosedAtTheDeadlineAndFails)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	unsigned failures = 0;
	CQuicNgtcp2Factory factory(Policy(s, c, v),
		sink,
		engine,
		kTestIdentity,
		nullptr,
		nullptr,
		[&](CUpDownClient *, const std::array<uint8_t, 16> &) { ++failures; });
	auto *owner = reinterpret_cast<CUpDownClient *>(static_cast<uintptr_t>(1));
	auto connection = factory.CreateOutboundForClient(kPeer, 4672, kTestPeerIdentity, 0, owner);
	const auto p = Initial();
	ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 1000));

	connection->Tick(1000 + 19999);
	ASSERT_FALSE(connection->IsClosed());
	connection->Tick(1000 + 20000);
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
	ASSERT_EQUALS(1u, failures);
	QuicClientRefTestForget(owner);
}

TEST(QuicNgtcp2Adapter, AClosedStreamFreesItsConnectionAfterTheLinger)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	auto connection = InboundWithProof(factory, *engine);
	const auto p = Initial();
	ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 1000));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// Open past the offer deadline: the stream was proven in time.
	connection->Tick(30000);
	ASSERT_FALSE(connection->IsClosed());
	acceptor.accepted.reset();
	ASSERT_EQUALS(1u, engine->closeStreamGracefullyCalls);
	connection->Tick(30000 + 9999);
	ASSERT_FALSE(connection->IsClosed());
	connection->Tick(30000 + 10000);
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
}

// eMuleAI never answers our FIN: once the peer has acknowledged all we sent, nothing is left to
// wait for.
TEST(QuicNgtcp2Adapter, AClosedStreamEndsItsConnectionOnceThePeerAcknowledgesAllWeSent)
{
	Session s;
	Credentials c;
	Verifier v;
	auto sink = std::make_shared<Sink>();
	auto engine = std::make_shared<Engine>();
	CQuicNgtcp2Factory factory(Policy(s, c, v), sink, engine, kTestIdentity);
	StubAcceptor acceptor;
	factory.SetAcceptor(&acceptor);
	auto connection = InboundWithProof(factory, *engine);
	const auto p = Initial();
	ASSERT_TRUE(connection->ProcessDatagram(p.data(), p.size(), 1000));
	ASSERT_TRUE(acceptor.accepted != nullptr);

	// Everything acknowledged while the stream is still ours to write on: the session goes on.
	engine->sendAcked = true;
	connection->Tick(30000);
	ASSERT_FALSE(connection->IsClosed());

	acceptor.accepted.reset();
	ASSERT_EQUALS(1u, engine->closeStreamGracefullyCalls);
	connection->Tick(30001);
	ASSERT_TRUE(connection->IsClosed());
	ASSERT_EQUALS(1u, engine->endConnectionCalls);
}
