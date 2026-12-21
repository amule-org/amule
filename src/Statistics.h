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

#ifndef STATISTICS_H
#define STATISTICS_H

#include "kademlia/utils/ContactDistribution.h"
#include "DisplayRateCounter.h"
#include "Constants.h"                         // Needed for StatsGraphType
#include "StatTree.h"                          // Needed for CStatTreeItem* classes
#include "GetTickCount.h"                      // Needed for GetTickCount64 in CPreciseRateCounter ctor
#include "kademlia/net/KadReceiverKeyPolicy.h" // Needed for EKadReceiverKeyHandler
#include "SessionTrafficStats.h"               // Needed for AMULE_SESSION_TRAFFIC_STATS

#include <atomic> // Needed for std::atomic (free-space figures)
#include <deque>  // Needed for std::deque
#include <vector> // Needed for std::vector

typedef struct UpdateInfo
{
	double timestamp;
	float downloads[3];
	float uploads[3];
	float connections[3];
	float kadnodes[3];
} GraphUpdateInfo;

typedef struct HistoryRecord
{
	double kBytesSent;
	double kBytesReceived;
	float kBpsUpCur;
	float kBpsDownCur;
	double sTimestamp;
	uint16 cntDownloads;
	uint16 cntUploads;
	uint16 cntConnections;
	uint16 kadNodesCur;
	uint64 kadNodesTotal;
} HR;

/**
 * Returned by the free-space getters when the figure is not available.
 *
 * A distinct value rather than 0: an unreachable mount and a genuinely full disk are different
 * states, and the second is exactly what the Downloads panel warns about. Callers must not render
 * or compare this as a size.
 */
const sint64 FREE_SPACE_UNKNOWN = -1;

// CPreciseRateCounter is the only history-bookkeeping primitive CLIENT_GUI needs (the runAvg trend
// on remote stats graphs), so it sits outside the #ifndef CLIENT_GUI gate even though the
// CStatTree* derivatives below are monolithic-only.

/// Counts precise rate/average on added bytes/values. MT-safe.
class CPreciseRateCounter
{
	friend class CStatistics; // for playing dirty tricks to compute running average :P

public:
	/// @param timespan Timespan for rate calculations.
	/// @param count_average Count an average instead of a rate.
	CPreciseRateCounter(uint32_t timespan, bool count_average = false)
	: m_timespan(timespan)
	, m_total(0)
	, m_rate(0.0)
	, m_max_rate(0.0)
	, m_tmp_sum(0)
	, m_count_average(count_average)
	{
		if (!count_average) {
			uint64_t cur_time = GetTickCount64();
			uint64_t target_time = cur_time - timespan;
			while (cur_time > target_time) {
				m_tick_history.push_front(cur_time);
				m_byte_history.push_front(0);
				cur_time -= 100; // default update period
			}
			m_tick_history.push_front(cur_time);
		}
	}

	/// Calculate the current rate. Call reasonably often, to keep rates up to date and stop the
	/// history growing without bound.
	void CalculateRate(uint64_t now);

	/// Current rate, in bytes/second.
	double GetRate()
	{
		wxMutexLocker lock(m_mutex);
		return m_rate;
	};

	/// The highest rate ever seen.
	double GetMaxRate()
	{
		wxMutexLocker lock(m_mutex);
		return m_max_rate;
	}

	/// Sets the timespan for rate calculations. A longer timespan takes effect gradually, over
	/// the difference between the new and old values; a shorter one takes effect at the next
	/// CalculateRate().
	void SetTimespan(uint32_t timespan)
	{
		wxMutexLocker lock(m_mutex);
		m_timespan = timespan;
	}

	/// Add bytes to be tracked for rate-counting.
	void operator+=(uint32_t bytes)
	{
		wxMutexLocker lock(m_mutex);
		m_tmp_sum += bytes;
	}

protected:
	std::deque<uint32> m_byte_history;
	std::deque<uint64> m_tick_history;
	uint32_t m_timespan;
	// Sum of every sample currently inside the window. Wide because the sum is not a byte
	// count: with count_average the samples are rates, and the graphs' running average holds a
	// 5 minute window of them -- 100 samples at the default 3 s spacing, which passes 2^32 once
	// the mean rate reaches about 41 MB/s. Past that it wrapped and the trend collapsed. The
	// samples themselves are fine at 32 bits; only their sum is not.
	uint64_t m_total;
	double m_rate;
	double m_max_rate;
	uint32_t m_tmp_sum;
	wxMutex m_mutex;
	bool m_count_average;
};

#ifndef CLIENT_GUI

// Source contact route events counted under Diagnostics, in tree order.
enum class ESourceRouteEvent
{
	NextRoute,
	FallbackServerRoute,
	FallbackIPv4,
	FallbackIPv6,
	ChainRestored,
	ReachedAfterFailure,
	MergeTookRoute,
	MergeKeptFallback,
	OriginGained,
	OtherHostRefused,
	OtherHostKeptApart,
	Count
};

