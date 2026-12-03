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

#include <functional>
#include <string>

#include <muleunit/test.h>
#include "AdvertisedIPv6.h"
#include "DataToText.h"
#include "IPv6ChangeNotification.h"

using namespace muleunit;

DECLARE_SIMPLE(AdvertisedIPv6)

namespace
{
typedef std::array<std::uint8_t, 16> Bytes;

// 2a00:1450:4001:80b::<suffix>, a globally routable prefix outside every excluded range.
Bytes Global(std::uint8_t suffix)
{
	return { 0x2a, 0x00, 0x14, 0x50, 0x40, 0x01, 0x08, 0x0b, 0, 0, 0, 0, 0, 0, 0, suffix };
}

NetworkInterfaceIPv6 Address(const Bytes &bytes, bool temporary = false, bool deprecated = false)
{
	NetworkInterfaceIPv6 address;
	address.bytes = bytes;
	address.temporary = temporary;
	address.deprecated = deprecated;
	return address;
}

NetworkInterface Interface(
	const wxString &name, std::vector<NetworkInterfaceIPv6> addresses, bool defaultRoute = false)
{
	NetworkInterface iface;
	iface.name = name;
	iface.ipv6 = std::move(addresses);
	iface.defaultIPv6Route = defaultRoute;
	return iface;
}

bool Chooses(const std::vector<NetworkInterface> &interfaces,
	const Bytes &expected,
	const wxString &pinned = wxEmptyString)
{
	const std::optional<CNetworkAddress> chosen = ChooseAdvertisedIPv6(interfaces, pinned);
	return chosen.has_value() && *chosen == CNetworkAddress::IPv6FromOctets(expected);
}

SAdvertisedIPv6Facts AdvertisableFacts()
{
	SAdvertisedIPv6Facts facts;
	facts.choice = CNetworkAddress::IPv6FromOctets(Global(0x0a));
	facts.mode = EIPv6AdvertisingMode::Always;
	facts.ipv6Built = true;
	facts.familyPermitted = true;
	facts.proxyEnabled = false;
	facts.listenerAcceptsIPv6 = true;
	return facts;
}
} // namespace

