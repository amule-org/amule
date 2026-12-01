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

#include "UtpStreamAcceptor.h"

#include "ClientTCPSocket.h"
#include "ClientUDPSocket.h" // Needed for NatKeyIPFor and ExternalUdpPortForPeers
#include "NatSourceEcho.h"   // Needed for LocalUdpIP
#include "Logger.h"
#include "ClientList.h"
#include "IPFilter.h"
#include "ListenSocket.h"
#include "Statistics.h"
#include "StreamTransport.h"
#include "amule.h"
#include "updownclient.h"
#include "kademlia/kademlia/Kademlia.h"

#include <algorithm>

#ifdef AMULE_UTP_TRANSPORT

namespace
{
EUtpAdmission Admission(uint32_t ip, uint16_t port, std::size_t halfOpen)
{
	// A SYN we asked a server or peer for is not one a flood of forged SYNs may crowd out.
	const bool rendezvous =
		theApp->clientudp != nullptr && theApp->clientudp->IsExpectedNatTPeer(ip, port);
	return DecideUtpAdmission(theApp->IsRunning(),
		theApp->listensocket->TooManySockets(rendezvous),
		rendezvous ? 0 : halfOpen,
		ip,
		ip != 0 && theApp->ipfilter->IsFiltered(ip),
		ip != 0 && theApp->clientlist->IsBannedClient(ip));
}
} // namespace

bool CUtpStreamAcceptor::AdmitsSyn(uint32_t ip, uint16_t port, std::size_t halfOpen)
{
	const EUtpAdmission decision = Admission(ip, port, halfOpen);
	if (decision == EUtpAdmission::TooManyHalfOpen) {
		AddDebugLogLineN(logClient,
			CFormat("Refused uTP SYN from %s:%u: %u streams already wait for their peer's data") %
				Uint32toStringIP(ip) % port % halfOpen);
	}
	// Every other refusal is logged where the stream is offered, which a refused SYN no longer
	// reaches; the reason is the same.
	return decision == EUtpAdmission::Admit;
}

SUtpIncomingSynDecision CUtpStreamAcceptor::DecideIncomingSyn(
	uint32_t ip, uint16_t port, const SUtpSynCandidateInfo &candidate)
{
	if (candidate.status == EUtpSynCandidateStatus::None) {
		return {};
	}
	if (candidate.status != EUtpSynCandidateStatus::Unique || candidate.clientToken == 0 ||
		candidate.ip == 0 || candidate.port == 0 || !theApp->clientlist) {
		return { EUtpIncomingSynDisposition::RejectKeepOutgoing, 0 };
	}

	CUpDownClient *peer = theApp->clientlist->FindClientByECID(candidate.clientToken);
	if (peer == nullptr || peer->IsConnected()) {
		return { EUtpIncomingSynDisposition::RejectKeepOutgoing, 0 };
	}
	CClientTCPSocket *outgoing = peer->GetSocket();
	if (outgoing == nullptr || !outgoing->HasTransport() || outgoing->IsUtpInbound()) {
		return { EUtpIncomingSynDisposition::RejectKeepOutgoing, 0 };
	}

	SUtpSynTieBreakFacts facts;
	facts.externalUdpPort = theApp->clientudp != nullptr
					? theApp->clientudp->ExternalUdpPortForPeers(::GetTickCount64())
					: 0;
	// The peer orders by our SYN's source address, which is our UDP address, not our login one. A
	// per-destination exit NAT could show the peer another address than Kad or the server sees, but
	// requiring the peer's echo would not help: an echo equal to our login address keeps no key IP,
	// so the usual single exit would never order by address.
	facts.localIp = NatSourceEcho::LocalUdpIP(
		theApp->clientudp != nullptr ? theApp->clientudp->NatKeyIPFor(ip) : 0,
		wxUINT32_SWAP_ALWAYS(Kademlia::CKademlia::GetIPAddress()),
		theApp->GetPublicIP(true));
	facts.remoteIp = ip;
	facts.remotePort = port;
	facts.localHash = thePrefs::GetUserHash().GetHash();
	facts.localHashValid =
		facts.localHash != nullptr &&
		std::any_of(facts.localHash, facts.localHash + 16, [](uint8_t byte) { return byte != 0; });
	facts.peerHashValid = peer->HasValidHash();
	facts.peerHash = facts.peerHashValid ? peer->GetUserHash().GetHash() : nullptr;
	const std::optional<EUtpSimultaneousOpenDecision> order = DecideUtpSynTieBreak(facts);
	if (!order) {
		AddDebugLogLineN(logClient,
			CFormat("Simultaneous uTP open with %s: our UDP endpoint cannot order it, the hello "
				"decides") %
				Uint32_16toStringIP_Port(ip, port));
		// No winner: a peer that cannot order either takes this branch too, and two incoming
		// winners keep two streams.
		return {};
	}
	const bool keepIncoming = *order == EUtpSimultaneousOpenDecision::KeepIncoming;
	if (facts.externalUdpPort != 0) {
		AddDebugLogLineN(logClient,
			CFormat("Simultaneous uTP open with %s: our UDP port %u, keeping the %s stream") %
				Uint32_16toStringIP_Port(ip, port) % facts.externalUdpPort %
				(keepIncoming ? "incoming" : "outgoing"));
	} else {
		AddDebugLogLineN(logClient,
			CFormat("Simultaneous uTP open with %s: our address orders it, keeping the %s "
				"stream") %
				Uint32_16toStringIP_Port(ip, port) %
				(keepIncoming ? "incoming" : "outgoing"));
	}
	if (keepIncoming) {
		return { EUtpIncomingSynDisposition::AcceptKeepIncoming, candidate.clientToken };
	}
	return { EUtpIncomingSynDisposition::RejectKeepOutgoing, 0 };
}

