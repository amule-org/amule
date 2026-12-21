//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
// Copyright (c) 2005-2011 Dévai Tamás ( gonosztopi@amule.org )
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

#include "Statistics.h" // Interface declarations
#ifndef CLIENT_GUI
#include "kademlia/kademlia/Kademlia.h"
#include "kademlia/routing/RoutingZone.h"
#endif

#include <protocol/ed2k/ClientSoftware.h>

#include <ec/cpp/ECTag.h> // Needed for CECTag

#ifndef CLIENT_GUI
#ifndef AMULE_DAEMON
#include <common/Format.h> // Needed for CFormat
#endif
#include "CFile.h"        // Needed for CFile access
#include <common/Path.h>  // Needed for JoinPaths
#include "DataToText.h"   // Needed for GetSoftName()
#include "ListenSocket.h" // (tree, GetAverageConnections)
#include "ServerList.h"   // Needed for CServerList (tree)
#include <cmath>          // Needed for std::floor
#include <type_traits>    // Needed for std::extent_v
#include "updownclient.h" // Needed for CUpDownClient
#else
#include "GetTickCount.h"         // Needed for GetTickCount64()
#include <ec/cpp/RemoteConnect.h> // Needed for CRemoteConnect
#endif

#include "amule.h" // Needed for theApp
#include <wx/intl.h>
#include "Logger.h"
#include "Preferences.h" // Needed for thePrefs
#ifndef CLIENT_GUI
#include "ClientList.h" // Needed for the Kad buddy rows
#ifdef AMULE_NAT_TRAVERSAL
#include "ClientUDPSocket.h" // Needed for the direct NAT-T rows
#endif
#include "SharedFileList.h" // Needed for the publishing rows
#endif

#ifdef __BSD__
// glibc -> bsd libc
#define round rint
#else
#define round(x) floor(x + 0.5)
#endif /* __BSD__ */

/*----- CPreciseRateCounter -----*/
// Shared with CLIENT_GUI: used by the runAvg trend ([1]) in CStatistics::ComputeAverages, which
// both builds drive through CStatistics::GetHistory.

void CPreciseRateCounter::CalculateRate(uint64_t now)
{
	wxMutexLocker lock(m_mutex);

	m_total += m_tmp_sum;
	m_byte_history.push_back(m_tmp_sum);
	m_tick_history.push_back(now);
	m_tmp_sum = 0;

	uint64_t timespan = now - m_tick_history.front();

	// Checking maximal timespan, but make sure not to remove
	// the extra node in m_tick_history.
	while (timespan > m_timespan && !m_byte_history.empty()) {
		m_total -= m_byte_history.front();
		m_byte_history.pop_front();
		m_tick_history.pop_front();
		timespan = now - m_tick_history.front();
	}

	// Count rate/average
	if (m_count_average) {
		if (!m_byte_history.empty()) {
			m_rate = m_total / (double)m_byte_history.size();
		}
	} else {
		if (timespan > 0) {
			m_rate = m_total / (timespan / 1000.0);
		}
	}

	if (m_rate > m_max_rate) {
		m_max_rate = m_rate;
	}
}

#ifndef CLIENT_GUI

/*----- CStatTreeItemRateCounter -----*/

#ifndef AMULE_DAEMON
wxString CStatTreeItemRateCounter::GetDisplayString() const
{
	return CFormat(wxGetTranslation(m_label)) %
	       CastItoSpeed(m_show_maxrate ? (uint32)m_max_rate : (uint32)m_rate);
}
#endif

void CStatTreeItemRateCounter::AddECValues(CECTag *tag) const
{
	CECTag value(EC_TAG_STAT_NODE_VALUE, m_show_maxrate ? (uint32)m_max_rate : (uint32)m_rate);
	value.AddTag(CECTag(EC_TAG_STAT_VALUE_TYPE, (uint8)EC_VALUE_SPEED));
	tag->AddTag(value);
}

/*----- CStatTreeItemPeakConnections -----*/

#ifndef AMULE_DAEMON
wxString CStatTreeItemPeakConnections::GetDisplayString() const
{
	return CFormat(wxGetTranslation(m_label)) % theStats::GetPeakConnections();
}
#endif

void CStatTreeItemPeakConnections::AddECValues(CECTag *tag) const
{
	tag->AddTag(CECTag(EC_TAG_STAT_NODE_VALUE, (uint64)theStats::GetPeakConnections()));
}

/*----- CStatistics -----*/

// Rate counters
CDisplayRateCounter CStatistics::s_displayUploadRate;
CDisplayRateCounter CStatistics::s_displayDownloadRate;
CDisplayRateCounter CStatistics::s_displayUpOverheadRate;
CDisplayRateCounter CStatistics::s_displayDownOverheadRate;
CPreciseRateCounter *CStatistics::s_upOverheadRate;
CPreciseRateCounter *CStatistics::s_downOverheadRate;
CPreciseRateCounter *CStatistics::s_underfillUploadRate;
CStatTreeItemRateCounter *CStatistics::s_uploadrate;
CStatTreeItemRateCounter *CStatistics::s_downloadrate;

#else /* CLIENT_GUI */

uint64 CStatistics::s_start_time;
uint64 CStatistics::s_statData[sdTotalItems];

#endif /* !CLIENT_GUI / CLIENT_GUI */

// Tree root
CStatTreeItemBase *CStatistics::s_statTree;

#ifndef CLIENT_GUI
// Uptime
CStatTreeItemTimer *CStatistics::s_uptime;

// Upload
CStatTreeItemUlDlCounter *CStatistics::s_sessionUpload;
CStatTreeItemPacketTotals *CStatistics::s_totalUpOverhead;
CStatTreeItemPackets *CStatistics::s_fileReqUpOverhead;
CStatTreeItemPackets *CStatistics::s_sourceXchgUpOverhead;
CStatTreeItemPackets *CStatistics::s_serverUpOverhead;
CStatTreeItemPackets *CStatistics::s_kadUpOverhead;
CStatTreeItemCounter *CStatistics::s_cryptUpOverhead;
CStatTreeItemNativeCounter *CStatistics::s_activeUploads;
CStatTreeItemNativeCounter *CStatistics::s_waitingUploads;
CStatTreeItemCounter *CStatistics::s_totalSuccUploads;
CStatTreeItemCounter *CStatistics::s_totalFailedUploads;
CStatTreeItemCounter *CStatistics::s_totalUploadTime;

// Download
CStatTreeItemUlDlCounter *CStatistics::s_sessionDownload;
CStatTreeItemPacketTotals *CStatistics::s_totalDownOverhead;
CStatTreeItemPackets *CStatistics::s_fileReqDownOverhead;
CStatTreeItemPackets *CStatistics::s_sourceXchgDownOverhead;
CStatTreeItemPackets *CStatistics::s_serverDownOverhead;
CStatTreeItemPackets *CStatistics::s_kadDownOverhead;
CStatTreeItemCounter *CStatistics::s_cryptDownOverhead;
CStatTreeItemCounter *CStatistics::s_foundSources;
CStatTreeItemNativeCounter *CStatistics::s_activeDownloads;

// Connection
CStatTreeItemReconnects *CStatistics::s_reconnects;
CStatTreeItemTimer *CStatistics::s_sinceFirstTransfer;
CStatTreeItemTimer *CStatistics::s_sinceConnected;
CStatTreeItemCounterMax *CStatistics::s_activeConnections;
CStatTreeItemMaxConnLimitReached *CStatistics::s_limitReached;
CStatTreeItemSimple *CStatistics::s_avgConnections;

// Clients
CStatTreeItemHiddenCounter *CStatistics::s_clients;
CStatTreeItemCounter *CStatistics::s_unknown;
#ifdef __DEBUG__
CStatTreeItemNativeCounter *CStatistics::s_hasSocket;
#endif
CStatTreeItemNativeCounter *CStatistics::s_filtered;
CStatTreeItemNativeCounter *CStatistics::s_banned;
CKadReceiverKeyCounts CStatistics::s_kadReceiverKeyCounts;
CStatTreeItemNativeCounter
	*CStatistics::s_kadReceiverKeyValid[static_cast<std::size_t>(EKadReceiverKeyHandler::Count)];
CStatTreeItemNativeCounter
	*CStatistics::s_kadReceiverKeyMissing[static_cast<std::size_t>(EKadReceiverKeyHandler::Count)];
#ifdef ENABLE_KAD_NODE_PROTECTION
CStatTreeItemNativeCounter *CStatistics::s_kadBanned;
#endif

std::vector<CStatTreeItemSimple *> CStatistics::s_kadBuddyRows;
#ifdef AMULE_NAT_TRAVERSAL
std::vector<CStatTreeItemSimple *> CStatistics::s_nattDirectRows;
#endif

