//
// Pure bounded ledger for confirmed eMuleAI EAQC capability requests.
//
#ifndef QUIC_CAPS_REQUEST_LEDGER_H
#define QUIC_CAPS_REQUEST_LEDGER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>

#include "PeerAddressing.h" // Needed for PeerIp, the endpoint key

struct QuicCapsRequestRecord
{
	std::array<uint8_t, 16> peer;
	PeerAddressing::PeerIp ip;
	uint16_t udpPort;
	std::array<uint8_t, 16> fileHash;
	uint64_t expiresAt;
};

class CQuicCapsRequestLedger
{
public:
	explicit CQuicCapsRequestLedger(std::size_t maximum)
	: m_maximum(maximum)
	{
	}

	// Records one request. The oldest record is evicted when the bound is full.
	// A request with the same peer and endpoint identity is not recorded twice;
	// the file hash is retained for wire bookkeeping but is informational on ACK.
	bool Add(const std::array<uint8_t, 16> &peer,
		const PeerAddressing::PeerIp &ip,
		uint16_t udpPort,
		const std::array<uint8_t, 16> &fileHash,
		uint64_t nowMs)
	{
		if (m_maximum == 0 || peer == std::array<uint8_t, 16>{} || !ip.IsUsable() || udpPort == 0)
			return false;
		Expire(nowMs);
		if (Find(peer, ip, udpPort) != m_records.end())
			return false;
		if (m_records.size() == m_maximum)
			m_records.pop_front();
		m_records.push_back({ peer, ip, udpPort, fileHash, Expiration(nowMs) });
		return true;
	}

	// Matches and removes exactly one unexpired request.
	bool Consume(const std::array<uint8_t, 16> &peer,
		const PeerAddressing::PeerIp &ip,
		uint16_t udpPort,
		const std::array<uint8_t, 16> & /*fileHash*/,
		uint64_t nowMs)
	{
		auto found = Find(peer, ip, udpPort);
		if (found == m_records.end() || nowMs >= found->expiresAt)
			return false;
		m_records.erase(found);
		return true;
	}

	void Expire(uint64_t nowMs)
	{
		for (auto it = m_records.begin(); it != m_records.end();) {
			if (nowMs >= it->expiresAt)
				it = m_records.erase(it);
			else
				++it;
		}
	}

	std::size_t Size(uint64_t nowMs)
	{
		Expire(nowMs);
		return m_records.size();
	}

private:
	using Iterator = std::deque<QuicCapsRequestRecord>::iterator;

	Iterator Find(const std::array<uint8_t, 16> &peer, const PeerAddressing::PeerIp &ip, uint16_t udpPort)
	{
		for (auto it = m_records.begin(); it != m_records.end(); ++it)
			if (it->peer == peer && it->ip == ip && it->udpPort == udpPort)
				return it;
		return m_records.end();
	}

	static uint64_t Expiration(uint64_t nowMs)
	{
		return nowMs > UINT64_MAX - 30000 ? UINT64_MAX : nowMs + 30000;
	}

	std::size_t m_maximum;
	std::deque<QuicCapsRequestRecord> m_records;
};

#endif
