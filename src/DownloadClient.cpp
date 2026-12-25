//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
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

#include "updownclient.h" // Needed for CUpDownClient

#include <protocol/Protocols.h>
#include <protocol/ed2k/Client2Client/TCP.h>
#include <protocol/ed2k/Client2Client/UDP.h>
#include <common/EventIDs.h>
#include <common/Macros.h>
#include <common/Constants.h>

#include <zlib.h>
#include <atomic> // Needed for std::atomic
#include <chrono> // Needed for std::chrono::system_clock
#include <cmath>  // Needed for std:exp

#include "ClientCredits.h"   // Needed for CClientCredits
#include "ClientList.h"      // Needed for CClientList
#include "ClientUDPSocket.h" // Needed for CClientUDPSocket
#include "DownloadQueue.h"   // Needed for CDownloadQueue
#include "Preferences.h"     // Needed for thePrefs
#include "Packet.h"          // Needed for CPacket
#include "MemFile.h"         // Needed for CMemFile
#include "ClientTCPSocket.h" // Needed for CClientTCPSocket
#include "ListenSocket.h"    // Needed for CListenSocket
#include "amule.h"           // Needed for theApp
#include "PartFile.h"        // Needed for CPartFile
#include "RequestPacing.h"   // Needed for PacedLastAskedTime
#include "SharedFileList.h"
#include "Statistics.h" // Needed for theStats
#include "Logger.h"
#include "GuiEvents.h"        // Needed for Notify_*
#include "UploadQueue.h"      // Needed for CUploadQueue
#include "NetworkFunctions.h" // Needed for AddressWithPort
#include "PeerAddressing.h"   // Needed for PlanUdpReask, AfterReask, OnTcpAsk
#include "LibSocket.h"        // Needed for GetSocketAdvertisedIPv6
#ifdef ENABLE_IPV6
#include "AdvertisedIPv6.h" // Needed for SelectedLocalIPv6
#endif

namespace
{
// eMuleAI clamps only the version byte to 1. Asked for more, it puts the SX v2-v4 tail (user hash,
// connect options) after each record's tags and writes HighIDs unswapped from v3.
uint8 SourceExchange2RequestVersion(const CPeerCapabilities &peer)
{
	return UsesExtendedSourceExchange(peer) ? SOURCEEXCHANGEEXT_VERSION : SOURCEEXCHANGE2_VERSION;
}
} // namespace

#ifdef __MULE_UNUSED_CODE__
// This function is left as a reminder.
// Changes here _must_ be reflected in CClientList::FindMatchingClient.
bool CUpDownClient::Compare(const CUpDownClient *tocomp, bool bIgnoreUserhash) const
{
	if (!tocomp) {
		return false;
	}

	// Compare only the user hash..
	if (!bIgnoreUserhash && HasValidHash() && tocomp->HasValidHash()) {
		return GetUserHash() == tocomp->GetUserHash();
	}

	if (HasLowID()) {
		// User is firewalled.. Must do two checks..
		if (GetIP() != 0 && GetIP() == tocomp->GetIP()) {
			if (GetUserPort() != 0 && GetUserPort() == tocomp->GetUserPort()) {
				return true;
			}
			if (GetKadPort() != 0 && GetKadPort() == tocomp->GetKadPort()) {
				return true;
			}
		}

		if (GetUserIDHybrid() != 0 && GetUserIDHybrid() == tocomp->GetUserIDHybrid() &&
			GetServerIP() != 0 && GetServerIP() == tocomp->GetServerIP() &&
			GetServerPort() != 0 && GetServerPort() == tocomp->GetServerPort()) {
			return true;
		}

		return false;
	}

	// User is not firewalled.
	if (GetUserPort() != 0) {
		if (GetIP() != 0 && tocomp->GetIP() != 0) {
			// Both clients have a verified IP..
			if (GetIP() == tocomp->GetIP() && GetUserPort() == tocomp->GetUserPort()) {
				return true;
			}
		} else {
			// One of the two clients do not have a verified IP
			if (GetUserIDHybrid() == tocomp->GetUserIDHybrid() &&
				GetUserPort() == tocomp->GetUserPort()) {
				return true;
			}
		}
	}

	if (GetKadPort() != 0) {
		// User has a Kad Port.
		if (GetIP() != 0 && tocomp->GetIP() != 0) {
			// Both clients have a verified IP.
			if (GetIP() == tocomp->GetIP() && GetKadPort() == tocomp->GetKadPort()) {
				return true;
			}
		} else {
			// One of the users do not have a verified IP.
			if (GetUserIDHybrid() == tocomp->GetUserIDHybrid() &&
				GetKadPort() == tocomp->GetKadPort()) {
				return true;
			}
		}
	}

	return false;
}
#endif

bool CUpDownClient::AskForDownload()
{
	if (!MaySendPacedRequest()) {
		// Its OP_STARTUPLOADREQ would not fit the request budget; ask once it does.
		m_dwLastAskedTime = PacedLastAskedTime(
			::GetTickCount64(), m_lastPacedRequest, thePrefs::GetSourceReaskTime());
		return true;
	}
	if (theApp->listensocket->TooManySockets()) {
		if (!m_socket) {
			if (GetDownloadState() != DS_TOOMANYCONNS) {
				SetDownloadState(DS_TOOMANYCONNS);
			}
			return true;
		} else if (!m_socket->IsConnected()) {
			if (GetDownloadState() != DS_TOOMANYCONNS) {
				SetDownloadState(DS_TOOMANYCONNS);
			}
			return true;
		}
	}
	const PeerAddressing::ReaskStep step = PeerAddressing::OnTcpAsk(m_reask);
	m_reask = step.state;
	if (step.switchedFamily) {
		AddDebugLogLineN(logClientUDP,
			CFormat("Client UDP socket: reask unanswered, the next one goes over %s") %
				(m_reask.preferIPv4 ? "IPv4" : "IPv6"));
	}
	m_dwLastAskedTime = ::GetTickCount64();
	SetDownloadState(DS_CONNECTING);
	SetSentCancelTransfer(0);
	return TryToConnect();
}

void CUpDownClient::SendStartupLoadReq()
{
	if (m_socket == NULL || m_reqfile == NULL) {
		return;
	}
	// The score recalled with the user hash can rule out an ask that AskForDownload() allowed.
	if (!MaySendPacedRequest()) {
		AskAgainSoon();
		return;
	}
	SetDownloadState(DS_ONQUEUE);
	CMemFile dataStartupLoadReq(16);
	dataStartupLoadReq.WriteHash(m_reqfile->GetFileHash());
	CPacket *packet = new CPacket(dataStartupLoadReq, OP_EDONKEYPROT, OP_STARTUPLOADREQ);
	theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_STARTUPLOADREQ to " + GetFullIP());
	SendPacket(packet, true, true);
	RecordPacedRequest();
}

void CUpDownClient::AskAgainSoon(bool paced)
{
	SetDownloadState(DS_NONE);
	m_dwLastAskedTime =
		PacedLastAskedTime(::GetTickCount64(), m_lastPacedRequest, thePrefs::GetSourceReaskTime());
	if (!paced && MaySendPacedRequest()) {
		m_dwLastAskedTime = 0;
	}
}

void CUpDownClient::RecallRequestScore()
{
	if (HasValidHash()) {
		theApp->clientlist->RecallRequestScore(GetUserHash(), m_requestScore, m_lastPacedRequest);
	}
}

void CUpDownClient::RecordPacedRequest()
{
	RecallRequestScore();
	const uint64 now = ::GetTickCount64();
	m_requestScore = AggressiveScoreAfter(m_requestScore, now, m_lastPacedRequest);
	m_lastPacedRequest = now;
}

bool CUpDownClient::MaySendPacedRequest()
{
	RecallRequestScore();
	return FitsRequestBudget(m_requestScore, ::GetTickCount64(), m_lastPacedRequest);
}

uint64 CUpDownClient::TickToUnixTime(uint64 tick)
{
	using namespace std::chrono;
	// int64_t, not int64: aMule's int64 is unsigned.
	static std::atomic<int64_t> offsetMs{ 0 };
	const int64_t current =
		static_cast<int64_t>(
			duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()) -
		static_cast<int64_t>(::GetTickCount64());
	const int64_t offset = TickClockOffset(offsetMs.load(std::memory_order_relaxed), current);
	offsetMs.store(offset, std::memory_order_relaxed);
	return static_cast<uint64>((static_cast<int64_t>(tick) + offset + 999) / 1000);
}

uint64 CUpDownClient::GetNextAskTime() const
{
	if (m_nDownloadState != DS_NONE || m_reqfile == nullptr) {
		return 0;
	}
	// CPartFile::Process() asks only for an active file, and only while we are connected.
	const uint8 status = m_reqfile->GetStatus();
	if ((status != PS_READY && status != PS_EMPTY) || !theApp->IsConnected()) {
		return 0;
	}
	const uint64 now = ::GetTickCount64();
	// A Kad callback to the same buddy IP waits out eMule's flood interval.
	if (!IsKadCallbackRetryDue(now)) {
		return TickToUnixTime(m_kadCallbackRetryTime);
	}
	const uint64 askAt = NextAskTick(m_dwLastAskedTime, thePrefs::GetSourceReaskTime(), now);
	return askAt ? TickToUnixTime(askAt) : 0;
}

bool CUpDownClient::HasPartWeNeed() const
{
	for (uint16 i = 0; i < m_nPartCount; ++i) {
		if (IsPartAvailable(i) && !m_reqfile->IsComplete(i)) {
			return true;
		}
	}
	return false;
}

