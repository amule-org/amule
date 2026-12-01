//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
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
// along with this program; if not, write to the Free Software Foundation,
// Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA.
// If not, see <https://www.gnu.org/licenses/>.
//

// The NAT-T transport capability tags of the GENERAL preferences: what a remote UI reads to show the
// transport preference and disable a transport the core lacks.

#include <muleunit/test.h>

#include <ec/cpp/ECNatTCapabilities.h>
#include <ec/cpp/ECSpecialTags.h>

using namespace muleunit;

DECLARE_SIMPLE(ECNatTCapability)

namespace
{
int s_utpCalls = 0;
bool s_utp = false;
int s_quicCalls = 0;
bool s_quic = false;

void RecordUtp(bool value)
{
	++s_utpCalls;
	s_utp = value;
}

void RecordQuic(bool value)
{
	++s_quicCalls;
	s_quic = value;
}

void Apply(const CECTag &general)
{
	s_utpCalls = s_quicCalls = 0;
	s_utp = s_quic = true;
	ECNatTCapabilities::ApplyCapabilityTags(general, &RecordUtp, &RecordQuic);
	ASSERT_EQUALS(1, s_utpCalls);
	ASSERT_EQUALS(1, s_quicCalls);
}
} // namespace

TEST(ECNatTCapability, EachTagSetsItsTransport)
{
	CECEmptyTag general(EC_TAG_PREFS_GENERAL);
	general.AddTag(CECTag(EC_TAG_GENERAL_NATT_UTP_AVAILABLE, true));
	general.AddTag(CECTag(EC_TAG_GENERAL_NATT_QUIC_AVAILABLE, false));
	Apply(general);
	ASSERT_TRUE(s_utp);
	ASSERT_FALSE(s_quic);
}

// A daemon predating the tags omits them: no transport, so the remote UI hides the preference.
TEST(ECNatTCapability, AbsentTagsMeanNoTransport)
{
	CECEmptyTag general(EC_TAG_PREFS_GENERAL);
	Apply(general);
	ASSERT_FALSE(s_utp);
	ASSERT_FALSE(s_quic);
}

// The tags always go out, as bools. This test target has no core transport defines, as a remote
// GUI has none: it reports neither transport.
TEST(ECNatTCapability, EmittedTagsRoundTrip)
{
	CECEmptyTag general(EC_TAG_PREFS_GENERAL);
	ECNatTCapabilities::AddCapabilityTags(general);
	ASSERT_TRUE(general.GetTagByName(EC_TAG_GENERAL_NATT_UTP_AVAILABLE) != nullptr);
	ASSERT_TRUE(general.GetTagByName(EC_TAG_GENERAL_NATT_QUIC_AVAILABLE) != nullptr);
	Apply(general);
	ASSERT_EQUALS(ECNatTCapabilities::UtpAvailable(), s_utp);
	ASSERT_EQUALS(ECNatTCapabilities::QuicAvailable(), s_quic);
	ASSERT_FALSE(s_utp);
	ASSERT_FALSE(s_quic);
}