namespace
{
struct KadBuddyRow
{
	bool serving; // Kad buddies: serving vs our own. Direct NAT-T rows: served vs requested.
	const char *key;
	const char *label;
	EDisplayMode mode;
};

const KadBuddyRow kadBuddyRows[] = {
	{ true, "kad_buddies_served", "Served Now: %llu", dmDefault },
	{ true, "kad_buddies_requests_received", "Buddy Requests Received: %llu", dmDefault },
	{ true, "kad_buddies_offers_sent", "Buddy Offers Sent: %llu", dmDefault },
	{ true, "kad_buddies_requests_refused", "Buddy Requests Refused: %llu", dmDefault },
	{ true, "kad_buddies_requests_natt", "Buddy Requests From NAT-T Nodes: %llu", dmDefault },
	{ true, "kad_buddies_requests_rate_limited", "Buddy Requests Over the Rate Limit: %llu", dmDefault },
	{ true, "kad_buddies_offers_unused", "Unused Buddy Offers: %llu", dmDefault },
	{ true, "kad_buddies_served_started", "Buddies Served: %llu", dmDefault },
	{ true, "kad_buddies_served_timed_out", "Served Buddies Timed Out: %llu", dmDefault },
	{ true, "kad_buddies_time_served", "Time Served: %s", dmTime },
	{ true, "kad_buddies_callbacks_relayed", "Callbacks Relayed: %llu", dmDefault },
	{ true, "kad_buddies_reasks_relayed", "Reasks Relayed: %llu", dmDefault },
	{ true, "kad_buddies_relayed_data", "Data Relayed: %s", dmBytes },
	{ true, "kad_buddies_callbacks_dropped", "Callbacks Dropped: %llu", dmDefault },
	{ true, "kad_buddies_reasks_dropped", "Reasks Dropped: %llu", dmDefault },
	{ true, "kad_buddies_busiest_minute", "Busiest Minute to One Buddy: %s", dmBytes },
	{ false, "kad_buddies_own_searches", "Buddy Searches: %llu", dmDefault },
	{ false, "kad_buddies_own_searches_held", "Buddy Searches Held for a Shared File: %llu", dmDefault },
	{ false, "kad_buddies_own_requests_sent", "Buddy Requests Sent: %llu", dmDefault },
	{ false, "kad_buddies_own_offers_received", "Buddy Offers Received: %llu", dmDefault },
	{ false, "kad_buddies_own_connect_failures", "Failed Buddy Connections: %llu", dmDefault },
	{ false, "kad_buddies_own_connected", "Buddies Connected: %llu", dmDefault },
	{ false, "kad_buddies_own_timed_out", "Buddies Timed Out: %llu", dmDefault },
	{ false, "kad_buddies_own_needed", "Time a Buddy Was Needed: %s", dmTime },
	{ false, "kad_buddies_own_missing", "Time Without a Buddy: %s", dmTime },
	{ false, "kad_buddies_own_callbacks", "Callbacks Received: %llu", dmDefault },
	{ false, "kad_buddies_own_reasks", "Reasks Received: %llu", dmDefault },
};

// Kad rendezvous rows (#2760), under the guard of their counters.
#ifdef AMULE_NAT_TRAVERSAL
const KadBuddyRow kadRendezvousRows[] = {
	{ false, "kad_buddies_own_rendezvous_received", "Rendezvous Received: %llu", dmDefault },
	{ false, "kad_buddies_own_rendezvous_malformed", "Rendezvous Malformed: %llu", dmDefault },
	{ false,
		"kad_buddies_own_rendezvous_no_shared_transport",
		"Rendezvous Without Shared Transport: %llu",
		dmDefault },
	{ false, "kad_buddies_own_rendezvous_accepted", "Rendezvous Accepted: %llu", dmDefault },
	{ false, "kad_buddies_own_rendezvous_connected", "Rendezvous Connected: %llu", dmDefault },
	{ false,
		"kad_buddies_own_rendezvous_ipv6_endpoint",
		"Rendezvous With a Usable IPv6 Endpoint: %llu",
		dmDefault },
	{ false, "kad_buddies_own_rendezvous_handoffs_sent", "IPv6 Handoffs Sent: %llu", dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_started",
		"Requested Rendezvous Started: %llu",
		dmDefault },
	{ false, "kad_buddies_own_requested_rendezvous_sent", "Requested Rendezvous Sent: %llu", dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_punched",
		"Requested Rendezvous Punched Back: %llu",
		dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_fallback_dials",
		"Requested Rendezvous Fallback Dials: %llu",
		dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_connected",
		"Requested Rendezvous Connected: %llu",
		dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_timed_out",
		"Requested Rendezvous Timed Out: %llu",
		dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_no_rendezvous",
		"Requested Rendezvous Refused, File Not Found: %llu",
		dmDefault },
	{ false,
		"kad_buddies_own_requested_rendezvous_failed",
		"Requested Rendezvous Failed: %llu",
		dmDefault },
};

// The direct NAT-T rows (#2760), under the guard of their counters: the counters live on the
// client UDP socket. The flag picks the role node: served (we are the source) or requested
// (we are the requester).
const KadBuddyRow nattDirectRows[] = {
	{ true, "natt_direct_served_received", "Requests Received: %llu", dmDefault },
	{ true,
		"natt_direct_served_no_shared_transport",
		"Requests Without Shared Transport: %llu",
		dmDefault },
	{ true, "natt_direct_served_accepted", "Requests Accepted: %llu", dmDefault },
	{ true, "natt_direct_served_connected", "Requests Connected: %llu", dmDefault },
	{ false, "natt_direct_requested_started", "Requests Started: %llu", dmDefault },
	{ false, "natt_direct_requested_sent", "Requests Sent: %llu", dmDefault },
	{ false, "natt_direct_requested_punched", "Punched Back: %llu", dmDefault },
	{ false, "natt_direct_requested_fallback_dials", "Fallback Dials: %llu", dmDefault },
	{ false, "natt_direct_requested_connected", "Requests Connected: %llu", dmDefault },
	{ false, "natt_direct_requested_timed_out", "Requests Timed Out: %llu", dmDefault },
	{ false, "natt_direct_requested_failed", "Requests Failed: %llu", dmDefault },
};
#endif // AMULE_NAT_TRAVERSAL

// In the order of kadBuddyRows, then kadRendezvousRows in NAT-traversal builds.
std::vector<uint64> KadBuddyRowValues(const CClientList &clients)
{
	const Kademlia::CBuddyStats::Serving &s = clients.GetBuddyStats().serving;
	const Kademlia::CBuddyStats::Own &o = clients.GetBuddyStats().own;
	return {
		clients.GetServedBuddyCount(),
		s.requestsReceived,
		s.requestsOffered,
		s.requestsRefusedFirewalled + s.requestsRefusedFull + s.requestsRefusedConflict +
			s.requestsRefusedSameIP,
		s.requestsNatT,
		s.requestsRateLimited,
		s.offersExpired + s.offersSuperseded + s.offersDuplicate + s.offersEvicted,
		s.started,
		s.timedOut,
		(s.endedMs + clients.GetServedLinkedMs()) / 1000,
		s.relays.callbacks,
		s.relays.reasks,
		s.relays.callbackBytes + s.relays.reaskBytes,
		s.relays.callbacksNoBuddy + s.relays.callbacksMismatched + s.relays.callbacksRateLimited +
			s.relays.callbacksOverBudget,
		s.relays.reasksNoBuddy + s.relays.reasksMismatched + s.relays.reasksMalformed +
			s.relays.reasksOverBudget + s.relays.rendezvousNoSharedTransport,
		s.peakRelayBytesPerMinute,
		o.searches,
		o.searchesHeld,
		o.requestsSent,
		o.offersReceived,
		o.connectFailures,
		o.connected,
		o.timedOut,
		o.neededMs / 1000,
		o.withoutBuddyMs / 1000,
		o.callbacksReceived,
		o.reasksReceived,
#ifdef AMULE_NAT_TRAVERSAL
		o.rendezvous.received,
		o.rendezvous.malformed,
		o.rendezvous.noSharedTransport,
		o.rendezvous.accepted,
		o.rendezvous.connected,
		o.rendezvous.ipv6Endpoint,
		o.rendezvous.handoffsSent,
		o.requestedRendezvous.started,
		o.requestedRendezvous.sent,
		o.requestedRendezvous.punched,
		o.requestedRendezvous.fallbackDials,
		o.requestedRendezvous.connected,
		o.requestedRendezvous.timedOut,
		o.requestedRendezvous.noRendezvous,
		o.requestedRendezvous.failed,
#endif
	};
}

// The direct NAT-T counters live on the client UDP socket: zero until it is up.
#ifdef AMULE_NAT_TRAVERSAL
std::vector<uint64> NattDirectRowValues()
{
	DirectNatT::SServedStats served{};
	DirectNatT::SRequestedStats requested{};
	if (theApp->clientudp != nullptr) {
		served = theApp->clientudp->DirectServedStats();
		requested = theApp->clientudp->DirectRequestedStats();
	}
	return {
		served.received,
		served.noSharedTransport,
		served.accepted,
		served.connected,
		requested.started,
		requested.sent,
		requested.punched,
		requested.fallbackDials,
		requested.connected,
		requested.timedOut,
		requested.failed,
	};
}
#endif
} // namespace

// NAT traversal and IPv6 traffic
#ifdef AMULE_NAT_TRAVERSAL
CStatTreeItemCounter *CStatistics::s_lowIdToLowIdUpload;
CStatTreeItemCounter *CStatistics::s_lowIdToLowIdDownload;
CStatTreeItemCounter *CStatistics::s_natTraversalUpload;
CStatTreeItemCounter *CStatistics::s_natTraversalDownload;
CStatTreeItemNativeCounter *CStatistics::s_serverHolePunchAttempts;
CStatTreeItemNativeCounter *CStatistics::s_serverHolePunchSuccesses;
CStatTreeItemNativeCounter *CStatistics::s_natCallbackAttempts;
CStatTreeItemNativeCounter *CStatistics::s_natCallbackSuccesses;
#endif
#ifdef AMULE_UTP_TRANSPORT
CStatTreeItemNativeCounter *CStatistics::s_utpStreamMoves;
#endif
#ifdef AMULE_QUIC_TRANSPORT
CStatTreeItemNativeCounter *CStatistics::s_quicConnectionMoves;
#endif
#ifdef ENABLE_IPV6
CStatTreeItemCounter *CStatistics::s_ipv6Upload;
CStatTreeItemCounter *CStatistics::s_ipv6Download;
CStatTreeItemNativeCounter *CStatistics::s_ipv6Events[static_cast<std::size_t>(EIPv6Event::Count)];
#endif
CStatTreeItemNativeCounter
	*CStatistics::s_sourceRouteEvents[static_cast<std::size_t>(ESourceRouteEvent::Count)];
CStatTreeItemCounter *CStatistics::s_publishEvents[static_cast<std::size_t>(EPublishEvent::Count)];
CStatTreeItemSimple *CStatistics::s_kadPublishedNow;
CStatTreeItemSimple *CStatistics::s_kadPublishedShare;
CStatTreeItemSimple *CStatistics::s_kadPointerReachableNow;
CStatTreeItemSimple *CStatistics::s_kadPointerReachableShare;
CStatTreeItemCounter *CStatistics::s_kadPointerEvents[static_cast<std::size_t>(EKadPointerEvent::Count)];
CStatTreeItemSimple *CStatistics::s_kadPublishedWellNow;
CStatTreeItemSimple *CStatistics::s_ed2kOfferedNow;
CStatTreeItemSimple *CStatistics::s_ed2kOfferedShare;

// Servers
CStatTreeItemSimple *CStatistics::s_workingServers;
CStatTreeItemSimple *CStatistics::s_failedServers;
CStatTreeItemNativeCounter *CStatistics::s_totalServers;
CStatTreeItemNativeCounter *CStatistics::s_deletedServers;
CStatTreeItemNativeCounter *CStatistics::s_filteredServers;
CStatTreeItemSimple *CStatistics::s_usersOnWorking;
CStatTreeItemSimple *CStatistics::s_filesOnWorking;
CStatTreeItemSimple *CStatistics::s_totalUsers;
CStatTreeItemSimple *CStatistics::s_totalFiles;
CStatTreeItemSimple *CStatistics::s_serverOccupation;

// Shared files
CStatTreeItemCounter *CStatistics::s_numberOfShared;
CStatTreeItemCounter *CStatistics::s_sizeOfShare;

// Kad
uint64_t CStatistics::s_kadNodesTotal;
uint16_t CStatistics::s_kadNodesCur;

// Totals
uint64_t CStatistics::s_totalSent;
uint64_t CStatistics::s_totalReceived;

// Published by CFreeSpaceThread; unknown until its first sample lands.
std::atomic<sint64> CStatistics::s_tempFreeSpace{ FREE_SPACE_UNKNOWN };
std::atomic<sint64> CStatistics::s_incomingFreeSpace{ FREE_SPACE_UNKNOWN };

bool CStatistics::s_statsNeedSave;

CStatistics::CStatistics()
: m_graphRunningAvgDown(thePrefs::GetStatsAverageMinutes() * 60 * 1000, true)
, m_graphRunningAvgUp(thePrefs::GetStatsAverageMinutes() * 60 * 1000, true)
, m_graphRunningAvgKad(thePrefs::GetStatsAverageMinutes() * 60 * 1000, true)
{
	uint64 start_time = GetTickCount64();

	average_minutes = thePrefs::GetStatsAverageMinutes();

	HR hr = { 0.0, 0.0, 0.0, 0.0, 0.0, 0, 0, 0, 0, 0 };
	hrInit = hr;
	nHistRanges = 7; // =ceil(log(max_update_delay)/log(2))
	nPointsPerRange = GetPointsPerRange();
	bitsHistClockMask = (1 << (nHistRanges - 1)) - 1;
	aposRecycle = new listPOS[nHistRanges];
	listPOS *ppos = aposRecycle + nHistRanges - 1;
	for (int i = nHistRanges; i > 0; --i) { // permanently allocated history list
		listHR.push_back(hr);
		*ppos-- = --listHR.end();
		for (int j = nPointsPerRange; j > 1; --j)
			listHR.push_back(hr);
	}

	s_displayUploadRate.Reset();
	s_displayDownloadRate.Reset();
	s_displayUpOverheadRate.Reset();
	s_displayDownOverheadRate.Reset();
	s_upOverheadRate = new CPreciseRateCounter(5000);
	s_downOverheadRate = new CPreciseRateCounter(5000);
	s_underfillUploadRate = new CPreciseRateCounter(5000);

	InitStatsTree();
	s_uptime->SetStartTime(start_time);

	Load();
	s_statsNeedSave = false;
}

CStatistics::~CStatistics()
{
	// clearing listHR frees the memory occupied by the nodes
	listHR.clear();
	delete[] aposRecycle;

	delete s_statTree;

	delete s_totalUploadTime;

	delete s_upOverheadRate;
	delete s_downOverheadRate;
	delete s_underfillUploadRate;
}