bool CUpDownClient::IsSourceRequestAllowed()
{
	uint64 dwTickCount = ::GetTickCount64() + CONNECTION_LATENCY;
	// Since we asked, not since it answered: a client that knows no other source never answers, and
	// each reask would then ask it again, over TCP.
	uint64 nTimePassedClient = dwTickCount - GetLastAskedForSources();
	uint64 nTimePassedFile = dwTickCount - m_reqfile->GetLastAnsweredTime();
	bool bNeverAskedBefore = (GetLastAskedForSources() == 0);

	uint32 uSources = m_reqfile->GetSourceCount();
	return (
		// if client has the correct extended protocol
		ExtProtocolAvailable() && (SupportsSourceExchange2() || GetSourceExchange1Version() > 1) &&
		// AND if we need more sources
		thePrefs::GetMaxSourcePerFileSoft() > uSources &&
		(
			// source is not complete and file is very rare
			(!m_bCompleteSource &&
				(bNeverAskedBefore || nTimePassedClient > SOURCECLIENTREASKS) &&
				(uSources <= RARE_FILE / 5)) ||
			// source is not complete and file is rare
			(!m_bCompleteSource &&
				(bNeverAskedBefore || nTimePassedClient > SOURCECLIENTREASKS) &&
				(uSources <= RARE_FILE ||
					uSources - m_reqfile->GetValidSourcesCount() <= RARE_FILE / 2) &&
				(nTimePassedFile > SOURCECLIENTREASKF)) ||
			// OR if file is not rare
			((bNeverAskedBefore ||
				 nTimePassedClient > (unsigned)(SOURCECLIENTREASKS * MINCOMMONPENALTY)) &&
				(nTimePassedFile > (unsigned)(SOURCECLIENTREASKF * MINCOMMONPENALTY)))));
}

void CUpDownClient::SendFileRequest()
{
	wxCHECK_RET(m_reqfile, "Cannot request file when no reqfile is set");

	CMemFile dataFileReq(16 + 16);
	dataFileReq.WriteHash(m_reqfile->GetFileHash());

	if (SupportMultiPacket()) {
		DEBUG_ONLY(wxString sent_opcodes;)

		if (SupportExtMultiPacket()) {
			dataFileReq.WriteUInt64(m_reqfile->GetFileSize());
		}

		AddDebugLogLineN(logClient, "Sending file request to client");

		dataFileReq.WriteUInt8(OP_REQUESTFILENAME);
		DEBUG_ONLY(sent_opcodes += "|RFNM|";)
		if (GetExtendedRequestsVersion() > 0) {
			m_reqfile->WritePartStatus(&dataFileReq);
		}
		if (GetExtendedRequestsVersion() > 1) {
			m_reqfile->WriteCompleteSourcesCount(&dataFileReq);
		}
		if (m_reqfile->GetPartCount() > 1) {
			DEBUG_ONLY(sent_opcodes += "|RFID|";)
			dataFileReq.WriteUInt8(OP_SETREQFILEID);
		}
		if (IsEmuleClient()) {
			SetRemoteQueueFull(true);
			SetRemoteQueueRank(0);
		}
		if (IsSourceRequestAllowed()) {
			if (SupportsSourceExchange2()) {
				DEBUG_ONLY(sent_opcodes += "|RSRC2|";)
				dataFileReq.WriteUInt8(OP_REQUESTSOURCES2);
				dataFileReq.WriteUInt8(SourceExchange2RequestVersion(GetModCapabilities()));
				const uint16 nOptions = 0; // 16 ... Reserved
				dataFileReq.WriteUInt16(nOptions);
			} else {
				DEBUG_ONLY(sent_opcodes += "|RSRC|";)
				dataFileReq.WriteUInt8(OP_REQUESTSOURCES);
			}
			m_reqfile->SetLastAnsweredTimeTimeout();
			SetLastAskedForSources();
		}
		if (IsSupportingAICH()) {
			DEBUG_ONLY(sent_opcodes += "|AFHR|";)
			dataFileReq.WriteUInt8(OP_AICHFILEHASHREQ);
		}
		CPacket *packet = new CPacket(dataFileReq,
			OP_EMULEPROT,
			(SupportExtMultiPacket() ? OP_MULTIPACKET_EXT : OP_MULTIPACKET));
		theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
#ifdef __DEBUG__
		AddDebugLogLineN(logLocalClient,
			CFormat("Local Client: %s (%s) to %s") %
				(SupportExtMultiPacket() ? "OP_MULTIPACKET_EXT" : "OP_MULTIPACKET") %
				sent_opcodes % GetFullIP());
#endif
		SendPacket(packet, true);
	} else {
		if (GetExtendedRequestsVersion() > 0) {
			m_reqfile->WritePartStatus(&dataFileReq);
		}
		if (GetExtendedRequestsVersion() > 1) {
			m_reqfile->WriteCompleteSourcesCount(&dataFileReq);
		}
		CPacket *packet = new CPacket(dataFileReq, OP_EDONKEYPROT, OP_REQUESTFILENAME);
		theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
		AddDebugLogLineN(logLocalClient, "Local Client: OP_REQUESTFILENAME to " + GetFullIP());
		SendPacket(packet, true);

		// Sending the packet could have deleted the client, check m_reqfile
		if (m_reqfile && (m_reqfile->GetPartCount() > 1)) {
			CMemFile dataSetReqFileID(16);
			dataSetReqFileID.WriteHash(m_reqfile->GetFileHash());
			packet = new CPacket(dataSetReqFileID, OP_EDONKEYPROT, OP_SETREQFILEID);
			theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
			AddDebugLogLineN(logLocalClient, "Local Client: OP_SETREQFILEID to " + GetFullIP());
			SendPacket(packet, true);
		}

		if (IsEmuleClient()) {
			SetRemoteQueueFull(true);
			SetRemoteQueueRank(0);
		}

		// Sending the packet could have deleted the client, check m_reqfile
		if (m_reqfile && IsSourceRequestAllowed()) {
			m_reqfile->SetLastAnsweredTimeTimeout();

			CMemFile packetdata;

			if (SupportsSourceExchange2()) {
				packetdata.WriteUInt8(SourceExchange2RequestVersion(GetModCapabilities()));
				packetdata.WriteUInt16(0 /* Reserved */);
			}

			packetdata.WriteHash(m_reqfile->GetFileHash());

			packet = new CPacket(packetdata,
				OP_EMULEPROT,
				SupportsSourceExchange2() ? OP_REQUESTSOURCES2 : OP_REQUESTSOURCES);

			theStats::AddUpOverheadSourceExchange(packet->GetPacketSize());
			AddDebugLogLineN(logLocalClient, "Local Client: OP_REQUESTSOURCES to " + GetFullIP());
			SendPacket(packet, true, true);
			SetLastAskedForSources();
		}

		// Sending the packet could have deleted the client, check m_reqfile
		if (m_reqfile && IsSupportingAICH()) {
			packet = new CPacket(OP_AICHFILEHASHREQ, 16, OP_EMULEPROT);
			packet->Copy16ToDataBuffer((const char *)m_reqfile->GetFileHash().GetHash());
			theStats::AddUpOverheadOther(packet->GetPacketSize());
			AddDebugLogLineN(
				logLocalClient, "Local Client: OP_AICHFILEHASHREQ to " + GetFullIP());
			SendPacket(packet, true, true);
		}
	}
}

void CUpDownClient::ProcessFileInfo(const CMemFile *data, const CPartFile *file)
{
	if (file == NULL) {
		throw wxString("ERROR: Wrong file ID (ProcessFileInfo; file==NULL)");
	}
	if (m_reqfile == NULL) {
		throw wxString("ERROR: Wrong file ID (ProcessFileInfo; m_reqfile==NULL)");
	}
	if (file != m_reqfile) {
		throw wxString("ERROR: Wrong file ID (ProcessFileInfo; m_reqfile!=file)");
	}

	m_clientFilename = data->ReadString((GetUnicodeSupport() != utf8strNone));

	// The file status is not requested for files <= PARTSIZE, for compatibility with
	// eDonkeyHybrid: an OP_REQFILENAMEANSWER already means the remote client shares the file,
	// and so has it complete.
	if (m_reqfile->GetPartCount() == 1) {
		m_nPartCount = m_reqfile->GetPartCount();

		m_reqfile->UpdatePartsFrequency(this, false); // Decrement
		m_downPartStatus.setsize(m_nPartCount, 1);
		m_reqfile->UpdatePartsFrequency(this, true); // Increment

		m_bCompleteSource = true;

		UpdateDisplayedInfo();
		// even if the file is <= PARTSIZE, we _may_ need the hashset for that file (if the file size
		// == PARTSIZE)
		if (m_reqfile->IsHashSetNeeded()) {
			SendHashsetRequest();
		} else {
			SendStartupLoadReq();
		}
		m_reqfile->UpdatePartsInfo();
	}
}

void CUpDownClient::SendHashsetRequest()
{
	if (!m_socket) {
		wxFAIL;
		return;
	}
	CPacket *packet = new CPacket(OP_HASHSETREQUEST, 16, OP_EDONKEYPROT);
	packet->Copy16ToDataBuffer((const char *)m_reqfile->GetFileHash().GetHash());
	theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_HASHSETREQUEST to " + GetFullIP());
	SendPacket(packet, true, true);
	SetDownloadState(DS_REQHASHSET);
	m_fHashsetRequesting = 1;
	m_reqfile->HashsetRequested();
}

