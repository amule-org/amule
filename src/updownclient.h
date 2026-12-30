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

#ifndef UPDOWNCLIENT_H
#define UPDOWNCLIENT_H

// AMULE_UTP_TRANSPORT, AMULE_QUIC_TRANSPORT and AMULE_NAT_TRAVERSAL change this header and are
// defined only for amule and amuled. A shared library unit would see another layout than the
// binary it links into.
#ifdef AMULE_LIBRARY_UNIT
#error "updownclient.h depends on the amule/amuled transport defines; compile this unit in those targets"
#endif

#include <array>
#include <atomic>
#include "KadServedBuddyPolicy.h" // Needed for IsNatTCapableRequest
#include "DisplayRateCounter.h"

#include "Constants.h"    // Needed for ESourceFrom
#include "GetTickCount.h" // Needed for GetTickCount64
#include "MD4Hash.h"
#include "UserHash.h" // Needed for IsBadUserHash
#include "ChatSessionStore.h"
#include <common/StringFunctions.h>
#include <common/Macros.h>
#include "NetworkFunctions.h"
#include "NetworkAddress.h"
#include "SecIdentPolicy.h" // Needed for SignatureAddressGuard
#include "OtherStructs.h"
#include "ClientCredits.h"    // Needed for EIdentState
#include <ec/cpp/ECID.h>      // Needed for CECID
#include "BitVector.h"        // Needed for BitVector
#include "ClientRef.h"        // Needed for debug defines
#include "PeerCapabilities.h" // Needed for CPeerCapabilities, DeclaredNatTTransports, EConnectOptionsOrigin
#include "ProtocolPeerIdentity.h"
#include "DeadSourceKey.h"      // Needed for CDeadSourceKey
#include "StoredSourceRoute.h"  // Needed for SStoredSourceRoute
#include "SourceRecord.h"       // Needed for SSourceRecord
#include "SourceContactState.h" // Needed for SSourceContactState
#include <optional>
#include <vector>
#include "UploadCallbackPolicy.h"
#include "KadBuddyLiveness.h"
#include "kademlia/utils/KadUDPKey.h" // Needed for CKadUDPKey
#include "KadBuddyIdLayout.h"         // Needed for IsKadCallbackRetryDue
#include "KadState.h"                 // Needed for EKadState
#include "NatRendezvousPolicy.h"      // Needed for SKadEndpoint
#include "PeerAddressing.h"           // Needed for HelloOwnAddress
#ifdef ENABLE_NAT_TRAVERSAL
#include "NatServerHolePunch.h"  // Needed for HolePunchFallback
#include "LowToLowContactPlan.h" // Needed for SLowToLowFacts
#include "NatCallback.h"
#endif
#include "SessionTrafficStats.h" // Needed for AMULE_SESSION_TRAFFIC_STATS

#include <map>
#include <wx/thread.h> // Needed for wxMutex

struct SKadPointerBuddy;
class CPartFile;
class CClientTCPSocket;
class CPacket;
class CFriend;
class CKnownFile;
class CMemFile;
class CAICHHash;
class CServer;
enum class EContactRoute;
struct SContactFacts;
struct SSourceRouteFacts;
enum class ESourceRoute : std::uint8_t;
enum class ESourceFallback : std::uint8_t;
namespace ExtSX
{
struct SRecord;
struct SAddressFilter;
} // namespace ExtSX

enum EChatCaptchaState
{
	CA_NONE = 0,
	CA_CHALLENGESENT,
	CA_CAPTCHASOLVED,
	CA_ACCEPTING,
	CA_CAPTCHARECV,
	CA_SOLUTIONSENT
};

enum ESecureIdentState
{
	IS_UNAVAILABLE = 0,
	IS_ALLREQUESTSSEND = 0,
	IS_SIGNATURENEEDED = 1,
	IS_KEYANDSIGNEEDED = 2
};

enum EInfoPacketState
{
	IP_NONE = 0,
	IP_EDONKEYPROTPACK = 1,
	IP_EMULEPROTPACK = 2,
	IP_BOTH = 3
};

// Lifecycle of a "View Files" (browse peer shared files) request. The values are a wire contract,
// sent verbatim in EC_TAG_SEARCH_BROWSE_STATUS so a remote GUI can render the browse tab's marker.
enum EBrowseStatus
{
	BROWSE_NONE = 0,    // no browse in flight for this client
	BROWSE_IN_PROGRESS, // request sent / results still arriving
	BROWSE_FINISHED,    // peer finished sending its shared-file list
	BROWSE_FAILED       // denied, connect failed, or disconnected mid-list
};

//! Used to keep track of the state of the client
enum ClientState
{
	//! New is for clients that have just been created.
	CS_NEW = 0,
	//! Listed is for clients that are on the clientlist
	CS_LISTED,
	//! Dying signifies clients that have been queued for deletion
	CS_DYING
};

// This is fixed on ed2k v1, but can be any number on ED2Kv2
#define STANDARD_BLOCKS_REQUEST 3

/**
 * What TryToConnect did about the peer it was asked to reach.
 *
 * It used to answer with a bool that meant three different things -- and the one the browse code
 * needed, "did you actually try?", was not among them, so that code inferred it from side effects
 * instead. The inference was wrong twice, both times because an exit was added or moved without
 * anything forcing a decision about what it meant (amule-org/amule#1071). Naming the outcomes turns
 * that from a silent default into a choice somebody has to make.
 */
enum class EContactResult
{
	//! A connection attempt or a callback request is under way.
	Contacting,
	//! Nothing was sent: this peer cannot be reached the way things stand.
	//! The client is still valid.
	Declined,
	//! Connect() declined to start, because the socket was already live. Kept distinct only to
	//! preserve the historical bool, which callers have always been told is "false" here.
	ConnectNotStarted,
	//! The client was destroyed on the way out. Touching it is undefined.
	ClientDeleted
};

class CUpDownClient : public CECID
{
	friend class CClientList;
	friend class CClientRef;

private:
	/// Only the ClientList may delete clients. To schedule one, call
	/// CClientList::AddToDeleteQueue, which safely removes dead clients once a second.
	~CUpDownClient();

	/// Reference count, increased whenever the client is linked to a CClientRef. Clients are
	/// stored only by ClientRefs; a CUpDownClient * is for temporary use. Linking is done only
	/// by CClientRef, which is a friend, so the methods are private.
	uint16 m_linked;
#ifdef DEBUG_ZOMBIE_CLIENTS
	bool m_linkedDebug;
	std::multiset<wxString> m_linkedFrom;
	void Link(const wxString &from)
	{
		m_linked++;
		m_linkedFrom.insert(from);
	}
	void Unlink(const wxString &from);
	wxString GetLinkedFrom()
	{
		wxString ret;
		for (std::multiset<wxString>::iterator it = m_linkedFrom.begin(); it != m_linkedFrom.end();
			++it) {
			ret += *it + ", ";
		}
		return ret;
	}
#else
	void Link() { m_linked++; }
	void Unlink();
#endif

public:
	CUpDownClient(CClientTCPSocket *sender = 0);
	CUpDownClient(uint16 in_port,
		uint32 in_userid,
		uint32 in_serverup,
		uint16 in_serverport,
		CPartFile *in_reqfile,
		bool ed2kID,
		bool checkfriend);

	/// Call when the client object is to be deleted: closes its socket and removes it from the
	/// lists that can own it. The object is really deleted only once the last reference is
	/// unlinked.
	void Safe_Delete();

	/// True once Safe_Delete has queued the client for deletion.
	bool HasBeenDeleted() { return m_clientState == CS_DYING; }

	ClientState GetClientState() { return m_clientState; }