TEST(AdvertisedIPv6, NothingIsChosenWithoutAPublishableAddress)
{
	ASSERT_FALSE(ChooseAdvertisedIPv6({}, wxEmptyString).has_value());

	const Bytes uniqueLocal = { 0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	const Bytes linkLocal = { 0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	const Bytes documentation = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	const Bytes sixToFour = { 0x20, 0x02, 0xc0, 0x00, 0x02, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	const Bytes teredo = { 0x20, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	const std::vector<NetworkInterface> interfaces = { Interface("eth0",
		{ Address(uniqueLocal),
			Address(linkLocal),
			Address(documentation),
			Address(sixToFour),
			Address(teredo) }) };
	ASSERT_FALSE(ChooseAdvertisedIPv6(interfaces, wxEmptyString).has_value());
}

TEST(AdvertisedIPv6, AStableAddressIsPreferredOverATemporaryOne)
{
	// The temporary address sorts first, so only the preference can pick the stable one.
	const std::vector<NetworkInterface> interfaces = { Interface(
		"eth0", { Address(Global(1), true), Address(Global(2)) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(2)));
}

TEST(AdvertisedIPv6, ATemporaryAddressIsChosenWhenNothingElseIs)
{
	const std::vector<NetworkInterface> interfaces = { Interface("eth0", { Address(Global(1), true) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(1)));
}

TEST(AdvertisedIPv6, DeprecatedAddressesAreNeverChosen)
{
	const std::vector<NetworkInterface> onlyDeprecated = { Interface(
		"eth0", { Address(Global(1), false, true) }) };
	ASSERT_FALSE(ChooseAdvertisedIPv6(onlyDeprecated, wxEmptyString).has_value());

	const std::vector<NetworkInterface> interfaces = { Interface(
		"eth0", { Address(Global(1), false, true), Address(Global(2), true) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(2)));
}

// Inbound traffic arrives only through a pinned interface, so only its addresses can be offered.
TEST(AdvertisedIPv6, APinnedInterfaceLimitsTheChoice)
{
	const std::vector<NetworkInterface> interfaces = { Interface("eth0", { Address(Global(1)) }),
		Interface("wlan0", { Address(Global(2)) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(2), "wlan0"));
	ASSERT_FALSE(ChooseAdvertisedIPv6(interfaces, "tun0").has_value());
}

// Ethernet and Wi-Fi on one LAN: the address follows the interface that traffic leaves through.
TEST(AdvertisedIPv6, TheInterfaceTrafficLeavesThroughWinsOverALowerAddress)
{
	const std::vector<NetworkInterface> interfaces = { Interface("eth0", { Address(Global(9)) }, true),
		Interface("wlan0", { Address(Global(3)) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(9)));
}

TEST(AdvertisedIPv6, AStableAddressElsewhereBeatsATemporaryOneOnTheRouteInterface)
{
	const std::vector<NetworkInterface> interfaces = {
		Interface("eth0", { Address(Global(1), true) }, true),
		Interface("wlan0", { Address(Global(5)) })
	};
	ASSERT_TRUE(Chooses(interfaces, Global(5)));
}

TEST(AdvertisedIPv6, APinOutranksTheRouteInterface)
{
	const std::vector<NetworkInterface> interfaces = { Interface("eth0", { Address(Global(1)) }, true),
		Interface("wlan0", { Address(Global(2)) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(2), "wlan0"));
}

// Every refresh must agree on the answer, whatever order the platform enumerates in.
TEST(AdvertisedIPv6, TheLowestAddressWinsATie)
{
	const std::vector<NetworkInterface> interfaces = { Interface("eth0", { Address(Global(9)) }),
		Interface("wlan0", { Address(Global(3)), Address(Global(5)) }) };
	ASSERT_TRUE(Chooses(interfaces, Global(3)));
}

TEST(AdvertisedIPv6, TheChoiceIsAdvertisedWhenEveryConditionHolds)
{
	const std::optional<CNetworkAddress> advertised = DecideAdvertisedIPv6(AdvertisableFacts());
	ASSERT_TRUE(advertised.has_value());
	ASSERT_TRUE(*advertised == CNetworkAddress::IPv6FromOctets(Global(0x0a)));
}

TEST(AdvertisedIPv6, LegacyAdvertisingModeMigratesStoredValues)
{
	ASSERT_TRUE(LegacyAdvertiseIPv6Mode(true) == EIPv6AdvertisingMode::Always);
	ASSERT_TRUE(LegacyAdvertiseIPv6Mode(false) == EIPv6AdvertisingMode::Verified);
}

TEST(AdvertisedIPv6, AdvertisingModeReportsLegacyECBoolean)
{
	ASSERT_TRUE(IPv6AdvertisingModeAsECBool(EIPv6AdvertisingMode::Always));
	ASSERT_FALSE(IPv6AdvertisingModeAsECBool(EIPv6AdvertisingMode::Verified));
	ASSERT_FALSE(IPv6AdvertisingModeAsECBool(EIPv6AdvertisingMode::Never));
}

TEST(AdvertisedIPv6, LegacyECBooleanAppliesWithoutOverridingNever)
{
	const EIPv6AdvertisingMode trueFromNever =
		IPv6AdvertisingModeFromECBool(EIPv6AdvertisingMode::Never, true);
	const EIPv6AdvertisingMode falseFromAlways =
		IPv6AdvertisingModeFromECBool(EIPv6AdvertisingMode::Always, false);
	const EIPv6AdvertisingMode falseFromNever =
		IPv6AdvertisingModeFromECBool(EIPv6AdvertisingMode::Never, false);
	const EIPv6AdvertisingMode falseFromVerified =
		IPv6AdvertisingModeFromECBool(EIPv6AdvertisingMode::Verified, false);
	ASSERT_TRUE(trueFromNever == EIPv6AdvertisingMode::Always);
	ASSERT_TRUE(falseFromAlways == EIPv6AdvertisingMode::Verified);
	ASSERT_TRUE(falseFromNever == EIPv6AdvertisingMode::Never);
	ASSERT_TRUE(falseFromVerified == EIPv6AdvertisingMode::Verified);
}

TEST(AdvertisedIPv6, StoredModesOutsideTheRangeFallBackToTheDefault)
{
	ASSERT_TRUE(NormalizeIPv6AdvertisingMode(0) == EIPv6AdvertisingMode::Verified);
	ASSERT_TRUE(NormalizeIPv6AdvertisingMode(1) == EIPv6AdvertisingMode::Always);
	ASSERT_TRUE(NormalizeIPv6AdvertisingMode(2) == EIPv6AdvertisingMode::Never);
	ASSERT_TRUE(NormalizeIPv6AdvertisingMode(5) == EIPv6AdvertisingMode::Verified);
	ASSERT_TRUE(NormalizeIPv6AdvertisingMode(-1) == EIPv6AdvertisingMode::Verified);
}

TEST(AdvertisedIPv6, TheECModeTagWinsAndAnInvalidValueLeavesTheModeAlone)
{
	ASSERT_TRUE(ResolveAdvertiseIPv6ModeFromEC(EIPv6AdvertisingMode::Verified, true, 2, true, false) ==
		    EIPv6AdvertisingMode::Never);
	ASSERT_TRUE(ResolveAdvertiseIPv6ModeFromEC(EIPv6AdvertisingMode::Never, true, 7, false, false) ==
		    EIPv6AdvertisingMode::Never);
	// The low 32 bits are a valid mode; the value is not.
	ASSERT_TRUE(ResolveAdvertiseIPv6ModeFromEC(
			    EIPv6AdvertisingMode::Verified, true, 0x100000002ULL, false, false) ==
		    EIPv6AdvertisingMode::Verified);
	ASSERT_TRUE(ResolveAdvertiseIPv6ModeFromEC(EIPv6AdvertisingMode::Never, false, 0, true, true) ==
		    EIPv6AdvertisingMode::Always);
	ASSERT_TRUE(ResolveAdvertiseIPv6ModeFromEC(EIPv6AdvertisingMode::Never, false, 0, true, false) ==
		    EIPv6AdvertisingMode::Never);
	ASSERT_TRUE(ResolveAdvertiseIPv6ModeFromEC(EIPv6AdvertisingMode::Always, false, 0, false, false) ==
		    EIPv6AdvertisingMode::Always);
}

TEST(AdvertisedIPv6, NothingIsAdvertisedWithoutAChoice)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.choice = std::nullopt;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, TheLocalIPv6IsUsableOnlyBehindTheWildcardListener)
{
	const std::optional<CNetworkAddress> choice = CNetworkAddress::IPv6FromOctets(Global(0x0a));
	const std::optional<CNetworkAddress> usable = UsableLocalIPv6(choice, true);
	ASSERT_TRUE(usable.has_value() && *usable == *choice);
	// A configured IPv4 /eMule/Address keeps the listener, and every outgoing ed2k socket, on IPv4.
	ASSERT_FALSE(UsableLocalIPv6(choice, false).has_value());
	ASSERT_FALSE(UsableLocalIPv6(std::nullopt, true).has_value());
}

TEST(AdvertisedIPv6, NothingIsAdvertisedWhenPeersContradictThePrefix)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.contradicted = true;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, VerifiedDoesNotAdvertiseWithoutEvidence)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Verified;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, VerifiedAdvertisesWhenTheServerVerifiesReachability)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Verified;
	facts.serverVerified = true;
	ASSERT_TRUE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, VerifiedAdvertisesAfterAnInboundHello)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Verified;
	facts.provedByInboundHello = true;
	ASSERT_TRUE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, FailedServerProbeOutranksPositiveEvidence)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Verified;
	facts.serverProbeFailed = true;
	facts.serverVerified = true;
	facts.provedByInboundHello = true;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, NeverSuppressesPositiveEvidence)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Never;
	facts.serverVerified = true;
	facts.provedByInboundHello = true;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, AlwaysAdvertisesWithoutEvidence)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Always;
	ASSERT_TRUE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, PrefixContradictionVetoesAlways)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Always;
	facts.contradicted = true;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, NothingIsAdvertisedWithoutIPv6Support)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.ipv6Built = false;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, NothingIsAdvertisedWhenTheFamilyIsNotPermitted)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.familyPermitted = false;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, NothingIsAdvertisedWithAProxyConfigured)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.proxyEnabled = true;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, NothingIsAdvertisedWhenTheListenerRejectsIPv6)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.listenerAcceptsIPv6 = false;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
}

