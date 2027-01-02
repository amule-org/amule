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

// Client to Server communication

#ifndef SERVERSOCKET_H
#define SERVERSOCKET_H

#include "EMSocket.h" // Needed for CEMSocket
#include "ServerConnect.h"
#ifdef ENABLE_IPV6
#include "NetworkAddress.h" // Needed for CNetworkAddress
#include <algorithm>
#include <unordered_set>
#include <vector>
#endif
#include "OfferFilesPolicy.h"
#include "ServerPortRecheck.h"

// CServerSocket

class CServer;

class CServerSocket : public CEMSocket
{
	friend class CServerConnect;

public:
	CServerSocket(CServerConnect *in_serverconnect, const CProxyData *ProxyData = NULL);
	virtual ~CServerSocket();

	void ConnectToServer(CServer *server, bool bNoCrypt = false);
	sint8 GetConnectionState() const { return connectionstate; }
	uint64 GetLastTransmission() const { return m_dwLastTransmission; }
	wxString info;

	void OnClose(int nErrorCode) override;
	void OnConnect(int nErrorCode) override;
	void OnReceive(int nErrorCode) override;
	void OnError(int nErrorCode) override;
	bool PacketReceived(CPacket *packet) override;

	// Server control traffic is not subject to the global download bandwidth budget -- search,
	// source and MOTD packets are tiny and latency-sensitive.
	bool IsDownloadThrottled() const override { return false; }
	void SendPacket(CPacket *packet,
		bool delpacket = true,
		bool controlpacket = true,
		uint32 actualPayloadSize = 0) override;
	bool TrySendPacket(CPacket *packet,
		bool delpacket = true,
		bool controlpacket = true,
		uint32 actualPayloadSize = 0);
	bool IsSolving() const { return m_IsSolving; };
	void OnHostnameResolved(uint32 ip);
	CServer *GetServerConnected() const { return serverconnect->GetCurrentServer(); }

	uint32 GetServerIP() const;
	const COfferFilesAdvertisement *GetOfferFilesAdvertisement() const
	{
		return m_offerFilesPolicy.Get();
	}
	bool RequestedOfferFilesV1() const { return m_offerFilesPolicy.Requested(); }
	bool AwaitingOfferFilesAdvertisement() const { return m_offerFilesPolicy.AwaitingAdvertisement(); }
	bool CanPublishOfferFiles(uint64 now) const { return m_offerFilesPolicy.CanPublish(now); }
	COfferFilesPublication &GetOfferFilesPublication() { return m_offerFilesPublication; }
	// The port ConnectToServer() dialed: the obfuscation port, or GetConnPort(), which can be an
	// aux port rather than the advertised one.
	uint16 GetConnectPort() const { return m_connectPort; }
	// The server's ST_IPV6 (Absent unless announced as a global unicast address) and its
	// ST_NATT_IPV6 bits.
	const CNetworkAddress &GetServerIPv6() const { return m_serverIPv6; }
	uint8 GetNattIPv6Flags() const { return m_nattIPv6Flags; }
#ifdef ENABLE_NAT_TRAVERSAL
	// This login's ST_NATT_TOKEN, the key of the keepalive proof. It never goes on UDP.
	const std::optional<NatPunch::Hash> &GetNattSessionToken() const { return m_nattSessionToken; }
	// Set by ST_NATT_PROOF: each OP_NATT_KEEPALIVE then proves the token instead.
	bool UsesNattKeepaliveProof() const { return m_nattKeepaliveProof; }
	// The server takes a proof only with a counter above the last it accepted in this login.
	uint32 NextNattKeepaliveCounter() { return ++m_nattKeepaliveCounter; }
#endif

#ifdef ENABLE_IPV6
	// The IPv6 this connection last sent, by login or a later OP_IPV6_UPDATE; Absent after a
	// withdrawal.
	void SetLoginIPv6(const CNetworkAddress &address)
	{
		m_loginIPv6 = address;
		if (!address.IsPresent()) {
			// The server drops our opt-in with the address.
			m_ipv6CallbackOptedIn = false;
		}
		if (address.IsPresent() &&
			std::find(m_sentIPv6.begin(), m_sentIPv6.end(), address) == m_sentIPv6.end()) {
			if (m_sentIPv6.size() == MaxSentIPv6) {
				m_sentIPv6.erase(m_sentIPv6.begin());
			}
			m_sentIPv6.push_back(address);
		}
	}
	const CNetworkAddress &GetLoginIPv6() const { return m_loginIPv6; }
	// A pinhole opened in this session and no update answered it yet. Per session: a later login is
	// probed with the pinhole already open.
	void SetIPv6ReprobeWanted(bool wanted) { m_ipv6ReprobeWanted = wanted; }
	bool IsIPv6ReprobeWanted() const { return m_ipv6ReprobeWanted; }

