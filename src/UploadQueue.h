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

#ifndef UPLOADQUEUE_H
#define UPLOADQUEUE_H

#include "ClientRef.h"      // Needed for CClientRefList
#include "MD4Hash.h"        // Needed for CMD4Hash
#include "NetworkAddress.h" // Needed for CNetworkAddress
#include <wx/thread.h>      // Needed for wxMutex

// Experimental extended upload queue population.
//
// A client set up from scratch (no shares, all downloads empty) takes a while after its first
// chunks complete before uploads start: the upload queue is empty, because clients that find
// nothing to download do not stay queued.
//
// Set this to 1 for faster finding of upload slots in that case. aMule then tries to contact its
// sources for uploading when the upload queue is empty.
#define EXTENDED_UPLOADQUEUE 0

class CUpDownClient;
class CKnownFile;

class CUploadQueue
{
public:
	CUploadQueue();
	~CUploadQueue();
	void Process();
	void AddClientToQueue(CUpDownClient *client);
	void AdmitUploadCallbackAnswer(CUpDownClient *client);
	bool RemoveFromUploadQueue(CUpDownClient *client, const wxString &reason);
	// A client whose callback dial failed goes back to the waiting list, keeping its waiting
	// time, to get its slot through its own next connection like a LowID.
	void RequeueUnreachable(CUpDownClient *client);
	bool RemoveFromWaitingQueue(CUpDownClient *client);
	bool IsOnUploadQueue(const CUpDownClient *client) const;
	bool IsDownloading(const CUpDownClient *client) const;
	// The caller holds GetUploadingListLock().
	CUpDownClient *FindUploadingClient(uint32 ecid) const;
	bool CheckForTimeOver(CUpDownClient *client);
	void ResortQueue() { SortGetBestClient(); }

	const CClientRefList &GetWaitingList() const { return m_waitinglist; }
	const CClientRefList &GetUploadingList() const { return m_uploadinglist; }

	// Thread-safe access for disk I/O thread -- caller must hold the returned lock for the duration of
	// iteration
	wxMutex &GetUploadingListLock() { return m_uploadingListMutex; }

	//! The queued client a UDP datagram comes from: by the address it said hello from, else by the
	//! IPv6 it advertised. Null when there is none, or more than one.
	CUpDownClient *GetWaitingClientByIP_UDP(const CNetworkAddress &address,
		uint16 nUDPPort,
		bool bIgnorePortOnUniqueIP,
		bool *pbMultipleIPs = nullptr);

	uint16 SuspendUpload(const CMD4Hash &, bool terminate);
	void ResumeUpload(const CMD4Hash &);
	CKnownFile *GetAllUploadingKnownFile() { return m_allUploadingKnownFile; }

private:
	bool TryTakeLowIdAlternationSlot(CUpDownClient *client);
	bool IsWithinUploadScopeLimit(CUpDownClient *client);
	bool TryStartUploadCallback(
		CUpDownClient *client, uint64 now, unsigned inFlight, unsigned inFlightCeiling);
	void RemoveFromWaitingQueue(CClientRefList::iterator pos);
	uint32 GetMaxSlots() const;
	void AddUpNextClient(CUpDownClient *directadd = 0);
	unsigned UploadSlotsInScope(const CUpDownClient *client) const;
	uint32 GetUploadSlotCeiling(uint64 curTick = 0) const;
	uint32 GetExtraSlotCap() const;
	bool IsUploadRateUnderfilled() const;
	void UpdateUnderfillState(uint64 curTick);
	bool UnderfillHasRoom() const;
	bool UnderfillAllowsSlot(uint64 curTick) const;
	static constexpr uint32 kUnderfillSlotMs = 5000;
	static constexpr uint32 kUnderfillPacingMs = 2000;
	static constexpr uint64 kUnderfillSlotPercent = 95;
	bool IsSuspended(const CMD4Hash &hash)
	{
		return suspendedUploadsSet.find(hash) != suspendedUploadsSet.end();
	}
	void SortGetBestClient(CClientRef *bestClient = NULL);

	CClientRefList m_waitinglist;
	CClientRefList m_uploadinglist;
	wxMutex m_uploadingListMutex; // guards m_uploadinglist for disk I/O thread access

#if EXTENDED_UPLOADQUEUE
	CClientRefList m_possiblyWaitingList;
	int PopulatePossiblyWaitingList();
#endif

	std::set<CMD4Hash> suspendedUploadsSet; // set for suspended uploads
	uint64 m_nLastStartUpload;
	uint64 m_lastSort;
	uint64 m_lastDisplayUpdate = 0;
	uint64 m_lastKeepAliveCheck = 0;
	void ProcessUploadKeepAlives(uint64 now);
	uint64 m_lastDisplaySample;
	bool lastupslotHighID; // VQB lowID alternation
	bool m_allowKicking;
	uint64 m_underfillSince = 0;
	uint64 m_lastKickTick = 0;
	uint32 m_extraSlots = 0;
	// This KnownFile collects all currently uploading clients for display in the upload list control
	CKnownFile *m_allUploadingKnownFile;
};

#endif // UPLOADQUEUE_H
// File_checked_for_headers