	bool Disconnected(const wxString &strReason, bool bFromSocket = false);
	/// Try to reach this peer, and say which of the three things happened. Prefer this over the
	/// bool overload when the answer matters: "I decided not to" and "I am on my way" are
	/// different facts, and only this spelling carries them.
	EContactResult TryToContact(bool bIgnoreMaxCon = false);
	/// As TryToContact, reduced to the historical answer: false means the client was deleted
	/// (or Connect() declined to start) and must not be touched again.
	bool TryToConnect(bool bIgnoreMaxCon = false);
	//! An in-flight QUIC dial failed. Only a NAT-T dial uses QUIC: it goes on over uTP, or ends.
	void QuicDialFailed();
	bool Connect();
#ifdef ENABLE_NAT_TRAVERSAL
	//! Sends OP_NAT_CALLBACKREQUEST for @a targetId through the server's pacer, leaving it
	//! @a keep slots.
	NatCallback::ERequestSend SendNatCallbackRequest(uint32 targetId, std::uint32_t keep) const;
#endif
#ifdef AMULE_NAT_TRAVERSAL
	//! Dials the next NAT-T transport, uTP or QUIC, for a temporary client at the server-announced
	//! endpoint. Do not mutate any download source: OP_HELLO establishes identity before the
	//! client list attaches it.
	bool TryNatTDial();
	//! Whether this rendezvous dial can still go over uTP.
	bool HasNatTUtpFallback() const;
#ifdef AMULE_UTP_TRANSPORT
	//! StartNatTUtpDial() would start a uTP dial.
	bool CanStartNatTUtpDial() const;
	//! The uTP try of this rendezvous dial, on @a socket, ended without a packet. True when the dial
	//! goes on over QUIC.
	bool UtpDialFailed(CClientTCPSocket *socket);
	//! A CAPS answer shows that the peer has QUIC but no uTP: drops our unanswered uTP dial for QUIC.
	void MoveUtpDialToQuic();
#endif
	//! A hello, with @a helloUserId, ends this client's NAT-T dial: the client is an ordinary one
	//! from then on. Whether it was a rendezvous dial.
	bool EndNatTDialOnHello(uint32 helloUserId);
	//! The NAT-T dial failed. A NAT callback dial records its cooldown and the reverse request it
	//! owes.
	void EndNatTDialOnFailure();
	//! The peer said hello, or answered ours, on another stream: ends this client's rendezvous dial
	//! while it has no stream of its own, as a hello on it would, and drops the client.
	void EndRendezvousDialAnsweredElsewhere(uint32 helloUserId);
	//! The peer said hello on another stream, but this client's rendezvous dial may still win the
	//! tie-break: the try that is out goes on, and no other transport follows it.
	void LimitDialToCurrentTry(uint32 helloUserId);
#endif
	void ConnectionEstablished();
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	//! Whether a hello tie-break that moves this client to another stream loses a request or a
	//! transfer that went out on the stream given up.
	bool HasRequestOnSocket() const;
	//! The hello tie-break moved this client to another stream: a transfer on the one given up
	//! ends, and ConnectionEstablished() asks for the file again on the kept one.
	void NoteFileRequestLostToSocketSwap();
#endif
	const wxString &GetUserName() const { return m_Username; }
	// Only use this when you know the real IP or when your clearing it.
	void SetIP(uint32 val);
	void SetUserAddress(const CNetworkAddress &address);
	const CNetworkAddress &GetUserAddress() const { return m_userAddress; }
	CProtocolPeerIdentity GetProtocolPeerIdentity() const;
	uint32 GetIP() const { return m_userAddress.ToIPv4NetworkOrderOrZero(); }
	bool HasLowID() const { return IsLowID(m_nUserIDHybrid); }
#ifdef AMULE_SESSION_TRAFFIC_STATS
	//! Classifies this session's payload for the statistics tree. Set on the main thread when a
	//! hello is processed; the upload disk I/O thread reads it.
	void NoteSessionTraffic(bool lowIdToLowId, bool ipv6)
	{
		m_lowIdToLowIdSession = lowIdToLowId;
		m_ipv6Session = ipv6;
	}
	bool IsLowIdToLowIdSession() const { return m_lowIdToLowIdSession; }
	bool IsNatTraversalSession() const { return m_natTraversalSession; }
	bool IsIPv6Session() const { return m_ipv6Session; }
#endif
	/**
	 * The peer's address as text.
	 *
	 * m_FullUserIP is the IPv4 form and is zero for a peer that has none, so rendering it
	 * unconditionally printed "0.0.0.0" for every such peer -- in the client list, in the logs
	 * and over EC, where they were then indistinguishable from each other. The address itself
	 * is what the reader wants; the numeric form stays IPv4-only, and GetFullIPNumeric() is
	 * still the accessor for callers that need it.
	 */
	wxString GetFullIP() const
	{
		return m_FullUserIP != 0 || m_userAddress.IsAbsent() ? Uint32toStringIP(m_FullUserIP)
								     : m_userAddress.ToWxString();
	}
	// The numeric form of GetFullIP(), for callers that do not need the string. Named to be
	// hard to confuse with it: the GeoIP resolver overloads on the argument type, so passing
	// the string variant compiles and silently takes the uncached path.
	uint32 GetFullIPNumeric() const { return m_FullUserIP; }
	// Country ISO code accessors (#439). Unconditional, so the shared drawing code compiles
	// regardless of the resolver gate. Monolithic amule resolves locally; the remote GUI gets
	// these over EC.
	const wxString &GetCountryCode() const { return m_countryCode; }
	bool IsCountryFromCore() const { return m_countryFromCore; }
	void SetCountryCode(const wxString &code)
	{
		m_countryCode = code;
		m_countryFromCore = true;
	}
	uint32 GetConnectIP() const { return m_connectAddress.ToIPv4NetworkOrderOrZero(); }
	const CNetworkAddress &GetConnectAddress() const { return m_connectAddress; }
	//! The native IPv6 the peer last said hello from while it keeps another identity
	//! (PeerAddressing::HelloIPv6Alias()); a UDP reask goes to it and is matched by it.
	const CNetworkAddress &GetHelloIPv6Alias() const { return m_helloIPv6Alias; }
	//! The current TCP target, which may promote a validated peer IPv6 without changing its identity.
	CNetworkAddress GetDialAddress() const;
	//! Whether the peer has an IPv4 form, from the best address known so far.
	bool HasPeerIPv4() const;
	//! Where bans, corruption and AICH votes are charged: see PeerAddressing::ConductAddress().
	CNetworkAddress GetConductAddress() const;
	//! The IPv6 address EC clients show: see PeerAddressing::DisplayIPv6().
	CNetworkAddress GetDisplayIPv6() const;
	uint32 GetUserIDHybrid() const { return m_nUserIDHybrid; }
	void SetUserIDHybrid(uint32 val);
	uint16_t GetUserPort() const { return m_nUserPort; }
	void SetUserPort(uint16_t port) { m_nUserPort = port; }
	uint64 GetTransferredDown() const { return m_nTransferredDown; }
	uint32 GetServerIP() const { return m_dwServerIP; }
	void SetServerIP(uint32 nIP) { m_dwServerIP = nIP; }
	uint16 GetServerPort() const { return m_nServerPort; }
	void SetServerPort(uint16 nPort) { m_nServerPort = nPort; }
	const CMD4Hash &GetUserHash() const { return m_UserHash; }
	void SetUserHash(const CMD4Hash &userhash);
	// Many peers send the eMule marker with no other bytes: a hash shared by all of them.
	void ValidateHash() { m_HasValidHash = !IsBadUserHash(m_UserHash); }
	bool HasValidHash() const { return m_HasValidHash; }
	CChatPeer GetChatPeer() const { return m_chatPeer.IsEmpty() ? CChatPeer(GetUserHash()) : m_chatPeer; }
	void BindChatPeer(const CChatPeer &peer) { m_chatPeer = peer; }

private:
	//! Claims a provisional session waiting at this peer's route, once it is identified.
	void AdoptProvisionalChatSession();
	CChatPeer m_chatPeer;

public:
	uint32 GetVersion() const { return m_nClientVersion; }
	uint8 GetMuleVersion() const { return m_byEmuleVersion; }
	bool ExtProtocolAvailable() const { return m_bEmuleProtocol; }
	bool IsEmuleClient() const { return (m_byEmuleVersion > 0); }
	bool IsBanned() const;
	//! PeerAddressing::BanAddresses() for this peer.
	std::array<CNetworkAddress, 3> BanAddresses() const;
	const wxString &GetClientFilename() const { return m_clientFilename; }
	uint16 GetUDPPort() const { return m_nUDPPort; }
	void SetUDPPort(uint16 nPort) { m_nUDPPort = nPort; }
	uint8 GetUDPVersion() const { return m_byUDPVer; }
	uint8 GetExtendedRequestsVersion() const { return m_byExtendedRequestsVer; }
	bool IsFriend() const { return m_Friend != NULL; }
	bool IsML() const { return m_bIsML; }
	bool IsHybrid() const { return m_bIsHybrid; }
	uint32 GetCompatibleClient() const { return m_byCompatibleClient; }