	// Every IPv6 this server session advertised: the server sends no reply to OP_IPV6_UPDATE, so
	// an OP_FOUNDSOURCES built before a withdrawal or a renumber can still name a former one. It
	// is the own-record check in CPartFile::AddSources().
	const std::vector<CNetworkAddress> &GetSentIPv6() const { return m_sentIPv6; }

	// Sticky for the rest of this server session once any IPv6 was advertised on it, for the
	// same reason (0xFFFFFFFF is never a real source id).
	bool IsIPv6SentinelParsingOn() const { return !m_sentIPv6.empty(); }
	//! OP_IPV6_CALLBACK_OPTIN after an offer, once a session and again after a withdrawal.
	void TrySendIPv6CallbackOptIn();
	//! A source refused as not opted in is not asked again this session.
	void NoteIPv6CallbackDeclined(uint32 targetId)
	{
		if (m_ipv6CallbackDeclined.size() < MaxIPv6CallbackDeclined) {
			m_ipv6CallbackDeclined.insert(targetId);
		}
	}
	bool HasIPv6CallbackDeclined(uint32 targetId) const
	{
		return m_ipv6CallbackDeclined.count(targetId) != 0;
	}
#endif

private:
	bool ProcessPacket(const uint8_t *packet, uint32 size, int8 opcode);
	void SetConnectionState(sint8 newstate);
	CServerConnect *serverconnect;
	sint8 connectionstate;
	CServer *cur_server;
	bool m_bNoCrypt;
	bool headercomplete;
	int32 sizetoget;
	int32 sizereceived;
	char *rbuffer;
	bool m_bIsDeleting; // true: socket is already in deletion phase, don't destroy it in
			    // ::StopConnectionTry
	uint64 m_dwLastTransmission;

	bool m_IsSolving;
	COfferFilesConnectionPolicy m_offerFilesPolicy;
	COfferFilesPublication m_offerFilesPublication;
	uint16 m_connectPort = 0;
	CServerPortRecheck m_portRecheck;
	CNetworkAddress m_serverIPv6;
	uint8 m_nattIPv6Flags = 0;
#ifdef ENABLE_NAT_TRAVERSAL
	std::optional<NatPunch::Hash> m_nattSessionToken;
	bool m_nattKeepaliveProof = false;
	uint32 m_nattKeepaliveCounter = 0;
#endif
#ifdef ENABLE_IPV6
	CNetworkAddress m_loginIPv6;
	bool m_ipv6ReprobeWanted = false;
	// The server dials an advertised address at most 4 times a session, so few are ever sent.
	static constexpr std::size_t MaxSentIPv6 = 8;
	std::vector<CNetworkAddress> m_sentIPv6;
	bool m_ipv6CallbackOptedIn = false;
	// Past the cap, a declined source is asked again once per source reask time.
	static constexpr std::size_t MaxIPv6CallbackDeclined = 4096;
	std::unordered_set<uint32> m_ipv6CallbackDeclined;
#endif
};

#endif // SERVERSOCKET_H
// File_checked_for_headers
