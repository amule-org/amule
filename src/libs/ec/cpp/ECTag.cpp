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

#ifdef __DEBUG__
#define DEBUG_EC_IMPLEMENTATION

#include <common/Format.h> // Needed for CFormat
#endif

#include "ECTag.h"         // Needed for ECTag
#include "ECSocket.h"      // Needed for CECSocket
#include "ECSpecialTags.h" // Needed for CValueMap
#include "ECID.h"          // Needed for CECID

#include <iomanip> // Needed for std::setprecision
#include <limits>  // Needed for std::numeric_limits

//! Defines the Null tag which may be returned by GetTagByNameSafe.
const CECTag CECTag::s_theNullTag;

CECTag::CECTag()
: m_tagName(0)
, m_dataType(EC_TAGTYPE_UNKNOWN)
, m_dataLen(0)
, m_tagData(NULL) // All access functions check m_dataType, so no need to allocate a dummy buffer.
{
}

CECTag::CECTag(ec_tagname_t name, unsigned int length, const void *data)
: m_tagName(name)
{
	if (data) {
		m_dataLen = length;
		NewData();
		memcpy(m_tagData, data, m_dataLen);
	} else {
		EC_ASSERT(length == 0);
		m_dataLen = 0;
		m_tagData = NULL;
	}
	m_dataType = EC_TAGTYPE_CUSTOM;
}

// The data buffer must be filled in after construction.
CECTag::CECTag(ec_tagname_t name, unsigned int length, void **dataptr)
: m_tagName(name)
{
	m_dataLen = length;
	NewData();
	*dataptr = m_tagData;
	m_dataType = EC_TAGTYPE_CUSTOM;
}

// Takes care of the port number's endianness.
CECTag::CECTag(ec_tagname_t name, const EC_IPv4_t &data)
: m_tagName(name)
{

	m_dataLen = sizeof(EC_IPv4_t);
	NewData();
	RawPokeUInt32(reinterpret_cast<EC_IPv4_t *>(m_tagData)->m_ip, RawPeekUInt32(data.m_ip));
	reinterpret_cast<EC_IPv4_t *>(m_tagData)->m_port = ENDIAN_HTONS(data.m_port);
	m_dataType = EC_TAGTYPE_IPV4;
}

// Stores the hash in network byte order.
CECTag::CECTag(ec_tagname_t name, const CMD4Hash &data)
: m_tagName(name)
{
	m_dataLen = 16;
	NewData();
	RawPokeUInt64(m_tagData, RawPeekUInt64(data.GetHash()));
	RawPokeUInt64(m_tagData + 8, RawPeekUInt64(data.GetHash() + 8));
	m_dataType = EC_TAGTYPE_HASH16;
}

// Contents are converted to UTF-8.
CECTag::CECTag(ec_tagname_t name, const std::string &data)
: m_tagName(name)
{
	ConstructStringTag(name, data);
}

// Contents are converted to UTF-8.
CECTag::CECTag(ec_tagname_t name, const wxString &data)
{
	ConstructStringTag(name, (const char *)unicode2UTF8(data));
}
CECTag::CECTag(ec_tagname_t name, const wxChar *data)
{
	ConstructStringTag(name, (const char *)unicode2UTF8(data));
}

CECTag::CECTag(const CECTag &tag)
{
	m_tagData = NULL;
	*this = tag;
}

// Takes care of endianness.
CECTag::CECTag(ec_tagname_t name, bool data)
: m_tagName(name)
{
	InitInt(data);
}
CECTag::CECTag(ec_tagname_t name, uint8 data)
: m_tagName(name)
{
	InitInt(data);
}
CECTag::CECTag(ec_tagname_t name, uint16 data)
: m_tagName(name)
{
	InitInt(data);
}
CECTag::CECTag(ec_tagname_t name, uint32 data)
: m_tagName(name)
{
	InitInt(data);
}
CECTag::CECTag(ec_tagname_t name, uint64 data)
: m_tagName(name)
{
	InitInt(data);
}