	void ClearDownloadBlockRequests();
	void RequestSharedFileList();
	/// Put this browse's ask on the wire, if it is still waiting for one. Shared by the two
	/// ways a browse reaches the peer: after a connect (ConnectionEstablished) and over an
	/// already open socket (RequestSharedFileList). Carries the single-shot guard and re-bases
	/// the browse's silence deadline onto the moment the ask went out, so neither caller can
	/// get one without the other.
	void SendSharedFilesRequest();
	/// Re-check the standing reasons to refuse this peer -- obfuscation settings, IP filter,
	/// ban list -- disconnecting it on a hit. Contacting means clean; ClientDeleted means
	/// `this` is gone. Shared by TryToContact and the already-connected browse path: all three
	/// checks are settings-derived, and every one of those settings can change while a
	/// connection is open.
	EContactResult CheckContactPreconditions();
	//! Whether our obfuscation settings and this client's rule out dialling it.
	bool CryptSettingsForbidDial() const;
	//! The same for a peer known only by its connect options, such as a Kad buddy offer.
	static bool CryptSettingsForbidDial(uint8_t connectOptions);
	//! Whether our obfuscation settings and this source's rule it out as a download source.
	bool CryptSettingsRuleOutSource() const;
	//! The address the security checks below are made against.
	CNetworkAddress ContactAddress() const;
	//! Whether a dial that skips TryToContact(), as a NAT-T uTP one, may start: every refusal
	//! CheckContactPreconditions() makes, asked without acting on the answer.
	bool IsRedialAllowed() const;
	//! Whether this client is callable by dialling an IPv6 address -- its native one, or the one it
	//! advertised -- unless that address already failed to answer a dial.
	bool IsCallableIPv6Contact() const;

private:
	//! Whether a LowID's dial failed in this round of contact attempts: it is called back instead.
	bool IPv6DialFailedThisRound() const
	{
		return HasLowID() && (m_contact.failedRoutes & SourceRouteBit(ESourceRoute::Dial)) != 0;
	}
	//! How this client is reached: Refuse exactly where CheckContactPreconditions() declines it.
	EContactRoute ContactRoute() const;
	SContactFacts ContactFactsFor(const CNetworkAddress &address) const;
	//! The facts NextSourceRoute() decides on. @a callbackOnly: a LowID reached only by a callback.
	SSourceRouteFacts SourceRouteFacts(bool callbackOnly) const;
	//! Notes the route a contact just went out on. m_contact.route ends with the attempt, the
	//! reported one stays for the source list. @a overIPv6: the dial goes to the peer's IPv6.
	void StartSourceRoute(ESourceRoute route, bool overIPv6 = false)
	{
		::StartSourceRoute(m_contact, route, overIPv6);
	}
	//! Notes a NAT-T step the route chain does not pick: it has no route of its own to fail.
	void NoteContactStep(EContactRouteReport step)
	{
		::NoteContactStep(m_contact, step, ::GetTickCount64());
	}
	//! The callback through the Kad buddy, or the search for its address. Whether a request went out.
	bool StartKadBuddyCallback();
	//! After a contact that never completed the hellos: whether another route is left to try.
	bool KeepForNextRoute(bool failedAdvertisedIPv6);
	//! The rest of KeepForNextRoute(), once the route in m_contact.route has failed for good.
	bool KeepAfterRouteFailed();
	//! The record carried the pointer route and our pointer support is on.
	bool UsesKadPointerRoute() const;
	//! Moves to the next buddy the source's pointer names, or waits for its lookup. Whether the
	//! buddy route is still worth asking.
	bool TakeKadPointerRoute();
	void UseKadPointerBuddy(const SKadPointerBuddy &buddy, uint32 askedIP);
	ESourceRoute NextSourceRouteNow() const;
	//! Moves to a stored fallback route. Whether it leaves a route to try.
	bool UseSourceFallback(ESourceFallback fallback, ESourceRoute failedRoute);
	void ApplyStoredRoute(const SStoredSourceRoute &route);
	SSourceRoutes CurrentRoutes() const;
	void ApplyRoutes(const SSourceRoutes &routes);
	//! Saves the routes a chain starts from, once per chain, before the chain changes them.
	void SaveChainStart();
	//! Gives back the saved routes, if the chain saved any.
	bool RestoreChainStart();
	SStoredSourceRoute CurrentStoredRoute() const;
	//! Its crypt options are unknown (CryptOptionsUnknown()) and a cross-server request can ask for
	//! it, now or once its server's UDP key exists: the answer (0xA7) brings them with the user hash,
	//! and comes only if the source can obfuscate. False without NAT traversal.
	bool AwaitsCryptFromCrossServerAnswer() const;
#ifdef ENABLE_NAT_TRAVERSAL
	//! Sends OP_NAT_CALLBACKREQUEST to this LowID peer when the NAT callback's preconditions hold.
	//! Returns whether the request went out; a request held for the server's UDP key or by its
	//! pacer is not a send. Called from TryToContact's LowID->LowID decline and from the upload
	//! callback.
	bool TrySendNatCallbackRequest();
	//! Sends OP_LOWID_HOLEPUNCH_REQUEST (ed2k-server) to this LowID peer when its
	//! preconditions hold. Tried before the NAT callback on a server that runs both.
	//! Called from TryToContact's LowID->LowID decline and from the upload callback. Returns
	//! whether the request went out; a busy server slot is not a send.
	bool TrySendLowIdHolePunchRequest();
	//! Asks this source's buddy for a rendezvous (0x94 carrying 0xA0) and punches the source's Kad
	//! endpoint, when it is a LowID Kad source with a buddy and nothing else can reach it. True when
	//! an attempt started. Called last from TryToContact's LowID->LowID decline.
	bool TrySendKadBuddyRendezvous();
	//! A type 6 source that shares a NAT-T transport with us: ask it directly to punch us and take
	//! our stream (OP_DIRECTCALLBACKREQ with the shared bits). False when that cannot start.
	bool TrySendDirectNatTRequest();
	//! The server of this LowID source when it is not ours and would wake the source for us
	//! (ed2k-server 0.9.86), else null; always null without uTP, which the dial after the answer
	//! needs. @a awaitsKey, when given, tells a server that would wake the source once its missing
	//! UDP key exists.
	CServer *ForeignNatCallbackServer(bool *awaitsKey = nullptr) const;
	//! A source from a server's UDP source answer (0x9B), which carries no crypt options, before a
	//! hello brings its user hash.
	bool CryptOptionsUnknown() const;
	//! Sends the cross-server OP_NAT_CALLBACKREQUEST to ForeignNatCallbackServer(). Returns whether
	//! the request went out; the request limits can hold it back.
	bool TrySendForeignNatCallbackRequest(unsigned maxTargets = NatCallback::kForeignTargetsPerWindow);
#endif
#if defined(ENABLE_IPV6) && defined(AMULE_NAT_TRAVERSAL)
	//! CServerConnect::PrepareForeignCallbackIPv6() for the ForeignNatCallbackServer().
	bool PrepareForeignNatCallbackIPv6() const;
	//! The cross-server request over IPv6, after the IPv4 one brought no stream. Returns whether it
	//! went out: the server's key can be missing, and the request limits can hold it back.
	bool TrySendForeignNatCallbackRequestIPv6();
#endif
#ifdef AMULE_NAT_TRAVERSAL
	//! Whether the NAT callback request was held back only by the server's missing UDP key; that key
	//! is then being recovered. Sent once from RetryLowIdHolePunchRequest() when it arrives.
	bool AwaitServerKeyForNatCallback();
	//! Sends the NAT callback request once the server's UDP key is there. Whether it went out.
	bool RetryNatCallbackAwaitingServerKey();
	//! Sends the NAT callback request again when PendingCallbackRequest::ResendDue() and no reverse
	//! forward came. Whether a copy went out.
	bool ResendNatCallbackRequest(uint64 now);
	//! What a LowID-to-LowID step choice reads now (LowToLowContactPlan.h).
	SLowToLowFacts LowToLowFacts(uint64 now) const;
	//! Tries one step of a LowID-to-LowID round, at its start (@a roundStart) or on a tick of its
	//! wait, and tells what it did.
	SLowToLowTryResult TryLowToLowStep(ELowToLowTry step, uint64 now, bool roundStart);
	//! Notes the steps a plan sent and the state it changed.
	void ApplyLowToLowPlan(const SLowToLowPlan &plan, uint64 now);

public:
	//! True once for a hello within the window of the last callback request for this source.
	bool TakeNatCallbackAnswered()
	{
		return m_contact.natCallbackRequest.TakeAnswered(::GetTickCount64());
	}
	//! Asks again for a DS_LOWTOLOWIP source whose request was never sent because the server
	//! slot was busy or its UDP key was missing.
	void RetryLowIdHolePunchRequest();
	//! LowToLowRoundDelay() has passed since this DS_LOWTOLOWIP source's last round started, and
	//! no step is awaited.
	bool IsLowToLowRoundDue(uint64 now) const;
	//! Our server refused a 0x60 for this client's ID (0x62). An upload callback on that punch
	//! frees its in-flight place, and a source that waits on it takes its next LowID-to-LowID
	//! step now.
	void LowIdHolePunchRefused();
	//! A temporary client dialled on a server-announced endpoint. It becomes a download
	//! source only through the client list match of its hello answer. @a kadRendezvous: the
	//! endpoint came from a rendezvous we asked a Kad source's buddy for.
	void MarkRendezvousDial(bool kadRendezvous = false)
	{
		m_rendezvousDial = true;
		m_kadRendezvousDial = kadRendezvous;
	}
	bool IsRendezvousDial() const { return m_rendezvousDial; }
	bool IsKadRendezvousDial() const { return m_kadRendezvousDial; }
	//! The NAT-T transports the peer itself named for this dial (a 0x11 names them for its IPv6), as
	//! connect-options bits: no other one is dialled.
	void SetNatTNamedTransports(uint8_t transports) { m_natTNamedTransports = transports; }
	std::optional<uint8_t> GetNatTNamedTransports() const { return m_natTNamedTransports; }
	bool TakeRendezvousDial()
	{
		const bool wasDial = m_rendezvousDial;
		m_rendezvousDial = false;
		m_kadRendezvousDial = false;
		return wasDial;
	}
	//! @a answersOwnRequest: the forward is the reverse of our own request for this peer.
	void MarkNatCallbackDial(const NatCallback::CallbackFailureKey &failureKey, bool answersOwnRequest)
	{
		m_natCallbackDial = true;
		m_natCallbackFailureKey = failureKey;
		m_natCallbackAnswersOwnRequest = answersOwnRequest;
	}
	bool IsNatCallbackDial() const { return m_natCallbackDial; }
	const NatCallback::CallbackFailureKey &GetNatCallbackFailureKey() const
	{
		return m_natCallbackFailureKey;
	}
	void CompleteNatCallbackDial()
	{
		m_natCallbackDial = false;
		m_natCallbackFailureKey = {};
		m_natCallbackAnswersOwnRequest = false;
		m_answerOpener = EConnectionOpener::Dial;
	}
	bool TakeNatCallbackRequestOnFailure(
		NatCallback::CallbackFailureKey &failureKey, bool &answersOwnRequest)
	{
		if (!m_natCallbackDial) {
			return false;
		}
		failureKey = m_natCallbackFailureKey;
		answersOwnRequest = m_natCallbackAnswersOwnRequest;
		CompleteNatCallbackDial();
		return true;
	}

private:
	bool m_rendezvousDial = false;
	bool m_kadRendezvousDial = false;
	std::optional<uint8_t> m_natTNamedTransports;
	bool m_natCallbackDial = false;
	bool m_natCallbackAnswersOwnRequest = false;
	NatCallback::CallbackFailureKey m_natCallbackFailureKey{};
#endif

public:
	void ProcessSharedFileList(const uint8_t *pachPacket, uint32 nSize, wxString &pszDirectory);
	void SendSharedDirectories();
	//! Writes a file count and an entry for each file that this client supports.
	void WriteSharedFiles(CMemFile &packet, const std::vector<CKnownFile *> &files);
	void SendSharedFilesOfDirectory(const wxString &strReqDir);

	wxString GetUploadFileInfo();

	void SetUserName(const wxString &NewName) { m_Username = NewName; }

	uint8 GetClientSoft() const { return m_clientSoft; }
	void ReGetClientSoft();
	bool ProcessHelloAnswer(const uint8_t *pachPacket, uint32 nSize);
	bool ProcessHelloPacket(const uint8_t *pachPacket, uint32 nSize);
	void SendHelloAnswer();
	bool SendHelloPacket();
	void SendMuleInfoPacket(bool bAnswer, bool OSInfo = false);
	bool ProcessMuleInfoPacket(const uint8_t *pachPacket, uint32 nSize);
	void ProcessMuleCommentPacket(const uint8_t *pachPacket, uint32 nSize);
	bool Compare(const CUpDownClient *tocomp, bool bIgnoreUserhash = false) const;
	void SetLastSrcReqTime() { m_dwLastSourceRequest = ::GetTickCount64(); }
	void SetLastAskedForSources() { m_dwLastAskedForSources = ::GetTickCount64(); }
	uint64 GetLastSrcReqTime() const { return m_dwLastSourceRequest; }
	uint64 GetLastAskedForSources() const { return m_dwLastAskedForSources; }
	bool GetFriendSlot() const { return m_bFriendSlot; }
	//! Whether the friend slot applies: the peer must also be the friend whose hash it uses.
	bool HasProvenFriendSlot() const
	{
		return m_bFriendSlot && GetHashProof() == SecIdent::HashProof::Given;
	}
	void SetFriendSlot(bool bNV) { m_bFriendSlot = bNV; }
	void SetCommentDirty(bool bDirty = true) { m_bCommentDirty = bDirty; }
	uint8 GetSourceExchange1Version() const { return m_bySourceExchange1Ver; }
	bool SupportsSourceExchange2() const { return m_fSupportsSourceEx2; }

	bool SafeSendPacket(CPacket *packet);

	void ProcessRequestPartsPacket(const uint8_t *pachPacket, uint32 nSize, bool largeblocks);

	void SendPublicKeyPacket();
	void SendSignaturePacket();
	void ProcessPublicKeyPacket(const uint8_t *pachPacket, uint32 nSize);
	void ProcessSignaturePacket(const uint8_t *pachPacket, uint32 nSize);
	uint8 GetSecureIdentState();

	void SendSecIdentStatePacket();
	void ProcessSecIdentStatePacket(const uint8_t *pachPacket, uint32 nSize);

	uint8 GetInfoPacketsReceived() const { return m_byInfopacketsReceived; }
	void InfoPacketsReceived();

	// upload
	uint8 GetUploadState() const { return m_nUploadState; }
	void SetUploadState(uint8 news);
	uint64 GetTransferredUp() const { return m_nTransferredUp; }
	uint64 GetSessionUp() const { return m_nTransferredUp - m_nCurSessionUp; }
	void ResetSessionUp();
	uint32 GetUploadDatarate() const { return m_nUpDatarate; }
	uint32 GetDisplayUploadDatarate() const
	{
		return IsDownloading() ? CDisplayRateCounter::ClampRate(m_displayUploadRate.GetRate()) : 0;
	}

	uint64 GetUpStartTimeDelay() const { return ::GetTickCount64() - m_dwUploadTime; }
	uint64 GetWaitStartTime() const;
	uint64 GetUploadWaitStartedAt() const;
	uint64 GetLastUploadRequestAt() const;
	bool IsInUploadQueue() const
	{
		return m_nUploadState == US_ONUPLOADQUEUE ||
		       (m_nUploadState == US_BANNED && m_waitingPosition > 0);
	}
	uint16 GetUploadTurnFailures() const { return IsInUploadQueue() ? m_uploadTurnFailures : 0; }
	void RecordUploadTurnFailure() { ++m_uploadTurnFailures; }
	uint64 GetLastQueueRankKeepAliveAt() const { return m_lastQueueRankKeepAliveAt; }
	uint16 GetUnaskedRankingsSent() const { return m_unaskedRankingsSent; }
	uint16 GetUploadKeepAlivePings() const { return m_uploadKeepAlivePings; }
	void MarkUnaskedRankingSent(uint64 now)
	{
		m_lastQueueRankKeepAliveAt = now;
		++m_unaskedRankingsSent;
	}
	void MarkUploadKeepAlivePingSent() { ++m_uploadKeepAlivePings; }
	void ClearUploadKeepAlive()
	{
		m_lastQueueRankKeepAliveAt = 0;
		m_unaskedRankingsSent = 0;
		m_uploadKeepAlivePings = 0;
	}

	bool IsDownloading() const { return (m_nUploadState == US_UPLOADING); }

	uint32 GetScore() const { return m_score; }
	uint32 CalculateScore()
	{
		m_score = CalculateScoreInternal();
		return m_score;
	}
	void ClearScore() { m_score = 0; }
	uint16 GetUploadQueueWaitingPosition() const { return m_waitingPosition; }
	void SetUploadQueueWaitingPosition(uint16 pos) { m_waitingPosition = pos; }
	uint8 GetObfuscationStatus() const;
	uint16 GetNextRequestedPart() const;