// Publishing and source exchange events counted under Diagnostics, in tree order.
enum class EPublishEvent
{
	KadSourceLookupStarted,
	KadSourceStoreSent,
	KadSourceStoreAcknowledged,
	Ed2kOfferListSent,
	Ed2kFileOffered,
	SourceRequestReceived,
	SourceRequestAnswered,
	SourceRequestTooSoon,
	SourceRequestNoSources,
	SourceRequestUnknownFile,
	SourceRequestUnsupported,
	SourceSent,
	ExtendedAnswerSent,
	ExtendedSourceSent,
	RoutedLowIDSourceSent,
	Count
};

// What our pointer lookups for sources did this session (#2513), in tree order.
enum class EKadPointerEvent
{
	LookupStarted,
	LookupFound,
	LookupMissed,
	LookupRefusedBusy,
	SourceReached,
	Count
};

#ifdef ENABLE_IPV6
// IPv6 events counted under Diagnostics, in tree order.
enum class EIPv6Event
{
	Dial,
	DialAnswered,
	DialUnanswered,
	InboundHello,
	HelloWithAddress,
	ServerSourceAccepted,
	ServerSourceIgnored,
	Count
};
#endif

class CECTag;

/// Stat tree item for rates/averages.
class CStatTreeItemRateCounter : public CStatTreeItemBase, public CPreciseRateCounter
{
public:
	/// @see CStatTreeItemBase::CStatTreeItemBase, CPreciseRateCounter::CPreciseRateCounter
	/// @param show_maxrate Show the max rate instead of the current rate.
	CStatTreeItemRateCounter(
		const wxString &label, bool show_maxrate, uint32_t timespan, bool count_average = false)
	: CStatTreeItemBase(label, stNone)
	, CPreciseRateCounter(timespan, count_average)
	, m_show_maxrate(show_maxrate)
	{
	}

#ifndef AMULE_DAEMON
	/// @see CStatTreeItemBase::GetDisplayString()
	virtual wxString GetDisplayString() const;
#endif

protected:
	/// @see CStatTreeItemBase::AddECValues
	virtual void AddECValues(CECTag *tag) const;

	//! Whether to show max rate instead of actual rate.
	bool m_show_maxrate;
};

/// Stat tree item for Peak Connections.
class CStatTreeItemPeakConnections : public CStatTreeItemBase
{
public:
	/// @see CStatTreeItemBase::CStatTreeItemBase
	CStatTreeItemPeakConnections(const wxString &label)
	: CStatTreeItemBase(label)
	{
	}

#ifndef AMULE_DAEMON
	/// @see CStatTreeItemBase::GetDisplayString()
	virtual wxString GetDisplayString() const;
#endif

protected:
	/// @see CStatTreeItemBase::AddECValues
	virtual void AddECValues(CECTag *tag) const;
};

class CUpDownClient;

class CStatistics
{
	friend class CStatisticsDlg; // to access CStatistics::GetTreeRoot()

public:
	CStatistics();
	~CStatistics();

	static void Load();
	static void Save();

	/* Statistics graph functions */

	void RecordHistory();
	// EC_OP_STATSGRAPHS variant that also fills per-point active-up / active-down counters and
	// the latest session totals, so amulegui can render the same 3-line Connections scope and
	// true session average as monolithic amule. connData is new[]'d on success and owned by the
	// caller.
	unsigned GetHistoryForGui(unsigned cntPoints,
		double sStep,
		double *sStart,
		uint32 **graphData,
		uint32 **connData,
		uint64 &sessionDlKBytes,
		uint64 &sessionUlKBytes,
		uint64 &sessionKadTotal,
		double &sessionTimespanSec);
	unsigned GetHistory(unsigned cntPoints,
		double sStep,
		double sFinal,
		const std::vector<float *> &ppf,
		StatsGraphType which_graph);
	GraphUpdateInfo GetPointsForUpdate();

	/* Statistics tree functions */

	void UpdateStatsTree();

	/* Access to the tree */

	// uptime
	static uint64 GetUptimeMillis() { return s_uptime->GetTimerValue(); }
	static uint64 GetUptimeSeconds() { return s_uptime->GetTimerSeconds(); }
	static uint64 GetStartTime() { return s_uptime->GetTimerStart(); }

