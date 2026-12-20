//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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

#ifndef PEERCAPABILITIES_H
#define PEERCAPABILITIES_H

#include "KadServedBuddyPolicy.h" // Needed for NatTConnectOptions

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <wx/intl.h>   // Needed for wxTRANSLATE() and wxGetTranslation()
#include <wx/string.h> // Needed for wxString

/**
 * eMuleAI vendor capability bits, carried in the CT_MOD_MISCOPTIONS (0xAA) handshake tag.
 *
 * These positions are wire format. They mirror eMuleAI's UModMiscOptions union field for field,
 * least significant bit first, because that is the order the reference implementation lays that
 * union out on the wire.
 *
 * A one-bit offset here has no runtime signal. aMule would claim a transport it does not have, the
 * peer would open a handshake, and that handshake would simply never complete -- nothing logs,
 * nothing fails, the source is just quietly unusable. PeerCapabilitiesTest pins each value as a
 * literal word so a renumbering cannot pass.
 */
enum EModMiscOptions : uint32_t
{
	//! Extended source exchange with variable source info.
	MOD_MISCOPT_EXTENDED_XS = 1u << 0,
	//! Legacy uTP NAT traversal (simple UDP traversal through NATs).
	MOD_MISCOPT_NAT_TRAVERSAL = 1u << 1,
	//! IPv6 support.
	MOD_MISCOPT_IPV6 = 1u << 2,
	//! Vendor buddy-info pull.
	MOD_MISCOPT_SERVING_BUDDY_PULL = 1u << 3,
	//! QUIC NAT-T data transport.
	MOD_MISCOPT_NAT_TRAVERSAL_QUIC = 1u << 4,
	//! emule-qt: skips unknown Extended Source Exchange tags, so it can take tags eMuleAI's reader
	//! would reject (MODMISC_EXTXS_SKIPTAGS).
	MOD_MISCOPT_EXTXS_SKIP_TAGS = 1u << 5,
	//! As a Kad buddy, relays a callback request's crypt fields and tail in its OP_CALLBACK
	//! (MODMISC_KADCALLBACK_CRYPT; see KadCallbackCrypt.h).
	MOD_MISCOPT_KADCALLBACK_CRYPT = 1u << 12
};

//! Bits 0-5 and 12 are defined. The others are reserved and travel as zero in both directions: they
//! are masked out of what a peer sends, so no capability can be inferred from them, and never set in
//! what aMule sends.
//!
//! "Reserved" means reserved to aMule, not unallocated on the wire: emule-qt also allocates bit 10
//! (MODMISC_HTTPCACHE, HTTP cache sourcing), and eMuleAI keeps bits 6-9. A dropped bit reads as
//! absent rather than as unknown, so this mask must be widened before any query site can gate on
//! a new bit. A new bit needs an EModMiscOptions entry, a widened mask, an entry in the display
//! table below, and the literal position pinned in PeerCapabilitiesTest.
constexpr uint32_t MOD_MISCOPT_KNOWN_MASK = 0x0000103Fu;

/**
 * What a peer told us it can do. What aMule claims itself is LocalAdvertisedModMiscOptions().
 */
class CPeerCapabilities
{
public:
	CPeerCapabilities() = default;

	//! Decode a CT_MOD_MISCOPTIONS word. Reserved bits are discarded here,
	//! once, rather than at each query site.
	void SetFromWire(uint32_t bits) { m_bits = bits & MOD_MISCOPT_KNOWN_MASK; }

	//! The peer's recorded capability bits, already limited to the known set
	//! by SetFromWire(). For display and logging, not for re-encoding.
	uint32_t KnownBits() const { return m_bits; }

	void Reset() { m_bits = 0; }
	bool IsEmpty() const { return m_bits == 0; }

	bool Has(EModMiscOptions bit) const { return (m_bits & bit) != 0; }

	void Set(EModMiscOptions bit, bool enabled)
	{
		if (enabled) {
			m_bits |= bit;
		} else {
			m_bits &= ~static_cast<uint32_t>(bit);
		}
	}

	bool SupportsExtendedSourceExchange() const { return Has(MOD_MISCOPT_EXTENDED_XS); }
	bool SupportsNatTraversal() const { return Has(MOD_MISCOPT_NAT_TRAVERSAL); }
	bool SupportsIPv6() const { return Has(MOD_MISCOPT_IPV6); }
	bool SupportsServingBuddyPull() const { return Has(MOD_MISCOPT_SERVING_BUDDY_PULL); }
	bool SupportsNatTraversalQuic() const { return Has(MOD_MISCOPT_NAT_TRAVERSAL_QUIC); }
	bool DeclaresNatTraversal() const { return SupportsNatTraversal() || SupportsNatTraversalQuic(); }
	bool SkipsUnknownExtendedSourceExchangeTags() const { return Has(MOD_MISCOPT_EXTXS_SKIP_TAGS); }
	bool RelaysKadCallbackCrypt() const { return Has(MOD_MISCOPT_KADCALLBACK_CRYPT); }