void CStatistics::AddKadReceiverKeyObservation(EKadReceiverKeyHandler handler, bool validReceiverKey)
{
	const std::size_t index = static_cast<std::size_t>(handler);
	if (index >= static_cast<std::size_t>(EKadReceiverKeyHandler::Count)) {
		return;
	}
	s_kadReceiverKeyCounts.Record(handler, validReceiverKey);
	if (s_kadReceiverKeyValid[index] != nullptr) {
		s_kadReceiverKeyValid[index]->SetValue(
			static_cast<uint32>(s_kadReceiverKeyCounts.GetValid(handler)));
	}
	if (s_kadReceiverKeyMissing[index] != nullptr) {
		s_kadReceiverKeyMissing[index]->SetValue(
			static_cast<uint32>(s_kadReceiverKeyCounts.GetMissing(handler)));
	}
}

void CStatistics::Load()
{
	CFile f;

	s_totalSent = 0;
	s_totalReceived = 0;
	try {
		CPath path(JoinPaths(thePrefs::GetConfigDir(), "statistics.dat"));
		if (path.FileExists() && f.Open(path)) {
			uint8_t version = f.ReadUInt8();
			if (version == 0) {
				s_totalSent = f.ReadUInt64();
				s_totalReceived = f.ReadUInt64();
			}
		}
	} catch (const CSafeIOException &e) {
		AddLogLineN(e.what());
	}
}

void CStatistics::Save()
{
	if (s_statsNeedSave) {
		CFile f;

		try {
			if (f.Open(JoinPaths(thePrefs::GetConfigDir(), "statistics.dat"), CFile::write)) {
				f.WriteUInt8(0); /* version */
				f.WriteUInt64(s_totalSent);
				f.WriteUInt64(s_totalReceived);
				// Explicit so a buffered write error surfaces here, not in the destructor.
				f.Close();
			}
			s_statsNeedSave = false;
		} catch (const CIOFailureException &e) {
			// Leave s_statsNeedSave set so the next tick retries.
			AddDebugLogErrorC(logGeneral, "IO failure while saving statistics: " + e.what());
		}
	}
}

void CStatistics::CalculateRates()
{
	uint64_t now = GetTickCount64();
	s_downOverheadRate->CalculateRate(now);
	s_upOverheadRate->CalculateRate(now);
	s_underfillUploadRate->CalculateRate(now);
	s_downloadrate->CalculateRate(now);
	s_uploadrate->CalculateRate(now);
	s_displayUploadRate.CalculateRate(now);
	s_displayDownloadRate.CalculateRate(now);
	s_displayUpOverheadRate.CalculateRate(now);
	s_displayDownOverheadRate.CalculateRate(now);
}

/* ------------------------------- GRAPHS ---------------------------- */

/*
 * History list.
 *
 * We want to keep as much history as possible without paying much memory for it. Since the history
 * exists for display, we can exploit the fact that a long period shown in the graphs means each
 * pixel covers a long period: the most recent history is one window of points at 1 second
 * resolution, the next window at 2 seconds, the next at 4, and so on up to the maximum. That gives
 * at least one sample point per pixel for any update delay the user sets, while memory grows with
 * the *log* of the total period covered.
 *
 * The history is a doubly-linked list with the most recent snapshot at the tail. The node count is
 * fixed, and there are no RemoveHead()/AddTail() calls, which would add overhead and fragment
 * memory. Instead each second, when a new point is recorded, an existing node is recycled: detached
 * from its place, put at the tail, then filled with new data. [Emilio Sandoz] This unfortunately
 * does not work with stl classes, none of which supports moving a node, so we erase and re-add.
 */

void CStatistics::RecordHistory()
{ // First we query and compute some values, then we store them in the history list

	// Timestamps and Kbyte counts are stored in the history as doubles, computed values as
	// float. A float's 24 bits are more than enough for anything the graphs display, but rate
	// and running-average computations work on differences (delta bytes / delta time), and for
	// long uptimes the large mantissa of a timestamp or cumulative byte count drops too many
	// significant bits. They are not kept as integers because the conversion would then happen
	// on every use.

	/*
		Store values; first determine the node to be recycled (using the bits in iClock)

	    oldest records ----------------- listHR ------------------ youngest records

		O-[Range 2^n sec]-O- ... -O-[Range 4 sec]-O-[Range 2 sec]-O-[Range 1 sec]-O
		|                 |       |               |               > every 2 secs -^
		|                 |  ...  |                >--------------- every 4 secs -^
		|                 |       >------------------------ recycle every 8 secs -^
		|                 |                                                 ...
		|                 >-the node at this position is recycled every 2^n secs -^
		>-------------------(ditto for the oldest node at the head of the list) --^
		^                                                         ^
	    aposRecycle[nHistRanges-1]               ...              aposRecycle[0]  Tail
	*/
	listPOS *ppos;
	static int iClock;
	int iClockPrev = iClock++;
	int bits = (iClockPrev ^ iClock) & iClock; // identify the highest changed bit
	if (bits <= bitsHistClockMask) {
		ppos = aposRecycle;
		while ((bits /= 2) != 0) // count to the highest bit that was just toggled to 1
			++ppos;
		// recycle one node and jump over the next to move it to the next higher range
		listHR.push_back(**ppos);
		*ppos = ++listHR.erase(*ppos);
	} else {
		ppos = aposRecycle + nHistRanges - 1;
		// recycle the node at the head; there is no higher range to move nodes into
		listHR.push_back(**ppos);
		*ppos = listHR.erase(*ppos);
	}

	// now save the latest data point in this node
	listPOS phr = --listHR.end();
	phr->kBytesSent = GetSessionSentBytes() / 1024.0;
	phr->kBytesReceived = GetSessionReceivedBytes() / 1024.0;
	phr->kBpsUpCur = GetUploadRate() / 1024.0;
	phr->kBpsDownCur = GetDownloadRate() / 1024.0;
	phr->cntUploads = GetActiveUploadsCount();
	phr->cntConnections = GetActiveConnections();
	phr->cntDownloads = GetDownloadingSources();
	phr->sTimestamp = GetUptimeMillis() / 1000.0;

	s_kadNodesTotal += s_kadNodesCur;
	phr->kadNodesTotal = s_kadNodesTotal;
	phr->kadNodesCur = s_kadNodesCur;
}

#endif // !CLIENT_GUI -- GetHistory + ComputeAverages are shared with
       // CLIENT_GUI's CStatistics so COScopeCtrl::PlotHistory has a
       // single implementation for both builds.

unsigned CStatistics::GetHistory(        // Assemble arrays of sample points for a graph
	unsigned cntPoints,              // number of sample points to assemble
	double sStep,                    // time difference between sample points
	double sFinal,                   // latest allowed timestamp
	const std::vector<float *> &ppf, // an array of pointers to arrays of floats for the result
	StatsGraphType which_graph)      // the graph which will receive the points
{
	if (sStep == 0.0 || cntPoints == 0) {
		return (0);
	}

	// CLIENT_GUI builds start with an empty list, unlike the monolithic constructor which pre-
	// allocates every record, and the rbegin() below is dereferenced before the rend() test --
	// so a paint arriving before the first graph reply would read an invalid iterator.
	if (listHR.empty()) {
		return (0);
	}

	float *pf1 = ppf[0];
	float *pf2 = ppf[1];
	float *pf3 = ppf[2];
	unsigned cntFilled = 0;
	listRPOS pos = listHR.rbegin();

	// start of list should be an integer multiple of the sampling period for samples
	// to be consistent when the graphs are resized horizontally
	double sTarget;
	if (sFinal >= 0.0) {
		sTarget = sFinal;
	} else {
		sTarget = sStep == 1.0 ? pos->sTimestamp : std::floor(pos->sTimestamp / sStep) * sStep;
	}

	HR **ahr = NULL, **pphr = NULL;
	bool bRateGraph = (which_graph != GRAPH_CONN); // rate graph or connections graph?
	if (bRateGraph) {
		ahr = new HR *[cntPoints];
		pphr = ahr;
	}

	while (pos != listHR.rend()) {
		if (pos->sTimestamp > sTarget) {
			++pos;
			continue;
		}
		if (bRateGraph) { // assemble an array of pointers for ComputeAverages
			*pphr++ = &(*pos);
		} else { // or build the arrays if possible
			*pf1++ = (float)pos->cntUploads;
			*pf2++ = (float)pos->cntConnections;
			*pf3++ = (float)pos->cntDownloads;
		}
		if (++cntFilled == cntPoints) { // enough points
			break;
		}
		if (pos->sTimestamp == 0.0) { // reached beginning of uptime
			break;
		}
		if ((sTarget -= sStep) <= 0.0) { // don't overshoot the beginning
			if (bRateGraph) {
				*pphr++ = &hrInit;
			} else {
				*pf1++ = *pf2++ = *pf3++ = 0.0;
			}
			++cntFilled;
			break;
		}
	}

	if (bRateGraph) {
		if (cntFilled > 0) {
			ComputeAverages(pphr, pos, cntFilled, sStep, ppf, which_graph);
		}
		delete[] ahr;
	}

	return cntFilled;
}

#ifndef CLIENT_GUI

unsigned CStatistics::GetHistoryForGui(unsigned cntPoints,
	double sStep,
	double *sStart,
	uint32 **graphData,
	uint32 **connData,
	uint64 &sessionDlKBytes,
	uint64 &sessionUlKBytes,
	uint64 &sessionKadTotal,
	double &sessionTimespanSec)
{
	*graphData = NULL;
	*connData = NULL;
	sessionDlKBytes = 0;
	sessionUlKBytes = 0;
	sessionKadTotal = 0;
	sessionTimespanSec = 0.0;

	if (*sStart < 0.0) {
		*sStart = 0.0;
	}
	if (sStep == 0.0 || cntPoints == 0) {
		return 0;
	}
	unsigned cntFilled = 0;
	listRPOS pos = listHR.rbegin();
	double LastTimeStamp = pos->sTimestamp;
	double sTarget = LastTimeStamp;

	HR **pphr = new HR *[cntPoints];

	while (pos != listHR.rend()) {
		if (pos->sTimestamp > sTarget) {
			++pos;
			continue;
		}
		pphr[cntFilled] = &(*pos);
		if (++cntFilled == cntPoints)
			break;
		if (pos->sTimestamp <= *sStart)
			break;
		if ((sTarget -= sStep) <= 0.0) {
			pphr[cntFilled++] = NULL;
			break;
		}
	}

	if (cntFilled) {
		*graphData = new uint32[4 * cntFilled];
		*connData = new uint32[2 * cntFilled];
		for (unsigned int i = 0; i < cntFilled; i++) {
			HR *phr = pphr[cntFilled - i - 1];
			if (phr) {
				(*graphData)[4 * i] = ENDIAN_HTONL((uint32)(phr->kBpsDownCur * 1024.0));
				(*graphData)[4 * i + 1] = ENDIAN_HTONL((uint32)(phr->kBpsUpCur * 1024.0));
				(*graphData)[4 * i + 2] = ENDIAN_HTONL((uint32)phr->cntConnections);
				(*graphData)[4 * i + 3] = ENDIAN_HTONL((uint32)phr->kadNodesCur);
				(*connData)[2 * i] = ENDIAN_HTONL((uint32)phr->cntUploads);
				(*connData)[2 * i + 1] = ENDIAN_HTONL((uint32)phr->cntDownloads);
			} else {
				(*graphData)[4 * i] = (*graphData)[4 * i + 1] = 0;
				(*graphData)[4 * i + 2] = (*graphData)[4 * i + 3] = 0;
				(*connData)[2 * i] = (*connData)[2 * i + 1] = 0;
			}
		}
		// Session totals come from the latest sampled point, so the graph's session-average
		// line matches the kBytesReceived / sTimestamp value monolithic amule plots, rather
		// than making amulegui integrate locally from connect time, which diverges whenever
		// it attaches to a long-running daemon.
		//
		// pphr was filled walking rbegin() -> rend(), so [0] is the NEWEST record -- the
		// reverse of the graphData loop above, which reads it backwards to emit points
		// oldest-first. Taking [cntFilled - 1] reported the session total as it stood at
		// the START of the reply, which the client treats as the total at the END and
		// integrates backwards from, driving it negative at once. That was harmless while
		// replies carried a point or two; a backfill makes the two ends the width of the
		// graph. [0] is also always a real record, the NULL sentinel landing at the oldest
		// end.
		HR *latest = pphr[0];
		if (latest) {
			sessionDlKBytes = (uint64)latest->kBytesReceived;
			sessionUlKBytes = (uint64)latest->kBytesSent;
			sessionKadTotal = latest->kadNodesTotal;
			sessionTimespanSec = latest->sTimestamp;
		}
	}

	delete[] pphr;

	*sStart = LastTimeStamp;

	return cntFilled;
}