	// Upload
	static uint64 GetTotalSentBytes() { return s_totalSent; }
	static uint64 GetSessionSentBytes() { return (*s_sessionUpload); }
	static void AddUpOverheadFileRequest(uint32 size)
	{
		(*s_fileReqUpOverhead) += size;
		(*s_upOverheadRate) += size;
		s_displayUpOverheadRate.Add(size, GetTickCount64());
	}
	static void AddUpOverheadSourceExchange(uint32 size)
	{
		(*s_sourceXchgUpOverhead) += size;
		(*s_upOverheadRate) += size;
		s_displayUpOverheadRate.Add(size, GetTickCount64());
	}
	static void AddUpOverheadServer(uint32 size)
	{
		(*s_serverUpOverhead) += size;
		(*s_upOverheadRate) += size;
		s_displayUpOverheadRate.Add(size, GetTickCount64());
	}
	static void AddUpOverheadKad(uint32 size)
	{
		(*s_kadUpOverhead) += size;
		(*s_upOverheadRate) += size;
		s_displayUpOverheadRate.Add(size, GetTickCount64());
	}
	static void AddUpOverheadCrypt(uint32_t size) { (*s_cryptUpOverhead) += size; }
	static void AddUpOverheadOther(uint32 size)
	{
		(*s_totalUpOverhead) += size;
		(*s_upOverheadRate) += size;
		s_displayUpOverheadRate.Add(size, GetTickCount64());
	}
	static double GetUpOverheadRate() { return s_upOverheadRate->GetRate(); }
	static uint64 GetDisplayUpOverheadRate() { return s_displayUpOverheadRate.GetRate(); }
	static void AddSuccessfulUpload() { ++(*s_totalSuccUploads); }
	static void AddFailedUpload() { ++(*s_totalFailedUploads); }
	static void AddUploadTime(uint32 time) { (*s_totalUploadTime) += time; }
	static void AddUploadingClient() { ++(*s_activeUploads); }
	static void RemoveUploadingClient() { --(*s_activeUploads); }
	static uint32 GetActiveUploadsCount() { return (*s_activeUploads); }
	static void AddWaitingClient() { ++(*s_waitingUploads); }
	static void RemoveWaitingClient() { --(*s_waitingUploads); }
	static uint32 GetWaitingUserCount() { return (*s_waitingUploads); }
	static double GetUploadRate() { return s_uploadrate->GetRate(); }
	// Display counters use one second; GetUploadRate/GetDownloadRate retain 30 seconds.
	static uint64 GetDisplayUploadRate() { return s_displayUploadRate.GetRate(); }
	static uint64 GetUnderfillUploadRate()
	{
		return static_cast<uint64>(s_underfillUploadRate->GetRate());
	}

	// Download
	static uint64 GetTotalReceivedBytes() { return s_totalReceived; }
	static uint64 GetSessionReceivedBytes() { return (*s_sessionDownload); }
	static void AddDownOverheadFileRequest(uint32 size)
	{
		(*s_fileReqDownOverhead) += size;
		(*s_downOverheadRate) += size;
		s_displayDownOverheadRate.Add(size, GetTickCount64());
	}
	static void AddDownOverheadSourceExchange(uint32 size)
	{
		(*s_sourceXchgDownOverhead) += size;
		(*s_downOverheadRate) += size;
		s_displayDownOverheadRate.Add(size, GetTickCount64());
	}
	static void AddDownOverheadServer(uint32 size)
	{
		(*s_serverDownOverhead) += size;
		(*s_downOverheadRate) += size;
		s_displayDownOverheadRate.Add(size, GetTickCount64());
	}
	static void AddDownOverheadKad(uint32 size)
	{
		(*s_kadDownOverhead) += size;
		(*s_downOverheadRate) += size;
		s_displayDownOverheadRate.Add(size, GetTickCount64());
	}
	static void AddDownOverheadCrypt(uint32_t size) { (*s_cryptDownOverhead) += size; }
	static void AddDownOverheadOther(uint32 size)
	{
		(*s_totalDownOverhead) += size;
		(*s_downOverheadRate) += size;
		s_displayDownOverheadRate.Add(size, GetTickCount64());
	}
	static double GetDownOverheadRate() { return s_downOverheadRate->GetRate(); }
	static uint64 GetDisplayDownOverheadRate() { return s_displayDownOverheadRate.GetRate(); }
	static void AddFoundSource() { ++(*s_foundSources); }
	static void RemoveFoundSource() { --(*s_foundSources); }
	static uint32 GetFoundSources() { return (*s_foundSources); }
	static void AddSourceOrigin(unsigned origin);
	static void RemoveSourceOrigin(unsigned origin);
	static void AddDownloadingSource() { ++(*s_activeDownloads); }
	static void RemoveDownloadingSource() { --(*s_activeDownloads); }
	static uint32 GetDownloadingSources() { return (*s_activeDownloads); }
	static double GetDownloadRate() { return s_downloadrate->GetRate(); }
	static uint64 GetDisplayDownloadRate() { return s_displayDownloadRate.GetRate(); }

	// Connection
	static CStatTreeItemTimer *GetServerConnectTimer() { return s_sinceConnected; }
	static void AddReconnect() { ++(*s_reconnects); }
	static void AddActiveConnection() { ++(*s_activeConnections); }
	static void RemoveActiveConnection() { --(*s_activeConnections); }
	static uint32 GetActiveConnections() { return s_activeConnections->GetValue(); }
	static uint32 GetPeakConnections() { return s_activeConnections->GetMaxValue(); }
	static void AddMaxConnectionLimitReached() { ++(*s_limitReached); }

