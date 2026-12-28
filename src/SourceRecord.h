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

#ifndef SOURCE_RECORD_H
#define SOURCE_RECORD_H

#include "KadBuddyMergePolicy.h"
#include "NetworkAddress.h"
#include "NetworkFunctions.h" // Needed for IsLowID and IsHighIDOf
#include "PeerAddressing.h"   // Needed for IdentityAfterHello
#include "PeerCapabilities.h" // Needed for EConnectOptionsOrigin
#include "SourceRoutePolicy.h"
#include "StoredSourceRoute.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

// What a download source's contact routes read of its client record, and what changes them: the
// record a source list gives, a duplicate merged into it, a hello, and an ID change. The client
// takes a snapshot (CUpDownClient::SourceRecord()), passes it through these, and takes it back.

//! The route a new client record names (CUpDownClient's constructor). An ed2k HighID is the IPv4
//! in network order and a Kad one in host order; a LowID has no address yet.
inline SStoredSourceRoute NewSourceRoute(std::uint16_t port,
	std::uint32_t userID,
	std::uint32_t serverIP,
	std::uint16_t serverPort,
	bool ed2kID)
{
	SStoredSourceRoute route;
	route.id = ed2kID && !IsLowID(userID) ? CNetworkAddress::SwapOctets(userID) : userID;
	if (!IsLowID(route.id)) {
		route.address = CNetworkAddress::FromIPv4NetworkOrder(
			ed2kID ? userID : CNetworkAddress::SwapOctets(userID));
	}
	route.serverIP = serverIP;
	route.serverPort = serverPort;
	route.tcpPort = port;
	return route;
}

//! The direct callback bit of a connect-options byte.
inline bool DirectCallbackOfOptions(std::uint8_t options, bool callback)
{
	return (options & 0x08) != 0 && callback;
}

//! A server's source record uses the direct callback bit for something else.
inline bool SourceRecordCallback(EConnectOptionsOrigin origin, bool callback)
{
	return callback && origin != EConnectOptionsOrigin::ServerSourceRecord;
}

//! A source's Kad buddy as its record names it, with the fallback and the pointer route.
struct SSourceBuddy
{
	std::array<std::uint8_t, 16> id{};
	bool idValid = false;
	//! The ID came from TAG_BUDDYHASH rather than from source exchange.
	bool idFromKad = false;
	std::uint32_t ip = 0;
	std::uint16_t port = 0;
	//! The source's own Kad IP, as the record with the buddy names it. Its port is the Kad port.
	std::uint32_t kadSourceIP = 0;
	std::uint32_t candidateIP = 0;
	std::uint16_t candidatePort = 0;
	std::uint32_t candidateKadIP = 0;
	std::uint16_t candidateKadPort = 0;
	bool candidateIsFormer = false;
	bool pointerMarked = false;
	std::uint32_t pointerRecordIP = 0;
	std::uint8_t pointerRecordType = 0;
};

/**
 * CUpDownClient::SetBuddyID(). A source published without a buddy hash reaches us as 16 zero bytes:
 * that is no ID, as a buddy route looking up the zero Kad ID would find no node.
 */
inline void AssignBuddyID(SSourceBuddy &buddy, const std::uint8_t *id, bool fromKad)
{
	if (id == nullptr || std::all_of(id, id + 16, [](std::uint8_t byte) { return byte == 0; })) {
		buddy.id.fill(0);
		buddy.idValid = false;
		buddy.idFromKad = false;
		return;
	}
	std::copy_n(id, buddy.id.size(), buddy.id.begin());
	buddy.idValid = true;
	buddy.idFromKad = fromKad;
}

struct SSourceRecord
{
	std::uint32_t id = 0;
	CNetworkAddress userAddress;
	CNetworkAddress connectAddress;
	CNetworkAddress helloIPv6Alias;
	std::uint32_t serverIP = 0;
	std::uint16_t serverPort = 0;
	std::uint16_t userPort = 0;
	std::uint16_t kadPort = 0;
	//! As declared; SupportsDirectCallback() needs more.
	bool directCallbackFlag = false;
	bool hashKnown = false;
	SSourceBuddy buddy;
	SStoredSourceRoute serverCandidate;
	SStoredSourceRoute lastResortIPv4;
	SStoredSourceRoute lastResortIPv6;
	bool identityFromFallback = false;
	bool routeUnproven = false;
	//! SourceRouteBit() of each route that failed since the last completed hello.
	unsigned failedRoutes = 0;
};