#endif // !CLIENT_GUI -- ComputeAverages is shared too.

void CStatistics::ComputeAverages(HR **pphr, // pointer to (end of) array of assembled history records
	listRPOS pos,                        // position in history list from which to backtrack
	unsigned cntFilled,                  // number of points in the sample data
	double sStep,                        // time difference between two samples
	const std::vector<float *> &ppf,     // an array of pointers to arrays of floats with sample data
	StatsGraphType which_graph)          // the graph which will receive the points
{
	double sTarget, kValueRun;
	uint64 avgTime = average_minutes * 60;
	unsigned nBtPoints = (unsigned)(avgTime / sStep);

	CPreciseRateCounter *runningAvg = NULL;
	switch (which_graph) {
	case GRAPH_DOWN:
		runningAvg = &m_graphRunningAvgDown;
		break;
	case GRAPH_UP:
		runningAvg = &m_graphRunningAvgUp;
		break;
	case GRAPH_KAD:
		runningAvg = &m_graphRunningAvgKad;
		break;
	default:
		wxCHECK_RET(false, "ComputeAverages called with unsupported graph type.");
	}

	runningAvg->m_timespan = avgTime * 1000;
	runningAvg->m_tick_history.clear();
	runningAvg->m_byte_history.clear();
	runningAvg->m_total = 0;
	runningAvg->m_tmp_sum = 0;

	if (pos == listHR.rend()) {
		sTarget = 0.0;
	} else {
		sTarget = std::max(0.0, pos->sTimestamp - sStep);
	}

	while (nBtPoints--) {
		while (pos != listHR.rend() && pos->sTimestamp > sTarget)
			++pos; // find next history record
		if (pos != listHR.rend()) {
			runningAvg->m_tick_history.push_front((uint64)(pos->sTimestamp * 1000.0));

			uint32 value = 0;
			switch (which_graph) {
			case GRAPH_DOWN:
				value = (uint32)(pos->kBpsDownCur * 1024.0);
				break;
			case GRAPH_UP:
				value = (uint32)(pos->kBpsUpCur * 1024.0);
				break;
			case GRAPH_KAD:
				value = (uint32)(pos->kadNodesCur * 1024.0);
				break;
			default:
				wxCHECK_RET(false, "ComputeAverages called with unsupported graph type.");
			}

			runningAvg->m_byte_history.push_front(value);
			runningAvg->m_total += value;
		} else {
			break;
		}
		if ((sTarget -= sStep) < 0.0) {
			break;
		}
	};

	// now compute averages in returned arrays, starting with the earliest values
	float *pf1 = ppf[0] + cntFilled - 1; // holds session avg
	float *pf2 = ppf[1] + cntFilled - 1; // holds running avg
	float *pf3 = ppf[2] + cntFilled - 1; // holds current rate

	for (int cnt = cntFilled; cnt > 0; cnt--, pf1--, pf2--, pf3--) {
		HR *phr = *(--pphr);
		if (which_graph == GRAPH_DOWN) {
			kValueRun = phr->kBytesReceived;
			*pf3 = phr->kBpsDownCur;
		} else if (which_graph == GRAPH_UP) {
			kValueRun = phr->kBytesSent;
			*pf3 = phr->kBpsUpCur;
		} else {
			kValueRun = phr->kadNodesTotal;
			*pf3 = phr->kadNodesCur;
		}

		*pf1 = kValueRun / phr->sTimestamp;
		(*runningAvg) += (uint32)(*pf3 * 1024.0);
		runningAvg->CalculateRate((uint64)(phr->sTimestamp * 1000.0));
		*pf2 = (float)(runningAvg->GetRate() / 1024.0);
	}
}

#ifndef CLIENT_GUI

GraphUpdateInfo CStatistics::GetPointsForUpdate()
{
	GraphUpdateInfo update;
	listPOS phr = --listHR.end();
	update.timestamp = (double)phr->sTimestamp;

	m_graphRunningAvgDown += (uint32)(phr->kBpsDownCur * 1024.0);
	m_graphRunningAvgUp += (uint32)(phr->kBpsUpCur * 1024.0);
	// Note: kadNodesCur is multiplied by 1024 since the value is done
	// in other places, so we simply follow suit here to avoid trouble.
	m_graphRunningAvgKad += (uint32)(phr->kadNodesCur * 1024.0);
	m_graphRunningAvgDown.CalculateRate((uint64)(phr->sTimestamp * 1000.0));
	m_graphRunningAvgUp.CalculateRate((uint64)(phr->sTimestamp * 1000.0));
	m_graphRunningAvgKad.CalculateRate((uint64)(phr->sTimestamp * 1000.0));

	update.downloads[0] = phr->kBytesReceived / phr->sTimestamp;
	update.downloads[1] = m_graphRunningAvgDown.GetRate() / 1024.0;
	update.downloads[2] = phr->kBpsDownCur;

	update.uploads[0] = phr->kBytesSent / phr->sTimestamp;
	update.uploads[1] = m_graphRunningAvgUp.GetRate() / 1024.0;
	update.uploads[2] = phr->kBpsUpCur;

	update.connections[0] = (float)phr->cntUploads;
	update.connections[1] = (float)phr->cntConnections;
	update.connections[2] = (float)phr->cntDownloads;

	update.kadnodes[0] = phr->kadNodesTotal / phr->sTimestamp;
	update.kadnodes[1] = m_graphRunningAvgKad.GetRate() / 1024.0;
	update.kadnodes[2] = phr->kadNodesCur;

	return update;
}

/* ------------------------------- TREE ---------------------------- */

void CStatistics::InitStatsTree()
{
	s_statTree = (new CStatTreeItemBase(wxTRANSLATE("Statistics")))->SetKey("statistics");

	CStatTreeItemBase *tmpRoot1;
	CStatTreeItemBase *tmpRoot2;

	s_uptime = static_cast<CStatTreeItemTimer *>(
		s_statTree->AddChild(new CStatTreeItemTimer(wxTRANSLATE("Uptime: %s"))));

	tmpRoot1 = s_statTree->AddChild(
		(new CStatTreeItemBase(wxTRANSLATE("Transfer"), stSortChildren))->SetKey("transfer"));

	tmpRoot2 = tmpRoot1->AddChild((new CStatTreeItemBase(wxTRANSLATE("Uploads")))->SetKey("uploads"), 2);
	s_sessionUpload = static_cast<CStatTreeItemUlDlCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemUlDlCounter(wxTRANSLATE("Uploaded Data (Session (Total)): %s"),
			theStats::GetTotalSentBytes,
			stSortChildren | stSortByValue)));
	// Children will be added on-the-fly
	s_totalUpOverhead = static_cast<CStatTreeItemPacketTotals *>(tmpRoot2->AddChild(
		new CStatTreeItemPacketTotals(wxTRANSLATE("Total Overhead (Packets): %s"))));
	s_fileReqUpOverhead = static_cast<CStatTreeItemPackets *>(tmpRoot2->AddChild(
		new CStatTreeItemPackets(wxTRANSLATE("File Request Overhead (Packets): %s"))));
	s_totalUpOverhead->AddPacketCounter(s_fileReqUpOverhead);
	s_sourceXchgUpOverhead = static_cast<CStatTreeItemPackets *>(tmpRoot2->AddChild(
		new CStatTreeItemPackets(wxTRANSLATE("Source Exchange Overhead (Packets): %s"))));
	s_totalUpOverhead->AddPacketCounter(s_sourceXchgUpOverhead);
	s_serverUpOverhead = static_cast<CStatTreeItemPackets *>(
		tmpRoot2->AddChild(new CStatTreeItemPackets(wxTRANSLATE("Server Overhead (Packets): %s"))));
	s_totalUpOverhead->AddPacketCounter(s_serverUpOverhead);
	s_kadUpOverhead = static_cast<CStatTreeItemPackets *>(
		tmpRoot2->AddChild(new CStatTreeItemPackets(wxTRANSLATE("Kad Overhead (Packets): %s"))));
	s_totalUpOverhead->AddPacketCounter(s_kadUpOverhead);
	s_cryptUpOverhead = static_cast<CStatTreeItemCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemCounter(wxTRANSLATE("Crypt overhead (UDP): %s"))));
	s_cryptUpOverhead->SetDisplayMode(dmBytes);
#ifdef AMULE_NAT_TRAVERSAL
	s_lowIdToLowIdUpload = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("LowID to LowID Data (Session): %s"))));
	s_lowIdToLowIdUpload->SetDisplayMode(dmBytes);
	s_natTraversalUpload = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("NAT Traversal Data (Session): %s"))));
	s_natTraversalUpload->SetDisplayMode(dmBytes);
#endif
#ifdef ENABLE_IPV6
	s_ipv6Upload = static_cast<CStatTreeItemCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemCounter(wxTRANSLATE("IPv6 Data (Session): %s"))));
	s_ipv6Upload->SetDisplayMode(dmBytes);
#endif
	s_activeUploads = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Active Uploads: %s"))));
	s_waitingUploads = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Waiting Uploads: %s"))));
	s_totalSuccUploads = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("Total successful upload sessions: %s"))));
	s_totalFailedUploads = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("Total failed upload sessions: %s"))));
	s_totalUploadTime = new CStatTreeItemCounter("");
	tmpRoot2->AddChild((new CStatTreeItemAverage(wxTRANSLATE("Average upload time: %s"),
				    s_totalUploadTime,
				    s_totalSuccUploads,
				    dmTime))
				   ->SetKey("upload_avg_time"));

	tmpRoot2 =
		tmpRoot1->AddChild((new CStatTreeItemBase(wxTRANSLATE("Downloads")))->SetKey("downloads"), 1);
	s_sessionDownload = static_cast<CStatTreeItemUlDlCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemUlDlCounter(wxTRANSLATE("Downloaded Data (Session (Total)): %s"),
			theStats::GetTotalReceivedBytes,
			stSortChildren | stSortByValue)));
	// Children will be added on-the-fly
	s_totalDownOverhead = static_cast<CStatTreeItemPacketTotals *>(tmpRoot2->AddChild(
		new CStatTreeItemPacketTotals(wxTRANSLATE("Total Overhead (Packets): %s"))));
	s_fileReqDownOverhead = static_cast<CStatTreeItemPackets *>(tmpRoot2->AddChild(
		new CStatTreeItemPackets(wxTRANSLATE("File Request Overhead (Packets): %s"))));
	s_totalDownOverhead->AddPacketCounter(s_fileReqDownOverhead);
	s_sourceXchgDownOverhead = static_cast<CStatTreeItemPackets *>(tmpRoot2->AddChild(
		new CStatTreeItemPackets(wxTRANSLATE("Source Exchange Overhead (Packets): %s"))));
	s_totalDownOverhead->AddPacketCounter(s_sourceXchgDownOverhead);
	s_serverDownOverhead = static_cast<CStatTreeItemPackets *>(
		tmpRoot2->AddChild(new CStatTreeItemPackets(wxTRANSLATE("Server Overhead (Packets): %s"))));
	s_totalDownOverhead->AddPacketCounter(s_serverDownOverhead);
	s_kadDownOverhead = static_cast<CStatTreeItemPackets *>(
		tmpRoot2->AddChild(new CStatTreeItemPackets(wxTRANSLATE("Kad Overhead (Packets): %s"))));
	s_totalDownOverhead->AddPacketCounter(s_kadDownOverhead);
	s_cryptDownOverhead = static_cast<CStatTreeItemCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemCounter(wxTRANSLATE("Crypt overhead (UDP): %s"))));
	s_cryptDownOverhead->SetDisplayMode(dmBytes);