void CUpDownClient::ProcessFileStatus(bool bUdpPacket, const CMemFile *data, const CPartFile *file)
{
	wxString strReqFileNull("ERROR: Wrong file ID (ProcessFileStatus; m_reqfile==NULL)");

	if (!m_reqfile || file != m_reqfile) {
		if (!m_reqfile) {
			throw strReqFileNull;
		}
		throw wxString("ERROR: Wrong file ID (ProcessFileStatus; m_reqfile!=file)");
	}

	uint16 nED2KPartCount = data->ReadUInt16();

	m_reqfile->UpdatePartsFrequency(this, false); // Decrement
	m_downPartStatus.clear();

	bool bPartsNeeded = false;
	if (!nED2KPartCount) {
		m_nPartCount = m_reqfile->GetPartCount();
		m_downPartStatus.setsize(m_nPartCount, 1);
		// Not always true: a file waiting for its hashset has no gaps left to fetch.
		bPartsNeeded = HasPartWeNeed();
		m_bCompleteSource = true;
	} else {
		if (!m_reqfile) {
			throw strReqFileNull;
		}
		if (m_reqfile->GetED2KPartCount() != nED2KPartCount) {
			wxString strError;
			strError << "ProcessFileStatus - wrong part number recv=" << nED2KPartCount
				 << "  expected=" << m_reqfile->GetED2KPartCount() << " "
				 << m_reqfile->GetFileHash().Encode();
			m_nPartCount = 0;
			throw strError;
		}
		m_nPartCount = m_reqfile->GetPartCount();

		m_bCompleteSource = false;
		m_downPartStatus.setsize(m_nPartCount, 0);
		uint16 done = 0;

		try {
			while (done != m_nPartCount) {
				uint8 toread = data->ReadUInt8();

				for (uint8 i = 0; i < 8; i++) {
					bool status = ((toread >> i) & 1) ? 1 : 0;
					m_downPartStatus.set(done, status);

					if (status) {
						if (!m_reqfile->IsComplete(done)) {
							bPartsNeeded = true;
						}
					}
					done++;
					if (done == m_nPartCount) {
						break;
					}
				}
			}
		} catch (...) {
			// We want the counts to be updated, even if we fail to read everything
			m_reqfile->UpdatePartsFrequency(this, true); // Increment

			throw;
		}
	}

	m_reqfile->UpdatePartsFrequency(this, true); // Increment

	UpdateDisplayedInfo();

	// NOTE: This function is invoked from TCP and UDP socket!
	if (!bUdpPacket) {
		if (m_reqfile->IsHashSetNeeded()) {
			// Even with no part needed: a file whose data failed the file-hash check waits
			// for its hashset with the gap list complete.
			SendHashsetRequest();
		} else if (!bPartsNeeded) {
			SetDownloadState(DS_NONEEDEDPARTS);
		} else {
			SendStartupLoadReq();
		}
	} else {
		if (!bPartsNeeded) {
			SetDownloadState(DS_NONEEDEDPARTS);
		} else {
			SetDownloadState(DS_ONQUEUE);
		}
	}
	m_reqfile->UpdatePartsInfo();
}

bool CUpDownClient::AddRequestForAnotherFile(CPartFile *file, ESourceFrom from)
{
	const unsigned bit = from != SF_NONE ? SourceFromBit(from) : 0;
	if (m_A4AF_list.find(file) != m_A4AF_list.end()) {
		AdoptSourceOriginsFor(file, bit);
		return false;
	}
	A4AFStamp &stamp = m_A4AF_list[file];
	stamp.NeededParts = true;
	stamp.sourceFrom = from;
	stamp.sourceFromMask = bit;
	file->AddA4AFSource(this);
	return true;
}

bool CUpDownClient::DeleteFileRequest(CPartFile *file)
{
	return (m_A4AF_list.erase(file) > 0);
}

void CUpDownClient::DeleteAllFileRequests()
{
	m_A4AF_list.clear();
}

/* eMule 0.30c implementation, i give it a try (Creteil) BEGIN ... */
void CUpDownClient::SetDownloadState(uint8 byNewState)
{
	if (m_nDownloadState != byNewState) {
		if (m_reqfile) {
			m_reqfile->ClientStateChanged(m_nDownloadState, byNewState);

			if (byNewState == DS_DOWNLOADING) {
				m_reqfile->AddDownloadingSource(this);
			} else if (m_nDownloadState == DS_DOWNLOADING) {
				m_reqfile->RemoveDownloadingSource(this);
			}
		}
		if (byNewState == DS_DOWNLOADING) {
			m_displayDownloadRate.Reset();
			msReceivedPrev = GetTickCount64();
			theStats::AddDownloadingSource();
		} else if (m_nDownloadState == DS_DOWNLOADING) {
			theStats::RemoveDownloadingSource();
		}

		if (m_nDownloadState == DS_DOWNLOADING) {
			m_nDownloadState = byNewState;
			ClearDownloadBlockRequests();

			m_displayDownloadRate.Reset();
			kBpsDown = 0.0;
			bytesReceivedCycle = 0;
			msReceivedPrev = 0;
			if (byNewState == DS_NONE) {
				if (m_reqfile) {
					m_reqfile->UpdatePartsFrequency(this, false); // Decrement
				}
				m_downPartStatus.clear();
				m_nPartCount = 0;
			}
			// Old code disabled the per-socket download cap here on the transition out
			// of DS_DOWNLOADING. The cap is now a global budget in
			// CDownloadBandwidthThrottler shared across all sockets, so there is no
			// per-socket state to clear.
		}
		m_nDownloadState = byNewState;
		if (GetDownloadState() == DS_DOWNLOADING) {
			if (IsEmuleClient()) {
				SetRemoteQueueFull(false);
			}
			SetRemoteQueueRank(0); // eMule 0.30c set like this ...
		}
		UpdateDisplayedInfo(true);
	}
}
/* eMule 0.30c implementation, i give it a try (Creteil) END ... */

void CUpDownClient::ProcessHashSet(const uint8_t *packet, uint32 size)
{
	// md4cmp reads 16 bytes; the dispatcher does not check the size.
	if (size < 16) {
		throw wxString("Invalid OP_HASHSETANSWER packet size");
	}
	if ((!m_reqfile) || md4cmp(packet, m_reqfile->GetFileHash().GetHash())) {
		throw wxString("Wrong fileid sent (ProcessHashSet)");
	}
	if (!m_fHashsetRequesting) {
		throw wxString("Received unsolicited hashset, ignoring it.");
	}
	CMemFile data(packet, size);
	if (m_reqfile->LoadHashsetFromFile(&data, true)) {
		m_fHashsetRequesting = 0;
		m_reqfile->HashsetReceived();
	} else {
		m_reqfile->SetHashSetNeeded(true);
		throw wxString("Corrupted or invalid hashset received");
	}
	if (m_reqfile->GetStatus() == PS_COMPLETING) {
		// HashsetReceived() started the rehash; it asks the sources again when done.
		SetDownloadState(DS_ONQUEUE);
	} else if (HasPartWeNeed()) {
		SendStartupLoadReq();
	} else {
		// Asked for the hashset alone (see ProcessFileStatus()).
		SetDownloadState(DS_NONEEDEDPARTS);
	}
}