void CECTag::InitInt(uint64 data)
{
	// Chosen in locals and switched on below, not read back from the members. GCC 13 treats
	// operator new[] as able to change m_dataType, so it pairs a 1-byte buffer with the uint32
	// write and reports an overflow under _FORTIFY_SOURCE that cannot happen (issue #1435).
	ec_tagtype_t type;
	ec_taglen_t length;
	if (data <= 0xFF) {
		type = EC_TAGTYPE_UINT8;
		length = 1;
	} else if (data <= 0xFFFF) {
		type = EC_TAGTYPE_UINT16;
		length = 2;
	} else if (data <= 0xFFFFFFFF) {
		type = EC_TAGTYPE_UINT32;
		length = 4;
	} else {
		type = EC_TAGTYPE_UINT64;
		length = 8;
	}
	m_dataType = type;
	m_dataLen = length;

	NewData();

	switch (type) {
	case EC_TAGTYPE_UINT8:
		PokeUInt8(m_tagData, (uint8)data);
		break;
	case EC_TAGTYPE_UINT16:
		RawPokeUInt16(m_tagData, ENDIAN_HTONS((uint16)data));
		break;
	case EC_TAGTYPE_UINT32:
		RawPokeUInt32(m_tagData, ENDIAN_HTONL((uint32)data));
		break;
	case EC_TAGTYPE_UINT64:
		RawPokeUInt64(m_tagData, ENDIAN_HTONLL(data));
		break;
	}
}

// Sent as a string: no safe, effective way to put a float on the wire has
// been found.
CECTag::CECTag(ec_tagname_t name, double data)
: m_tagName(name)
{
	std::ostringstream double_str;
	// Default precision is 6 significant digits, which switches to scientific
	// notation past 1e6 and quantises: a statsgraph timestamp lands on a
	// 10-second grid after ~11.6 days of uptime. max_digits10 round-trips.
	double_str << std::setprecision(std::numeric_limits<double>::max_digits10) << data;
	std::string double_string = double_str.str();
	const char *double_chr = double_string.c_str();
	m_dataLen = (ec_taglen_t)strlen(double_chr) + 1;
	NewData();
	memcpy(m_tagData, double_chr, m_dataLen);
	m_dataType = EC_TAGTYPE_DOUBLE;
}

CECTag::~CECTag(void)
{
	delete[] m_tagData;
}

/**
 * std::vector needs this: the compiler-supplied version mishandles m_dynamic
 * and m_tagData. Unnecessary if m_tagData were a smart pointer.
 */
CECTag &CECTag::operator=(const CECTag &tag)
{
	if (&tag != this) {
		m_tagName = tag.m_tagName;
		m_dataLen = tag.m_dataLen;
		m_dataType = tag.m_dataType;
		delete[] m_tagData;
		if (m_dataLen != 0) {
			NewData();
			memcpy(m_tagData, tag.m_tagData, m_dataLen);
		} else {
			m_tagData = NULL;
		}
		m_tagList.clear();
		for (const_iterator it = tag.begin(); it != tag.end(); ++it) {
			m_tagList.push_back(*it);
		}
	}
	return *this;
}

bool CECTag::operator==(const CECTag &tag) const
{
	return m_dataType == tag.m_dataType && m_tagName == tag.m_tagName && m_dataLen == tag.m_dataLen &&
	       (m_dataLen == 0 || !memcmp(m_tagData, tag.m_tagData, m_dataLen)) && m_tagList == tag.m_tagList;
}

namespace
{
// XXH64 (Yann Collet), from its published specification. Reads in native byte
// order: the hash never leaves the process.
const uint64_t kPrime1 = UINT64_C(0x9E3779B185EBCA87);
const uint64_t kPrime2 = UINT64_C(0xC2B2AE3D27D4EB4F);
const uint64_t kPrime3 = UINT64_C(0x165667B19E3779F9);
const uint64_t kPrime4 = UINT64_C(0x85EBCA77C2B2AE63);
const uint64_t kPrime5 = UINT64_C(0x27D4EB2F165667C5);

inline uint64_t Rotl(uint64_t x, int r)
{
	return (x << r) | (x >> (64 - r));
}

inline uint64_t Read64(const unsigned char *p)
{
	uint64_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}

inline uint64_t Round(uint64_t acc, uint64_t input)
{
	return Rotl(acc + input * kPrime2, 31) * kPrime1;
}

inline uint64_t MergeRound(uint64_t acc, uint64_t lane)
{
	return (acc ^ Round(0, lane)) * kPrime1 + kPrime4;
}
} // namespace

