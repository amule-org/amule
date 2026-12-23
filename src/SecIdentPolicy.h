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

#ifndef SECIDENTPOLICY_H
#define SECIDENTPOLICY_H

#include "MD4Hash.h"
#include "NetworkAddress.h"

namespace SecIdent
{
// v2's ChallengeIP is exactly four nonzero IPv4 bytes, never an IPv6 projection.
inline bool PeerIPv4(const CNetworkAddress &address, uint32_t &ip)
{
	ip = 0;
	return address.ToIPv4NetworkOrder(ip) && ip != 0;
}

/**
 * SecIdent v2 signs an IPv4 ChallengeIP that both ends must derive identically, so it is usable
 * only with a peer that has one. PeerIPv4 supplies that prerequisite at the wire boundary.
 *
 * An obligation for whatever adds IPv6 sockets: CLibSocket::GetPeerInt() must keep yielding zero
 * for a peer with no IPv4 endpoint. True now on both paths, the transport one through
 * ToIPv4NetworkOrderOrZero() and the asio one because SetIp() takes an amuleIPV4Address, and
 * widening the second is what dual stack does. Narrow a native IPv6 address to anything non-zero
 * and v2 is selected for a peer that cannot agree on the value, which fails verification with no
 * log line -- the failure this policy exists to prevent.
 */
enum Version
{
	Unavailable = 0,
	V1 = 1,
	V2 = 2
};

//! The address that decides v2: the live connection's peer when there is one, because a peer we
//! know by its IPv4 may have reached us over IPv6, and then it cannot see our IPv4.
inline CNetworkAddress PeerAddressForV2(const CNetworkAddress &socketPeer,
	const CNetworkAddress &userAddress,
	const CNetworkAddress &connectAddress)
{
	if (socketPeer.IsPresent()) {
		return socketPeer.Unmapped();
	}
	return userAddress.IsPresent() ? userAddress : connectAddress;
}

inline unsigned SupportedVersions(bool cryptoAvailable, bool hasPeerIPv4)
{
	return cryptoAvailable ? (hasPeerIPv4 ? V1 | V2 : V1) : Unavailable;
}

inline Version SignatureVersion(unsigned peerVersions, bool hasPeerIPv4)
{
	// Preserve the historical v1 preference, even on IPv4 connections.
	if (peerVersions & V1) {
		return V1;
	}
	return (hasPeerIPv4 && (peerVersions & V2)) ? V2 : Unavailable;
}
//! The v2 ChallengeIP a CRYPT_CIP_REMOTECLIENT signer used: our IPv4 as it sees us. @a ownIPAsSeen
//! is that address when known and not our public IP (a TCP/UDP split NAT), else 0. Without a
//! verified public IP, a HighID falls back to its ID and a LowID to whatever public IP it has.
inline uint32_t RemoteClientChallengeIP(
	uint32_t ownIPAsSeen, uint32_t verifiedPublicIP, uint32_t publicIP, bool lowID, uint32_t ed2kID)
{
	if (ownIPAsSeen != 0) {
		return ownIPAsSeen;
	}
	if (verifiedPublicIP == 0) {
		return lowID ? publicIP : ed2kID;
	}
	return publicIP;
}

//! One signature per peer address and connection: a repeat from the same address is not verified
//! again, so a peer cannot keep us busy with crypto. The first one is always verified, whatever the
//! address.
class SignatureAddressGuard
{
public:
	bool IsRepeat(const CNetworkAddress &address) const { return m_received && m_last == address; }
	//! A signature we could not bind to an endpoint must not block the peer's next attempt.
	void Note(const CNetworkAddress &address)
	{
		if (address.IsPresent()) {
			m_last = address;
			m_received = true;
		}
	}

private:
	CNetworkAddress m_last = CNetworkAddress::Absent();
	bool m_received = false;
};

//! The user hash that a client proved with its own signature, and the address it had then. The credits
//! keep that for a hash and an address only, so they hold for every client behind that address.
class ProvenIdentity
{
public:
	void Set(const CMD4Hash &hash, const CNetworkAddress &address)
	{
		m_hash = hash;
		m_address = address;
	}
	bool Is(const CMD4Hash &hash, const CNetworkAddress &address) const
	{
		return address.IsPresent() && m_address == address && m_hash == hash;
	}

private:
	CMD4Hash m_hash;
	CNetworkAddress m_address = CNetworkAddress::Absent();
};

//! Whether a peer is the client whose user hash it uses. Anyone can send a hash, so once we have
//! the client's public key, only its signature proves that.
enum class HashProof
{
	Given,
	Pending, //!< We asked for the signature, and it can still come.
	Missing
};

inline HashProof ProofOfHash(bool keyKnown, bool proven, bool signatureDue)
{
	if (!keyKnown || proven) {
		return HashProof::Given;
	}
	return signatureDue ? HashProof::Pending : HashProof::Missing;
}

//! Whether a friend entry moves to another client with the hash of the friend. A client that proved
//! its identity gives way only to one that did too.
inline bool FriendMovesTo(bool currentProven, bool otherProven)
{
	return otherProven || !currentProven;
}
} // namespace SecIdent

#endif // SECIDENTPOLICY_H