TEST(AdvertisedIPv6, KadSourcesRepublishOnlyWhenTheirPublishedAddressBecomesWrong)
{
	const std::optional<CNetworkAddress> published = CNetworkAddress::IPv6FromOctets(Global(0x0a));

	SAdvertisedIPv6Facts restored = AdvertisableFacts();
	ASSERT_FALSE(ShouldRepublishKadSources(published, restored));

	SAdvertisedIPv6Facts changed = AdvertisableFacts();
	changed.choice = CNetworkAddress::IPv6FromOctets(Global(0x0b));
	ASSERT_TRUE(ShouldRepublishKadSources(published, changed));

	SAdvertisedIPv6Facts disabled = AdvertisableFacts();
	disabled.mode = EIPv6AdvertisingMode::Never;
	ASSERT_TRUE(ShouldRepublishKadSources(published, disabled));
}

// Peers dial what Kad holds, so an address the outside world cannot reach has to leave it.
TEST(AdvertisedIPv6, KadSourcesRepublishWhenAVetoWithdrawsTheAddress)
{
	const std::optional<CNetworkAddress> published = CNetworkAddress::IPv6FromOctets(Global(0x0a));

	SAdvertisedIPv6Facts vetoed = AdvertisableFacts();
	vetoed.contradicted = true;
	ASSERT_TRUE(ShouldRepublishKadSources(published, vetoed));
}