	void AddReqBlock(Requested_Block_Struct *reqblock, bool bSignalIOThread = true);
	void SetUpStartTime() { m_dwUploadTime = ::GetTickCount64(); }
	uint64 GetUpStartTime() const { return m_dwUploadTime; }
	void SetWaitStartTime();
	void ClearWaitStartTime();
	void SendHashsetPacket(const CMD4Hash &forfileid);
	bool SupportMultiPacket() const { return m_bMultiPacket; }
	bool SupportExtMultiPacket() const { return m_fExtMultiPacket; }

	void SetUploadFileID(CKnownFile *newreqfile);

	/// The file currently being uploaded.
	const CKnownFile *GetUploadFile() const { return m_uploadingfile; }

	void SendOutOfPartReqsAndAddToWaitingQueue();
	void EndUploadSessionWithStatus(CKnownFile *file);
	bool HasQueuedBlockInCorruptPart(const CKnownFile *file);
	void ProcessExtendedInfo(const CMemFile *data, CKnownFile *tempreqfile);
	void ProcessFileInfo(const CMemFile *data, const CPartFile *file);
	void ProcessFileStatus(bool bUdpPacket, const CMemFile *data, const CPartFile *file);

	const CMD4Hash &GetUploadFileID() const { return m_requpfileid; }
	void SetUploadFileID(const CMD4Hash &new_id);
	void ClearUploadFileID()
	{
		m_requpfileid.Clear();
		m_uploadingfile = NULL;
	}
	uint32 SendBlockData();
	void ClearUploadBlockRequests();
	void SendRankingInfo();
	void SendCommentInfo(CKnownFile *file);
	bool IsDifferentPartBlock() const;
	void UnBan();
	void Ban();
	bool m_bAddNextConnect; // VQB Fix for LowID slots only on connection
	uint32 GetAskedCount() const { return m_cAsked; }
	void AddAskedCount() { m_cAsked++; }
	void ClearAskedCount() { m_cAsked = 1; } // 1, because it's cleared *after* the first request...
	void FlushSendBlocks();                  // call this when you stop upload,
						 // or the socket might be not able to send
	void SetLastUpRequest()
	{
		m_dwLastUpRequest = ::GetTickCount64();
		m_uploadTurnFailures = 0;
		ClearUploadCallbackRecord();
		// The peer is there: worth one more dial at its turn.
		m_unansweredNativeIPv6 = CNetworkAddress::Absent();
		ClearUploadKeepAlive();
	}
	uint64 GetLastUpRequest() const { return m_dwLastUpRequest; }
	//! @a route: how the request went out, which names the connection that answers it.
	void NoteUploadCallbackSent(uint64 now, EContactRouteReport route)
	{
		m_uploadCallbackSentAt = now;
		m_uploadCallbackExpected = true;
		m_uploadCallbackRoute = route;
		if (route == EContactRouteReport::DirectUdpCallback) {
			m_uploadDirectCallbackTried = true;
		} else if (route == EContactRouteReport::KadBuddy) {
			m_uploadKadBuddyCallbackTried = true;
		}
	}
	bool HasUploadCallbackInFlight(uint64 now) const
	{
		return IsUploadCallbackInFlight(m_uploadCallbackSentAt, now);
	}
	void MarkUploadCallbackSpent() { m_uploadCallbackSpent = true; }
	bool IsUploadCallbackExpected(uint64 now) const
	{
		// An answer that never came must not keep a later arrival exempt from counting as a request.
		return m_uploadCallbackExpected && HasUploadCallbackInFlight(now);
	}
	void ClearUploadCallbackInFlight()
	{
		m_uploadCallbackSentAt = 0;
		m_uploadCallbackExpected = false;
	}
	void FailUploadCallbackInFlight()
	{
		if (m_uploadCallbackExpected) {
			++m_uploadTurnFailures;
		}
		ClearUploadCallbackInFlight();
	}
	bool ExpireTimedOutUploadCallback(uint64 now)
	{
		if (m_uploadCallbackExpected && !HasUploadCallbackInFlight(now)) {
			++m_uploadTurnFailures;
			ClearUploadCallbackInFlight();
			return true;
		}
		return false;
	}
	void ClearUploadCallbackRecord()
	{
		ClearUploadCallbackInFlight();
		m_uploadCallbackSpent = false;
		m_uploadDirectCallbackTried = false;
		m_uploadKadBuddyCallbackTried = false;
	}
	size_t GetUpPartCount() const { return m_upPartStatus.size(); }

	// download
	void SetRequestFile(CPartFile *reqfile);
	CPartFile *GetRequestFile() const { return m_reqfile; }

	uint8 GetDownloadState() const { return m_nDownloadState; }
	void SetDownloadState(uint8 byNewState);
	uint64 GetLastAskedTime() const { return m_dwLastAskedTime; }
	void ResetLastAskedTime() { m_dwLastAskedTime = 0; }
	// Ask over TCP as soon as the source would not count it as aggressive (see RequestPacing.h).
	// With paced false, asks on the next tick if the request budget allows it.
	void AskAgainSoon(bool paced = true);
	// Whether an OP_STARTUPLOADREQ, OP_REASKFILEPING or OP_AICHREQUEST sent now fits the source's
	// request budget (see FitsRequestBudget).
	bool MaySendPacedRequest();
	unsigned GetRequestScore() const { return m_requestScore; }
	uint64 GetLastPacedRequest() const { return m_lastPacedRequest; }
	// Unix time of the next ask while the source waits in DS_NONE for it, else 0.
	uint64 GetNextAskTime() const;
	static uint64 TickToUnixTime(uint64 tick);

	// The source has a part the requested file still misses.
	bool HasPartWeNeed() const;
	bool IsPartAvailable(uint16 iPart) const
	{
		return (iPart < m_downPartStatus.size()) ? m_downPartStatus.get(iPart) : 0;
	}
	bool IsUpPartAvailable(uint16 iPart) const
	{
		return (iPart < m_upPartStatus.size()) ? m_upPartStatus.get(iPart) : 0;
	}

	const BitVector &GetPartStatus() const { return m_downPartStatus; }
	const BitVector &GetUpPartStatus() const { return m_upPartStatus; }
	// Smoothed rate for pipelining and slow-source decisions.
	float GetKBpsDown() const { return kBpsDown; }
	uint32 GetDisplayDownloadRate() const
	{
		return GetDownloadState() == DS_DOWNLOADING
			       ? CDisplayRateCounter::ClampRate(m_displayDownloadRate.GetRate())
			       : 0;
	}
	float GetDisplayKBpsDown() const { return static_cast<float>(GetDisplayDownloadRate()) / 1024.0f; }
	float CalculateKBpsDown();
	uint16 GetRemoteQueueRank() const { return m_nRemoteQueueRank; }
	uint16 GetOldRemoteQueueRank() const { return m_nOldRemoteQueueRank; }
	void SetRemoteQueueFull(bool flag) { m_bRemoteQueueFull = flag; }
	bool IsRemoteQueueFull() const { return m_bRemoteQueueFull; }
	void SetRemoteQueueRank(uint16 nr);
	bool AskForDownload();
	void SendStartupLoadReq();
	void SendHashsetRequest();
	void SendFileRequest();
	void ProcessHashSet(const uint8_t *packet, uint32 size);
	//! @a from: the channel that offered this client for @a file.
	bool AddRequestForAnotherFile(CPartFile *file, ESourceFrom from);
	bool DeleteFileRequest(CPartFile *file);
	void DeleteAllFileRequests();
	void SendBlockRequests();
	void ProcessBlockPacket(const uint8_t *packet, uint32 size, bool packed, bool largeblocks);
	uint16 GetAvailablePartCount() const;
	bool HasUsefulBlocksFor(CUpDownClient *other) const;

	bool SwapToAnotherFile(bool bIgnoreNoNeeded,
		bool ignoreSuspensions,
		bool bRemoveCompletely,
		CPartFile *toFile = NULL);
	void UDPReaskACK(uint16 nNewQR);
	void UDPReaskFNF();
	//! An OP_QUEUEFULL to our reask; false when it is no answer (PeerAddressing::OnReaskQueueFull()).
	bool UDPReaskQueueFull();
	void UDPReaskForDownload();
	bool IsSourceRequestAllowed();
	uint16 GetUpCompleteSourcesCount() const { return m_nUpCompleteSourcesCount; }
	void SetUpCompleteSourcesCount(uint16 n) { m_nUpCompleteSourcesCount = n; }

	// chat
	uint8 GetChatState() { return m_byChatstate; }
	void SetChatState(uint8 nNewS)
	{
		m_byChatstate = nNewS;
		if (nNewS == MS_NONE) {
			m_pendingMessage.Clear();
			if (m_nChatCaptchaState == CA_ACCEPTING || m_nChatCaptchaState == CA_CAPTCHARECV ||
				m_nChatCaptchaState == CA_SOLUTIONSENT) {
				m_nChatCaptchaState = CA_NONE;
			}
		}
	}
	EChatCaptchaState GetChatCaptchaState() const { return (EChatCaptchaState)m_nChatCaptchaState; }
	uint32 GetPendingChatCaptchaId() const
	{
		return GetChatCaptchaState() == CA_CAPTCHARECV && IsConnected() ? m_chatCaptchaId : 0;
	}
	void ProcessCaptchaRequest(CMemFile *data);
	void ProcessCaptchaReqRes(uint8 nStatus);
	void ProcessChatMessage(wxString message);
	//! Sends what the user wrote while we were connecting, once ChatAwaitsPeer() is false.
	void SendQueuedChat();
	//! Whether we do not know yet who is at the other end of this connection: before its first packet,
	//! and for a client with the hash of a friend until its signature.
	bool ChatAwaitsPeer() const;
	// message filtering
	struct SChatCount
	{
		uint8 received = 0; // messages from this client that we showed
		uint8 sent = 0;     // our messages to it
	};
	//! The messages that the filters count. This object outlives a connection, and another client with
	//! the hash of a friend can take it over. So without the proof only this connection counts.
	const SChatCount &GetChatCount() const { return IsUnprovenFriend() ? m_connectionChat : m_chat; }
	//! Whether we are in a chat with this client, by the same rule.
	bool IsChatting() const;
	bool IsSpammer() const { return m_fIsSpammer; }
	void SetSpammer(bool bVal);
	bool IsMessageFiltered(const wxString &message);

	// File Comment
	const wxString &GetFileComment() const { return m_strComment; }
	uint8 GetFileRating() const { return m_iRating; }

	const wxString &GetSoftStr() const { return m_clientSoftString; }
	const wxString &GetSoftVerStr() const { return m_clientVerString; }
	const wxString GetServerName() const;

	uint16 GetKadPort() const { return m_nKadPort; }
	void SetKadPort(uint16 nPort) { m_nKadPort = nPort; }

	// Kry - AICH import
	void SetReqFileAICHHash(CAICHHash *val);
	CAICHHash *GetReqFileAICHHash() const { return m_pReqFileAICHHash; }
	bool IsSupportingAICH() const { return m_fSupportsAICH & 0x01; }
	void SendAICHRequest(CPartFile *pForFile, uint16 nPart);
	bool IsAICHReqPending() const { return m_fAICHRequested; }
	void ProcessAICHAnswer(const uint8_t *packet, uint32 size);
	void ProcessAICHRequest(const uint8_t *packet, uint32 size);
	void ProcessAICHFileHash(CMemFile *data, const CPartFile *file);

