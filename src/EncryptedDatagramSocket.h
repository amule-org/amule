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

#ifndef ENCRYPTEDDATAGRAMSOCKET_H
#define ENCRYPTEDDATAGRAMSOCKET_H

#include "NetworkAddress.h"
#include "Proxy.h"
#include "Types.h"

class CEncryptedDatagramSocket : public CDatagramSocketProxy
{
public:
	CEncryptedDatagramSocket(amuleIPV4Address &address,
		muleSocketFlags flags,
		const CProxyData *proxyData,
		CMuleUDPSocket *handler,
		// Opt-in to the dual-stack IPv6 wildcard bind; false (the default) keeps the requested
		// family.
		bool allowIPv6Widening = false);
	virtual ~CEncryptedDatagramSocket();

	// TODO: Make protected once the UDP socket is again its own class.
	//! ed2kKeyOnly skips the Kad keys: the ed2k key is the one a sender derives from its own IPv4.
	static int DecryptReceivedClient(uint8_t *bufIn,
		int bufLen,
		uint8_t **bufOut,
		uint32_t ip,
		uint32_t *receiverVerifyKey,
		uint32_t *senderVerifyKey,
		bool ed2kKeyOnly = false);
	//! The same for a datagram source of either family. An IPv4 source (mapped included) takes the
	//! 23-byte key and every try the uint32_t overload does. A global unicast IPv6 source tries only
	//! the ed2k key, from the 35-byte layout, and never a Kad key; any other IPv6 source, or an absent
	//! one, derives nothing and the datagram comes back undecoded.
	static int DecryptReceivedClient(uint8_t *bufIn,
		int bufLen,
		uint8_t **bufOut,
		const CNetworkAddress &source,
		uint32_t *receiverVerifyKey,
		uint32_t *senderVerifyKey,
		bool ed2kKeyOnly = false);
	static int EncryptSendClient(uint8_t **buf,
		int bufLen,
		const uint8_t *clientHashOrKadID,
		bool kad,
		uint32_t receiverVerifyKey,
		uint32_t senderVerifyKey,
		uint32_t keyIP = 0);
	//! EncryptSendClient() for an ed2k datagram to an IPv6 peer: the same header (marker rules,
	//! random key part, MAGICVALUE_UDP_SYNC_CLIENT, padding), keyed with the 35-byte layout over
	//! @a ownAddress, our own advertised IPv6, which the receiver derives from the datagram's source.
	//! Never Kad. Returns 0, leaving *buf untouched, when @a ownAddress cannot key (not a global
	//! unicast IPv6, or scoped): the caller must not send the datagram plain in its place.
	static int EncryptSendClientIPv6(
		uint8_t **buf, int bufLen, const uint8_t *clientHash, const CNetworkAddress &ownAddress);

	static int DecryptReceivedServer(
		uint8_t *pbyBufIn, int nBufLen, uint8_t **ppbyBufOut, uint32_t dwBaseKey, uint32_t dbgIP);
	static int EncryptSendServer(uint8_t **ppbyBuf, int nBufLen, uint32_t dwBaseKey);

private:
	//! Shared body of the two EncryptSendClient(). A non-null ipv6Own selects the 35-byte ed2k key and
	//! keyIP is then ignored; 0 comes back, *buf untouched, when that key cannot be built.
	static int EncryptSendClientImpl(uint8_t **buf,
		int bufLen,
		const uint8_t *clientHashOrKadID,
		bool kad,
		uint32_t receiverVerifyKey,
		uint32_t senderVerifyKey,
		uint32_t keyIP,
		const CNetworkAddress *ipv6Own);
	//! Shared body. A non-null ipv6Source selects the IPv6 path and ip is then ignored.
	static int DecryptReceivedClientImpl(uint8_t *bufIn,
		int bufLen,
		uint8_t **bufOut,
		uint32_t ip,
		const CNetworkAddress *ipv6Source,
		uint32_t *receiverVerifyKey,
		uint32_t *senderVerifyKey,
		bool ed2kKeyOnly);
};

#endif