#ifdef AMULE_NAT_TRAVERSAL
	s_lowIdToLowIdDownload = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("LowID to LowID Data (Session): %s"))));
	s_lowIdToLowIdDownload->SetDisplayMode(dmBytes);
	s_natTraversalDownload = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("NAT Traversal Data (Session): %s"))));
	s_natTraversalDownload->SetDisplayMode(dmBytes);
#endif
#ifdef ENABLE_IPV6
	s_ipv6Download = static_cast<CStatTreeItemCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemCounter(wxTRANSLATE("IPv6 Data (Session): %s"))));
	s_ipv6Download->SetDisplayMode(dmBytes);
#endif
	s_foundSources = static_cast<CStatTreeItemCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemCounter(wxTRANSLATE("Found Sources: %s"), stSortChildren | stSortByValue)));
	s_activeDownloads = static_cast<CStatTreeItemNativeCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemNativeCounter(wxTRANSLATE("Active Downloads (chunks): %s"))));

	tmpRoot1->AddChild((new CStatTreeItemRatio(wxTRANSLATE("Session UL:DL Ratio (Total): %s"),
				    s_sessionUpload,
				    s_sessionDownload,
				    theStats::GetTotalSentBytes,
				    theStats::GetTotalReceivedBytes))
				   ->SetKey("ul_dl_ratio"),
		3);

	tmpRoot1 = s_statTree->AddChild(
		(new CStatTreeItemBase(wxTRANSLATE("Connection")))->SetKey("connection"));
	tmpRoot1->AddChild(
		(new CStatTreeItemAverageSpeed(
			 wxTRANSLATE("Average download rate (Session): %s"), s_sessionDownload, s_uptime))
			->SetKey("avg_download_rate"));
	tmpRoot1->AddChild(
		(new CStatTreeItemAverageSpeed(
			 wxTRANSLATE("Average upload rate (Session): %s"), s_sessionUpload, s_uptime))
			->SetKey("avg_upload_rate"));
	s_downloadrate = static_cast<CStatTreeItemRateCounter *>(tmpRoot1->AddChild(
		new CStatTreeItemRateCounter(wxTRANSLATE("Max download rate (Session): %s"), true, 30000)));
	s_uploadrate = static_cast<CStatTreeItemRateCounter *>(tmpRoot1->AddChild(
		new CStatTreeItemRateCounter(wxTRANSLATE("Max upload rate (Session): %s"), true, 30000)));
	s_reconnects = static_cast<CStatTreeItemReconnects *>(
		tmpRoot1->AddChild(new CStatTreeItemReconnects(wxTRANSLATE("Reconnects: %i"))));
	s_sinceFirstTransfer = static_cast<CStatTreeItemTimer *>(tmpRoot1->AddChild(
		new CStatTreeItemTimer(wxTRANSLATE("Time Since First Transfer: %s"), stHideIfZero)));
	s_sinceConnected = static_cast<CStatTreeItemTimer *>(
		tmpRoot1->AddChild(new CStatTreeItemTimer(wxTRANSLATE("Connected To Server Since: %s"))));
	s_activeConnections = static_cast<CStatTreeItemCounterMax *>(tmpRoot1->AddChild(
		new CStatTreeItemCounterMax(wxTRANSLATE("Active Connections (estimate): %i"))));
	s_limitReached = static_cast<CStatTreeItemMaxConnLimitReached *>(tmpRoot1->AddChild(
		new CStatTreeItemMaxConnLimitReached(wxTRANSLATE("Max Connection Limit Reached: %s"))));
	s_avgConnections = static_cast<CStatTreeItemSimple *>(tmpRoot1->AddChild(
		new CStatTreeItemSimple(wxTRANSLATE("Average Connections (estimate): %g"))));
	s_avgConnections->SetValue(0.0);
	tmpRoot1->AddChild((new CStatTreeItemPeakConnections(wxTRANSLATE("Peak Connections (estimate): %i")))
				   ->SetKey("peak_connections"));

	s_clients = static_cast<CStatTreeItemHiddenCounter *>(s_statTree->AddChild(
		new CStatTreeItemHiddenCounter(wxTRANSLATE("Clients"), stSortChildren | stSortByValue)));
	s_unknown = static_cast<CStatTreeItemCounter *>(
		s_clients->AddChild(new CStatTreeItemCounter(wxTRANSLATE("Unknown: %s")), 6));
#ifdef __DEBUG__
	s_hasSocket = static_cast<CStatTreeItemNativeCounter *>(
		s_clients->AddChild(new CStatTreeItemNativeCounter("HasSocket: %s"), 3));
#endif
	s_filtered = static_cast<CStatTreeItemNativeCounter *>(
		s_clients->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Filtered: %s")), 2));
	s_banned = static_cast<CStatTreeItemNativeCounter *>(
		s_clients->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Banned: %s")), 1));
#ifdef ENABLE_KAD_NODE_PROTECTION
	// Only when the protection that fills it is compiled in: adding the row unconditionally
	// would show a figure that is structurally always zero, which reads as "nothing is being
	// banned" rather than "nothing here can ban".
	s_kadBanned = static_cast<CStatTreeItemNativeCounter *>(s_clients->AddChild(
		new CStatTreeItemNativeCounter(wxTRANSLATE("Kad banned addresses: %s")), 1));
#endif

	s_clients->AddChild(
		(new CStatTreeItemTotalClients(wxTRANSLATE("Total: %i Known: %i"), s_clients, s_unknown))
			->SetKey("clients_total"),
		0x80000000);

	// TODO: Use counters?
	tmpRoot1 = s_statTree->AddChild((new CStatTreeItemBase(wxTRANSLATE("Servers")))->SetKey("servers"));
	s_workingServers = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Working Servers: %i"))));
	s_failedServers = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Failed Servers: %i"))));
	s_totalServers = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot1->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Total: %s"))));
	s_deletedServers = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot1->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Deleted Servers: %s"))));
	s_filteredServers = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot1->AddChild(new CStatTreeItemNativeCounter(wxTRANSLATE("Filtered Servers: %s"))));
	s_usersOnWorking = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Users on Working Servers: %llu"))));
	s_filesOnWorking = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Files on Working Servers: %llu"))));
	s_totalUsers = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Total Users: %llu"))));
	s_totalFiles = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Total Files: %llu"))));
	s_serverOccupation = static_cast<CStatTreeItemSimple *>(
		tmpRoot1->AddChild(new CStatTreeItemSimple(wxTRANSLATE("Server Occupation: %.2f%%"))));
	s_serverOccupation->SetValue(0.0);

	tmpRoot1 = s_statTree->AddChild(
		(new CStatTreeItemBase(wxTRANSLATE("Shared Files")))->SetKey("shared_files"));
	s_numberOfShared = static_cast<CStatTreeItemCounter *>(
		tmpRoot1->AddChild(new CStatTreeItemCounter(wxTRANSLATE("Number of Shared Files: %s"))));
	s_sizeOfShare = static_cast<CStatTreeItemCounter *>(
		tmpRoot1->AddChild(new CStatTreeItemCounter(wxTRANSLATE("Total size of Shared Files: %s"))));
	s_sizeOfShare->SetDisplayMode(dmBytes);
	tmpRoot1->AddChild(
		(new CStatTreeItemAverage(
			 wxTRANSLATE("Average file size: %s"), s_sizeOfShare, s_numberOfShared, dmBytes))
			->SetKey("shared_avg_size"));

	// Counters for bug reports. English only: translating them would cost translators
	// more than it gives users.
	CStatTreeItemBase *const diagnostics = s_statTree->AddChild(
		(new CStatTreeItemBase(wxTRANSLATE("Diagnostics")))->SetKey("diagnostics"));
	tmpRoot1 = diagnostics->AddChild((new CStatTreeItemBase("Kad Buddies"))->SetKey("kad_buddies"));
	CStatTreeItemBase *serving = tmpRoot1->AddChild(
		(new CStatTreeItemBase("Serving Firewalled Nodes"))->SetKey("kad_buddies_serving"));
	CStatTreeItemBase *own =
		tmpRoot1->AddChild((new CStatTreeItemBase("Our Own Buddy"))->SetKey("kad_buddies_own"));
	s_kadBuddyRows.clear();
	for (const KadBuddyRow &row : kadBuddyRows) {
		auto *item = new CStatTreeItemSimple(row.label, stNone, row.mode);
		item->SetKey(row.key);
		(row.serving ? serving : own)->AddChild(item);
		s_kadBuddyRows.push_back(item);
	}
#ifdef AMULE_NAT_TRAVERSAL
	for (const KadBuddyRow &row : kadRendezvousRows) {
		auto *item = new CStatTreeItemSimple(row.label, stNone, row.mode);
		item->SetKey(row.key);
		own->AddChild(item);
		s_kadBuddyRows.push_back(item);
	}
#endif

	{
		// What each Kad request handler learned about receiver keys, per handler rather than as one
		// total: only the publishes can ever carry a key reliably, so a single figure would hide the
		// handlers that never can and say nothing about the ones that can.
		CStatTreeItemBase *const keys = diagnostics->AddChild(
			(new CStatTreeItemBase("Kad Receiver Keys"))->SetKey("kad_receiver_keys"));
		// In EKadReceiverKeyHandler order.
		struct HandlerItem
		{
			wxString name;
			const char *validKey;
			const char *missingKey;
		};
		const HandlerItem handlers[] = {
			{ "Keyword publish",
				"kad_recv_key_keyword_publish_valid",
				"kad_recv_key_keyword_publish_missing" },
			{ "Source publish",
				"kad_recv_key_source_publish_valid",
				"kad_recv_key_source_publish_missing" },
			{ "Notes publish",
				"kad_recv_key_notes_publish_valid",
				"kad_recv_key_notes_publish_missing" },
			{ "Firewall check",
				"kad_recv_key_firewall_check_valid",
				"kad_recv_key_firewall_check_missing" },
			{ "Firewall check 2",
				"kad_recv_key_firewall_check2_valid",
				"kad_recv_key_firewall_check2_missing" },
			{ "Find buddy", "kad_recv_key_find_buddy_valid", "kad_recv_key_find_buddy_missing" },
			{ "Callback", "kad_recv_key_callback_valid", "kad_recv_key_callback_missing" },
		};
		static_assert(std::extent_v<decltype(handlers)> ==
				      static_cast<std::size_t>(EKadReceiverKeyHandler::Count),
			"one stats item per receiver key handler");
		for (std::size_t i = 0; i < static_cast<std::size_t>(EKadReceiverKeyHandler::Count); ++i) {
			CStatTreeItemBase *const handler =
				keys->AddChild(new CStatTreeItemBase(handlers[i].name));
			s_kadReceiverKeyValid[i] = static_cast<CStatTreeItemNativeCounter *>(
				handler->AddChild(new CStatTreeItemNativeCounter("Keys valid: %s"), 1));
			s_kadReceiverKeyValid[i]->SetKey(wxString::FromAscii(handlers[i].validKey));
			s_kadReceiverKeyMissing[i] = static_cast<CStatTreeItemNativeCounter *>(
				handler->AddChild(new CStatTreeItemNativeCounter("Keys missing: %s"), 1));
			s_kadReceiverKeyMissing[i]->SetKey(wxString::FromAscii(handlers[i].missingKey));
		}
	}

#if defined(AMULE_UTP_TRANSPORT) || defined(AMULE_QUIC_TRANSPORT) || defined(AMULE_NAT_TRAVERSAL)
	tmpRoot2 = diagnostics->AddChild(
		(new CStatTreeItemBase("NAT Traversal (Session)"))->SetKey("nat_traversal"));
#endif
#ifdef AMULE_NAT_TRAVERSAL
	s_serverHolePunchAttempts = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter("Server Hole Punches: %s")));
	s_serverHolePunchSuccesses = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter("Successful Server Hole Punches: %s")));
	s_natCallbackAttempts = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter("NAT Callbacks: %s")));
	s_natCallbackSuccesses = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter("Successful NAT Callbacks: %s")));
