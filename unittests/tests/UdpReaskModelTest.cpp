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

// Two peers, D (we, downloading) and U (the source, uploading), each keep what they know the other
// by. Every connection history up to four steps is replayed through the production identity rules,
// and then D's reask is checked against what U can match. A reask from our address on the last hello
// must be matched, none may leave from another address in that hello's family, and none is skipped
// while U knows our address there. Any other reask is a guess that may cost a datagram: while U has
// us queued, its OP_QUEUEFULL is no answer.

#include <muleunit/test.h>

#include <ContactDialPolicy.h>
#include <PeerAddressing.h>

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace muleunit;
using namespace PeerAddressing;

DECLARE_SIMPLE(UdpReaskModel)

namespace
{

// The start of a host's IPv4 and IPv6 addresses.
wxString IPv4Prefix(char name)
{
	return name == 'D' ? "198.51.100." : "203.0.113.";
}

wxString IPv6Prefix(char name)
{
	return wxString::Format("2001:4860:%x:", name);
}

// The longest history, and so the most times a lease or prefix can change.
constexpr std::size_t kMaxSteps = 4;

CNetworkAddress Parse(const wxString &text)
{
	return CNetworkAddress::FromString(std::string(text.utf8_str()));
}

// Every address a host can hold, parsed once: the model asks for them millions of times, and
// formatting them on each ask took most of its run.
struct Addresses
{
	std::array<CNetworkAddress, kMaxSteps + 1> ipv4, advertised, temporary;

	explicit Addresses(char name)
	{
		for (std::size_t n = 0; n <= kMaxSteps; ++n) {
			const int i = static_cast<int>(n);
			ipv4.at(n) = Parse(IPv4Prefix(name) + wxString::Format("%d", 10 + i));
			advertised.at(n) = Parse(IPv6Prefix(name) + wxString::Format("%x::a", i));
			temporary.at(n) = Parse(IPv6Prefix(name) + wxString::Format("%x::7e", i));
		}
	}
};

const Addresses &AddressesOf(char name)
{
	static const Addresses d('D');
	static const Addresses u('U');
	return name == 'D' ? d : u;
}

// One host's addresses. A change bumps the IPv4 lease or the IPv6 prefix.
struct Host
{
	char name;
	bool lowId = false;
	bool hasIPv6 = false;
	bool advertises = false;
	std::size_t lease = 0;
	std::size_t prefix = 0;

