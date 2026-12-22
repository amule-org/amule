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

#include <muleunit/test.h>

#include <ec/cpp/ECCodes.h>
#include <ec/cpp/ECPacket.h>
#include <ec/cpp/ECMemSocket.h>
#include <ec/cpp/ECSocket.h>

#include <algorithm>
#include <cstring>

using namespace muleunit;

// m_my_flags mixes two kinds of capability bit, and the difference decides which ones a reconnect
// may drop:
//
//   - chosen locally (EC_FLAG_ZLIB, EC_FLAG_UTF8_NUMBERS), from preferences via SetCapabilities,
// which the reconnect path does not call again;
//   - agreed with the peer (EC_FLAG_LARGE_TAG_COUNT), set only when the daemon echoes
// EC_TAG_CAN_LARGE_TAG_COUNT in AUTH_OK.
//
// Getting either half wrong is silent. Left set across a reconnect, the negotiated bit makes the
// client keep sending the extended tag-count format to a daemon that never advertised it, and the
// receiver misparses every tag after the count. Clearing too much instead disables compression for
// the rest of the session -- no error either way, just a broken or slow list.
//
// The transition is pure state, so it needs no daemon: CECMemSocket is a concrete in-tree CECSocket
// whose constructor already sets both EC_FLAG_UTF8_NUMBERS and EC_FLAG_LARGE_TAG_COUNT.

namespace
{

// m_my_flags is protected, and deliberately so; a subclass is how the tree
// itself reaches it (CECMemSocket's constructor does exactly this).
class CFlagProbe : public CECMemSocket
{
public:
	void Add(uint32_t flags) { m_my_flags |= flags; }
	uint32_t Flags() const { return m_my_flags; }
};

} // namespace

DECLARE_SIMPLE(ECSocketFlags)

// The reason this was not a one-line clear of the whole word.
TEST(ECSocketFlags, ClearPeerNegotiatedKeepsLocalCapabilities)
{
	CFlagProbe socket;
	socket.Add(EC_FLAG_ZLIB);

	// Precondition: all three bits set, as after a completed handshake.
	ASSERT_TRUE((socket.Flags() & EC_FLAG_ZLIB) != 0);
	ASSERT_TRUE((socket.Flags() & EC_FLAG_UTF8_NUMBERS) != 0);
	ASSERT_TRUE((socket.Flags() & EC_FLAG_LARGE_TAG_COUNT) != 0);

	socket.ClearPeerNegotiatedFlags();

	// Only the negotiated bit goes.
	ASSERT_TRUE((socket.Flags() & EC_FLAG_LARGE_TAG_COUNT) == 0);
	ASSERT_TRUE((socket.Flags() & EC_FLAG_ZLIB) != 0);
	ASSERT_TRUE((socket.Flags() & EC_FLAG_UTF8_NUMBERS) != 0);
}

// Every packet carries the version-sanity bit, and ReadPacket rejects one that
// does not -- so the clear must not disturb it.
TEST(ECSocketFlags, ClearPeerNegotiatedKeepsVersionBit)
{
	CFlagProbe socket;
	const uint32_t versionBit = socket.Flags() & 0x60;

	socket.ClearPeerNegotiatedFlags();

	ASSERT_EQUALS(versionBit, socket.Flags() & 0x60);
}

// The clear lives outside ResetProtocolState on purpose. CECMemSocket sets EC_FLAG_LARGE_TAG_COUNT
// as a local property of the wire format it caches, not as something a peer agreed to, so a reset
// that dropped it would silently downgrade the cache to the short tag-count format.
TEST(ECSocketFlags, ResetProtocolStateLeavesCapabilitiesAlone)
{
	CFlagProbe socket;
	socket.Add(EC_FLAG_ZLIB);
	const uint32_t before = socket.Flags();

	socket.ResetProtocolState();

	ASSERT_EQUALS(before, socket.Flags());
}

