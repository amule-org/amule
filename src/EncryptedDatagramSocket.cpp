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

/* Basic Obfuscated Handshake Protocol, UDP. See EncryptedStreamSocket.h.
 *
 * Common to all three: the first 1024 bytes are _NOT_ discarded for UDP keys, to save CPU time. The
 * handshake is encrypted with the keys below unless noted. Padding is currently unused for UDP, so
 * PaddingLen is 0, though lengths up to 16 bytes are acceptable.
 *
 * ED2K packets. Key creation client <-> client:
 *     A (outgoing): Sendkey    = Md5(<UserHashClientB 16><IPClientA 4><MagicValue91 1>
 *                                    <RandomKeyPartClientA 2>)  23
 *     B (incoming): Receivekey = the same 23 bytes.
 *     A sends: <SemiRandomNotProtocolMarker 7 bits[plain]><ED2K Marker 1 bit = 1>
 *              <RandomKeyPart 2[plain]><MagicValue 4><PaddingLen 1><RandomBytes PaddingLen%16>
 *
 * Server packets. Key creation client <-> server:
 *     A (client -> server): Sendkey    = Md5(<BaseKey 4><MagicValueClientServer 1>
 *                                            <RandomKeyPartClientA 2>)  7
 *     B (incoming):         Receivekey = Md5(<BaseKey 4><MagicValueServerClient 1>
 *                                            <RandomKeyPartClientA 2>)  7
 *     A sends: <SemiRandomNotProtocolMarker 1[plain]><RandomKeyPart 2[plain]><MagicValue 4>
 *              <PaddingLen 1><RandomBytes PaddingLen%16>
 *     Overhead: 8 bytes per UDP packet.
 *
 * KAD packets. Key creation client <-> client:
 *     A (outgoing): Sendkey    = Md5(<KadID 16><RandomKeyPartClientA 2>)  18
 *     B (incoming): Receivekey = the same 18 bytes.
 *     A sends: <SemiRandomNotProtocolMarker 7 bits[plain]><Kad Marker 1 bit = 0>
 *              <RandomKeyPart 2[plain]><MagicValue 4><PaddingLen 1><RandomBytes PaddingLen%16>
 *              <ReceiverVerifyKey 2><SenderVerifyKey 2>
 *     Overhead: 12 bytes per UDP packet.
 *
 * Security for basic obfuscation: random-looking packets, very limited protection against passive
 * eavesdropping on single packets.
 *
 * The UDP handshake is, for obvious reasons, no handshake at all: a different encryption method, or
 * better a different key, has to be negotiated over TCP. SemiRandomNotProtocolMarker is a byte
 * whose value differs from every protocol header byte -- a compromise, giving up complete
 * randomness and nice design for lower CPU usage. The Kad and ed2k markers are only indicators of
 * which possibility to try first, and are not to be trusted.
 */

#include "EncryptedDatagramSocket.h"
#include "amule.h"
#include "Logger.h"
#include "PeerAddressing.h"
#include "Preferences.h"
#include "RC4Encrypt.h"
#include "./kademlia/kademlia/Prefs.h"
#include "./kademlia/kademlia/Kademlia.h"
#include "RandomFunctions.h"
#include "Statistics.h"
#include "UdpObfuscationPolicy.h" // Needed for ClientUdpKeyIP

#include <array>

#include <protocol/Protocols.h>
#include <common/MD5Sum.h>

// random generator
#include "CryptoPP_Inc.h" // Needed for Crypto functions

#define CRYPT_HEADER_WITHOUTPADDING 8
#define MAGICVALUE_UDP 91
static_assert(MAGICVALUE_UDP == PeerAddressing::kEd2kUdpKeyMagic, "ed2k UDP key magic out of sync");
#define MAGICVALUE_UDP_SYNC_CLIENT 0x395F2EC1
#define MAGICVALUE_UDP_SYNC_SERVER 0x13EF24D5
#define MAGICVALUE_UDP_SERVERCLIENT 0xA5
#define MAGICVALUE_UDP_CLIENTSERVER 0x6B

CEncryptedDatagramSocket::CEncryptedDatagramSocket(amuleIPV4Address &address,
	muleSocketFlags flags,
	const CProxyData *proxyData,
	CMuleUDPSocket *handler,
	bool allowIPv6Widening)