	EUtf8Str GetUnicodeSupport() const;

	// Barry - Process zip file as it arrives, don't need to wait until end of block
	int unzip(Pending_Block_Struct *block,
		uint8_t *zipped,
		uint32 lenZipped,
		uint8_t **unzipped,
		uint32 *lenUnzipped,
		int iRecursion = 0);
	void UpdateDisplayedInfo(bool force = false);

	// "View Files" (browse): the search ID this peer's listing is filed under, allocated before
	// the request goes out -- by the EC handler for a remote browse, by RequestSharedFileList
	// for a local one -- so it is the single key for the browse everywhere. 0 means never
	// browsed.
	uint32 GetBrowseSearchId() const { return m_browseSearchId; }
	/// Whether this browse was asked for by a remote client rather than here. Recorded when the
	/// ID is pinned, NOT inferred from the ID being set: a local browse allocates one of its
	/// own before the request goes out, so "has an ID" stopped telling the two apart.
	/// Simplifying this back to `m_browseSearchId != 0` compiles, passes, and silently stops
	/// every local browse revealing its tab. Both the result path and the browse-started
	/// notification need the answer: a browse someone else asked for must not pull this user's
	/// panel or selection.
	bool IsBrowseEcInitiated() const { return m_browseEcInitiated; }
	/**
	 * Hand the next browse of this peer an ID somebody else allocated.
	 *
	 * Only the EC and friend handlers call this; a local browse chooses its own inside
	 * RequestSharedFileList, so pinning is also what marks the browse as somebody else's.
	 *
	 * 0 means "nothing to pin", not "forget the ID you have": both callers pass the EC-
	 * allocated ID or 0, and 0 is what a monolithic browse and a legacy EC client both supply.
	 * Wiping the remembered ID on those left RequestSharedFileList unable to find the peer's
	 * previous record, so it allocated afresh and orphaned the registration, results and browse
	 * record behind it.
	 *
	 * The pin is consumed by the next RequestSharedFileList, which otherwise chooses for
	 * itself. Whether one was pinned cannot be inferred later: an ID whose record has been
	 * disposed of looks exactly like one just handed over.
	 */
	void PinBrowseSearchId(uint32 id)
	{
		if (id == 0) {
			return;
		}
		m_browseSearchId = id;
		m_browseEcInitiated = true;
		m_browsePinned = true;
	}

	void ResetFileStatusInfo();

	bool CheckHandshakeFinished() const;

	bool GetSentCancelTransfer() const { return m_fSentCancelTransfer; }
	void SetSentCancelTransfer(bool bVal) { m_fSentCancelTransfer = bVal; }

	wxString GetClientFullInfo();
	wxString GetClientShortInfo();

	const wxString &GetClientOSInfo() const { return m_sClientOSInfo; }

	void ProcessPublicIPAnswer(const uint8_t *pbyData, uint32 uSize);
	void SendPublicIPRequest();

	/// Sets the client's current socket, which may be NULL. Does NOT delete the old one.
	void SetSocket(CClientTCPSocket *socket);
	//! Drops the proof of an earlier connection. To call before the first packet of a new one is
	//! processed: another client with the same hash can be at its other end. Until then the proof stays,
	//! so a dial that fails does not cost a friend its slot.
	void ForgetOldIdentityProof();

	/// Replaces a disconnected current socket, deleting it before installing the replacement.
	/// Returns false when the current socket is still connected.
	bool ReplaceSocket(CClientTCPSocket *socket);

	/// The socket this client uses, possibly NULL. The socket object is volatile and can vanish
	/// between two calls, so prefer the safer wrappers below, which check it first.
	CClientTCPSocket *GetSocket() const { return m_socket; }

	/// True if the socket exists and is connected.
	bool IsConnected() const;

	/// Sends a packet. False if there is no socket or the send failed.
	bool SendPacket(CPacket *packet, bool delpacket = true, bool controlpacket = true);
#ifdef ENABLE_IPV6
	//! Queue a deferred OP_CHANGE_CLIENT_IP for this hello-complete IPv6 peer.
	void MarkIPv6ChangeNotificationPending();
	//! Allows deferred IPv6 notifications after the current connection's hello exchange.
	void MarkIPv6ChangeConnectionReady();
#endif

	/// Per-tick poke from CPartFile::Process. Re-arms this client's socket if it suspended last
	/// tick because the global CDownloadBandwidthThrottler bucket was empty, and returns the
	/// client's current observed download speed for the per-file smoothed rate sum. The
	/// download cap (thePrefs::GetMaxDownload()) is enforced globally inside the throttler, not
	/// per client.
	float TickDownloadAndMeasure();

	/// Sends a message to the client. False if still connecting.
	bool SendChatMessage(const wxString &message);

	bool HasBlocks() const { return !m_BlockRequests_queue.empty(); }

	/* Source comes from? */
	ESourceFrom GetSourceFrom() const { return m_nSourceFrom; }
	void SetSourceFrom(ESourceFrom val)
	{
		m_nSourceFrom = val;
		// Every assignment widens the set: this is the one funnel, so no call site has to
		// remember it, and a channel a copy came from survives that copy.
		if (val != SF_NONE) {
			AdoptSourceOrigins(SourceFromBit(val));
		}
	}
	//! Every channel this source has been seen on, SourceFromBit() per ESourceFrom.
	unsigned GetSourceOriginMask() const { return m_sourceFromMask; }
	//! Takes a channel this source was seen on: its own, or those of a duplicate copy before
	//! that copy is deleted. Counts every channel beyond the first.
	void AdoptSourceOrigins(unsigned mask);
	//! As AdoptSourceOrigins(), for the copy found for @a file: an A4AF file keeps its own.
	void AdoptSourceOriginsFor(const CPartFile *file, unsigned mask);
	//! A known client that becomes a source again: the channels of its last file are not this one's.
	void RestartSourceOrigin(ESourceFrom val)
	{
		m_sourceFromMask = 0;
		SetSourceFrom(val);
	}

	/* Kad buddy support */
	// ID
	const uint8_t *GetBuddyID() const { return m_achBuddyID; }
	void SetBuddyID(const uint8_t *m_achTempBuddyID, bool fromKad = false);
	bool HasValidBuddyID() const { return m_bBuddyIDValid; }
	// From TAG_BUDDYHASH, so known to be the source's ~KadID: only such an ID is passed on.
	bool IsBuddyIDFromKad() const { return m_bBuddyIDValid && m_bBuddyIDFromKad; }
	/* IP */
	void SetBuddyIP(uint32 val) { m_nBuddyIP = val; }
	uint32 GetBuddyIP() const { return m_nBuddyIP; }
	//! The Kad endpoint of a firewalled Kad source (type 3/5), kept apart from GetIP(), which
	//! stays 0 so the source still matches no client by address.
	void SetKadSourceIP(uint32 ip) { m_kadSourceIP = ip; }
	uint32 GetKadSourceIP() const { return m_kadSourceIP; }
	//! Kad endpoints earlier records named for this source, newest first.
	const std::vector<NatRendezvous::SKadEndpoint> &GetFormerKadEndpoints() const
	{
		return m_formerKadEndpoints;
	}
	/* Port */
	void SetBuddyPort(uint16 val) { m_nBuddyPort = val; }
	uint16 GetBuddyPort() const { return m_nBuddyPort; }
	// Takes the Kad buddy of a duplicate copy of this source before that copy is deleted.
	void AdoptKadBuddy(const CUpDownClient &duplicate);
	// Takes every contact route a duplicate copy of this source has and this one lacks.
	void AdoptContactRoutes(const CUpDownClient &duplicate);
	// An IPv6 a third party reported for a source without an IPv4 address, dialled once every
	// other route has failed.
	void SetLastResortIPv6(const CNetworkAddress &address);
	// A known client that becomes a download source starts with every route untried.
	void ResetContactRoutes()
	{
		m_contact.failedRoutes = 0;
		m_contact.refreshedRoutes = 0;
		// The next round asks the buddy in both layouts again, starting with the last one.
		m_bBuddyCallbackUnanswered = false;
		m_bBuddyOtherLayoutTried = false;
		// And takes the buddies a pointer names from the first again.
		m_kadPointerNext = 0;
		m_kadPointerWaiting = false;
		m_contact.lastStep = EContactRouteReport::None;
		m_contact.lastOverIPv6 = false;
	}
	//! The route of the contact in flight, or the last one tried. EContactRouteReport, as an int
	//! for CClientRef, which both client classes share.
	int GetContactRoute() const { return static_cast<int>(m_contact.lastStep); }
	//! That route is a dial to the peer's IPv6 address.
	bool IsContactOverIPv6() const { return m_contact.lastOverIPv6; }
	//! The attempt on that route is no longer awaited. False before the first attempt.
	bool IsContactAttemptEnded() const;
	//! How the current connection came about, or the last one: PackConnectionRoute(), 0 before
	//! the first.
	int GetConnectionRoute() const { return m_connectionRoute; }
	//! The next socket this client opens answers a callback request, not a contact of ours.
	void NoteCallbackAnswer(EConnectionOpener opener) { m_answerOpener = opener; }
	//! Why a socket opened for this client now is opened. Read once, by its constructor.
	EConnectionOpener TakeConnectionOpener();
	// One key per address this source can be reached on, so a later copy under any of them is
	// known dead once this one is.
	std::vector<CDeadSourceKey> DeadSourceKeys() const;
	//! Where a user hash is tracked: the identity, or the socket while the identity is a fallback
	//! address no hello came from. An IPv6 hello keeps an IPv4 identity it does not prove.
	CNetworkAddress GetTrackingAddress() const;
	bool IsIdentityFromFallback() const { return m_identityFromFallback; }
	//! The route in use came from a record no hello has proved (SSourceRoutes::routeUnproven).
	bool IsRouteUnproven() const { return m_routeUnproven; }
	//! Another host answered the route in use: it is alive, so it is never recorded as dead.
	void NoteOtherHostOnRoute();
	//! Whether another host already answered the route in use.
	bool IsRouteAnsweredByOtherHost() const;
	// Moves to the fallback buddy address after a callback through the stored one failed.
	bool SwitchToBuddyCandidate();
	// The Kad record of this source carried the pointer route (#2513), published from `recordIP`
	// as source type `recordType` (3, 5 or 7).
	void SetKadPointerRoute(uint32 recordIP, uint8 recordType)
	{
		m_kadPointerMarked = true;
		m_kadRecordIP = recordIP;
		m_kadRecordType = recordType;
	}
	// The source waits for its pointer lookup. Once that has a buddy, the source asks it; once it
	// ends without one, the source moves on to its next route. False when it has none left.
	bool UpdateKadPointerWait();
	// A source with no buddy of its own to ask (type 7): what its pointer gave.
	enum class EKadPointerFirst
	{
		Ask,      // A buddy from the pointer is set: ask it
		Waiting,  // The lookup runs
		Deferred, // The lookup could not start yet; the source asks again soon
		None,     // No buddy from the pointer now
	};
	EKadPointerFirst TakeKadPointerRouteFirst();
	// Whether a source whose pointer gave no buddy is kept to look it up again at its next reask.
	bool KeepForKadPointerRetry();
	// A source whose pointer gave no buddy: kept to look it up again, or else its buddy route has
	// failed and it moves on to its next route or a fallback. False when it has none left.
	bool KeepAfterKadPointerGaveNone();
	// A pointer lookup that could not start, with KAD_POINTER_MAX_RUNNING running: the source
	// tries again once one has had time to end. True: the source is kept.
	bool DeferKadPointerLookup();
	// The source waits `delayMs` to ask again, pointer first, with every route untried.
	void WaitForKadPointerLookup(uint64 delayMs);
	// A kept source asks for its next Kad callback only once this is true.
	bool IsKadCallbackRetryDue(uint64 now) const
	{
		return !m_kadPointerWaiting && Kademlia::IsKadCallbackRetryDue(now, m_kadCallbackRetryTime);
	}
	// This source as an Extended Source Exchange record, sanitized with `filter`. For a peer that
	// declared NAT-T, its options carry the NAT-T transports this source's hello declared. A source
	// with no IPv4 goes out as the IPv6 sentinel when its own hello gave an IPv6
	// (ExtSX::WriteNoIPv4AsSentinel()).
	ExtSX::SRecord GetExtendedSourceRecord(
		const ExtSX::SAddressFilter &filter, bool peerDeclaresNatT) const;
	// The connect options of this source in a classic source exchange answer, likewise.
	uint8_t GetSourceExchangeOptions(bool peerDeclaresNatT) const;
	/* Role: we serve this buddy, or it serves us */
	void SetServedBuddy(bool served) { m_bServedBuddy = served; }
	bool IsServedBuddy() const { return m_bServedBuddy; }
	//! The connect options of its buddy request; 0 when it sent the 34-byte form.
	void SetServedBuddyOptions(uint8 options) { m_servedBuddyOptions = options; }
	uint8 GetServedBuddyOptions() const { return m_servedBuddyOptions; }
	//! The buddy request set a NAT-T bit in its connect options.
	bool IsServedBuddyNatT() const { return Kademlia::IsNatTCapableRequest(m_servedBuddyOptions); }
	//! The UDP port its buddy request, then its last refresh, came from. Its hello does not set it.
	void SetServedUdpPort(uint16 port) { m_servedUdpPort = port; }
	uint16 GetServedUdpPort() const { return m_servedUdpPort; }
	//! What its last refresh carried for requesters (NatRendezvous::ServedBlock()).
	void SetServedBlock(std::vector<uint8_t> block) { m_servedBlock = std::move(block); }
	const std::vector<uint8_t> &GetServedBlock() const { return m_servedBlock; }