	CNetworkAddress IPv4() const { return AddressesOf(name).ipv4.at(lease); }
	CNetworkAddress Advertised() const
	{
		return advertises ? AddressesOf(name).advertised.at(prefix) : CNetworkAddress::Absent();
	}
	// The source the system picks when nothing pins one: a temporary address.
	CNetworkAddress Temporary() const
	{
		return hasIPv6 ? AddressesOf(name).temporary.at(prefix) : CNetworkAddress::Absent();
	}
	// The IPv6 a connection or datagram of ours leaves from (OutboundIPv6Source()).
	CNetworkAddress OutboundIPv6(const CNetworkAddress &target) const
	{
		const CNetworkAddress pinned = OutboundIPv6Source(Advertised(), target);
		return pinned.IsPresent() ? pinned : Temporary();
	}
	bool Owns(const CNetworkAddress &address) const
	{
		return address.IsPresent() &&
		       (address == IPv4() || address == Advertised() || address == Temporary());
	}
};

enum class Step
{
	DDialsIPv4,
	DDialsIPv6,
	UDialsIPv4,
	UDialsIPv6,
	DMovesIPv4,
	DMovesIPv6,
	UMovesIPv4,
	UMovesIPv6,
};
constexpr int kSteps = 8;

const char *StepName(Step step)
{
	switch (step) {
	case Step::DDialsIPv4:
		return "D dials U over IPv4";
	case Step::DDialsIPv6:
		return "D dials U over IPv6";
	case Step::UDialsIPv4:
		return "U dials D over IPv4";
	case Step::UDialsIPv6:
		return "U dials D over IPv6";
	case Step::DMovesIPv4:
		return "D's IPv4 changes";
	case Step::DMovesIPv6:
		return "D's IPv6 prefix changes";
	case Step::UMovesIPv4:
		return "U's IPv4 changes";
	case Step::UMovesIPv6:
		return "U's IPv6 prefix changes";
	}
	return "?";
}

// Our state, and U's, before the history.
struct Setup
{
	bool firewalled = false;
	bool preferIPv4 = false;
	bool buddy = false;
	// U's hello said Kad found its UDP open.
	bool udpOpen = false;
	// Kad found D's UDP open, while D is firewalled on TCP.
	bool dUdpOpen = false;
	Host d{ 'D' };
	Host u{ 'U' };
	// How the source record first names U: no address (a LowID from a server), its IPv4, or its
	// advertised IPv6.
	int initial = 0;
};

struct World
{
	Host d, u;
	PeerIdentity dKnowsU;
	std::optional<PeerIdentity> uKnowsD;
	HelloOwnAddress dHello;
};

// The hello on the side that dialled: preserved when it dialled an advertised IPv6 in place of the
// address it knows the peer by.
void HelloOnDialler(std::optional<PeerIdentity> &known, const CNetworkAddress &dialled)
{
	bool preserve = false;
	if (!known) {
		known = IdentityAfterMove({}, dialled);
	} else {
		preserve = IsAdvertisedIPv6Dial(dialled, known->user);
	}
	known = IdentityAfterHello(*known, dialled, preserve).identity;
}

void HelloOnAnswerer(std::optional<PeerIdentity> &known, const CNetworkAddress &socketPeer)
{
	if (!known) {
		known = IdentityAfterMove({}, socketPeer);
	}
	known = IdentityAfterHello(*known, socketPeer, false).identity;
}

// Applies a step, or returns false when it cannot happen in this world.
bool Apply(World &w, Step step)
{
	std::optional<PeerIdentity> dKnowsU = w.dKnowsU;
	switch (step) {
	case Step::DDialsIPv4: {
		// D dials the IPv4 it knows U by, which must still be U's and take a dial.
		// A LowID too: NAT traversal connects two LowIDs over IPv4.
		const CNetworkAddress target = w.dKnowsU.user;
		if (!target.IsIPv4() || target != w.u.IPv4()) {
			return false;
		}
		HelloOnDialler(dKnowsU, target);
		HelloOnAnswerer(w.uKnowsD, w.d.IPv4());
		w.dHello = OwnAddressAtHello(false, true, w.d.IPv4(), w.d.Advertised(), target);
		break;
	}
	case Step::DDialsIPv6: {
		const CNetworkAddress target = w.u.Advertised();
		if (!w.d.hasIPv6 || target.IsAbsent()) {
			return false;
		}
		HelloOnDialler(dKnowsU, target);
		HelloOnAnswerer(w.uKnowsD, w.d.OutboundIPv6(target));
		w.dHello = OwnAddressAtHello(true, true, w.d.IPv4(), w.d.Advertised(), target);
		break;
	}
	case Step::UDialsIPv4: {
		// A callback, an upload slot, or NAT traversal: U reaches D's current IPv4.
		HelloOnDialler(w.uKnowsD, w.d.IPv4());
		HelloOnAnswerer(dKnowsU, w.u.IPv4());
		w.dHello = OwnAddressAtHello(false, false, w.d.IPv4(), w.d.Advertised(), {});
		break;
	}
	case Step::UDialsIPv6: {
		const CNetworkAddress target = w.d.Advertised();
		if (!w.u.hasIPv6 || target.IsAbsent()) {
			return false;
		}
		HelloOnDialler(w.uKnowsD, target);
		HelloOnAnswerer(dKnowsU, w.u.OutboundIPv6(target));
		w.dHello = OwnAddressAtHello(true, false, w.d.IPv4(), w.d.Advertised(), {});
		break;
	}
	case Step::DMovesIPv4:
		++w.d.lease;
		break;
	case Step::DMovesIPv6:
		if (!w.d.hasIPv6) {
			return false;
		}
		++w.d.prefix;
		break;
	case Step::UMovesIPv4:
		++w.u.lease;
		break;
	case Step::UMovesIPv6:
		if (!w.u.hasIPv6) {
			return false;
		}
		++w.u.prefix;
		break;
	}
	w.dKnowsU = *dKnowsU;
	return true;
}

wxString Name(const World &w, const CNetworkAddress &address)
{
	if (address.IsAbsent()) {
		return "none";
	}
	for (const Host *host : { &w.d, &w.u }) {
		if (address == host->IPv4()) {
			return wxString::Format("%c4", host->name);
		}
		if (address == host->Advertised()) {
			return wxString::Format("%c6 advertised", host->name);
		}
		if (address == host->Temporary()) {
			return wxString::Format("%c6 temporary", host->name);
		}
	}
	const wxString text = address.ToWxString();
	const char owner = text.StartsWith(IPv4Prefix('D')) || text.StartsWith(IPv6Prefix('D')) ? 'D' : 'U';
	return wxString::Format("an old %c%s", owner, address.IsIPv6() ? "6" : "4");
}

const char *RouteKind(bool buddy, const UdpReaskPlan &plan)
{
	if (buddy) {
		return "through the buddy";
	}
	if (plan.toAlias) {
		return "direct to the alias";
	}
	return plan.target.Unmapped().IsIPv4() ? "direct to an IPv4" : "direct to an IPv6 identity";
}

struct Finding
{
	int count = 0;
	size_t shortest = 0;
	wxString history;
};

} // namespace