uint64_t ECHashBytes(const void *data, size_t length, uint64_t seed)
{
	const unsigned char *p = static_cast<const unsigned char *>(data);
	const unsigned char *const end = p + length;
	uint64_t h;

	if (length >= 32) {
		uint64_t v1 = seed + kPrime1 + kPrime2;
		uint64_t v2 = seed + kPrime2;
		uint64_t v3 = seed;
		uint64_t v4 = seed - kPrime1;
		for (; end - p >= 32; p += 32) {
			v1 = Round(v1, Read64(p));
			v2 = Round(v2, Read64(p + 8));
			v3 = Round(v3, Read64(p + 16));
			v4 = Round(v4, Read64(p + 24));
		}
		h = Rotl(v1, 1) + Rotl(v2, 7) + Rotl(v3, 12) + Rotl(v4, 18);
		h = MergeRound(h, v1);
		h = MergeRound(h, v2);
		h = MergeRound(h, v3);
		h = MergeRound(h, v4);
	} else {
		h = seed + kPrime5;
	}
	h += length;

	for (; end - p >= 8; p += 8) {
		h = Rotl(h ^ Round(0, Read64(p)), 27) * kPrime1 + kPrime4;
	}
	if (end - p >= 4) {
		uint32_t v;
		memcpy(&v, p, sizeof(v));
		h = Rotl(h ^ (v * kPrime1), 23) * kPrime2 + kPrime3;
		p += 4;
	}
	for (; p < end; ++p) {
		h = Rotl(h ^ (*p * kPrime5), 11) * kPrime1;
	}

	h ^= h >> 33;
	h *= kPrime2;
	h ^= h >> 29;
	h *= kPrime3;
	h ^= h >> 32;
	return h;
}

uint64_t CECTag::Fingerprint() const
{
	const uint64_t header[] = { m_tagName, m_dataType, m_dataLen };
	uint64_t hash = ECHashBytes(m_tagData, m_dataLen, ECHashBytes(header, sizeof(header)));
	for (const CECTag &child : m_tagList) {
		const uint64_t childHash = child.Fingerprint();
		hash = ECHashBytes(&childHash, sizeof(childHash), hash);
	}
	return hash;
}

/**
 * Adds a child tag, swallowing its content: `tag` is left empty afterwards.
 *
 * So `p->AddTag(*t1); t1->AddTag(*t2);` does NOT put t2 inside p. Build the
 * tree bottom-up instead: add t2 to t1, then t1 to p.
 *
 * False when the tag was omitted through valuemap or the child limit.
 */
bool CECTag::AddTag(const CECTag &tag, CValueMap *valuemap)
{
	if (valuemap) {
		return valuemap->AddTag(tag, this);
	}
	// The 65535 children-per-tag ceiling was lifted by the sentinel-extended
	// count in WriteChildren/ReadChildren. The old guard silently dropped every
	// tag past the 65535th, capping an EC_OP_SHARED_FILES response (#199).

	m_tagList.push_back(CECEmptyTag());
	// Exchange the data; the original is destroyed right after this call. The
	// const_cast is because GCC passes an in-place constructed object as const.
	CECTag &wtag = const_cast<CECTag &>(tag);
	wtag.swap(m_tagList.back());
	return true;
}

void CECTag::AddTag(ec_tagname_t name, uint64_t data, CValueMap *valuemap)
{
	if (valuemap) {
		valuemap->CreateTag(name, data, this);
	} else {
		AddTag(CECTag(name, data));
	}
}

void CECTag::AddTag(ec_tagname_t name, const wxString &data, CValueMap *valuemap)
{
	if (valuemap) {
		valuemap->CreateTag(name, data, this);
	} else {
		AddTag(CECTag(name, data));
	}
}