	// KadIPCheck
	bool IsBuddyPingDue() const { return m_buddyLiveness.PingDue(::GetTickCount64()); }
	bool AllowIncomingBuddyPing() const { return m_buddyLiveness.AllowIncomingPing(::GetTickCount64()); }
	void RecordBuddyPingSent() { m_buddyLiveness.PingSent(::GetTickCount64()); }
	//! The Kad UDP port of our buddy, and the key its buddy offer (0x5A) carried for us. The 0x51
	//! it answered counts as our last refresh.
	void SetBuddyKadKey(uint16 udpPort, const Kademlia::CKadUDPKey &key)
	{
		m_buddyKadUDPPort = udpPort;
		m_buddyKadKey = key;
		m_buddyRefresh.Sent(::GetTickCount64());
	}
	//! As a served node: repeat our 0x51 to this buddy, keyed, so it hints our current UDP port
	//! (ModderMule/emule-qt#281). None within 45 s of the last, and none without a key.
	void SendBuddyRefresh();
	void RecordBuddyPingReceived() { m_buddyLiveness.PingReceived(::GetTickCount64()); }
	void RecordBuddyPongReceived() { m_buddyLiveness.PongReceived(::GetTickCount64()); }
	void RecordBuddyPacketReceived() { m_buddyLiveness.ReceivedPacket(::GetTickCount64()); }
	bool HasBuddyTimedOut() const { return m_buddyLiveness.Expired(::GetTickCount64()); }
	const Kademlia::CBuddyLiveness &GetBuddyLiveness() const { return m_buddyLiveness; }
	bool HasBuddyRequestExpired() const { return m_buddyLiveness.RequestExpired(::GetTickCount64()); }
	EKadState GetKadState() const { return m_nKadState; }
	void SetKadState(EKadState nNewS)
	{
		if ((nNewS == KS_CONNECTED_BUDDY || nNewS == KS_INCOMING_BUDDY) && m_nKadState != nNewS) {
			m_buddyLiveness.Reset(::GetTickCount64());
		}
		m_nKadState = nNewS;
	}
	uint8 GetKadVersion() { return m_byKadVersion; }
	void ProcessFirewallCheckUDPRequest(CMemFile *data);

	//! What the peer claimed in CT_MOD_MISCOPTIONS (eMuleAI vendor capabilities). See
	//! src/PeerCapabilities.h.
	const CPeerCapabilities &GetModCapabilities() const { return m_modCapabilities; }
	//! The peer's own IPv6 address from CT_MOD_IP_V6, big-endian, 16 bytes.
	//! Only meaningful while HasModIPv6() is true.
	const uint8_t *GetModIPv6() const { return m_modIPv6; }
	bool HasModIPv6() const { return m_hasModIPv6; }
	//! The same IPv6, only if the peer itself advertised it; Absent for one from a source record,
	//! which another peer named.
	CNetworkAddress GetAdvertisedIPv6() const;
#ifdef ENABLE_IPV6
	//! Replaces a peer's advertised IPv6 after OP_CHANGE_CLIENT_IP validation.
	void UpdateModIPv6(const CNetworkAddress &address);
	void SendPendingIPv6Change();
#endif
	//! The peer's serving buddy's IPv6 address from CT_EMULE_SERVINGBUDDYIPV6, big-endian, 16
	//! bytes. Only meaningful while HasServingBuddyIPv6() is true.
	const uint8_t *GetServingBuddyIPv6() const { return m_servingBuddyIPv6; }
	bool HasServingBuddyIPv6() const { return m_hasServingBuddyIPv6; }
	// Kad added by me
	bool SendBuddyPing();

	/* Returns the client hash type (SO_EMULE, mldonkey, etc) */
	int GetHashType() const;

	/// Checks that a client isn't aggressively re-asking for files. Call on every file request:
	/// a gap below MIN_REQUESTTIME adds 3 to m_Aggressiveness, a longer one subtracts 1, and
	/// the client is banned at 10. Read the verdict with IsClientAggressive(). Currently called
	/// for OP_STARTUPLOADREQ, OP_REASKFILEPING and OP_AICHREQUEST.
	void CheckForAggressive();

	const wxString &GetClientModString() const { return m_strModVersion; }

	const wxString &GetClientVerString() const { return m_fullClientVerString; }

	const wxString &GetVersionString() const { return m_clientVersionString; }

	void UpdateStats();

	/* Returns a pointer to the credits, only for hash purposes */
	void *GetCreditsHash() const { return (void *)credits; }

	uint16 GetLastDownloadingPart() const { return m_lastDownloadingPart; }

	bool GetOSInfoSupport() const { return m_fOsInfoSupport; }

	uint16 GetLastPartAsked() const { return m_lastPartAsked; }

	void SetLastPartAsked(uint16 nPart) { m_lastPartAsked = nPart; }

	CFriend *GetFriend() const { return m_Friend; }

	void SetFriend(CFriend *newfriend) { m_Friend = newfriend; }

	bool IsIdentified() const;
	//! Whether this client proved its identity itself, the last time it was connected. IsIdentified() is
	//! also true for another client with the same hash and address.
	bool HasProvenIdentity() const { return m_provenIdentity.Is(GetUserHash(), GetUserAddress()); }
	//! The same, but not while a new connection has no hello yet: another client can be at its other end.
	bool HasProvenIdentityNow() const
	{
		return HasProvenIdentity() && !(m_identityProofIsOld && IsConnected());
	}
	SecIdent::HashProof GetHashProof() const;
	//! Whether this client has the user hash of a friend, which anyone can send.
	bool HasFriendHash() const;
	//! Whether this client is a friend, as far as we can tell. A friend can have two connections, but
	//! IsFriend() is true for one only.
	bool IsProvenFriend() const;
	//! Whether this client has the hash of a friend and did not prove, so far, that it is the friend.
	bool IsUnprovenFriend() const;
	//! Whether only a signature on its way tells if this client is a friend.
	bool IsFriendOnceProven() const;
	//! Whether the last signature of this client was not the one of the friend whose hash it has. Its
	//! address is then not the one of the friend. True until its next hello.
	bool FailedAsFriend() const;
	//! Whether it signed with a wrong key on the current connection.
	bool HasWrongKeyOfFriend() const { return FailedAsFriend() && !m_identityProofIsOld; }
	//! Whether this client may see our shares.
	bool MaySeeShares() const;
	//! Whether only a signature on its way tells if it may.
	bool MaySeeSharesOnceProven() const;
	//! Whether only a signature on its way tells how to filter its messages.
	bool MessagesAwaitProof() const;

	bool IsBadGuy() const;

	bool SUIFailed() const;

	bool SUINeeded() const;

	bool SUINotSupported() const;

	uint64 GetDownloadedTotal() const;

	uint64 GetUploadedTotal() const;

	double GetScoreRatio() const;

	//! The credit modifier to show the user: no identity gate, unlike GetScoreRatio.
	double GetCreditRatio() const;

	bool SupportsLargeFiles() const { return m_fSupportsLargeFiles; }

	EIdentState GetCurrentIdentState() const
	{
		return credits ? credits->GetCurrentIdentState(GetUserAddress()) : IS_NOTAVAILABLE;
	}

#ifdef __DEBUG__
	/* Kry - Debug. See connection_reason definition comment below */
	void SetConnectionReason(const wxString &reason) { connection_reason = reason; }
#endif

