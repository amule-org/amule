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

// Every history of a source record up to four steps, replayed through the functions the client
// runs (SourceRecord.h), and each route TryToContact() then takes checked against what the source
// said last. The source's word is a hello, an ID change, or our server's answer. A Kad record or a
// source exchange entry is another node's word: what a later one names is taken beside it.
//
// Not modelled: IPv6, the fallback routes a failed route moves to, how a duplicate is matched, and
// an ID change that names a server we do not know, which no checked client sends to aMule. Every
// server the record names, other than ours, is taken to wake the source (the foreign NAT callback).

#include <muleunit/test.h>

#include <SourceRecord.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace muleunit;

DECLARE_SIMPLE(SourceRecordModel)

namespace
{
// IPv4 in network order.
constexpr std::uint32_t kIPA = 0x0403020A;
constexpr std::uint32_t kIPB = 0x0503020B;
// An IP ending in .0, whose ed2k ID looks like a LowID.
constexpr std::uint32_t kIPC = 0x0003020C;
constexpr std::uint16_t kTcpPort = 4662;
constexpr std::uint16_t kKadPort = 4672;
constexpr std::uint32_t kLowID1 = 12345;
constexpr std::uint32_t kLowID2 = 23456;

struct SServer
{
	std::uint32_t ip = 0;
	std::uint16_t port = 0;
	bool operator==(const SServer &other) const { return ip == other.ip && port == other.port; }
};
constexpr SServer kServer1{ 0x01010150, 4661 };
constexpr SServer kServer2{ 0x02020251, 4242 };

struct SBuddy
{
	std::uint8_t idByte;
	std::uint32_t ip;
	std::uint16_t port;
};
constexpr SBuddy kBuddyX{ 0x11, 0x0707075A, 5001 };
constexpr SBuddy kBuddyY{ 0x22, 0x0808085B, 5002 };

enum class EEvent
{
	ServerHighIDA,
	ServerHighIDB,
	ServerLowID,
	Kad1A,
	Kad4B,
	Kad3X,
	Kad5Y,
	Kad6A,
	Kad7,
	ExchangeHighIDB,
	ExchangeLowID,
	HelloHighIDA,
	HelloLowID,
	HelloLowIDBuddyX,
	HelloKadOnlyBuddyY,
	HelloHighIDB,
	HelloHighIDC,
	IdLowIDKnownServer,
	IdHighIDA,
	OurServerChanges,
	Count
};

const char *Name(EEvent event)
{
	switch (event) {
	case EEvent::ServerHighIDA:
		return "our server: HighID at A";
	case EEvent::ServerHighIDB:
		return "our server: HighID at B";
	case EEvent::ServerLowID:
		return "our server: LowID";
	case EEvent::Kad1A:
		return "Kad type 1 at A";
	case EEvent::Kad4B:
		return "Kad type 4 at B";
	case EEvent::Kad3X:
		return "Kad type 3, buddy X";
	case EEvent::Kad5Y:
		return "Kad type 5, buddy Y";
	case EEvent::Kad6A:
		return "Kad type 6 at A";
	case EEvent::Kad7:
		return "Kad type 7";
	case EEvent::ExchangeHighIDB:
		return "source exchange: HighID at B on server 2";
	case EEvent::ExchangeLowID:
		return "source exchange: LowID on server 2";
	case EEvent::HelloHighIDA:
		return "hello: HighID from A, server 1, no buddy";
	case EEvent::HelloLowID:
		return "hello: LowID from A, server 1, no buddy";
	case EEvent::HelloLowIDBuddyX:
		return "hello: LowID from A, server 2, buddy X";
	case EEvent::HelloKadOnlyBuddyY:
		return "hello: Kad only from A, no server, buddy Y, direct callback";
	case EEvent::HelloHighIDB:
		return "hello: HighID from B, server 2, no buddy";
	case EEvent::HelloHighIDC:
		return "hello: HighID from C, an IP ending in .0";
	case EEvent::IdLowIDKnownServer:
		return "ID change: LowID on server 2";
	case EEvent::IdHighIDA:
		return "ID change: HighID at A on server 2";
	case EEvent::OurServerChanges:
		return "we move to server 2";
	case EEvent::Count:
		break;
	}
	return "?";
}

// What the source said last, and when. Another node's word that comes later may be newer, so what
// it names is taken beside the source's own word.
struct STruth
{
	//! The address the last hello came from.
	std::uint32_t connectedIP = 0;
	bool known = false;
	bool lowID = false;
	std::uint32_t ip = 0;
	//! The HighID addresses later records name.
	std::vector<std::uint32_t> laterIPs;
	bool serverKnown = false;
	SServer server;
	std::vector<SServer> laterServers;
	//! Whether the last hello offered a direct UDP callback, or a later record did.
	bool directKnown = false;
	bool directOffered = false;
	int lastHello = -1;
	bool lastHelloHadBuddy = false;
	int buddyAt = -1;
	//! The event that gave the source's last word.
	EEvent word = EEvent::Count;
};

struct SState
{
	bool hasRecord = false;
	bool connected = false;
	SSourceRecord record;
	SServer ours = kServer1;
	STruth truth;
	int step = 0;
	EEvent event = EEvent::Count;
};

void Take(SState &state, const SSourceRecord &incoming, bool fromKad, bool fromOurServer)
{
	if (!state.hasRecord) {
		state.record = incoming;
		state.hasRecord = true;
		return;
	}
	SSourceRecord &kept = state.record;
	MergeSourceBuddy(
		kept.buddy, kept.kadPort, kept.failedRoutes, incoming.buddy, incoming.kadPort, fromKad);
	SRouteMergeContext context;
	context.incomingFromOurServer = fromOurServer;
	unsigned refreshed = 0;
	MergeRecordRoutes(
		kept, incoming, RouteMergeFactsOf(incoming, context), nullptr, ESourceRoute::None, refreshed);
}

void ServerAnswer(SState &state, std::uint32_t ed2kID)
{
	SSourceRecord incoming = NewSourceRecord(
		kTcpPort, SourceHybridID(ed2kID, false), state.ours.ip, state.ours.port, false);
	incoming.directCallbackFlag = DirectCallbackOfOptions(
		0x08, SourceRecordCallback(EConnectOptionsOrigin::ServerSourceRecord, false));
	Take(state, incoming, false, true);
	state.connected = false;
	STruth &truth = state.truth;
	truth.known = true;
	truth.lowID = IsLowID(ed2kID);
	truth.ip = truth.lowID ? 0 : ed2kID;
	truth.laterIPs.clear();
	truth.serverKnown = true;
	truth.server = state.ours;
	truth.laterServers.clear();
	truth.word = state.event;
}

void KadResult(SState &state, unsigned type, std::uint32_t ip, const SBuddy *buddy, bool directCallback)
{
	SKadSourceResult result;
	result.type = type;
	result.ip = CNetworkAddress::SwapOctets(ip);
	result.tcpPort = kTcpPort;
	result.udpPort = kKadPort;
	if (buddy != nullptr) {
		result.buddyID.fill(buddy->idByte);
		result.buddyIP = buddy->ip;
		result.buddyPort = buddy->port;
		state.truth.buddyAt = state.step;
	}
	result.pointer = type == 7;
	SSourceRecord incoming = NewSourceRecord(kTcpPort, KadSourceUserID(result), 0, 0, false);
	ApplyKadSourceResult(incoming, result);
	incoming.directCallbackFlag = DirectCallbackOfOptions(directCallback ? 0x08 : 0,
		SourceRecordCallback(EConnectOptionsOrigin::KadSourceRecord, true));
	Take(state, incoming, true, false);
	state.connected = false;
	if (type == 1 || type == 4) {
		state.truth.laterIPs.push_back(ip);
	}
	state.truth.directOffered = state.truth.directOffered || directCallback;
}

void SourceExchange(SState &state, std::uint32_t hybridID, SServer server)
{
	SSourceRecord incoming = NewSourceRecord(kTcpPort, hybridID, server.ip, server.port, false);
	incoming.hashKnown = true;
	incoming.directCallbackFlag = DirectCallbackOfOptions(
		0, SourceRecordCallback(EConnectOptionsOrigin::SourceExchange, false));
	Take(state, incoming, false, false);
	state.connected = false;
	if (!IsLowID(hybridID)) {
		state.truth.laterIPs.push_back(CNetworkAddress::SwapOctets(hybridID));
	}
	state.truth.laterServers.push_back(server);
}

// A hello and the connection it completes. A HighID answers our dial; a LowID called us back.
bool Hello(SState &state,
	std::uint32_t id,
	std::uint32_t peerIP,
	SServer server,
	const SBuddy *buddy,
	bool directCallback)
{
	if (!state.hasRecord) {
		return false;
	}
	const bool highID = !IsLowID(id) || id == 0 || id == peerIP;
	SHelloRoutes hello;
	hello.answer = highID;
	hello.id = id;
	hello.userPort = kTcpPort;
	hello.serverIP = server.ip;
	hello.serverPort = server.port;
	hello.udpPortsTag = true;
	hello.kadPort = kKadPort;
	if (buddy != nullptr) {
		hello.buddyIPTag = true;
		hello.buddyIP = buddy->ip;
		hello.buddyPortTag = true;
		hello.buddyPort = buddy->port;
	}
	hello.miscOptions1Tag = true;
	hello.directCallback = directCallback;
	SSourceRecord &record = state.record;
	record.hashKnown = true;
	ApplyHelloRoutes(record, hello);
	ApplyHelloIdentity(record, CNetworkAddress::FromIPv4NetworkOrder(peerIP), false);
	NoteConnectionEstablished(record);
	state.connected = true;
	STruth &truth = state.truth;
	truth.connectedIP = peerIP;
	truth.known = true;
	truth.lowID = !highID;
	truth.ip = peerIP;
	truth.laterIPs.clear();
	truth.serverKnown = true;
	truth.server = server;
	truth.laterServers.clear();
	truth.directKnown = true;
	truth.directOffered = directCallback;
	truth.lastHello = state.step;
	truth.lastHelloHadBuddy = buddy != nullptr;
	truth.word = state.event;
	if (buddy != nullptr) {
		truth.buddyAt = state.step;
	}
	return true;
}

// OP_CHANGE_CLIENT_ID comes over the connection a hello opened, before any other step.
bool IdChange(SState &state, std::uint32_t newID, SServer server, bool serverKnown)
{
	if (!state.connected) {
		return false;
	}
	ApplyClientIdChange(state.record,
		newID,
		server.ip,
		serverKnown ? std::optional<std::uint16_t>(server.port) : std::nullopt);
	STruth &truth = state.truth;
	// A HighID other than the address the source is connected from says nothing true.
	if (!IsLowID(newID) && newID != truth.connectedIP) {
		return true;
	}
	truth.known = true;
	truth.lowID = IsLowID(newID);
	truth.ip = truth.lowID ? 0 : newID;
	truth.laterIPs.clear();
	truth.serverKnown = true;
	truth.server = server;
	truth.laterServers.clear();
	truth.word = state.event;
	return true;
}

bool Apply(SState &state, EEvent event)
{
	switch (event) {
	case EEvent::ServerHighIDA:
		ServerAnswer(state, kIPA);
		return true;
	case EEvent::ServerHighIDB:
		ServerAnswer(state, kIPB);
		return true;
	case EEvent::ServerLowID:
		ServerAnswer(state, kLowID1);
		return true;
	case EEvent::Kad1A:
		KadResult(state, 1, kIPA, nullptr, false);
		return true;
	case EEvent::Kad4B:
		KadResult(state, 4, kIPB, nullptr, false);
		return true;
	case EEvent::Kad3X:
		KadResult(state, 3, kIPA, &kBuddyX, false);
		return true;
	case EEvent::Kad5Y:
		KadResult(state, 5, kIPA, &kBuddyY, false);
		return true;
	case EEvent::Kad6A:
		KadResult(state, 6, kIPA, nullptr, true);
		return true;
	case EEvent::Kad7:
		KadResult(state, 7, kIPA, nullptr, false);
		return true;
	case EEvent::ExchangeHighIDB:
		SourceExchange(state, CNetworkAddress::SwapOctets(kIPB), kServer2);
		return true;
	case EEvent::ExchangeLowID:
		SourceExchange(state, kLowID2, kServer2);
		return true;
	case EEvent::HelloHighIDA:
		return Hello(state, kIPA, kIPA, kServer1, nullptr, false);
	case EEvent::HelloLowID:
		return Hello(state, kLowID1, kIPA, kServer1, nullptr, false);
	case EEvent::HelloLowIDBuddyX:
		return Hello(state, kLowID2, kIPA, kServer2, &kBuddyX, false);
	case EEvent::HelloKadOnlyBuddyY:
		return Hello(state, 1, kIPA, SServer{}, &kBuddyY, true);
	case EEvent::HelloHighIDB:
		return Hello(state, kIPB, kIPB, kServer2, nullptr, false);
	case EEvent::HelloHighIDC:
		return Hello(state, kIPC, kIPC, kServer1, nullptr, false);
	case EEvent::IdLowIDKnownServer:
		return IdChange(state, kLowID2, kServer2, true);
	case EEvent::IdHighIDA:
		return IdChange(state, kIPA, kServer2, true);
	case EEvent::OurServerChanges:
		state.ours = kServer2;
		state.connected = false;
		return true;
	case EEvent::Count:
		break;
	}
	return false;
}

enum class EKadState
{
	Off,
	Open,
	Firewalled
};
enum class EServerState
{
	None,
	HighID,
	LowID
};

struct SOwnState
{
	EKadState kad;
	EServerState server;
};

std::string Describe(const SOwnState &own)
{
	static const char *const kad[] = { "Kad off", "Kad open", "Kad firewalled" };
	static const char *const server[] = { "no server", "server HighID", "server LowID" };
	return std::string(kad[static_cast<int>(own.kad)]) + ", " + server[static_cast<int>(own.server)];
}

SOwnConnections Connections(const SOwnState &own, SServer ours)
{
	SOwnConnections connections;
	connections.kadConnected = own.kad != EKadState::Off;
	connections.kadFirewalled = own.kad != EKadState::Open;
	connections.serverConnected = own.server != EServerState::None;
	connections.serverLowID = own.server != EServerState::HighID;
	if (connections.serverConnected) {
		connections.serverIP = ours.ip;
		connections.serverPort = ours.port;
	}
	return connections;
}

// We are reached when Kad sees us open or our server gave us a HighID.
bool Reachable(const SOwnState &own)
{
	return own.kad == EKadState::Open || own.server == EServerState::HighID;
}

const char *RouteName(ESourceRoute route)
{
	switch (route) {
	case ESourceRoute::Dial:
		return "dial";
	case ESourceRoute::DirectUdpCallback:
		return "direct UDP callback";
	case ESourceRoute::ServerCallback:
		return "server callback";
	case ESourceRoute::KadBuddy:
		return "Kad buddy callback";
	case ESourceRoute::ForeignNatCallback:
		return "foreign NAT callback";
	default:
		return "none";
	}
}

enum ERule
{
	ServerCallbackOffOurServer,
	BuddyOlderThanHello,
	DialOfOldAddress,
	CallbackWhileUnreachable,
	HighIDNotDialledFirst,
	DirectCallbackNotOffered,
	ForeignCallbackOffItsServer,
	RuleCount
};

const char *const kRuleNames[] = {
	"a server callback for a source the source says is on another server",
	"a buddy callback with a buddy older than the last hello",
	"a dial of an address the source no longer has",
	"a callback route while we cannot be called back",
	"a source that said it is a HighID at its address is not dialled first",
	"a direct UDP callback the source did not offer",
	"a foreign NAT callback through a server the source says it is not on",
};

struct SFindings
{
	unsigned long count[RuleCount] = {};
	//! Per rule and per event that gave the source's last word: how many, and the first history.
	std::map<std::pair<int, int>, std::pair<unsigned long, std::string>> byWord;
	unsigned long routes = 0;
	unsigned long lowToLow = 0;
};

std::string HistoryText(const std::vector<EEvent> &history)
{
	std::string text;
	for (const EEvent event : history) {
		text += text.empty() ? "" : " > ";
		text += Name(event);
	}
	return text;
}

void Note(SFindings &findings,
	ERule rule,
	const SState &state,
	const std::vector<EEvent> &history,
	const SOwnState &own,
	int attempt,
	ESourceRoute route)
{
	++findings.count[rule];
	auto &entry = findings.byWord[{ rule, static_cast<int>(state.truth.word) }];
	if (entry.first++ == 0) {
		entry.second = HistoryText(history) + " | " + Describe(own) + " | attempt " +
			       std::to_string(attempt + 1) + ": " + RouteName(route);
	}
}

// The source's own word, or a later record that may be newer.
bool NamesServer(const STruth &truth, const SServer &server)
{
	return truth.server == server ||
	       std::find(truth.laterServers.begin(), truth.laterServers.end(), server) !=
		       truth.laterServers.end();
}

bool NamesHighID(const STruth &truth, std::uint32_t ip)
{
	return (!truth.lowID && truth.ip == ip) ||
	       std::find(truth.laterIPs.begin(), truth.laterIPs.end(), ip) != truth.laterIPs.end();
}

// Each route TryToContact() takes, and the next ones as each fails.
void CheckRoutes(const SState &state, const std::vector<EEvent> &history, SFindings &findings)
{
	static const SOwnState kOwnStates[] = {
		{ EKadState::Off, EServerState::None },
		{ EKadState::Off, EServerState::HighID },
		{ EKadState::Off, EServerState::LowID },
		{ EKadState::Open, EServerState::None },
		{ EKadState::Open, EServerState::HighID },
		{ EKadState::Open, EServerState::LowID },
		{ EKadState::Firewalled, EServerState::None },
		{ EKadState::Firewalled, EServerState::HighID },
		{ EKadState::Firewalled, EServerState::LowID },
	};
	const STruth &truth = state.truth;
	for (const SOwnState &own : kOwnStates) {
		SSourceContactContext context;
		context.own = Connections(own, state.ours);
		context.kadPointerEnabled = true;
		SSourceRecord record = state.record;
		const SServer recordServer{ record.serverIP, record.serverPort };
		// Any server we know, other than ours, is taken to wake the source for us.
		context.foreignNatCallback =
			record.serverIP != 0 && !(context.own.serverConnected && recordServer == state.ours);
		const bool callbackOnly = CallbackOnlyContact(record, false);
		const bool lowToLow = ContactsLowToLow(
			callbackOnly, CanTakeCallback(context.own, record.serverIP, record.serverPort));
		const bool highIDHere = truth.known && !truth.lowID &&
					ReachAddressOf(record).ToIPv4NetworkOrderOrZero() == truth.ip;
		if (highIDHere &&
			(lowToLow ||
				ChooseSourceRoute(SourceRouteFactsOf(record, context, callbackOnly), false)
						.route != ESourceRoute::Dial)) {
			Note(findings, HighIDNotDialledFirst, state, history, own, 0, ESourceRoute::None);
		}
		if (lowToLow) {
			++findings.lowToLow;
			continue;
		}
		for (int attempt = 0; attempt < 6; ++attempt) {
			const ESourceRoute route =
				ChooseSourceRoute(SourceRouteFactsOf(record, context, callbackOnly), false)
					.route;
			if (route == ESourceRoute::None) {
				break;
			}
			++findings.routes;
			switch (route) {
			case ESourceRoute::ServerCallback:
				if (truth.serverKnown && !NamesServer(truth, state.ours)) {
					Note(findings,
						ServerCallbackOffOurServer,
						state,
						history,
						own,
						attempt,
						route);
				}
				break;
			case ESourceRoute::KadBuddy: {
				// A pointer alone names the buddy the source has when it is looked up.
				const bool namesBuddy = record.buddy.idValid || record.buddy.ip != 0 ||
							record.buddy.port != 0;
				if (namesBuddy && truth.lastHello > truth.buddyAt &&
					!truth.lastHelloHadBuddy) {
					Note(findings,
						BuddyOlderThanHello,
						state,
						history,
						own,
						attempt,
						route);
				}
				break;
			}
			case ESourceRoute::Dial: {
				const std::uint32_t dialled =
					ReachAddressOf(record).ToIPv4NetworkOrderOrZero();
				if (truth.known && !NamesHighID(truth, dialled)) {
					Note(findings, DialOfOldAddress, state, history, own, attempt, route);
				}
				break;
			}
			case ESourceRoute::DirectUdpCallback:
				if (truth.directKnown && !truth.directOffered) {
					Note(findings,
						DirectCallbackNotOffered,
						state,
						history,
						own,
						attempt,
						route);
				}
				break;
			case ESourceRoute::ForeignNatCallback:
				if (truth.serverKnown && !NamesServer(truth, recordServer)) {
					Note(findings,
						ForeignCallbackOffItsServer,
						state,
						history,
						own,
						attempt,
						route);
				}
				break;
			default:
				break;
			}
			if (route != ESourceRoute::Dial && !Reachable(own)) {
				Note(findings, CallbackWhileUnreachable, state, history, own, attempt, route);
			}
			record.failedRoutes |= SourceRouteBit(route);
		}
	}
}

// Histories of exactly @a length steps, so the shortest come first.
void Replay(const SState &state, std::vector<EEvent> &history, SFindings &findings, std::size_t length)
{
	if (history.size() == length) {
		if (state.hasRecord) {
			CheckRoutes(state, history, findings);
		}
		return;
	}
	for (int e = 0; e < static_cast<int>(EEvent::Count); ++e) {
		const EEvent event = static_cast<EEvent>(e);
		SState next = state;
		next.step = static_cast<int>(history.size());
		next.event = event;
		if (!Apply(next, event)) {
			continue;
		}
		history.push_back(event);
		Replay(next, history, findings, length);
		history.pop_back();
	}
}
} // namespace