	// Clients
	static void AddFilteredClient() { ++(*s_filtered); }
	static void AddUnknownClient() { ++(*s_unknown); }
	static void RemoveUnknownClient() { --(*s_unknown); }
	static void AddKnownClient(CUpDownClient *pClient);
	static void RemoveKnownClient(uint32 clientSoft, uint32 clientVersion, const wxString &OSInfo);
#ifdef __DEBUG__
	static void SocketAssignedToClient() { ++(*s_hasSocket); }
	static void SocketUnassignedFromClient() { --(*s_hasSocket); }
#endif
	static uint32 GetBannedCount() { return (*s_banned); }
	static void AddBannedClient() { ++(*s_banned); }
	static void RemoveBannedClient() { --(*s_banned); }

	/**
	 * Record what one Kad handler saw: a receiver key that proved the sender, or its absence.
	 *
	 * Counting is per handler because the answer differs by handler: a callback request is sent
	 * unencrypted by design and never carries a key, so only the publishes can ever justify
	 * rejecting a request on that basis.
	 */
	static void AddKadReceiverKeyObservation(EKadReceiverKeyHandler handler, bool validReceiverKey);

	/**
	 * Addresses Kad is currently refusing to talk to (CSafeKad).
	 *
	 * Set rather than incremented, because these bans lapse inside an aged map with no event to
	 * hang a decrement on: the count is read back from the record on the Kad timer. That also
	 * makes it immune to the add/remove drift CBanRecord had to be extracted to fix.
	 *
	 * Kept apart from the banned-client figure above on purpose. That one counts CClientList
	 * bans, which block TCP connections; this one covers Kad addresses only, and conflating
	 * them would report a peer as barred from uploads when it is merely unwelcome in the
	 * routing table.
	 */

#ifdef ENABLE_KAD_NODE_PROTECTION
	static void SetKadBannedAddresses(uint32 value) { s_kadBanned->SetValue(value); }
#endif

	// Payload exchanged with a peer whose session is LowID to LowID (we and the peer both LowID),
	// came about by NAT traversal (either side may be HighID), or runs over IPv6. Each figure
	// exists only in builds that can produce it.
#ifdef AMULE_SESSION_TRAFFIC_STATS
	static void AddSessionTrafficUpload(bool lowIdToLowId, bool natTraversal, bool ipv6, uint32 bytes);
	static void AddSessionTrafficDownload(bool lowIdToLowId, bool natTraversal, bool ipv6, uint32 bytes);
#endif
#ifdef AMULE_NAT_TRAVERSAL
	// Server-coordinated rendezvous we acted on, and those that reached a verified hello.
	static void AddServerHolePunchAttempt() { ++(*s_serverHolePunchAttempts); }
	static void AddServerHolePunchSuccess() { ++(*s_serverHolePunchSuccesses); }
	static void AddNatCallbackAttempt() { ++(*s_natCallbackAttempts); }
	static void AddNatCallbackSuccess() { ++(*s_natCallbackSuccesses); }
#endif
#ifdef AMULE_UTP_TRANSPORT
	// A connected uTP stream that followed its peer's NAT to a new source port.
	static void AddUtpStreamMove() { ++(*s_utpStreamMoves); }
#endif
#ifdef AMULE_QUIC_TRANSPORT
	// A QUIC connection that followed its peer's NAT to a new source port.
	static void AddQuicConnectionMove() { ++(*s_quicConnectionMoves); }
#endif
#ifdef ENABLE_IPV6
	static void AddIPv6Event(EIPv6Event event) { ++(*s_ipv6Events[static_cast<std::size_t>(event)]); }
#endif
	static void AddSourceRouteEvent(ESourceRouteEvent event)
	{
		++(*s_sourceRouteEvents[static_cast<std::size_t>(event)]);
	}
	static void AddKadPointerEvent(EKadPointerEvent event)
	{
		++(*s_kadPointerEvents[static_cast<std::size_t>(event)]);
	}
	static void AddPublishEvent(EPublishEvent event, uint64_t count = 1)
	{
		*s_publishEvents[static_cast<std::size_t>(event)] += count;
	}
	// The sources in one source exchange answer we built.
	static void AddSourceAnswer(uint32_t sources, bool extended, uint32_t routedLowIDs)
	{
		AddPublishEvent(EPublishEvent::SourceSent, sources);
		if (extended && sources) {
			AddPublishEvent(EPublishEvent::ExtendedAnswerSent);
			AddPublishEvent(EPublishEvent::ExtendedSourceSent, sources);
			AddPublishEvent(EPublishEvent::RoutedLowIDSourceSent, routedLowIDs);
		}
	}

	// Servers
	static void AddServer() { ++(*s_totalServers); }
	static void DeleteServer()
	{
		++(*s_deletedServers);
		--(*s_totalServers);
	}
	static void DeleteAllServers()
	{
		(*s_deletedServers) += (*s_totalServers);
		(*s_totalServers) = 0;
	}
	static void AddFilteredServer() { ++(*s_filteredServers); }

	// Shared files
	static void AddSharedFile(uint64 size)
	{
		++(*s_numberOfShared);
		(*s_sizeOfShare) += size;
	}
	static void RemoveSharedFile(uint64 size)
	{
		--(*s_numberOfShared);
		(*s_sizeOfShare) -= size;
	}
	static uint32 GetSharedFileCount() { return (*s_numberOfShared); }

