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

#ifndef HELLO_TIE_BREAK_H
#define HELLO_TIE_BREAK_H

// The hello tie-break decides which of two live streams to the same peer survives when a crossed
// dial and an accept meet. It is transport-neutral: ClientList applies it to any two stream
// transports, QUIC included, even though the incoming-syn winner token it reads is uTP-only.

#include <cstdint>
#include <cstring>
#include <utility>

/** Whether this side keeps the already-found transport in a simultaneous dial. */
inline bool ShouldKeepFoundStream(bool foundInbound, const uint8_t *localHash, const uint8_t *peerHash)
{
	return foundInbound == (std::memcmp(localHash, peerHash, 16) > 0);
}

// How long the stream a hello tie-break gave up stays open, deaf, if it was connected. Its peer moves off it
// when the hello or answer on the stream kept arrives, about a round trip later; one or two lost frames fit.
constexpr std::uint64_t kTieBreakLoserGraceMs = 5'000;

struct SHelloAttachmentDecision
{
	bool keepFound = false;
	bool socketSwap = false;
};

inline SHelloAttachmentDecision DecideHelloAttachment(bool incomingSynWinnerMatches,
	bool foundInbound,
	bool foundConnected,
	bool hashesValid,
	const uint8_t *localHash,
	const uint8_t *peerHash)
{
	if (incomingSynWinnerMatches) {
		return { false, true };
	}
	if (hashesValid && localHash != nullptr && peerHash != nullptr) {
		// The hash order breaks a tie between two live streams. A dial still in its handshake
		// loses to the stream that brought the hello: the peer may never answer it (eMuleQt has
		// no uTP).
		const bool keepFound =
			foundConnected && ShouldKeepFoundStream(foundInbound, localHash, peerHash);
		return { keepFound, !keepFound };
	}
	return { true, false };
}

template <typename NoteFileRequestLost, typename CloseFoundSocket, typename AttachIncomingSocket>
inline bool ApplyHelloSocketSwap(const SHelloAttachmentDecision &decision,
	bool requestOnSocket,
	NoteFileRequestLost &&noteFileRequestLost,
	CloseFoundSocket &&closeFoundSocket,
	AttachIncomingSocket &&attachIncomingSocket)
{
	if (decision.keepFound || !decision.socketSwap) {
		return false;
	}
	if (requestOnSocket) {
		noteFileRequestLost();
	}
	closeFoundSocket();
	attachIncomingSocket();
	return true;
}

struct SHelloAttachmentResult
{
	SHelloAttachmentDecision decision;
	bool socketAttached = false;
};

template <typename NoteFileRequestLost, typename CloseFoundSocket, typename AttachIncomingSocket>
inline SHelloAttachmentResult AttachStreamAfterVerifiedHello(bool winnerMatchesVerifiedPeer,
	bool foundInbound,
	bool foundConnected,
	bool hashesValid,
	const uint8_t *localHash,
	const uint8_t *peerHash,
	bool requestOnSocket,
	NoteFileRequestLost &&noteFileRequestLost,
	CloseFoundSocket &&closeFoundSocket,
	AttachIncomingSocket &&attachIncomingSocket)
{
	const SHelloAttachmentDecision decision = DecideHelloAttachment(
		winnerMatchesVerifiedPeer, foundInbound, foundConnected, hashesValid, localHash, peerHash);
	const bool socketAttached = ApplyHelloSocketSwap(decision,
		requestOnSocket,
		std::forward<NoteFileRequestLost>(noteFileRequestLost),
		std::forward<CloseFoundSocket>(closeFoundSocket),
		std::forward<AttachIncomingSocket>(attachIncomingSocket));
	return { decision, socketAttached };
}

#endif // HELLO_TIE_BREAK_H
