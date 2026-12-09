//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2004-2011 Marcelo Roberto Jimenez ( phoenix@amule.org )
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

#ifndef PROXY_H
#define PROXY_H

#include "amuleIPV4Address.h" // For amuleIPV4address
#include "StateMachine.h"     // For CStateMachine
#include "LibSocket.h"
#include "ArchSpecific.h"
#include "NetworkAddress.h"

#include <cstring>

#include <wx/wx.h>
#include <wx/socket.h>

/******************************************************************************/

/*
 * SOCKS4, per "SOCKS: A protocol for TCP proxy across firewalls"
 * (amule-root/docs/socks4.protocol).
 */
const unsigned char SOCKS4_VERSION = 0x04;

const unsigned char SOCKS4_CMD_CONNECT = 0x01;
const unsigned char SOCKS4_CMD_BIND = 0x02;

const unsigned char SOCKS4_REPLY_CODE = 0;
const unsigned char SOCKS4_REPLY_GRANTED = 90;
const unsigned char SOCKS4_REPLY_FAILED = 91;
const unsigned char SOCKS4_REPLY_FAILED_NO_IDENTD = 92;
const unsigned char SOCKS4_REPLY_FAILED_DIFFERENT_USERIDS = 93;

/*
 * SOCKS5, per RFC-1928 (SOCKS Protocol Version 5) and RFC-1929 (username/password
 * authentication). For the future: RFC-1961 (GSS-API authentication), RFC-1508/1509 (GSS-API and
 * its C bindings).
 */

const unsigned char SOCKS5_VERSION = 0x05;

const unsigned char SOCKS5_AUTH_METHOD_NO_AUTH_REQUIRED = 0x00;
const unsigned char SOCKS5_AUTH_METHOD_GSSAPI = 0x01;
const unsigned char SOCKS5_AUTH_METHOD_USERNAME_PASSWORD = 0x02;
const unsigned char SOCKS5_AUTH_METHOD_NO_ACCEPTABLE_METHODS = 0xFF;

const unsigned char SOCKS5_AUTH_VERSION_USERNAME_PASSWORD = 0x01;

const unsigned char SOCKS5_CMD_CONNECT = 0x01;
const unsigned char SOCKS5_CMD_BIND = 0x02;
const unsigned char SOCKS5_CMD_UDP_ASSOCIATE = 0x03;

const unsigned char SOCKS5_RSV = 0x00;

const unsigned char SOCKS5_ATYP_IPV4_ADDRESS = 0x01;
const unsigned char SOCKS5_ATYP_DOMAINNAME = 0x03;
const unsigned char SOCKS5_ATYP_IPV6_ADDRESS = 0x04;

const unsigned char SOCKS5_REPLY_SUCCEED = 0x00;
const unsigned char SOCKS5_REPLY_GENERAL_SERVER_FAILURE = 0x01;
const unsigned char SOCKS5_REPLY_CONNECTION_NOT_ALLOWED = 0x02;
const unsigned char SOCKS5_REPLY_NETWORK_UNREACHABLE = 0x03;
const unsigned char SOCKS5_REPLY_HOST_UNREACHABLE = 0x04;
const unsigned char SOCKS5_REPLY_CONNECTION_REFUSED = 0x05;
const unsigned char SOCKS5_REPLY_TTL_EXPIRED = 0x06;
const unsigned char SOCKS5_REPLY_COMMAND_NOT_SUPPORTED = 0x07;
const unsigned char SOCKS5_REPLY_ATYP_NOT_SUPPORTED = 0x08;

// CProxyType

/* These constants must match the integer values saved in the configuration file. DO NOT CHANGE
 * THIS ORDER! */
enum CProxyType
{
	PROXY_NONE = -1,
	PROXY_SOCKS5,
	PROXY_SOCKS4,
	PROXY_HTTP,
	PROXY_SOCKS4a
};

// CProxyData
/// Holds information about the proxy server to be used.
class CProxyData
{
public:
	CProxyData();
	/**
	 * @param proxyEnable Whether proxy is enabled.
	 * @param proxyType The type of the proxy server.
	 * @param proxyHostName The proxy host name or IP address.
	 * @param proxyPort The proxy port number.
	 * @param enablePassword Whether authentication should be performed.
	 * @param userName The user name to authenticate with.
	 * @param password The password to authenticate with.
	 */
	CProxyData(bool proxyEnable,
		CProxyType proxyType,
		const wxString &proxyHostName,
		unsigned short proxyPort,
		bool enablePassword,
		const wxString &userName,
		const wxString &password);
	/// Clears the object contents.
	void Clear();

public:
	bool m_proxyEnable;
	CProxyType m_proxyType;
	wxString m_proxyHostName;
	unsigned short m_proxyPort;
	bool m_enablePassword;
	wxString m_userName;
	wxString m_password;
};