void CUpDownClient::SendBlockRequests()
{
	m_writeBufferBlocked = false;
	m_dwLastBlockReceived = ::GetTickCount64();

	if (!m_reqfile) {
		return;
	}

	// RTT/BDP-adaptive request-pipeline depth. The number of outstanding block requests needed
	// to keep a link busy is the bandwidth-delay product, rate * RTT: on a LAN that is a
	// fraction of a 180 KB block, so we stay shallow and avoid the burst/starve oscillation a
	// deep pipeline provokes against a fast local peer; on a high-latency link it is large, so
	// we go deep and hide the round-trip. Unlike a speed-only ladder this tells a fast LAN peer
	// from a fast WAN one. m_minRTT is the min-filtered request->first-byte round-trip (see
	// ProcessBlockPacket).
	//
	// The flat cap of 24 is deliberate: the WAN ceiling is the OS TCP socket-buffer autotune
	// limit (~4 MB by default), which pins throughput near 40 MB/s at 100 ms RTT however deep
	// the pipeline runs, and 24 blocks is already 4.3 MB of authorised in-flight data. A deeper
	// pipe buys no throughput, and 24 still sits inside eMule's own pending range.
	const float rttMs = (m_minRTT > 0) ? (float)m_minRTT : 1.0f;
	const float bdpBlocks = ((float)GetKBpsDown() * 1024.0f) * (rttMs / 1000.0f) / (float)EMBLOCKSIZE;
	// 2x overshoot plus margin: sizing the pipe to exactly the current BDP is self-limiting,
	// since the measured rate is itself capped by the current pipe and can never grow past a
	// low equilibrium. Over-provisioning lets the rate climb to the link's real ceiling, where
	// the depth settles at the BDP.
	size_t pendingCap = 2 * (size_t)bdpBlocks + STANDARD_BLOCKS_REQUEST;
	if (pendingCap < STANDARD_BLOCKS_REQUEST) {
		// The floor doubles as the slow-source guard: a trickle source, or one with
		// no RTT sample yet, has a near-zero BDP and is never handed a deep pipe.
		pendingCap = STANDARD_BLOCKS_REQUEST;
	} else if (pendingCap > 24) {
		pendingCap = 24; // OS-buffer ceiling (see above); still within eMule's pending range
	}

	// Smooth continuous refill: top the in-flight plus staged block count up to pendingCap by
	// the exact shortfall each call, never in bursts. Bursty refill emits requests in clusters
	// that overfill and then starve a fast peer's send queue. Requests still ride the wire 3 to
	// an OP_REQUESTPARTS packet.
	{
		const size_t inSystem = m_PendingBlocks_list.size() + m_DownloadBlocks_list.size();
		if (inSystem < pendingCap) {
			uint16 count = (uint16)(pendingCap - inSystem);
			std::vector<Requested_Block_Struct *> toadd;
			if (m_reqfile->GetNextRequestedBlock(this, toadd, count, &m_writeBufferBlocked)) {
				for (uint16 i = 0; i < count; i++) {
					m_DownloadBlocks_list.push_back(toadd[i]);
				}
			}
		}
	}

	while (m_PendingBlocks_list.size() < pendingCap && !m_DownloadBlocks_list.empty()) {
		Pending_Block_Struct *pblock = new Pending_Block_Struct;
		pblock->block = m_DownloadBlocks_list.front();
		pblock->zStream = NULL;
		pblock->totalUnzipped = 0;
		pblock->fZStreamError = 0;
		pblock->fRecovered = 0;
		pblock->fQueued = 0; // Block sits in our local queue, not yet asked over the wire.
		pblock->sentTime = 0;
		m_PendingBlocks_list.push_back(pblock);
		m_DownloadBlocks_list.pop_front();
	}

	if (m_PendingBlocks_list.empty()) {
		if (m_writeBufferBlocked) {
			// Keep the upload slot. The download tick retries after writes drain;
			// buffered disk data does not mean the source has no needed parts.
			return;
		}

		CUpDownClient *slower_client = NULL;

		bool nearCompletion =
			m_reqfile->GetPartCount() > 4 &&
			(m_reqfile->GetFileSize() > m_reqfile->GetCompletedSize()) &&
			((m_reqfile->GetFileSize() - m_reqfile->GetCompletedSize()) <= (4 * PARTSIZE));

		if (thePrefs::GetDropSlowSources() || (nearCompletion && thePrefs::GetEndgame())) {
			slower_client = m_reqfile->GetSlowerDownloadingClient(m_lastaverage, this);
		}

		if (slower_client == NULL) {
			slower_client = this;
		}

		if (!slower_client->GetSentCancelTransfer()) {
			CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
			slower_client->ClearDownloadBlockRequests();
			slower_client->SendPacket(packet, true, true);
			slower_client->SetSentCancelTransfer(1);
		}

		if (slower_client == this && nearCompletion) {
			// Requeue instead of parking at DS_NONEEDEDPARTS, which is reasked only after twice
			// the reask time: with the last few sources all parked the download froze at 99.9%.
			// Not gated on the Endgame preference, which covers only the takeover above -- this
			// neither cancels a source nor requests a block twice.
			slower_client->SetDownloadState(DS_ONQUEUE);
		} else {
			slower_client->SetDownloadState(DS_NONEEDEDPARTS);
		}

		if (slower_client != this) {
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_CANCELTRANSFER (faster source eager to transfer) to " +
					slower_client->GetFullIP());
			wxASSERT(m_DownloadBlocks_list.empty());
			wxASSERT(m_PendingBlocks_list.empty());
			uint16 count = (uint16)pendingCap;
			std::vector<Requested_Block_Struct *> toadd;
			if (m_reqfile->GetNextRequestedBlock(this, toadd, count, &m_writeBufferBlocked)) {
				for (int i = 0; i != count; i++) {
					Pending_Block_Struct *pblock = new Pending_Block_Struct;
					pblock->block = toadd[i];
					pblock->zStream = NULL;
					pblock->totalUnzipped = 0;
					pblock->fZStreamError = 0;
					pblock->fRecovered = 0;
					pblock->fQueued = 0;
					pblock->sentTime = 0;
					m_PendingBlocks_list.push_back(pblock);
				}
			} else {
				if (m_writeBufferBlocked) {
					return;
				}
				// It's possible the freed blocks were not available on our source.
				// Just drop ourselves gracefully instead of crashing.
				if (!GetSentCancelTransfer()) {
					CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
					theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
					ClearDownloadBlockRequests();
					SendPacket(packet, true, true);
					SetSentCancelTransfer(1);
				}
				AddDebugLogLineN(logLocalClient,
					"Local Client: OP_CANCELTRANSFER (freed blocks not available "
					"here) to " +
						GetFullIP());
				if (nearCompletion) {
					// Both requeue, as above: the slower source was cancelled for blocks
					// this one cannot take, and still holds needed ones.
					SetDownloadState(DS_ONQUEUE);
					slower_client->SetDownloadState(DS_ONQUEUE);
				} else {
					SetDownloadState(DS_NONEEDEDPARTS);
				}
				return;
			}
		} else {
			AddDebugLogLineN(logLocalClient,
				"Local Client: OP_CANCELTRANSFER (no free blocks) to " + GetFullIP());
			// #warning Kry - Would be nice to swap A4AF here.
			return;
		}
	}

	// Collect up to 3 pending blocks not yet written to a REQUESTPARTS packet (fQueued == 0).
	// OP_REQUESTPARTS / OP_REQUESTPARTS_I64 carry exactly 3 <start,end> pairs on the wire
	// (ProcessRequestPartsPacket in UploadClient.cpp unconditionally reads 3), so asking for
	// more in one packet corrupts the wire format and the sender ignores us; pad with zero-
	// pairs instead.
	//
	// More than 3 blocks in flight means one 3-block packet per call, with the caller's re-
	// invocation loop (after each OP_SENDINGPART, OP_ACCEPTUPLOADREQ, ...) issuing further
	// packets until m_PendingBlocks_list is fully queued.
	std::vector<Pending_Block_Struct *> toRequest;
	bool bHasLongBlocks = false;
	const size_t perPacketLimit = STANDARD_BLOCKS_REQUEST;
	toRequest.reserve(perPacketLimit);

	for (std::list<Pending_Block_Struct *>::iterator it = m_PendingBlocks_list.begin();
		it != m_PendingBlocks_list.end() && toRequest.size() < perPacketLimit;
		++it) {
		Pending_Block_Struct *pending = *it;
		if (pending->fQueued) {
			continue; // Already asked for over the wire; sender owes us bytes.
		}

		wxASSERT(pending->block->StartOffset <= pending->block->EndOffset);
		if (pending->block->StartOffset > 0xFFFFFFFF || pending->block->EndOffset > 0xFFFFFFFF) {
			bHasLongBlocks = true;
			if (!SupportsLargeFiles()) {
				// Requesting a large block from a client that doesn't support large files?
				if (!GetSentCancelTransfer()) {
					CPacket *cancel_packet =
						new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
					theStats::AddUpOverheadFileRequest(cancel_packet->GetPacketSize());
					AddDebugLogLineN(logLocalClient,
						"Local Client: OP_CANCELTRANSFER to " + GetFullIP());
					SendPacket(cancel_packet, true, true);
					SetSentCancelTransfer(1);
				}
				SetDownloadState(DS_ERROR);
				return;
			}
		}
		toRequest.push_back(pending);
	}

	if (toRequest.empty()) {
		// Every pending block is already in flight.  Nothing to send;
		// SendBlockRequests will be re-invoked as those blocks complete.
		return;
	}

	CPacket *packet = NULL;

	// Always 3 blocks on the wire; pad missing entries with zero <start,end> pairs. The upload-
	// side parser silently skips entries with end <= start, so the padding is inert.
	const size_t kWireBlocks = STANDARD_BLOCKS_REQUEST;
	const size_t offsetSize = bHasLongBlocks ? 8 : 4;
	CMemFile data(16 + kWireBlocks * offsetSize * 2);
	data.WriteHash(m_reqfile->GetFileHash());

	for (size_t i = 0; i < kWireBlocks; ++i) {
		uint64 start = 0;
		if (i < toRequest.size()) {
			Pending_Block_Struct *pending = toRequest[i];
			pending->fZStreamError = 0;
			pending->fRecovered = 0;
			pending->fQueued = 1;
			pending->sentTime = ::GetTickCount64();
			start = pending->block->StartOffset;
		}
		if (bHasLongBlocks) {
			data.WriteUInt64(start);
		} else {
			data.WriteUInt32((uint32)start);
		}
	}
	for (size_t i = 0; i < kWireBlocks; ++i) {
		uint64 end = 0;
		if (i < toRequest.size()) {
			end = toRequest[i]->block->EndOffset + 1;
		}
		if (bHasLongBlocks) {
			data.WriteUInt64(end);
		} else {
			data.WriteUInt32((uint32)end);
		}
	}
	packet = new CPacket(data,
		(bHasLongBlocks ? OP_EMULEPROT : OP_EDONKEYPROT),
		(bHasLongBlocks ? (uint8)OP_REQUESTPARTS_I64 : (uint8)OP_REQUESTPARTS));
	AddDebugLogLineN(logLocalClient,
		CFormat("Local Client: %s(%u of %u pending) to %s") %
			(bHasLongBlocks ? "OP_REQUESTPARTS_I64" : "OP_REQUESTPARTS") %
			(unsigned)toRequest.size() % (unsigned)m_PendingBlocks_list.size() % GetFullIP());

	if (packet) {
		theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
		SendPacket(packet, true, true);
	}
}

/*
 * Barry - Originally this only wrote to disk when a full 180k block had been received from a
 * client, and only asked for data in 180k blocks, so on average 90k was lost for every connection
 * to a client data source. To reduce that, packets are now written to a buffer and flushed to disk
 * regularly regardless of size downloaded, compressed packets included. Data is also requested only
 * where gaps are, not in 180k blocks: a request still never exceeds 180k, but may be smaller to fill
 * a gap.
 */