//! The record a new client starts from (CUpDownClient's constructor).
inline SSourceRecord NewSourceRecord(std::uint16_t port,
	std::uint32_t userID,
	std::uint32_t serverIP,
	std::uint16_t serverPort,
	bool ed2kID)
{
	const SStoredSourceRoute route = NewSourceRoute(port, userID, serverIP, serverPort, ed2kID);
	SSourceRecord record;
	record.id = route.id;
	record.connectAddress = route.address;
	record.serverIP = route.serverIP;
	record.serverPort = route.serverPort;
	record.userPort = route.tcpPort;
	return record;
}

inline bool SupportsDirectCallback(bool flag, bool hashKnown, std::uint16_t kadPort)
{
	return flag && hashKnown && kadPort != 0;
}

inline bool SupportsDirectCallback(const SSourceRecord &record)
{
	return SupportsDirectCallback(record.directCallbackFlag, record.hashKnown, record.kadPort);
}

//! Where a client is reached: the address its hello gave, else the one its record gave.
inline CNetworkAddress ReachAddressOf(const SSourceRecord &record)
{
	return record.userAddress.IsPresent() ? record.userAddress : record.connectAddress;
}

inline SStoredSourceRoute StoredRouteOf(const SSourceRecord &record)
{
	SStoredSourceRoute route;
	route.id = record.id;
	route.address = ReachAddressOf(record);
	route.serverIP = record.serverIP;
	route.serverPort = record.serverPort;
	route.tcpPort = record.userPort;
	route.kadPort = record.kadPort;
	route.directCallback = SupportsDirectCallback(record);
	return route;
}

inline SSourceRoutes RoutesOf(const SSourceRecord &record)
{
	SSourceRoutes routes;
	routes.route = StoredRouteOf(record);
	routes.serverCandidate = record.serverCandidate;
	routes.lastResortIPv4 = record.lastResortIPv4;
	routes.lastResortIPv6 = record.lastResortIPv6;
	routes.identityFromFallback = record.identityFromFallback;
	routes.routeUnproven = record.routeUnproven;
	return routes;
}

//! CUpDownClient::SetUserAddress(): the client takes @a address as its identity.
inline void MoveUserAddress(SSourceRecord &record, const CNetworkAddress &address)
{
	const PeerAddressing::PeerIdentity moved =
		PeerAddressing::IdentityAfterMove({ record.userAddress, record.helloIPv6Alias }, address);
	record.helloIPv6Alias = moved.alias;
	record.userAddress = moved.user;
	record.connectAddress = moved.user;
}

inline void ApplyRoutesTo(SSourceRecord &record, const SSourceRoutes &routes)
{
	const SStoredSourceRoute &route = routes.route;
	record.id = route.id;
	if (!(route.address == ReachAddressOf(record))) {
		MoveUserAddress(record, route.address);
	}
	record.serverIP = route.serverIP;
	record.serverPort = route.serverPort;
	record.userPort = route.tcpPort;
	record.kadPort = route.kadPort;
	if (route.directCallback != SupportsDirectCallback(record)) {
		record.directCallbackFlag = route.directCallback;
	}
	record.serverCandidate = routes.serverCandidate;
	record.lastResortIPv4 = routes.lastResortIPv4;
	record.lastResortIPv6 = routes.lastResortIPv6;
	record.identityFromFallback = routes.identityFromFallback;
	record.routeUnproven = routes.routeUnproven;
}

//! A Kad source search result that passed its checks (CDownloadQueue::KademliaSearchFile()).
struct SKadSourceResult
{
	unsigned type = 0;
	//! TAG_SOURCEIP, in host order.
	std::uint32_t ip = 0;
	std::uint16_t tcpPort = 0;
	std::uint16_t udpPort = 0;
	std::array<std::uint8_t, 16> buddyID{};
	std::uint32_t buddyIP = 0;
	std::uint16_t buddyPort = 0;
	//! The record carries the pointer route (types 3 and 5), or is used for it (type 7).
	bool pointer = false;
};

//! The ID the client of a Kad result is made with: a HighID at its IP (types 1 and 4), else a
//! firewalled source.
inline std::uint32_t KadSourceUserID(const SKadSourceResult &result)
{
	return result.type == 1 || result.type == 4 ? result.ip : 1;
}

/**
 * What a Kad result adds to the record of a client made with KadSourceUserID(), before its connect
 * options: for a source behind a buddy (types 3 and 5), the buddy and its own IP, kept only for the
 * rendezvous and to match its callback; for a source that takes a direct UDP callback (6), its IP,
 * which cannot be dialled; and the pointer route (3, 5 and 7).
 */