// CProxyStateMachine
/* A little bigger than the UDP buffer aMule uses; the proxy protocol needs far less, and 1024
 * would do. For reference, the default ethernet MTU less Eth-II/IP/UDP overhead is 1472 bytes. It
 * would be more efficient if the final object were under a page (4096 bytes).
 */
const unsigned int PROXY_BUFFER_SIZE = 5 * 1024;

enum CProxyCommand
{
	PROXY_CMD_CONNECT,
	PROXY_CMD_BIND,
	PROXY_CMD_UDP_ASSOCIATE
};

enum CProxyState
{
	PROXY_STATE_START = 0,
	PROXY_STATE_END = 1
};

/**
 * Ancestor of all proxy classes: does the common work a proxy class must do and provides the
 * necessary variables.
 */
class CProxyStateMachine : public CStateMachine
{
public:
	/**
	 * @param name The name of the state machine, for debug messages only.
	 * @param max_states The maximum number of states this machine will have.
	 * @param proxyData The necessary proxy information.
	 * @param cmd The type of proxy command to run.
	 */
	CProxyStateMachine(
		wxString name, const unsigned int max_states, const CProxyData &proxyData, CProxyCommand cmd);
	virtual ~CProxyStateMachine();
	/**
	 * Adds a small string to state machine name @a s, containing the proxy command @a cmd.
	 */
	static wxString &NewName(wxString &s, CProxyCommand cmd);

	/* Interface */
	bool Start(const amuleIPV4Address &peerAddress, CLibSocket *proxyClientSocket);
	t_sm_state HandleEvent(t_sm_event event);
	void AddDummyEvent();
	void ReactivateSocket();
	char *GetBuffer() { return m_buffer; }
	amuleIPV4Address &GetProxyBoundAddress(void) const { return *m_proxyBoundAddress; }
	unsigned char GetLastReply(void) const { return m_lastReply; }
	bool IsEndState() const { return GetState() == PROXY_STATE_END; }

protected:
	uint32 ProxyWrite(CLibSocket &socket, const void *buffer, wxUint32 nbytes);
	uint32 ProxyRead(CLibSocket &socket, void *buffer);
	bool CanReceive() const;
	bool CanSend() const;
	// Initialized at constructor
	const CProxyData &m_proxyData;
	CProxyCommand m_proxyCommand;
	// Member variables
	char m_buffer[PROXY_BUFFER_SIZE];
	bool m_isLost;
	bool m_isConnected;
	bool m_canReceive;
	bool m_canSend;
	bool m_ok;
	unsigned int m_lastRead;
	int m_lastError;
	// Will be initialized at Start()
	amuleIPV4Address *m_peerAddress;
	CLibSocket *m_proxyClientSocket;
	amuleIPV4Address *m_proxyBoundAddress;
	amuleIPV4Address m_proxyBoundAddressIPV4;
	// wxIPV6address		m_proxyBoundAddressIPV6;
	// Temporary variables
	unsigned char m_lastReply;
	unsigned int m_packetLength;
};

// CSocks5StateMachine
class CSocks5StateMachine;
typedef void (CSocks5StateMachine::*Socks5StateProcessor)(bool entry);
class CSocks5StateMachine : public CProxyStateMachine
{
private:
	static const unsigned int SOCKS5_MAX_STATES = 14;