// OP_CHANGE_CLIENT_IP tells peers to dial a new address, so a veto must never send one, and the
// same address returning after a veto lifts is nothing new to tell peers that already hold it.
TEST(AdvertisedIPv6, AVetoSendsNoChangeNotification)
{
	const std::optional<CNetworkAddress> notified = DecideAdvertisedIPv6(AdvertisableFacts());
	ASSERT_TRUE(notified.has_value());

	SAdvertisedIPv6Facts vetoed = AdvertisableFacts();
	vetoed.contradicted = true;
	ASSERT_FALSE(ShouldMarkIPv6ChangeNotification(notified, DecideAdvertisedIPv6(vetoed)));
	ASSERT_FALSE(ShouldMarkIPv6ChangeNotification(notified, DecideAdvertisedIPv6(AdvertisableFacts())));
}

TEST(AdvertisedIPv6, KadSourcesRepublishForTheFirstAdvertisement)
{
	ASSERT_TRUE(ShouldRepublishKadSources(std::nullopt, AdvertisableFacts()));
}

TEST(AdvertisedIPv6, NothingPublishedNeedsNoRepublish)
{
	SAdvertisedIPv6Facts vetoed = AdvertisableFacts();
	vetoed.contradicted = true;
	ASSERT_FALSE(ShouldRepublishKadSources(std::nullopt, vetoed));

	SAdvertisedIPv6Facts disabled = AdvertisableFacts();
	disabled.mode = EIPv6AdvertisingMode::Never;
	ASSERT_FALSE(ShouldRepublishKadSources(std::nullopt, disabled));
}