// Another node's word is not judged by the model, so the trust it gets is checked here: only our
// server's answer outranks a hello, and not while the source is connected.
TEST(SourceRecordModel, OnlyOurServersAnswerIsTrusted)
{
	const SSourceRecord incoming =
		NewSourceRecord(kTcpPort, CNetworkAddress::SwapOctets(kIPB), 0, 0, false);
	SRouteMergeContext context;
	ASSERT_FALSE(RouteMergeFactsOf(incoming, context).incomingTrusted);
	context.incomingFromOurServer = true;
	ASSERT_TRUE(RouteMergeFactsOf(incoming, context).incomingTrusted);
	context.keptConnected = true;
	ASSERT_FALSE(RouteMergeFactsOf(incoming, context).incomingTrusted);
}

// A HighID source known by its IPv6 has ID 0. Once its dial failed, our server cannot call it.
TEST(SourceRecordModel, AServerCallbackNeedsAnID)
{
	SSourceContactContext context;
	context.own.serverConnected = true;
	context.own.serverIP = 0x01020304;
	context.own.serverPort = 4661;
	SSourceRecord record;
	record.serverIP = context.own.serverIP;
	record.serverPort = context.own.serverPort;
	record.failedRoutes = SourceRouteBit(ESourceRoute::Dial);

	record.id = 4321;
	ASSERT_TRUE(
		NextSourceRoute(SourceRouteFactsOf(record, context, true)) == ESourceRoute::ServerCallback);
	record.id = 0;
	ASSERT_TRUE(NextSourceRoute(SourceRouteFactsOf(record, context, true)) == ESourceRoute::None);
}

TEST(SourceRecordModel, EveryRouteASourceCanAnswer)
{
	SFindings findings;
	std::vector<EEvent> history;
	for (std::size_t length = 1; length <= 4; ++length) {
		Replay(SState{}, history, findings, length);
	}
	// To stderr: muleunit's wxPuts() makes stdout wide-oriented, and glibc then drops printf().
	std::fprintf(stderr,
		"%lu routes checked, %lu contacts left to the LowID-to-LowID path\n",
		findings.routes,
		findings.lowToLow);
	unsigned long total = 0;
	wxString report;
	for (int rule = 0; rule < RuleCount; ++rule) {
		total += findings.count[rule];
		if (findings.count[rule] == 0) {
			continue;
		}
		report += wxString::Format("\n%s: %lu", kRuleNames[rule], findings.count[rule]);
		for (const auto &[key, entry] : findings.byWord) {
			if (key.first == rule) {
				report += wxString::Format("\n  last word %s (%lu): %s",
					key.second == static_cast<int>(EEvent::Count)
						? "none"
						: Name(static_cast<EEvent>(key.second)),
					entry.first,
					entry.second.c_str());
			}
		}
	}
	ASSERT_TRUE_M(total == 0, "Broken source record rules:" + report);
}
