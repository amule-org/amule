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

#ifndef UTPSTREAMACCEPTOR_H
#define UTPSTREAMACCEPTOR_H

#include "PeerAddressing.h" // Needed for PeerIp, the SYN's endpoint key
#include "UtpContext.h"

//! Takes inbound uTP streams by CListenSocket::AdmitInbound(), as TCP and QUIC are taken.
class CUtpStreamAcceptor : public IUtpStreamAcceptor
{
public:
	bool AdmitsSyn(PeerAddressing::PeerIp ip, uint16_t port, std::size_t halfOpen) override;
	SUtpIncomingSynDecision DecideIncomingSyn(
		PeerAddressing::PeerIp ip, uint16_t port, const SUtpSynCandidateInfo &candidate) override;
	bool AcceptStream(std::unique_ptr<IStreamTransport> &transport,
		PeerAddressing::PeerIp ip,
		uint16_t port) override;
	bool AcceptStream(std::unique_ptr<IStreamTransport> &transport,
		PeerAddressing::PeerIp ip,
		uint16_t port,
		const SUtpIncomingSynDecision &decision) override;
};

#endif // UTPSTREAMACCEPTOR_H
// File_checked_for_headers