: CDatagramSocketProxy(address, flags, proxyData, handler, allowIPv6Widening)
{
}

CEncryptedDatagramSocket::~CEncryptedDatagramSocket() {}

int CEncryptedDatagramSocket::DecryptReceivedClient(uint8_t *bufIn,
	int bufLen,
	uint8_t **bufOut,
	uint32_t ip,
	uint32_t *receiverVerifyKey,
	uint32_t *senderVerifyKey,
	bool ed2kKeyOnly)
{
	return DecryptReceivedClientImpl(
		bufIn, bufLen, bufOut, ip, nullptr, receiverVerifyKey, senderVerifyKey, ed2kKeyOnly);
}

int CEncryptedDatagramSocket::DecryptReceivedClient(uint8_t *bufIn,
	int bufLen,
	uint8_t **bufOut,
	const CNetworkAddress &source,
	uint32_t *receiverVerifyKey,
	uint32_t *senderVerifyKey,
	bool ed2kKeyOnly)
{
	// A mapped IPv4 source keys on its IPv4: it must never take the 35-byte layout.
	const CNetworkAddress peer = source.Unmapped();
	uint32_t ip = 0;
	if (peer.ToIPv4NetworkOrder(ip)) {
		return DecryptReceivedClientImpl(
			bufIn, bufLen, bufOut, ip, nullptr, receiverVerifyKey, senderVerifyKey, ed2kKeyOnly);
	}
	return DecryptReceivedClientImpl(
		bufIn, bufLen, bufOut, 0, &peer, receiverVerifyKey, senderVerifyKey, ed2kKeyOnly);
}