inline void ApplyKadSourceResult(SSourceRecord &record, const SKadSourceResult &result)
{
	record.kadPort = result.udpPort;
	// Its user hash is the contact's Kad ID.
	record.hashKnown = true;
	const std::uint32_t ed2kIP = CNetworkAddress::SwapOctets(result.ip);
	if (result.type == 3 || result.type == 5) {
		AssignBuddyID(record.buddy, result.buddyID.data(), true);
		record.buddy.ip = result.buddyIP;
		record.buddy.port = result.buddyPort;
		record.buddy.kadSourceIP = ed2kIP;
	} else if (result.type == 6) {
		MoveUserAddress(record, CNetworkAddress::FromIPv4NetworkOrderOrAbsent(ed2kIP));
	}
	if (result.pointer && (result.type == 3 || result.type == 5 || result.type == 7)) {
		record.buddy.pointerMarked = true;
		record.buddy.pointerRecordIP = result.ip;
		record.buddy.pointerRecordType = static_cast<std::uint8_t>(result.type);
	}
}

//! What a duplicate's buddy did to the copy we keep.
struct SSourceBuddyMerge
{
	SKadBuddyMerge merge;
	//! The Kad endpoint the duplicate names was taken.
	bool tookKadEndpoint = false;
	//! The duplicate's buddy is now the fallback.
	bool storedCandidate = false;
};

/**
 * CUpDownClient::AdoptKadBuddy(): takes the ID and address DecideKadBuddyMerge() takes, with the
 * Kad endpoint of the record that names them, and keeps a buddy it does not take as the fallback.
 * A buddy route taken is untried again.
 */
inline SSourceBuddyMerge MergeSourceBuddy(SSourceBuddy &kept,
	std::uint16_t &keptKadPort,
	unsigned &failedRoutes,
	const SSourceBuddy &incoming,
	std::uint16_t incomingKadPort,
	bool incomingFromKad)
{
	SKadBuddyMergeFacts facts;
	facts.incomingHasID = incoming.idValid;
	facts.existingHasID = kept.idValid;
	facts.incomingIDFromKad = incoming.idFromKad;
	facts.existingIDFromKad = kept.idFromKad;
	facts.incomingHasAddress = incoming.ip != 0 && incoming.port != 0;
	facts.existingHasAddress = kept.ip != 0 && kept.port != 0;
	facts.sameAddress = kept.ip == incoming.ip && kept.port == incoming.port;
	facts.incomingFromKad = incomingFromKad;
	SSourceBuddyMerge result;
	result.merge = DecideKadBuddyMerge(facts);
	const SKadBuddyMerge &merge = result.merge;

	if (merge.takeID) {
		AssignBuddyID(kept, incoming.id.data(), incoming.idFromKad);
	}
	// A rendezvous through a buddy must expect, punch and dial the source where the record that
	// names that buddy says. That holds for the buddy we already use too, as a source from extended
	// source exchange arrives with its buddy address.
	const bool incomingHasKadEndpoint = incoming.kadSourceIP != 0 && incomingKadPort != 0;
	if (incomingHasKadEndpoint &&
		(merge.takeAddress || (facts.incomingHasAddress && facts.sameAddress))) {
		kept.kadSourceIP = incoming.kadSourceIP;
		keptKadPort = incomingKadPort;
		result.tookKadEndpoint = true;
	}
	if (merge.takeAddress) {
		kept.ip = incoming.ip;
		kept.port = incoming.port;
		kept.candidateIP = 0;
		kept.candidatePort = 0;
		kept.candidateKadIP = 0;
		kept.candidateKadPort = 0;
		kept.candidateIsFormer = false;
	}
	// The record's Kad endpoint is kept with the candidate, whichever node returned it again.
	if (merge.storeCandidate && incomingHasKadEndpoint && kept.candidateIP == incoming.ip &&
		kept.candidatePort == incoming.port) {
		kept.candidateKadIP = incoming.kadSourceIP;
		kept.candidateKadPort = incomingKadPort;
	}
	// One Kad search returns the same fallback from several nodes.
	if (merge.storeCandidate &&
		(kept.candidateIP != incoming.ip || kept.candidatePort != incoming.port)) {
		kept.candidateIP = incoming.ip;
		kept.candidatePort = incoming.port;
		kept.candidateKadIP = incomingHasKadEndpoint ? incoming.kadSourceIP : 0;
		kept.candidateKadPort = incomingHasKadEndpoint ? incomingKadPort : 0;
		kept.candidateIsFormer = false;
		result.storedCandidate = true;
	}
	// Only a Kad record carries the pointer route; the copy we keep may have come another way.
	// A copy whose buddy is taken also gives the record the route now comes from.
	if (incoming.pointerMarked && (!kept.pointerMarked || merge.takeAddress)) {
		kept.pointerMarked = true;
		kept.pointerRecordIP = incoming.pointerRecordIP;
		kept.pointerRecordType = incoming.pointerRecordType;
	}
	if (merge.takeID || merge.takeAddress) {
		failedRoutes &= ~SourceRouteBit(ESourceRoute::KadBuddy);
		if (keptKadPort == 0) {
			keptKadPort = incomingKadPort;
		}
	}
	return result;
}

