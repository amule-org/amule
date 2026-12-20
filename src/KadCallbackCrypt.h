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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

#ifndef KAD_CALLBACK_CRYPT_H
#define KAD_CALLBACK_CRYPT_H

// The requester's user hash and crypt options through a Kad buddy callback, so the target can dial
// it obfuscated. Wire layouts: docs/NAT_T_Protocol.md, "Obfuscated Kad buddy callbacks".

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace KadCallbackCrypt
{
using Hash = std::array<std::uint8_t, 16>;

struct CryptFields
{
	//! The crypt bits of a connect-options byte, as OP_CALLBACKREQUESTED carries them.
	std::uint8_t cryptOptions = 0;
	//! The raw 16-byte MD4 user hash, not in Kad's CUInt128 word order.
	Hash userHash{};
};

//! <BuddyID 16><FileHash 16><TCPPort 2>: the request every buddy reads.
constexpr std::size_t kLegacyRequestSize = 34;
//! Written zero: an installed eMuleAI buddy reads the 4 bytes after the legacy request as an IP
//! hint, and would read the crypt fields as one.
constexpr std::size_t kHintSlotSize = 4;
//! <CryptOptions 1><UserHash 16>.
constexpr std::size_t kCryptFieldsSize = 1 + 16;
constexpr std::size_t kExtendedRequestSize = kLegacyRequestSize + kHintSlotSize + kCryptFieldsSize;
//! <BuddyID 16><FileHash 16><RequesterIP 4><TCPPort 2>.
constexpr std::size_t kLegacyCallbackSize = 38;
constexpr std::size_t kExtendedCallbackSize = kLegacyCallbackSize + kCryptFieldsSize;
//! The forwarded tail of <type 1><length 1><value> elements after the crypt fields. A buddy drops a
//! longer one and still relays the crypt fields.
constexpr std::size_t kMaxTailSize = 256;

//! The zero-hash message, in OP_REASKCALLBACKUDP and OP_REASKCALLBACKTCP, that carries the same
//! fields through a buddy that forwards a reask as it reads it.
constexpr std::uint8_t OP_KADCALLBACK_CRYPT = 0xAD;
//! The zero file hash that marks a control message where a reask has its file hash.
constexpr std::size_t kZeroHashSize = 16;
//! <0xAD 1><UserHash 16><CryptOptions 1><FileHash 16><zero 4><TCPPort 2 LE>, in the rendezvous'
//! field order: eMuleAI's buddy reads bytes 66-71 of a zero-hash message as an IP and a port,
//! and ignores them when the IP is zero.
constexpr std::size_t kCryptReaskSize = 1 + 16 + 1 + 16 + 4 + 2;

//! How long the target keeps the fields a reask brought, for the OP_CALLBACK that follows.
constexpr std::uint64_t kReaskFieldsTtlMs = 10'000;
//! How long a target that requires obfuscation waits for the reask of a callback without them.
constexpr std::uint64_t kReaskWaitMs = 3'000;
constexpr std::size_t kMaxPending = 64;

//! The crypt fields of an OP_CALLBACK body. A body under kExtendedCallbackSize is a legacy one,
//! a partial extension included; a zero hash names nobody.
inline std::optional<CryptFields> ParseCallbackCrypt(const std::uint8_t *body, std::size_t size)
{
	if (body == nullptr || size < kExtendedCallbackSize) {
		return std::nullopt;
	}
	CryptFields fields;
	fields.cryptOptions = body[kLegacyCallbackSize];
	std::copy_n(body + kLegacyCallbackSize + 1, fields.userHash.size(), fields.userHash.begin());
	if (fields.userHash == Hash{}) {
		return std::nullopt;
	}
	return fields;
}

//! The requester's OP_REASKCALLBACKUDP body: <BuddyID 16><zero 16> and the 0xAD message.
//! @a buddyID is the stored form, as a plain reask through the buddy sends it.
inline std::vector<std::uint8_t> BuildCryptReask(
	const Hash &buddyID, const CryptFields &fields, const Hash &fileHash, std::uint16_t tcpPort)
{
	std::vector<std::uint8_t> body;
	body.reserve(buddyID.size() + kZeroHashSize + kCryptReaskSize);
	body.insert(body.end(), buddyID.begin(), buddyID.end());
	body.insert(body.end(), kZeroHashSize, 0);
	body.push_back(OP_KADCALLBACK_CRYPT);
	body.insert(body.end(), fields.userHash.begin(), fields.userHash.end());
	body.push_back(fields.cryptOptions);
	body.insert(body.end(), fileHash.begin(), fileHash.end());
	body.insert(body.end(), kHintSlotSize, 0);
	body.push_back(static_cast<std::uint8_t>(tcpPort & 0xFF));
	body.push_back(static_cast<std::uint8_t>(tcpPort >> 8));
	return body;
}

//! Whether a forwarded control message, from its zero file hash on, is a 0xAD one.
inline bool IsCryptReask(const std::uint8_t *control, std::size_t size)
{
	return control != nullptr && size > kZeroHashSize && control[kZeroHashSize] == OP_KADCALLBACK_CRYPT;
}

struct CryptReask
{
	CryptFields fields;
	Hash fileHash{};
	std::uint16_t tcpPort = 0;
};

//! A 0xAD message, from its zero file hash on. Bytes past it are the tail: version 1 defines no
//! element, and a target never reads one in place of a fixed field.
inline std::optional<CryptReask> ParseCryptReask(const std::uint8_t *control, std::size_t size)
{
	if (!IsCryptReask(control, size) || size < kZeroHashSize + kCryptReaskSize ||
		!std::all_of(control, control + kZeroHashSize, [](std::uint8_t byte) { return byte == 0; })) {
		return std::nullopt;
	}
	const std::uint8_t *message = control + kZeroHashSize + 1;
	CryptReask reask;
	std::copy_n(message, reask.fields.userHash.size(), reask.fields.userHash.begin());
	message += reask.fields.userHash.size();
	reask.fields.cryptOptions = *message++;
	std::copy_n(message, reask.fileHash.size(), reask.fileHash.begin());
	message += reask.fileHash.size() + kHintSlotSize;
	reask.tcpPort = static_cast<std::uint16_t>(message[0] | (message[1] << 8));
	if (reask.fields.userHash == Hash{} || reask.tcpPort == 0) {
		return std::nullopt;
	}
	return reask;
}

//! What the target does with an OP_CALLBACK.
enum class ECallbackDial
{
	//! Dial with the requester's hash and crypt options.
	WithHash,
	//! Dial as before: with the hash of a client we know at that endpoint, else with none.
	Plain,
	//! Hold the callback for the reask that may bring the fields.
	WaitForReask,
	//! No dial: we require obfuscation and nothing names the requester.
	None
};

struct CallbackDialFacts
{
	//! The fields came, in the OP_CALLBACK or from a reask.
	bool haveFields = false;
	//! We require obfuscation.
	bool weRequire = false;
	//! Our buddy relays the fields (bit 12): a callback without them means the requester sent none.
	bool buddyRelays = false;
	//! We know a client at that endpoint with a valid hash, and our crypt settings let us dial it:
	//! an older requester in our queue, for example. A plain answer dials it with that hash.
	bool knownClientDials = false;
};

inline ECallbackDial DecideCallbackDial(const CallbackDialFacts &facts)
{
	if (facts.haveFields) {
		return ECallbackDial::WithHash;
	}
	if (!facts.weRequire || facts.knownClientDials) {
		return ECallbackDial::Plain;
	}
	return facts.buddyRelays ? ECallbackDial::None : ECallbackDial::WaitForReask;
}

//! What a reask's arrival asks of the target.
enum class EReaskAction
{
	//! Keep the fields for the OP_CALLBACK that follows.
	Keep,
	//! A callback waits for them: dial it now, with the hash.
	DialWaiting,
	//! A callback was answered plain moments ago: dial again with the hash, unless it connected.
	DialAgain
};

//! The target's per-requester state, keyed by the requester's IPv4 (network order) and TCP port as
//! its buddy saw and relayed them.
class Pending
{
public:
	//! A reask brought the fields.
	EReaskAction NoteReask(
		std::uint32_t ip, std::uint16_t tcpPort, const CryptFields &fields, std::uint64_t now)
	{
		Evict(now);
		Entry &entry = Upsert(ip, tcpPort, now);
		entry.fields = fields;
		entry.fieldsAt = now;
		if (entry.waitingSince.has_value()) {
			entry.waitingSince.reset();
			return EReaskAction::DialWaiting;
		}
		if (entry.plainAt.has_value()) {
			entry.plainAt.reset();
			return EReaskAction::DialAgain;
		}
		return EReaskAction::Keep;
	}
	//! The fields a reask brought for an OP_CALLBACK from this requester, taken once.
	std::optional<CryptFields> TakeFields(std::uint32_t ip, std::uint16_t tcpPort, std::uint64_t now)
	{
		Evict(now);
		const auto match = Find(ip, tcpPort);
		if (match == m_entries.end() || !match->fields.has_value()) {
			return std::nullopt;
		}
		const CryptFields fields = *match->fields;
		match->fields.reset();
		return fields;
	}
	void Wait(std::uint32_t ip, std::uint16_t tcpPort, std::uint64_t now)
	{
		Evict(now);
		Upsert(ip, tcpPort, now).waitingSince = now;
	}
	void NotePlainAnswer(std::uint32_t ip, std::uint16_t tcpPort, std::uint64_t now)
	{
		Evict(now);
		Upsert(ip, tcpPort, now).plainAt = now;
	}
	std::size_t Size() const { return m_entries.size(); }

private:
	struct Entry
	{
		std::uint32_t ip = 0;
		std::uint16_t tcpPort = 0;
		std::uint64_t touchedAt = 0;
		std::optional<CryptFields> fields;
		std::uint64_t fieldsAt = 0;
		std::optional<std::uint64_t> waitingSince;
		std::optional<std::uint64_t> plainAt;
	};
	std::vector<Entry>::iterator Find(std::uint32_t ip, std::uint16_t tcpPort)
	{
		return std::find_if(m_entries.begin(), m_entries.end(), [ip, tcpPort](const Entry &entry) {
			return entry.ip == ip && entry.tcpPort == tcpPort;
		});
	}
	Entry &Upsert(std::uint32_t ip, std::uint16_t tcpPort, std::uint64_t now)
	{
		auto match = Find(ip, tcpPort);
		if (match == m_entries.end()) {
			if (m_entries.size() >= kMaxPending) {
				m_entries.erase(m_entries.begin());
			}
			Entry entry;
			entry.ip = ip;
			entry.tcpPort = tcpPort;
			m_entries.push_back(entry);
			match = m_entries.end() - 1;
		}
		match->touchedAt = now;
		return *match;
	}
	// A clock that moves backwards has expired nothing.
	static bool Expired(std::uint64_t since, std::uint64_t ttl, std::uint64_t now)
	{
		return now >= since && now - since >= ttl;
	}
	void Evict(std::uint64_t now)
	{
		for (Entry &entry : m_entries) {
			if (entry.fields.has_value() && Expired(entry.fieldsAt, kReaskFieldsTtlMs, now)) {
				entry.fields.reset();
			}
			if (entry.waitingSince.has_value() &&
				Expired(*entry.waitingSince, kReaskWaitMs, now)) {
				entry.waitingSince.reset();
			}
			if (entry.plainAt.has_value() && Expired(*entry.plainAt, kReaskFieldsTtlMs, now)) {
				entry.plainAt.reset();
			}
		}
		m_entries.erase(std::remove_if(m_entries.begin(),
					m_entries.end(),
					[](const Entry &entry) {
						return !entry.fields.has_value() &&
						       !entry.waitingSince.has_value() &&
						       !entry.plainAt.has_value();
					}),
			m_entries.end());
	}
	std::vector<Entry> m_entries;
};

//! The requester's 0xAD reasks, so the OP_FILENOTFOUND a target without the extension answers
//! with does not drop the source. Keyed by the target's IPv4 (network order), any port: the answer
//! leaves from the target's UDP socket, whose port its NAT may have changed.
class SentReasks
{
public:
	static constexpr std::uint64_t kAnswerWindowMs = 30'000;
	void Note(std::uint32_t targetIP, std::uint64_t now)
	{
		// No address: a source behind a buddy has GetIP() 0 until its hello.
		if (targetIP == 0) {
			return;
		}
		Evict(now);
		const auto same = std::find_if(m_sent.begin(), m_sent.end(), [targetIP](const Sent &sent) {
			return sent.ip == targetIP;
		});
		if (same != m_sent.end()) {
			same->at = now;
			return;
		}
		if (m_sent.size() >= kMaxPending) {
			m_sent.erase(m_sent.begin());
		}
		m_sent.push_back({ targetIP, now });
	}
	//! An OP_FILENOTFOUND from @a ip answers our 0xAD, taken once.
	bool TakeNotFound(std::uint32_t ip, std::uint64_t now)
	{
		Evict(now);
		const auto match = std::find_if(
			m_sent.begin(), m_sent.end(), [ip](const Sent &sent) { return sent.ip == ip; });
		if (match == m_sent.end()) {
			return false;
		}
		m_sent.erase(match);
		return true;
	}

private:
	struct Sent
	{
		std::uint32_t ip;
		std::uint64_t at;
	};
	void Evict(std::uint64_t now)
	{
		m_sent.erase(std::remove_if(m_sent.begin(),
				     m_sent.end(),
				     [now](const Sent &sent) {
					     return now >= sent.at && now - sent.at >= kAnswerWindowMs;
				     }),
			m_sent.end());
	}
	std::vector<Sent> m_sent;
};

} // namespace KadCallbackCrypt

#endif // KAD_CALLBACK_CRYPT_H