int CEncryptedDatagramSocket::DecryptReceivedClientImpl(uint8_t *bufIn,
	int bufLen,
	uint8_t **bufOut,
	uint32_t ip,
	const CNetworkAddress *ipv6Source,
	uint32_t *receiverVerifyKey,
	uint32_t *senderVerifyKey,
	bool ed2kKeyOnly)
{
	int result = bufLen;
	*bufOut = bufIn;

	if (receiverVerifyKey == NULL || senderVerifyKey == NULL) {
		wxFAIL;
		return result;
	}

	*receiverVerifyKey = 0;
	*senderVerifyKey = 0;

	if (result <= CRYPT_HEADER_WITHOUTPADDING /*|| !thePrefs.IsClientCryptLayerSupported()*/) {
		return result;
	}

	switch (bufIn[0]) {
	case OP_EMULEPROT:
	case OP_KADEMLIAPACKEDPROT:
	case OP_KADEMLIAHEADER:
	case OP_UDPRESERVEDPROT1:
	case OP_UDPRESERVEDPROT2:
	case OP_PACKEDPROT:
		return result; // no encrypted packet (see description on top)
	default:;
	}

	// IPv6 has the 35-byte ed2k key and nothing else: the key is derived once, from the datagram
	// source, and a source no sender could have keyed on yields none, so the datagram is left as
	// received rather than decoded with a key made of nothing.
	std::array<uint8_t, PeerAddressing::kEd2kUdpKeyIPv6Size> ipv6KeyData{};
	if (ipv6Source != nullptr &&
		!PeerAddressing::BuildEd2kUdpKeyDataIPv6(
			thePrefs::GetUserHash().GetHash(), *ipv6Source, bufIn + 1, ipv6KeyData)) {
		return result;
	}

	// might be an encrypted packet, try to decrypt
	CRC4EncryptableBuffer receivebuffer;
	uint32_t value = 0;
	// check the marker bit which type this packet could be and which key to test first, this is only an
	// indicator since old clients have it set random see the header for marker bits explanation
	uint8_t currentTry = ((bufIn[0] & 0x03) == 3) ? 1 : (bufIn[0] & 0x03);
	uint8_t tries;
	if (ed2kKeyOnly || ipv6Source != nullptr || Kademlia::CKademlia::GetPrefs() == nullptr) {
		// asked for, or kad never run: no point in checking anything except for ed2k encryption
		tries = 1;
		currentTry = 1;
	} else {
		tries = 3;
	}
	bool kad = false;
	do {
		receivebuffer.FullReset();
		tries--;
		MD5Sum md5;

		if (currentTry == 0) {
			// kad packet with NodeID as key
			kad = true;
			if (Kademlia::CKademlia::GetPrefs()) {
				uint8_t keyData[18];
				Kademlia::CKademlia::GetPrefs()->GetKadID().StoreCryptValue(
					(uint8_t *)&keyData);
				memcpy(keyData + 16, bufIn + 1, 2); // random key part sent from remote client
				md5.Calculate(keyData, sizeof(keyData));
			}
		} else if (currentTry == 1) {
			// ed2k packet
			kad = false;
			if (ipv6Source != nullptr) {
				md5.Calculate(ipv6KeyData.data(), ipv6KeyData.size());
			} else {
				// random key part sent from remote client
				const auto keyData = PeerAddressing::BuildEd2kUdpKeyDataIPv4(
					thePrefs::GetUserHash().GetHash(), ip, bufIn + 1);
				md5.Calculate(keyData.data(), keyData.size());
			}
		} else if (currentTry == 2) {
			// kad packet with ReceiverKey as key
			kad = true;
			if (Kademlia::CKademlia::GetPrefs()) {
				uint8_t keyData[6];
				PokeUInt32(keyData, Kademlia::CPrefs::GetUDPVerifyKey(ip));
				memcpy(keyData + 4, bufIn + 1, 2); // random key part sent from remote client
				md5.Calculate(keyData, sizeof(keyData));
			}
		} else {
			wxFAIL;
		}

		receivebuffer.SetKey(md5, true);
		receivebuffer.RC4Crypt(bufIn + 3, (uint8_t *)&value, sizeof(value));
		ENDIAN_SWAP_I_32(value);

		currentTry = (currentTry + 1) % 3;
	} while (value != MAGICVALUE_UDP_SYNC_CLIENT &&
		 tries > 0); // try to decrypt as ed2k as well as kad packet if needed (max 3 rounds)

	if (value == MAGICVALUE_UDP_SYNC_CLIENT) {
		// yup this is an encrypted packet

		uint8_t padLen;
		receivebuffer.RC4Crypt(bufIn + 7, (uint8_t *)&padLen, 1);
		result -= CRYPT_HEADER_WITHOUTPADDING;

		if (result <= padLen) {
			return bufLen; // pass through, let the Receivefunction do the errorhandling on this
				       // junk
		}

		if (padLen > 0) {
			receivebuffer.RC4Crypt(NULL, NULL, padLen);
		}

		result -= padLen;

		if (kad) {
			if (result <= 8) {
				return bufLen; // pass through, let the Receivefunction do the errorhandling
					       // on this junk;
			}
			// read the verify keys
			receivebuffer.RC4Crypt(bufIn + CRYPT_HEADER_WITHOUTPADDING + padLen,
				(uint8_t *)receiverVerifyKey,
				4);
			receivebuffer.RC4Crypt(bufIn + CRYPT_HEADER_WITHOUTPADDING + padLen + 4,
				(uint8_t *)senderVerifyKey,
				4);
			ENDIAN_SWAP_I_32(*receiverVerifyKey);
			ENDIAN_SWAP_I_32(*senderVerifyKey);
			result -= 8;
		}

		*bufOut = bufIn + (bufLen - result);

		receivebuffer.RC4Crypt((uint8_t *)*bufOut, (uint8_t *)*bufOut, result);
		theStats::AddDownOverheadCrypt(bufLen - result);
		return result; // done
	} else {
		return bufLen; // pass through, let the Receivefunction do the errorhandling on this junk
	}
}

// Encrypt a packet. Key used:
//   clientHashOrKadID != NULL                                 -> clientHashOrKadID
//   clientHashOrKadID == NULL && kad && receiverVerifyKey != 0 -> receiverVerifyKey
//   otherwise                                                  -> ASSERT
// An ed2k key mixes in keyIP, the IPv4 the receiver sees us at, or, when 0, our IP from the server or
// Kad (ClientUdpKeyIP()).
// Kad reaches here whatever the user's crypt layer preference says, because the receiver key a
// peer needs to prove our address travels in the header this writes.
int CEncryptedDatagramSocket::EncryptSendClient(uint8_t **buf,
	int bufLen,
	const uint8_t *clientHashOrKadID,
	bool kad,
	uint32_t receiverVerifyKey,
	uint32_t senderVerifyKey,
	uint32_t keyIP)
{
	keyIP = ClientUdpKeyIP(keyIP, theApp->GetPublicIP(true));
	wxASSERT(keyIP != 0 || kad);
	wxASSERT(kad || thePrefs::IsClientCryptLayerSupported());
	wxASSERT(clientHashOrKadID != NULL || receiverVerifyKey != 0);
	wxASSERT((receiverVerifyKey == 0 && senderVerifyKey == 0) || kad);

	return EncryptSendClientImpl(
		buf, bufLen, clientHashOrKadID, kad, receiverVerifyKey, senderVerifyKey, keyIP, nullptr);
}

