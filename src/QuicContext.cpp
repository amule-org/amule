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

#include "QuicContext.h"

#include "PeerAddressing.h"

#include <algorithm>
#include <iterator>

CQuicContext::~CQuicContext()
{
	for (auto &entry : m_connections) {
		entry.second->CloseForShutdown();
	}
}

bool CQuicContext::ClassifyInitial(const uint8_t *payload, size_t length, std::string &key)
{
	// Only routing: CreateInbound() applies the full RFC 9000 acceptance rules.
	if (!payload || length < kMinInitialDatagram || (payload[0] & 0xC0) != 0xC0 ||
		(payload[0] & 0x30) != 0 || (payload[1] | payload[2] | payload[3] | payload[4]) == 0) {
		return false;
	}
	const size_t cidLength = payload[5];
	if (cidLength == 0 || cidLength > 20 || length < 6 + cidLength) {
		return false;
	}
	key.assign(reinterpret_cast<const char *>(payload + 6), cidLength);
	return true;
}

CQuicContext::ConnectionMap::iterator CQuicContext::FindSoleEndpointConnection(
	const CNetworkAddress &address, uint16_t port)
{
	auto first = m_connections.lower_bound(SConnectionKey{ address, port, std::string() });
	if (first == m_connections.end() || first->first.address != address || first->first.port != port) {
		return m_connections.end();
	}
	auto next = std::next(first);
	if (next != m_connections.end() && next->first.address == address && next->first.port == port) {
		return m_connections.end();
	}
	return first;
}

CQuicContext::ConnectionMap::iterator CQuicContext::FindInitialConnection(
	const CNetworkAddress &address, uint16_t port, const std::string &cid)
{
	auto exact = m_connections.find(SConnectionKey{ address, port, cid });
	if (exact != m_connections.end()) {
		return exact;
	}
	for (auto entry = m_connections.lower_bound(SConnectionKey{ address, port, std::string() });
		entry != m_connections.end() && entry->first.address == address && entry->first.port == port;
		++entry) {
		if (entry->second->OwnsConnectionId(cid)) {
			return entry;
		}
	}
	return m_connections.end();
}

CQuicContext::ConnectionMap::iterator CQuicContext::FindNonInitialConnection(
	const CNetworkAddress &address, uint16_t port, const uint8_t *payload, size_t length)
{
	if (length < 1) {
		return FindSoleEndpointConnection(address, port);
	}
	// "Non-Initial" is not only a short header (1-RTT, the common case once the handshake is
	// done): a Handshake packet is a long header too, and a long header's CID lives at a
	// different offset, with an explicit length byte (RFC 9000 section 17.2) -- unlike a short
	// header's, which has no self-describing length at all (section 17.3.1): only the receiver
	// that chose it knows how many bytes it is. Reading a long header at the short header's
	// offset would read into the version field instead, never matching anything.
	const bool longHeader = (payload[0] & 0x80) != 0;
	size_t cidOffset = 1;
	size_t longHeaderCidLength = 0;
	if (longHeader) {
		if (length < 6) {
			return FindSoleEndpointConnection(address, port);
		}
		longHeaderCidLength = payload[5];
		cidOffset = 6;
		if (length < cidOffset + longHeaderCidLength) {
			return FindSoleEndpointConnection(address, port);
		}
	}
	// CID routing is only possible for a connection whose own issued CID this context can
	// actually see.
	for (auto entry = m_connections.lower_bound(SConnectionKey{ address, port, std::string() });
		entry != m_connections.end() && entry->first.address == address && entry->first.port == port;
		++entry) {
		const std::string issuedCid = entry->second->GetIssuedConnectionId();
		if (issuedCid.empty()) {
			continue;
		}
		if (longHeader) {
			if (longHeaderCidLength != issuedCid.size()) {
				continue;
			}
		} else if (length < cidOffset + issuedCid.size()) {
			continue;
		}
		const std::string candidate(
			reinterpret_cast<const char *>(payload + cidOffset), issuedCid.size());
		if (entry->second->OwnsConnectionId(candidate)) {
			return entry;
		}
	}
	// No connection at this endpoint discloses a usable CID. ProcessDatagram() falls back to
	// the endpoint, unambiguous only when exactly one connection is there, once no connection
	// on another port of this IP claims the CID.
	return m_connections.end();
}