TEST(AdvertisedIPv6, AServerThatDoesNotProbeGetsWhatPeersWouldTell)
{
	// Whatever the peers decision says, verbatim: a server that will not test the address has no
	// reason to see more than any peer does.
	const SAdvertisedIPv6Facts unproved = AdvertisableFacts();
	const SAdvertisedIPv6Facts verified = [] {
		SAdvertisedIPv6Facts facts = AdvertisableFacts();
		facts.mode = EIPv6AdvertisingMode::Verified;
		facts.serverVerified = true;
		return facts;
	}();
	SAdvertisedIPv6Facts proved = AdvertisableFacts();
	proved.mode = EIPv6AdvertisingMode::Verified;
	proved.provedByInboundHello = true;

	const SAdvertisedIPv6Facts facts[] = { unproved, verified, proved };
	for (const SAdvertisedIPv6Facts &each : facts) {
		ASSERT_EQUALS(DecideAdvertisedIPv6(each).has_value(), ServerAddressToSend(each).has_value());
		if (DecideAdvertisedIPv6(each).has_value()) {
			ASSERT_TRUE(*ServerAddressToSend(each) == *each.choice);
		}
	}
}

TEST(AdvertisedIPv6, AProbingServerGetsTheAddressBeforeItIsProved)
{
	// The one thing a probing server must not receive is an address it has already published,
	// which is why reachability is not required here while every protection still is.
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Verified;
	facts.serverProbes = true;
	ASSERT_FALSE(DecideAdvertisedIPv6(facts).has_value());
	ASSERT_TRUE(ServerAddressToSend(facts).has_value());
	ASSERT_TRUE(*ServerAddressToSend(facts) == *facts.choice);

	// Each protection closes the way on its own.
	const std::function<void(SAdvertisedIPv6Facts &)> gates[] = {
		[](SAdvertisedIPv6Facts &f) { f.choice.reset(); },
		[](SAdvertisedIPv6Facts &f) { f.mode = EIPv6AdvertisingMode::Never; },
		[](SAdvertisedIPv6Facts &f) { f.proxyEnabled = true; },
		[](SAdvertisedIPv6Facts &f) { f.familyPermitted = false; },
		[](SAdvertisedIPv6Facts &f) { f.listenerAcceptsIPv6 = false; },
		[](SAdvertisedIPv6Facts &f) { f.contradicted = true; },
		[](SAdvertisedIPv6Facts &f) { f.ipv6Built = false; },
	};
	for (const auto &gate : gates) {
		SAdvertisedIPv6Facts closed = facts;
		gate(closed);
		ASSERT_FALSE(ServerAddressToSend(closed).has_value());
	}
}

namespace
{
EIPv6AdvertisingState VerifiedStateWith(const std::function<void(SAdvertisedIPv6Facts &)> &change)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Verified;
	change(facts);
	return DescribeAdvertisedIPv6(facts);
}
} // namespace

// The display must never claim an address is advertised when the decision withholds it.
TEST(AdvertisedIPv6, TheStateAgreesWithTheDecisionForEveryFact)
{
	const EIPv6AdvertisingMode modes[] = {
		EIPv6AdvertisingMode::Verified, EIPv6AdvertisingMode::Always, EIPv6AdvertisingMode::Never
	};
	for (const EIPv6AdvertisingMode mode : modes) {
		for (unsigned bits = 0; bits < (1u << 10); ++bits) {
			SAdvertisedIPv6Facts facts;
			facts.mode = mode;
			if (bits & (1u << 0)) {
				facts.choice = CNetworkAddress::IPv6FromOctets(Global(0x0a));
			}
			facts.contradicted = (bits & (1u << 1)) != 0;
			facts.serverVerified = (bits & (1u << 2)) != 0;
			facts.serverProbeFailed = (bits & (1u << 3)) != 0;
			facts.serverProbes = (bits & (1u << 4)) != 0;
			facts.provedByInboundHello = (bits & (1u << 5)) != 0;
			facts.ipv6Built = (bits & (1u << 6)) != 0;
			facts.familyPermitted = (bits & (1u << 7)) != 0;
			facts.proxyEnabled = (bits & (1u << 8)) != 0;
			facts.listenerAcceptsIPv6 = (bits & (1u << 9)) != 0;
			ASSERT_EQUALS(DecideAdvertisedIPv6(facts).has_value(),
				IsIPv6AdvertisingStateAdvertised(DescribeAdvertisedIPv6(facts)));
		}
	}
}