// The tx block size decides how many send() calls a packet costs, but it also has two hard
// constraints that are easy to break while "simplifying" the arithmetic: the first block has to
// leave room for the 8-byte header SealOutputQueue keeps in clear, and the cap has to hold, because
// a packet may legitimately be hundreds of megabytes and a block that size would be copied again by
// the send path.
namespace
{

class CTxChunkProbe : public CECMemSocket
{
public:
	using CECSocket::TxChunkSize;
};

const size_t kFloor = 2048;
const size_t kCap = 64 * 1024;
const size_t kHeader = 8;

} // namespace

TEST(ECSocketFlags, TxChunkSizeNeverDropsBelowTheHeaderFloor)
{
	// A body smaller than the floor still gets the floor, so the header always fits and no
	// packet gets smaller blocks than before the size became per-packet.
	ASSERT_EQUALS(kFloor, CTxChunkProbe::TxChunkSize(0));
	ASSERT_EQUALS(kFloor, CTxChunkProbe::TxChunkSize(1));
	ASSERT_EQUALS(kFloor, CTxChunkProbe::TxChunkSize(kFloor - kHeader));
	ASSERT_TRUE(CTxChunkProbe::TxChunkSize(0) >= kHeader);
}

TEST(ECSocketFlags, TxChunkSizeCoversBodyPlusHeaderInBetween)
{
	// Between the floor and the cap the block is exactly what the packet needs,
	// body plus the 8-byte header, so the whole thing is one block.
	ASSERT_EQUALS(kFloor + 1, CTxChunkProbe::TxChunkSize(kFloor - kHeader + 1));
	ASSERT_EQUALS((size_t)10000 + kHeader, CTxChunkProbe::TxChunkSize(10000));
	ASSERT_EQUALS(kCap - 1, CTxChunkProbe::TxChunkSize(kCap - 1 - kHeader));
}

TEST(ECSocketFlags, TxChunkSizeStopsAtTheCap)
{
	// At and past the cap the block stops growing: a 256 MB packet must not
	// become a 256 MB contiguous allocation.
	ASSERT_EQUALS(kCap, CTxChunkProbe::TxChunkSize(kCap - kHeader));
	ASSERT_EQUALS(kCap, CTxChunkProbe::TxChunkSize(kCap));
	ASSERT_EQUALS(kCap, CTxChunkProbe::TxChunkSize(4 * 1024 * 1024));
	ASSERT_EQUALS(kCap, CTxChunkProbe::TxChunkSize(256u * 1024 * 1024));
}

namespace
{

// Closing the Asio socket does not discard bytes already buffered for reading
// or set a socket error. Preserve that behavior here to exercise the EC loop.
class CInputProbe : public CECMemSocket
{
public:
	void AppendPacket(unsigned char flags = 0x20)
	{
		const unsigned char packet[] = { 0, 0, 0, flags, 0, 0, 0, 3, EC_OP_NOOP, 0, 0 };
		input.insert(input.end(), std::begin(packet), std::end(packet));
	}

	// A packet cut two bytes short of its body, as a slow link delivers it.
	void AppendPartialPacket()
	{
		AppendPacket();
		input.resize(input.size() - 2);
	}
	void AppendRestOfPacket() { input.insert(input.end(), 2, 0); }

	void OnLost() override { ++lost; }
	void OnBytesReceived() override { ++byteReads; }
	const CECPacket *OnPacketReceived(const CECPacket *, uint32) override
	{
		++received;
		if (closeOnPacket) {
			CloseAndDispatchLost();
		}
		return reply ? new CECPacket(EC_OP_NOOP) : nullptr;
	}

	bool closeOnPacket = false;
	bool closeOnRead = false;
	// The peer closed: reading its last byte finds the end of the stream.
	bool peerClosed = false;
	bool reply = false;
	unsigned int received = 0;
	unsigned int lost = 0;
	unsigned int byteReads = 0;

private:
	uint32 InternalRead(void *buffer, uint32 length) override
	{
		const size_t count = std::min(static_cast<size_t>(length), input.size() - consumed);
		if (count != 0) {
			std::memcpy(buffer, input.data() + consumed, count);
			consumed += count;
		}
		if (closeOnRead) {
			InternalClose();
		}
		return static_cast<uint32>(count);
	}
	void InternalClose() override { connected = false; }
	bool InternalIsConnected() override { return connected; }
	bool InternalError() override { return peerClosed && consumed == input.size(); }
	int InternalGetLastError() override { return InternalError() ? EC_ERROR_IOERR : EC_ERROR_NOERROR; }