// The IPv6 sibling: ed2k only, keyed on our own advertised IPv6 (see PeerAddressing::
// BuildEd2kUdpKeyDataIPv6()), which the receiver rebuilds from the source of our datagram.
int CEncryptedDatagramSocket::EncryptSendClientIPv6(
	uint8_t **buf, int bufLen, const uint8_t *clientHash, const CNetworkAddress &ownAddress)
{
	wxASSERT(thePrefs::IsClientCryptLayerSupported());
	wxASSERT(clientHash != nullptr);
	if (clientHash == nullptr) {
		return 0;
	}
	return EncryptSendClientImpl(buf, bufLen, clientHash, false, 0, 0, 0, &ownAddress);
}

int CEncryptedDatagramSocket::EncryptSendClientImpl(uint8_t **buf,
	int bufLen,
	const uint8_t *clientHashOrKadID,
	bool kad,
	uint32_t receiverVerifyKey,
	uint32_t senderVerifyKey,
	uint32_t keyIP,
	const CNetworkAddress *ipv6Own)
{
	uint8_t padLen = 0; // padding disabled for UDP currently
	const uint32_t cryptHeaderLen = padLen + CRYPT_HEADER_WITHOUTPADDING + (kad ? 8 : 0);
	uint32_t cryptedLen = bufLen + cryptHeaderLen;
	uint8_t *cryptedBuffer = new uint8_t[cryptedLen];
	bool kadRecvKeyUsed = false;

	uint16_t randomKeyPart = GetRandomUint16();
	CRC4EncryptableBuffer sendbuffer;
	MD5Sum md5;
	if (kad) {
		if ((clientHashOrKadID == NULL || CMD4Hash(clientHashOrKadID).IsEmpty()) &&
			receiverVerifyKey != 0) {
			kadRecvKeyUsed = true;
			uint8_t keyData[6];
			PokeUInt32(keyData, receiverVerifyKey);
			PokeUInt16(keyData + 4, randomKeyPart);
			md5.Calculate(keyData, sizeof(keyData));
		} else if (clientHashOrKadID != NULL && !CMD4Hash(clientHashOrKadID).IsEmpty()) {
			uint8_t keyData[18];
			md4cpy(keyData, clientHashOrKadID);
			PokeUInt16(keyData + 16, randomKeyPart);
			md5.Calculate(keyData, sizeof(keyData));
		} else {
			delete[] cryptedBuffer;
			wxFAIL;
			return bufLen;
		}
	} else if (ipv6Own != nullptr) {
		// The random part goes into the key as it goes into the header (offsets 1 and 2).
		uint8_t randomBytes[2];
		PokeUInt16(randomBytes, randomKeyPart);
		std::array<uint8_t, PeerAddressing::kEd2kUdpKeyIPv6Size> keyData{};
		if (!PeerAddressing::BuildEd2kUdpKeyDataIPv6(
			    clientHashOrKadID, *ipv6Own, randomBytes, keyData)) {
			delete[] cryptedBuffer;
			return 0;
		}
		md5.Calculate(keyData.data(), keyData.size());
	} else {
		uint8_t keyData[23];
		md4cpy(keyData, clientHashOrKadID);
		PokeUInt32(keyData + 16, keyIP);
		PokeUInt16(keyData + 21, randomKeyPart);
		keyData[20] = MAGICVALUE_UDP;
		md5.Calculate(keyData, sizeof(keyData));
	}

	sendbuffer.SetKey(md5, true);

	// create the semi random byte encryption header
	uint8_t semiRandomNotProtocolMarker = 0;
	int i;
	for (i = 0; i < 128; i++) {
		semiRandomNotProtocolMarker = GetRandomUint8();
		semiRandomNotProtocolMarker =
			kad ? (semiRandomNotProtocolMarker & 0xFE)
			    : (semiRandomNotProtocolMarker | 0x01); // set the ed2k/kad marker bit
		if (kad) {
			// set the ed2k/kad and nodeid/recvkey markerbit
			semiRandomNotProtocolMarker = kadRecvKeyUsed
							      ? ((semiRandomNotProtocolMarker & 0xFE) | 0x02)
							      : (semiRandomNotProtocolMarker & 0xFC);
		} else {
			// set the ed2k/kad marker bit
			semiRandomNotProtocolMarker = (semiRandomNotProtocolMarker | 0x01);
		}

		bool bOk = false;
		switch (semiRandomNotProtocolMarker) { // not allowed values
		case OP_EMULEPROT:
		case OP_KADEMLIAPACKEDPROT:
		case OP_KADEMLIAHEADER:
		case OP_UDPRESERVEDPROT1:
		case OP_UDPRESERVEDPROT2:
		case OP_PACKEDPROT:
			break;
		default:
			bOk = true;
		}

		if (bOk) {
			break;
		}
	}

	if (i >= 128) {
		// either we have _real_ bad luck or the randomgenerator is a bit messed up
		wxFAIL;
		semiRandomNotProtocolMarker = 0x01;
	}

	cryptedBuffer[0] = semiRandomNotProtocolMarker;
	PokeUInt16(cryptedBuffer + 1, randomKeyPart);

	uint32_t magicValue = ENDIAN_SWAP_32(MAGICVALUE_UDP_SYNC_CLIENT);
	sendbuffer.RC4Crypt((uint8_t *)&magicValue, cryptedBuffer + 3, 4);
	sendbuffer.RC4Crypt((uint8_t *)&padLen, cryptedBuffer + 7, 1);

	for (int j = 0; j < padLen; j++) {
		uint8_t byRand = (uint8_t)
			rand(); // they actually don't really need to be random, but it doesn't hurt either
		sendbuffer.RC4Crypt((uint8_t *)&byRand, cryptedBuffer + CRYPT_HEADER_WITHOUTPADDING + j, 1);
	}

	if (kad) {
		ENDIAN_SWAP_I_32(receiverVerifyKey);
		ENDIAN_SWAP_I_32(senderVerifyKey);
		sendbuffer.RC4Crypt((uint8_t *)&receiverVerifyKey,
			cryptedBuffer + CRYPT_HEADER_WITHOUTPADDING + padLen,
			4);
		sendbuffer.RC4Crypt((uint8_t *)&senderVerifyKey,
			cryptedBuffer + CRYPT_HEADER_WITHOUTPADDING + padLen + 4,
			4);
	}

	sendbuffer.RC4Crypt(*buf, cryptedBuffer + cryptHeaderLen, bufLen);
	delete[] *buf;
	*buf = cryptedBuffer;

	theStats::AddUpOverheadCrypt(cryptedLen - bufLen);
	return cryptedLen;
}