	// Encryption / Obfuscation / ConnectOptions
	bool SupportsCryptLayer() const { return m_fSupportsCryptLayer; }
	bool RequestsCryptLayer() const { return SupportsCryptLayer() && m_fRequestsCryptLayer; }
	bool RequiresCryptLayer() const { return RequestsCryptLayer() && m_fRequiresCryptLayer; }
	// SourceExchange v4 and source seeds use only the three encryption bits.
	uint8_t GetCryptOptions() const
	{
		return static_cast<uint8_t>(
			(RequiresCryptLayer() << 2) | (RequestsCryptLayer() << 1) | SupportsCryptLayer());
	}
	bool SupportsDirectUDPCallback() const
	{
		return ::SupportsDirectCallback(m_fDirectUDPCallback != 0, HasValidHash(), GetKadPort());
	}
	//! What the contact routes read of this client, for the functions of SourceRecord.h.
	SSourceRecord SourceRecord() const;
	SSourceBuddy SourceBuddy() const;
	//! Takes back a record SourceRecord() gave: only what changed, as the ID and address setters
	//! move this client in the client list.
	void ApplySourceRecord(const SSourceRecord &record);
	//! A LowID we can ask to connect with OP_DIRECTCALLBACKREQ. The caller checks CanDoCallback().
	bool IsDirectCallbackPossible() const;
	//! A LowID we download from and can ask through its Kad buddy. The caller checks CanDoCallback().
	bool IsUploadKadBuddyCallbackPossible() const;
	uint64_t GetKadCallbackSentTime() const { return m_kadCallbackSentTime; }
	//! KADEMLIA_CALLBACK_REQ to the buddy, in the current buddy ID layout, for m_reqfile.
	void SendKadBuddyCallbackRequest();
	uint64_t GetDirectCallbackTimeout() const { return m_contact.directCallbackDeadline; }
	bool DirectCallbackExpired(uint64 now) const { return ::DirectCallbackExpired(m_contact, now); }
	//! Our server refused our OP_CALLBACKREQUEST for this client. A download still waiting on it
	//! moves to its next route. Returns true when the client is to be deleted.
	bool ServerCallbackRefused();
	//! The same, for a refusal that names this client and gives a reason (ServerCallbackRefusal).
	bool ServerCallbackRefused(std::uint8_t reason);
	//! Our request's answer window passed (CServerCallbackRequests).
	void ServerCallbackExpired();
	//! The source or its buddy ended our Kad rendezvous or direct NAT-T request
	//! (OP_NATT_FRAME_FAILED).
	void KadStepRefused(EContactRouteReport step) { RefuseKadStep(m_contact, step); }
#ifdef ENABLE_IPV6
	//! From the LowID-to-LowID wait: asks the IPv6 callback again once it is due. Whether it did.
	bool RetryIPv6CallbackRequest();
#endif
	uint64_t GetLastDirectCallbackRequest() const { return m_contact.lastDirectCallbackRequest; }
	bool HasObfuscatedConnectionBeenEstablished() const { return m_hasbeenobfuscatinglately; }

	void SetCryptLayerSupport(bool bVal) { m_fSupportsCryptLayer = bVal ? 1 : 0; }
	void SetCryptLayerRequest(bool bVal) { m_fRequestsCryptLayer = bVal ? 1 : 0; }
	void SetCryptLayerRequires(bool bVal) { m_fRequiresCryptLayer = bVal ? 1 : 0; }
	void SetDirectUDPCallbackSupport(bool bVal) { m_fDirectUDPCallback = bVal ? 1 : 0; }
	void SetConnectOptions(uint8_t options,
		bool encryption = true,
		bool callback = true); // shortcut, sets crypt, callback, etc from the tagvalue we receive
	//! The NAT-T transports a Kad record or a source-exchange answer declared for this source, as
	//! connect-options bits (0x80 uTP, 0x40 QUIC). Another node's word, not the source's hello,
	//! so a hint only; every copy of the source adds its own.
	uint8_t GetDeclaredNatTTransports() const { return m_declaredNatTTransports; }
	//! The connect options a source record names: the crypt bits and, except in a server's record,
	//! the callback bit when @a callback and the NAT-T transports @a origin declares. Returns those
	//! transports.
	uint8_t SetSourceConnectOptions(uint8_t options, EConnectOptionsOrigin origin, bool callback)
	{
		SetConnectOptions(options, true, SourceRecordCallback(origin, callback));
		const uint8_t natT = DeclaredNatTTransports(options, origin);
		m_declaredNatTTransports |= natT;
		return natT;
	}
	bool ShouldReceiveCryptUDPPackets() const;
#ifdef AMULE_UTP_TRANSPORT
	//! Whether our uTP frames to this peer go obfuscated. They are NAT-T datagrams, so over IPv6 a
	//! host that advertises none keys them on the local address it chose.
	bool ShouldObfuscateUtpFrames() const;
#endif
	//! Whether an ed2k stream to this peer should carry obfuscation.
	bool WantsStreamObfuscation() const;

	bool HasDisabledSharedFiles() const { return m_fNoViewSharedFiles; }

private:
	// Sends OP_MESSAGE on the open connection, without SendChatMessage()'s chat bookkeeping.
	void SendChatPacket(const wxString &message);
	void RefreshObfuscationState();
	// Call for each request m_lastPacedRequest tracks.
	void RecordPacedRequest();
	// Takes over the score the client list kept for a deleted client with this user hash.
	void RecallRequestScore();

	CClientCredits *credits;
	CFriend *m_Friend;

	uint64 m_nTransferredUp;
	uint64 m_uploadReadSession = 0; // protected by m_blockListLock; rejects late read completions

	struct TransferredData
	{
		uint32 datalen;
		uint64 timestamp;
	};

	// Upload data rate computation. Atomic: CUploadDiskIOThread reads the rate.
	std::atomic<uint32> m_nUpDatarate;
	void ResetDisplayUploadRate();
	CDisplayRateCounter m_displayUploadRate;
	uint64 m_lastDisplayUploadSample = 0;
	CDisplayRateCounter m_displayDownloadRate;
	uint32 m_nSumForAvgUpDataRate;
	std::list<TransferredData> m_AvarageUDR_list;

	/// Tracks the CPartFiles this source shares.
	struct A4AFStamp
	{
		//! Signifies if this sources has needed parts for this file.
		bool NeededParts;
		//! This is set when we wish to avoid swapping to this file for a while.
		uint64 timestamp;
		//! The origin for this file, taken over by a swap to it.
		ESourceFrom sourceFrom = SF_NONE;
		unsigned sourceFromMask = 0;
	};

	//! I typedef in the name of readability!
	typedef std::map<CPartFile *, A4AFStamp> A4AFList;
	//! This list contains all PartFiles which this client can be used as a source for.
	A4AFList m_A4AF_list;

	/// Helper for SwapToAnotherFile(): true if the file at @a it is a viable A4AF swap target.
	/// @a ignorenoneeded skips the NoNeededParts status check; @a ignoresuspended skips the
	/// timestamp check, which otherwise also resets the timestamp when needed.
	bool IsValidSwapTarget(
		A4AFList::iterator it, bool ignorenoneeded = false, bool ignoresuspended = false);

	CPartFile *m_reqfile;

	void Init();
	void SendClassicCallbackRequest();
	//! The NAT-T steps of a LowID-to-LowID contact; the source then waits in DS_LOWTOLOWIP.
	void StartLowToLowContact();
	//! A connection may answer a LowID-to-LowID step of ours.
	bool LowToLowAnswerAwaited() const;
#ifdef ENABLE_IPV6
	//! OP_IPV6_CALLBACK_REQUEST for this LowID source, when our server can forward it. Whether it went
	//! out. @a fromLowToLowWait: a failure goes back to that wait, not on to the NAT-T steps.
	bool TrySendIPv6CallbackRequest(bool fromLowToLowWait);
	void IPv6CallbackFailed(const wxString &why);
#endif
	void SendDirectCallbackRequest();
	//! `inbound`: an OP_HELLO, which only a peer that dialled us sends.
	bool ProcessHelloTypePacket(const CMemFile &data, bool inbound);
	void SendHelloTypePacket(CMemFile *data);
	void SendFirewallCheckUDPRequest();
	void ClearHelloProperties(); // eMule 0.42
	//! Links the friend entry with our user hash to this client, unless another client proved to be that
	//! friend and this one did not.
	void UpdateFriendLink();
	void UpdateClientMeta(bool countSession);

	CNetworkAddress m_userAddress;
	CNetworkAddress m_connectAddress;
	CNetworkAddress m_helloIPv6Alias;
	bool m_dialingIPv6;
	bool m_preserveIdentityOnHello;
	CNetworkAddress m_preparedDialAddress;
	CNetworkAddress m_dialledIPv6Address;
	CNetworkAddress m_unansweredIPv6Address;
	//! Our dial to the native IPv6 this peer is known by went unanswered. Apart from the field above:
	//! an unanswered advertisement falls back to this address, so one field would alternate.
	CNetworkAddress m_unansweredNativeIPv6;
	uint32 m_dwServerIP;
	uint32 m_nUserIDHybrid;
	uint16_t m_nUserPort;
	int16 m_nServerPort;
	uint32 m_nClientVersion;
	//! Whether this connection has already been counted towards the peer's
	//! session tally in its credit metadata. See ProcessHelloTypePacket.
	bool m_metaSessionCounted = false;
	uint64 m_lastUploadDisplayUpdate;
	uint8 m_byEmuleVersion;
	uint8 m_byDataCompVer;
	bool m_bEmuleProtocol;
	wxString m_Username;
	uint32 m_FullUserIP;
	// EC-delivered peer country (remote GUI only; #439). See the accessors.
	wxString m_countryCode;
	bool m_countryFromCore = false;
	CMD4Hash m_UserHash;
	bool m_HasValidHash;
	uint16 m_nUDPPort;
	uint8 m_byUDPVer;
	uint8 m_bySourceExchange1Ver;
	uint8 m_byAcceptCommentVer;
	uint8 m_byExtendedRequestsVer;
	uint8 m_clientSoft;
	uint64 m_dwLastSourceRequest;
	uint64 m_dwLastAskedForSources;
	uint32 m_browseSearchId;
	//! See IsBrowseEcInitiated.
	bool m_browseEcInitiated;
	//! See PinBrowseSearchId: an ID pinned for the next browse, not yet used.
	bool m_browsePinned;
	bool m_bFriendSlot;
	bool m_bCommentDirty;
	bool m_bIsHybrid;
	bool m_bIsML;
	bool m_bSupportsPreview;
	bool m_bUnicodeSupport;
	uint16 m_nKadPort;
	bool m_bMultiPacket;
	ClientState m_clientState;
	CClientTCPSocket *m_socket;
	bool m_fNeedOurPublicIP; // we requested our IP from this client

	// Kry - Secure User Ident import
	ESecureIdentState m_SecureIdentState;
	uint8 m_byInfopacketsReceived; // have we received the edonkeyprot and emuleprot packet already (see
				       // InfoPacketsReceived() )
	SecIdent::SignatureAddressGuard m_signatureGuard;
	uint32 m_secIdentChallenge = 0; // what we asked this client to sign, 0 for nothing
	SecIdent::ProvenIdentity m_provenIdentity;
	bool m_identityProofIsOld = false; // from a connection before the current one
	uint8 m_bySupportSecIdent;

	uint32 m_byCompatibleClient;
	std::list<CPacket *> m_WaitingPackets_list;
	uint64 m_lastRefreshedDLDisplay;

	// upload
	uint32 CalculateScoreInternal();

	uint8 m_nUploadState;
	uint64 m_dwUploadTime;
	uint32 m_cAsked;
	uint64 m_dwLastUpRequest;
	uint64 m_uploadCallbackSentAt = 0;
	bool m_uploadCallbackSpent = false;
	bool m_uploadDirectCallbackTried = false;
	bool m_uploadKadBuddyCallbackTried = false;
	bool m_uploadCallbackExpected = false;
	uint16 m_uploadTurnFailures = 0;
	uint64 m_lastQueueRankKeepAliveAt = 0;
	uint16 m_unaskedRankingsSent = 0;
	uint16 m_uploadKeepAlivePings = 0;
	uint32 m_nCurSessionUp;
	uint16 m_nUpPartCount;
	CMD4Hash m_requpfileid;
	uint16 m_nUpCompleteSourcesCount;
	uint32 m_score;
	uint16 m_waitingPosition;

	//! Availability of parts for the file the user is requesting. After changing it, call
	//! CKnownFile::UpdatePartsFrequency so the files know the real availability.
	BitVector m_upPartStatus;
	uint16 m_lastPartAsked;
	wxString m_strModVersion;

