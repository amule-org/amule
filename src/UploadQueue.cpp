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

#include "UploadQueue.h" // Interface declarations
#include "NetworkFunctions.h"
#include "UploadQueueKeepAlivePolicy.h"
#include <set>
#include "UploadQueueAddressPolicy.h"
#include "UploadCallbackPolicy.h"
#include "PeerAddressing.h"   // Needed for kCallbackRequestThrottleMs
#include "KadBuddyIdLayout.h" // Needed for IsKadCallbackThrottled

#include <protocol/Protocols.h>
#include <protocol/ed2k/Client2Client/TCP.h>
#include <common/Macros.h>
#include <common/Constants.h>

#include <cmath>

#include "Types.h" // Do_not_auto_remove (win32)

#ifdef __WINDOWS__
#include <winsock2.h> // Do_not_auto_remove (htonl/ntohs/inet_addr) -- legacy <winsock.h> pulls <windows.h> and trips winsock2.h:15 via later wx includes
#else
#include <sys/types.h>  // Do_not_auto_remove
#include <netinet/in.h> // Do_not_auto_remove
#include <arpa/inet.h>  // Do_not_auto_remove
#endif

#include "ServerConnect.h"   // Needed for CServerConnect
#include "KnownFile.h"       // Needed for CKnownFile
#include "Packet.h"          // Needed for CPacket
#include "ClientTCPSocket.h" // Needed for CClientTCPSocket
#include "SharedFileList.h"  // Needed for CSharedFileList
#include "updownclient.h"    // Needed for CUpDownClient
#include "amule.h"           // Needed for theApp
#include "Preferences.h"
#include "ClientList.h"
#include "Statistics.h" // Needed for theStats
#include "Logger.h"
#include <common/Format.h>
#include "UploadBandwidthThrottler.h"
#include "EMSocket.h"
#include "GuiEvents.h" // Needed for Notify_*
#include "ListenSocket.h"
#include "DownloadQueue.h"
#include "PartFile.h"

using UploadQueueAddressPolicy::HardMaxUploadSlotsPerScope;
using UploadQueueAddressPolicy::MaxUploadSlotsPerScope;

// TODO rewrite the whole networkcode, use overlapped sockets

CUploadQueue::CUploadQueue()
{
	m_nLastStartUpload = 0;
	m_lastSort = 0;
	m_lastDisplaySample = GetTickCount64();
	lastupslotHighID = true;
	m_allowKicking = true;
	m_allUploadingKnownFile = new CKnownFile;
}

/**
 * Asks a queued peer that cannot be contacted to connect instead of waiting for its own re-ask.
 *
 * Only the client the pass marked `m_bAddNextConnect` needs this, and only when a slot could
 * actually be given: the in-flight ceiling mirrors the slots admission can hand out, so an
 * all-LowID queue cannot turn into a burst of requests.
 */
bool CUploadQueue::TryStartUploadCallback(
	CUpDownClient *client, uint64 now, unsigned inFlight, unsigned inFlightCeiling)
{
	if (!client->m_bAddNextConnect || !MayStartUploadCallback(client->m_uploadCallbackSpent)) {
		return false;
	}
	// A request still in flight gets its whole window before the next route is tried.
	if (inFlight >= inFlightCeiling || client->HasUploadCallbackInFlight(now)) {
		return false;
	}
	SUploadCallbackRouteFacts facts;
	facts.canTakeCallback = theApp->CanDoCallback(client->GetServerIP(), client->GetServerPort());
	facts.directCallback = client->IsDirectCallbackPossible();
	// A request the peer drops would hold an in-flight place for nothing.
	facts.directThrottled = IsDirectCallbackThrottled(
		client->GetLastDirectCallbackRequest(), now, PeerAddressing::kCallbackRequestThrottleMs);
	facts.directTried = client->m_uploadDirectCallbackTried;
	// A HighID known by its IPv6 has ID 0 here, which no server can call.
	facts.onOurServer =
		client->GetUserIDHybrid() != 0 &&
		theApp->serverconnect->IsLocalServer(client->GetServerIP(), client->GetServerPort());
	facts.kadBuddyCallback = client->IsUploadKadBuddyCallbackPossible();
	facts.kadBuddyThrottled = Kademlia::IsKadCallbackThrottled(client->GetKadCallbackSentTime(), now);
	facts.kadBuddyTried = client->m_uploadKadBuddyCallbackTried;
	EContactRouteReport route = UploadCallbackRoute(facts);
	if (route == EContactRouteReport::DirectUdpCallback) {
		client->SendDirectCallbackRequest();
		AddDebugLogLineN(
			logLocalClient, "Started direct UDP upload callback to " + client->GetFullIP());
	} else if (route == EContactRouteReport::ServerCallback) {
		client->SendClassicCallbackRequest();
		AddDebugLogLineN(logLocalClient, "Started classic upload callback to " + client->GetFullIP());
	} else if (route == EContactRouteReport::KadBuddy) {
		// The download side's layout state is left alone: only its own requests may switch it.
		client->SendKadBuddyCallbackRequest();
		AddDebugLogLineN(
			logLocalClient, "Started Kad buddy upload callback to " + client->GetFullIP());
	} else {
#ifdef ENABLE_NAT_TRAVERSAL
		// Each route reports whether it actually sent: with no route, or with the NAT-T
		// settings off, the peer must not be marked spent nor fill the in-flight ceiling.
		if (client->TrySendForeignNatCallbackRequest(kUploadCallbackForeignTargetShare)) {
			route = EContactRouteReport::ForeignNatCallback;
		} else if (client->TrySendLowIdHolePunchRequest()) {
			route = EContactRouteReport::ServerHolePunch;
		} else if (client->TrySendNatCallbackRequest()) {
			route = EContactRouteReport::NatCallback;
		} else {
			return false;
		}
#else
		return false;
#endif
	}
	client->NoteUploadCallbackSent(now, route);
	if (UploadCallbackSpendsPeer(route)) {
		client->MarkUploadCallbackSpent();
	}
	return true;
}