bool CQuicContext::ProcessAtEndpoint(
	ConnectionMap::iterator entry, const uint8_t *payload, size_t length, uint64_t nowMs)
{
	const bool accepted = entry->second->ProcessDatagram(payload, length, nowMs);
	if (!accepted || entry->second->IsClosed()) {
		entry->second->Close();
		m_connections.erase(entry);
	} else if (entry->second->LastReadProof() != EQuicReadProof::None) {
		entry->second.heardMs = nowMs;
	}
	return accepted;
}

CQuicContext::ConnectionMap::iterator CQuicContext::FindMovedPeerConnection(
	const CNetworkAddress &address, uint16_t port, const uint8_t *payload, size_t length)
{
	// A short header only: a connection moves once its handshake is done. Its destination
	// connection ID follows the first byte, as long as the one this connection issued.
	if (length < 2 || (payload[0] & 0x80) != 0) {
		return m_connections.end();
	}
	for (auto entry = m_connections.lower_bound(SConnectionKey{ address, 0, std::string() });
		entry != m_connections.end() && entry->first.address == address;
		++entry) {
		if (entry->first.port == port) {
			continue;
		}
		const std::string issuedCid = entry->second->GetIssuedConnectionId();
		if (issuedCid.empty() || length < 1 + issuedCid.size()) {
			continue;
		}
		const std::string candidate(reinterpret_cast<const char *>(payload + 1), issuedCid.size());
		if (entry->second->OwnsConnectionId(candidate)) {
			return entry;
		}
	}
	return m_connections.end();
}

bool CQuicContext::ProcessForMovedPeer(ConnectionMap::iterator entry,
	const uint8_t *payload,
	size_t length,
	const CNetworkAddress &address,
	uint16_t port,
	uint64_t nowMs)
{
	const uint64_t oldPortHeardMs = entry->second.heardMs;
	// Read, move, then send: the reply to this datagram, and whatever data it releases, must go to
	// the port the peer moved to, with its key, not to the mapping its NAT dropped.
	const bool read = entry->second->ReadDatagram(payload, length, nowMs);
	if (!read || entry->second->IsClosed()) {
		entry->second->Close();
		m_connections.erase(entry);
		return read;
	}
	SQuicMoveFacts facts;
	facts.proof = entry->second->LastReadProof();
	facts.sinceOldPortHeardMs = nowMs > oldPortHeardMs ? nowMs - oldPortHeardMs : 0;
	const auto connectionKey = reinterpret_cast<std::uintptr_t>(entry->second.connection.get());
	if (DecideQuicMove(facts) == EQuicMove::Move && m_moveLimiter.TryAdmit(connectionKey, nowMs)) {
		const uint16_t oldPort = entry->first.port;
		auto node = m_connections.extract(entry);
		node.key().port = port;
		node.mapped().heardMs = nowMs;
		node.mapped()->MoveTo(address, port);
		entry = m_connections.insert(std::move(node)).position;
		if (m_moveObserver) {
			m_moveObserver(address, oldPort, port, facts.proof);
		}
	}
	const bool completed = entry->second->CompleteDatagram(nowMs);
	if (!completed || entry->second->IsClosed()) {
		entry->second->Close();
		m_connections.erase(entry);
	}
	return completed;
}

void CQuicContext::EraseClosedConnections()
{
	for (auto entry = m_connections.begin(); entry != m_connections.end();) {
		if (entry->second->IsClosed()) {
			entry = m_connections.erase(entry);
		} else {
			++entry;
		}
	}
}

bool CQuicContext::IsTableFull()
{
	EraseClosedConnections();
	return m_connections.size() >= kMaxConnections;
}

bool CQuicContext::HasRoomFor(const CNetworkAddress &address)
{
	if (IsTableFull()) {
		return false;
	}
	const CNetworkAddress scope = PeerAddressing::RateLimitScope(address);
	size_t inScope = 0;
	for (const auto &entry : m_connections) {
		if (PeerAddressing::RateLimitScope(entry.first.address) == scope &&
			++inScope >= kMaxConnectionsPerScope) {
			return false;
		}
	}
	return true;
}

