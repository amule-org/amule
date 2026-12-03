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
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

#ifndef NATPORTMOVE_H
#define NATPORTMOVE_H

#include <array>
#include <cstddef>
#include <cstdint>

/**
 * Bounds how often a connected uTP stream or QUIC connection may follow its peer's NAT to a new
 * source port: one move per stream per ten seconds. A stream keeps its slot for that window, so the
 * fixed table is also the bound on how many streams can move at once: a peer replaying source ports
 * can neither grow it nor evict a live record, and a full table refuses, which keeps the failure
 * closed. Time is injected, so the bound is testable.
 */
class CNatPortMoveLimiter
{
public:
	static constexpr std::size_t MovesPerStream = 1;
	static constexpr std::uint64_t WindowMs = 10'000;
	static constexpr std::size_t MaxStreams = 16;

	//! Records this stream's attempt and returns true, or returns false and records nothing.
	bool TryAdmit(std::uint64_t streamId, std::uint64_t nowMs)
	{
		ExpireStreams(nowMs);
		SStreamMoves *stream = FindStream(streamId);
		if (stream == nullptr) {
			stream = ReserveStream(streamId, nowMs);
			if (stream == nullptr) {
				return false;
			}
		}
		if (stream->moves >= MovesPerStream) {
			return false;
		}
		++stream->moves;
		return true;
	}

private:
	struct SStreamMoves
	{
		std::uint64_t id = 0;
		std::uint64_t windowStart = 0;
		std::size_t moves = 0;
		bool used = false;
	};

	SStreamMoves *FindStream(std::uint64_t streamId)
	{
		for (auto &stream : m_streams) {
			if (stream.used && stream.id == streamId) {
				return &stream;
			}
		}
		return nullptr;
	}

	//! A free slot for a stream that has not moved inside the window, or none at all.
	SStreamMoves *ReserveStream(std::uint64_t streamId, std::uint64_t nowMs)
	{
		for (auto &stream : m_streams) {
			if (stream.used) {
				continue;
			}
			stream = SStreamMoves{};
			stream.used = true;
			stream.id = streamId;
			stream.windowStart = nowMs;
			return &stream;
		}
		return nullptr;
	}

	void ExpireStreams(std::uint64_t nowMs)
	{
		for (auto &stream : m_streams) {
			if (stream.used && IsExpired(stream.windowStart, nowMs)) {
				stream = SStreamMoves{};
			}
		}
	}

	static bool IsExpired(std::uint64_t sinceMs, std::uint64_t nowMs)
	{
		return nowMs >= sinceMs && nowMs - sinceMs >= WindowMs;
	}

	std::array<SStreamMoves, MaxStreams> m_streams{};
};

#endif // NATPORTMOVE_H