#endif
#ifdef AMULE_UTP_TRANSPORT
	s_utpStreamMoves = static_cast<CStatTreeItemNativeCounter *>(
		tmpRoot2->AddChild(new CStatTreeItemNativeCounter("uTP Streams Moved to a New Port: %s")));
#endif
#ifdef AMULE_QUIC_TRANSPORT
	s_quicConnectionMoves = static_cast<CStatTreeItemNativeCounter *>(tmpRoot2->AddChild(
		new CStatTreeItemNativeCounter("QUIC Connections Moved to a New Port: %s")));
#endif
#ifdef AMULE_NAT_TRAVERSAL
	// The direct path uses no buddy, so its rows sit here, not under Kad Buddies. One node per
	// role, since both roles have a "Requests Connected" row.
	CStatTreeItemBase *const directServed = tmpRoot2->AddChild(
		(new CStatTreeItemBase("Direct NAT-T, Served"))->SetKey("natt_direct_served"));
	CStatTreeItemBase *const directRequested = tmpRoot2->AddChild(
		(new CStatTreeItemBase("Direct NAT-T, Requested"))->SetKey("natt_direct_requested"));
	s_nattDirectRows.clear();
	for (const KadBuddyRow &row : nattDirectRows) {
		auto *item = new CStatTreeItemSimple(row.label, stNone, row.mode);
		item->SetKey(row.key);
		(row.serving ? directServed : directRequested)->AddChild(item);
		s_nattDirectRows.push_back(item);
	}
#endif

#ifdef ENABLE_IPV6
	{
		CStatTreeItemBase *const ipv6 =
			diagnostics->AddChild((new CStatTreeItemBase("IPv6 (Session)"))->SetKey("ipv6"));
		struct EventItem
		{
			const char *label;
			const char *key;
		};
		// In EIPv6Event order.
		const EventItem events[] = {
			{ "Connections Dialled: %s", "ipv6_dials" },
			{ "Dials Answered: %s", "ipv6_dials_answered" },
			{ "Dials Not Answered: %s", "ipv6_dials_unanswered" },
			{ "Inbound Hellos From Outside Our /48: %s", "ipv6_inbound_hellos" },
			{ "Hellos With an IPv6 Address: %s", "ipv6_hellos_with_address" },
			{ "Server Sources Accepted: %s", "ipv6_server_sources_accepted" },
			{ "Server Sources Ignored: %s", "ipv6_server_sources_ignored" },
		};
		static_assert(std::extent_v<decltype(events)> == static_cast<std::size_t>(EIPv6Event::Count),
			"one stats item per IPv6 event");
		for (std::size_t i = 0; i < static_cast<std::size_t>(EIPv6Event::Count); ++i) {
			s_ipv6Events[i] = static_cast<CStatTreeItemNativeCounter *>(
				ipv6->AddChild(new CStatTreeItemNativeCounter(events[i].label)));
			s_ipv6Events[i]->SetKey(events[i].key);
		}
	}
#endif
	{
		CStatTreeItemBase *const routes = diagnostics->AddChild(
			(new CStatTreeItemBase("Source Contact Routes (Session)"))->SetKey("source_routes"));
		struct EventItem
		{
			const char *label;
			const char *key;
		};
		// In ESourceRouteEvent order.
		const EventItem events[] = {
			{ "Next Route Tried After a Failed One: %s", "source_routes_next_route" },
			{ "Fallback Server Routes Used: %s", "source_routes_fallback_server_route" },
			{ "Last-Resort IPv4 Addresses Used: %s", "source_routes_fallback_ipv4" },
			{ "Last-Resort IPv6 Addresses Used: %s", "source_routes_fallback_ipv6" },
			{ "Chains Restored After Every Route Failed: %s", "source_routes_chain_restored" },
			{ "Sources Reached After a Failed Route: %s", "source_routes_reached_after_failure" },
			{ "Copies That Added a Route: %s", "source_routes_merge_took_route" },
			{ "Copies Kept Only as a Fallback: %s", "source_routes_merge_kept_fallback" },
			{ "Sources That Gained Another Origin: %s", "source_routes_origin_gained" },
			{ "Other Hosts Refused on an Unproven Route: %s",
				"source_routes_other_host_refused" },
			{ "Other Hosts Kept Apart From a Source: %s", "source_routes_other_host_kept_apart" },
		};
		static_assert(
			std::extent_v<decltype(events)> == static_cast<std::size_t>(ESourceRouteEvent::Count),
			"one stats item per source route event");
		for (std::size_t i = 0; i < static_cast<std::size_t>(ESourceRouteEvent::Count); ++i) {
			s_sourceRouteEvents[i] = static_cast<CStatTreeItemNativeCounter *>(
				routes->AddChild(new CStatTreeItemNativeCounter(events[i].label)));
			s_sourceRouteEvents[i]->SetKey(events[i].key);
		}
	}
	{
		CStatTreeItemBase *const publishing =
			diagnostics->AddChild((new CStatTreeItemBase("Publishing"))->SetKey("publishing"));
		CStatTreeItemBase *const kad = publishing->AddChild(
			(new CStatTreeItemBase("Kad Sources"))->SetKey("publishing_kad"));
		CStatTreeItemBase *const ed2k = publishing->AddChild(
			(new CStatTreeItemBase("eD2k Server"))->SetKey("publishing_ed2k"));
		CStatTreeItemBase *const exchange = diagnostics->AddChild(
			(new CStatTreeItemBase("Source Exchange (Session)"))->SetKey("source_exchange"));
		// Current state: nodes keep a source entry for KADEMLIAREPUBLISHTIMES.
		const auto addNow = [](CStatTreeItemBase *parent, const char *label, const char *key) {
			auto *item = new CStatTreeItemSimple(label);
			item->SetKey(key);
			parent->AddChild(item);
			return item;
		};
		s_kadPublishedNow = addNow(kad, "Files Published Now: %llu", "publishing_kad_published");
		s_kadPublishedNow->SetValue(uint64(0));
		s_kadPublishedShare =
			addNow(kad, "Shared Files Published Now: %.1f%%", "publishing_kad_published_share");
		s_kadPublishedShare->SetValue(0.0);
		s_kadPublishedWellNow = addNow(kad,
			"Files Acknowledged by 5 or More Nodes: %llu",
			"publishing_kad_published_5_nodes");
		s_kadPublishedWellNow->SetValue(uint64(0));
		s_ed2kOfferedNow = addNow(
			ed2k, "Files Offered to the Connected Server: %llu", "publishing_ed2k_offered");
		s_ed2kOfferedNow->SetValue(uint64(0));
		s_ed2kOfferedShare =
			addNow(ed2k, "Shared Files Offered: %.1f%%", "publishing_ed2k_offered_share");
		s_ed2kOfferedShare->SetValue(0.0);

		struct EventItem
		{
			CStatTreeItemBase *parent;
			const char *label;
			const char *key;
		};
		// In EPublishEvent order.
		const EventItem events[] = {
			{ kad, "Lookups Started (Session): %s", "publishing_kad_lookups" },
			{ kad, "Stores Sent (Session): %s", "publishing_kad_stores_sent" },
			{ kad, "Stores Acknowledged (Session): %s", "publishing_kad_stores_acknowledged" },
			{ ed2k, "Offer Lists Sent (Session): %s", "publishing_ed2k_offer_lists" },
			{ ed2k, "Files Offered (Session): %s", "publishing_ed2k_files_offered" },
			{ exchange, "Requests Received: %s", "source_exchange_requests" },
			{ exchange, "Requests Answered: %s", "source_exchange_answered" },
			{ exchange, "Not Answered, Asked Too Soon: %s", "source_exchange_too_soon" },
			{ exchange, "Not Answered, No Sources to Give: %s", "source_exchange_no_sources" },
			{ exchange, "Not Answered, Unknown File: %s", "source_exchange_unknown_file" },
			{ exchange, "Not Answered, Unsupported Version: %s", "source_exchange_unsupported" },
			{ exchange, "Sources Sent: %s", "source_exchange_sources_sent" },
			{ exchange, "Extended Answers Sent: %s", "source_exchange_extended_answers" },
			{ exchange, "Extended Sources Sent: %s", "source_exchange_extended_sources" },
			{ exchange,
				"LowID Sources Sent With a Buddy Route: %s",
				"source_exchange_lowid_routed_sources" },
		};
		static_assert(
			std::extent_v<decltype(events)> == static_cast<std::size_t>(EPublishEvent::Count),
			"one stats item per publishing event");
		for (std::size_t i = 0; i < static_cast<std::size_t>(EPublishEvent::Count); ++i) {
			s_publishEvents[i] = static_cast<CStatTreeItemCounter *>(
				events[i].parent->AddChild(new CStatTreeItemCounter(events[i].label)));
			s_publishEvents[i]->SetKey(events[i].key);
		}

		// Kad buddy pointer (#2513): what our pointer makes reachable, and what our lookups of
		// other sources' pointers did.
		CStatTreeItemBase *const pointer = diagnostics->AddChild(
			(new CStatTreeItemBase("Kad Buddy Pointer"))->SetKey("kad_pointer"));
		s_kadPointerReachableNow =
			addNow(pointer, "Files Reachable by Pointer Now: %llu", "kad_pointer_reachable");
		s_kadPointerReachableNow->SetValue(uint64(0));
		s_kadPointerReachableShare = addNow(pointer,
			"Shared Files Reachable by Pointer Now: %.1f%%",
			"kad_pointer_reachable_share");
		s_kadPointerReachableShare->SetValue(0.0);
		// In EKadPointerEvent order.
		const EventItem pointerEvents[] = {
			{ pointer, "Source Pointer Lookups (Session): %s", "kad_pointer_lookups" },
			{ pointer, "Lookups That Found a Buddy (Session): %s", "kad_pointer_lookups_found" },
			{ pointer, "Lookups That Found None (Session): %s", "kad_pointer_lookups_missed" },
			{ pointer,
				"Lookups Not Started, Too Many Running (Session): %s",
				"kad_pointer_lookups_busy" },
			{ pointer,
				"Sources Reached Through a Pointer (Session): %s",
				"kad_pointer_sources_reached" },
		};
		static_assert(std::extent_v<decltype(pointerEvents)> ==
				      static_cast<std::size_t>(EKadPointerEvent::Count),
			"one stats item per pointer event");
		for (std::size_t i = 0; i < static_cast<std::size_t>(EKadPointerEvent::Count); ++i) {
			s_kadPointerEvents[i] = static_cast<CStatTreeItemCounter *>(
				pointer->AddChild(new CStatTreeItemCounter(pointerEvents[i].label)));
			s_kadPointerEvents[i]->SetKey(pointerEvents[i].key);
		}
	}

	// Stable machine keys for API consumers (EC_TAG_STAT_NODE_KEY), assigned here so
	// they stay fixed regardless of label wording or translation.
	s_uptime->SetKey("uptime");
	s_sessionUpload->SetKey("upload_data");
	s_totalUpOverhead->SetKey("upload_total_overhead");
	s_fileReqUpOverhead->SetKey("upload_filereq_overhead");
	s_sourceXchgUpOverhead->SetKey("upload_srcexch_overhead");
	s_serverUpOverhead->SetKey("upload_server_overhead");
	s_kadUpOverhead->SetKey("upload_kad_overhead");
	s_cryptUpOverhead->SetKey("upload_crypt_overhead");
	s_activeUploads->SetKey("active_uploads");
	s_waitingUploads->SetKey("waiting_uploads");
	s_totalSuccUploads->SetKey("upload_sessions_success");
	s_totalFailedUploads->SetKey("upload_sessions_failed");
	s_sessionDownload->SetKey("download_data");
	s_totalDownOverhead->SetKey("download_total_overhead");
	s_fileReqDownOverhead->SetKey("download_filereq_overhead");
	s_sourceXchgDownOverhead->SetKey("download_srcexch_overhead");
	s_serverDownOverhead->SetKey("download_server_overhead");
	s_kadDownOverhead->SetKey("download_kad_overhead");
	s_cryptDownOverhead->SetKey("download_crypt_overhead");
	s_foundSources->SetKey("found_sources");
	s_activeDownloads->SetKey("active_downloads");
	s_downloadrate->SetKey("max_download_rate");
	s_uploadrate->SetKey("max_upload_rate");
	s_reconnects->SetKey("reconnects");
	s_sinceFirstTransfer->SetKey("since_first_transfer");
	s_sinceConnected->SetKey("connected_since");
	s_activeConnections->SetKey("active_connections");
	s_limitReached->SetKey("max_conn_limit_reached");
	s_avgConnections->SetKey("avg_connections");
	s_clients->SetKey("clients");
	s_unknown->SetKey("clients_unknown");
	s_filtered->SetKey("clients_filtered");
	s_banned->SetKey("clients_banned");