void CUpDownClient::ProcessBlockPacket(const uint8_t *packet, uint32 size, bool packed, bool largeblocks)
{
	// Ignore if no data required
	if (!(GetDownloadState() == DS_DOWNLOADING || GetDownloadState() == DS_NONEEDEDPARTS)) {
		return;
	}

	// This vars are defined here to be able to use them on the catch
	int header_size = 16;
	uint64 nStartPos = 0;
	uint64 nEndPos = 0;
	uint32 nBlockSize = 0;
	uint32 lenUnzipped = 0;

	m_dwLastBlockReceived = ::GetTickCount64();

	try {

		const CMemFile data(packet, size);

		if ((!m_reqfile) || data.ReadHash() != m_reqfile->GetFileHash()) {
			throw wxString("Wrong fileid sent (ProcessBlockPacket)");
		}

		// Validate the file hash first: a complete wrong hash must still disconnect
		// the peer even when the remaining fixed header is truncated.
		// Fixed header: file hash (16), start position (4, or 8 with largeblocks), then
		// the compressed block size (4) or the end position (4, or 8 with largeblocks).
		const uint32 offsetFieldSize = largeblocks ? 8 : 4;
		const uint32 minBlockHeaderSize = 16 + offsetFieldSize + (packed ? 4 : offsetFieldSize);
		if (size < minBlockHeaderSize) {
			AddDebugLogLineC(logRemoteClient,
				CFormat("Error reading data packet: block header too short: "
					"RS: %i, need at least %i") %
					static_cast<int>(size) % static_cast<int>(minBlockHeaderSize));
			return;
		}

		if (largeblocks) {
			nStartPos = data.ReadUInt64();
			header_size += 8;
		} else {
			nStartPos = data.ReadUInt32();
			header_size += 4;
		}

		if (packed) {
			nBlockSize = data.ReadUInt32();
			header_size += 4;
			nEndPos = nStartPos + (size - header_size);
		} else {
			if (largeblocks) {
				nEndPos = data.ReadUInt64();
				header_size += 8;
			} else {
				nEndPos = data.ReadUInt32();
				header_size += 4;
			}
		}

		// Check that packet size matches the declared data size + header size
		if (nEndPos == nStartPos || size != ((nEndPos - nStartPos) + header_size)) {
			throw wxString("Corrupted or invalid DataBlock received (ProcessBlockPacket)");
		}
		theStats::AddDownloadFromSoft(GetClientSoft(), size - header_size);
#ifdef AMULE_SESSION_TRAFFIC_STATS
		theStats::AddSessionTrafficDownload(IsLowIdToLowIdSession(),
			IsNatTraversalSession(),
			IsIPv6Session(),
			size - header_size);
#endif
		bytesReceivedCycle += size - header_size;
		m_displayDownloadRate.Add(size - header_size, GetTickCount64());

		credits->AddDownloaded(size - header_size, GetUserAddress(), theApp->CryptoAvailable());

		// Move end back one, should be inclusive
		nEndPos--;

		std::list<Pending_Block_Struct *>::iterator it = m_PendingBlocks_list.begin();
		for (; it != m_PendingBlocks_list.end(); ++it) {
			Pending_Block_Struct *cur_block = *it;

			if ((cur_block->block->StartOffset <= nStartPos) &&
				(cur_block->block->EndOffset >= nStartPos)) {

				if (cur_block->block->StartOffset == nStartPos) {
					m_last_block_start = ::GetTickCount64();
					// RTT sample: the matched request->first-byte round-trip
					// for this block. Min-filtered so pipeline queuing delay
					// never inflates the estimate; sizes the request pipeline.
					if (cur_block->sentTime != 0) {
						uint64 sample = m_last_block_start - cur_block->sentTime;
						if (m_minRTT == 0 || sample < m_minRTT) {
							m_minRTT = sample;
						}
						cur_block->sentTime = 0;
					}
				}

				if (cur_block->fZStreamError) {
					AddDebugLogLineN(logZLib,
						CFormat("Ignoring %u bytes of block %u-%u because of "
							"erroneous zstream state for file: %s") %
							(size - header_size) % nStartPos % nEndPos %
							m_reqfile->GetFileName());
					m_reqfile->RemoveBlockFromList(
						cur_block->block->StartOffset, cur_block->block->EndOffset);
					return;
				}

				// Remember this start pos, used to draw part downloading in list
				m_lastDownloadingPart = nStartPos / PARTSIZE;

				// Occasionally packets are duplicated, no point writing it twice
				// This will be 0 in these cases, or the length written otherwise
				uint32 lenWritten = 0;
				const bool wasDownloading = GetDownloadState() == DS_DOWNLOADING;

				if (!packed) {
					// security sanitize check
					if (nEndPos > cur_block->block->EndOffset) {
						AddDebugLogLineN(logRemoteClient,
							CFormat("Received Blockpacket exceeds requested "
								"boundaries (requested end: %u, Part: %u, "
								"received end: %u, Part: %u), file: %s "
								"remote IP: %s") %
								cur_block->block->EndOffset %
								(uint32)(cur_block->block->EndOffset /
									 PARTSIZE) %
								nEndPos % (uint32)(nEndPos / PARTSIZE) %
								m_reqfile->GetFileName() %
								Uint32toStringIP(GetIP()));
						m_reqfile->RemoveBlockFromList(cur_block->block->StartOffset,
							cur_block->block->EndOffset);
						return;
					}
					// Write to disk (will be buffered in part file class)
					lenWritten = m_reqfile->WriteToBuffer(size - header_size,
						(uint8_t *)(packet + header_size),
						nStartPos,
						nEndPos,
						cur_block->block,
						this);
				} else {
					wxASSERT((long int)size > 0);
					// Create space to store unzipped data. The size is only an
					// initial guess and is resized in unzip() if not big
					// enough.
					lenUnzipped = (size * 2);
					// Don't get too big
					if (lenUnzipped > (BLOCKSIZE + 300)) {
						lenUnzipped = (BLOCKSIZE + 300);
					}
					uint8_t *unzipped = new uint8_t[lenUnzipped];

					int result = unzip(cur_block,
						(uint8_t *)(packet + header_size),
						(size - header_size),
						&unzipped,
						&lenUnzipped);

					// no block can be uncompressed to >2GB, 'lenUnzipped' is obviously
					// erroneous.
					if (result == Z_OK && ((int)lenUnzipped >= 0)) {

						if (lenUnzipped > 0) {
							wxASSERT((int)lenUnzipped > 0);

							// Use the current start and end positions for the
							// uncompressed data
							nStartPos = cur_block->block->StartOffset +
								    cur_block->totalUnzipped - lenUnzipped;
							nEndPos = cur_block->block->StartOffset +
								  cur_block->totalUnzipped - 1;

							if (nStartPos > cur_block->block->EndOffset ||
								nEndPos > cur_block->block->EndOffset) {
								AddDebugLogLineN(logZLib,
									CFormat("Corrupted compressed packet "
										"for '%s' received (error "
										"666)") %
										m_reqfile->GetFileName());
								m_reqfile->RemoveBlockFromList(
									cur_block->block->StartOffset,
									cur_block->block->EndOffset);
							} else {
								lenWritten = m_reqfile->WriteToBuffer(
									size - header_size,
									unzipped,
									nStartPos,
									nEndPos,
									cur_block->block,
									this);
							}
						}
					} else {
						wxString strZipError;
						if (cur_block->zStream && cur_block->zStream->msg) {
							strZipError =
								" - " +
								wxString::FromAscii(cur_block->zStream->msg);
						}

						AddDebugLogLineN(logZLib,
							CFormat("Corrupted compressed packet for '%s' "
								"received (error %i): %s") %
								m_reqfile->GetFileName() % result %
								strZipError);

						m_reqfile->RemoveBlockFromList(cur_block->block->StartOffset,
							cur_block->block->EndOffset);

						// After a zstream error there is no chance of
						// recovering from it, nor of using the current
						// zstream, which is in an error state, any longer.
						if (cur_block->zStream) {
							inflateEnd(cur_block->zStream);
							delete cur_block->zStream;
							cur_block->zStream = NULL;
						}

						// No need to disconnect the sending client: the
						// next zstream (a series of 10K blocks building a
						// 180K block) may be valid again, so just ignore
						// the rest of this one.
						cur_block->fZStreamError = 1;
						cur_block->totalUnzipped = 0; // bluecow's fix
					}
					delete[] unzipped;
				}
				// WriteToBuffer can pause the file for disk space, which takes this
				// client out of DS_DOWNLOADING and frees cur_block and the list.
				if (wasDownloading && GetDownloadState() != DS_DOWNLOADING) {
					return;
				}
				if (lenWritten > 0) {
					m_nTransferredDown += lenWritten;

					if (nEndPos == cur_block->block->EndOffset) {

						// Save last average speed based on data and time.
						// This should do bytes/sec.
						uint64 average_time =
							(::GetTickCount64() - m_last_block_start);

						// Avoid divide by 0.
						if (average_time == 0) {
							average_time++;
						}

						m_lastaverage = ((cur_block->block->EndOffset -
									 cur_block->block->StartOffset) *
									1000) /
								average_time;

						m_reqfile->RemoveBlockFromList(cur_block->block->StartOffset,
							cur_block->block->EndOffset);
						delete cur_block->block;
						// Not always allocated
						if (cur_block->zStream) {
							inflateEnd(cur_block->zStream);
							delete cur_block->zStream;
						}
						delete cur_block;
						m_PendingBlocks_list.erase(it);

						SendBlockRequests();
					}
				}
				return;
			}
		}
	} catch (const CEOFException &e) {
		wxString error = wxString("Error reading ");
		if (packed)
			error += CFormat("packed (LU: %i) largeblocks ") % lenUnzipped;
		error += CFormat("data packet: RS: %i HS: %i SP: %i EP: %i BS: %i -> ") % size % header_size %
			 nStartPos % nEndPos % nBlockSize;
		AddDebugLogLineC(logRemoteClient, error + e.what());
		return;
	}
}