	/**
	 * The capability word as a comma-separated list, for client details.
	 *
	 * Empty when the peer claims nothing, and the caller decides what that looks like: the
	 * client details dialog hides its row rather than printing a word for it. A peer that sent
	 * no CT_MOD_MISCOPTIONS tag and one that sent an all-zero word are the same state and read
	 * the same way, because eMuleAI omits the tag when the word is zero, exactly as aMule does.
	 *
	 * The names are spelled out as prose rather than abbreviated, so they are translated like
	 * the rest of the dialog. They carry no protocol meaning and nothing reads them back: the
	 * bit identity is pinned by PeerCapabilitiesTest, which asserts each position as a literal
	 * word, and the pairing of bit to name by the display test. So rewording or translating one
	 * cannot move a bit.
	 *
	 * They are marked with wxTRANSLATE and translated at use rather than written as _(),
	 * because the table is static: _() in its initialiser would translate once, on first call,
	 * possibly before the locale is loaded, and would never follow a language change
	 * afterwards.
	 *
	 * Lives here rather than on CUpDownClient because the core client and the remote GUI's EC
	 * mirror both need it, and two copies of this table would drift the moment a bit is added.
	 */
	wxString GetDisplayText() const
	{
		// One table on purpose: bit and name in the same row, so a bit
		// cannot be added in one place and forgotten in the other.
		wxString text;
		for (const auto &entry : Table()) {
			if (Has(entry.bit)) {
				if (!text.IsEmpty()) {
					text += ", ";
				}
				text += wxGetTranslation(entry.name);
			}
		}
		return text;
	}

	/**
	 * The same bits as stable API tokens, in bit order.
	 *
	 * The /api/v1 surface spells every other multi-state field as an enumerated token, and an
	 * integer there would make each consumer carry its own copy of the table below --
	 * reimplemented in JS for the Web UI and again in every third-party client, each free to
	 * drift from this file. A peer claims any combination of the bits rather than one state,
	 * which is why this is a list rather than a single token.
	 *
	 * Unlike the display text these are not translated and never change: they are wire
	 * vocabulary, and a consumer matches them literally.
	 */
	std::vector<std::string> GetApiTokens() const
	{
		std::vector<std::string> tokens;
		for (const auto &entry : Table()) {
			if (Has(entry.bit)) {
				tokens.emplace_back(entry.token);
			}
		}
		return tokens;
	}

	//! Bit, display name and API token in one row.
	struct SCapabilityName
	{
		EModMiscOptions bit;
		const char *name;
		const char *token;
	};

	/**
	 * One table on purpose, and now carrying three things rather than two: a bit cannot be
	 * added to the enum and then forgotten in the display row, the API row, or either
	 * separately. A second table keyed on the same enum is exactly the drift this arrangement
	 * exists to prevent.
	 */
	static const std::vector<SCapabilityName> &Table()
	{
		static const std::vector<SCapabilityName> names = {
			{ MOD_MISCOPT_EXTENDED_XS,
				wxTRANSLATE("Extended source exchange"),
				"extended_source_exchange" },
			{ MOD_MISCOPT_NAT_TRAVERSAL,
				wxTRANSLATE("NAT traversal (uTP)"),
				"nat_traversal_utp" },
			{ MOD_MISCOPT_IPV6, wxTRANSLATE("IPv6"), "ipv6" },
			{ MOD_MISCOPT_SERVING_BUDDY_PULL,
				wxTRANSLATE("Buddy info pull"),
				"serving_buddy_pull" },
			{ MOD_MISCOPT_NAT_TRAVERSAL_QUIC,
				wxTRANSLATE("NAT traversal (QUIC)"),
				"nat_traversal_quic" },
			{ MOD_MISCOPT_EXTXS_SKIP_TAGS,
				wxTRANSLATE("Skips unknown source exchange tags"),
				"extended_source_exchange_skip_tags" },
			{ MOD_MISCOPT_KADCALLBACK_CRYPT,
				wxTRANSLATE("Kad callback obfuscation"),
				"kad_callback_crypt" },
		};
		return names;
	}

private:
	uint32_t m_bits = 0;
};

//! The CT_MOD_MISCOPTIONS bits aMule always sends: Extended Source Exchange, that aMule skips
//! unknown tags in it, and that as a Kad buddy it relays a callback's crypt fields.
constexpr uint32_t MOD_MISCOPT_ALWAYS_ADVERTISED =
	MOD_MISCOPT_EXTENDED_XS | MOD_MISCOPT_EXTXS_SKIP_TAGS | MOD_MISCOPT_KADCALLBACK_CRYPT;

/**
 * The CT_MOD_MISCOPTIONS word aMule puts in its own handshake: the bits above, and while we are
 * firewalled the NAT-T transports we serve.
 *
 * The cost: eMuleAI flags a sender of this tag that has no readable ET_MOD_VERSION string as a
 * ghost mod. aMule sends that string only under __GIT__, so a release build gets eMuleAI's
 * GhostModPunishment, which by default multiplies its upload score by 0.7.
 *
 * What it buys: eMuleAI and emule-qt answer source requests with Extended Source Exchange only
 * to a peer with bit 0, and only that format carries LowID sources with their buddy route.
 * eMuleAI asks for a file over a uTP or QUIC stream only when the peer's hello declares that
 * transport: it forgets the CAPS answer once the stream connects.
 *
 * Only while firewalled: a HighID needs no NAT-T, and eMuleAI's callback to a peer whose hello
 * declared a transport tries that transport before TCP.
 *
 * @param servedNatTTransports Connect-options bits, 0x80 uTP and 0x40 QUIC, as
 *        CClientUDPSocket::ServedNatTTransports() returns them.
 */