#ifdef ENABLE_KAD_NODE_PROTECTION
	s_kadBanned->SetKey("clients_kad_banned");
#endif
#ifdef AMULE_NAT_TRAVERSAL
	s_lowIdToLowIdUpload->SetKey("upload_lowid_to_lowid_data");
	s_lowIdToLowIdDownload->SetKey("download_lowid_to_lowid_data");
	s_natTraversalUpload->SetKey("upload_nat_traversal_data");
	s_natTraversalDownload->SetKey("download_nat_traversal_data");
	s_serverHolePunchAttempts->SetKey("natt_server_punch_attempts");
	s_serverHolePunchSuccesses->SetKey("natt_server_punch_successes");
	s_natCallbackAttempts->SetKey("natt_callback_attempts");
	s_natCallbackSuccesses->SetKey("natt_callback_successes");
#endif
#ifdef AMULE_UTP_TRANSPORT
	s_utpStreamMoves->SetKey("natt_utp_stream_moves");
#endif
#ifdef AMULE_QUIC_TRANSPORT
	s_quicConnectionMoves->SetKey("natt_quic_connection_moves");
#endif
#ifdef ENABLE_IPV6
	s_ipv6Upload->SetKey("upload_ipv6_data");
	s_ipv6Download->SetKey("download_ipv6_data");
#endif
	s_workingServers->SetKey("servers_working");
	s_failedServers->SetKey("servers_failed");
	s_totalServers->SetKey("servers_total");
	s_deletedServers->SetKey("servers_deleted");
	s_filteredServers->SetKey("servers_filtered");
	s_usersOnWorking->SetKey("servers_users_working");
	s_filesOnWorking->SetKey("servers_files_working");
	s_totalUsers->SetKey("servers_total_users");
	s_totalFiles->SetKey("servers_total_files");
	s_serverOccupation->SetKey("servers_occupation");
	s_numberOfShared->SetKey("shared_count");
	s_sizeOfShare->SetKey("shared_size");
}

void CStatistics::UpdateStatsTree()
{
	// get sort orders right
	s_sessionUpload->ReSortChildren();
	s_sessionDownload->ReSortChildren();
	s_clients->ReSortChildren();
	s_foundSources->ReSortChildren();
	// TODO: sort OS_Info subtrees.

	s_avgConnections->SetValue(theApp->listensocket->GetAverageConnections());

	// get serverstats
	// TODO: make these realtime, too
	uint32 servfail;
	uint32 servuser;
	uint32 servfile;
	uint32 servtuser;
	uint32 servtfile;
	float servocc;
	theApp->serverlist->GetStatus(servfail, servuser, servfile, servtuser, servtfile, servocc);
	const std::vector<uint64> buddyValues = KadBuddyRowValues(*theApp->clientlist);
	wxASSERT(buddyValues.size() == s_kadBuddyRows.size());
	for (std::size_t i = 0; i < s_kadBuddyRows.size() && i < buddyValues.size(); ++i) {
		s_kadBuddyRows[i]->SetValue(buddyValues[i]);
	}
#ifdef AMULE_NAT_TRAVERSAL
	const std::vector<uint64> directValues = NattDirectRowValues();
	wxASSERT(directValues.size() == s_nattDirectRows.size());
	for (std::size_t i = 0; i < s_nattDirectRows.size() && i < directValues.size(); ++i) {
		s_nattDirectRows[i]->SetValue(directValues[i]);
	}
#endif
	const CSharedFileList::SPublishingState publishing = theApp->sharedfiles->GetPublishingState();
	const double shared = publishing.shared ? static_cast<double>(publishing.shared) : 1.0;
	s_kadPublishedNow->SetValue(publishing.kadPublished);
	s_kadPublishedShare->SetValue(100.0 * static_cast<double>(publishing.kadPublished) / shared);
	s_kadPublishedWellNow->SetValue(publishing.kadPublishedWell);
	s_kadPointerReachableNow->SetValue(publishing.kadPointerReachable);
	s_kadPointerReachableShare->SetValue(
		100.0 * static_cast<double>(publishing.kadPointerReachable) / shared);
	// Offered flags outlive a disconnection; nothing is offered without a server.
	const uint64 offered = theApp->IsConnectedED2K() ? publishing.ed2kOffered : 0;
	s_ed2kOfferedNow->SetValue(offered);
	s_ed2kOfferedShare->SetValue(100.0 * static_cast<double>(offered) / shared);
	s_workingServers->SetValue((uint64)((*s_totalServers) - servfail));
	s_failedServers->SetValue((uint64)servfail);
	s_usersOnWorking->SetValue((uint64)servuser);
	s_filesOnWorking->SetValue((uint64)servfile);
	s_totalUsers->SetValue((uint64)servtuser);
	s_totalFiles->SetValue((uint64)servtfile);
	s_serverOccupation->SetValue(servocc);
}

void CStatistics::AddSourceOrigin(unsigned origin)
{
	CStatTreeItemCounter *counter =
		static_cast<CStatTreeItemCounter *>(s_foundSources->GetChildById(0x0100 + origin));
	if (counter) {
		++(*counter);
	} else {
		counter =
			new CStatTreeItemCounter(OriginToText(origin) + ": %s", stHideIfZero | stShowPercent);
		++(*counter);
		s_foundSources->AddChild(counter, 0x0100 + origin);
	}
}

void CStatistics::RemoveSourceOrigin(unsigned origin)
{
	CStatTreeItemCounter *counter =
		static_cast<CStatTreeItemCounter *>(s_foundSources->GetChildById(0x0100 + origin));
	wxASSERT(counter);
	--(*counter);
}

static uint32 GetSoftID(uint8 SoftType)
{
	// prevent appearing multiple tree entries with the same name
	// this should be kept in sync with GetSoftName().
	switch (SoftType) {
	case SO_OLDEMULE:
		return 0x0100 + SO_EMULE;
	case SO_NEW_SHAREAZA:
	case SO_NEW2_SHAREAZA:
		return 0x0100 + SO_SHAREAZA;
	case SO_NEW2_MLDONKEY:
		return 0x0100 + SO_NEW_MLDONKEY;
	default:
		return 0x0100 + SoftType;
	}
}

void CStatistics::AddDownloadFromSoft(uint8 SoftType, uint32 bytes)
{
	AddReceivedBytes(bytes);

	uint32 id = GetSoftID(SoftType);

	if (s_sessionDownload->HasChildWithId(id)) {
		(*static_cast<CStatTreeItemCounter *>(s_sessionDownload->GetChildById(id))) += bytes;
	} else {
		CStatTreeItemCounter *tmp = new CStatTreeItemCounter(GetSoftName(SoftType) + ": %s");
		tmp->SetDisplayMode(dmBytes);
		(*tmp) += bytes;
		s_sessionDownload->AddChild(tmp, id);
	}
}

void CStatistics::AddUploadToSoft(uint8 SoftType, uint32 bytes)
{
	uint32 id = GetSoftID(SoftType);

	if (s_sessionUpload->HasChildWithId(id)) {
		(*static_cast<CStatTreeItemCounter *>(s_sessionUpload->GetChildById(id))) += bytes;
	} else {
		CStatTreeItemCounter *tmp = new CStatTreeItemCounter(GetSoftName(SoftType) + ": %s");
		tmp->SetDisplayMode(dmBytes);
		(*tmp) += bytes;
		s_sessionUpload->AddChild(tmp, id);
	}
}

#ifdef AMULE_SESSION_TRAFFIC_STATS
void CStatistics::AddSessionTrafficUpload([[maybe_unused]] bool lowIdToLowId,
	[[maybe_unused]] bool natTraversal,
	[[maybe_unused]] bool ipv6,
	[[maybe_unused]] uint32 bytes)
{
#ifdef AMULE_NAT_TRAVERSAL
	if (lowIdToLowId) {
		(*s_lowIdToLowIdUpload) += bytes;
	}
	if (natTraversal) {
		(*s_natTraversalUpload) += bytes;
	}
#endif
#ifdef ENABLE_IPV6
	if (ipv6) {
		(*s_ipv6Upload) += bytes;
	}
#endif
}

void CStatistics::AddSessionTrafficDownload([[maybe_unused]] bool lowIdToLowId,
	[[maybe_unused]] bool natTraversal,
	[[maybe_unused]] bool ipv6,
	[[maybe_unused]] uint32 bytes)
{
#ifdef AMULE_NAT_TRAVERSAL
	if (lowIdToLowId) {
		(*s_lowIdToLowIdDownload) += bytes;
	}
	if (natTraversal) {
		(*s_natTraversalDownload) += bytes;
	}
#endif
#ifdef ENABLE_IPV6
	if (ipv6) {
		(*s_ipv6Download) += bytes;
	}
#endif
}
#endif

inline bool SupportsOSInfo(unsigned clientSoft)
{
	return (clientSoft == SO_AMULE) || (clientSoft == SO_HYDRANODE) || (clientSoft == SO_NEW2_MLDONKEY);
}

// Do some random black magic to strings to get a relatively unique number for them.
static uint32 GetIdFromString(const wxString &str)
{
	uint32 id = 0;
	for (unsigned i = 0; i < str.Length(); ++i) {
		unsigned old_id = id;
		id += (uint32)str.GetChar(i);
		id <<= 2;
		id ^= old_id;
		id -= old_id;
	}
	return (((id >> 1) + id) | 0x00000100) & 0x7fffffff;
}