//! What CUpDownClient::AdoptContactRoutes() knows of a duplicate beside its record.
struct SRouteMergeContext
{
	//! A connected client proved its route with a hello, which outranks any source list.
	bool keptConnected = false;
	//! The duplicate came from the server we are connected to, and names it.
	bool incomingFromOurServer = false;
	bool keptHasAdvertisedIPv6 = false;
};

inline SSourceRouteMergeFacts RouteMergeFactsOf(
	const SSourceRecord &incoming, const SRouteMergeContext &context)
{
	SSourceRouteMergeFacts facts;
	const bool incomingLowID = IsLowID(incoming.id);
	const bool connectIPv4 = incoming.connectAddress.ToIPv4NetworkOrderOrZero() != 0;
	facts.incomingServerLowID =
		incomingLowID && incoming.id > 1 && incoming.serverIP != 0 && incoming.serverPort != 0;
	facts.incomingDirectCallback =
		SupportsDirectCallback(incoming) && connectIPv4 && incoming.kadPort != 0;
	facts.incomingHighIDIPv4 = !incomingLowID && connectIPv4;
	facts.incomingTrusted = !context.keptConnected && context.incomingFromOurServer;
#ifdef ENABLE_IPV6
	facts.existingHasAdvertisedIPv6 = context.keptHasAdvertisedIPv6;
	facts.incomingRoutableIPv6 =
		incoming.userAddress.IsGloballyRoutableIPv6() && !incoming.userAddress.IsIPv4Mapped();
#endif
	return facts;
}

//! The routes a merge takes are untried again. One taken for the route the client is on,
//! @a current, is marked refreshed.
inline void NoteRouteMerge(unsigned &failedRoutes,
	unsigned &refreshedRoutes,
	ESourceRoute current,
	const SSourceRouteMerge &merge)
{
	if (merge.takeServerRoute) {
		failedRoutes &= ~SourceRouteBit(ESourceRoute::ServerCallback);
		if (current == ESourceRoute::ServerCallback) {
			refreshedRoutes |= SourceRouteBit(ESourceRoute::ServerCallback);
		}
	}
	if (merge.replaceWithHighID) {
		failedRoutes &= ~SourceRouteBit(ESourceRoute::Dial);
		if (current == ESourceRoute::Dial) {
			refreshedRoutes |= SourceRouteBit(ESourceRoute::Dial);
		}
	}
	if (merge.takeDirectCallback) {
		failedRoutes &= ~SourceRouteBit(ESourceRoute::DirectUdpCallback);
	}
}

/**
 * CUpDownClient::AdoptContactRoutes() after the buddy: the routes MergeSourceRoutes() takes from a
 * duplicate, on the routes @a chainStart a running chain started from when it has one.
 */
inline SSourceRouteMerge MergeRecordRoutes(SSourceRecord &kept,
	const SSourceRecord &incoming,
	const SSourceRouteMergeFacts &facts,
	const SSourceRoutes *chainStart,
	ESourceRoute current,
	unsigned &refreshedRoutes)
{
	SSourceRoutes routes = RoutesOf(kept);
	const SSourceRouteMerge merge = MergeSourceRoutes(routes, facts, StoredRouteOf(incoming), chainStart);
	ApplyRoutesTo(kept, routes);
	NoteRouteMerge(kept.failedRoutes, refreshedRoutes, current, merge);
	return merge;
}