void CUploadQueue::SortGetBestClient(CClientRef *bestClient)
{
	uint64 tick = GetTickCount64();
	m_lastSort = tick;
	// Deleted after the walk: Safe_Delete() erases waiting-list entries, maybe the next one.
	std::vector<CClientRef> purged;
	CClientRefList::iterator it = m_waitinglist.begin();
	for (; it != m_waitinglist.end();) {
		CClientRefList::iterator it2 = it++;
		CUpDownClient *cur_client = it2->GetClient();

		// clear dead clients
		if (tick - cur_client->GetLastUpRequest() > MAX_PURGEQUEUETIME ||
			!theApp->sharedfiles->GetFileByID(cur_client->GetUploadFileID())) {
			purged.emplace_back(
				cur_client CLIENT_DEBUGSTRING("CUploadQueue::SortGetBestClient purge"));
			cur_client->ClearWaitStartTime();
			RemoveFromWaitingQueue(it2);
			continue;
		}

		if (cur_client->IsBanned() ||
			IsSuspended(cur_client->GetUploadFileID())) { // Banned client or suspended upload ?
			cur_client->ClearScore();
			continue;
		}

		uint32 cur_score = cur_client->CalculateScore();
		// Check if it's better than that of a previous one, and move it up then.
		CClientRefList::iterator it1 = it2;
		while (it1 != m_waitinglist.begin()) {
			--it1;
			if (cur_score > it1->GetClient()->GetScore()) {
				std::swap(*it2, *it1);
				--it2;
			} else {
				// no need to check further since list is already sorted
				break;
			}
		}
	}
	for (const CClientRef &ref : purged) {
		CUpDownClient *client = ref.GetClient();
		if (!client->GetSocket() && client->Disconnected("AddUpNextClient - purged")) {
			client->Safe_Delete();
		}
	}

	// Second pass: calculate queue rank, find the best high id client, and mark all better low id
	// clients as enabled for upload.
	uint16 rank = 1;
	bool bestClientFound = false;
	// How many callbacks this pass may have in flight: the slots admission can give at its start.
	// Read once here because lastupslotHighID changes as the pass takes clients, and a callback
	// started halfway through must not be judged against a ceiling the pass itself moved.
	const unsigned maxSlots = GetUploadSlotCeiling(tick);
	const unsigned freeSlots = maxSlots > m_uploadinglist.size() ? maxSlots - m_uploadinglist.size() : 0;
	const unsigned callbackCeiling = MaxInflightUploadCallbacks(freeSlots, lastupslotHighID);
	unsigned inFlightCallbacks = 0;
	for (const CClientRef &waiting : m_waitinglist) {
		CUpDownClient *waitingClient = waiting.GetClient();
		waitingClient->ExpireTimedOutUploadCallback(tick);
		if (waitingClient->HasUploadCallbackInFlight(tick)) {
			++inFlightCallbacks;
		}
	}
	// The first client its scope cap holds back that could take a spare slot now.
	CClientRefList::iterator overCap = m_waitinglist.end();
	for (it = m_waitinglist.begin(); it != m_waitinglist.end();) {
		CClientRefList::iterator it2 = it++;
		CUpDownClient *cur_client = it2->GetClient();
		cur_client->SetUploadQueueWaitingPosition(rank++);
		if (bestClientFound || cur_client->IsBanned()) {
			// There's a better high id client, or this one may not upload
			cur_client->m_bAddNextConnect = false;
		} else {
			const bool waitsForConnect = cur_client->HasLowID() && !cur_client->IsConnected() &&
						     !cur_client->IsCallableIPv6Contact();
			const unsigned held = UploadSlotsInScope(cur_client);
			if (held >= MaxUploadSlotsPerScope) {
				cur_client->m_bAddNextConnect = false;
				if (!waitsForConnect && overCap == m_waitinglist.end() &&
					held < HardMaxUploadSlotsPerScope) {
					overCap = it2;
				}
			} else if (waitsForConnect) {
				// No better high id client, so start upload to this one once it connects
				cur_client->m_bAddNextConnect = true;
				if (bestClient) {
					if (TryStartUploadCallback(
						    cur_client, tick, inFlightCallbacks, callbackCeiling)) {
						++inFlightCallbacks;
					}
				}
			} else {
				// We found a high id client (or a currently connected low id client, or a
				// client dialled at a native or advertised IPv6 that has not gone unanswered)
				bestClientFound = true;
				cur_client->m_bAddNextConnect = false;
				if (bestClient) {
					if (overCap != m_waitinglist.end()) {
						AddDebugLogLineN(logLocalClient,
							"Skipped upload slot for " +
								overCap->GetClient()->GetFullIP() +
								": its accounting scope holds the maximum "
								"number of slots");
					}
					bestClient->Link(cur_client CLIENT_DEBUGSTRING(
						"CUploadQueue::SortGetBestClient"));
					RemoveFromWaitingQueue(it2);
					rank--;
					lastupslotHighID = true; // VQB LowID alternate
				}
			}
		}
	}

	// A soft cap. A slot is free whenever bestClient is asked for, so with nobody else able to
	// take it, a capped client gets spare capacity only, up to the hard cap. A LowID client still
	// waiting to connect gets none above the soft cap. Once others wait, slots fill, kicking
	// resumes, and rotation brings the scope back under its cap.
	if (bestClient && !bestClientFound && overCap != m_waitinglist.end()) {
		for (it = std::next(overCap); it != m_waitinglist.end(); ++it) {
			it->GetClient()->SetUploadQueueWaitingPosition(
				it->GetClient()->GetUploadQueueWaitingPosition() - 1);
		}
		AddDebugLogLineN(logLocalClient,
			"Spare upload slot over the scope cap for " + overCap->GetClient()->GetFullIP());
		bestClient->Link(overCap->GetClient() CLIENT_DEBUGSTRING("CUploadQueue::SortGetBestClient"));
		RemoveFromWaitingQueue(overCap);
		rank--;
		lastupslotHighID = true;
	}

#ifdef __DEBUG__
	AddDebugLogLineN(logLocalClient, CFormat("Current UL queue (%d):") % (rank - 1));
	for (it = m_waitinglist.begin(); it != m_waitinglist.end(); ++it) {
		CUpDownClient *c = it->GetClient();
		AddDebugLogLineN(logLocalClient,
			CFormat("%4d %7d  %s %5d  %s") % c->GetUploadQueueWaitingPosition() % c->GetScore() %
				(c->HasLowID() ? (c->IsConnected() ? "LoCon" : "LowId") : "High ") %
				c->ECID() % c->GetUserName());
	}
#endif // __DEBUG__
}