	// Kad nodes
	static void AddKadNode() { ++s_kadNodesCur; }
	static void RemoveKadNode() { --s_kadNodesCur; }
	static uint16_t GetKadNodes() { return s_kadNodesCur; }
	static Kademlia::ContactDistributionState GetKadContactDistribution(
		Kademlia::ContactDistribution &distribution);

	/// Free space on the filesystem holding the part files, in bytes, or FREE_SPACE_UNKNOWN
	/// until CFreeSpaceThread has published a figure -- which is also what an unreachable mount
	/// leaves here. A plain atomic read that never touches the filesystem: the probe itself
	/// blocks, sometimes for as long as a dead NFS mount takes to give up, so it lives on its
	/// own thread, and both callers here (the GUI timer and the EC stats reply) are on latency-
	/// critical loops.
	static sint64 GetTempFreeSpace() { return s_tempFreeSpace.load(std::memory_order_relaxed); }

	//! Free space where finished downloads land. See GetTempFreeSpace(); this is the default
	//! category's incoming directory, the one the Shared Files panel reports.
	static sint64 GetIncomingFreeSpace() { return s_incomingFreeSpace.load(std::memory_order_relaxed); }

	//! Called by CFreeSpaceThread with a fresh sample. Nothing else writes
	//! these, and no reader needs a matching pair.
	static void PublishTempFreeSpace(sint64 bytes)
	{
		s_tempFreeSpace.store(bytes, std::memory_order_relaxed);
	}
	static void PublishIncomingFreeSpace(sint64 bytes)
	{
		s_incomingFreeSpace.store(bytes, std::memory_order_relaxed);
	}

	// Other
	static void CalculateRates();

	static void AddReceivedBytes(uint32 bytes)
	{
		if (!s_sinceFirstTransfer->IsRunning()) {
			s_sinceFirstTransfer->StartTimer();
		}

		(*s_sessionDownload) += bytes;
		(*s_downloadrate) += bytes;
		s_displayDownloadRate.Add(bytes, GetTickCount64());
		s_totalReceived += bytes;
		s_statsNeedSave = true;
	}

	static void AddSentBytes(uint32 bytes, uint64 start, uint64 now)
	{
		if (!s_sinceFirstTransfer->IsRunning()) {
			s_sinceFirstTransfer->StartTimer();
		}

		(*s_sessionUpload) += bytes;
		(*s_uploadrate) += bytes;
		(*s_underfillUploadRate) += bytes;
		s_displayUploadRate.AddBatch(bytes, start, now);
		s_totalSent += bytes;
		s_statsNeedSave = true;
	}

	static void AddDownloadFromSoft(uint8 SoftType, uint32 bytes);
	static void AddUploadToSoft(uint8 SoftType, uint32 bytes);

	// EC
	static CECTag *GetECStatTree(uint8 tree_capping_value)
	{
		return s_statTree->CreateECTag(tree_capping_value);
	}

	void SetAverageMinutes(uint8 minutes) { average_minutes = minutes; }

	// Records held per resolution range. The list is nHistRanges of these, each range at twice
	// the spacing of the one before, so this sets both how far back the graphs can reach and
	// how much of that reach is at fine resolution: at a 3 s update delay the two finest ranges
	// are the ones a graph can plot from.
	//
	// Was (1280 / 2) - 80 = 560, once derived from a GUI width, which put the finest usable
	// reach at 28 minutes -- exhaustible by a remote GUI in a window barely wider than half a
	// screen. At 64 bytes a record the whole list costs 7 x this x 64 bytes, so 787 KB here
	// against 245 KB at the old value.
	//
	// Public because it is reported to remote GUIs over EC: a client asking for more points
	// than a range holds would be answered with the same record repeated.
	static int GetPointsPerRange() { return 1800; }

private:
	std::list<HR> listHR;
	typedef std::list<HR>::iterator listPOS;
	typedef std::list<HR>::reverse_iterator listRPOS;

	/* Graph-related functions */

	void ComputeAverages(HR **pphr,
		listRPOS pos,
		unsigned cntFilled,
		double sStep,
		const std::vector<float *> &ppf,
		StatsGraphType which_graph);

	/* Graphs-related vars */

	CPreciseRateCounter m_graphRunningAvgDown;
	CPreciseRateCounter m_graphRunningAvgUp;
	CPreciseRateCounter m_graphRunningAvgKad;

	uint8 average_minutes;
	int nHistRanges;
	int bitsHistClockMask;
	int nPointsPerRange;
	listPOS *aposRecycle;

	HR hrInit;

	/* Rate/Average counters */
	static CDisplayRateCounter s_displayUploadRate;
	static CDisplayRateCounter s_displayDownloadRate;
	static CDisplayRateCounter s_displayUpOverheadRate;
	static CDisplayRateCounter s_displayDownOverheadRate;
	static CPreciseRateCounter *s_upOverheadRate;
	static CPreciseRateCounter *s_downOverheadRate;
	static CPreciseRateCounter *s_underfillUploadRate;
	static CStatTreeItemRateCounter *s_uploadrate;
	static CStatTreeItemRateCounter *s_downloadrate;