	std::vector<unsigned char> input;
	size_t consumed = 0;
	bool connected = true;
};

} // namespace

TEST(ECSocketFlags, ConnectedPacketsStillDispatchAndReply)
{
	CInputProbe socket;
	socket.reply = true;
	socket.AppendPacket();
	socket.AppendPacket();
	socket.OnInput();
	ASSERT_EQUALS(2u, socket.received);
	ASSERT_EQUALS(0u, socket.lost);
	ASSERT_FALSE(socket.TakeBytes().empty());
}

// The reply watchdog counts bytes, so a reply still arriving must read as input.
TEST(ECSocketFlags, PartialPacketCountsAsInput)
{
	CInputProbe socket;
	socket.OnInput();
	ASSERT_EQUALS(0u, socket.byteReads);
	socket.AppendPartialPacket();
	socket.OnInput();
	ASSERT_TRUE(socket.byteReads > 0);
	ASSERT_EQUALS(0u, socket.received);
	socket.AppendRestOfPacket();
	socket.OnInput();
	ASSERT_EQUALS(1u, socket.received);
}

// amulegui's splash shows a large reply's progress from these.
TEST(ECSocketFlags, RxPacketProgressFollowsTheBody)
{
	CInputProbe socket;
	ASSERT_EQUALS(0u, socket.GetRxPacketSize());
	socket.AppendPartialPacket();
	socket.OnInput();
	ASSERT_EQUALS(3u, socket.GetRxPacketSize());
	ASSERT_EQUALS(1u, socket.GetRxPacketReceived());
	socket.AppendRestOfPacket();
	socket.OnInput();
	ASSERT_EQUALS(1u, socket.received);
	ASSERT_EQUALS(0u, socket.GetRxPacketSize());
	ASSERT_EQUALS(0u, socket.GetRxPacketReceived());
}

TEST(ECSocketFlags, InvalidFlagsStopTheBufferedBatch)
{
	CInputProbe socket;
	socket.AppendPacket(0x60);
	socket.AppendPacket();
	socket.OnInput();
	ASSERT_EQUALS(0u, socket.received);
	ASSERT_EQUALS(1u, socket.lost);
}

TEST(ECSocketFlags, PacketHandlerDisconnectStopsTheBufferedBatch)
{
	CInputProbe socket;
	socket.closeOnPacket = true;
	socket.AppendPacket();
	socket.AppendPacket();
	socket.OnInput();
	ASSERT_EQUALS(1u, socket.received);
	ASSERT_EQUALS(1u, socket.lost);
}

TEST(ECSocketFlags, PacketHandlerDisconnectSuppressesItsReply)
{
	CInputProbe socket;
	socket.closeOnPacket = true;
	socket.reply = true;
	socket.AppendPacket();
	socket.OnInput();
	ASSERT_EQUALS(1u, socket.received);
	ASSERT_TRUE(socket.TakeBytes().empty());
}

TEST(ECSocketFlags, DisconnectedReadDoesNotDispatchAPacket)
{
	CInputProbe socket;
	socket.closeOnRead = true;
	socket.AppendPacket();
	socket.OnInput();
	ASSERT_EQUALS(0u, socket.received);
}

TEST(ECSocketFlags, LastPacketBeforeThePeerClosesIsDispatched)
{
	CInputProbe socket;
	socket.peerClosed = true;
	socket.AppendPacket();
	socket.AppendPacket();
	socket.OnInput();
	ASSERT_EQUALS(2u, socket.received);
}

TEST(ECSocketFlags, InputEventAfterCloseIsIgnored)
{
	CInputProbe socket;
	socket.AppendPacket(0x60);
	socket.AppendPacket();
	socket.OnInput();
	socket.OnInput();
	ASSERT_EQUALS(0u, socket.received);
	ASSERT_EQUALS(1u, socket.lost);
}