int CEncryptedDatagramSocket::DecryptReceivedServer(
	uint8_t *pbyBufIn, int nBufLen, uint8_t **ppbyBufOut, uint32_t dwBaseKey, uint32_t /*dbgIP*/)
{
	int nResult = nBufLen;
	*ppbyBufOut = pbyBufIn;

	if (nResult <= CRYPT_HEADER_WITHOUTPADDING || !thePrefs::IsServerCryptLayerUDPEnabled() ||
		dwBaseKey == 0) {
		return nResult;
	}

	if (pbyBufIn[0] == OP_EDONKEYPROT) {
		return nResult; // no encrypted packet (see description on top)
	}

	// might be an encrypted packet, try to decrypt
	uint8_t achKeyData[7];
	PokeUInt32(achKeyData, dwBaseKey);
	achKeyData[4] = MAGICVALUE_UDP_SERVERCLIENT;
	memcpy(achKeyData + 5, pbyBufIn + 1, 2); // random key part sent from remote server

	CRC4EncryptableBuffer receivebuffer;
	MD5Sum md5(achKeyData, sizeof(achKeyData));
	receivebuffer.SetKey(md5, true);

	uint32_t dwValue;
	receivebuffer.RC4Crypt(pbyBufIn + 3, (uint8_t *)&dwValue, sizeof(dwValue));
	ENDIAN_SWAP_I_32(dwValue);
	if (dwValue == MAGICVALUE_UDP_SYNC_SERVER) {
		// yup this is an encrypted packet
		uint8_t byPadLen;
		receivebuffer.RC4Crypt(pbyBufIn + 7, (uint8_t *)&byPadLen, 1);
		byPadLen &= 15;
		nResult -= CRYPT_HEADER_WITHOUTPADDING;

		if (nResult <= byPadLen) {
			// DebugLogError(_T("Invalid obfuscated UDP packet from ServerIP: %s, Paddingsize (%u)
			// larger than received bytes"), ipstr(dbgIP), byPadLen);
			return nBufLen; // pass through, let the Receivefunction do the errorhandling on this
					// junk
		}

		if (byPadLen > 0) {
			receivebuffer.RC4Crypt(NULL, NULL, byPadLen);
		}

		nResult -= byPadLen;
		*ppbyBufOut = pbyBufIn + (nBufLen - nResult);
		receivebuffer.RC4Crypt((uint8_t *)*ppbyBufOut, (uint8_t *)*ppbyBufOut, nResult);

		theStats::AddDownOverheadCrypt(nBufLen - nResult);
		return nResult; // done
	} else {
		// DebugLogWarning(_T("Obfuscated packet expected but magicvalue mismatch on UDP packet from
		// ServerIP: %s"), ipstr(dbgIP));
		return nBufLen; // pass through, let the Receivefunction do the errorhandling on this junk
	}
}