void CECTag::AddTag(ec_tagname_t name, const CMD4Hash &data, CValueMap *valuemap)
{
	if (valuemap) {
		valuemap->CreateTag(name, data, this);
	} else {
		AddTag(CECTag(name, data));
	}
}

void CECTag::swap(CECTag &t2)
{
	std::swap(m_tagName, t2.m_tagName);
	std::swap(m_dataType, t2.m_dataType);
	std::swap(m_dataLen, t2.m_dataLen);
	std::swap(m_tagData, t2.m_tagData);
	std::swap(m_tagList, t2.m_tagList);
}

// The typed accessors read a fixed width from the data. A tag with no data is an empty tag of
// any type.
static bool DataLengthFitsType(ec_tagtype_t type, uint32_t len)
{
	switch (type) {
	case EC_TAGTYPE_UINT8:
		return len == 1;
	case EC_TAGTYPE_UINT16:
		return len == 2;
	case EC_TAGTYPE_UINT32:
		return len == 4;
	case EC_TAGTYPE_UINT64:
		return len == 8;
	case EC_TAGTYPE_IPV4:
		return len == sizeof(EC_IPv4_t);
	case EC_TAGTYPE_HASH16:
	case EC_TAGTYPE_UINT128:
		return len == 16;
	default:
		return true; // NewData() ends strings and doubles with a NUL
	}
}

bool CECTag::ReadFromSocket(CECSocket &socket, unsigned depth)
{
	ec_tagname_t tmp_tagName;
	if (!socket.ReadNumber(&tmp_tagName, sizeof(ec_tagname_t))) {
		return false;
	}
	m_tagName = tmp_tagName >> 1;
	bool hasChildren = (tmp_tagName & 0x01) != 0;

	if (!socket.ReadNumber(&m_dataType, sizeof(ec_tagtype_t))) {
		return false;
	}

	if (!socket.ReadNumber(&m_dataLen, sizeof(ec_taglen_t))) {
		return false;
	}

	if (hasChildren && !ReadChildren(socket, depth + 1)) {
		return false;
	}

	unsigned int tmp_len = m_dataLen;
	m_dataLen = 0;
	const bool useLargeCount = (socket.m_rx_flags & EC_FLAG_LARGE_TAG_COUNT) != 0;
	const uint32_t childrenLen = GetTagLen(useLargeCount);
	// Reject a declared length smaller than the children just parsed: the
	// unsigned subtraction below would wrap to ~4 GB and drive an
	// attacker-controlled oversized allocation in NewData().
	if (tmp_len < childrenLen) {
		return false;
	}
	m_dataLen = tmp_len - childrenLen;
	if (m_dataLen > 0) {
		if (!DataLengthFitsType(m_dataType, m_dataLen)) {
			return false;
		}
		NewData();
		if (!socket.ReadBuffer(m_tagData, m_dataLen)) {
			return false;
		}
	} else {
		m_tagData = NULL;
	}

	return true;
}

bool CECTag::WriteTag(CECSocket &socket) const
{
	ec_tagname_t tmp_tagName = (m_tagName << 1) | (m_tagList.empty() ? 0 : 1);
	ec_tagtype_t type = m_dataType;
	const bool useLargeCount = (socket.m_tx_flags & EC_FLAG_LARGE_TAG_COUNT) != 0;
	ec_taglen_t tagLen = GetTagLen(useLargeCount);
	EC_ASSERT(type != EC_TAGTYPE_UNKNOWN);

	if (!socket.WriteNumber(&tmp_tagName, sizeof(ec_tagname_t)))
		return false;
	if (!socket.WriteNumber(&type, sizeof(ec_tagtype_t)))
		return false;
	if (!socket.WriteNumber(&tagLen, sizeof(ec_taglen_t)))
		return false;

	if (!m_tagList.empty()) {
		if (!WriteChildren(socket))
			return false;
	}

	if (m_dataLen > 0) {
		if (m_tagData != NULL) { // This is here only to make sure everything, it should not be NULL
					 // at this point
			if (!socket.WriteBuffer(m_tagData, m_dataLen))
				return false;
		}
	}

	return true;
}