	enum Socks5State
	{
		SOCKS5_STATE_START = PROXY_STATE_START,
		SOCKS5_STATE_END = PROXY_STATE_END,
		SOCKS5_STATE_SEND_QUERY_AUTHENTICATION_METHOD,
		SOCKS5_STATE_RECEIVE_AUTHENTICATION_METHOD,
		SOCKS5_STATE_PROCESS_AUTHENTICATION_METHOD,
		SOCKS5_STATE_SEND_AUTHENTICATION_GSSAPI,
		SOCKS5_STATE_RECEIVE_AUTHENTICATION_GSSAPI,
		SOCKS5_STATE_PROCESS_AUTHENTICATION_GSSAPI,
		SOCKS5_STATE_SEND_AUTHENTICATION_USERNAME_PASSWORD,
		SOCKS5_STATE_RECEIVE_AUTHENTICATION_USERNAME_PASSWORD,
		SOCKS5_STATE_PROCESS_AUTHENTICATION_USERNAME_PASSWORD,
		SOCKS5_STATE_SEND_COMMAND_REQUEST,
		SOCKS5_STATE_RECEIVE_COMMAND_REPLY,
		SOCKS5_STATE_PROCESS_COMMAND_REPLY
	};

public:
	/* Constructor */
	CSocks5StateMachine(const CProxyData &proxyData, CProxyCommand proxyCommand);
	void process_state(t_sm_state state, bool entry);
	t_sm_state next_state(t_sm_event event);

private:
	/* State Processors */
	void process_start(bool entry);
	void process_send_query_authentication_method(bool entry);
	void process_receive_authentication_method(bool entry);
	void process_process_authentication_method(bool entry);
	void process_send_authentication_gssapi(bool entry);
	void process_receive_authentication_gssapi(bool entry);
	void process_process_authentication_gssapi(bool entry);
	void process_send_authentication_username_password(bool entry);
	void process_receive_authentication_username_password(bool entry);
	void process_process_authentication_username_password(bool entry);
	void process_send_command_request(bool entry);
	void process_receive_command_reply(bool entry);
	void process_process_command_reply(bool entry);
	void process_end(bool entry);
	/* Private Vars */
	Socks5StateProcessor m_process_state[SOCKS5_MAX_STATES];
	wxString m_state_name[SOCKS5_MAX_STATES];
};

// CSocks4StateMachine
class CSocks4StateMachine;
typedef void (CSocks4StateMachine::*Socks4StateProcessor)(bool entry);
class CSocks4StateMachine : public CProxyStateMachine
{
private:
	static const unsigned int SOCKS4_MAX_STATES = 5;

	enum Socks4State
	{
		SOCKS4_STATE_START = PROXY_STATE_START,
		SOCKS4_STATE_END = PROXY_STATE_END,
		SOCKS4_STATE_SEND_COMMAND_REQUEST,
		SOCKS4_STATE_RECEIVE_COMMAND_REPLY,
		SOCKS4_STATE_PROCESS_COMMAND_REPLY
	};

public:
	/* Constructor */
	CSocks4StateMachine(const CProxyData &proxyData, CProxyCommand proxyCommand);
	void process_state(t_sm_state state, bool entry);
	t_sm_state next_state(t_sm_event event);

private:
	/* State Processors */
	void process_start(bool entry);
	void process_send_command_request(bool entry);
	void process_receive_command_reply(bool entry);
	void process_process_command_reply(bool entry);
	void process_end(bool entry);
	/* Private Vars */
	Socks4StateProcessor m_process_state[SOCKS4_MAX_STATES];
	wxString m_state_name[SOCKS4_MAX_STATES];
};

// CHttpStateMachine
class CHttpStateMachine;
typedef void (CHttpStateMachine::*HttpStateProcessor)(bool entry);
class CHttpStateMachine : public CProxyStateMachine
{
private:
	static const unsigned int HTTP_MAX_STATES = 5;

	enum HttpState
	{
		HTTP_STATE_START = PROXY_STATE_START,
		HTTP_STATE_END = PROXY_STATE_END,
		HTTP_STATE_SEND_COMMAND_REQUEST,
		HTTP_STATE_RECEIVE_COMMAND_REPLY,
		HTTP_STATE_PROCESS_COMMAND_REPLY
	};

public:
	/* Constructor */
	CHttpStateMachine(const CProxyData &proxyData, CProxyCommand proxyCommand);
	void process_state(t_sm_state state, bool entry);
	t_sm_state next_state(t_sm_event event);

private:
	/* State Processors */
	void process_start(bool entry);
	void process_send_command_request(bool entry);
	void process_receive_command_reply(bool entry);
	void process_process_command_reply(bool entry);
	void process_end(bool entry);
	/* Private Vars */
	HttpStateProcessor m_process_state[HTTP_MAX_STATES];
	wxString m_state_name[HTTP_MAX_STATES];
};

// CProxySocket

class CDatagramSocketProxy;

class CProxySocket : public CLibSocket
{
	friend class CProxyEventHandler;

public:
	/* Constructor */
	CProxySocket(muleSocketFlags flags = MULE_SOCKET_NONE,
		const CProxyData *proxyData = NULL,
		CProxyCommand proxyCommand = PROXY_CMD_CONNECT,
		CDatagramSocketProxy *udpSocket = NULL);

	/* Destructor */
	~CProxySocket();