int CUpDownClient::unzip(Pending_Block_Struct *block,
	uint8_t *zipped,
	uint32 lenZipped,
	uint8_t **unzipped,
	uint32 *lenUnzipped,
	int iRecursion)
{
	int err = Z_DATA_ERROR;

	z_stream *zS = block->zStream;

	// Is this the first time this block has been unzipped
	if (zS == NULL) {
		block->zStream = new z_stream;
		zS = block->zStream;

		zS->zalloc = (alloc_func)0;
		zS->zfree = (free_func)0;
		zS->opaque = (voidpf)0;

		// Set output data streams, do this here to avoid overwriting on recursive calls
		zS->next_out = (*unzipped);
		zS->avail_out = (*lenUnzipped);

		err = inflateInit(zS);
		if (err != Z_OK) {
			return err;
		}
	}

	zS->next_in = zipped;
	zS->avail_in = lenZipped;

	// Only set the output if not being called recursively
	if (iRecursion == 0) {
		zS->next_out = (*unzipped);
		zS->avail_out = (*lenUnzipped);
	}

	err = inflate(zS, Z_SYNC_FLUSH);

	// Is zip finished reading all currently available input and writing
	// all generated output
	if (err == Z_STREAM_END) {
		err = inflateEnd(zS);
		if (err != Z_OK) {
			return err;
		}

		// Got a good result, set the size to the amount unzipped in this call
		//  (including all recursive calls)
		(*lenUnzipped) = (zS->total_out - block->totalUnzipped);
		block->totalUnzipped = zS->total_out;
	} else if ((err == Z_OK) && (zS->avail_out == 0) && (zS->avail_in != 0)) {
		// Output array was not big enough. Grow it, but never past what is left of the
		// requested block: a 2 MB packet can inflate to gigabytes. The extra byte lets zlib
		// reach the stream trailer; the caller rejects any output past the block.
		const uint64 blockSize = block->block->EndOffset - block->block->StartOffset + 1;
		const uint64 room =
			(blockSize > block->totalUnzipped ? blockSize - block->totalUnzipped : 0) + 1;
		if ((*lenUnzipped) >= room) {
			AddDebugLogLineN(logZLib,
				CFormat("Compressed packet inflates past its requested block in file '%s'") %
					(m_reqfile ? m_reqfile->GetFileName() : CPath("?")));
			err = Z_BUF_ERROR;
		} else {
			uint32 newLength = (*lenUnzipped) * 2;
			if (newLength == 0) {
				newLength = lenZipped * 2;
			}
			if (newLength == 0 || newLength > room) {
				newLength = static_cast<uint32>(room);
			}
			// Copy any data that was successfully unzipped to new array
			uint8_t *temp = new uint8_t[newLength];
			wxASSERT(zS->total_out - block->totalUnzipped <= newLength);
			memcpy(temp, (*unzipped), (zS->total_out - block->totalUnzipped));
			delete[] (*unzipped);
			(*unzipped) = temp;
			(*lenUnzipped) = newLength;

			// Position stream output to correct place in new array
			zS->next_out = (*unzipped) + (zS->total_out - block->totalUnzipped);
			zS->avail_out = (*lenUnzipped) - (zS->total_out - block->totalUnzipped);

			err = unzip(block, zS->next_in, zS->avail_in, unzipped, lenUnzipped, iRecursion + 1);
		}
	} else if ((err == Z_OK) && (zS->avail_in == 0)) {
		// All available input has been processed, everything ok. Set the size to the amount
		// unzipped in this call, including all recursive calls.
		(*lenUnzipped) = (zS->total_out - block->totalUnzipped);
		block->totalUnzipped = zS->total_out;
	} else {
		// Should not get here unless input data is corrupt
		wxString strZipError;

		if (zS->msg) {
			strZipError = CFormat(" %d '%s'") % err % wxString::FromAscii(zS->msg);
		} else if (err != Z_OK) {
			strZipError = CFormat(" %d") % err;
		}

		AddDebugLogLineN(logZLib,
			CFormat("Unexpected zip error %s in file '%s'") % strZipError %
				(m_reqfile ? m_reqfile->GetFileName() : CPath("?")));
	}

	if (err != Z_OK) {
		(*lenUnzipped) = 0;
	}

	return err;
}

// Updated only when data was received: (data received) / (time since last
// reception), lightly filtered over a 10 s average.

float CUpDownClient::CalculateKBpsDown()
{
	const float tAverage = 10.0;
	uint64 msCur = GetTickCount64();

	if (bytesReceivedCycle) {
		float dt = (msCur - msReceivedPrev) / 1000.0; // time since last reception
		if (dt < 0.01) {                              // (safeguard against divide-by-zero)
			dt = 0.01f;                           //  diff should be 100ms actually
		}
		float kBpsDownCur = bytesReceivedCycle / 1024.0 / dt;
		if (dt >= tAverage) {
			kBpsDown = kBpsDownCur;
		} else {
			kBpsDown = (kBpsDown * (tAverage - dt) + kBpsDownCur * dt) / tAverage;
		}
		bytesReceivedCycle = 0;
		msReceivedPrev = msCur;
	}

	m_displayDownloadRate.CalculateRate(msCur);
	UpdateDisplayedInfo();
	if (msCur - m_dwLastBlockReceived > DOWNLOADTIMEOUT) {
		if (!GetSentCancelTransfer()) {
			CPacket *packet = new CPacket(OP_CANCELTRANSFER, 0, OP_EDONKEYPROT);
			theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
			AddDebugLogLineN(logLocalClient, "Local Client: OP_CANCELTRANSFER to " + GetFullIP());
			SendPacket(packet, true, true);
			SetSentCancelTransfer(1);
		}
		SetDownloadState(DS_ONQUEUE);
	}

	return kBpsDown;
}

uint16 CUpDownClient::GetAvailablePartCount() const
{
	uint16 result = 0;
	for (int i = 0; i != m_nPartCount; i++) {
		if (IsPartAvailable(i))
			result++;
	}
	return result;
}

void CUpDownClient::SetRemoteQueueRank(uint16 nr)
{
	m_nOldRemoteQueueRank = m_nRemoteQueueRank;
	m_nRemoteQueueRank = nr;
	UpdateDisplayedInfo();
}

void CUpDownClient::UDPReaskACK(uint16 nNewQR)
{
	m_reask = PeerAddressing::OnReaskAnswer(m_reask).state;
	SetRemoteQueueRank(nNewQR);
	m_dwLastAskedTime = ::GetTickCount64();
}

bool CUpDownClient::UDPReaskQueueFull()
{
	const PeerAddressing::ReaskStep step = PeerAddressing::OnReaskQueueFull(m_reask, IsRemoteQueueFull());
	m_reask = step.state;
	if (step.answer) {
		SetRemoteQueueFull(true);
		UDPReaskACK(0);
	}
	return step.answer;
}

void CUpDownClient::UDPReaskFNF()
{
	m_reask = PeerAddressing::OnReaskAnswer(m_reask).state;

	// avoid premature deletion of 'this' client
	if (GetDownloadState() != DS_DOWNLOADING) {
		if (m_reqfile) {
			m_reqfile->AddDeadSource(this);
		}

		theApp->downloadqueue->RemoveSource(this);
		if (!m_socket) {
			if (Disconnected("UDPReaskFNF m_socket=NULL")) {
				Safe_Delete();
			}
		}
	} else {
		AddDebugLogLineN(logRemoteClient,
			"UDP ANSWER FNF : " + GetUserName() +
				" - did not remove client because of current download state");
	}
}