bool CECTag::ReadChildren(CECSocket &socket, unsigned depth)
{
	// Each level recurses, so an unbounded depth would exhaust the stack.
	if (depth >= MAX_READ_DEPTH) {
		return false;
	}
	const bool useLargeCount = (socket.m_rx_flags & EC_FLAG_LARGE_TAG_COUNT) != 0;
	uint16 tmp_tagCount16;
	if (!socket.ReadNumber(&tmp_tagCount16, sizeof(uint16))) {
		return false;
	}
	uint32 tmp_tagCount;
	if (useLargeCount && tmp_tagCount16 == 0xFFFF) {
		// Sentinel-extended children count, see WriteChildren. Only honoured when
		// the peer advertised EC_TAG_CAN_LARGE_TAG_COUNT: an old peer can emit
		// 0xFFFF as a literal count of 65535, so without the flag it must be read
		// as the count with no follow-up bytes.
		uint32 tmp_tagCount32;
		if (!socket.ReadNumber(&tmp_tagCount32, sizeof(uint32))) {
			return false;
		}
		tmp_tagCount = tmp_tagCount32;
	} else {
		tmp_tagCount = tmp_tagCount16;
	}
	m_tagList.clear();
	for (uint32 i = 0; i < tmp_tagCount; i++) {
		m_tagList.push_back(CECTag());
		CECTag &tag = m_tagList.back();
		if (!tag.ReadFromSocket(socket, depth)) {
			return false;
		}
	}
	return true;
}

bool CECTag::WriteChildren(CECSocket &socket) const
{
	const bool useLargeCount = (socket.m_tx_flags & EC_FLAG_LARGE_TAG_COUNT) != 0;
	const size_t count = m_tagList.size();
	// The non-sentinel wire count is uint16; cap at 0xFFFE to fit and to avoid
	// emitting 0xFFFF, which a fix-side peer reads as the sentinel marker.
	const size_t writeCount = useLargeCount ? count : std::min(count, (size_t)0xFFFE);

	if (useLargeCount && count >= 0xFFFF) {
		// Sentinel-extended count -- see ReadChildren for the format.
		uint16 marker = 0xFFFF;
		if (!socket.WriteNumber(&marker, sizeof(marker)))
			return false;
		uint32 tmp = (uint32)count;
		if (!socket.WriteNumber(&tmp, sizeof(tmp)))
			return false;
	} else {
		// Plain uint16 count, byte-identical to the historical format. Beyond
		// 0xFFFE children only the first 0xFFFE are serialised, matching the old
		// AddTag cap for old peers (#199).
		uint16 tmp = (uint16)writeCount;
		if (!socket.WriteNumber(&tmp, sizeof(tmp)))
			return false;
	}

	size_t i = 0;
	for (const_iterator it = begin(); it != end() && i < writeCount; ++it, ++i) {
		if (!it->WriteTag(socket))
			return false;
	}
	return true;
}

const CECTag *CECTag::GetTagByName(ec_tagname_t name) const
{
	for (const_iterator it = begin(); it != end(); ++it) {
		if (it->m_tagName == name)
			return &*it;
	}
	return NULL;
}

CECTag *CECTag::GetTagByName(ec_tagname_t name)
{
	for (TagList::iterator it = m_tagList.begin(); it != m_tagList.end(); ++it) {
		if (it->m_tagName == name)
			return &*it;
	}
	return NULL;
}

// Unlike GetTagByName, returns the null tag rather than NULL when absent.
const CECTag *CECTag::GetTagByNameSafe(ec_tagname_t name) const
{
	const CECTag *result = GetTagByName(name);
	if (result == NULL)
		result = &s_theNullTag;
	return result;
}