	/* Tree-related functions */

	static void InitStatsTree();

	static CStatTreeItemBase *GetTreeRoot() { return s_statTree; }

	/* Tree-related vars */

	static CStatTreeItemBase *s_statTree;

	// Uptime
	static CStatTreeItemTimer *s_uptime;

	// Upload
	static CStatTreeItemUlDlCounter *s_sessionUpload;
	static CStatTreeItemPacketTotals *s_totalUpOverhead;
	static CStatTreeItemPackets *s_fileReqUpOverhead;
	static CStatTreeItemPackets *s_sourceXchgUpOverhead;
	static CStatTreeItemPackets *s_serverUpOverhead;
	static CStatTreeItemPackets *s_kadUpOverhead;
	static CStatTreeItemCounter *s_cryptUpOverhead;
	static CStatTreeItemNativeCounter *s_activeUploads;
	static CStatTreeItemNativeCounter *s_waitingUploads;
	static CStatTreeItemCounter *s_totalSuccUploads;
	static CStatTreeItemCounter *s_totalFailedUploads;
	static CStatTreeItemCounter *s_totalUploadTime;

	// Download
	static CStatTreeItemUlDlCounter *s_sessionDownload;
	static CStatTreeItemPacketTotals *s_totalDownOverhead;
	static CStatTreeItemPackets *s_fileReqDownOverhead;
	static CStatTreeItemPackets *s_sourceXchgDownOverhead;
	static CStatTreeItemPackets *s_serverDownOverhead;
	static CStatTreeItemPackets *s_kadDownOverhead;
	static CStatTreeItemCounter *s_cryptDownOverhead;
	static CStatTreeItemCounter *s_foundSources;
	static CStatTreeItemNativeCounter *s_activeDownloads;

	// Connection
	static CStatTreeItemReconnects *s_reconnects;
	static CStatTreeItemTimer *s_sinceFirstTransfer;
	static CStatTreeItemTimer *s_sinceConnected;
	static CStatTreeItemCounterMax *s_activeConnections;
	static CStatTreeItemMaxConnLimitReached *s_limitReached;
	static CStatTreeItemSimple *s_avgConnections;

	// Clients
	static CStatTreeItemHiddenCounter *s_clients;
	static CStatTreeItemCounter *s_unknown;
#ifdef __DEBUG__
	static CStatTreeItemNativeCounter *s_hasSocket;
#endif
	static CStatTreeItemNativeCounter *s_filtered;
	static CStatTreeItemNativeCounter *s_banned;
	static CKadReceiverKeyCounts s_kadReceiverKeyCounts;
	static CStatTreeItemNativeCounter
		*s_kadReceiverKeyValid[static_cast<std::size_t>(EKadReceiverKeyHandler::Count)];
	static CStatTreeItemNativeCounter
		*s_kadReceiverKeyMissing[static_cast<std::size_t>(EKadReceiverKeyHandler::Count)];
#ifdef ENABLE_KAD_NODE_PROTECTION
	static CStatTreeItemNativeCounter *s_kadBanned;
#endif

	// Kad buddies, in the order of the row table in Statistics.cpp
	static std::vector<CStatTreeItemSimple *> s_kadBuddyRows;

#ifdef AMULE_NAT_TRAVERSAL
	// Direct NAT-T rows, in the order of the row table in Statistics.cpp
	static std::vector<CStatTreeItemSimple *> s_nattDirectRows;
#endif

	// NAT traversal and IPv6 traffic
#ifdef AMULE_NAT_TRAVERSAL
	static CStatTreeItemCounter *s_lowIdToLowIdUpload;
	static CStatTreeItemCounter *s_lowIdToLowIdDownload;
	static CStatTreeItemCounter *s_natTraversalUpload;
	static CStatTreeItemCounter *s_natTraversalDownload;
	static CStatTreeItemNativeCounter *s_serverHolePunchAttempts;
	static CStatTreeItemNativeCounter *s_serverHolePunchSuccesses;
	static CStatTreeItemNativeCounter *s_natCallbackAttempts;
	static CStatTreeItemNativeCounter *s_natCallbackSuccesses;
#endif
#ifdef AMULE_UTP_TRANSPORT
	static CStatTreeItemNativeCounter *s_utpStreamMoves;
#endif
#ifdef AMULE_QUIC_TRANSPORT
	static CStatTreeItemNativeCounter *s_quicConnectionMoves;
#endif
#ifdef ENABLE_IPV6
	static CStatTreeItemCounter *s_ipv6Upload;
	static CStatTreeItemCounter *s_ipv6Download;
	static CStatTreeItemNativeCounter *s_ipv6Events[static_cast<std::size_t>(EIPv6Event::Count)];
#endif
	static CStatTreeItemNativeCounter
		*s_sourceRouteEvents[static_cast<std::size_t>(ESourceRouteEvent::Count)];
	static CStatTreeItemCounter *s_publishEvents[static_cast<std::size_t>(EPublishEvent::Count)];
	static CStatTreeItemSimple *s_kadPublishedNow;
	static CStatTreeItemSimple *s_kadPublishedShare;
	static CStatTreeItemSimple *s_kadPointerReachableNow;
	static CStatTreeItemSimple *s_kadPointerReachableShare;
	static CStatTreeItemCounter *s_kadPointerEvents[static_cast<std::size_t>(EKadPointerEvent::Count)];
	static CStatTreeItemSimple *s_kadPublishedWellNow;
	static CStatTreeItemSimple *s_ed2kOfferedNow;
	static CStatTreeItemSimple *s_ed2kOfferedShare;