	// Asio mode
	virtual void OnProxyEvent(int evt);

	/* Interface */
	void SetProxyData(const CProxyData *proxyData);
	bool GetUseProxy() const { return m_useProxy; }
	const amuleIPV4Address &GetProxyAddress() const { return m_proxyAddress; }
	char *GetBuffer() { return m_proxyStateMachine->GetBuffer(); }
	amuleIPV4Address &GetProxyBoundAddress(void) const
	{
		return m_proxyStateMachine->GetProxyBoundAddress();
	}
	bool Start(const amuleIPV4Address &peerAddress);
	bool ProxyIsCapableOf(CProxyCommand proxyCommand) const;
	bool ProxyNegotiationIsOver() const { return m_proxyStateMachine->IsEndState(); }
	CDatagramSocketProxy *GetUDPSocket() const { return m_udpSocket; }

private:
	bool m_useProxy;
	CProxyData m_proxyData;
	amuleIPV4Address m_proxyAddress;
	CProxyStateMachine *m_proxyStateMachine;
	CDatagramSocketProxy *m_udpSocket;
};

// CSocketClientProxy

class CSocketClientProxy : public CProxySocket
{
private:
	bool Connect(const wxSockAddress &, bool = true) { return false; }

public:
	/* Constructor */
	CSocketClientProxy(muleSocketFlags flags = MULE_SOCKET_NONE, const CProxyData *proxyData = NULL);

	/* Interface */
	bool Connect(amuleIPV4Address &address, bool wait);
#ifdef ENABLE_IPV6
	bool ConnectIPv6(const CNetworkAddress &target, uint16 port, bool wait);
#endif
	uint32 Read(void *buffer, wxUint32 nbytes);
	uint32 Write(const void *buffer, wxUint32 nbytes);

private:
	wxMutex m_socketLocker;
};

// CSocketServerProxy

class CSocketServerProxy : public CLibSocketServer
{
public:
	/* Constructor */
	CSocketServerProxy(amuleIPV4Address &address,
		muleSocketFlags flags = MULE_SOCKET_NONE,
		const CProxyData *proxyData = nullptr,
		ListenerFamilies families = ListenerFamilies::FromAddress);

private:
	wxMutex m_socketLocker;
};

// CDatagramSocketProxy

enum UDPOperation
{
	UDP_OPERATION_NONE,
	UDP_OPERATION_RECV_FROM,
	UDP_OPERATION_SEND_TO
};

const unsigned int PROXY_UDP_OVERHEAD_IPV4 = 10;
const unsigned int PROXY_UDP_OVERHEAD_DOMAIN_NAME = 262;
const unsigned int PROXY_UDP_OVERHEAD_IPV6 = 22;
// Domain-name headers are refused, so the IPv6 form is the widest one accepted.
const unsigned int PROXY_UDP_MAXIMUM_OVERHEAD = PROXY_UDP_OVERHEAD_IPV6;

/** Decode one SOCKS5 UDP datagram without socket state.
 *
 * Here rather than in its own header because it reads the ATYP and overhead constants above, which
 * the TCP handshake in Proxy.cpp also uses, and because RecvFrom() below already puts
 * CNetworkAddress in this header's interface. A separate header would have to include this one to
 * reach the constants, so it would move the code without moving the dependency.
 *
 * Invalid headers clear the source and port and leave the output buffer untouched.
 * Valid empty payloads still publish the source. An all-zero IPv6 source (ATYP 4) comes back
 * absent, while an ATYP 1 0.0.0.0 stays present; the receive path drops an absent source.
 * Input and output must not overlap.
 */
inline uint32 ParseSocks5UDPDatagram(const char *packet,
	uint32 available,
	CNetworkAddress &addr,
	uint16 &port,
	void *payload,
	uint32 capacity)
{
	addr = CNetworkAddress::Absent();
	port = 0;
	unsigned int offset = 0;
	if (available >= 4 && packet[0] == 0 && packet[1] == 0 && packet[2] == 0) {
		if (packet[3] == SOCKS5_ATYP_IPV4_ADDRESS && available >= PROXY_UDP_OVERHEAD_IPV4) {
			offset = PROXY_UDP_OVERHEAD_IPV4;
			addr = CNetworkAddress::FromIPv4NetworkOrder(PeekUInt32(packet + 4));
		} else if (packet[3] == SOCKS5_ATYP_IPV6_ADDRESS && available >= PROXY_UDP_OVERHEAD_IPV6) {
			offset = PROXY_UDP_OVERHEAD_IPV6;
			addr = CNetworkAddress::FromIPv6Bytes(reinterpret_cast<const uint8_t *>(packet + 4))
				       .Unmapped();
		}
	}
	if (!offset) {
		return 0;
	}
	port = ENDIAN_NTOHS(RawPeekUInt16(packet + offset - 2));
	const uint32 length = available - offset > capacity ? capacity : available - offset;
	if (length) {
		std::memcpy(payload, packet + offset, length);
	}
	return length;
}