int CEncryptedDatagramSocket::EncryptSendServer(uint8_t **ppbyBuf, int nBufLen, uint32_t dwBaseKey)
{
	wxASSERT(thePrefs::IsServerCryptLayerUDPEnabled());
	wxASSERT(dwBaseKey != 0);

	uint16_t nRandomKeyPart = GetRandomUint16();

	uint8_t achKeyData[7];
	PokeUInt32(achKeyData, dwBaseKey);
	achKeyData[4] = MAGICVALUE_UDP_CLIENTSERVER;
	PokeUInt16(achKeyData + 5, nRandomKeyPart);
	MD5Sum md5(achKeyData, sizeof(achKeyData));
	CRC4EncryptableBuffer sendbuffer;
	sendbuffer.SetKey(md5, true);

	// create the semi random byte encryption header
	uint8_t bySemiRandomNotProtocolMarker = 0;
	int i;

	for (i = 0; i < 128; i++) {
		bySemiRandomNotProtocolMarker = GetRandomUint8();
		if (bySemiRandomNotProtocolMarker != OP_EDONKEYPROT) { // not allowed values
			break;
		}
	}

	if (i >= 128) {
		// either we have _real_ bad luck or the randomgenerator is a bit messed up
		wxFAIL;
		bySemiRandomNotProtocolMarker = 0x01;
	}

	uint8_t byPadLen = 0; // padding disabled for UDP currently
	uint32_t nCryptedLen = nBufLen + byPadLen + CRYPT_HEADER_WITHOUTPADDING;
	uint8_t *pachCryptedBuffer = new uint8_t[nCryptedLen];

	pachCryptedBuffer[0] = bySemiRandomNotProtocolMarker;
	PokeUInt16(pachCryptedBuffer + 1, nRandomKeyPart);

	uint32_t dwMagicValue = ENDIAN_SWAP_32(MAGICVALUE_UDP_SYNC_SERVER);
	sendbuffer.RC4Crypt((uint8_t *)&dwMagicValue, pachCryptedBuffer + 3, 4);

	sendbuffer.RC4Crypt((uint8_t *)&byPadLen, pachCryptedBuffer + 7, 1);

	for (int j = 0; j < byPadLen; j++) {
		uint8_t byRand = (uint8_t)
			rand(); // they actually don't really need to be random, but it doesn't hurt either
		sendbuffer.RC4Crypt(
			(uint8_t *)&byRand, pachCryptedBuffer + CRYPT_HEADER_WITHOUTPADDING + j, 1);
	}
	sendbuffer.RC4Crypt(*ppbyBuf, pachCryptedBuffer + CRYPT_HEADER_WITHOUTPADDING + byPadLen, nBufLen);
	delete[] *ppbyBuf;
	*ppbyBuf = pachCryptedBuffer;

	theStats::AddUpOverheadCrypt(nCryptedLen - nBufLen);
	return nCryptedLen;
}