constexpr uint32_t LocalAdvertisedModMiscOptions(bool firewalled, uint8_t servedNatTTransports)
{
	const uint8_t natT = firewalled ? servedNatTTransports : 0;
	return MOD_MISCOPT_ALWAYS_ADVERTISED | ((natT & 0x80) != 0 ? MOD_MISCOPT_NAT_TRAVERSAL : 0u) |
	       ((natT & 0x40) != 0 ? MOD_MISCOPT_NAT_TRAVERSAL_QUIC : 0u);
}

//! Where a connect-options byte about a source comes from. A server's source answer
//! (OP_FOUNDSOURCES_OBFU) uses bit 7 to say the source's user hash follows, so the byte reads the
//! same as a Kad record's or a source-exchange answer's only in its crypt bits.
enum class EConnectOptionsOrigin
{
	ServerSourceRecord, //!< OP_FOUNDSOURCES_OBFU, and an ed2k link's sources, which use its format.
	KadSourceRecord,    //!< TAG_ENCRYPTION.
	SourceExchange      //!< SX v4 and ExtSX answers, and part.met.seeds.
};

//! The NAT-T transports a connect-options byte declares: 0x80 uTP, 0x40 QUIC (eMuleAI), and none in
//! a server's source record. No default origin, so every caller says which byte it holds.
constexpr uint8_t DeclaredNatTTransports(uint8_t connectOptions, EConnectOptionsOrigin origin)
{
	return origin == EConnectOptionsOrigin::ServerSourceRecord
		       ? 0
		       : static_cast<uint8_t>(connectOptions & Kademlia::NatTConnectOptions);
}

//! Whether source requests and answers with this peer use Extended Source Exchange.
inline bool UsesExtendedSourceExchange(const CPeerCapabilities &peer)
{
	return (MOD_MISCOPT_ALWAYS_ADVERTISED & MOD_MISCOPT_EXTENDED_XS) != 0 &&
	       peer.SupportsExtendedSourceExchange();
}

/**
 * Encode the 128-bit address carried by the "ip6" and "bi6" Kad tags.
 *
 * The wire form is exactly 32 uppercase hexadecimal characters, most significant byte first.
 *
 * @param bytes 16 bytes in network byte order; may be NULL.
 * @return the encoded tag value, or empty when @a bytes is NULL.
 */
inline wxString EncodeIPv6HexTag(const uint8_t *bytes)
{
	if (bytes == nullptr) {
		return wxEmptyString;
	}

	static constexpr char hex[] = "0123456789ABCDEF";
	wxString text;
	text.Alloc(32);
	for (size_t i = 0; i < 16; ++i) {
		text.Append(hex[bytes[i] >> 4]);
		text.Append(hex[bytes[i] & 0x0f]);
	}
	return text;
}

/**
 * Decode the 128-bit address carried by the "ip6" and "bi6" Kad tags.
 *
 * The wire form is exactly 32 hexadecimal characters, most significant byte first, upper or lower
 * case -- the reference implementation writes them with its 128-bit hex formatter and reads them
 * back with its MD4-hash parser, so the length is fixed and not a prefix. Anything else is a
 * malformed tag, not a shorter address, and the caller must ignore it.
 *
 * @param text the tag's string value; may be NULL.
 * @param length its length in characters.
 * @param out receives 16 bytes, big-endian. Untouched unless true is returned.
 * @return true when the whole run decoded.
 */
inline bool DecodeIPv6HexTag(const char *text, size_t length, uint8_t *out)
{
	if (text == nullptr || out == nullptr || length != 32) {
		return false;
	}

	uint8_t decoded[16];
	for (size_t i = 0; i < 16; ++i) {
		uint8_t byte = 0;
		for (size_t nibbleIndex = 0; nibbleIndex < 2; ++nibbleIndex) {
			const char c = text[(i * 2) + nibbleIndex];
			uint8_t nibble;
			if (c >= '0' && c <= '9') {
				nibble = static_cast<uint8_t>(c - '0');
			} else if (c >= 'a' && c <= 'f') {
				nibble = static_cast<uint8_t>(c - 'a' + 10);
			} else if (c >= 'A' && c <= 'F') {
				nibble = static_cast<uint8_t>(c - 'A' + 10);
			} else {
				return false;
			}
			byte = static_cast<uint8_t>((byte << 4) | nibble);
		}
		decoded[i] = byte;
	}

	for (size_t i = 0; i < 16; ++i) {
		out[i] = decoded[i];
	}
	return true;
}

#endif // PEERCAPABILITIES_H