TEST(UdpReaskModel, NoReaskLeavesFromAnAddressTheUploaderCannotKnow)
{
	std::map<std::string, Finding> findings;
	long states = 0;
	// Reasks sent from our address on the last hello and matched, by route: each route must occur.
	std::map<std::string, long> matched;
	std::vector<Step> history;

	const auto check = [&](const Setup &setup, const World &w) {
		if (!w.uKnowsD) {
			return; // no session: D is not in U's queue
		}
		UdpReaskFacts facts;
		facts.connect = w.dKnowsU.user;
		facts.alias = w.dKnowsU.alias;
		// A peer known by no IPv4 has hybrid ID 0, so a LowID (ProcessHelloTypePacket()).
		facts.lowId = w.u.lowId || !facts.connect.Unmapped().IsIPv4();
		facts.haveLocalIPv6 = w.d.hasIPv6;
		facts.preferIPv4 = setup.preferIPv4;
		facts.firewalled = setup.firewalled;
		facts.advertised = w.d.Advertised();
		facts.ownIPv4 = w.d.IPv4();
		facts.hello = w.dHello;
		facts.hasBuddy = w.u.lowId && setup.buddy;
		facts.udpOpen = w.u.lowId && setup.udpOpen;
		facts.ourUdpOpen = setup.dUdpOpen;
		const UdpReaskPlan plan = PlanUdpReask(facts);
		const bool buddy = plan.route == EReaskRoute::Buddy;
		++states;

		CNetworkAddress source;
		const char *route = nullptr;
		const char *broken = nullptr;
		if (plan.route == EReaskRoute::Skip) {
			// Our address in the last hello's family now, which U must not know us by.
			const CNetworkAddress now = w.dHello.overIPv6 ? w.d.Advertised() : w.d.IPv4();
			if (!MatchUdpSource(now, w.uKnowsD->user, w.uKnowsD->alias).IsPresent()) {
				return;
			}
			source = now;
			route = "skipped as stale";
			broken = "skipped, though U knows our address";
		} else if (plan.route == EReaskRoute::Direct) {
			if (!w.u.Owns(plan.target)) {
				return; // lost on the way: no answer, the TCP ask follows
			}
			source = plan.target.Unmapped().IsIPv4() ? w.d.IPv4() : w.d.OutboundIPv6(plan.target);
			route = plan.toAlias ? "direct, to the alias" : "direct";
		} else if (buddy) {
			source = w.d.IPv4();
			route = "through the buddy";
		} else {
			return;
		}
		if (broken == nullptr) {
			const bool helloFamily =
				w.dHello.own.IsPresent() && w.dHello.overIPv6 == !source.Unmapped().IsIPv4();
			if (helloFamily && source != w.dHello.own) {
				broken = "sent from another address than the last hello's";
			} else if (helloFamily &&
				   !MatchUdpSource(source, w.uKnowsD->user, w.uKnowsD->alias).IsPresent()) {
				broken = "from the last hello's address, not matched";
			} else {
				if (helloFamily) {
					++matched[RouteKind(buddy, plan)];
				}
				return;
			}
		}
		wxString steps;
		for (Step step : history) {
			steps += wxString(steps.empty() ? "" : "; ") + StepName(step);
		}
		const wxString key =
			wxString(broken) +
			wxString::Format(": D %s, %s%s; U %s%s, %s; preferIPv4 %d\n"
					 "      reask %s from %s to %s; D knows U by %s, alias %s; U knows D "
					 "by %s, alias %s",
				setup.firewalled ? (setup.dUdpOpen ? "firewalled, UDP open" : "firewalled")
						 : "HighID",
				w.d.hasIPv6 ? "IPv6" : "no IPv6",
				w.d.advertises ? " advertised" : "",
				w.u.lowId ? "LowID" : "HighID",
				w.u.lowId ? wxString(setup.buddy ? " with a buddy" : " without a buddy") +
						    (setup.udpOpen ? ", UDP open" : "")
					  : wxString(),
				w.u.hasIPv6 ? (w.u.advertises ? "IPv6 advertised" : "IPv6") : "no IPv6",
				setup.preferIPv4,
				route,
				Name(w, source),
				Name(w, plan.direct ? plan.target : CNetworkAddress::Absent()),
				Name(w, w.dKnowsU.user),
				Name(w, w.dKnowsU.alias),
				Name(w, w.uKnowsD->user),
				Name(w, w.uKnowsD->alias));
		Finding &finding = findings[std::string(key.utf8_str())];
		if (finding.count++ == 0 || history.size() < finding.shortest) {
			finding.shortest = history.size();
			finding.history = wxString::Format("source record: U by %s; ",
						  setup.initial == 0   ? "no address"
						  : setup.initial == 1 ? "IPv4"
								       : "advertised IPv6") +
					  steps;
		}
	};

	std::vector<Setup> setups;
	for (int dIPv6 = 0; dIPv6 < 3; ++dIPv6) {
		for (int uIPv6 = 0; uIPv6 < 3; ++uIPv6) {
			for (int bits = 0; bits < 64; ++bits) {
				Setup setup;
				setup.firewalled = (bits & 1) != 0;
				setup.preferIPv4 = (bits & 2) != 0;
				setup.u.lowId = (bits & 4) != 0;
				setup.buddy = (bits & 8) != 0;
				setup.udpOpen = (bits & 16) != 0;
				setup.dUdpOpen = (bits & 32) != 0;
				if (setup.dUdpOpen && !setup.firewalled) {
					continue;
				}
				if ((setup.buddy || setup.udpOpen) && !setup.u.lowId) {
					continue;
				}
				setup.d.lowId = setup.firewalled;
				setup.d.hasIPv6 = dIPv6 > 0;
				setup.d.advertises = dIPv6 > 1;
				setup.u.hasIPv6 = uIPv6 > 0;
				setup.u.advertises = uIPv6 > 1;
				for (int initial = 0; initial < 3; ++initial) {
					// Only a LowID comes without an address; only an advertised IPv6 is
					// recorded.
					if ((initial == 0 && !setup.u.lowId) ||
						(initial == 2 && !setup.u.advertises)) {
						continue;
					}
					setup.initial = initial;
					setups.push_back(setup);
				}
			}
		}
	}

	for (const Setup &setup : setups) {
		World start;
		start.d = setup.d;
		start.u = setup.u;
		start.dKnowsU.user = setup.initial == 1   ? start.u.IPv4()
				     : setup.initial == 2 ? start.u.Advertised()
							  : CNetworkAddress::Absent();
		// Depth-first over every history of 1 to 4 steps.
		const std::function<void(const World &)> extend = [&](const World &w) {
			if (history.size() == kMaxSteps) {
				return;
			}
			for (int s = 0; s < kSteps; ++s) {
				World next = w;
				if (!Apply(next, static_cast<Step>(s))) {
					continue;
				}
				history.push_back(static_cast<Step>(s));
				check(setup, next);
				extend(next);
				history.pop_back();
			}
		};
		extend(start);
	}

	wxString report;
	for (const auto &entry : findings) {
		report += wxString::Format("\n  %s (%d histories)\n      %s",
			wxString::FromUTF8(entry.first.c_str()),
			entry.second.count,
			entry.second.history);
	}
	ASSERT_TRUE_M(findings.empty(),
		wxString::Format("%zu kinds of broken reask, out of %ld states:", findings.size(), states) +
			report);
	for (const char *route : { "direct to an IPv4",
		     "direct to an IPv6 identity",
		     "direct to the alias",
		     "through the buddy" }) {
		ASSERT_TRUE_M(matched[route] > 0,
			wxString("No reask from our address on the last hello was matched ") + route);
	}
}