unsigned CUploadQueue::UploadSlotsInScope(const CUpDownClient *client) const
{
	// A friend slot is the user's own grant, so no scope cap applies.
	if (client->HasProvenFriendSlot()) {
		return 0;
	}
	return UploadQueueAddressPolicy::UploadSlotsInScope(client->GetUserAddress(),
		m_uploadinglist,
		[](const CClientRef &ref) -> const CNetworkAddress & {
			return ref.GetClient()->GetUserAddress();
		});
}

void CUploadQueue::AddUpNextClient(CUpDownClient *directadd)
{
	CUpDownClient *newclient = NULL;
	CClientRef newClientRef;
	// select next client or use given client
	if (!directadd) {
		SortGetBestClient(&newClientRef);
		newclient = newClientRef.GetClient();
#if EXTENDED_UPLOADQUEUE
		if (!newclient) {
			// Nothing to upload. Try to find something from the sources.
			if (PopulatePossiblyWaitingList() > 0) {
				newClientRef = *m_possiblyWaitingList.begin();
				m_possiblyWaitingList.pop_front();
				newclient = newClientRef.GetClient();
				AddDebugLogLineN(logLocalClient,
					"Added client from possiblyWaitingList " + newclient->GetFullIP());
			}
		}
#endif
		if (!newclient) {
			return;
		}
	} else {
		// Check if requested file is suspended or not shared (maybe deleted recently)

		if (IsSuspended(directadd->GetUploadFileID()) ||
			!theApp->sharedfiles->GetFileByID(directadd->GetUploadFileID())) {
			return;
		} else {
			newclient = directadd;
		}
	}

	if (IsDownloading(newclient)) {
		return;
	}
	// tell the client that we are now ready to upload
	if (!newclient->IsConnected()) {
		newclient->SetUploadState(US_CONNECTING);
		if (!newclient->TryToConnect(true)) {
			return;
		}
	} else {
		CPacket *packet = new CPacket(OP_ACCEPTUPLOADREQ, 0, OP_EDONKEYPROT);
		theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
		AddDebugLogLineN(
			logLocalClient, "Local Client: OP_ACCEPTUPLOADREQ to " + newclient->GetFullIP());
		newclient->SendPacket(packet, true);
		newclient->SetUploadState(US_UPLOADING);
	}
	newclient->SetUpStartTime();
	newclient->ResetSessionUp();

	{
		// Guard against concurrent iteration by the disk I/O thread.
		wxMutexLocker lock(m_uploadingListMutex);
		theApp->uploadBandwidthThrottler->AddToStandardList(
			m_uploadinglist.size(), newclient->GetSocket());
		m_uploadinglist.push_back(CCLIENTREF(newclient, "CUploadQueue::AddUpNextClient"));
	}
	m_allUploadingKnownFile->AddUploadingClient(newclient);
	theStats::AddUploadingClient();

	CKnownFile *reqfile = const_cast<CKnownFile *>(newclient->GetUploadFile());
	if (reqfile) {
		reqfile->statistic.AddAccepted();
	}

	if (newclient->GetUploadKeepAlivePings() > 0) {
		AddDebugLogLineN(logLocalClient,
			CFormat(wxT("[KeepAlive] Rescued %s (%s %s) after %u pings nick=%s")) %
				newclient->GetFullIP() % newclient->GetSoftStr() %
				newclient->GetVersionString() %
				static_cast<unsigned>(newclient->GetUploadKeepAlivePings()) %
				newclient->GetUserName());
		newclient->ClearUploadKeepAlive();
	}
	Notify_SharedCtrlRefreshClient(newclient->ECID(), AVAILABLE_SOURCE);
}

void CUploadQueue::ProcessUploadKeepAlives(uint64 now)
{
	if (!theApp->serverconnect || !theApp->listensocket) {
		return;
	}
	if (now < m_lastKeepAliveCheck || now - m_lastKeepAliveCheck < kUploadKeepAliveTickMs) {
		return;
	}
	m_lastKeepAliveCheck = now;

	if (theApp->listensocket->TooManySockets()) {
		return;
	}

	std::set<CNetworkAddress> seenScopes;

	for (const CClientRef &ref : m_waitinglist) {
		CUpDownClient *client = ref.GetClient();
		if (!client) {
			continue;
		}
		if (!client->IsConnected()) {
			if (client->GetUploadKeepAlivePings() > 0) {
				AddDebugLogLineN(logLocalClient,
					CFormat(wxT("[KeepAlive] Disconnected %s (%s %s) after %u pings "
						    "nick=%s")) %
						client->GetFullIP() % client->GetSoftStr() %
						client->GetVersionString() %
						static_cast<unsigned>(client->GetUploadKeepAlivePings()) %
						client->GetUserName());
				client->ClearUploadKeepAlive();
			}
			continue;
		}

		SUploadKeepAliveFacts facts;
		facts.hasLowId = client->HasLowID();
		facts.connected = true;
		facts.extProtocol = client->ExtProtocolAvailable();
		facts.inQueue = client->GetUploadState() == US_ONUPLOADQUEUE && !client->IsBanned();
		facts.queuePosition = client->GetUploadQueueWaitingPosition();
		facts.hasDirectCallback = client->IsDirectCallbackPossible();
		facts.onOurServer =
			client->GetUserIDHybrid() != 0 &&
			theApp->serverconnect->IsLocalServer(client->GetServerIP(), client->GetServerPort());
		facts.hasKadBuddyCallback = client->IsUploadKadBuddyCallbackPossible();
		facts.hasCallableIPv6 = client->IsCallableIPv6Contact();
		facts.hasHelloBuddy = client->GetBuddyIP() != 0 && client->GetBuddyPort() != 0;
		facts.unaskedRankings = client->GetUnaskedRankingsSent();

		if (!IsUploadKeepAliveEligible(facts)) {
			continue;
		}

		const CNetworkAddress clientAddress = client->GetUserAddress();
		if (UploadQueueAddressPolicy::IsMatchable(clientAddress)) {
			const CNetworkAddress clientScope = PeerAddressing::RateLimitScope(clientAddress);
			if (!seenScopes.insert(clientScope).second) {
				continue;
			}
		}

		const uint64 lastActivity =
			std::max<uint64>(client->GetLastUpRequest(), client->GetLastQueueRankKeepAliveAt());
		if (!IsUploadKeepAliveDue(lastActivity, now)) {
			continue;
		}
		const bool firstPing = client->GetUploadKeepAlivePings() == 0;
		client->SendRankingInfo();
		client->MarkUnaskedRankingSent(now);
		client->MarkUploadKeepAlivePingSent();
		if (firstPing) {
			AddDebugLogLineN(logLocalClient,
				CFormat(wxT("[KeepAlive] Retaining %s (%s %s) pos=%u buddy=%s nick=%s")) %
					client->GetFullIP() % client->GetSoftStr() %
					client->GetVersionString() %
					static_cast<unsigned>(client->GetUploadQueueWaitingPosition()) %
					Uint32_16toStringIP_Port(
						client->GetBuddyIP(), client->GetBuddyPort()) %
					client->GetUserName());
		}
	}
}