bool CQuicContext::Dial(const CNetworkAddress &address,
	uint16_t port,
	const std::array<uint8_t, 16> &expectedPeerIdentity,
	uint64_t nowMs,
	CUpDownClient *owner)
{
	if (port == 0 || m_factory == nullptr) {
		return false;
	}
	if (IsTableFull()) {
		return false;
	}
	// Creating the connection sends its Initial.
	if (m_dialObserver) {
		m_dialObserver(address, port, expectedPeerIdentity, nowMs);
	}
	std::unique_ptr<IQuicConnection> connection =
		m_factory->CreateOutboundForClient(address, port, expectedPeerIdentity, nowMs, owner);
	if (!connection || connection->IsClosed()) {
		return false;
	}
	const std::string cid = connection->GetIssuedConnectionId();
	const auto inserted = m_connections.emplace(
		SConnectionKey{ address, port, cid }, SConnectionEntry(std::move(connection), nowMs));
	return inserted.second;
}

bool CQuicContext::HasDialFor(const CUpDownClient *owner) const
{
	return std::any_of(m_connections.begin(), m_connections.end(), [owner](const auto &entry) {
		return !entry.second->IsClosed() && entry.second->IsDialFor(owner);
	});
}

bool CQuicContext::ProcessDatagram(
	const uint8_t *payload, size_t length, const CNetworkAddress &address, uint16_t port, uint64_t nowMs)
{
	if (!payload || length == 0) {
		return false;
	}

	std::string cid;
	const bool initial = ClassifyInitial(payload, length, cid);
	auto existing = initial ? FindInitialConnection(address, port, cid)
				: FindNonInitialConnection(address, port, payload, length);
	if (existing != m_connections.end()) {
		return ProcessAtEndpoint(existing, payload, length, nowMs);
	}
	if (!initial) {
		const auto moved = FindMovedPeerConnection(address, port, payload, length);
		if (moved != m_connections.end()) {
			return ProcessForMovedPeer(moved, payload, length, address, port, nowMs);
		}
		existing = FindSoleEndpointConnection(address, port);
		if (existing != m_connections.end()) {
			return ProcessAtEndpoint(existing, payload, length, nowMs);
		}
		return false;
	}
	if (!m_factory || (m_inboundGate && !m_inboundGate(address, port))) {
		return false;
	}
	// Room first: a Retry is wasted if the Initial with its token is then refused.
	if (!HasRoomFor(address)) {
		return false;
	}
	switch (m_factory->ValidateInitialAddress(payload, length, address, port, nowMs)) {
	case EQuicInitialAddress::Proven:
		break;
	case EQuicInitialAddress::Answered:
		return true;
	case EQuicInitialAddress::Refused:
		return false;
	}
	// Counted before CreateInbound(): refused attempts must cost the sender as much as accepted ones.
	if (!m_newConnectionLimiter.Admit(address, nowMs)) {
		return false;
	}
	std::unique_ptr<IQuicConnection> connection =
		m_factory->CreateInbound(payload, length, address, port, cid, nowMs);
	if (!connection) {
		return false;
	}
	const bool accepted = connection->ProcessDatagram(payload, length, nowMs);
	if (!accepted || connection->IsClosed()) {
		connection->Close();
		return accepted;
	}
	m_connections.emplace(
		SConnectionKey{ address, port, cid }, SConnectionEntry(std::move(connection), nowMs));
	return true;
}

void CQuicContext::Tick(uint64_t nowMs)
{
	for (auto &entry : m_connections) {
		entry.second->Tick(nowMs);
	}
	EraseClosedConnections();
}

uint64_t CQuicContext::NextExpiryMs() const
{
	uint64_t earliest = UINT64_MAX;
	for (const auto &entry : m_connections) {
		if (!entry.second->IsClosed()) {
			earliest = std::min(earliest, entry.second->NextExpiryMs());
		}
	}
	return earliest;
}