TEST(AdvertisedIPv6, TheStateNamesTheFirstGateThatCloses)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.choice.reset();
	facts.listenerAcceptsIPv6 = false;
	facts.proxyEnabled = true;
	facts.familyPermitted = false;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::IPv4Only);
	facts.familyPermitted = true;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::ProxyEnabled);
	facts.proxyEnabled = false;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::ListenerIPv4Only);
	facts.listenerAcceptsIPv6 = true;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::NoGlobalIP);

	SAdvertisedIPv6Facts unbuilt = AdvertisableFacts();
	unbuilt.ipv6Built = false;
	ASSERT_TRUE(DescribeAdvertisedIPv6(unbuilt) == EIPv6AdvertisingState::IPv4Only);
}

TEST(AdvertisedIPv6, TheStateReportsTheUserModes)
{
	SAdvertisedIPv6Facts facts = AdvertisableFacts();
	facts.mode = EIPv6AdvertisingMode::Never;
	facts.contradicted = true;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::Never);

	facts.mode = EIPv6AdvertisingMode::Always;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::Contradicted);
	facts.contradicted = false;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::Always);
	facts.serverProbeFailed = true;
	ASSERT_TRUE(DescribeAdvertisedIPv6(facts) == EIPv6AdvertisingState::AlwaysProbeFailed);
}

TEST(AdvertisedIPv6, TheStateReportsTheEvidenceWhenVerified)
{
	using State = EIPv6AdvertisingState;
	ASSERT_TRUE(VerifiedStateWith([](SAdvertisedIPv6Facts &) {}) == State::Unverified);
	ASSERT_TRUE(VerifiedStateWith([](SAdvertisedIPv6Facts &f) { f.serverProbes = true; }) ==
		    State::WaitingForProbe);
	ASSERT_TRUE(VerifiedStateWith([](SAdvertisedIPv6Facts &f) {
		f.serverVerified = true;
		f.provedByInboundHello = true;
	}) == State::VerifiedByServer);
	ASSERT_TRUE(VerifiedStateWith([](SAdvertisedIPv6Facts &f) { f.provedByInboundHello = true; }) ==
		    State::VerifiedByInboundConnection);
	ASSERT_TRUE(VerifiedStateWith([](SAdvertisedIPv6Facts &f) {
		f.serverProbeFailed = true;
		f.provedByInboundHello = true;
		f.serverProbes = true;
	}) == State::ProbeFailed);
	ASSERT_TRUE(VerifiedStateWith([](SAdvertisedIPv6Facts &f) {
		f.serverVerified = true;
		f.contradicted = true;
	}) == State::Contradicted);
}

TEST(AdvertisedIPv6, EveryStateHasItsOwnToken)
{
	const std::size_t count = static_cast<std::size_t>(EIPv6AdvertisingState::Count);
	for (std::size_t i = 0; i < count; ++i) {
		ASSERT_TRUE(IsKnownIPv6AdvertisingState(i));
		ASSERT_TRUE(IPv6AdvertisingStateToken(i) != nullptr);
		for (std::size_t j = 0; j < i; ++j) {
			ASSERT_TRUE(
				std::string(IPv6AdvertisingStateToken(i)) != IPv6AdvertisingStateToken(j));
		}
	}
	// A newer core may send a state this build does not know.
	ASSERT_FALSE(IsKnownIPv6AdvertisingState(count));
	ASSERT_TRUE(IPv6AdvertisingStateToken(count) == nullptr);
	ASSERT_TRUE(IPv6AdvertisingStateToken(0xFF) == nullptr);
}

TEST(AdvertisedIPv6, EveryStateHasItsOwnText)
{
	const unsigned count = static_cast<unsigned>(EIPv6AdvertisingState::Count);
	const wxString unknown = IPv6AdvertisingStateToText(count);
	for (unsigned i = 0; i < count; ++i) {
		ASSERT_TRUE(IPv6AdvertisingStateToText(i) != unknown);
		for (unsigned j = 0; j < i; ++j) {
			ASSERT_TRUE(IPv6AdvertisingStateToText(i) != IPv6AdvertisingStateToText(j));
		}
	}
	ASSERT_TRUE(IPv6AdvertisingStateToText(0xFF) == unknown);
}