void CUpDownClient::UDPReaskForDownload()
{

	wxASSERT(m_reqfile);

	if (!m_reqfile || m_reask.pending) {
		return;
	}

	// #warning We should implement the quality tests for udp reliability

	if (thePrefs::GetEffectiveUDPPort() == 0) {
		return;
	}

	PeerAddressing::UdpReaskFacts facts;
	facts.canReaskDirect = m_nUDPPort != 0 && !IsConnected();
	facts.connect = GetConnectAddress();
	facts.alias = GetHelloIPv6Alias();
	facts.lowId = HasLowID();
#ifdef ENABLE_IPV6
	facts.haveLocalIPv6 = SelectedLocalIPv6().has_value();
#endif
	facts.preferIPv4 = m_reask.preferIPv4;
	facts.firewalled = theApp->IsFirewalled();
	facts.advertised = GetSocketAdvertisedIPv6();
	facts.ownIPv4 = CNetworkAddress::FromIPv4NetworkOrderOrAbsent(theApp->GetPublicIP(true));
	facts.hello = m_helloOwn;
	facts.hasBuddy = HasLowID() && GetBuddyIP() && GetBuddyPort() && HasValidBuddyID();
	facts.udpOpen = SupportsDirectUDPCallback() && GetKadPort() == GetUDPPort();
	facts.ourUdpOpen = !theApp->IsFirewalledKadUDP();
	const PeerAddressing::UdpReaskPlan reask = PeerAddressing::PlanUdpReask(facts);

	if (reask.route == PeerAddressing::EReaskRoute::Direct) {
		// don't use udp to ask for sources
		if (IsSourceRequestAllowed()) {
			return;
		}
		if (!MaySendPacedRequest()) {
			// Reask once it fits the request budget, with the TCP ask still UDP_REASK_LEAD later.
			m_dwLastAskedTime = PacedLastAskedTime(::GetTickCount64(),
				m_lastPacedRequest + UDP_REASK_LEAD,
				thePrefs::GetSourceReaskTime());
			return;
		}

		CMemFile data(128);
		data.WriteHash(m_reqfile->GetFileHash());

		if (GetUDPVersion() > 3) {
			if (m_reqfile->IsPartFile()) {
				static_cast<CPartFile *>(m_reqfile)->WritePartStatus(&data);
			} else {
				data.WriteUInt16(0);
			}
		}

		if (GetUDPVersion() > 2) {
			data.WriteUInt16(m_reqfile->m_nCompleteSourcesCount);
		}

		// "Require obfuscation" means it for both families: a reask that cannot be keyed is refused
		// here, not sent plain, and the source falls back to TCP.
		const CNetworkAddress &target = reask.target;
		CPacket *response = new CPacket(data, OP_EMULEPROT, OP_REASKFILEPING);
		AddDebugLogLineN(logClientUDP,
			"Client UDP socket: send OP_REASKFILEPING to " +
				AddressWithPort(target.ToWxString(), GetUDPPort()));
		const uint32 responseSize = response->GetPacketSize();
		const bool queued = theApp->clientudp->TrySendClientPacket(response,
			target,
			GetUDPPort(),
			WantsStreamObfuscation() ? GetUserHash().GetHash() : nullptr,
			thePrefs::IsClientCryptLayerRequired());
		// Also when refused, so it is not rebuilt every tick until the TCP ask clears it.
		m_reask = PeerAddressing::AfterReask(m_reask, reask);
		if (queued) {
			RecordPacedRequest();
			theStats::AddUpOverheadFileRequest(responseSize);
		}
	} else if (reask.route == PeerAddressing::EReaskRoute::Skip) {
		// The TCP ask follows, and its hello renews our address.
		AddDebugLogLineN(logClientUDP,
			"Client UDP socket: no reask to " + GetFullIP() +
				": our address changed since the last hello, the TCP ask follows");
		m_reask = PeerAddressing::AfterReask(m_reask, reask);
	} else if (reask.route == PeerAddressing::EReaskRoute::Buddy) {
		m_reask = PeerAddressing::AfterReask(m_reask, reask);

		CMemFile data(128);

		data.WriteHash(CMD4Hash(GetBuddyID()));
		data.WriteHash(m_reqfile->GetFileHash());

		if (GetUDPVersion() > 3) {
			if (m_reqfile->IsPartFile()) {
				static_cast<CPartFile *>(m_reqfile)->WritePartStatus(&data);
			} else {
				data.WriteUInt16(0);
			}
		}

		if (GetUDPVersion() > 2) {
			data.WriteUInt16(m_reqfile->m_nCompleteSourcesCount);
		}

		CPacket *response = new CPacket(data, OP_EMULEPROT, OP_REASKCALLBACKUDP);
		AddDebugLogLineN(logClientUDP, "Client UDP socket: send OP_REASKCALLBACKUDP");
		theStats::AddUpOverheadFileRequest(response->GetPacketSize());
		theApp->clientudp->SendPacket(response, GetBuddyIP(), GetBuddyPort(), false, NULL, true, 0);
	}
}

uint16 CUpDownClient::GetNextRequestedPart() const
{
	uint16 part = 0xffff;

	std::list<Pending_Block_Struct *>::const_iterator it = m_PendingBlocks_list.begin();
	for (; it != m_PendingBlocks_list.end(); ++it) {
		part = (*it)->block->StartOffset / PARTSIZE;
		if (part != m_lastDownloadingPart) {
			break;
		}
	}

	return part;
}

void CUpDownClient::UpdateDisplayedInfo(bool force)
{
	uint64 curTick = ::GetTickCount64();
	if (force || curTick - m_lastRefreshedDLDisplay > MINWAIT_BEFORE_DLDISPLAY_WINDOWUPDATE) {
		bool update = m_reqfile && m_reqfile->ShowSources();

		if (!update) {
			A4AFList::iterator it = m_A4AF_list.begin();
			for (; it != m_A4AF_list.end(); ++it) {
				if (it->first->ShowSources()) {
					update = true;
					break;
				}
			}
		}

		if (update) {
			SourceItemType type;
			switch (GetDownloadState()) {
			case DS_DOWNLOADING:
			case DS_ONQUEUE:
				// We will send A4AF, which will be checked.
				type = A4AF_SOURCE;
				break;
			default:
				type = UNAVAILABLE_SOURCE;
				break;
			}

			Notify_SourceCtrlUpdateSource(ECID(), type);
		}

		// Shared files view
		if (m_uploadingfile && m_uploadingfile->ShowPeers()) {
			Notify_SharedCtrlRefreshClient(ECID(), AVAILABLE_SOURCE);
		}

		m_lastRefreshedDLDisplay = curTick;
	}
}

uint8 CUpDownClient::GetObfuscationStatus() const
{
	uint8 ret = OBST_UNDEFINED;
	if (thePrefs::IsClientCryptLayerSupported()) {
		if (SupportsCryptLayer()) {
			if ((RequestsCryptLayer() || thePrefs::IsClientCryptLayerRequested()) &&
				HasObfuscatedConnectionBeenEstablished()) {
				ret = OBST_ENABLED;
			} else {
				ret = OBST_SUPPORTED;
			}
		} else {
			ret = OBST_NOT_SUPPORTED;
		}
	} else {
		ret = OBST_DISABLED;
	}
	return ret;
}

// IgnoreNoNeeded      switch to files this source has no needed parts of, if no better file is found
// ignoreSuspensions   ignore the time limit for A4AF jumping
// bRemoveCompletely   do not re-add the file the source is swapped from to the A4AF lists (needed
//                     when deleting or stopping a file)
// toFile              try to swap to this partfile only

bool CUpDownClient::SwapToAnotherFile(
	bool bIgnoreNoNeeded, bool ignoreSuspensions, bool bRemoveCompletely, CPartFile *toFile)
{
	if (m_reqfile == NULL) {
		return false;
	}

	// It would be stupid to swap away a downloading source
	if (GetDownloadState() == DS_DOWNLOADING) {
		return false;
	}

	A4AFList::iterator target = m_A4AF_list.end();

	if (toFile != NULL) {
		A4AFList::iterator it = m_A4AF_list.find(toFile);
		if (it != m_A4AF_list.end()) {

			// We force ignoring of timestamps
			if (IsValidSwapTarget(it, bIgnoreNoNeeded, true)) {
				target = it;
			}
		}
	} else {
		// We want highest priority possible, but need to start with
		// a value less than any other priority
		char priority = -1;

		A4AFList::iterator it = m_A4AF_list.begin();
		for (; it != m_A4AF_list.end(); ++it) {
			if (IsValidSwapTarget(it, bIgnoreNoNeeded, ignoreSuspensions)) {
				char cur_priority = it->first->GetDownPriority();

				// We would prefer to get files with needed parts, thus rate them higher.
				// However, this really only matters if bIgnoreNoNeeded is true.
				if (it->second.NeededParts)
					cur_priority += 10;

				if (cur_priority > priority) {
					priority = cur_priority;

					target = it;

					// Break on the first High-priority file with needed parts
					if (priority == PR_HIGH + 10) {
						break;
					}
				}
			}
		}
	}

	if (target != m_A4AF_list.end()) {

		// Sanity check, if reqfile doesn't own the source, then something
		// is wrong and the swap cannot proceed.
		if (m_reqfile->DelSource(this)) {
			CPartFile *SwapTo = target->first;

			// remove this client from the A4AF list of our new m_reqfile
			if (SwapTo->RemoveA4AFSource(this)) {
				Notify_SourceCtrlRemoveSource(ECID(), SwapTo);
			}

			m_reqfile->RemoveDownloadingSource(this);

			// Do we want to remove it completely? Say if the old file is getting deleted
			if (!bRemoveCompletely) {
				m_reqfile->AddA4AFSource(this);

				A4AFStamp &left = m_A4AF_list[m_reqfile];
				left.NeededParts = (GetDownloadState() != DS_NONEEDEDPARTS);

				// Avoid swapping to this file for a while
				left.timestamp = ::GetTickCount64();
				left.sourceFrom = m_nSourceFrom;
				left.sourceFromMask = m_sourceFromMask;

				Notify_SourceCtrlAddSource(m_reqfile,
					CCLIENTREF(this,
						"CUpDownClient::SwapToAnotherFile Notify_SourceCtrlAddSource "
						"1"),
					A4AF_SOURCE);
			} else {
				Notify_SourceCtrlRemoveSource(ECID(), m_reqfile);
			}

			SetDownloadState(DS_NONE);
			ResetFileStatusInfo();

			m_nRemoteQueueRank = 0;
			m_nOldRemoteQueueRank = 0;

			m_reqfile->UpdatePartsInfo();

			SetRequestFile(SwapTo);

			// Between DelSource() and AddSource(), so the statistics count each file's origin.
			const SSourceOrigin origin = OriginAfterSwap({ m_nSourceFrom, m_sourceFromMask },
				{ target->second.sourceFrom, target->second.sourceFromMask });
			m_nSourceFrom = origin.from;
			m_sourceFromMask = origin.mask;

			SwapTo->AddSource(this);

			Notify_SourceCtrlAddSource(SwapTo,
				CCLIENTREF(this,
					"CUpDownClient::SwapToAnotherFile Notify_SourceCtrlAddSource 2"),
				UNAVAILABLE_SOURCE);

			// Remove the new reqfile from the list of other files
			m_A4AF_list.erase(target);

			return true;
		}
	}

	return false;
}