/** Offset of the port in a SOCKS5 command reply, or 0 when the reply is truncated or its bound
 * address cannot be used here (IPv6 or an unknown type).
 */
inline unsigned int Socks5ReplyPortOffset(const char *reply, uint32 available)
{
	unsigned int portOffset = 0;
	if (available >= 5 && reply[3] == SOCKS5_ATYP_IPV4_ADDRESS) {
		portOffset = 8;
	} else if (available >= 5 && reply[3] == SOCKS5_ATYP_DOMAINNAME) {
		portOffset = 5 + static_cast<unsigned char>(reply[4]);
	}
	return portOffset && available >= portOffset + 2 ? portOffset : 0;
}

/** Whether a SOCKS5 command reply grants the request. BND.ADDR may be 0.0.0.0: RFC 1928 allows it,
 * and OpenSSH's `ssh -D` always sends it. A UDP ASSOCIATE needs an IPv4 one, since datagrams go to
 * it, and resolving a name the server chose would block the event loop.
 */
inline bool Socks5CommandReplyOk(const char *reply, uint32 available, bool udpAssociate)
{
	return Socks5ReplyPortOffset(reply, available) && reply[0] == SOCKS5_VERSION &&
	       reply[1] == SOCKS5_REPLY_SUCCEED && (!udpAssociate || reply[3] == SOCKS5_ATYP_IPV4_ADDRESS);
}

/** Whether a SOCKS4 command reply grants the request. DSTPORT and DSTIP are not checked: the client
 * ignores them in a CONNECT reply, the only command aMule sends over SOCKS4, and Tor sends both as
 * zero.
 */
inline bool Socks4CommandReplyOk(const char *reply, uint32 available)
{
	return available >= 8 && reply[0] == SOCKS4_REPLY_CODE && reply[1] == SOCKS4_REPLY_GRANTED;
}

/** Where relayed datagrams come from. RFC 1928 leaves BND.ADDR unspecified to mean "the address
 * you reached the proxy at", so pinning the port alone would accept any host.
 */
inline CNetworkAddress Socks5ExpectedRelay(const CNetworkAddress &bound, const CNetworkAddress &proxy)
{
	return bound.IsUnspecified() ? proxy : bound;
}

/** Whether a datagram came from the relay named in the UDP ASSOCIATE reply. An unspecified
 * relay address (0.0.0.0) pins only the port.
 */
inline bool IsFromSocks5Relay(
	const CNetworkAddress &source, uint16 sourcePort, const CNetworkAddress &relay, uint16 relayPort)
{
	return source.IsPresent() && sourcePort == relayPort &&
	       (relay.IsUnspecified() || source.Unmapped() == relay.Unmapped());
}

class CDatagramSocketProxy : public CLibUDPSocket
{
public:
	/* Constructor */
	CDatagramSocketProxy(amuleIPV4Address &address,
		muleSocketFlags flags,
		const CProxyData *proxyData,
		CMuleUDPSocket *handler,
		// Opt-in to the dual-stack IPv6 wildcard bind; false (the default) keeps the requested
		// family.
		bool allowIPv6Widening = false);

	/* Destructor */
	~CDatagramSocketProxy();

	/* Interface */
	void SetUDPSocketOk() { m_udpSocketOk = true; }

	/* wxDatagramSocket Interface */
	virtual uint32 RecvFrom(CNetworkAddress &addr, uint16 &port, void *buf, uint32 nBytes);
	virtual uint32 SendTo(const amuleIPV4Address &addr, const void *buf, uint32 nBytes);

private:
	// Where datagrams are relayed through: the UDP ASSOCIATE reply's bound address, or the proxy's
	// own when that was unspecified.
	amuleIPV4Address RelayAddress() const;

	bool m_udpSocketOk;
	CProxySocket m_proxyTCPSocket;
	enum UDPOperation m_lastUDPOperation;
	unsigned int m_lastUDPOverhead;
	wxMutex m_socketLocker;
};

/******************************************************************************/

#endif /* PROXY_H */

// File_checked_for_headers