	std::list<Requested_Block_Struct *> m_BlockRequests_queue;
	uint64 m_lastBlockRequest = 0; // under m_blockListLock
	std::list<Requested_Block_Struct *> m_DoneBlocks_list;
	wxMutex m_blockListLock; // protects m_BlockRequests_queue, m_DoneBlocks_list
	// atomic: the disk I/O thread sets them, the main thread reads and resets them
	std::atomic<bool> m_bDisableCompression{ false };
	std::atomic<bool> m_bIOError{ false };
#ifdef AMULE_SESSION_TRAFFIC_STATS
	std::atomic<bool> m_lowIdToLowIdSession{ false };
	//! Set by ConnectionEstablished() from the connection route.
	std::atomic<bool> m_natTraversalSession{ false };
	std::atomic<bool> m_ipv6Session{ false };
#endif

	friend class CUploadDiskIOThread; // disk I/O thread needs direct access to block queues and session
					  // counters
	friend class CUploadQueue;        // upload queue needs access to m_bIOError

	// download
	bool m_bRemoteQueueFull;
	uint8 m_nDownloadState;
	uint16 m_nPartCount;
	uint64 m_dwLastAskedTime;
#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT)
	bool m_fileRequestLostToSocketSwap = false;
#endif
#ifdef AMULE_NAT_TRAVERSAL
#ifdef AMULE_UTP_TRANSPORT
	bool StartNatTUtpDial();
#endif
#ifdef AMULE_QUIC_TRANSPORT
	bool StartNatTQuicDial();
#ifdef AMULE_UTP_TRANSPORT
	//! Asks the peer for CAPS while our uTP SYN is out.
	void WatchCapsDuringUtpDial();
#endif
#endif
	//! A rendezvous dial with no transport left.
	void EndNatTDial(const wxString &reason);
	//! The hello of a NAT callback's peer: its dial did not fail, however it ends.
	void CompleteNatCallbackOnHello(uint32 helloUserId);
	bool m_natTUtpTried = false;
	bool m_natTQuicTried = false;
#endif
	uint64 m_lastPacedRequest; // last OP_STARTUPLOADREQ, OP_REASKFILEPING or OP_AICHREQUEST sent
	unsigned m_requestScore;   // what those requests score in the source's CheckForAggressive()
	wxString m_clientFilename;
	uint64 m_nTransferredDown;
	uint16 m_lastDownloadingPart; // last Part that was downloading
	uint64 m_dwLastBlockReceived;
	uint16 m_nRemoteQueueRank;
	uint16 m_nOldRemoteQueueRank;
	bool m_bCompleteSource;
	bool m_bReaskPending;
	PeerAddressing::PendingReask m_reask;
	//! Our address on the last hello, which the uploader matches a reask by.
	PeerAddressing::HelloOwnAddress m_helloOwn;
	bool m_bHashsetRequested;

	bool m_writeBufferBlocked = false;
	std::list<Pending_Block_Struct *> m_PendingBlocks_list;
	std::list<Requested_Block_Struct *> m_DownloadBlocks_list;

	// download speed calculation
	float kBpsDown;
	uint64 msReceivedPrev;
	uint32 bytesReceivedCycle;
	// chat
	wxString m_strComment;
	uint8 m_byChatstate;
	uint8 m_nChatCaptchaState = CA_NONE;
	uint32 m_chatCaptchaId = 0;
	uint8 m_cCaptchasSent;
	int8 m_iRating;
	SChatCount m_chat;
	SChatCount m_connectionChat; // on the current connection only
	wxString m_strCaptchaChallenge;
	wxString m_strCaptchaPendingMsg;

	unsigned int m_fHashsetRequesting : 1, // we have sent a hashset request to this client
		m_fNoViewSharedFiles : 1,      // client has disabled the 'View Shared Files' feature,
					       // if this flag is not set, we just know that we don't know
					       // for sure if it is enabled
		m_fSupportsPreview : 1, m_fIsSpammer : 1,
		m_fSentCancelTransfer : 1, // we have sent an OP_CANCELTRANSFER in the current connection
		m_fSharedDirectories : 1,  // client supports OP_ASKSHAREDIRS opcodes
		m_fSupportsAICH : 3, m_fAICHRequested : 1, m_fSupportsLargeFiles : 1,
		m_fSentOutOfPartReqs : 1, m_fExtMultiPacket : 1, m_fRequestsCryptLayer : 1,
		m_fSupportsCryptLayer : 1, m_fRequiresCryptLayer : 1, m_fSupportsSourceEx2 : 1,
		m_fSupportsCaptcha : 1, m_fDirectUDPCallback : 1;

	unsigned int m_fOsInfoSupport : 1;

	/* Razor 1a - Modif by MikaelB */

	bool m_bHelloAnswerPending;

	//! Availability of parts for the file we requested from this user. After changing it, call
	//! CPartFile::UpdatePartsFrequency so the files know the real availability.
	BitVector m_downPartStatus;

	CAICHHash *m_pReqFileAICHHash;

	ESourceFrom m_nSourceFrom;
	unsigned m_sourceFromMask = 0;

	/* Kad Stuff */
	uint8_t m_achBuddyID[16];
	bool m_bBuddyIDValid;
	bool m_bBuddyIDFromKad = false;
	// KADEMLIA_CALLBACK_REQ reads the published buddy hash as a pre-fix aMule wrote it (#1835).
	bool m_bBuddyIdUseAmuleLayout = false;
	// A KADEMLIA_CALLBACK_REQ was sent and the source has not called back since.
	bool m_bBuddyCallbackUnanswered = false;
	// The current buddy was already asked in the other layout.
	bool m_bBuddyOtherLayoutTried = false;
	bool m_bServedBuddy = false;
	uint8 m_servedBuddyOptions = 0;
	uint16 m_servedUdpPort = 0;
	std::vector<uint8_t> m_servedBlock;
	uint16 m_buddyKadUDPPort = 0;
	Kademlia::CKadUDPKey m_buddyKadKey;
	Kademlia::CBuddyRefreshGate m_buddyRefresh;
	uint32 m_nBuddyIP;
	uint32 m_kadSourceIP = 0;
	std::vector<NatRendezvous::SKadEndpoint> m_formerKadEndpoints;
	uint16 m_nBuddyPort;
	// A different buddy address from a Kad result, held back while the stored one answers.
	uint32 m_nBuddyCandidateIP = 0;
	uint16 m_nBuddyCandidatePort = 0;
	// The Kad endpoint of the record that named the candidate, taken with it on a switch.
	uint32 m_nBuddyCandidateKadIP = 0;
	uint16 m_nBuddyCandidateKadPort = 0;
	// The candidate is the buddy we switched away from, asked in one layout only.
	bool m_bBuddyCandidateIsFormer = false;
	// When the last KADEMLIA_CALLBACK_REQ was sent, and when the next one may go, 0 for at once.
	uint64_t m_kadCallbackSentTime = 0;
	uint64_t m_kadCallbackRetryTime = 0;
	// The record carried `bpv` (#2513): a pointer at ~userHash names the current buddy. Such a
	// source is asked in its one buddy ID layout, and its pointer is looked up once its buddies fail.
	bool m_kadPointerMarked = false;
	// The source IP the storer recorded for that record, which a pointer must share (§5.6.2).
	uint32 m_kadRecordIP = 0;
	uint8 m_kadRecordType = 0;
	// The buddy asked last came from the pointer.
	bool m_kadPointerBuddyAsked = false;
	// Pointer lookups in a row that gave this source no buddy; reset once it is reached.
	uint8 m_kadPointerMisses = 0;
	// The source waits for its pointer lookup, and where it is in the buddies that names.
	bool m_kadPointerWaiting = false;
	unsigned m_kadPointerNext = 0;
	SSourceContactState m_contact;
	EContactRouteReport m_uploadCallbackRoute{};
	EConnectionOpener m_answerOpener = EConnectionOpener::Dial;
	std::uint8_t m_connectionRoute = 0;
	// Routes kept for when every route this client has failed: a server route from a source we do
	// not trust to replace ours, and an address it cannot use yet.
	SStoredSourceRoute m_serverCandidate;
	SStoredSourceRoute m_lastResortIPv4;
	SStoredSourceRoute m_lastResortIPv6;
	// The routes a fallback left behind.
	std::vector<CDeadSourceKey> m_formerDeadSourceKeys;
	// Routes where another host answered: alive, and not this source, so never recorded as dead.
	std::vector<CDeadSourceKey> m_otherHostKeys;
	// The IPv4 identity came from a fallback and no hello came from it yet.
	bool m_identityFromFallback = false;
	// SSourceRoutes::routeUnproven of the route in use.
	bool m_routeUnproven = false;
	// The advertised IPv6 came from a source record, not from the peer's own hello.
	bool m_modIPv6FromRecord = false;

	EKadState m_nKadState;

	uint8 m_byKadVersion;

	/* eMuleAI vendor capabilities, parsed from the CT_MOD_* hello tags */
	CPeerCapabilities m_modCapabilities;
	uint8_t m_declaredNatTTransports = 0;
	uint8_t m_modIPv6[16];
	uint8_t m_servingBuddyIPv6[16];
	bool m_hasModIPv6;
	bool m_hasServingBuddyIPv6;
#ifdef ENABLE_IPV6
	bool m_pendingIPv6Change;
	bool m_ipv6ChangeHelloComplete;
#endif

	Kademlia::CBuddyLiveness m_buddyLiveness;
#ifdef ENABLE_IPV6
	//! The request in the client list is an OP_IPV6_CALLBACK_REQUEST.
	bool m_ipv6CallbackPending = false;
	bool m_ipv6CallbackFromWait = false;
	uint64 m_nextIPv6CallbackTry = 0;
#endif

	//! This keeps track of aggressive requests for files.
	uint16 m_Aggressiveness;
	//! This tracks the time of the last time since a file was requested
	uint64 m_LastFileRequest;

	bool m_OSInfo_sent;

	wxString m_clientSoftString;    /* software name */
	wxString m_clientVerString;     /* version + optional mod name */
	wxString m_clientVersionString; /* version string */
	wxString m_fullClientVerString; /* full info string */
	wxString m_sClientOSInfo;
	wxString m_pendingMessage;

	int SecIdentSupRec;

	CKnownFile *m_uploadingfile;

	// needed for stats
	uint32 m_lastClientSoft;
	uint32 m_lastClientVersion;
	wxString m_lastOSInfo;

	/* Calculation of last average speed */
	uint32 m_lastaverage;
	uint64 m_last_block_start;
	uint64 m_minRTT; // smoothed floor (ms) of measured request->first-byte round-trips from this
			 // source; 0 = not yet measured. Drives the BDP-adaptive request depth.

	/* Save the encryption status for display when disconnected */
	bool m_hasbeenobfuscatinglately;

	/* Kry - debug aid: clients created only to check their data carry the reason here, and are
	   disconnected once checked. */
#ifdef __DEBUG__
	wxString connection_reason;
#endif
};

//! Thrown by a hello that another host sent on an unproven route: the connection ends, and the
//! route counts as failed, without the error state that drops the source.
struct CHelloFromOtherHost
{
	wxString reason;
};
// Extended Source Exchange address checks: IsGoodIP, the IP filter and the ban list.
ExtSX::SAddressFilter MakeExtendedSourceAddressFilter();

#endif // UPDOWNCLIENT_H
// File_checked_for_headers