//! The route tags a hello carried, and the ID, port and server it names.
struct SHelloRoutes
{
	//! OP_HELLOANSWER: the properties of an earlier hello were not cleared first.
	bool answer = false;
	std::uint32_t id = 0;
	std::uint16_t userPort = 0;
	std::uint32_t serverIP = 0;
	std::uint16_t serverPort = 0;
	bool udpPortsTag = false;
	std::uint16_t kadPort = 0;
	bool buddyIPTag = false;
	std::uint32_t buddyIP = 0;
	bool buddyPortTag = false;
	std::uint16_t buddyPort = 0;
	bool miscOptions1Tag = false;
	bool directCallback = false;
	//! The peer was one we serve as its Kad buddy, and its Kad state (HelloDropsKadBuddy()).
	bool servedBuddy = false;
	EKadState kadState = KS_NONE;
};

//! Drops the buddy ID, its address and the fallback buddy. Whether there was any.
inline bool DropBuddyRoute(SSourceBuddy &buddy)
{
	if (!buddy.idValid && buddy.ip == 0 && buddy.port == 0 && buddy.candidateIP == 0) {
		return false;
	}
	AssignBuddyID(buddy, nullptr, false);
	buddy.ip = 0;
	buddy.port = 0;
	buddy.candidateIP = 0;
	buddy.candidatePort = 0;
	buddy.candidateKadIP = 0;
	buddy.candidateKadPort = 0;
	buddy.candidateIsFormer = false;
	return true;
}

/**
 * What a hello writes into the record (CUpDownClient::ProcessHelloTypePacket()). An OP_HELLO
 * restates the Kad port and the direct callback bit (ClearHelloProperties()); either hello
 * overwrites what it carries and keeps the rest, but for a buddy it does not name
 * (HelloDropsKadBuddy()). Whether it dropped one.
 */
inline bool ApplyHelloRoutes(SSourceRecord &record, const SHelloRoutes &hello)
{
	if (!hello.answer) {
		record.kadPort = 0;
		record.directCallbackFlag = false;
	}
	record.id = hello.id;
	if (hello.udpPortsTag) {
		record.kadPort = hello.kadPort;
	}
	if (hello.buddyIPTag) {
		record.buddy.ip = hello.buddyIP;
	}
	if (hello.buddyPortTag) {
		record.buddy.port = hello.buddyPort;
	}
	if (hello.miscOptions1Tag) {
		record.directCallbackFlag = hello.directCallback;
	}
	record.userPort = hello.userPort;
	record.serverIP = hello.serverIP;
	record.serverPort = hello.serverPort;
	return HelloDropsKadBuddy(hello.buddyIPTag, hello.servedBuddy, hello.kadState) &&
	       DropBuddyRoute(record.buddy);
}

/**
 * The identity a hello from @a peer gives (CUpDownClient::ProcessHelloTypePacket()): it moves to
 * the socket's address unless the hello answers our dial of the advertised IPv6, and a HighID is
 * stored as that address in the hybrid form. An old client sends no ID, and a HighID at an IP
 * ending in .0 looks like a LowID. Whether the identity moved, to the same address or not.
 */
inline bool ApplyHelloIdentity(SSourceRecord &record, const CNetworkAddress &peer, bool preserveIdentity)
{
	const PeerAddressing::HelloIdentity next = PeerAddressing::IdentityAfterHello(
		{ record.userAddress, record.helloIPv6Alias }, peer, preserveIdentity);
	if (next.moved) {
		MoveUserAddress(record, peer);
	}
	record.helloIPv6Alias = next.identity.alias;
	// A hello from the identity's own address proves it.
	if (record.userAddress == PeerAddressing::IndexKey(peer)) {
		record.identityFromFallback = false;
	}
	const std::uint32_t ip = record.userAddress.ToIPv4NetworkOrderOrZero();
	if (!IsLowID(record.id) || record.id == 0 || IsHighIDOf(record.id, ip)) {
		record.id = CNetworkAddress::SwapOctets(ip);
	}
	return next.moved;
}

//! CUpDownClient::ConnectionEstablished(): the hellos prove the route, and every route works again.
inline void NoteConnectionEstablished(SSourceRecord &record)
{
	record.routeUnproven = false;
	record.failedRoutes = 0;
}

/**
 * OP_CHANGE_CLIENT_ID: the peer moved to another server. A LowID is taken only on a server we know,
 * @a knownServerPort being its port; a HighID only when it is the peer's own IP, and its server
 * then only when we know it. No checked client sends it to aMule: eMuleAI sends it only to eMule
 * and eDonkey.
 */