bool CUpDownClient::IsValidSwapTarget(A4AFList::iterator it, bool ignorenoneeded, bool ignoresuspended)
{
	wxASSERT(it != m_A4AF_list.end() && it->first);

	// Check if this file has been suspended
	if (!ignoresuspended) {
		if (::GetTickCount64() - it->second.timestamp >= PURGESOURCESWAPSTOP) {
			// The wait-time has been exceeded and the file is now a valid target
			it->second.timestamp = 0;
		} else {
			// The file was still suspended and we are not ignoring suspensions
			return false;
		}
	}

	// Check if the client has needed parts
	if (!ignorenoneeded) {
		if (!it->second.NeededParts) {
			return false;
		}
	}

	CPartFile *cur_file = it->first;
	if ((cur_file != m_reqfile && !cur_file->IsStopped()) &&
		(cur_file->GetStatus() == PS_READY || cur_file->GetStatus() == PS_EMPTY) &&
		(cur_file->IsPartFile())) {
		return true;
	} else {
		return false;
	}
}

void CUpDownClient::SetRequestFile(CPartFile *reqfile)
{
	if (m_reqfile != reqfile) {
		// Decrement the source-count of the old request-file
		if (m_reqfile) {
			m_reqfile->ClientStateChanged(GetDownloadState(), -1);
			m_reqfile->UpdatePartsFrequency(this, false);
		}

		m_nPartCount = 0;
		m_downPartStatus.clear();

		m_reqfile = reqfile;

		if (reqfile) {
			// Increment the source-count of the new request-file
			m_reqfile->ClientStateChanged(-1, GetDownloadState());

			m_nPartCount = reqfile->GetPartCount();
		}
	}
}

void CUpDownClient::SetReqFileAICHHash(CAICHHash *val)
{
	if (m_pReqFileAICHHash != NULL && m_pReqFileAICHHash != val)
		delete m_pReqFileAICHHash;
	m_pReqFileAICHHash = val;
}

void CUpDownClient::SendAICHRequest(CPartFile *pForFile, uint16 nPart)
{
	CAICHRequestedData request;
	request.m_nPart = nPart;
	request.m_pClient.Link(this CLIENT_DEBUGSTRING("CUpDownClient::SendAICHRequest"));
	request.m_pPartFile = pForFile;
	CAICHHashSet::m_liRequestedData.push_back(request);
	m_fAICHRequested = TRUE;
	CMemFile data;
	data.WriteHash(pForFile->GetFileHash());
	data.WriteUInt16(nPart);
	pForFile->GetAICHHashset()->GetMasterHash().Write(&data);
	CPacket *packet = new CPacket(data, OP_EMULEPROT, OP_AICHREQUEST);
	theStats::AddUpOverheadOther(packet->GetPacketSize());
	RecordPacedRequest();
	AddDebugLogLineN(logLocalClient, "Local Client: OP_AICHREQUEST to" + GetFullIP());
	SafeSendPacket(packet);
}

void CUpDownClient::ProcessAICHAnswer(const uint8_t *packet, uint32 size)
{
	if (m_fAICHRequested == FALSE) {
		throw wxString("Received unrequested AICH Packet");
	}
	m_fAICHRequested = FALSE;

	CMemFile data(packet, size);
	// <file hash 16><part 2><root hash 20><hash count 2>. A shorter one must fail the request here: an
	// exception while reading it would leave the request open, and the part would never be asked for
	// again.
	if (size < 16 + 2 + CAICHHash::GetHashSize() + 2) {
		CAICHHashSet::ClientAICHRequestFailed(this);
		return;
	}

	CMD4Hash hash = data.ReadHash();
	CPartFile *pPartFile = theApp->downloadqueue->GetFileByID(hash);
	CAICHRequestedData request = CAICHHashSet::GetAICHReqDetails(this);
	uint16 nPart = data.ReadUInt16();
	if (pPartFile != NULL && request.m_pPartFile == pPartFile && request.m_pClient.GetClient() == this &&
		nPart == request.m_nPart) {
		CAICHHash ahMasterHash(&data);
		if ((pPartFile->GetAICHHashset()->GetStatus() == AICH_TRUSTED ||
			    pPartFile->GetAICHHashset()->GetStatus() == AICH_VERIFIED) &&
			ahMasterHash == pPartFile->GetAICHHashset()->GetMasterHash()) {
			if (pPartFile->GetAICHHashset()->ReadRecoveryData(
				    request.m_nPart * PARTSIZE, &data)) {
				AddDebugLogLineN(logAICHTransfer,
					"AICH Packet Answer: Succeeded to read and validate received "
					"recoverydata");
				CAICHHashSet::RemoveClientAICHRequest(this);
				pPartFile->AICHRecoveryDataAvailable(request.m_nPart);
				return;
			} else {
				AddDebugLogLineN(logAICHTransfer,
					"AICH Packet Answer: Failed to read and validate received "
					"recoverydata");
			}
		} else {
			AddDebugLogLineN(logAICHTransfer,
				"AICH Packet Answer: Masterhash differs from packethash or hashset has no "
				"trusted Masterhash");
		}
	} else {
		AddDebugLogLineN(
			logAICHTransfer, "AICH Packet Answer: requested values differ from values in packet");
	}

	CAICHHashSet::ClientAICHRequestFailed(this);
}

void CUpDownClient::ProcessAICHRequest(const uint8_t *packet, uint32 size)
{
	if (size != 16 + 2 + CAICHHash::GetHashSize()) {
		throw wxString("Received AICH Request Packet with wrong size");
	}

	CMemFile data(packet, size);

	CMD4Hash hash = data.ReadHash();
	uint16 nPart = data.ReadUInt16();
	CAICHHash ahMasterHash(&data);
	CKnownFile *pKnownFile = theApp->sharedfiles->GetFileByID(hash);
	if (pKnownFile != NULL) {
		if (pKnownFile->GetAICHHashset()->GetStatus() == AICH_HASHSETCOMPLETE &&
			pKnownFile->GetAICHHashset()->HasValidMasterHash() &&
			pKnownFile->GetAICHHashset()->GetMasterHash() == ahMasterHash &&
			pKnownFile->GetPartCount() > nPart && pKnownFile->GetFileSize() > EMBLOCKSIZE &&
			pKnownFile->GetFileSize() - PARTSIZE * nPart > EMBLOCKSIZE) {
			CMemFile fileResponse;
			fileResponse.WriteHash(pKnownFile->GetFileHash());
			fileResponse.WriteUInt16(nPart);
			pKnownFile->GetAICHHashset()->GetMasterHash().Write(&fileResponse);
			if (pKnownFile->GetAICHHashset()->CreatePartRecoveryData(
				    nPart * PARTSIZE, &fileResponse)) {
				AddDebugLogLineN(logAICHTransfer,
					CFormat("AICH Packet Request: Successfully created and send "
						"recoverydata for '%s' to %s") %
						pKnownFile->GetFileName() % GetClientFullInfo());
				CPacket *packAnswer = new CPacket(fileResponse, OP_EMULEPROT, OP_AICHANSWER);
				theStats::AddUpOverheadOther(packAnswer->GetPacketSize());
				AddDebugLogLineN(
					logLocalClient, "Local Client: OP_AICHANSWER to" + GetFullIP());
				SafeSendPacket(packAnswer);
				return;
			} else {
				AddDebugLogLineN(logAICHTransfer,
					CFormat("AICH Packet Request: Failed to create recoverydata for '%s' "
						"to %s") %
						pKnownFile->GetFileName() % GetClientFullInfo());
			}
		} else {
			AddDebugLogLineN(logAICHTransfer,
				CFormat("AICH Packet Request: Failed to create recoverydata - Hashset not "
					"ready or requested Hash differs from Masterhash for '%s' to %s") %
					pKnownFile->GetFileName() % GetClientFullInfo());
		}
	} else {
		AddDebugLogLineN(logAICHTransfer,
			"AICH Packet Request: Failed to find requested shared file - " + GetClientFullInfo());
	}

	CPacket *packAnswer = new CPacket(OP_AICHANSWER, 16, OP_EMULEPROT);
	packAnswer->Copy16ToDataBuffer(hash.GetHash());
	theStats::AddUpOverheadOther(packAnswer->GetPacketSize());
	AddDebugLogLineN(logLocalClient, "Local Client: OP_AICHANSWER to" + GetFullIP());
	SafeSendPacket(packAnswer);
}

void CUpDownClient::ProcessAICHFileHash(CMemFile *data, const CPartFile *file)
{
	CPartFile *pPartFile;
	if (file == NULL) {
		pPartFile = theApp->downloadqueue->GetFileByID(data->ReadHash());
	} else {
		pPartFile = const_cast<CPartFile *>(file);
	}
	CAICHHash ahMasterHash(data);

	if (pPartFile != NULL && pPartFile == GetRequestFile()) {
		SetReqFileAICHHash(new CAICHHash(ahMasterHash));
		pPartFile->GetAICHHashset()->UntrustedHashReceived(ahMasterHash, GetConductAddress());
	} else {
		AddDebugLogLineN(logAICHTransfer,
			"ProcessAICHFileHash(): PartFile not found or Partfile differs from requested "
			"file, " +
				GetClientFullInfo());
	}
}
// File_checked_for_headers

bool CUpDownClient::HasUsefulBlocksFor(CUpDownClient *other) const
{
	// Check part-level availability, not block-level.
	// A block fits within a single part (180 KB << 9.28 MB).
	for (const Requested_Block_Struct *block : m_DownloadBlocks_list) {
		if (other->IsPartAvailable(block->StartOffset / PARTSIZE)) {
			return true;
		}
	}
	for (const Pending_Block_Struct *pblock : m_PendingBlocks_list) {
		if (other->IsPartAvailable(pblock->block->StartOffset / PARTSIZE)) {
			return true;
		}
	}
	return false;
}
