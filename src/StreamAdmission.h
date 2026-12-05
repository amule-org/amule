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

#ifndef STREAMADMISSION_H
#define STREAMADMISSION_H

#include <cstddef>

//! The transport an inbound ed2k stream arrives over.
enum class EStreamTransport
{
	TCP,
	UTP,
	QUIC
};

//! Why an inbound stream was, or was not, taken.
enum class EStreamAdmission
{
	Admit,
	ShuttingDown,
	NotNatTPeer,
	TooManySockets,
	TooManyHalfOpen,
	NoAddress,
	Filtered,
	Banned
};

/**
 * Inbound uTP streams whose peer has sent no data yet. A SYN proves no source address, so this budget is
 * all a spoofer can hold, like a TCP listen backlog. A peer a rendezvous announced is not held to it.
 */
constexpr std::size_t kMaxHalfOpenUtpStreams = 8;

struct SStreamAdmissionFacts
{
	bool running = true;
	//! For a uTP SYN or QUIC Initial: a rendezvous announced the sender, or a type 6 record of ours may
	//! still invite its dial. True for the stream its dial opened, and for TCP, which HighID peers reach.
	bool natTDialAllowed = true;
	bool tooManySockets = false;
	//! uTP streams waiting for their first data; 0 where nothing is held before it.
	std::size_t halfOpen = 0;
	//! The transport can carry this address.
	bool usableAddress = true;
	bool filtered = false;
	bool banned = false;
};

/**
 * One decision for every transport, so a peer meets the same limits over TCP, uTP and QUIC. Each
 * transport only gathers the facts (CListenSocket::AdmitInbound()).
 *
 * A dial no rendezvous asked for is refused first, before it can spend a limit or the statistics a
 * limit counts. A refusal is silent on the wire for uTP and QUIC: a uTP reset or a QUIC Retry would
 * answer a sender we did not expect.
 */
constexpr EStreamAdmission DecideStreamAdmission(const SStreamAdmissionFacts &facts)
{
	if (!facts.running) {
		return EStreamAdmission::ShuttingDown;
	}
	if (!facts.natTDialAllowed) {
		return EStreamAdmission::NotNatTPeer;
	}
	if (facts.tooManySockets) {
		return EStreamAdmission::TooManySockets;
	}
	if (facts.halfOpen >= kMaxHalfOpenUtpStreams) {
		return EStreamAdmission::TooManyHalfOpen;
	}
	if (!facts.usableAddress) {
		return EStreamAdmission::NoAddress;
	}
	if (facts.filtered) {
		return EStreamAdmission::Filtered;
	}
	if (facts.banned) {
		return EStreamAdmission::Banned;
	}
	return EStreamAdmission::Admit;
}

#endif // STREAMADMISSION_H