inline void ApplyClientIdChange(SSourceRecord &record,
	std::uint32_t newID,
	std::uint32_t newServerIP,
	std::optional<std::uint16_t> knownServerPort)
{
	if (IsLowID(newID)) {
		if (knownServerPort) {
			record.id = newID;
			record.serverIP = newServerIP;
			record.serverPort = *knownServerPort;
		}
	} else if (newID == record.userAddress.ToIPv4NetworkOrderOrZero()) {
		record.id = CNetworkAddress::SwapOctets(newID);
		if (knownServerPort) {
			record.serverIP = newServerIP;
			record.serverPort = *knownServerPort;
		}
	}
}

//! Our own connections, as CamuleApp::CanDoCallback() reads them.
struct SOwnConnections
{
	bool kadConnected = false;
	bool kadFirewalled = true;
	bool serverConnected = false;
	bool serverLowID = true;
	std::uint32_t serverIP = 0;
	std::uint16_t serverPort = 0;
};

/**
 * CamuleApp::CanDoCallback(): whether a source on the given server can call us back. Kad open lets
 * any source in, but a LowID on our own server is not asked through Kad: a callback to the server
 * we are LowID on breaks the protocol and gets us banned.
 */
inline bool CanTakeCallback(
	const SOwnConnections &own, std::uint32_t sourceServerIP, std::uint16_t sourceServerPort)
{
	if (own.kadConnected) {
		if (own.serverConnected) {
			if (!own.serverLowID) {
				return true;
			}
			return !own.kadFirewalled &&
			       !(sourceServerIP == own.serverIP && sourceServerPort == own.serverPort);
		}
		return !own.kadFirewalled;
	}
	return own.serverConnected && !own.serverLowID;
}

//! What CUpDownClient::SourceRouteFacts() reads beside the record.
struct SSourceContactContext
{
	//! Unset during shutdown, when the server connection is gone: no server route then.
	bool connectionsKnown = true;
	SOwnConnections own;
	//! Our UDP port is on: a direct callback needs it.
	bool ourUdpPort = true;
	//! The Kad pointer route is on.
	bool kadPointerEnabled = false;
	//! The source's server would wake it for us, or will once its UDP key is there.
	bool foreignNatCallback = false;
};

//! CUpDownClient::IsDirectCallbackPossible(). The caller checks CanTakeCallback().
inline bool IsDirectCallbackPossible(const SSourceRecord &record, bool ourUdpPort)
{
	return IsLowID(record.id) && SupportsDirectCallback(record) && ourUdpPort &&
	       record.connectAddress.ToIPv4NetworkOrderOrZero() != 0;
}

//! The pointer is keyed by the user hash: a marker-only hash (#2566) is shared by many peers.
inline bool UsesKadPointerRoute(const SSourceRecord &record, bool enabled)
{
	return record.buddy.pointerMarked && record.hashKnown && enabled;
}

//! Every callback route carries IPv4 only: an IPv6 dial is a dial.
inline bool CallbackOnlyContact(const SSourceRecord &record, bool dialIPv6)
{
	return IsLowID(record.id) && !dialIPv6;
}

inline SSourceRouteFacts SourceRouteFactsOf(
	const SSourceRecord &record, const SSourceContactContext &context, bool callbackOnly)
{
	SSourceRouteFacts facts;
	facts.callbackOnly = callbackOnly;
	facts.directCallback = IsDirectCallbackPossible(record, context.ourUdpPort);
	// A source with the pointer route has a buddy to ask once its pointer names one.
	facts.hasBuddyID = record.buddy.idValid || UsesKadPointerRoute(record, context.kadPointerEnabled);
	facts.kadConnected = context.own.kadConnected;
	if (context.connectionsKnown) {
		// A HighID known by its IPv6 has ID 0 here, which no server can call.
		facts.onOurServer = record.id != 0 && context.own.serverConnected &&
				    record.serverIP == context.own.serverIP &&
				    record.serverPort == context.own.serverPort;
		facts.canTakeCallback = CanTakeCallback(context.own, record.serverIP, record.serverPort);
		facts.foreignNatCallback = callbackOnly && context.foreignNatCallback;
	}
	facts.failed = record.failedRoutes;
	return facts;
}

//! TryToContact(): a LowID that cannot call us back is reached LowID to LowID, whatever its routes.
inline bool ContactsLowToLow(bool callbackOnly, bool canTakeCallback)
{
	return callbackOnly && !canTakeCallback;
}

#endif // SOURCE_RECORD_H