void CUploadQueue::Process()
{
	// Check if someone's waiting, if there is a slot for him,
	// or if we should try to free a slot for him
	uint64 tick = GetTickCount64();
	// Nobody waiting, or an upload started recently. (This should really check for "no HighID
	// clients queued", but the cost outweighs the benefit: as it is, a slot is freed even when
	// the whole queue is LowID and cannot take it -- just one, and the kicked client gets it
	// straight back if it has HighID.) Running out of sockets stops new clients being added,
	// but does not kick existing ones, or uploading would cease at once.
	UpdateUnderfillState(tick);
	ProcessUploadKeepAlives(tick);

#if EXTENDED_UPLOADQUEUE
	if (tick - m_nLastStartUpload < 1000
#else
	if (m_waitinglist.empty() || tick - m_nLastStartUpload < 1000
#endif
		|| theApp->listensocket->TooManySockets()) {
		m_allowKicking = false;
		// Already a slot free, try to fill it
	} else if (m_uploadinglist.size() < GetUploadSlotCeiling(tick)) {
		const size_t prevUploadingCount = m_uploadinglist.size();
		m_allowKicking = false;
		m_nLastStartUpload = tick;
		AddUpNextClient();
		if (m_uploadinglist.size() > prevUploadingCount && m_uploadinglist.size() > GetMaxSlots()) {
			// Never lower: after several peers leave at once, the target still holds.
			m_extraSlots = std::max(
				m_extraSlots, static_cast<uint32>(m_uploadinglist.size() - GetMaxSlots()));
			AddDebugLogLineN(logLocalClient,
				CFormat("Extra upload slot #%u opened (base: %u, rate: %u KB/s, limit: %u "
					"KB/s, waiting: %u)") %
					static_cast<unsigned>(m_uploadinglist.size()) % GetMaxSlots() %
					static_cast<unsigned>(theStats::GetUnderfillUploadRate() / 1024) %
					thePrefs::GetMaxUpload() %
					static_cast<unsigned>(m_waitinglist.size()));
		}
		// All slots taken, try to free one
	} else if (UnderfillHasRoom()) {
		// Room available but pacing delay active: do not evict peers while waiting
		m_allowKicking = false;
	} else if (thePrefs::GetExtraUploadSlots() && !IsUploadRateUnderfilled() &&
		   m_uploadinglist.size() > GetMaxSlots() && m_uploadinglist.size() <= GetExtraSlotCap() &&
		   tick < m_lastKickTick + kUnderfillSlotMs) {
		// Drain extra slots gradually (one per 5s window) so rate counter can settle
		m_allowKicking = false;
	} else {
		m_allowKicking = true;
	}

	// The loop that feeds the upload slots with data.
	CClientRefList::iterator it = m_uploadinglist.begin();
	while (it != m_uploadinglist.end()) {
		// Get the client. Note! Also updates pos as a side effect.
		const CClientRef keepAlive(CCLIENTREF(it++->GetClient(), "CUploadQueue::Process"));
		CUpDownClient *cur_client = keepAlive.GetClient();

		// It seems chatting or friend slots can get stuck at times in upload.. This needs looked
		// into..
		if (!cur_client->GetSocket()) {
			RemoveFromUploadQueue(cur_client, "no socket");
			if (cur_client->Disconnected(_T("CUploadQueue::Process"))) {
				cur_client->Safe_Delete();
			}
		} else if (cur_client->m_bIOError) {
			// Disk I/O thread signaled an error for this client
			RemoveFromUploadQueue(cur_client, "read error");
		} else {
			cur_client->SendBlockData();
		}
	}

	if (tick - m_lastDisplayUpdate >= 1000) {
		m_lastDisplayUpdate = tick;
		// Many peers can upload the same file. Queue each file once, after all peer
		// snapshots are published; the GUI repaints it on its own one-second tick.
		std::set<const CKnownFile *> files;
		for (const CClientRef &client : m_uploadinglist) {
			if (const CKnownFile *file = client.GetUploadFile()) {
				files.insert(file);
			}
		}
		for (const CKnownFile *file : files) {
			Notify_SharedFilesUpdateItemDeferred(const_cast<CKnownFile *>(file));
		}
	}

	// Save used bandwidth for speed calculations
	uint64 sentBytes = theApp->uploadBandwidthThrottler->GetNumberOfSentBytesSinceLastCallAndReset();
	(void)theApp->uploadBandwidthThrottler->GetNumberOfSentBytesOverheadSinceLastCallAndReset();

	if (sentBytes) {
		theStats::AddSentBytes(sentBytes, m_lastDisplaySample, tick);
	}

	m_lastDisplaySample = tick;

	// Periodically resort queue if it doesn't happen anyway
	if ((sint64)(tick - m_lastSort) > MIN2MS(2)) {
		SortGetBestClient();
	}
}

uint32 CUploadQueue::GetMaxSlots() const
{
	uint32 nMaxSlots = 0;
	float kBpsUpPerClient = (float)thePrefs::GetSlotAllocation();
	if (thePrefs::GetMaxUpload() == UNLIMITED) {
		// Speed-based formula plus a floor. The raw "currentRate / slotRate + 2" is a
		// chicken-and-egg trap: with 0 B/s observed uplink it caps at 2 slots, too few
		// parallel TCP flows to break cold-start and let the uplink ramp up.
		const uint32 N_FLOOR = 20;
		float kBpsUp = theStats::GetUploadRate() / 1024.0f;
		uint32 bySpeed = (uint32)(kBpsUp / kBpsUpPerClient) + 2;
		nMaxSlots = bySpeed > N_FLOOR ? bySpeed : N_FLOOR;
	} else {
		if (thePrefs::GetMaxUpload() >= SLOT_SCALING_MIN_UPLOAD) {
			nMaxSlots = (uint32)floor((float)thePrefs::GetMaxUpload() / kBpsUpPerClient + 0.5);
			// floor(x + 0.5) is a way of doing round(x) that works with gcc < 3 ...
			if (nMaxSlots < MIN_UP_CLIENTS_ALLOWED) {
				nMaxSlots = MIN_UP_CLIENTS_ALLOWED;
			}
		} else {
			nMaxSlots = MIN_UP_CLIENTS_ALLOWED;
		}
	}
	if (nMaxSlots > MAX_UP_CLIENTS_ALLOWED) {
		nMaxSlots = MAX_UP_CLIENTS_ALLOWED;
	}
	return nMaxSlots;
}

CUploadQueue::~CUploadQueue()
{
	wxASSERT(m_waitinglist.empty());
	wxASSERT(m_uploadinglist.empty());
	delete m_allUploadingKnownFile;
}

bool CUploadQueue::IsOnUploadQueue(const CUpDownClient *client) const
{
	for (CClientRefList::const_iterator it = m_waitinglist.begin(); it != m_waitinglist.end(); ++it) {
		if (it->GetClient() == client) {
			return true;
		}
	}
	return false;
}

bool CUploadQueue::IsDownloading(const CUpDownClient *client) const
{
	for (CClientRefList::const_iterator it = m_uploadinglist.begin(); it != m_uploadinglist.end(); ++it) {
		if (it->GetClient() == client) {
			return true;
		}
	}
	return false;
}

CUpDownClient *CUploadQueue::FindUploadingClient(uint32 ecid) const
{
	for (const CClientRef &ref : m_uploadinglist) {
		CUpDownClient *client = ref.GetClient();
		if (client != nullptr && client->ECID() == ecid) {
			return client;
		}
	}
	return nullptr;
}

CUpDownClient *CUploadQueue::GetWaitingClientByIP_UDP(
	const CNetworkAddress &address, uint16 nUDPPort, bool bIgnorePortOnUniqueIP, bool *pbMultipleIPs)
{
	CUpDownClient *pMatchingIPClient = NULL;
	CUpDownClient *advertised = nullptr;

	int cMatches = 0;
	int advertisedMatches = 0;

	// Hoisted: the requester is one value for the whole walk, and the list runs to
	// thePrefs::GetQueueSize() entries. The out-parameter is answered on the way out,
	// as the walk below does, rather than left to whatever the caller initialised.
	if (!UploadQueueAddressPolicy::IsMatchable(address)) {
		if (pbMultipleIPs) {
			*pbMultipleIPs = false;
		}
		return nullptr;
	}
	const PeerAddressing::UdpEndpoint source{ address, nUDPPort };

	CClientRefList::iterator it = m_waitinglist.begin();
	for (; it != m_waitinglist.end(); ++it) {
		CUpDownClient *cur_client = it->GetClient();
		// The identity, or the IPv6 a peer known by its IPv4 last said hello from.
		const CNetworkAddress matched = PeerAddressing::MatchUdpSource(
			address, cur_client->GetUserAddress(), cur_client->GetHelloIPv6Alias());
		const bool sameAddress = matched.IsPresent();

		// Through MatchesUdpSource() rather than == on the two ports: a queued client
		// that never advertised a UDP port carries zero, and a relayed request naming
		// port zero would otherwise be an exact match against it. That client is then
		// charged an ask count, and on the UDP twin can be banned for it.
		if (sameAddress &&
			PeerAddressing::MatchesUdpSource({ matched, cur_client->GetUDPPort() }, source)) {
			return cur_client;
		} else if (sameAddress && bIgnorePortOnUniqueIP) {
			pMatchingIPClient = cur_client;
			cMatches++;
		} else if (PeerAddressing::MatchesUdpSource(
				   { cur_client->GetAdvertisedIPv6(), cur_client->GetUDPPort() }, source)) {
			// It queued over IPv4 and only told us this IPv6, which nothing proves. So its port
			// must match too, and a client known by the address comes first.
			advertised = cur_client;
			++advertisedMatches;
		}
	}

	if (cMatches == 0) {
		pMatchingIPClient = advertised;
		cMatches = advertisedMatches;
	}
	if (pbMultipleIPs) {
		*pbMultipleIPs = cMatches > 1;
	}

	if (pMatchingIPClient && cMatches == 1) {
		return pMatchingIPClient;
	} else {
		return NULL;
	}
}

void CUploadQueue::AdmitUploadCallbackAnswer(CUpDownClient *client)
{
	if (!client->IsUploadCallbackExpected(::GetTickCount64())) {
		return;
	}
	// One answered callback per request interval, whatever its route.
	client->MarkUploadCallbackSpent();
	// A banned peer never gets a slot, and one that already left the queue has nothing to admit:
	// the exemption lasts 30 s, longer than the queue does.
	if (client->IsBanned() || !IsOnUploadQueue(client)) {
		return;
	}
	client->ClearUploadCallbackInFlight();
	if (!TryTakeLowIdAlternationSlot(client)) {
		client->SendRankingInfo();
		client->MarkUnaskedRankingSent(GetTickCount64());
	}
}

/**
 * Gives a LowID client its extra upload slot once it reaches the top of the queue.
 *
 * A LowID client cannot be contacted when it reaches the top, so it is only marked for
 * uploading and takes its slot through the connection it initiates next. No slot is free then,
 * so it is assigned an extra one, taking the count one over the configured number; no further
 * LowID client gets a slot until a HighID client has, or a slot really is free.
 */
bool CUploadQueue::TryTakeLowIdAlternationSlot(CUpDownClient *client)
{
	if (!client->m_bAddNextConnect) {
		return false;
	}
	uint32 maxSlots = GetUploadSlotCeiling();
	if (lastupslotHighID) {
		maxSlots++;
	}
	if (m_uploadinglist.size() >= maxSlots || UploadSlotsInScope(client) >= MaxUploadSlotsPerScope) {
		return false;
	}
	client->m_bAddNextConnect = false;
	const CClientRef keepAlive{ CCLIENTREF(client, "CUploadQueue::TryTakeLowIdAlternationSlot") };
	RemoveFromWaitingQueue(client);
	AddUpNextClient(client);
	lastupslotHighID = false; // LowID alternate
	return true;
}

/**
 * Whether the queue may take another client from this client's address-accounting scope.
 *
 * Identity stays keyed by the exact canonical address, while IPv6 rate limiting aggregates a
 * delegated /64. A client without an address has no host identity and is intentionally outside
 * this cap. Only clients actually queued are counted: an earlier check also counted the tracked
 * "deleted clients" list, so a client behind a shared or NAT IP that simply cancelled a few
 * downloads was locked out for up to two hours, cleared only by a restart. Flood protection is
 * the aggressiveness/ban path's job.
 */
bool CUploadQueue::IsWithinUploadScopeLimit(CUpDownClient *client)
{
	const CNetworkAddress clientAddress = client->GetUserAddress();
	if (!UploadQueueAddressPolicy::IsMatchable(clientAddress)) {
		return true;
	}
	// The scope is one value for the whole walk, which runs to thePrefs::GetQueueSize() entries.
	const CNetworkAddress clientScope = PeerAddressing::RateLimitScope(clientAddress);
	int ipCount = 1;
	for (const auto &entry : m_waitinglist) {
		CUpDownClient *cur_client = entry.GetClient();
		const CNetworkAddress &otherAddress = cur_client->GetUserAddress();
		if (cur_client != client && UploadQueueAddressPolicy::IsMatchable(otherAddress) &&
			PeerAddressing::RateLimitScope(otherAddress) == clientScope) {
			ipCount++;
		}
	}
	if (ipCount <= 3) {
		return true;
	}
	AddDebugLogLineN(logLocalClient,
		CFormat("Rejected upload request from %s: too many clients (%d) in the same "
			"accounting scope (%s) already on the upload queue") %
			clientAddress.ToWxString() % ipCount % clientScope.ToWxString());
	return false;
}

void CUploadQueue::AddClientToQueue(CUpDownClient *client)
{
	// The hash of a friend is enough here: a friend asks before its signature can be here, and this
	// gives only a place in the queue.
	if (theApp->serverconnect->IsConnected() && theApp->serverconnect->IsLowID() &&
		!theApp->serverconnect->IsLocalServer(client->GetServerIP(), client->GetServerPort()) &&
		client->GetDownloadState() == DS_NONE && !client->HasFriendHash() &&
		theStats::GetWaitingUserCount() > 50) {
		// Well, all that issues finish in the same: don't allow to add to the queue
		return;
	}

	if (client->IsBanned()) {
		return;
	}

	if (client->IsUploadCallbackExpected(::GetTickCount64())) {
		// This arrival answers our callback; it is not a new peer request.
		client->ClearUploadCallbackInFlight();
	} else {
		client->AddAskedCount();
		client->SetLastUpRequest();
	}

	// Looked up in the list, not by hash: a client with no valid hash is not in the hash index.
	if (IsOnUploadQueue(client)) {
		// Where LowID clients get their upload slot. They cannot be contacted on reaching the
		// top of the queue, so they are only marked for uploading and get their slot through the
		// connection they initiate next. No slot is free then, so they are assigned an extra
		// one, taking the count one over the configured number; no further LowID client gets a
		// slot until a HighID client has, or a slot really is free.
		if (TryTakeLowIdAlternationSlot(client)) {
			return;
		}

		client->SendRankingInfo();
		Notify_SharedCtrlRefreshClient(client->ECID(), AVAILABLE_SOURCE);
		return;
	}

	CClientList::SourceList found = theApp->clientlist->GetClientsByHash(client->GetUserHash());

	CClientList::SourceList::iterator it = found.begin();
	while (it != found.end()) {
		CUpDownClient *cur_client = it++->GetClient();

		if (cur_client != client && IsOnUploadQueue(cur_client)) {
			// Hash-clash, remove unidentified clients (possibly both)

			if (!cur_client->IsIdentified()) {
				// Cur_client isn't identified, remove it
				theApp->clientlist->AddTrackClient(cur_client);

				RemoveFromWaitingQueue(cur_client);
				if (!cur_client->GetSocket()) {
					if (cur_client->Disconnected("AddClientToQueue - same userhash")) {
						cur_client->Safe_Delete();
					}
				}
			}

			if (!client->IsIdentified()) {
				// New client isn't identified, remove it
				theApp->clientlist->AddTrackClient(client);

				if (!client->GetSocket()) {
					if (client->Disconnected("AddClientToQueue - same userhash")) {
						client->Safe_Delete();
					}
				}

				return;
			}
		}
	}

	if (!IsWithinUploadScopeLimit(client)) {
		return;
	}

	CKnownFile *reqfile = const_cast<CKnownFile *>(client->GetUploadFile());
	if (reqfile) {
		reqfile->statistic.AddRequest();
	}

	if (client->IsDownloading()) {
		// he's already downloading and wants probably only another file
		CPacket *packet = new CPacket(OP_ACCEPTUPLOADREQ, 0, OP_EDONKEYPROT);
		theStats::AddUpOverheadFileRequest(packet->GetPacketSize());
		AddDebugLogLineN(
			logLocalClient, "Local Client: OP_ACCEPTUPLOADREQ to " + client->GetFullIP());
		client->SendPacket(packet, true);
		return;
	}

	// TODO find better ways to cap the list
	if (m_waitinglist.size() >= (thePrefs::GetQueueSize())) {
		return;
	}

	uint64 tick = GetTickCount64();
	client->ClearWaitStartTime();
	// if possible start upload right away; with nobody waiting the slot is spare capacity
	if (m_waitinglist.empty() && tick - m_nLastStartUpload >= 1000 &&
		m_uploadinglist.size() < GetUploadSlotCeiling(tick) &&
		!theApp->listensocket->TooManySockets() &&
		UploadSlotsInScope(client) < HardMaxUploadSlotsPerScope) {
		AddUpNextClient(client);
		m_nLastStartUpload = tick;
		if (m_uploadinglist.size() > GetMaxSlots()) {
			m_extraSlots = std::max(
				m_extraSlots, static_cast<uint32>(m_uploadinglist.size() - GetMaxSlots()));
		}
	} else {
		m_waitinglist.push_back(
			CCLIENTREF(client, "CUploadQueue::AddClientToQueue m_waitinglist.push_back"));
		SortGetBestClient();
		theStats::AddWaitingClient();
		client->ClearAskedCount();
		client->SetUploadState(US_ONUPLOADQUEUE);
		client->SendRankingInfo();
	}
}

bool CUploadQueue::RemoveFromUploadQueue(CUpDownClient *client, const wxString &reason)
{
	// The list entry can be the last reference, and the client is used after the erase.
	const CClientRef keepAlive{ CCLIENTREF(client, "CUploadQueue::RemoveFromUploadQueue") };
	// Guard the find+erase against concurrent iteration by the disk I/O thread.
	bool found = false;
	{
		wxMutexLocker lock(m_uploadingListMutex);
		CClientRefList::iterator it =
			std::find(m_uploadinglist.begin(), m_uploadinglist.end(), CCLIENTREF(client, ""));
		if (it != m_uploadinglist.end()) {
			m_uploadinglist.erase(it);
			found = true;
		}
	}

	if (found) {
		// Only a client that had a slot, as eMule does: every deleted client passes through here.
		theApp->clientlist->AddTrackClient(client);
		AddDebugLogLineN(logFileIO,
			CFormat("Upload slot ended: id=%u reason=\"%s\" seconds=%u session_bytes=%u "
				"client=\"%s\"") %
				client->ECID() % reason % (client->GetUpStartTimeDelay() / 1000) %
				client->GetSessionUp() % client->GetClientVerString());
		m_allUploadingKnownFile->RemoveUploadingClient(client);
		theStats::RemoveUploadingClient();
		if (client->GetTransferredUp()) {
			theStats::AddSuccessfulUpload();
			theStats::AddUploadTime(client->GetUpStartTimeDelay() / 1000);
		} else {
			theStats::AddFailedUpload();
		}
		client->SetUploadState(US_NONE);
		client->ClearUploadBlockRequests();
		return true;
	}

	return false;
}

void CUploadQueue::RequeueUnreachable(CUpDownClient *client)
{
	const CClientRef keepAlive{ CCLIENTREF(client, "CUploadQueue::RequeueUnreachable keep") };
	RemoveFromUploadQueue(client, "unreachable");
	if (!IsOnUploadQueue(client)) {
		m_waitinglist.emplace_back(client CLIENT_DEBUGSTRING("CUploadQueue::RequeueUnreachable"));
		theStats::AddWaitingClient();
		client->SetUploadState(US_ONUPLOADQUEUE);
	}
	client->RecordUploadTurnFailure();
	client->m_bAddNextConnect = true;
	SortGetBestClient();
}

bool CUploadQueue::CheckForTimeOver(CUpDownClient *client)
{
	// Don't kick anybody if there's no need to
	if (!m_allowKicking) {
		return false;
	}
	// First, check if it is a VIP slot (friend or Release-Prio).
	if (client->HasProvenFriendSlot()) {
		return false; // never drop the friend
	}
	// Release-Prio and nobody on queue for it?
	if (client->GetUploadFile()->GetUpPriority() == PR_POWERSHARE) {
		// Keep it unless half of the UL slots are occupied with friends or Release uploads.
		uint16 vips = 0;
		for (CClientRefList::iterator it = m_uploadinglist.begin(); it != m_uploadinglist.end();
			++it) {
			CUpDownClient *cur_client = it->GetClient();
			if (cur_client->HasProvenFriendSlot() ||
				cur_client->GetUploadFile()->GetUpPriority() == PR_POWERSHARE) {
				vips++;
			}
		}
		// allow if VIP uploads occupy at most half of the possible upload slots
		if (vips <= GetMaxSlots() / 2) {
			return false;
		}
	}

	// Ordinary slots. "Transfer full chunks": drop a client after 10 MB uploaded or after an
	// hour, so the average UL speed should be at least 2.84 kB/s. We do not track what it is
	// downloading, but if it is all from one chunk it gets it.
	if (client->GetUpStartTimeDelay() > 3600000     // time: 1h
		|| client->GetSessionUp() > 10485760) { // data: 10MB
		m_allowKicking = false;                 // kick max one client per cycle
		m_lastKickTick = GetTickCount64();
		if (thePrefs::GetExtraUploadSlots() && m_uploadinglist.size() > GetMaxSlots() &&
			!IsUploadRateUnderfilled()) {
			if (m_extraSlots > 0) {
				--m_extraSlots;
			}
			AddDebugLogLineN(logLocalClient,
				CFormat("Extra upload slot #%u closed (base: %u, rate: %u KB/s)") %
					static_cast<unsigned>(m_uploadinglist.size()) % GetMaxSlots() %
					static_cast<unsigned>(theStats::GetUnderfillUploadRate() / 1024));
		}
		return true;
	}

	return false;
}

/**
 * Removes the file named by filehash from suspended_uploads_list.
 */
void CUploadQueue::ResumeUpload(const CMD4Hash &filehash)
{
	suspendedUploadsSet.erase(filehash);
	AddLogLineN(CFormat(_("Resuming uploads of file: %s")) % filehash.Encode());
}

/**
 * Stops the upload of the file named by filehash.
 *
 * terminate == false: the file is suspended while a download completes, and resumed afterwards, so
 * keeping the client makes sense. Such files go in suspendedUploadsSet.
 *
 * terminate == true: the file is deleted, so the client is not added to the waiting list. Waiting
 * clients are swept out on the next AddUpNextClient run, their file no longer being shared.
 */
uint16 CUploadQueue::SuspendUpload(const CMD4Hash &filehash, bool terminate)
{
	AddLogLineN(CFormat(_("Suspending upload of file: %s")) % filehash.Encode());
	uint16 removed = 0;

	if (!terminate) {
		suspendedUploadsSet.insert(filehash);
	}

	CClientRefList::iterator it = m_uploadinglist.begin();
	while (it != m_uploadinglist.end()) {
		CUpDownClient *potential = it++->GetClient();
		// check if the client is uploading the file we need to suspend
		if (potential->GetUploadFileID() == filehash) {
			const CClientRef keepAlive{ CCLIENTREF(
				potential, "CUploadQueue::SuspendUpload keep") };
			RemoveFromUploadQueue(potential, "suspended");
			// if suspend isn't permanent add it to the waiting queue
			if (terminate) {
				potential->SetUploadState(US_NONE);
			} else {
				if (!IsOnUploadQueue(potential)) {
					m_waitinglist.emplace_back(
						potential CLIENT_DEBUGSTRING("CUploadQueue::SuspendUpload"));
					theStats::AddWaitingClient();
				}
				potential->SetUploadState(US_ONUPLOADQUEUE);
				potential->SendRankingInfo();
				potential->MarkUnaskedRankingSent(GetTickCount64());
				Notify_SharedCtrlRefreshClient(potential->ECID(), AVAILABLE_SOURCE);
			}
			removed++;
		}
	}
	return removed;
}

bool CUploadQueue::RemoveFromWaitingQueue(CUpDownClient *client)
{
	CClientRefList::iterator it = m_waitinglist.begin();

	uint16 rank = 1;
	while (it != m_waitinglist.end()) {
		CClientRefList::iterator it1 = it++;
		if (it1->GetClient() == client) {
			RemoveFromWaitingQueue(it1);
			// update ranks of remaining queue
			while (it != m_waitinglist.end()) {
				it->GetClient()->SetUploadQueueWaitingPosition(rank++);
				++it;
			}
			return true;
		}
		rank++;
	}
	return false;
}

void CUploadQueue::RemoveFromWaitingQueue(CClientRefList::iterator pos)
{
	// The list entry can be the last reference, and the client is used after the erase.
	const CClientRef keepAlive(CCLIENTREF(pos->GetClient(), "CUploadQueue::RemoveFromWaitingQueue"));
	CUpDownClient *client = keepAlive.GetClient();
	m_waitinglist.erase(pos);
	theStats::RemoveWaitingClient();
	// A ban stays on the address for its full time; leaving the queue does not lift it.
	client->SetUploadState(US_NONE);
	client->ClearScore();
	client->SetUploadQueueWaitingPosition(0);
}

#if EXTENDED_UPLOADQUEUE

int CUploadQueue::PopulatePossiblyWaitingList()
{
	static uint64 lastPopulate = 0;
	uint64 tick = GetTickCount64();
	int ret = m_possiblyWaitingList.size();
	if (tick - lastPopulate > MIN2MS(15)) {
		// repopulate in any case after this time
		m_possiblyWaitingList.clear();
	} else if (ret || tick - lastPopulate < SEC2MS(30)) {
		// don't retry too fast if list is empty
		return ret;
	}
	lastPopulate = tick;

	int nrDownloads = theApp->downloadqueue->GetFileCount();
	for (int idownload = 0; idownload < nrDownloads; idownload++) {
		CPartFile *download = theApp->downloadqueue->GetFileByIndex(idownload);
		if (!download || download->GetAvailablePartCount() == 0) {
			continue;
		}
		const CKnownFile::SourceSet &sources = download->GetSourceList();
		if (sources.empty()) {
			continue;
		}
		// Make a table which parts are available. No need to notify a client
		// which needs nothing we have.
		uint16 parts = download->GetPartCount();
		std::vector<bool> partsAvailable;
		partsAvailable.resize(parts);
		for (uint32 i = parts; i--;) {
			partsAvailable[i] = download->IsComplete(i);
		}
		for (CKnownFile::SourceSet::const_iterator it = sources.begin(); it != sources.end(); it++) {
			CUpDownClient *client = it->GetClient();
			if (!client || client->GetUploadFile() != download || client->HasLowID()) {
				continue;
			}
			const BitVector &partStatus = client->GetPartStatus();
			if (partStatus.size() != parts) {
				continue;
			}
			// Do we have something for him?
			bool haveSomething = false;
			for (uint32 i = parts; i--;) {
				if (partsAvailable[i] && !partStatus.get(i)) {
					haveSomething = true;
					break;
				}
			}
			if (haveSomething) {
				m_possiblyWaitingList.push_back(*it);
			}
		}
	}
	ret = m_possiblyWaitingList.size();
	AddDebugLogLineN(logLocalClient, CFormat("Populated PossiblyWaitingList: %d") % ret);
	return ret;
}

#endif // EXTENDED_UPLOADQUEUE

// File_checked_for_headers

bool CUploadQueue::IsUploadRateUnderfilled() const
{
	const uint32 maxUploadKB = thePrefs::GetMaxUpload();
	// Also covers UNLIMITED (0).
	if (maxUploadKB < SLOT_SCALING_MIN_UPLOAD) {
		return false;
	}
	// The 5 s rate: smooths 1-second WAN bursts while avoiding the 30-second cold-start lag.
	const uint64 currentRate = theStats::GetUnderfillUploadRate();
	const uint64 capBytes = static_cast<uint64>(maxUploadKB) * 1024;
	return currentRate * 100 < capBytes * kUnderfillSlotPercent;
}

void CUploadQueue::UpdateUnderfillState(uint64 curTick)
{
	const uint32 base = GetMaxSlots();
	if (m_uploadinglist.size() < base || !thePrefs::GetExtraUploadSlots()) {
		m_extraSlots = 0;
	} else if (!IsUploadRateUnderfilled()) {
		m_extraSlots = std::min(m_extraSlots, static_cast<uint32>(m_uploadinglist.size() - base));
	}
	if (!IsUploadRateUnderfilled() || m_uploadinglist.size() < base) {
		m_underfillSince = 0;
	} else if (m_underfillSince == 0) {
		m_underfillSince = curTick;
	}
}

bool CUploadQueue::UnderfillAllowsSlot(uint64 curTick) const
{
	if (curTick < m_nLastStartUpload + kUnderfillPacingMs) {
		return false;
	}
	if (m_underfillSince == 0 || curTick - m_underfillSince < kUnderfillSlotMs) {
		return false;
	}
	return UnderfillHasRoom();
}

uint32 CUploadQueue::GetExtraSlotCap() const
{
	const uint32 base = GetMaxSlots();
	return std::min(base + std::max<uint32>(1, base / 2), static_cast<uint32>(MAX_UP_CLIENTS_ALLOWED));
}

bool CUploadQueue::UnderfillHasRoom() const
{
	if (!thePrefs::GetExtraUploadSlots()) {
		return false;
	}
	if (!IsUploadRateUnderfilled()) {
		return false;
	}
	if (m_uploadinglist.size() >= GetExtraSlotCap()) {
		return false;
	}

	size_t busy = 0;
	for (const CClientRef &ref : m_uploadinglist) {
		if (const CUpDownClient *cur = ref.GetClient()) {
			if (const auto *sock = cur->GetSocket()) {
				if (sock->IsBusyQuickCheck()) {
					++busy;
				}
			}
		}
	}
	return m_uploadinglist.empty() || (busy * 10 < m_uploadinglist.size() * 9);
}

uint32 CUploadQueue::GetUploadSlotCeiling(uint64 curTick) const
{
	const uint32 base = GetMaxSlots();
	if (!thePrefs::GetExtraUploadSlots() || !IsUploadRateUnderfilled()) {
		return base;
	}
	const uint32 cap = GetExtraSlotCap();
	uint32 ceiling =
		std::min(std::max(base + m_extraSlots, static_cast<uint32>(m_uploadinglist.size())), cap);
	if (UnderfillAllowsSlot(curTick ? curTick : GetTickCount64()) && ceiling < cap) {
		++ceiling;
	}
	return ceiling;
}