	// Servers
	static CStatTreeItemSimple *s_workingServers;
	static CStatTreeItemSimple *s_failedServers;
	static CStatTreeItemNativeCounter *s_totalServers;
	static CStatTreeItemNativeCounter *s_deletedServers;
	static CStatTreeItemNativeCounter *s_filteredServers;
	static CStatTreeItemSimple *s_usersOnWorking;
	static CStatTreeItemSimple *s_filesOnWorking;
	static CStatTreeItemSimple *s_totalUsers;
	static CStatTreeItemSimple *s_totalFiles;
	static CStatTreeItemSimple *s_serverOccupation;

	// Shared files
	static CStatTreeItemCounter *s_numberOfShared;
	static CStatTreeItemCounter *s_sizeOfShare;

	// Kad nodes
	static uint64_t s_kadNodesTotal;
	static uint16_t s_kadNodesCur;

	// Total sent/received bytes
	static uint64_t s_totalSent;
	static uint64_t s_totalReceived;

	// Written by CFreeSpaceThread, read by the main and EC threads. Atomic for that reason
	// alone: they are the only cross-thread state in this class.
	static std::atomic<sint64> s_tempFreeSpace;
	static std::atomic<sint64> s_incomingFreeSpace;

	static bool s_statsNeedSave;
};

#else /* CLIENT_GUI */

class CECPacket;
class CRemoteConnect;

enum StatDataIndex
{
	sdUpload,
	sdUpOverhead,
	sdDownload,
	sdDownOverhead,
	sdWaitingClients,
	sdBannedClients,
	sdED2KUsers,
	sdKadUsers,
	sdED2KFiles,
	sdKadFiles,
	sdKadFirewalledUDP,
	sdKadIndexedSources,
	sdKadIndexedKeywords,
	sdKadIndexedNotes,
	sdKadIndexedLoad,
	sdKadIndexReady,
	sdKadIPAddress,
	sdKadNodes,
	sdBuddyStatus,
	sdBuddyIP,
	sdBuddyPort,
	sdBuddyServed,
	sdBuddyServedLimit,
	sdKadInLanMode,
	sdTotalSentBytes,
	sdTotalReceivedBytes,
	sdSharedFileCount,
	sdTempFreeSpace,
	sdIncomingFreeSpace,

	sdTotalItems
};

class CStatistics
{
	friend class CStatisticsDlg; // to access CStatistics::GetTreeRoot()

private:
	CRemoteConnect &m_conn;
	static CStatTreeItemBase *s_statTree;
	static uint64 s_start_time;
	static uint64 s_statData[sdTotalItems];
	static Kademlia::ContactDistributionCache s_kadDistribution;
	uint8 average_minutes;

	// History ring for the Statistics and Network->Kad graphs. Filled by
	// CStatGraphRem::HandlePacket, one HR per decoded point, so the shared
	// COScopeCtrl::PlotHistory path can replay across tab switches and auto-rescale events
	// without a daemon round-trip.
	std::list<HR> listHR;
	typedef std::list<HR>::iterator listPOS;
	typedef std::list<HR>::reverse_iterator listRPOS;
	HR hrInit;
	CPreciseRateCounter m_graphRunningAvgDown;
	CPreciseRateCounter m_graphRunningAvgUp;
	CPreciseRateCounter m_graphRunningAvgKad;

public:
	CStatistics(CRemoteConnect &conn);
	~CStatistics();

	// Shared with the monolithic build (definitions outside any CLIENT_GUI gate in
	// Statistics.cpp): assemble contiguous arrays of sample points from listHR for the
	// requested graph_type, and fold the per-trend running averages on top.
	unsigned GetHistory(unsigned cntPoints,
		double sStep,
		double sFinal,
		const std::vector<float *> &ppf,
		StatsGraphType which_graph);

	// CLIENT_GUI-only producer, with no analogue on monolithic, where RecordHistory() does the
	// equivalent push from local counters. Appends one HR record to listHR and caps the ring at
	// kHistoryCap. minSpacing is the seconds-per-point the graphs are drawing at, and records
	// closer together than that are dropped: finer data than is ever plotted just spends the
	// ring.
	void AddHistoryRecord(const HR &hr, double minSpacing);
	// Drops everything. Used when the sample spacing changes, which
	// invalidates the resolution the stored points were kept at.
	void ClearHistory() { listHR.clear(); }
	// Records, not seconds. One is kept per plotted point, so the useful way to read this is as
	// a plot width: a graph draws one point per pixel and cannot show more than this many
	// however wide its window. The span that covers depends on the "Update delay" preference
	// the points were fetched at -- 3 h at 1 s, a day at 8 s -- but the pixel bound is the same
	// either way. At 64 bytes a record the ring is about 225 KB.
	static const size_t kHistoryCap = 3600;