// Length for the TAGLEN field, excluding its own header.
uint32 CECTag::GetTagLen(bool useLargeCount) const
{
	uint32 length = m_dataLen;
	// Mirror WriteChildren's cap: in non-sentinel mode only the first 0xFFFE
	// children are serialised, so the size estimate must stop there or tagLen
	// over-states and the reader's m_dataLen calc overruns (#199).
	const size_t total = m_tagList.size();
	const size_t maxIter = useLargeCount ? total : std::min(total, (size_t)0xFFFE);
	size_t i = 0;
	for (const_iterator it = begin(); it != end() && i < maxIter; ++it, ++i) {
		length += it->GetTagLen(useLargeCount);
		length += sizeof(ec_tagname_t) + sizeof(ec_tagtype_t) + sizeof(ec_taglen_t);
		if (it->HasChildTags()) {
			// uint16 normally, with a uint32 follow-up only in sentinel format
			// when that nested tag has >= 0xFFFF children.
			length += sizeof(uint16);
			if (useLargeCount && it->GetTagCount() >= 0xFFFF) {
				length += sizeof(uint32);
			}
		}
	}
	return length;
}

// The accessors take tags received from the peer, so an empty tag, or one of a type the reader
// did not expect, reads as the empty value. An assert here let one packet abort a build without
// NDEBUG.
uint64_t CECTag::GetInt() const
{
	if (m_tagData == NULL) {
		return 0;
	}

	switch (m_dataType) {
	case EC_TAGTYPE_UINT8:
		return PeekUInt8(m_tagData);
	case EC_TAGTYPE_UINT16:
		return ENDIAN_NTOHS(RawPeekUInt16(m_tagData));
	case EC_TAGTYPE_UINT32:
		return ENDIAN_NTOHL(RawPeekUInt32(m_tagData));
	case EC_TAGTYPE_UINT64:
		return ENDIAN_NTOHLL(RawPeekUInt64(m_tagData));
	default:
		return 0;
	}
}

std::string CECTag::GetStringDataSTL() const
{
	if (m_dataType != EC_TAGTYPE_STRING || m_tagData == nullptr) {
		return std::string();
	}

	return std::string(m_tagData);
}

#ifdef USE_WX_EXTENSIONS
wxString CECTag::GetStringData() const
{
	return UTF82unicode(GetStringDataSTL().c_str());
}
#endif

CMD4Hash CECTag::GetMD4Data() const
{
	if (m_dataType != EC_TAGTYPE_HASH16) {
		return CMD4Hash();
	}

	// An empty tag has no data, and CMD4Hash(NULL) is the empty hash.
	return CMD4Hash((const unsigned char *)m_tagData);
}

// Takes care of the port number's endianness.
EC_IPv4_t CECTag::GetIPv4Data() const
{
	EC_IPv4_t p(0, 0);

	if (m_dataType == EC_TAGTYPE_IPV4 && m_tagData != nullptr) {
		RawPokeUInt32(p.m_ip, RawPeekUInt32(reinterpret_cast<EC_IPv4_t *>(m_tagData)->m_ip));
		p.m_port = ENDIAN_NTOHS(reinterpret_cast<EC_IPv4_t *>(m_tagData)->m_port);
	}

	return p;
}

// The value is the string form of the number converted back to double.
double CECTag::GetDoubleData(void) const
{
	if (m_dataType != EC_TAGTYPE_DOUBLE || m_tagData == nullptr) {
		return 0;
	}

	std::istringstream double_str(m_tagData);

	double data;
	double_str >> data;
	return data;
}

void CECTag::ConstructStringTag(ec_tagname_t name, const std::string &data)
{
	m_tagName = name;
	m_dataLen = (ec_taglen_t)strlen(data.c_str()) + 1;
	NewData();
	memcpy(m_tagData, data.c_str(), m_dataLen);
	m_dataType = EC_TAGTYPE_STRING;
}

void CECTag::SetStringData(const wxString &s)
{
	if (IsString()) {
		delete[] m_tagData;
		ConstructStringTag(m_tagName, (const char *)unicode2UTF8(s));
	}
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, bool *target) const
{
	bool ret = false;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetInt() > 0;
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, bool &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetInt() > 0;
		return true;
	}
	return false;
}

uint8_t CECTag::AssignIfExist(ec_tagname_t tagname, uint8_t *target) const
{
	uint8_t ret = 0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetInt();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, uint8_t &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetInt();
		return true;
	}
	return false;
}

uint16_t CECTag::AssignIfExist(ec_tagname_t tagname, uint16_t *target) const
{
	uint16_t ret = 0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetInt();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, uint16_t &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetInt();
		return true;
	}
	return false;
}