void CStatistics::AddKnownClient(CUpDownClient *pClient)
{
	++(*s_clients);

	uint32 clientSoft = pClient->GetClientSoft();
	uint32 id = GetSoftID(clientSoft);

	CStatTreeItemCounter *client;

	if (s_clients->HasChildWithId(id)) {
		client = static_cast<CStatTreeItemCounter *>(s_clients->GetChildById(id));
		++(*client);
	} else {
		uint32 flags = stSortChildren | stShowPercent | stHideIfZero;
		if (!SupportsOSInfo(clientSoft)) {
			flags |= stCapChildren;
		}
		client = new CStatTreeItemCounter(GetSoftName(clientSoft) + ": %s", flags);
		++(*client);
		s_clients->AddChild(client, id);
		if (SupportsOSInfo(clientSoft)) {
			client->AddChild((new CStatTreeItemBase(
						  wxTRANSLATE("Version"), stSortChildren | stCapChildren))
						 ->SetKey("client_versions"),
				2);
			client->AddChild((new CStatTreeItemBase(wxTRANSLATE("Operating System"),
						  stSortChildren | stSortByValue))
						 ->SetKey("client_operating_system"),
				1);
		}
	}

	CStatTreeItemBase *versionRoot = SupportsOSInfo(clientSoft) ? client->GetChildById(2) : client;
	uint32 clientVersion = pClient->GetVersion();

	if (versionRoot->HasChildWithId(clientVersion)) {
		CStatTreeItemCounter *version =
			static_cast<CStatTreeItemCounter *>(versionRoot->GetChildById(clientVersion));
		++(*version);
	} else {
		const wxString &versionStr = pClient->GetVersionString();
		CStatTreeItemCounter *version = new CStatTreeItemCounter(
			(versionStr.IsEmpty() ? wxString(wxTRANSLATE("Unknown")) : versionStr) + ": %s",
			stShowPercent | stHideIfZero);
		version->SetKey("client_version");
		// Raw version string (empty for "Unknown" -> tag omitted), so API
		// clients read it without parsing the composite label.
		version->SetRawValue(versionStr);
		++(*version);
		versionRoot->AddChild(version, clientVersion, SupportsOSInfo(clientSoft));
	}

	if (SupportsOSInfo(clientSoft)) {
		const wxString &OSInfo = pClient->GetClientOSInfo();
		uint32 OS_ID = OSInfo.IsEmpty() ? 0 : GetIdFromString(OSInfo);
		CStatTreeItemBase *OSRoot = client->GetChildById(1);
		CStatTreeItemCounter *OSNode =
			static_cast<CStatTreeItemCounter *>(OSRoot->GetChildById(OS_ID));
		if (OSNode) {
			++(*OSNode);
		} else {
			// The label is a CFormat string and OSInfo comes from the peer.
			OSNode = new CStatTreeItemCounter(
				CFormat::Escape(OS_ID ? OSInfo : wxString(wxTRANSLATE("Not Received"))) +
					": %s",
				stShowPercent | stHideIfZero);
			OSNode->SetKey("client_os");
			// Raw OS string (empty for "Not Received" -> tag omitted).
			OSNode->SetRawValue(OSInfo);
			++(*OSNode);
			OSRoot->AddChild(OSNode, OS_ID, true);
		}
	}
}

void CStatistics::RemoveKnownClient(uint32 clientSoft, uint32 clientVersion, const wxString &OSInfo)
{
	--(*s_clients);

	uint32 id = GetSoftID(clientSoft);

	CStatTreeItemCounter *client = static_cast<CStatTreeItemCounter *>(s_clients->GetChildById(id));
	wxASSERT(client);
	--(*client);

	CStatTreeItemBase *versionRoot = SupportsOSInfo(clientSoft) ? client->GetChildById(2) : client;

	CStatTreeItemCounter *version =
		static_cast<CStatTreeItemCounter *>(versionRoot->GetChildById(clientVersion));
	wxASSERT(version);
	--(*version);

	if (SupportsOSInfo(clientSoft)) {
		uint32 OS_ID = OSInfo.IsEmpty() ? 0 : GetIdFromString(OSInfo);
		CStatTreeItemCounter *OSNode =
			static_cast<CStatTreeItemCounter *>(client->GetChildById(1)->GetChildById(OS_ID));
		wxASSERT(OSNode);
		--(*OSNode);
	}
}

#else /* CLIENT_GUI */

CStatistics::CStatistics(CRemoteConnect &conn)
: m_conn(conn)
, m_graphRunningAvgDown(thePrefs::GetStatsAverageMinutes() * 60 * 1000, true)
, m_graphRunningAvgUp(thePrefs::GetStatsAverageMinutes() * 60 * 1000, true)
, m_graphRunningAvgKad(thePrefs::GetStatsAverageMinutes() * 60 * 1000, true)
{
	s_kadDistribution.Reset();
	s_start_time = GetTickCount64();
	average_minutes = thePrefs::GetStatsAverageMinutes();

	// Sentinel HR used by GetHistory when sTarget underflows past the
	// beginning of listHR; matches the monolithic ctor's hrInit.
	HR hr = { 0.0, 0.0, 0.0, 0.0, 0.0, 0, 0, 0, 0, 0 };
	hrInit = hr;

	s_statTree = new CStatTreeItemBase(_("Statistics"), 0);

	for (int i = 0; i < sdTotalItems; ++i) {
		s_statData[i] = 0;
	}
}

CStatistics::~CStatistics()
{
	listHR.clear();
	delete s_statTree;
}

void CStatistics::AddHistoryRecord(const HR &hr, double minSpacing)
{
	// Keep only what the graphs will actually plot: one record every minSpacing seconds, that
	// being the seconds-per-point they draw at.
	//
	// Two things otherwise fill the ring with points no axis asks for. GetHistoryForGui appends
	// a record before testing whether the caller already has it, so every poll returns at least
	// the newest record again; and the daemon's newest record advances one second per poll
	// whatever spacing was requested, so a graph drawing at 3 s stored three records per point.
	// Drawing never noticed, but kHistoryCap bounds the ring in RECORDS, so both effects cost
	// real history: measured against a live daemon the graphs opened with 28 minutes behind
	// them and decayed toward 15.
	//
	// Safe against a daemon restart resetting its uptime clock: Startup() builds a new
	// CStatistics per connection, so timestamps only move forward within one ring's lifetime.
	if (!listHR.empty() && hr.sTimestamp < listHR.back().sTimestamp + minSpacing) {
		return;
	}

	listHR.push_back(hr);
	while (listHR.size() > kHistoryCap) {
		listHR.pop_front();
	}
}

void CStatistics::UpdateStats(const CECPacket *stats, bool distributionRequested)
{
	s_statData[sdUpload] = stats->GetTagByNameSafe(EC_TAG_STATS_UL_SPEED)->GetInt();
	s_statData[sdUpOverhead] = stats->GetTagByNameSafe(EC_TAG_STATS_UP_OVERHEAD)->GetInt();
	s_statData[sdDownload] = stats->GetTagByNameSafe(EC_TAG_STATS_DL_SPEED)->GetInt();
	s_statData[sdDownOverhead] = stats->GetTagByNameSafe(EC_TAG_STATS_DOWN_OVERHEAD)->GetInt();
	s_statData[sdWaitingClients] = stats->GetTagByNameSafe(EC_TAG_STATS_UL_QUEUE_LEN)->GetInt();
	s_statData[sdBannedClients] = stats->GetTagByNameSafe(EC_TAG_STATS_BANNED_COUNT)->GetInt();
	s_statData[sdED2KUsers] = stats->GetTagByNameSafe(EC_TAG_STATS_ED2K_USERS)->GetInt();
	s_statData[sdKadUsers] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_USERS)->GetInt();
	s_statData[sdED2KFiles] = stats->GetTagByNameSafe(EC_TAG_STATS_ED2K_FILES)->GetInt();
	s_statData[sdKadFiles] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_FILES)->GetInt();
	s_statData[sdKadFirewalledUDP] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_FIREWALLED_UDP)->GetInt();
	s_statData[sdKadIndexedSources] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_SOURCES)->GetInt();
	s_statData[sdKadIndexedKeywords] =
		stats->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_KEYWORDS)->GetInt();
	s_statData[sdKadIndexedNotes] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_NOTES)->GetInt();
	s_statData[sdKadIndexedLoad] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_LOAD)->GetInt();
	// amuled sends the index counters only once its saved Kad index is loaded.
	s_statData[sdKadIndexReady] = stats->GetTagByName(EC_TAG_STATS_KAD_INDEXED_LOAD) != nullptr;
	s_statData[sdKadIPAddress] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_IP_ADDRESS)->GetInt();
	s_statData[sdKadNodes] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_NODES)->GetInt();
	const auto *distributionTag = stats->GetTagByName(EC_TAG_STATS_KAD_DISTRIBUTION);
	const bool customDistribution = distributionTag && distributionTag->IsCustom();
	s_kadDistribution.Update(distributionRequested,
		distributionTag != nullptr,
		customDistribution ? distributionTag->GetTagData() : nullptr,
		customDistribution ? distributionTag->GetTagDataLen() : 0);
	s_statData[sdBuddyStatus] = stats->GetTagByNameSafe(EC_TAG_STATS_BUDDY_STATUS)->GetInt();
	s_statData[sdBuddyIP] = stats->GetTagByNameSafe(EC_TAG_STATS_BUDDY_IP)->GetInt();
	s_statData[sdBuddyPort] = stats->GetTagByNameSafe(EC_TAG_STATS_BUDDY_PORT)->GetInt();
	s_statData[sdBuddyServed] = stats->GetTagByNameSafe(EC_TAG_STATS_BUDDY_SERVED)->GetInt();
	s_statData[sdBuddyServedLimit] = stats->GetTagByNameSafe(EC_TAG_STATS_BUDDY_SERVED_LIMIT)->GetInt();
	s_statData[sdKadInLanMode] = stats->GetTagByNameSafe(EC_TAG_STATS_KAD_IN_LAN_MODE)->GetInt();
	s_statData[sdTotalSentBytes] = stats->GetTagByNameSafe(EC_TAG_STATS_TOTAL_SENT_BYTES)->GetInt();
	s_statData[sdTotalReceivedBytes] =
		stats->GetTagByNameSafe(EC_TAG_STATS_TOTAL_RECEIVED_BYTES)->GetInt();
	s_statData[sdSharedFileCount] = stats->GetTagByNameSafe(EC_TAG_STATS_SHARED_FILE_COUNT)->GetInt();

	// Absence has to mean "unknown", not zero: a daemon older than these tags sends neither,
	// and GetTagByNameSafe() would answer 0 for both -- which the Downloads panel would read as
	// a full disk and paint red.
	const CECTag *tempFree = stats->GetTagByName(EC_TAG_STATS_TEMP_FREE_SPACE);
	s_statData[sdTempFreeSpace] = tempFree ? tempFree->GetInt() : (uint64)FREE_SPACE_UNKNOWN;
	const CECTag *incomingFree = stats->GetTagByName(EC_TAG_STATS_INCOMING_FREE_SPACE);
	s_statData[sdIncomingFreeSpace] = incomingFree ? incomingFree->GetInt() : (uint64)FREE_SPACE_UNKNOWN;

	const CECTag *LoggerTag = stats->GetTagByName(EC_TAG_STATS_LOGGER_MESSAGE);
	if (LoggerTag) {
		// Coalesce the whole poll's log lines into a single repaint and one scroll: a
		// remote-GUI first-sync backlog can be thousands of lines, and per-line rendering
		// froze the GUI for minutes (issue #445).
		theApp->BeginRemoteLogBatch();
		for (const auto &tag : *LoggerTag) {
			theApp->AddRemoteLogLine(tag.GetStringData());
		}
		theApp->EndRemoteLogBatch();
	}
}

void CStatistics::UpdateStatsTree() {}

void CStatistics::RebuildStatTreeRemote(const CECTag *tag)
{
	delete s_statTree;
	s_statTree = new CStatTreeItemBase(tag);
}

uint64 CStatistics::GetUptimeMillis()
{
	return GetTickCount64() - s_start_time;
}

uint64 CStatistics::GetUptimeSeconds()
{
	return (GetTickCount64() - s_start_time) / 1000;
}

#endif /* !CLIENT_GUI */

// File_checked_for_headers

Kademlia::ContactDistributionState CStatistics::GetKadContactDistribution(
	Kademlia::ContactDistribution &distribution)
{
#ifdef CLIENT_GUI
	return s_kadDistribution.Get(distribution);
#else
	distribution = {};
	if (Kademlia::CKademlia::IsRunning()) {
		distribution = Kademlia::CKademlia::GetRoutingZone()->GetContactDistribution();
	}
	return Kademlia::ContactDistributionState::Available;
#endif
}

#ifdef CLIENT_GUI
Kademlia::ContactDistributionCache CStatistics::s_kadDistribution;
void CStatistics::ResetKadContactDistribution()
{
	s_kadDistribution.Reset();
}
#endif