	static uint64 GetUptimeMillis();
	static uint64 GetUptimeSeconds();

	static uint64 GetTotalSentBytes() { return s_statData[sdTotalSentBytes]; }
	static double GetUploadRate() { return (double)s_statData[sdUpload]; }
	// The daemon sends its one-second display rates in the EC speed fields.
	static uint64 GetDisplayUploadRate() { return s_statData[sdUpload]; }
	static double GetUpOverheadRate() { return (double)s_statData[sdUpOverhead]; }
	static uint64 GetDisplayUpOverheadRate() { return s_statData[sdUpOverhead]; }

	static uint64 GetTotalReceivedBytes() { return s_statData[sdTotalReceivedBytes]; }
	static double GetDownloadRate() { return (double)s_statData[sdDownload]; }
	static uint64 GetDisplayDownloadRate() { return s_statData[sdDownload]; }
	static double GetDownOverheadRate() { return (double)s_statData[sdDownOverhead]; }
	static uint64 GetDisplayDownOverheadRate() { return s_statData[sdDownOverhead]; }

	static uint32 GetWaitingUserCount() { return s_statData[sdWaitingClients]; }
	static uint32 GetBannedCount() { return s_statData[sdBannedClients]; }

	static uint32 GetSharedFileCount() { return s_statData[sdSharedFileCount]; }

	// Free space on the daemon's filesystems, as it reported them. Necessarily the core's view:
	// the machine running the GUI may not have those directories at all, and where it does it
	// can see a different size, quota or share. Stored as the unsigned slot the array is made
	// of; FREE_SPACE_UNKNOWN survives the round trip, being the all-ones pattern either way.
	static sint64 GetTempFreeSpace() { return (sint64)s_statData[sdTempFreeSpace]; }
	static sint64 GetIncomingFreeSpace() { return (sint64)s_statData[sdIncomingFreeSpace]; }

	static uint32 GetED2KUsers() { return s_statData[sdED2KUsers]; }
	static uint32 GetKadUsers() { return s_statData[sdKadUsers]; }
	static uint32 GetED2KFiles() { return s_statData[sdED2KFiles]; }
	static uint32 GetKadFiles() { return s_statData[sdKadFiles]; }

	static bool IsFirewalledKadUDP() { return s_statData[sdKadFirewalledUDP] != 0; }
	static uint32 GetKadIndexedSources() { return s_statData[sdKadIndexedSources]; }
	static uint32 GetKadIndexedKeywords() { return s_statData[sdKadIndexedKeywords]; }
	static uint32 GetKadIndexedNotes() { return s_statData[sdKadIndexedNotes]; }
	static uint32 GetKadIndexedLoad() { return s_statData[sdKadIndexedLoad]; }
	static bool IsKadIndexReady() { return s_statData[sdKadIndexReady] != 0; }
	static uint32 GetKadIPAddress() { return s_statData[sdKadIPAddress]; }
	static uint8 GetBuddyStatus() { return s_statData[sdBuddyStatus]; }
	static uint32 GetBuddyIP() { return s_statData[sdBuddyIP]; }
	static uint32 GetBuddyPort() { return s_statData[sdBuddyPort]; }
	static uint32 GetServedBuddyCount() { return static_cast<uint32>(s_statData[sdBuddyServed]); }
	// 0 from a core that does not report it.
	static uint32 GetServedBuddyLimit() { return static_cast<uint32>(s_statData[sdBuddyServedLimit]); }
	static bool IsKadRunningInLanMode() { return s_statData[sdKadInLanMode] != 0; }
	static uint32 GetKadNodes() { return s_statData[sdKadNodes]; }
	static Kademlia::ContactDistributionState GetKadContactDistribution(
		Kademlia::ContactDistribution &distribution);

	static void UpdateStats(const CECPacket *stats, bool distributionRequested = false);
	static void ResetKadContactDistribution();

	void UpdateStatsTree();
	void RebuildStatTreeRemote(const CECTag *);
	void SetAverageMinutes(uint8 minutes) { average_minutes = minutes; }

private:
	static CStatTreeItemBase *GetTreeRoot() { return s_statTree; }

	// Helper for GetHistory(); shared with the monolithic build.
	void ComputeAverages(HR **pphr,
		listRPOS pos,
		unsigned cntFilled,
		double sStep,
		const std::vector<float *> &ppf,
		StatsGraphType which_graph);
};

#endif /* !CLIENT_GUI / CLIENT_GUI */

/// Shortcut for CStatistics.
typedef CStatistics theStats;

#endif // STATISTICS_H
// File_checked_for_headers