uint32_t CECTag::AssignIfExist(ec_tagname_t tagname, uint32_t *target) const
{
	uint32_t ret = 0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetInt();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, uint32_t &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetInt();
		return true;
	}
	return false;
}

uint64_t CECTag::AssignIfExist(ec_tagname_t tagname, uint64_t *target) const
{
	uint64_t ret = 0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetInt();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, uint64_t &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetInt();
		return true;
	}
	return false;
}

time_t CECTag::AssignIfExist(ec_tagname_t tagname, time_t *target) const
{
	time_t ret = 0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetInt();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, time_t &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetInt();
		return true;
	}
	return false;
}

double CECTag::AssignIfExist(ec_tagname_t tagname, double *target) const
{
	double ret = 0.0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetDoubleData();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, double &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetDoubleData();
		return true;
	}
	return false;
}

float CECTag::AssignIfExist(ec_tagname_t tagname, float *target) const
{
	float ret = 0.0;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetDoubleData();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, float &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetDoubleData();
		return true;
	}
	return false;
}

CMD4Hash CECTag::AssignIfExist(ec_tagname_t tagname, CMD4Hash *target) const
{
	CMD4Hash ret;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetMD4Data();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, CMD4Hash &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetMD4Data();
		return true;
	}
	return false;
}

std::string CECTag::AssignIfExist(ec_tagname_t tagname, std::string *target) const
{
	std::string ret;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetStringDataSTL();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, std::string &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetStringDataSTL();
		return true;
	}
	return false;
}

#ifdef USE_WX_EXTENSIONS
wxString CECTag::AssignIfExist(ec_tagname_t tagname, wxString *target) const
{
	wxString ret;
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		ret = tag->GetStringData();
		if (target) {
			*target = ret;
		}
	}
	return ret;
}

bool CECTag::AssignIfExist(ec_tagname_t tagname, wxString &target) const
{
	const CECTag *tag = GetTagByName(tagname);
	if (tag) {
		target = tag->GetStringData();
		return true;
	}
	return false;
}
#endif

#ifdef __DEBUG__
#include "ECLog.h"

void CECTag::DebugPrint(int level, bool print_empty) const
{
	if (m_dataLen || print_empty) {
		wxString space;
		for (int i = level; i--;)
			space += "  ";
		wxString s1 = CFormat("%s%s %d = ") % space % GetDebugNameECTagNames(m_tagName) % m_dataLen;
		wxString s2;
		switch (m_tagName) {
		case EC_TAG_EXTERNALCONN_PASSWD:
		case EC_TAG_PASSWD_HASH:
			s2 = "[redacted]";
			break;
		case EC_TAG_DETAIL_LEVEL:
			s2 = GetDebugNameEC_DETAIL_LEVEL(GetInt());
			break;
		case EC_TAG_SEARCH_TYPE:
			s2 = GetDebugNameEC_SEARCH_TYPE(GetInt());
			break;
		case EC_TAG_STAT_VALUE_TYPE:
			s2 = GetDebugNameEC_STATTREE_NODE_VALUE_TYPE(GetInt());
			break;
		default:
			switch (m_dataType) {
			case EC_TAGTYPE_UINT8:
			case EC_TAGTYPE_UINT16:
			case EC_TAGTYPE_UINT32:
			case EC_TAGTYPE_UINT64:
				s2 = CFormat("%d") % GetInt();
				break;
			case EC_TAGTYPE_STRING:
				s2 = GetStringData();
				break;
			case EC_TAGTYPE_DOUBLE:
				s2 = CFormat("%.1f") % GetDoubleData();
				break;
			case EC_TAGTYPE_HASH16:
				s2 = GetMD4Data().Encode();
				break;
			case EC_TAGTYPE_UINT128:
				// Any non-inline function from UInt128.h would break linkage for remote
				// apps not otherwise using CUInt128, so fall through and show the value as
				// a byte stream. It is sent big-endian, so it reads correctly apart from
				// the spaces.
			case EC_TAGTYPE_CUSTOM:
				if (m_dataLen == 0) {
					s2 = "empty";
				} else {
					// Make a hex dump (limited to maxOutput)
					const uint32 maxOutput = 50;
					for (uint32 i = 0; i < m_dataLen; i++) {
						if (i == maxOutput) {
							s2 += "...";
							break;
						}
						s2 += CFormat("%02X ") % (unsigned char)m_tagData[i];
					}
				}
				break;
			default:
				s2 = GetDebugNameECTagTypes(m_dataType);
			}
		}
		DoECLogLine(s1 + s2);
	}
	for (TagList::const_iterator it = m_tagList.begin(); it != m_tagList.end(); ++it) {
		it->DebugPrint(level + 1, true);
	}
}
#endif