bool CUtpStreamAcceptor::AcceptStream(
	std::unique_ptr<IStreamTransport> &transport, uint32_t ip, uint16_t port)
{
	return AcceptStream(transport, ip, port, {});
}

bool CUtpStreamAcceptor::AcceptStream(std::unique_ptr<IStreamTransport> &transport,
	uint32_t ip,
	uint16_t port,
	const SUtpIncomingSynDecision &synDecision)
{
	// Refusals come before ownership moves: destroying a transport closes its
	// socket, and the adapter closes a refused one too.
	// The half-open budget was spent at the SYN, which counted this stream.
	const EUtpAdmission decision = Admission(ip, port, 0);

	switch (decision) {
	case EUtpAdmission::Admit:
		break;
	case EUtpAdmission::TooManySockets:
	case EUtpAdmission::TooManyHalfOpen:
		// Per stream: a uTP SYN arrives alone, with no accept burst to fold.
		theStats::AddMaxConnectionLimitReached();
		return false;
	case EUtpAdmission::Filtered:
		AddDebugLogLineN(logClient,
			CFormat("Denied uTP stream from %s:%u (Filtered IP)") % Uint32toStringIP(ip) % port);
		return false;
	case EUtpAdmission::Banned:
		AddDebugLogLineN(logClient,
			CFormat("Denied uTP stream from %s:%u (Banned IP)") % Uint32toStringIP(ip) % port);
		return false;
	case EUtpAdmission::ShuttingDown:
	case EUtpAdmission::NoAddress:
		return false;
	}

	// Forged SYNs must not spend the connection interval that TCP and our own dials share.
	auto *socket = new CClientTCPSocket(nullptr, nullptr, CClientTCPSocket::ConnectionCount::AtFirstData);
	if (synDecision.disposition == EUtpIncomingSynDisposition::AcceptKeepIncoming) {
		socket->SetUtpIncomingSynWinner(synDecision.candidateToken);
	}
	if (theApp->clientudp != nullptr && theApp->clientudp->IsExpectedNatTPeer(ip, port)) {
		socket->MarkRendezvousStream(theApp->clientudp->RendezvousStreamOpener(ip));
	}
	// AttachTransport() installs the event sink before it takes ownership, so
	// an early callback always has somewhere to deliver.
	socket->AttachTransport(std::move(transport));
	// Records m_remoteip; its checks were made above. Refusal still has to delete
	// the socket, as CListenSocket::OnAccept does, or it stays with no address.
	if (!socket->InitNetworkData(CClientTCPSocket::AdmissionTransport::UTP)) {
		socket->Safe_Delete();
		return false;
	}
#ifdef ENABLE_NAT_TRAVERSAL
	if (theApp->clientudp != nullptr) {
		theApp->clientudp->NoteRendezvousDialIn(ip, port);
	}
#endif
	AddDebugLogLineN(logClient, CFormat("Accepted uTP stream from %s:%u") % Uint32toStringIP(ip) % port);
	return true;
}

#endif // AMULE_UTP_TRANSPORT
// File_checked_for_headers