/*!
 * \fn CMD4Hash CECTag::GetMD4Data(void) const
 *
 * \brief Returns a CMD4Hash class.
 *
 * This function takes care of converting from MSB to LSB as necessary.
 *
 * \return CMD4Hash class.
 *
 * \sa CECTag(ec_tagname_t, const CMD4Hash&)
 */

/*!
 * \fn CECTag *CECTag::GetTagByIndex(size_t index) const
 *
 * \brief Finds the indexth child tag.
 *
 * \param index 0-based index, 0 <= \e index < GetTagCount()
 *
 * \return The child tag, or NULL if index out of range.
 */

/*!
 * \fn CECTag *CECTag::GetTagByIndexSafe(size_t index) const
 *
 * \brief Finds the indexth child tag.
 *
 * \param index 0-based index, 0 <= \e index < GetTagCount()
 *
 * \return The child tag, or a special null-valued tag if index out of range.
 */

/*!
 * \fn size_t CECTag::GetTagCount(void) const
 *
 * \brief Returns the number of child tags.
 *
 * \return The number of child tags.
 */

/*!
 * \fn const void *CECTag::GetTagData(void) const
 *
 * \brief Returns a pointer to the TAG DATA.
 *
 * \return A pointer to the TAG DATA. (As specified with the data field of the constructor.)
 */

/*!
 * \fn uint16 CECTag::GetTagDataLen(void) const
 *
 * \brief Returns the length of the data buffer.
 *
 * \return The length of the data buffer.
 */

/*!
 * \fn ec_tagname_t CECTag::GetTagName(void) const
 *
 * \brief Returns TAGNAME.
 *
 * \return The name of the tag.
 */

/*!
 * \fn wxString CECTag::GetStringData(void) const
 *
 * \brief Returns the string data of the tag.
 *
 * Returns a wxString created from TAGDATA. It is automatically
 * converted from UTF-8 to the internal application encoding.
 * Should be used with care (only on tags created with the
 * CECTag(ec_tagname_t, const wxString&) constructor),
 * because it does not perform any check to see if the tag really contains a
 * string object.
 *
 * \return The string data of the tag.
 *
 * \sa CECTag(ec_tagname_t, const wxString&)
 */

/*!
 * \fn uint8 CECTag::GetInt(void) const
 *
 * \brief Returns the uint8 data of the tag.
 *
 * This function takes care of the endianness problems with numbers.
 *
 * \return The uint8 data of the tag.
 *
 * \sa CECTag(ec_tagname_t, uint8)
 */

/*!
 * \fn uint16 CECTag::GetInt(void) const
 *
 * \brief Returns the uint16 data of the tag.
 *
 * This function takes care of the endianness problems with numbers.
 *
 * \return The uint16 data of the tag.
 *
 * \sa CECTag(ec_tagname_t, uint16)
 */

/*!
 * \fn uint32 CECTag::GetInt(void) const
 *
 * \brief Returns the uint32 data of the tag.
 *
 * This function takes care of the endianness problems with numbers.
 *
 * \return The uint32 data of the tag.
 *
 * \sa CECTag(ec_tagname_t, uint32)
 */

/*!
 * \fn uint64 CECTag::GetInt(void) const
 *
 * \brief Returns the uint64 data of the tag.
 *
 * This function takes care of the endianness problems with numbers.
 *
 * \return The uint64 data of the tag.
 *
 * \sa CECTag(ec_tagname_t, uint64)
 */

std::atomic<uint32> CECID::s_IDCounter{ 0 };

// File_checked_for_headers
