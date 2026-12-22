//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2011 Kry ( elkry@sourceforge.net / http://www.amule.org )
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2008-2011 Froenchenko Leonid (lfroen@gmail.com)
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

#include "config.h" // Needed for VERSION

#include <set>       // Needed for std::set (m_lastSentSharedFileIds)
#include <list>      // Needed for std::list (multi-search LRU ring)
#include <algorithm> // Needed for std::find (multi-search LRU ring), std::remove_if

#include <ec/cpp/ECMuleSocket.h> // Needed for CECSocket

#include <common/Format.h> // Needed for CFormat

#include <common/ClientVersion.h>
#include <common/MD5Sum.h>
#include <common/ProcessUsage.h>
#include "libs/ec/cpp/ECCrypt.h"

#include "ECIdDiff.h"            // Needed for ComputeRemovedIds
#include "ECNotificationDrain.h" // Bounded, deferred EC push delivery
#include "ExternalConn.h"        // Interface declarations
#include <stdexcept>
#include "libs/ec/cpp/ECSRP.h"
#include "libs/ec/cpp/ECSRPConfig.h"
#include "ECFullResponseCache.h" // Needed for s_ec*FullCache
#include "updownclient.h"        // Needed for CUpDownClient
#include "Server.h"              // Needed for CServer
#include "ServerList.h"          // Needed for CServerList
#include "PartFile.h"            // Needed for CPartFile
#include "ServerConnect.h"       // Needed for CServerConnect
#include "UploadQueue.h"         // Needed for CUploadQueue
#include "AmuleApiCredentials.h"
#include "BrowseManager.h"
#include "amule.h"      // Needed for theApp
#include "SearchList.h" // Needed for GetSearchResults
#include "ClientVersionString.h"
#include "MuleVersion.h" // Needed for GetShortMuleVersion()
#include "ClientList.h"
#include "ClientUDPSocket.h" // Needed for DirectServedStats
#include "ChatSessionStore.h"
#include "kademlia/utils/LookupDiagnosticsEC.h"
#include "ClientCreditsList.h" // Needed for CClientCreditsList
#include "ClientCredits.h"     // Needed for CClientCredits, ClientMetaStruct
#ifdef ENABLE_IP2COUNTRY
#include "IP2Country.h" // Needed for CIP2Country (history country codes)
#endif
#include "Preferences.h" // Needed for CPreferences
#include "Logger.h"
#include "GuiEvents.h"     // Needed for Notify_* macros
#include "Statistics.h"    // Needed for theStats
#include "KnownFileList.h" // Needed for CKnownFileList
#include "Friend.h"
#include "FriendList.h"
#include "RandomFunctions.h"
#include "kademlia/kademlia/Kademlia.h"
#ifdef ENABLE_IPV6
#include "AdvertisedIPv6.h" // Needed for AdvertisedIPv6ForPeers
#endif
#include "Statistics.h"

//-------------------- File_Encoder --------------------

// Encode 'obtained parts' info to be sent to remote gui
class CKnownFile_Encoder
{
	// number of sources for each part for progress bar colouring
	RLE_Data m_enc_data;

	// Reconcile epoch, stamped by CFileEncoderMap::UpdateEncoders on every encoder
	// whose file is still listed. Encoders left carrying an older stamp have lost their
	// file and are swept.
	uint64 m_seenEpoch;
	// Shared membership is independent of presence in the completed-download list.
	uint64 m_sharedEpoch;

	// Whether `Get_EC_Response_GetUpdate` has already sent this file to the client
	// carrying its identifying fields. False on a freshly-built encoder, which is what
	// makes a re-created encoder re-send full detail without the caller having to erase
	// anything. Also cleared when encoder-local shared membership changes, which need
	// not advance the file's own EC generation.
	//
	// Deliberately specific to that one response path rather than a general "the client
	// has this file": a path that has never sent the identity must not take the
	// unchanged-file shortcut, or the client is left with a child-less tag it turns into
	// a ghost entry. The GET_SHARED_FILES and GET_DLOAD_QUEUE handlers answer the same
	// question from their own sets, because they iterate a CopyFileList snapshot rather than
	// the encoder map.
	bool m_sentOnUpdatePath;

protected:
	const CKnownFile *m_file;

public:
	CKnownFile_Encoder(const CKnownFile *file = nullptr)
	: m_seenEpoch(0)
	, m_sharedEpoch(0)
	, m_sentOnUpdatePath(false)
	{
		m_file = file;
	}

	virtual ~CKnownFile_Encoder() {}

	virtual void Encode(CECTag *parent_tag);

	virtual void ResetEncoder() { m_enc_data.ResetEncoder(); }

	virtual void SetShared(bool) {}
	virtual bool IsShared() { return true; }
	virtual bool IsPartFile_Encoder() { return false; }
	const CKnownFile *GetFile() { return m_file; }

	uint64 GetSeenEpoch() const { return m_seenEpoch; }
	void SetSeenEpoch(uint64 epoch) { m_seenEpoch = epoch; }
	uint64 GetSharedEpoch() const { return m_sharedEpoch; }
	void SetSharedEpoch(uint64 epoch) { m_sharedEpoch = epoch; }

	bool WasSentOnUpdatePath() const { return m_sentOnUpdatePath; }
	void MarkSentOnUpdatePath() { m_sentOnUpdatePath = true; }
	void InvalidateUpdatePath() { m_sentOnUpdatePath = false; }
};

/*!
 * PartStatus strings and gap lists are long, so send an RLE-encoded difference
 * from the previous one rather than the full part-status string each time.
 *
 * PartFileEncoderData decodes only; CPartFile_Encoder encodes only.
 */
class CPartFile_Encoder : public CKnownFile_Encoder
{
	// blocks requested for download
	RLE_Data m_req_status;
	// gap list
	RLE_Data m_gap_status;
	// source names
	SourcenameItemMap m_sourcenameItemMap;
	// counter for unique source name ids
	int m_sourcenameID;
	// not all part files are shared (only when at least one part is complete)
	bool m_shared;

	// cast inherited member to CPartFile
	const CPartFile *m_PartFile()
	{
		wxCHECK(m_file->IsCPartFile(), NULL);
		return static_cast<const CPartFile *>(m_file);
	}

public:
	// encoder side
	CPartFile_Encoder(const CPartFile *file = 0)
	: CKnownFile_Encoder(file)
	{
		m_sourcenameID = 0;
		m_shared = false;
	}

	virtual ~CPartFile_Encoder() {}

	// encode - take data from m_file
	virtual void Encode(CECTag *parent_tag);

	// Encoder may reset history if full info requested
	virtual void ResetEncoder();

	virtual void SetShared(bool shared)
	{
		if (m_shared != shared) {
			m_shared = shared;
			// List membership can change without changing the file's EC generation.
			InvalidateUpdatePath();
		}
	}
	virtual bool IsShared() { return m_shared; }
	virtual bool IsPartFile_Encoder() { return true; }
};

// The encoders for the files this connection has told its client about, held in ECID
// order.
//
// A sorted vector rather than a std::map. The response walk touches every entry on
// every poll and does very little per entry, so its cost was dominated by chasing
// red-black-tree pointers around the heap -- a linear scan of a contiguous array is
// something the prefetcher can follow, a tree traversal is not. Lookup becomes a
// binary search, which is now the rarer operation.
class CFileEncoderMap
{
	typedef std::set<uint32> IDSet;

public:
	typedef std::pair<uint32, CKnownFile_Encoder *> value_type;
	typedef std::vector<value_type> Storage;
	typedef Storage::iterator iterator;
	typedef Storage::const_iterator const_iterator;

	~CFileEncoderMap();

	iterator begin() { return m_entries.begin(); }
	iterator end() { return m_entries.end(); }
	size_t size() const { return m_entries.size(); }

	// Binary search by ECID; end() when absent.
	iterator find(uint32 id);

	// The encoder for `id`, or NULL. Unlike std::map::operator[] this does not insert a
	// default-constructed entry on a miss -- that entry would have held a NULL encoder,
	// which the next reconcile would then have dereferenced.
	CKnownFile_Encoder *operator[](uint32 id);

	// If freshEcids is non-null, receives the ECIDs whose encoder was (re-)created this
	// call. A freshly-created encoder signals that the caller's per-ECID EC caches (the
	// CObjTagMap valuemap, and the encoder's own sent-with-detail flag) are stale
	// w.r.t. the client's view and must be dropped, so INC_UPDATE emissions re-send
	// identifying fields.
	void UpdateEncoders(IDSet *freshEcids = nullptr);

private:
	// Order entries, and order an entry against a bare ECID, so the same
	// predicate serves both the sort and the binary search.
	struct KeyLess
	{
		bool operator()(const value_type &a, const value_type &b) const { return a.first < b.first; }
		bool operator()(const value_type &a, uint32 id) const { return a.first < id; }
		bool operator()(uint32 id, const value_type &b) const { return id < b.first; }
	};

	// Entries created during a reconcile, merged in once the pass that made them is
	// done. Appending here rather than inserting into the middle of m_entries keeps a
	// first poll -- where every file is new -- from paying a memmove of the whole array
	// per file.
	Storage m_pending;
	void FlushPending();

	// Sorted ascending by ECID. The GET_UPDATE walk depends on that order:
	// it appends each ECID it passes to the list the removal merge consumes.
	Storage m_entries;

	// The list generations this map was last reconciled against. When both still match,
	// the lists have not gained or lost a file and the reconcile is a no-op.
	// `m_haveListGen` distinguishes "never reconciled" from "reconciled when both
	// counters happened to be zero", which is the state at startup.
	uint64 m_lastSharedGen = 0;
	uint64 m_lastDownloadGen = 0;
	bool m_haveListGen = false;

	// Monotonic reconcile counter; see UpdateEncoders. Two things make a stamp
	// comparison safe: the map belongs to one CECServerSocket, so encoders are never
	// shared across clients, and every UpdateEncoders call takes a fresh value before
	// stamping anything, so no encoder can already carry the value the current call is
	// about to use.
	uint64 m_epoch = 0;
};

CFileEncoderMap::~CFileEncoderMap()
{
	// DeleteContents() causes infinite recursion here!
	for (const value_type &e : m_entries) {
		delete e.second;
	}
	// Normally empty: every reconcile merges what it created before it
	// returns. Covers a throw part-way through one.
	for (const value_type &e : m_pending) {
		delete e.second;
	}
}

CFileEncoderMap::iterator CFileEncoderMap::find(uint32 id)
{
	const iterator it = std::lower_bound(m_entries.begin(), m_entries.end(), id, KeyLess());
	return (it != m_entries.end() && it->first == id) ? it : m_entries.end();
}

CKnownFile_Encoder *CFileEncoderMap::operator[](uint32 id)
{
	const iterator it = find(id);
	return it == m_entries.end() ? nullptr : it->second;
}

void CFileEncoderMap::FlushPending()
{
	if (m_pending.empty()) {
		return;
	}
	// Sort what arrived, then merge the two runs. Both are already ordered,
	// so this is linear in the total rather than a re-sort of everything.
	std::sort(m_pending.begin(), m_pending.end(), KeyLess());
	const Storage::difference_type split = static_cast<Storage::difference_type>(m_entries.size());
	m_entries.insert(m_entries.end(), m_pending.begin(), m_pending.end());
	std::inplace_merge(m_entries.begin(), m_entries.begin() + split, m_entries.end(), KeyLess());
	m_pending.clear();
}

// Check if encoder contains files that are no longer used
// or if we have new files without encoder yet.
void CFileEncoderMap::UpdateEncoders(IDSet *freshEcids)
{
	// Nothing has entered or left either list since the last reconcile, so the encoder
	// map already mirrors them and the whole pass below would end where it started. On a
	// library that is not churning, that is every poll for every connected client.
	//
	// Read the counters BEFORE the snapshots, never after. Read first and the values can
	// only be older than what CopyFileList goes on to see, so a file arriving in between
	// is picked up one cycle late. Read after, and a change that landed between the copy
	// and the read is recorded as already seen and never reconciled at all.
	const uint64 sharedGen = theApp->sharedfiles->GetListGeneration();
	const uint64 downloadGen = theApp->downloadqueue->GetListGeneration();
	if (m_haveListGen && sharedGen == m_lastSharedGen && downloadGen == m_lastDownloadGen) {
		return;
	}

	// Stamp every encoder whose file is still listed with this epoch; the sweep below
	// then takes anything left behind. This used to build a set of the live ECIDs
	// instead, costing a tree insertion per file plus a lookup per encoder in the sweep,
	// on every poll, to find the handful of files that moved.
	const uint64 epoch = ++m_epoch;
	// Downloads
	std::vector<CPartFile *> downloads;
	theApp->downloadqueue->CopyFileList(downloads, true);
	for (uint32 i = downloads.size(); i--;) {
		uint32 id = downloads[i]->ECID();
		iterator it = find(id);
		if (it == end()) {
			CKnownFile_Encoder *enc = new CPartFile_Encoder(downloads[i]);
			enc->SetSeenEpoch(epoch);
			m_pending.emplace_back(id, enc);
			if (freshEcids) {
				freshEcids->insert(id);
			}
		} else {
			it->second->SetSeenEpoch(epoch);
		}
	}
	// Merge before the shares pass, not after both. A partfile appears in both lists.
	// Leaving the new entries unmerged would hide them from find() below and build a
	// second encoder for the same ECID.
	FlushPending();
	// Shares
	std::vector<CKnownFile *> shares;
	theApp->sharedfiles->CopyFileList(shares);
	for (uint32 i = shares.size(); i--;) {
		uint32 id = shares[i]->ECID();
		iterator it = find(id);
		if (it == end()) {
			CKnownFile_Encoder *enc = new CKnownFile_Encoder(shares[i]);
			enc->SetSeenEpoch(epoch);
			enc->SetSharedEpoch(epoch);
			m_pending.emplace_back(id, enc);
			if (freshEcids) {
				freshEcids->insert(id);
			}
		} else {
			it->second->SetSeenEpoch(epoch);
			it->second->SetSharedEpoch(epoch);
		}
	}
	FlushPending();

	// Anything still carrying an older stamp has lost its file. Delete those encoders
	// and close the gaps in one pass, preserving order. Collecting the dead into a set
	// and erasing one at a time made every erase a fresh lookup.
	iterator out = m_entries.begin();
	for (iterator it = m_entries.begin(); it != m_entries.end(); ++it) {
		if (it->second->GetSeenEpoch() != epoch) {
			delete it->second;
			continue;
		}
		// Compare final membership once, after both passes. Clearing then setting the
		// flag would invalidate unchanged shared downloads on every reconciliation.
		it->second->SetShared(it->second->GetSharedEpoch() == epoch);
		if (out != it) {
			*out = *it;
		}
		++out;
	}
	m_entries.erase(out, m_entries.end());

	// Record what this pass reconciled against, so the next one can tell whether
	// anything moved. Set here rather than next to the read above, so an exception
	// part-way through leaves the map looking un-reconciled.
	m_lastSharedGen = sharedGen;
	m_lastDownloadGen = downloadGen;
	m_haveListGen = true;

	// The GET_UPDATE walk relies on this order to feed the removal merge, and getting it
	// wrong loses or invents removals silently. Debug-only, and rejects duplicate ECIDs
	// as well as misordering.
	//
	// adjacent_find rather than is_sorted: is_sorted requires a strict weak ordering,
	// and the `<=` needed to reject equal neighbours is not irreflexive. Hardened
	// standard libraries check exactly that and abort.
	assert(std::adjacent_find(
		       m_entries.begin(), m_entries.end(), [](const value_type &a, const value_type &b) {
			       return a.first >= b.first;
		       }) == m_entries.end());
}

//-------------------- CECServerSocket --------------------

class CECServerSocket : public CECMuleSocket
{
public:
	CECServerSocket(ECNotifier *notifier);
	virtual ~CECServerSocket();

	virtual const CECPacket *OnPacketReceived(const CECPacket *packet, uint32 trueSize);
	virtual void OnLost();

	virtual void WriteDoneAndQueueEmpty();

	void ResetLog() { m_LoggerAccess.Reset(); }

	void CancelNotifications()
	{
		m_notificationDrain.Cancel();
		m_notificationTimer.Cancel();
	}

	// True once this connection advertised EC_TAG_CAN_CHAT -- it speaks the
	// chat session ops and may be sent EC_OP_CHAT_SESSIONS replies.
	bool ChatActive() const { return m_chatActive; }

	// True once this connection advertised EC_TAG_CAN_CHAT_PEER_HASH -- it may be sent
	// or itself target a session by hash, including one with no unique GUI_ID.
	bool ChatPeerHashActive() const { return m_chatPeerHashActive; }

private:
	ECNotifier *m_ec_notifier;

	const CECPacket *Authenticate(const CECPacket *);

	enum
	{
		CONN_INIT,
		CONN_SALT_SENT,
		CONN_ESTABLISHED,
		CONN_FAILED
	} m_conn_state;

	ECSRP::Server m_srp;
	uint8_t m_srpCredential = ECSRP::Password;
	std::string m_srpVerifier;
	// X25519 transport is installed after AUTH_SALT, before sealed SRP evidence.
	// A working channel alone grants no authority to execute commands.
	uint8_t m_aeadCipher;
	std::vector<uint8_t> m_aeadServerNonce;
	std::vector<uint8_t> m_aeadClientNonce;
	std::vector<uint8_t> m_aeadTranscript;

	// The X25519 shared secret, and the only thing the channel key is derived from. Our
	// ephemeral private key is wiped as soon as this exists, and this is wiped once the
	// keys are derived, so a peer that never gets past the password check leaves nothing
	// behind.
	std::vector<uint8_t> m_aeadShared;

	/// Run the key exchange, pick a cipher, and add our half of the salt.
	void NegotiateAEAD(const CECPacket *request, CECPacket *response);
	/// Derive the keys and start sealing from the next packet on.
	void ActivateAEAD();

	CLoggerAccess m_LoggerAccess;
	CFileEncoderMap m_FileEncoder;
	CObjTagMap m_obj_tagmap;

public:
	void ForgetObject(uint32 ecid) { m_obj_tagmap.EraseValueMap(ecid); }

private:
	CECPacket *ProcessRequest2(const CECPacket *request);

	virtual bool IsAuthorized() { return m_conn_state == CONN_ESTABLISHED; }

	// Bound on the WriteDoneAndQueueEmpty -> SendPacket -> OnOutput ->
	// WriteDoneAndQueueEmpty recursion chain that drains the notifier queue. See
	// WriteDoneAndQueueEmpty for the full reasoning.
	CECNotificationTimer m_notificationTimer;
	CECNotificationDrain m_notificationDrain;

	// EC INC_UPDATE skip-unchanged state. `m_lastEcGenSeen*` values are the highest
	// `CKnownFile::s_globalEcGen` already reflected in the client's view *for that
	// particular request path* -- files with a smaller `m_ecGen` did not change since
	// that path's last response and are skipped. Three independent counters because the
	// request paths interleave on different schedules: GET_UPDATE (amulegui),
	// GET_SHARED_FILES and GET_DLOAD_QUEUE (polling clients).
	uint64 m_lastEcGenSeen;
	uint64 m_lastEcGenSeenShared;
	uint64 m_lastEcGenSeenPart;

	// Client opted in to the partial-update protocol at auth time (advertised
	// `EC_TAG_CAN_PARTIAL_UPDATE`). When set, Get_EC_Response_GetUpdate skips unchanged
	// files entirely and emits explicit EC_TAG_FILE_REMOVED markers; the client mirrors
	// this by skipping its bulk deletion loop. When not set, the server emits empty
	// "alive marker" tags for unchanged files so old clients, which infer deletion from
	// absence, keep working.
	bool m_partialUpdateActive;

	// The client takes its first GET_UPDATE in pages and has not had the last one yet.
	bool m_pagingFirstUpdate;

	// Client negotiated `EC_TAG_CAN_PARTIAL_SEARCH`: the multi-search results union may
	// skip results whose exported fields are unchanged and report removals with explicit
	// EC_TAG_FILE_REMOVED tombstones. Separate from m_partialUpdateActive on purpose --
	// reusing that flag would break an older amuleGUI, which advertises it but still
	// deletes any absent result.
	bool m_partialSearchActive;
	// Client opted in to the multi-search protocol at auth time (advertised
	// `EC_TAG_CAN_MULTI_SEARCH`). When set, the EC search handlers allocate a distinct
	// daemon-side search ID per EC_OP_SEARCH_START and address results/progress/stop by
	// it. When not set, the legacy single-search path runs verbatim (0xffffffff sentinel
	// bucket, wipe-on-start, parameterless stop) so old clients keep working.
	bool m_multiSearchActive;
	// Set when the client advertised `EC_TAG_CAN_SEARCH_PROGRESS_UNION`: an
	// EC_OP_SEARCH_PROGRESS carrying no EC_TAG_SEARCH_ID reports every search this
	// connection could hold a tab for, one child each. Only consulted together with
	// m_multiSearchActive -- a single-search client's id-less request keeps meaning "the
	// current search".
	bool m_searchProgressUnionActive;
	// The last search this connection started, which an id-less search request means.
	// Until it starts one, the most recent search any client started stands in: one-shot
	// amulecmd runs `search` and `results` on separate connections.
	uint32 m_currentSearchId;
	uint32 DefaultSearchId() const;
	// Set when the client advertised EC_TAG_CAN_CHAT: it speaks the chat session ops
	// (EC_OP_GET_CHAT_SESSIONS and friends). A client that omits the tag never sees the
	// capability echoed and must never send those opcodes -- an unknown opcode asserts
	// before the EC_OP_FAILED path.
	bool m_chatActive;
	// Same rule as m_chatActive, for EC_TAG_CAN_CHAT_PEER_HASH: a connection that omits
	// it must never be sent, or address, a session with no unique GUI_ID.
	bool m_chatPeerHashActive;
	// File ECIDs sent in the previous response for each EC request path, diffed against
	// the current snapshot to compute the removal list emitted to partial-update-capable
	// clients. Tracked per-path because amulegui uses EC_OP_GET_UPDATE while a polling
	// client can drive two separate INC_UPDATE streams.
	//
	// `m_lastSentFileIds` is held sorted ascending in a vector rather than a std::set:
	// Get_EC_Response_GetUpdate walks the encoder map, which is keyed by ECID, so the
	// current IDs come out already in order and the diff is a linear merge over two
	// contiguous arrays -- where the set cost a tree insertion per file to build and a
	// lookup per file to diff, on every poll.
	//
	// The other two keep the set because their CopyFileList snapshots are not ECID-ordered.
	// Only unfiltered polls update these sets.
	std::vector<uint32> m_lastSentFileIds;
	std::set<uint32> m_lastSentSharedFileIds;
	std::set<uint32> m_lastSentPartFileIds;
	// `EC_OP_SEARCH_RESULTS` at `EC_DETAIL_UPDATE` (the polling path),
	// which addresses one search at a time.
	std::set<uint32> m_lastSentSearchIds;

	// Result ECIDs last sent on the EC_DETAIL_INC_UPDATE union poll (amulegui), so
	// Get_EC_Response_Search_Results_Union can emit EC_TAG_FILE_REMOVED for results that
	// are gone instead of relying on absence. Separate from m_lastSentSearchIds, which
	// belongs to the per-search polling path.
	//
	// Only populated for clients that negotiated EC_TAG_CAN_PARTIAL_UPDATE: a legacy
	// client keeps the bulk "anything missing == deleted" rule, so the union must keep
	// re-sending every result and there is nothing to track.
	std::set<uint32> m_lastSentSearchResultIds;

	// Whether a file has already been sent to the client with full detail now lives as a
	// flag on the encoder itself -- see CKnownFile_Encoder::WasSentOnUpdatePath. It used
	// to be three per-path sets here, each costing a tree lookup per file on every poll
	// to answer a question the encoder was already in a position to answer.
	//
	// Keeping it on the encoder also bounds it. The sets were only ever inserted into, so
	// an ECID whose file went away stayed for the life of the connection. An encoder is
	// destroyed with its file, and a re-created one starts at zero -- exactly the
	// "re-send full detail" state wanted.
	//
	// The GET_SHARED_FILES and GET_DLOAD_QUEUE paths track detail separately, clearing an
	// entry when their respective list reports it removed.
	std::set<uint32> m_sentWithDetailIdsShared;
	std::set<uint32> m_sentWithDetailIdsPart;
};

namespace
{
//! Identifies this daemon process to EC clients (EC_TAG_SESSION_ID). Random
//! rather than a counter or a pid so it cannot repeat across a restart.
uint64 GetEcSessionId()
{
	static const uint64 s_sessionId = GetRandomUint64();
	return s_sessionId;
}
} // namespace

CECServerSocket::CECServerSocket(ECNotifier *notifier)
: CECMuleSocket(true)
, m_conn_state(CONN_INIT)
, m_aeadCipher(ECCrypt::Cipher_None)
, m_lastEcGenSeen(0)
, m_lastEcGenSeenShared(0)
, m_lastEcGenSeenPart(0)
, m_partialUpdateActive(false)
, m_pagingFirstUpdate(false)
, m_partialSearchActive(false)
, m_multiSearchActive(false)
, m_searchProgressUnionActive(false)
, m_currentSearchId(0)
, m_chatActive(false)
, m_chatPeerHashActive(false)
{
	wxASSERT(theApp->ECServerHandler);
	theApp->ECServerHandler->AddSocket(this);
	m_ec_notifier = notifier;
}

CECServerSocket::~CECServerSocket()
{
	wxASSERT(theApp->ECServerHandler);
	theApp->ECServerHandler->RemoveSocket(this);
}

void CECServerSocket::NegotiateAEAD(const CECPacket *request, CECPacket *response)
{
	m_aeadCipher = ECCrypt::Cipher_None;
	m_aeadServerNonce.clear();
	m_aeadClientNonce.clear();
	m_aeadTranscript.clear();
	m_aeadShared.clear();

	const CECTag *offer = request->GetTagByName(EC_TAG_CAN_AEAD);
	const CECTag *clientNonceTag = request->GetTagByName(EC_TAG_AEAD_CLIENT_NONCE);
	const CECTag *clientPubTag = request->GetTagByName(EC_TAG_AEAD_CLIENT_PUBKEY);
	if (offer == nullptr || clientNonceTag == nullptr) {
		// A client that predates this, or one told not to offer it.
		return;
	}
	// GetTagData() asserts on a tag that is not raw bytes, and a peer must not be able to trip
	// that before login. A mistyped offer or nonce is ignored, like a missing one.
	if (!offer->IsCustom() || !clientNonceTag->IsCustom()) {
		AddDebugLogLineN(logEC, "AEAD: offer or nonce has the wrong tag type, ignoring the offer");
		return;
	}
	if (clientNonceTag->GetTagDataLen() != ECCrypt::NONCE_TAG_LEN) {
		AddDebugLogLineN(logEC, "AEAD: client nonce has the wrong size, ignoring the offer");
		return;
	}
	if (clientPubTag == nullptr || !clientPubTag->IsCustom() ||
		clientPubTag->GetTagDataLen() != ECCrypt::X25519_KEY_LEN) {
		// Every encryption-capable client supplies an X25519 public key.
		// A keyless offer is malformed or was altered in transit; refuse the login.
		AddDebugLogLineN(logEC, "AEAD: offer without a usable public key, refusing the login");
		return;
	}

	const uint8_t *offered = (const uint8_t *)offer->GetTagData();
	const uint16_t offeredLen = offer->GetTagDataLen();

	// The client prefers Cipher_ChaCha20_Poly1305, probably because it has no hardware
	// AES. If a third cipher is ever added, update all the logic below and
	// SupportedCiphers() to match.
	if (offeredLen && offered[0] == ECCrypt::Cipher_ChaCha20_Poly1305 &&
		ECCrypt::IsCipherSupported(ECCrypt::Cipher_ChaCha20_Poly1305))
		m_aeadCipher = ECCrypt::Cipher_ChaCha20_Poly1305;
	else {
		// if the client didn't ask for ChaCha20, we will check our own list
		// in preference order, so take our first mutual entry.
		const std::vector<uint8_t> ours = ECCrypt::SupportedCiphers();
		for (size_t i = 0; i < ours.size() && m_aeadCipher == ECCrypt::Cipher_None; ++i) {
			for (uint16_t j = 0; j < offeredLen; ++j) {
				if (offered[j] == ours[i]) {
					m_aeadCipher = ours[i];
					break;
				}
			}
		}
		if (m_aeadCipher == ECCrypt::Cipher_None) {
			AddDebugLogLineN(logEC, "AEAD: no cipher in common with this client");
			return;
		}
	}

	m_aeadServerNonce = ECCrypt::RandomBytes(ECCrypt::NONCE_TAG_LEN);
	if (m_aeadServerNonce.empty()) {
		// Without usable randomness, stay in clear rather than derive a key
		// from a predictable salt.
		m_aeadCipher = ECCrypt::Cipher_None;
		AddDebugLogLineN(logEC, "AEAD: no randomness available, refusing authentication");
		return;
	}

	// Our ephemeral half. Generated per connection and never stored: that is what makes
	// a recording of this session unreadable later, even to someone who by then holds
	// the EC password.
	std::vector<uint8_t> ephPriv;
	std::vector<uint8_t> ephPub;
	if (!ECCrypt::GenerateX25519KeyPair(ephPriv, ephPub)) {
		m_aeadCipher = ECCrypt::Cipher_None;
		m_aeadServerNonce.clear();
		AddDebugLogLineN(logEC, "AEAD: cannot generate a key pair, refusing authentication");
		return;
	}

	const uint8_t *clientPubData = (const uint8_t *)clientPubTag->GetTagData();
	const std::vector<uint8_t> clientPub(clientPubData, clientPubData + clientPubTag->GetTagDataLen());

	const bool agreed = ECCrypt::X25519Agree(ephPriv, clientPub, m_aeadShared);
	// Done with the private half; wipe it here rather than letting it live in
	// this socket for the rest of the handshake.
	ECCrypt::SecureWipe(ephPriv);
	if (!agreed) {
		m_aeadCipher = ECCrypt::Cipher_None;
		m_aeadServerNonce.clear();
		m_aeadShared.clear();
		AddDebugLogLineN(logEC, "AEAD: bad client public key, refusing authentication");
		return;
	}

	const uint8_t *clientNonceData = (const uint8_t *)clientNonceTag->GetTagData();
	m_aeadClientNonce.assign(clientNonceData, clientNonceData + clientNonceTag->GetTagDataLen());

	// Transcript: the offered ciphers, the chosen one, both nonces and both public keys,
	// taken exactly as they reached us. If any of them was edited in flight our derivation
	// differs from the client's and the first sealed packet fails, instead of dropping to
	// whatever the attacker preferred. The capability tags are not bound.
	const std::vector<uint8_t> offeredVec(offered, offered + offeredLen);
	m_aeadTranscript = ECCrypt::BuildTranscript(
		offeredVec, m_aeadCipher, m_aeadClientNonce, m_aeadServerNonce, clientPub, ephPub);

	response->AddTag(CECTag(EC_TAG_AEAD_CIPHER, m_aeadCipher));
	response->AddTag(
		CECTag(EC_TAG_AEAD_SERVER_NONCE, m_aeadServerNonce.size(), m_aeadServerNonce.data()));
	response->AddTag(CECTag(EC_TAG_AEAD_SERVER_PUBKEY, ephPub.size(), ephPub.data()));
}

void CECServerSocket::ActivateAEAD()
{
	if (m_aeadCipher == ECCrypt::Cipher_None || m_aeadShared.empty()) {
		return;
	}
	// Keyed from the ephemeral exchange and nothing else. It used to be keyed from
	// whichever credential this connection authenticated with, which made a session
	// recorded today readable by anyone who learns the password tomorrow. The credential
	// still has to be proved, but it no longer opens the channel.
	if (!SetupAEAD(m_aeadCipher,
		    m_aeadShared,
		    m_aeadServerNonce,
		    m_aeadClientNonce,
		    m_aeadTranscript,
		    true)) {
		ECCrypt::SecureWipe(m_aeadShared);
		AddDebugLogLineN(logEC, "AEAD: key derivation failed, refusing authentication");
		return;
	}
	// The shared secret has done its job; nothing later needs it, and keeping
	// it would put back exactly the long-lived value this change removes.
	ECCrypt::SecureWipe(m_aeadShared);
	// Send AUTH_SALT in clear, then require sealed M1 and seal all replies.
	EnableAEADAfterNextWrite();
	AddDebugLogLineN(logEC,
		CFormat("AEAD: %s with %s and X25519") % GetPeer() % ECCrypt::CipherName(m_aeadCipher));
}

const CECPacket *CECServerSocket::OnPacketReceived(const CECPacket *packet, uint32 trueSize)
{
	packet->DebugPrint(true, trueSize);

	const CECPacket *reply = nullptr;
	if (IsDestroying()) {
		return nullptr;
	}

	if (m_conn_state == CONN_FAILED) {
		// Client didn't close the socket when authentication failed.
		AddLogLineN(_("Client sent packet after authentication failed."));
		// A local close raises no lost event, and OnLost is what destroys the socket.
		CloseAndDispatchLost();
		return nullptr;
	}

	if (m_conn_state != CONN_ESTABLISHED) {
		// Called twice: once to send the salt, once to verify the password.
		reply = Authenticate(packet);
	} else {
		if (IsCryptReady() && !WasLastPacketEncrypted()) {
			// The session negotiated encryption, so every packet past the handshake
			// must arrive sealed. A cleartext packet here is an injection attempt: our
			// sealed replies stay confidential, but executing an unauthenticated
			// cleartext command with this session's authority is not. The one
			// legitimate clear packet, a terminal AUTH_FAIL, only arrives before
			// CONN_ESTABLISHED.
			AddDebugLogLineN(logEC, "EC: cleartext packet on an encrypted session, dropping");
			CloseAndDispatchLost();
			return nullptr;
		}
		reply = ProcessRequest2(packet);
	}
	return reply;
}

void CECServerSocket::OnLost()
{
	m_conn_state = CONN_FAILED;
	CancelNotifications();
	AddLogLineN(_("External connection closed."));
	theApp->ECServerHandler->m_ec_notifier->Remove_EC_Client(this);
	DestroySocket();
}

void CECServerSocket::WriteDoneAndQueueEmpty()
{
	if (!HaveNotificationSupport() || m_conn_state != CONN_ESTABLISHED) {
		// printf("[EC] %p: WriteDoneAndQueueEmpty but notification disabled\n", this);
		return;
	}

	// CECSocket::OnOutput drains the per-socket output queue, then calls
	// WriteDoneAndQueueEmpty to pull the next notification packet. The chain runs
	// synchronously on the main thread:
	//
	//   WriteDoneAndQueueEmpty -> SendPacket -> WritePacket + OnOutput
	//     -> OnOutput drains queue -> WriteDoneAndQueueEmpty -> ...
	//
	// On a busy amuled the ECNotifier always has the next packet ready, so the recursion
	// never bottoms out: the main thread stays inside this chain and never yields back
	// to the wx event loop, starving every other event -- including the LibSocketLost a
	// half-closed EC peer needs to be torn down. With the peer in kernel CLOSE-WAIT,
	// writes silently succeed against the dead buffer and amuled spins indefinitely.
	//
	// Bound synchronous recursion and arm one main-thread continuation timer at the cap.
	// Do not rely on another OnSend after an accepted write: transports may notify only
	// after a refusal. The timer keeps push updates draining without a notifier event or request.
	// If output is blocked, leave it to OnSend to drain the queue before pulling updates.
	m_notificationDrain.Run(
		[this]() {
			// Close()/Destroy() may precede deletion, including during core shutdown.
			// Recheck before touching the notifier, which can already have been freed.
			if (!theApp->IsRunning() || IsDestroying() || !IsSocketConnected() ||
				SocketRealError() || DataPending() || !HaveNotificationSupport() ||
				m_conn_state != CONN_ESTABLISHED) {
				return;
			}
			// GetNextPacket transfers ownership; SendPacket only serialises the packet.
			CSmartPtr<CECPacket> packet(m_ec_notifier->GetNextPacket(this));
			if (packet) {
				SendPacket(packet.get());
			}
		},
		[this](auto continuation) {
			if (!m_notificationTimer.Schedule(std::move(continuation))) {
				OnLost();
			}
		});
}

//-------------------- ExternalConn --------------------

ExternalConn::ExternalConn(amuleIPV4Address addr, wxString *msg)
// Defaults are ten failures a minute, then five minutes out -- deliberately looser
// than amuleapi's five, because an EC client retries on its own: amulegui reconnects
// on a dropped link, so a saved password that has gone stale burns attempts with no
// human in the loop. Ten still bounds the number of admitted challenges. Read once at
// construction, so changing them takes a restart.
: m_authRateLimiter(CRateLimiter::Config{ thePrefs::ECAuthFailureWindowSeconds(),
	  thePrefs::ECAuthFailureThreshold(),
	  thePrefs::ECAuthLockoutSeconds() })
{
	wxString msgLocal;
	m_ECServer = NULL;
	// Are we allowed to accept External Connections?
	if (thePrefs::AcceptExternalConnections()) {
		// We must have a valid password, otherwise we will not allow EC connections
		if (thePrefs::ECPasswordVerifier().IsEmpty()) {
			*msg += "External connections disabled due to empty password!\n";
			AddLogErrorC(_("External connections disabled due to empty password!"));
			return;
		}

		try {
			ECSRP::Verifier::Decode(std::string(thePrefs::ECPasswordVerifier().utf8_str()));
		} catch (const std::exception &) {
			*msg += "External connections disabled due to invalid ECPasswordVerifier!\n";
			AddLogErrorC(_("External connections disabled due to invalid ECPasswordVerifier!"));
			return;
		}
		try {
			theApp->GetEcTokenVerifier();
		} catch (const std::exception &) {
			const wxString error =
				_("External connections disabled: could not prepare the EC token verifier.");
			*msg += error + "\n";
			AddLogErrorC(error);
			return;
		}
		// Create the socket
		m_ECServer = new CExternalConnListener(addr, MULE_SOCKET_REUSEADDR, this);
		m_ECServer->Notify(true);

		int port = addr.Service();
		wxString ip = addr.IPAddress();
		if (m_ECServer->IsOk()) {
			m_listenIp = ip;
			m_listenPort = static_cast<uint16>(port);
			msgLocal = CFormat("*** TCP socket (ECServer) listening on %s:%d") % ip % port;
			*msg += msgLocal + "\n";
			AddLogLineN(msgLocal);
			// amuled never creates the file, so this line is how a headless user learns of it.
			if (theApp->glob_prefs->allowed_remote_dir_roots.empty()) {
				AddLogLineN(CFormat(_("Remote clients cannot change folders: no folder is "
						      "listed in %s")) %
					    thePrefs::GetAllowedRemoteDirsFile());
			}
		} else {
			msgLocal = CFormat("Could not listen for external connections at %s:%d!") % ip % port;
			*msg += msgLocal + "\n";
			AddLogLineN(msgLocal);
		}
	} else {
		*msg += "External connections disabled in config file\n";
		AddLogLineN(_("External connections disabled in config file"));
	}
	m_ec_notifier = new ECNotifier();
}

bool ExternalConn::GetListenEndpoint(wxString &ip, uint16 &port) const
{
	if (m_listenIp.IsEmpty()) {
		return false;
	}
	ip = m_listenIp;
	port = m_listenPort;
	return true;
}

ExternalConn::~ExternalConn()
{
	KillAllSockets();
	delete m_ECServer;
	delete m_ec_notifier;
}

void ExternalConn::ForgetObject(uint32 ecid)
{
	for (CECServerSocket *s : socket_list) {
		s->ForgetObject(ecid);
	}
}

void ExternalConn::AddSocket(CECServerSocket *s)
{
	wxASSERT(s);
	socket_list.insert(s);
}

void ExternalConn::RemoveSocket(CECServerSocket *s)
{
	wxASSERT(s);
	socket_list.erase(s);
}

void ExternalConn::CancelNotificationDrains()
{
	for (auto *socket : socket_list) {
		socket->CancelNotifications();
	}
}

void ExternalConn::KillAllSockets()
{
	AddDebugLogLineN(logGeneral,
		CFormat("ExternalConn::KillAllSockets(): %d sockets to destroy.") % socket_list.size());
	SocketSet::iterator it = socket_list.begin();
	while (it != socket_list.end()) {
		CECServerSocket *s = *(it++);
		s->CancelNotifications();
		s->Close();
		s->Destroy();
	}
	socket_list.clear();
}

void ExternalConn::ResetAllLogs()
{
	SocketSet::iterator it = socket_list.begin();
	while (it != socket_list.end()) {
		CECServerSocket *s = *(it++);
		s->ResetLog();
	}
}

CExternalConnListener::CExternalConnListener(const amuleIPV4Address &adr, int flags, ExternalConn *conn)
: CLibSocketServer(adr, flags, thePrefs::GetECNetworkInterface())
, m_conn(conn)
{
}

void CExternalConnListener::OnAccept()
{
	CECServerSocket *sock = new CECServerSocket(m_conn->m_ec_notifier);
	// Accept a new connection if one is pending, else exit. Accept(FALSE) is the
	// non-blocking form, although if we got here there should ALWAYS be one pending.
	if (AcceptWith(*sock, false)) {
		// Apply the EC socket options on the freshly-accepted server-side socket,
		// symmetrically with what the client just enabled: keepalive, so amuled detects
		// a half-open EC client instead of sitting on the dead connection for the ~2h TCP
		// retransmit timeout while holding the CECServerSocket and its notifier
		// reference; and TCP_NODELAY, which only removes the ~40 ms Nagle stall if it is
		// set on this end too.
		sock->ApplyEcSocketOptions();
		AddLogLineN(_("New external connection accepted"));
	} else {
		delete sock;
		AddLogLineN(_("ERROR: couldn't accept a new external connection"));
	}
}

static CECPacket *AuthFailure(EC_AUTH_FAIL_REASON reason, const wxString &message)
{
	auto *failure = new CECPacket(EC_OP_AUTH_FAIL);
	failure->AddTag(CECTag(EC_TAG_STRING, message));
	failure->AddTag(CECTag(EC_TAG_AUTH_FAIL_REASON, static_cast<uint8>(reason)));
	return failure;
}

static bool IsProofWellFormed(const CECPacket &request)
{
	try {
		ECSRP::Field(request, EC_TAG_SRP_M1, 32);
		return true;
	} catch (const std::exception &) {
		return false;
	}
}

// Authentication
const CECPacket *CECServerSocket::Authenticate(const CECPacket *request)
{
	CECPacket *response;

	// Password must be specified if we are to allow remote connections
	if (thePrefs::ECPasswordVerifier().IsEmpty()) {
		const wxString error =
			wxTRANSLATE("External connection refused due to empty password in preferences!");
		AddLogWarningC(wxGetTranslation(error));

		m_conn_state = CONN_FAILED;
		m_srp.Reset();
		return AuthFailure(EC_AUTH_FAIL_NO_PASSWORD, error);
	}

	if ((m_conn_state == CONN_INIT) && (request->GetOpCode() == EC_OP_AUTH_REQ)) {
		const std::string peerIp(wxString(GetIP()).ToStdString());
		const auto throttle = theApp->ECServerHandler->AuthRateLimiter().Check(peerIp);
		if (throttle.locked_out) {
			m_conn_state = CONN_FAILED;
			const wxString error = CFormat(wxGetTranslation(wxTRANSLATE(
						       "Too many failed connection attempts; try again "
						       "in %d seconds."))) %
					       (int)throttle.retry_after_seconds;
			AddLogLineN(error + " " + GetPeer());
			auto *failure = AuthFailure(EC_AUTH_FAIL_RATE_LIMITED, error);
			failure->AddTag(CECTag(
				EC_TAG_AUTH_RETRY_AFTER, static_cast<uint32>(throttle.retry_after_seconds)));
			return failure;
		}
		// cppcheck-suppress unreadVariable
		const CECTag *clientName = request->GetTagByName(EC_TAG_CLIENT_NAME);
		// cppcheck-suppress unreadVariable
		const CECTag *clientVersion = request->GetTagByName(EC_TAG_CLIENT_VERSION);

		AddLogLineN(CFormat(_("Connecting client: %s %s")) %
			    (clientName && clientName->IsString() ? clientName->GetStringData()
								  : wxString(_("Unknown"))) %
			    (clientVersion && clientVersion->IsString() ? clientVersion->GetStringData()
									: wxString(_("Unknown version"))));
		if (!request->GetTagByName(EC_TAG_SRP_A)) {
			m_conn_state = CONN_FAILED;
			return AuthFailure(EC_AUTH_FAIL_CLIENT_TOO_OLD,
				wxTRANSLATE("An EC client of version 3.3.0 or later is required."));
		}
		const CECTag *protocol = request->GetTagByName(EC_TAG_PROTOCOL_VERSION);
#ifdef EC_VERSION_ID
		// For snapshot builds, both client and server must use GITDATE, and they must be the same
		CMD4Hash vhash;
		if (!vhash.Decode(EC_VERSION_ID)) {
			response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
				"Fatal error, version hash is not a valid MD4-hash.");
		} else if (!request->GetTagByName(EC_TAG_VERSION_ID) ||
			   request->GetTagByNameSafe(EC_TAG_VERSION_ID)->GetMD4Data() != vhash) {
			response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
				wxTRANSLATE("Incorrect EC version ID, there might be binary incompatibility. "
					    "Use core and remote from same snapshot."));
#else
		// For release versions, we don't want to allow connections from any arbitrary snapshot
		// client.
		if (request->GetTagByName(EC_TAG_VERSION_ID)) {
			response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
				wxTRANSLATE("You cannot connect to a release version from an arbitrary "
					    "development snapshot! *sigh* possible crash prevented"));
#endif
		} else if (protocol != nullptr && protocol->IsInt()) {
			uint16 proto_version = protocol->GetInt();
			if (proto_version == EC_CURRENT_PROTOCOL_VERSION) {
				response = new CECPacket(EC_OP_AUTH_SALT);
				m_conn_state = CONN_SALT_SENT;
				// Transport encryption. Pick the first cipher we can do from the
				// client's list -- its order is its preference -- and answer with our
				// half of the derivation salt. Install the keys before the sealed SRP proof.
				try {
					const auto *offer = request->GetTagByName(EC_TAG_CAN_AEAD);
					if (!offer || offer->GetTagDataLen() == 0 ||
						offer->GetTagDataLen() > 2)
						throw std::invalid_argument("Invalid cipher offer");
					ECSRP::Field(*request, EC_TAG_CAN_AEAD, offer->GetTagDataLen());
					ECSRP::Field(*request, EC_TAG_AEAD_CLIENT_NONCE, 32);
					ECSRP::Field(*request, EC_TAG_AEAD_CLIENT_PUBKEY, 32);
					// Reserve only compatible handshakes before expensive work;
					// abandoned challenges still count toward the lockout.
					theApp->ECServerHandler->AuthRateLimiter().NoteFailure(peerIp);
					NegotiateAEAD(request, response);
					const auto A = ECSRP::Field(*request, EC_TAG_SRP_A, ECSRP::WIDTH);
					const auto credential =
						ECSRP::Field(*request, EC_TAG_SRP_CREDENTIAL, 1).at(0);
					if (m_aeadCipher == ECCrypt::Cipher_None)
						throw std::invalid_argument("Encryption required");
					if (credential > ECSRP::ApiToken)
						throw std::invalid_argument("Unknown SRP credential");
					const auto verifier =
						credential == ECSRP::ApiToken
							? theApp->GetEcTokenVerifier()
							: ECSRP::Verifier::Decode(std::string(
								  thePrefs::ECPasswordVerifier().utf8_str()));
					const auto B = m_srp.Start(verifier, credential, A, m_aeadTranscript);
					m_srpCredential = credential;
					m_srpVerifier = verifier.Encode();
					const auto &profile = ECSRP::PROFILE_BYTES;
					response->AddTag(CECTag(EC_TAG_SRP_B, B.size(), B.data()));
					response->AddTag(CECTag(
						EC_TAG_SRP_SALT, verifier.salt.size(), verifier.salt.data()));
					response->AddTag(
						CECTag(EC_TAG_SRP_PROFILE, profile.size(), profile.data()));
					ActivateAEAD();
					if (!IsCryptReady())
						throw std::runtime_error("Encryption setup failed");
				} catch (const std::exception &) {
					delete response;
					response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
						wxTRANSLATE("Invalid SRP handshake or EC verifier."));
					m_conn_state = CONN_FAILED;
					m_srp.Reset();
				}

				// So far ok, check capabilities of client
				if (request->GetTagByName(EC_TAG_CAN_ZLIB)) {
					m_my_flags |= EC_FLAG_ZLIB;
				}
				// Honour the client's prefer-no-ZLIB hint: the client believes transit
				// between us is fast (loopback / LAN) and per-packet deflate is wasted
				// CPU. The decision lives on the client because only the client knows
				// the IP it dialed; the server's peer-IP view would misclassify a
				// WireGuard tunnel endpoint as "local". CECSocket::WritePacket honours
				// `m_isLocalPeer` per packet, falling back to ZLIB above
				// kLocalPeerZlibBypassMax so large responses stay inside the receiver's
				// 256 MB ReadHeader gate.
				if (request->GetTagByName(EC_TAG_PREFER_NO_ZLIB)) {
					SetLocalPeer(true);
					AddDebugLogLineN(logEC,
						CFormat("EC peer %s asked to skip ZLIB (loopback/LAN hint) - "
							"bypassing for small/medium packets") %
							GetPeer());
				}
				if (request->GetTagByName(EC_TAG_CAN_UTF8_NUMBERS)) {
					m_my_flags |= EC_FLAG_UTF8_NUMBERS;
				}
				if (request->GetTagByName(EC_TAG_CAN_LARGE_TAG_COUNT)) {
					// Client can decode the sentinel-extended children-count format
					// in CECTag::WriteChildren. Old clients omit this tag and the
					// wire format stays capped at uint16.
					m_my_flags |= EC_FLAG_LARGE_TAG_COUNT;
				}
				if (request->GetTagByName(EC_TAG_CAN_PARTIAL_UPDATE)) {
					// Client understands the partial-update protocol:
					// Get_EC_Response_GetUpdate may omit unchanged files and emit
					// explicit EC_TAG_FILE_REMOVED markers instead of relying on
					// absence. Old clients omit this tag and keep the
					// alive-marker path.
					m_partialUpdateActive = true;
					m_pagingFirstUpdate =
						request->GetTagByName(EC_TAG_CAN_PAGED_UPDATE) != nullptr;
				}
				if (request->GetTagByName(EC_TAG_CAN_PARTIAL_SEARCH)) {
					// Client applies the same rule to search results. Old clients
					// omit this tag and the union keeps re-sending every result of
					// every open search on every poll.
					m_partialSearchActive = true;
				}
				if (request->GetTagByName(EC_TAG_CAN_MULTI_SEARCH)) {
					// Client understands the multi-search protocol: EC searches are
					// addressed by a daemon-allocated EC_TAG_SEARCH_ID instead of
					// the single 0xffffffff sentinel, so several can run at once.
					// Old clients omit this tag and keep the sentinel path.
					m_multiSearchActive = true;
				}
				if (request->GetTagByName(EC_TAG_CAN_SEARCH_PROGRESS_UNION)) {
					// Client reads an id-less EC_OP_SEARCH_PROGRESS as "every open
					// search", each reported as a child tag, so it polls once
					// instead of once per search. Only honoured with multi-search.
					// amulecmd leaves it out, so its id-less request still means
					// the current search.
					m_searchProgressUnionActive = true;
				}
				if (request->GetTagByName(EC_TAG_CAN_CHAT_SESSIONS)) {
					// Client speaks the chat session ops. Its own tag, NOT
					// EC_TAG_CAN_CHAT: that one is echoed by daemons which predate
					// these opcodes, so a client gating on it would send
					// EC_OP_GET_CHAT_SESSIONS to a core that asserts on it.
					m_chatActive = true;
				}
				if (request->GetTagByName(EC_TAG_CAN_CHAT_PEER_HASH)) {
					// Client sends/reads EC_TAG_CHAT_PEER_HASH and may be listed a
					// session with no unique GUI_ID. Its own tag: a client that
					// predates it would merge two such sessions under one legacy id.
					m_chatPeerHashActive = true;
				}
				m_haveNotificationSupport = request->GetTagByName(EC_TAG_CAN_NOTIFY) != NULL;
				AddDebugLogLineN(logEC,
					CFormat("Client capabilities: ZLIB: %s  UTF8 numbers: %s  Push "
						"notification: %s  Large tag count: %s  Partial update: %s") %
						((m_my_flags & EC_FLAG_ZLIB) ? "yes" : "no") %
						((m_my_flags & EC_FLAG_UTF8_NUMBERS) ? "yes" : "no") %
						(m_haveNotificationSupport ? "yes" : "no") %
						((m_my_flags & EC_FLAG_LARGE_TAG_COUNT) ? "yes" : "no") %
						(m_partialUpdateActive ? "yes" : "no"));
			} else {
				response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
					wxString(wxTRANSLATE("Invalid protocol version.")) +
						wxString(CFormat("( %#.4x != %#.4x )") % proto_version %
							 (uint16_t)EC_CURRENT_PROTOCOL_VERSION));
			}
		} else {
			response = AuthFailure(
				EC_AUTH_FAIL_INCOMPATIBLE, wxTRANSLATE("Missing protocol version tag."));
		}
	} else if ((m_conn_state == CONN_SALT_SENT) && (request->GetOpCode() == EC_OP_AUTH_PASSWD)) {
		const CECTag *passwd = request->GetTagByName(EC_TAG_SRP_M1);

		// AUTH_REQ already checked the limit and reserved this attempt. Let its
		// proof finish even when that reservation reached the threshold; otherwise
		// the last allowed attempt fails before verification (every login at 1).
		// Further challenges remain blocked, including abandoned handshakes.
		const std::string peerIp(wxString(GetIP()).ToStdString());
		ECSRP::Bytes serverConfirm;
		try {
			// A password change or child-token revocation invalidates even a
			// handshake that received its challenge before the change.
			const std::string current =
				m_srpCredential == ECSRP::ApiToken
					? theApp->GetEcTokenVerifier().Encode()
					: ECSRP::Verifier::Decode(
						  std::string(thePrefs::ECPasswordVerifier().utf8_str()))
						  .Encode();
			if (WasLastPacketEncrypted() && current == m_srpVerifier)
				serverConfirm = m_srp.Verify(ECSRP::Field(*request, EC_TAG_SRP_M1, 32));
		} catch (const std::exception &) {
			m_srp.Reset();
		}
		if (!serverConfirm.empty()) {
			// Clear the bucket: a legitimate user who mistyped a few times must not carry
			// that streak into their next connection.
			theApp->ECServerHandler->AuthRateLimiter().NoteSuccess(peerIp);
			response = new CECPacket(EC_OP_AUTH_OK);
			// Short form rather than bare VERSION: on a development build VERSION is the
			// literal "GIT", so every snapshot would identify itself identically. No
			// change on a tagged release, where GITDATE is undefined.
			response->AddTag(CECTag(EC_TAG_SERVER_VERSION, GetShortMuleVersion()));
			// Our half of the proof. Travels inside the now-sealed AUTH_OK, so the client
			// learns both that we hold the credential and that we hold the key, from one
			// packet.
			response->AddTag(CECTag(EC_TAG_SRP_M2, serverConfirm.size(), serverConfirm.data()));
			// Echo the negotiated large-tag-count capability so the client mirrors
			// EC_FLAG_LARGE_TAG_COUNT into its own m_my_flags. Without the echo it would
			// never set the flag in its outgoing per-packet headers.
			if (m_my_flags & EC_FLAG_LARGE_TAG_COUNT) {
				response->AddTag(CECEmptyTag(EC_TAG_CAN_LARGE_TAG_COUNT));
			}
			// Identifies this daemon *process*. ECIDs come from a counter that restarts
			// with the process, so after a daemon restart the same numbers are handed out
			// again in whatever order files load this time -- and a client that kept its
			// objects across the reconnect would pair them up by number and quietly
			// describe one file with another's data. A client that sees a different value
			// here starts over. Old clients ignore the tag; new clients against an old
			// daemon start over every reconnect, which is correct if wasteful.
			response->AddTag(CECTag(EC_TAG_SESSION_ID, GetEcSessionId()));
			if (m_partialUpdateActive) {
				// Confirm partial-update mode so the client switches off its bulk
				// "missing == deleted" fallback and expects explicit
				// `EC_TAG_FILE_REMOVED` markers.
				response->AddTag(CECEmptyTag(EC_TAG_CAN_PARTIAL_UPDATE));
			}
			if (m_partialSearchActive) {
				// Confirm the search half too. The client must not stop deleting on
				// absence until it knows the daemon actually skips unchanged results:
				// against an older daemon absence still means the result is gone.
				response->AddTag(CECEmptyTag(EC_TAG_CAN_PARTIAL_SEARCH));
			}
			// Unconditional: this daemon answers EC_OP_GET_CLIENT_HISTORY, and a client
			// that does not see the echo must not send the request -- against a daemon
			// that predates it the unknown opcode asserts.
			response->AddTag(CECEmptyTag(EC_TAG_CAN_CLIENT_HISTORY));
			response->AddTag(CECEmptyTag(EC_TAG_CAN_DELETE_COMPLETE));
			if (m_chatActive) {
				// Confirm the chat session ops so the client starts
				// polling EC_OP_GET_CHAT_SESSIONS.
				response->AddTag(CECEmptyTag(EC_TAG_CAN_CHAT_SESSIONS));
				if (m_chatPeerHashActive) {
					// Confirm hash addressing, so this connection may be sent
					// or itself target a session with no unique GUI_ID.
					response->AddTag(CECEmptyTag(EC_TAG_CAN_CHAT_PEER_HASH));
				}
			}
			if (m_multiSearchActive) {
				// Confirm multi-search mode so the client addresses searches by
				// `EC_TAG_SEARCH_ID` rather than the legacy single-search
				// sentinel.
				response->AddTag(CECEmptyTag(EC_TAG_CAN_MULTI_SEARCH));
				if (m_searchProgressUnionActive) {
					// Confirm the union form of EC_OP_SEARCH_PROGRESS: the client
					// then sends one id-less request per poll instead of one per
					// open tab. Nested inside the multi-search echo on purpose:
					// the union addresses its children by search ID, which only
					// exists in that mode.
					response->AddTag(CECEmptyTag(EC_TAG_CAN_SEARCH_PROGRESS_UNION));
				}
			}
			// Confirm we serve EC_OP_GET/SET_SHARED_DIRS, so a remote GUI can present an
			// editable shared-folders panel instead of one whose edits it could never
			// deliver. Unconditional: the ops need no per-connection state.
			response->AddTag(CECEmptyTag(EC_TAG_CAN_SHAREDDIRS_CONFIG));
			// Confirm we serve EC_OP_SEARCH_LIST, so a remote GUI can enumerate searches
			// it did not start itself. Unconditional, for the same reason. A client that
			// gets no echo must not send the opcode at all -- it would land in
			// ProcessRequest2's unknown-opcode branch and assert.
			response->AddTag(CECEmptyTag(EC_TAG_CAN_SEARCH_LIST));
			response->AddTag(CECEmptyTag(EC_TAG_CAN_KAD_LOOKUPS));
			response->AddTag(CECEmptyTag(EC_TAG_CAN_SEARCH_ALL));
			response->AddTag(CECEmptyTag(EC_TAG_CAN_SEARCH_METADATA));
			// Unconditional, and load-bearing like the echoes above: a client that does not
			// see it must not send EC_OP_CLIENT_BAN, which an older daemon asserts on.
			response->AddTag(CECEmptyTag(EC_TAG_CAN_CLIENT_BAN));
		} else if (passwd && !IsProofWellFormed(*request)) {
			// A client bug: asking for the password again would not help.
			response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
				wxTRANSLATE("Invalid SRP handshake or EC verifier."));
		} else {
			wxString err;
			if (passwd) {
				err = wxTRANSLATE("Authentication failed: wrong password.");
			} else {
				err = wxTRANSLATE("Authentication failed: missing password.");
			}

			response = AuthFailure(EC_AUTH_FAIL_REJECTED, err);
			AddLogLineN(wxGetTranslation(err));
		}
	} else {
		response = AuthFailure(EC_AUTH_FAIL_INCOMPATIBLE,
			wxTRANSLATE("Invalid request, please authenticate first."));
	}

	if (response->GetOpCode() == EC_OP_AUTH_OK) {
		m_conn_state = CONN_ESTABLISHED;
		AddLogLineN(_("Access granted."));
		// Establish notification handler if client supports it
		if (HaveNotificationSupport()) {
			theApp->ECServerHandler->m_ec_notifier->Add_EC_Client(this);
		}
	} else if (response->GetOpCode() == EC_OP_AUTH_FAIL) {
		// Log message sent to client
		const CECTag *message = response->GetTagByName(EC_TAG_STRING);
		if (message && message->IsString()) {
			AddLogLineN(CFormat(_("Sent error message \"%s\" to client.")) %
				    wxGetTranslation(message->GetStringData()));
		}
		// Access denied!
		AddLogLineN(
			CFormat(_("Unauthorized access attempt from %s. Connection closed.")) % GetPeer());
		m_conn_state = CONN_FAILED;
		m_srp.Reset();
		ECCrypt::SecureWipe(m_aeadShared);
	}

	return response;
}

// Make a Logger tag (if there are any logging messages) and add it to the response.
// Max log lines packed into a single EC stats response, kept bounded so a large
// first-sync backlog drains in a handful of polls without any one poll hauling
// multiple MB: the log rides on the same response as the live stats, and the client
// renders each poll's batch in one go. The wire format imposes no such limit.
static const int EC_LOG_LINES_PER_MESSAGE = 5000;

static void AddLoggerTag(CECPacket *response, CLoggerAccess &LoggerAccess)
{
	if (LoggerAccess.HasString()) {
		CECEmptyTag tag(EC_TAG_STATS_LOGGER_MESSAGE);
		// Tag structure is fix: tag carries nothing, inside are the strings.
		int entries = 0;
		wxString line;
		while (entries < EC_LOG_LINES_PER_MESSAGE && LoggerAccess.GetString(line)) {
			tag.AddTag(CECTag(EC_TAG_STRING, line));
			entries++;
		}
		response->AddTag(tag);
		// printf("send Log tag %d %d\n", FirstEntry, entries);
	}
}

static CECEmptyTag MakeKadBuddyTag()
{
	const CClientList &clients = *theApp->clientlist;
	const Kademlia::CBuddyStats::Serving &serving = clients.GetBuddyStats().serving;
	const Kademlia::CBuddyStats::Own &own = clients.GetBuddyStats().own;
	CECEmptyTag tag(EC_TAG_KAD_BUDDY);
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_PENDING, clients.GetPendingBuddyCount()));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REQUESTS, serving.requestsReceived));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_OFFERED, serving.requestsOffered));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REFUSED_FIREWALLED, serving.requestsRefusedFirewalled));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REFUSED_FULL, serving.requestsRefusedFull));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REFUSED_CONFLICT, serving.requestsRefusedConflict));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_RATE_LIMITED, serving.requestsRateLimited));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_OFFERS_EXPIRED, serving.offersExpired));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_OFFERS_SUPERSEDED, serving.offersSuperseded));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_OFFERS_DUPLICATE, serving.offersDuplicate));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_OFFERS_EVICTED, serving.offersEvicted));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REFUSED_SAME_IP, serving.requestsRefusedSameIP));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REQUESTS_NATT, serving.requestsNatT));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_STARTED, serving.started));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_RELEASED_EXTRA, serving.releasedExtra));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_ENDED, serving.ended));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_TIMED_OUT, serving.timedOut));
	tag.AddTag(CECTag(
		EC_TAG_KAD_BUDDY_SERVING_SECONDS, (serving.endedMs + clients.GetServedLinkedMs()) / 1000));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS, serving.relays.callbacks));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_CALLBACK_BYTES, serving.relays.callbackBytes));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_NO_BUDDY, serving.relays.callbacksNoBuddy));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_MISMATCHED, serving.relays.callbacksMismatched));
	tag.AddTag(
		CECTag(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_RATE_LIMITED, serving.relays.callbacksRateLimited));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REASKS, serving.relays.reasks));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REASK_BYTES, serving.relays.reaskBytes));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REASKS_NO_BUDDY, serving.relays.reasksNoBuddy));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REASKS_MISMATCHED, serving.relays.reasksMismatched));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REASKS_MALFORMED, serving.relays.reasksMalformed));
	tag.AddTag(
		CECTag(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_OVER_BUDGET, serving.relays.callbacksOverBudget));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_REASKS_OVER_BUDGET, serving.relays.reasksOverBudget));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_SERVING_RELAY_BYTES_PEAK, serving.peakRelayBytesPerMinute));
	tag.AddTag(CECTag(
		EC_TAG_KAD_BUDDY_SERVING_CALLBACK_REQUESTS_PEAK, serving.callbackRequestsPerClient.Peak()));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_SEARCHES, own.searches));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_SEARCHES_HELD, own.searchesHeld));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTS, own.requestsSent));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTS_SKIPPED, own.requestsSkipped));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_OFFERS, own.offersReceived));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_CONNECT_ATTEMPTS, own.connectAttempts));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_CONNECT_FAILURES, own.connectFailures));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_CONNECTED, own.connected));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_ENDED, own.ended));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_TIMED_OUT, own.timedOut));
	tag.AddTag(
		CECTag(EC_TAG_KAD_BUDDY_OWN_SECONDS, (own.endedMs + clients.GetOwnBuddyLinkedMs()) / 1000));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_CALLBACKS, own.callbacksReceived));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REASKS, own.reasksReceived));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_RECEIVED, own.rendezvous.received));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_MALFORMED, own.rendezvous.malformed));
	tag.AddTag(CECTag(
		EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_NO_SHARED_TRANSPORT, own.rendezvous.noSharedTransport));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_ACCEPTED, own.rendezvous.accepted));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_CONNECTED, own.rendezvous.connected));
	tag.AddTag(
		CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_STARTED, own.requestedRendezvous.started));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_SENT, own.requestedRendezvous.sent));
	tag.AddTag(
		CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_PUNCHED, own.requestedRendezvous.punched));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_FALLBACK_DIALS,
		own.requestedRendezvous.fallbackDials));
	tag.AddTag(CECTag(
		EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_CONNECTED, own.requestedRendezvous.connected));
	tag.AddTag(CECTag(
		EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_TIMED_OUT, own.requestedRendezvous.timedOut));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_NO_RENDEZVOUS,
		own.requestedRendezvous.noRendezvous));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_FAILED, own.requestedRendezvous.failed));
	if (theApp->clientudp != nullptr) {
		const DirectNatT::SServedStats &direct = theApp->clientudp->DirectServedStats();
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_RECEIVED, direct.received));
		tag.AddTag(CECTag(
			EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_NO_SHARED_TRANSPORT, direct.noSharedTransport));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_ACCEPTED, direct.accepted));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_CONNECTED, direct.connected));
		const DirectNatT::SRequestedStats &requested = theApp->clientudp->DirectRequestedStats();
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_STARTED, requested.started));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_SENT, requested.sent));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_PUNCHED, requested.punched));
		tag.AddTag(CECTag(
			EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_FALLBACK_DIALS, requested.fallbackDials));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_CONNECTED, requested.connected));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_TIMED_OUT, requested.timedOut));
		tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_FAILED, requested.failed));
	}
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_NEEDED_SECONDS, own.neededMs / 1000));
	tag.AddTag(CECTag(EC_TAG_KAD_BUDDY_OWN_MISSING_SECONDS, own.withoutBuddyMs / 1000));
	return tag;
}

static CECPacket *Get_EC_Response_StatRequest(const CECPacket *request, CLoggerAccess &LoggerAccess)
{
	CECPacket *response = new CECPacket(EC_OP_STATS);

	switch (request->GetDetailLevel()) {
	case EC_DETAIL_FULL:
	// Not an actual INC_UPDATE: amulegui only sets the stats package to
	// EC_DETAIL_INC_UPDATE so the included conn state tag is created the way it is
	// needed here.
	case EC_DETAIL_INC_UPDATE:
		response->AddTag(CECTag(EC_TAG_STATS_UP_OVERHEAD,
			CDisplayRateCounter::ClampRate(theStats::GetDisplayUpOverheadRate())));
		response->AddTag(CECTag(EC_TAG_STATS_DOWN_OVERHEAD,
			CDisplayRateCounter::ClampRate(theStats::GetDisplayDownOverheadRate())));
		response->AddTag(CECTag(EC_TAG_STATS_BANNED_COUNT, /*(uint32)*/ theStats::GetBannedCount()));
		AddLoggerTag(response, LoggerAccess);
		// Session statistics are inexpensive scalar reads, carried on the existing poll.
		response->AddTag(CECTag(EC_TAG_STATS_SESSION_SENT_BYTES, theStats::GetSessionSentBytes()));
		response->AddTag(
			CECTag(EC_TAG_STATS_SESSION_RECEIVED_BYTES, theStats::GetSessionReceivedBytes()));
		response->AddTag(CECTag(EC_TAG_STATS_ACTIVE_CONNECTIONS, theStats::GetActiveConnections()));
		response->AddTag(CECTag(EC_TAG_STATS_UPTIME_SECONDS, theStats::GetUptimeSeconds()));
		if (const auto cpu = GetProcessCpuMilliseconds()) {
			response->AddTag(CECTag(EC_TAG_STATS_CPU_MILLISECONDS, *cpu));
		}
		if (const auto resident = GetProcessResidentBytes()) {
			response->AddTag(CECTag(EC_TAG_STATS_RESIDENT_MEMORY_BYTES, *resident));
		}
		// Needed only for the remote tray icon context menu
		response->AddTag(CECTag(EC_TAG_STATS_TOTAL_SENT_BYTES, theStats::GetTotalSentBytes()));
		response->AddTag(
			CECTag(EC_TAG_STATS_TOTAL_RECEIVED_BYTES, theStats::GetTotalReceivedBytes()));
		response->AddTag(CECTag(EC_TAG_STATS_SHARED_FILE_COUNT, theStats::GetSharedFileCount()));
		// Disk space for the Downloads and Shared Files panels. Only the core can answer:
		// the GUI may be on another machine entirely, and even where it mounts the same
		// share it can see a different size or quota. Both getters are cache-backed, so a
		// stats poll never costs a filesystem round trip.
		response->AddTag(CECTag(EC_TAG_STATS_TEMP_FREE_SPACE, (uint64)theStats::GetTempFreeSpace()));
		response->AddTag(
			CECTag(EC_TAG_STATS_INCOMING_FREE_SPACE, (uint64)theStats::GetIncomingFreeSpace()));
#ifdef ENABLE_VERSION_CHECK
		// Version-check result, relayed for amuleapi's /version "update" object. Present
		// only once a check has completed. OUTDATED is an empty marker tag, present only
		// when a newer release exists.
		if (theApp->IsVersionCheckDone()) {
			response->AddTag(
				CECTag(EC_TAG_GENERAL_VERSION_CHECK_LATEST, theApp->GetVersionCheckLatest()));
			response->AddTag(CECTag(EC_TAG_GENERAL_VERSION_CHECK_TIMESTAMP,
				(uint64)theApp->GetVersionCheckTimestamp()));
			if (theApp->IsVersionCheckOutdated()) {
				response->AddTag(CECEmptyTag(EC_TAG_GENERAL_VERSION_CHECK_OUTDATED));
			}
		}
#endif
	/* fall through */
	case EC_DETAIL_WEB:
	case EC_DETAIL_CMD:
		// Live speed fields share the GUI's one-second window; history retains its longer average.
		response->AddTag(CECTag(EC_TAG_STATS_UL_SPEED,
			CDisplayRateCounter::ClampRate(theStats::GetDisplayUploadRate())));
		response->AddTag(CECTag(EC_TAG_STATS_DL_SPEED,
			CDisplayRateCounter::ClampRate(theStats::GetDisplayDownloadRate())));
		response->AddTag(
			CECTag(EC_TAG_STATS_UL_SPEED_LIMIT, (uint32)(thePrefs::GetMaxUpload() * 1024.0)));
		response->AddTag(
			CECTag(EC_TAG_STATS_DL_SPEED_LIMIT, (uint32)(thePrefs::GetMaxDownload() * 1024.0)));
		response->AddTag(
			CECTag(EC_TAG_STATS_UL_QUEUE_LEN, /*(uint32)*/ theStats::GetWaitingUserCount()));
		response->AddTag(
			CECTag(EC_TAG_STATS_TOTAL_SRC_COUNT, /*(uint32)*/ theStats::GetFoundSources()));
		// User/Filecounts
		{
			uint32 totaluser = 0, totalfile = 0;
			theApp->serverlist->GetUserFileStatus(totaluser, totalfile);
			response->AddTag(CECTag(EC_TAG_STATS_ED2K_USERS, totaluser));
			response->AddTag(
				CECTag(EC_TAG_STATS_KAD_USERS, Kademlia::CKademlia::GetKademliaUsers()));
			response->AddTag(CECTag(EC_TAG_STATS_ED2K_FILES, totalfile));
			response->AddTag(
				CECTag(EC_TAG_STATS_KAD_FILES, Kademlia::CKademlia::GetKademliaFiles()));
			response->AddTag(CECTag(EC_TAG_STATS_KAD_NODES, CStatistics::GetKadNodes()));
		}
		// Kad stats
		if (request->GetTagByName(EC_TAG_STATS_KAD_DISTRIBUTION)) {
			Kademlia::ContactDistribution distribution;
			CStatistics::GetKadContactDistribution(distribution);
			const auto wire = distribution.Encode();
			response->AddTag(CECTag(EC_TAG_STATS_KAD_DISTRIBUTION, wire.size(), wire.data()));
		}
		if (request->GetTagByName(EC_TAG_KAD_BUDDY)) {
			response->AddTag(MakeKadBuddyTag());
		}
		// The counts are local, so they ship before bootstrap, but only once the saved
		// index is adopted: a 0 before that is not a real count.
		if (theApp->IsKadIndexReady()) {
			response->AddTag(CECTag(EC_TAG_STATS_KAD_INDEXED_SOURCES,
				Kademlia::CKademlia::GetIndexed()->m_totalIndexSource));
			response->AddTag(CECTag(EC_TAG_STATS_KAD_INDEXED_KEYWORDS,
				Kademlia::CKademlia::GetIndexed()->m_totalIndexKeyword));
			response->AddTag(CECTag(EC_TAG_STATS_KAD_INDEXED_NOTES,
				Kademlia::CKademlia::GetIndexed()->m_totalIndexNotes));
			response->AddTag(CECTag(EC_TAG_STATS_KAD_INDEXED_LOAD,
				Kademlia::CKademlia::GetIndexed()->m_totalIndexLoad));
		}
		if (Kademlia::CKademlia::IsConnected()) {
			response->AddTag(
				CECTag(EC_TAG_STATS_KAD_FIREWALLED_UDP, theApp->IsFirewalledKadUDP()));
			response->AddTag(CECTag(EC_TAG_STATS_KAD_IP_ADDRESS,
				wxUINT32_SWAP_ALWAYS(Kademlia::CKademlia::GetPrefs()->GetIPAddress())));
			response->AddTag(CECTag(
				EC_TAG_STATS_KAD_IN_LAN_MODE, Kademlia::CKademlia::IsRunningInLANMode()));
			response->AddTag(
				CECTag(EC_TAG_STATS_BUDDY_STATUS, theApp->clientlist->GetBuddyStatus()));
			uint32 BuddyIP = 0;
			uint16 BuddyPort = 0;
			CUpDownClient *Buddy = theApp->clientlist->GetBuddy();
			if (Buddy) {
				BuddyIP = Buddy->GetIP();
				BuddyPort = Buddy->GetUDPPort();
			}
			response->AddTag(CECTag(EC_TAG_STATS_BUDDY_IP, BuddyIP));
			response->AddTag(CECTag(EC_TAG_STATS_BUDDY_PORT, BuddyPort));
			response->AddTag(
				CECTag(EC_TAG_STATS_BUDDY_SERVED, theApp->clientlist->GetServedBuddyCount()));
			response->AddTag(CECTag(
				EC_TAG_STATS_BUDDY_SERVED_LIMIT, theApp->clientlist->GetServedBuddyLimit()));
		}
	case EC_DETAIL_UPDATE:
		break;
	};

	return response;
}

// Serialise the daemon's shared-directory configuration: one EC_TAG_SHAREDDIR per
// configured root, with an EC_TAG_SHAREDDIR_RECURSIVE subtag on the roots whose
// entire subtree is shared. Only the two *intent* lists travel -- the runtime union
// is derived from them, so sending it would invite a remote client to edit a
// derived artefact.
static CECPacket *Get_EC_Response_GetSharedDirs()
{
	CECPacket *response = new CECPacket(EC_OP_GET_SHARED_DIRS);

	for (const CPath &dir : theApp->glob_prefs->shareddir_explicit_list) {
		response->AddTag(CECTag(EC_TAG_SHAREDDIR, dir.GetRaw()));
	}
	for (const CPath &dir : theApp->glob_prefs->shareddir_recursive_list) {
		CECTag dirTag(EC_TAG_SHAREDDIR, dir.GetRaw());
		dirTag.AddTag(CECTag(EC_TAG_SHAREDDIR_RECURSIVE, (uint8)1));
		response->AddTag(dirTag);
	}

	return response;
}

// Replace the shared-directory configuration with the client's list, persist both
// intent files and rescan. Paths are validated here because a remote GUI cannot
// browse this host's filesystem -- a typo would otherwise become a silently dead
// share. Rejected paths are reported back individually with a numeric reason the
// client translates, so the daemon's locale never leaks; every path that did
// validate is still applied.
namespace
{

// The client's resume cursor: it already holds everything up to this id.
// Absent or 0 means "everything you still have".
uint32 ChatCursorFrom(const CECPacket *request)
{
	const CECTag *tag = request->GetTagByName(EC_TAG_CHAT_MSG_ID);
	return tag ? static_cast<uint32>(tag->GetInt()) : 0;
}

// One EC_TAG_CHAT_SESSION container: identity, plus every message newer than
// `cursor`. A session with nothing new still encodes, with no message children --
// that is how a late-connecting client learns it exists. `peerHashCapable` is this
// connection's EC_TAG_CAN_CHAT_PEER_HASH echo: a client that predates the hash tag
// would misread it, or a duplicate GUI_ID sharing one value, as one session.
// A non-zero `legacyView` encodes only what a legacy client sees under that GUI_ID.
CECTag EncodeChatSession(const CChatSessionStore::Session &session,
	uint32 cursor,
	bool peerHashCapable,
	uint64 legacyView = 0,
	const CECPacket *request = nullptr)
{
	const auto inView = [legacyView](const CChatSessionStore::Message &msg) {
		return !legacyView || msg.legacy_route == legacyView;
	};
	uint32 lastMsgId = 0;
	for (const CChatSessionStore::Message &msg : session.messages) {
		if (inView(msg)) {
			lastMsgId = msg.id;
		}
	}
	CECTag tag(EC_TAG_CHAT_SESSION, legacyView ? legacyView : session.LegacyGuiId());
	tag.AddTag(CECTag(EC_TAG_CHAT_PEER_NAME, session.name));
	tag.AddTag(CECTag(EC_TAG_CHAT_MSG_ID, lastMsgId));
	// Omitted while the peer is still provisional: a route alone is not an identity a
	// client should address by, only LegacyGuiId() can reach it.
	if (peerHashCapable && !session.peer.Hash().IsEmpty()) {
		tag.AddTag(CECTag(EC_TAG_CHAT_PEER_HASH, session.peer.Hash()));
	}

	// Link the live peer and the friend entry when they exist, so a client can join
	// against its own /clients and /friends views without a lookup of its own. Both are
	// omitted when absent rather than sent as 0. A route the peer has left keeps its
	// transcript but not the live link.
	const bool currentRoute = !legacyView || legacyView == session.LegacyGuiId();
	const CUpDownClient *client =
		currentRoute ? theApp->clientlist->FindChatClient(session.peer) : nullptr;
	if (client) {
		tag.AddTag(CECTag(EC_TAG_CLIENT, client->ECID()));
		// Sent whenever the client is, so "we are talking to a peer that is actually
		// reachable" is answerable without inferring it from the ECID being present --
		// which is true from the first contact ATTEMPT, so a chat opened against an
		// unroutable address read as online.
		tag.AddTag(CECTag(EC_TAG_CLIENT_CONNECTED, client->IsConnected()));
	}
	const uint32 pendingCaptcha = client ? client->GetPendingChatCaptchaId() : 0;
	tag.AddTag(CECTag(EC_TAG_CHAT_CAPTCHA_ID, pendingCaptcha));
	// The cursor filters history only. A live challenge must remain recoverable
	// after an EC reconnect or after unrelated messages evict its transcript row.
	bool imageKnown = false;
	if (request) {
		for (const CECTag &known : *request) {
			if (known.GetTagName() == EC_TAG_CHAT_CAPTCHA_ID && known.GetInt() == pendingCaptcha)
				imageKnown = true;
		}
	}
	const bool imageInHistory = std::any_of(
		session.messages.begin(), session.messages.end(), [&](const CChatSessionStore::Message &msg) {
			return msg.id == pendingCaptcha && msg.id > cursor && inView(msg);
		});
	if (pendingCaptcha && !imageKnown && !imageInHistory && session.captcha_id == pendingCaptcha &&
		!session.captcha_image.IsEmpty()) {
		tag.AddTag(CECTag(EC_TAG_CHAT_CAPTCHA_IMAGE, session.captcha_image));
	}
	if (const CFriend *f = theApp->friendlist->FindFriend(session.peer.Hash(), 0, 0)) {
		tag.AddTag(CECTag(EC_TAG_FRIEND, f->ECID()));
	}

	for (const CChatSessionStore::Message &msg : session.messages) {
		if (msg.id <= cursor || !inView(msg)) {
			continue;
		}
		CECTag msgTag(EC_TAG_CHAT_MESSAGE, msg.text);
		msgTag.AddTag(CECTag(EC_TAG_CHAT_MSG_ID, msg.id));
		msgTag.AddTag(CECTag(EC_TAG_CHAT_DIRECTION, msg.direction));
		msgTag.AddTag(CECTag(EC_TAG_CHAT_TIMESTAMP, msg.timestamp));
		if (msg.kind != CChatSessionStore::TEXT) {
			msgTag.AddTag(CECTag(EC_TAG_CHAT_MESSAGE_KIND, msg.kind));
			if (msg.kind == CChatSessionStore::CAPTCHA_CHALLENGE) {
				msgTag.AddTag(CECTag(EC_TAG_CHAT_CAPTCHA_IMAGE, msg.captcha_image));
			} else if (msg.kind == CChatSessionStore::CAPTCHA_RESULT) {
				msgTag.AddTag(CECTag(EC_TAG_CHAT_CAPTCHA_STATUS, msg.captcha_status));
			}
		}
		tag.AddTag(msgTag);
	}
	return tag;
}

// Shared by every EC_TAG_CHAT_PEER_HASH / EC_TAG_CHAT_CLIENT_ID target: an empty or
// absent hash tag falls through to the legacy id in the SAME packet, rather than
// failing a request that also carried a usable one.
CMD4Hash ChatTargetHash(const CECPacket *request)
{
	if (const CECTag *tag = request->GetTagByName(EC_TAG_CHAT_PEER_HASH)) {
		return tag->GetMD4Data();
	}
	return CMD4Hash();
}

uint64 ChatTargetGuiId(const CECPacket *request)
{
	if (const CECTag *tag = request->GetTagByName(EC_TAG_CHAT_CLIENT_ID)) {
		return tag->GetInt();
	}
	return 0;
}

// EC_OP_CHAT_SEND's target. A hash identifies a peer regardless of route, so it is
// tried first; the legacy id is the only path that may open a route with no session
// yet -- an address the daemon has never seen resolves to a bare route from
// ResolveLegacyChatPeer(), and 3.1.0 dialed such a target -- so that stays exclusive
// to it, never to a hash target with nothing behind it.
CChatPeer ResolveChatSendTarget(const CECPacket *request)
{
	const CMD4Hash hash = ChatTargetHash(request);
	const uint64 gui_id = ChatTargetGuiId(request);
	if (!hash.IsEmpty()) {
		// The GUI_ID sent alongside a hash is a dial hint, not a fallback target: keep it as
		// the route so SendChatMessage() can reach an offline peer through CreateForAddress(),
		// exactly as the monolithic GUI already does for a friend with no live client.
		if (gui_id && IP_FROM_GUI_ID(gui_id) && PORT_FROM_GUI_ID(gui_id)) {
			return CChatPeer(hash,
				CNetworkAddress::FromIPv4NetworkOrderOrAbsent(IP_FROM_GUI_ID(gui_id)),
				PORT_FROM_GUI_ID(gui_id));
		}
		return CChatPeer(hash);
	}
	if (!gui_id) {
		return CChatPeer();
	}
	CChatPeer peer = theApp->clientlist->ResolveLegacyChatPeer(gui_id);
	if (peer.Hash().IsEmpty() && !peer.IsEmpty() && !theApp->chatsessions->Find(peer)) {
		peer = theApp->chatsessions->Open(CMD4Hash(), peer.Address(), peer.Port(), wxEmptyString);
	}
	return peer;
}

// EC_OP_CHAT_CLOSE_SESSION and EC_OP_GET_CHAT_MESSAGES's target: an existing session,
// by hash or by the legacy id. Never creates one.
const CChatSessionStore::Session *ResolveChatSessionTarget(const CECPacket *request)
{
	const CMD4Hash hash = ChatTargetHash(request);
	if (!hash.IsEmpty()) {
		return theApp->chatsessions->Find(CChatPeer(hash));
	}
	const uint64 gui_id = ChatTargetGuiId(request);
	return gui_id ? theApp->chatsessions->FindLegacy(gui_id) : nullptr;
}

} // namespace

// Reason codes carried by EC_TAG_SHAREDDIR_ERROR when a directory is refused. Shared by the
// EC_OP_SET_SHARED_DIRS and EC_OP_SET_PREFERENCES replies so a client sees one vocabulary for
// a rejected folder, whichever route set it.
enum
{
	EC_SHAREDDIR_ERR_MISSING = 1,       //!< does not exist or is not a directory
	EC_SHAREDDIR_ERR_UNREADABLE = 2,    //!< exists but cannot be read
	EC_SHAREDDIR_ERR_OUTSIDE_ROOTS = 3, //!< outside the configured allowed roots
};

static CECPacket *Get_EC_Response_SetSharedDirs(const CECPacket *request)
{
	CECPacket *response = new CECPacket(EC_OP_SET_SHARED_DIRS);

	CPreferences::PathList explicitDirs;
	CPreferences::PathList recursiveDirs;

	// An already-shared folder is re-accepted without a roots check unless the change widens it:
	// re-sending the whole list (as the GUI does on every edit) must not drop a legacy share that
	// now sits outside the allowed roots, nor one whose disk is currently unmounted (its folder is
	// missing -- a bug that used to delete the share for good). Only a *newly added* folder, or an
	// existing one turned recursive, is checked; turning recursion off or removing a folder (absent
	// from the request) is always allowed. recursiveStored tells a currently-recursive share from a
	// currently-explicit one.
	const CPreferences::PathList storedDirs = theApp->glob_prefs->shareddir_list;
	const CPreferences::PathList recursiveStored = theApp->glob_prefs->shareddir_recursive_list;

	// Two entries can name one folder: a client that matches by string sends the stored
	// canonical form and the symlinked one it was given. The later entry wins.
	const auto place = [&](const CPath &dir, bool recursive) {
		const auto same = [&dir](const CPath &other) { return dir.IsSameDir(other); };
		explicitDirs.erase(
			std::remove_if(explicitDirs.begin(), explicitDirs.end(), same), explicitDirs.end());
		recursiveDirs.erase(std::remove_if(recursiveDirs.begin(), recursiveDirs.end(), same),
			recursiveDirs.end());
		(recursive ? recursiveDirs : explicitDirs).push_back(dir);
	};

	for (const CECTag &tag : *request) {
		if (tag.GetTagName() != EC_TAG_SHAREDDIR) {
			continue;
		}
		const wxString rawPath = tag.GetStringData();
		const CPath path(rawPath);
		const CECTag *recursiveTag = tag.GetTagByName(EC_TAG_SHAREDDIR_RECURSIVE);
		const bool requestedRecursive = recursiveTag != nullptr && recursiveTag->GetInt() != 0;

		// Work out whether this folder is already shared, and with which recursive flag, so a
		// widening change can be told from a no-op or a narrowing one. Stored roots are
		// canonical, so a symlinked path matches by its resolved form.
		const CPath canonical = path.CanonicalForContainment();
		bool alreadyShared = false;
		bool storedRecursive = false;
		CPath storedEntry;
		for (const CPath &stored : storedDirs) {
			if (path.IsSameDir(stored) || canonical.IsSameDir(stored)) {
				alreadyShared = true;
				storedEntry = stored;
				for (const CPath &rec : recursiveStored) {
					if (stored.IsSameDir(rec)) {
						storedRecursive = true;
						break;
					}
				}
				break;
			}
		}

		// The folder is checked only when the change WIDENS what it exposes: a brand-new folder, or
		// flipping an existing share from explicit to recursive (recursion pulls in every
		// subdirectory). Otherwise a client could escalate a legacy non-recursive share such as
		// $HOME -- which sits outside the (empty-by-default) roots -- into a recursive one. Turning
		// recursion off only narrows the share, and an unchanged flag is a no-op, so both skip the
		// check.
		const bool widening = !alreadyShared || (requestedRecursive && !storedRecursive);

		if (widening) {
			uint8 reason = 0;
			if (!path.IsOk() || !path.DirExists()) {
				reason = EC_SHAREDDIR_ERR_MISSING;
			} else if (!wxFileName::IsDirReadable(path.GetRaw())) {
				reason = EC_SHAREDDIR_ERR_UNREADABLE;
			} else if (!theApp->glob_prefs->IsRemoteDirChangeAllowed(path)) {
				reason = EC_SHAREDDIR_ERR_OUTSIDE_ROOTS;
			}
			if (reason != 0) {
				CECTag rejected(EC_TAG_SHAREDDIR_REJECTED, rawPath);
				rejected.AddTag(CECTag(EC_TAG_SHAREDDIR_ERROR, reason));
				response->AddTag(rejected);
				// A refused change to an ALREADY-shared folder (turning recursion on) must
				// not drop the share: re-sending the whole list would then lose it for good,
				// and a later request with the old flag could not re-add it (it still sits
				// outside the roots). Keep it exactly as stored -- same path, same flag --
				// and report the refusal. Only a brand-new folder is dropped on refusal, as
				// it was never shared.
				if (alreadyShared) {
					place(storedEntry, storedRecursive);
				}
				continue;
			}
		}

		// Store the canonical (symlink/junction-resolved) path we actually checked, not the raw
		// string the client sent: otherwise a later operation re-resolves the string and a symlink
		// repointed after the check would escape. A folder that was not re-checked (an unchanged
		// flag, or recursion turned off) keeps its stored value byte-for-byte.
		place(widening ? canonical : storedEntry, requestedRecursive);
	}

	theApp->glob_prefs->shareddir_explicit_list = explicitDirs;
	theApp->glob_prefs->shareddir_recursive_list = recursiveDirs;
	// Until the reload below expands the recursive roots, they stand in for their trees.
	CPreferences::PathList unionDirs = explicitDirs;
	unionDirs.insert(unionDirs.end(), recursiveDirs.begin(), recursiveDirs.end());
	theApp->glob_prefs->shareddir_list = unionDirs;
	// Persist before reloading: FindSharedFiles starts by re-reading the
	// intent files from disk, so the in-memory lists alone wouldn't stick.
	theApp->glob_prefs->SaveSharedFolders();
	// The lists above are written and persisted synchronously, so the reply still means
	// "directories accepted and saved"; only the rescan is deferred to the next
	// Process() tick.
	theApp->sharedfiles->RequestReload();

	return response;
}

template <typename File, typename FileTag, ec_tagname_t QueryTag, typename FileList>
static CECPacket *Get_EC_Response_FileList(const CECPacket *request,
	ec_opcode_t responseOpcode,
	const FileList &files,
	CFileEncoderMap &encoders,
	uint64 &io_lastEcGenSeen,
	bool partial_update_active,
	std::set<uint32> &io_lastSentFileIds,
	std::set<uint32> &io_sentWithDetailIds)
{
	CECPacket *response = new CECPacket(responseOpcode);

	const EC_DETAIL_LEVEL detail_level = request->GetDetailLevel();
	const CTagSet<uint32, QueryTag> queryitems(request);

	encoders.UpdateEncoders();

	// Skip-unchanged + EC_TAG_FILE_REMOVED is wired only for the EC_DETAIL_UPDATE
	// polling path, and only when the client opted into the
	// partial-update protocol at auth.
	const bool skip_unchanged_path = partial_update_active && detail_level == EC_DETAIL_UPDATE;
	// A targeted query cannot establish removals or advance the whole list's generation.
	const bool track_membership = skip_unchanged_path && queryitems.empty();
	const uint64 ec_snapshot = track_membership ? CKnownFile::GetGlobalECGen() : 0;
	const uint64 ec_threshold = io_lastEcGenSeen;

	// Copy the list under its lock once instead of looking up each file separately.
	std::vector<File *> snapshot;
	files.CopyFileList(snapshot);

	std::set<uint32> current_file_ids;
	for (const File *cur_file : snapshot) {
		if (!cur_file || (!queryitems.empty() && !queryitems.count(cur_file->ECID()))) {
			continue;
		}
		const uint32 ecid = cur_file->ECID();
		if (track_membership) {
			current_file_ids.insert(ecid);
		}
		if (skip_unchanged_path && cur_file->GetECGen() <= ec_threshold &&
			io_sentWithDetailIds.count(ecid)) {
			// Only skip files already sent on this polling path.
			continue;
		}

		FileTag filetag(cur_file, detail_level);
		CKnownFile_Encoder *enc = encoders[ecid];
		if (!enc) {
			// UpdateEncoders reads the list generations unlocked, so a file added on a
			// worker thread between that read and this handler's own snapshot can be
			// present here with no encoder built for it yet. Skip it this cycle -- it stays
			// in current_file_ids, so it is not reported as removed -- and the next poll's
			// reconcile builds it. Dereferencing NULL would crash amuled.
			continue;
		}
		if (detail_level != EC_DETAIL_UPDATE) {
			enc->ResetEncoder();
		}
		enc->Encode(&filetag);
		response->AddTag(filetag);
		if (track_membership) {
			io_sentWithDetailIds.insert(ecid);
		}
	}

	if (track_membership) {
		// One EC_TAG_FILE_REMOVED per file that was in the previous
		// response but is no longer alive on the server.
		for (const uint32 ecid : io_lastSentFileIds) {
			if (!current_file_ids.count(ecid)) {
				response->AddTag(CECTag(EC_TAG_FILE_REMOVED, ecid));
				io_sentWithDetailIds.erase(ecid);
			}
		}
		io_lastSentFileIds.swap(current_file_ids);
		io_lastEcGenSeen = ec_snapshot;
	}
	return response;
}

/**
 * The credit store, one tag per peer we have ever exchanged data with.
 *
 * Sent whole rather than incrementally: it changes only when a peer connects or
 * disconnects, the client asks for it once when the page is opened, and every
 * other EC bulk request works the same way. Metadata fields are emitted only
 * when the store actually has them -- a record written before aMule kept that
 * information carries a hash, totals and a last-seen date and nothing else.
 */
static CECPacket *Get_EC_Response_ClientHistory()
{
	CECPacket *response = new CECPacket(EC_OP_CLIENT_HISTORY);
	if (!theApp->clientcredits) {
		return response;
	}

	std::vector<CClientCredits *> credits;
	theApp->clientcredits->GetAllCredits(credits);
	for (const CClientCredits *cur : credits) {
		const CreditStruct *data = cur->GetDataStruct();
		CECTag entry(EC_TAG_CLIENT, data->key);
		entry.AddTag(CECTag(EC_TAG_CLIENT_UPLOAD_TOTAL, cur->GetUploadedTotal()));
		entry.AddTag(CECTag(EC_TAG_CLIENT_DOWNLOAD_TOTAL, cur->GetDownloadedTotal()));
		// The same tag the live client payload carries, computed from the same totals, so a
		// history row does not have to re-derive the formula to fill its Ratio column.
		entry.AddTag(CECTag(EC_TAG_CLIENT_SCORE_RATIO, (double)cur->GetCreditRatio()));
		entry.AddTag(CECTag(EC_TAG_CLIENT_LAST_SEEN, data->nLastSeen));

		if (cur->HasMeta()) {
			const ClientMetaStruct &meta = cur->GetMeta();
			entry.AddTag(CECTag(EC_TAG_CLIENT_FIRST_SEEN, meta.firstSeen));
			entry.AddTag(CECTag(EC_TAG_CLIENT_SESSIONS, meta.sessions));
			if (!meta.name.IsEmpty()) {
				entry.AddTag(CECTag(EC_TAG_CLIENT_NAME, meta.name));
			}
			entry.AddTag(CECTag(EC_TAG_CLIENT_USER_IP, meta.lastIP));
			entry.AddTag(CECTag(EC_TAG_CLIENT_USER_PORT, meta.lastPort));
			entry.AddTag(CECTag(EC_TAG_CLIENT_KAD_PORT, meta.kadPort));
			entry.AddTag(CECTag(EC_TAG_CLIENT_SOFTWARE, meta.clientSoft));
			if (!meta.modVersion.IsEmpty()) {
				entry.AddTag(CECTag(EC_TAG_CLIENT_MOD_VERSION, meta.modVersion));
			}
			// The same per-software rendering the live path uses. This used to be a generic
			// major.minor.update built here, on the reasoning that only lPhant and eMule+
			// have a bespoke format -- which overlooked plain eMule, whose update component
			// is a letter, so every eMule in the history read as v0.70.1 rather than v0.70b.
			entry.AddTag(CECTag(EC_TAG_CLIENT_SOFT_VER_STR,
				FormatPackedClientVersion(meta.clientSoft, meta.version)));
			entry.AddTag(CECTag(EC_TAG_CLIENT_FROM, meta.sourceFrom));
			entry.AddTag(CECTag(EC_TAG_CLIENT_OBFUSCATION_STATUS, meta.obfuscation));
#ifdef ENABLE_IP2COUNTRY
			// Resolved here for the same reason live peers are: amulegui has no GeoIP
			// database of its own, so a country it is not told is a country it cannot show.
			// Emitted even when empty, so tag-present means "the daemon looked" and
			// tag-absent means "the daemon has no GeoIP".
			if (theApp->GetIP2Country() && theApp->GetIP2Country()->IsEnabled()) {
				entry.AddTag(CECTag(EC_TAG_CLIENT_COUNTRY,
					theApp->GetIP2Country()->GetCountryCode(meta.lastIP)));
			}
#endif
		}
		response->AddTag(entry);
	}
	return response;
}

// New files per reply while a client loads the library. One reply for a big library
// leaves the heap fragmented for good (#2841).
static const size_t FIRST_UPDATE_PAGE = 1000;

static CECPacket *Get_EC_Response_GetUpdate(CFileEncoderMap &encoders,
	CObjTagMap &tagmap,
	uint64 &io_lastEcGenSeen,
	bool partial_update_active,
	bool &io_paging,
	std::vector<uint32> &io_lastSentFileIds)
{
	CECPacket *response = new CECPacket(EC_OP_SHARED_FILES);

	// Snapshot the global EC generation now. Any file whose `m_ecGen` exceeds the
	// caller's `m_lastEcGenSeen` has been touched by a MarkECChanged() hook since the
	// last response for this client and is sent through the encoder. Reading the
	// snapshot before the iteration means files that change mid-loop are picked up on
	// the next request.
	const uint64 ec_snapshot = CKnownFile::GetGlobalECGen();
	const uint64 ec_threshold = io_lastEcGenSeen;

	// Freshly-created encoders this cycle. Every entry is an ECID whose prior encoder
	// was either destroyed or never existed, so the peer's mirrored state for it is
	// empty and any INC_UPDATE the ctor would suppress against a cached value produces
	// a hash-less tag the client rejects. Drop the cache so the file re-appears in full
	// detail on this response; the encoder's sent-with-detail flag starts at zero.
	std::set<uint32> freshEcids;
	encoders.UpdateEncoders(&freshEcids);
	for (uint32 ecid : freshEcids) {
		tagmap.EraseValueMap(ecid);
	}

	// The IDs of all files currently alive on the server, ascending -- the encoder map
	// is keyed by ECID, so iterating it below appends them in order. Used by the
	// partial-update path to diff against the previous cycle and synthesize
	// EC_TAG_FILE_REMOVED markers; a legacy client infers removal from absence instead.
	//
	// The ordering the merge needs is guaranteed by the container: CFileEncoderMap keeps
	// its entries sorted by ECID and asserts that at the end of every reconcile.
	std::vector<uint32> current_file_ids;
	if (partial_update_active) {
		current_file_ids.reserve(encoders.size());
	}

	// Files the client already has are never held back: they would look removed.
	const auto isNew = [&io_lastSentFileIds](const CFileEncoderMap::value_type &entry) {
		return !entry.second->WasSentOnUpdatePath() &&
		       !std::binary_search(io_lastSentFileIds.begin(), io_lastSentFileIds.end(), entry.first);
	};
	// Downloads go first: the GUI opens on them.
	size_t downloadRoom = FIRST_UPDATE_PAGE;
	size_t sharedRoom = FIRST_UPDATE_PAGE;
	if (io_paging) {
		for (const CFileEncoderMap::value_type &entry : encoders) {
			if (sharedRoom > 0 && entry.second->IsPartFile_Encoder() && isNew(entry)) {
				--sharedRoom;
			}
		}
	}
	bool more = false;

	for (CFileEncoderMap::iterator it = encoders.begin(); it != encoders.end(); ++it) {
		const CKnownFile *cur_file = it->second->GetFile();
		const uint32 ecid = cur_file->ECID();
		if (io_paging && isNew(*it)) {
			size_t &room = it->second->IsPartFile_Encoder() ? downloadRoom : sharedRoom;
			if (room == 0) {
				more = true;
				continue;
			}
			--room;
		}
		if (partial_update_active) {
			current_file_ids.push_back(ecid);
		}

		if (cur_file->GetECGen() <= ec_threshold && it->second->WasSentOnUpdatePath()) {
			// Nothing exported has changed since the client's last view of this file
			// AND the client has previously received this ECID with full detail.
			if (partial_update_active) {
				// New protocol: skip the file entirely. The client only deletes when
				// it sees an explicit EC_TAG_FILE_REMOVED, emitted below, so absence
				// here is correctly read as "no change".
				continue;
			}
			// Legacy clients treat any file missing from the response as deleted, then
			// re-add it on the next full-sweep cycle -- wedging the GUI on big libraries.
			// Emit a 5-byte alive marker (EC_TAG_KNOWNFILE / EC_TAG_PARTFILE with the ECID
			// and no children): the client's `if (tag->HasChildTags())` already treats a
			// childless tag as a no-op update, but still records the file as present.
			const ec_tagname_t tagname =
				it->second->IsPartFile_Encoder() ? EC_TAG_PARTFILE : EC_TAG_KNOWNFILE;
			response->AddTag(CECTag(tagname, ecid));
			continue;
		}
		// Fall-through: either the file changed since the client's last view, or the ECID
		// is new to this client. In both cases the client needs the full payload -- an
		// alive marker or a silent skip would produce a ghost entry whose metadata never
		// reached the client.
		CValueMap &valuemap = tagmap.GetValueMap(ecid);
		// Completed cleared Partfiles are still stored as CPartfile but encoded as
		// KnownFile, so check the encoder type rather than the file type.
		if (it->second->IsPartFile_Encoder()) {
			CEC_PartFile_Tag filetag(
				static_cast<const CPartFile *>(cur_file), EC_DETAIL_INC_UPDATE, &valuemap);
			// Add information if partfile is shared
			filetag.AddTag(EC_TAG_PARTFILE_SHARED, it->second->IsShared(), &valuemap);

			// `it->second` is this ECID's encoder already; looking it
			// up again by key would be a second tree descent per file.
			CPartFile_Encoder *enc = static_cast<CPartFile_Encoder *>(it->second);
			enc->Encode(&filetag);
			response->AddTag(filetag);
		} else {
			CEC_SharedFile_Tag filetag(cur_file, EC_DETAIL_INC_UPDATE, &valuemap);
			it->second->Encode(&filetag);
			response->AddTag(filetag);
		}
		it->second->MarkSentOnUpdatePath();
	}

	if (partial_update_active) {
		// Partial-update protocol: emit one EC_TAG_FILE_REMOVED per file that was in the
		// previous response but is no longer alive on the server, replacing the legacy
		// client's bulk "anything missing == deleted" inference.
		std::vector<uint32> removed;
		ComputeRemovedIds(io_lastSentFileIds, current_file_ids, removed);
		for (uint32 ecid : removed) {
			response->AddTag(CECTag(EC_TAG_FILE_REMOVED, ecid));
		}
		io_lastSentFileIds.swap(current_file_ids);
	}

	io_lastEcGenSeen = ec_snapshot;

	if (more) {
		// Clients wait for the last page: they name their files by ID, and only once.
		response->AddTag(CECEmptyTag(EC_TAG_UPDATE_MORE));
		return response;
	}
	io_paging = false;

	// Add clients
	CECEmptyTag clients(EC_TAG_CLIENT);
	const CClientList::IDMap &clientList = theApp->clientlist->GetClientList();
	bool onlyTransmittingClients = thePrefs::IsTransmitOnlyUploadingClients();
	for (CClientList::IDMap::const_iterator it = clientList.begin(); it != clientList.end(); ++it) {
		const CUpDownClient *cur_client = it->second.GetClient();
		if (onlyTransmittingClients && !cur_client->IsDownloading()) {
			// For poor CPU cores only transmit uploading clients. This will save a lot of CPU.
			// Set ExternalConnect/TransmitOnlyUploadingClients to 1 for it.
			continue;
		}
		CValueMap &valuemap = tagmap.GetValueMap(cur_client->ECID());
		clients.AddTag(CEC_UpDownClient_Tag(cur_client, EC_DETAIL_INC_UPDATE, &valuemap));
	}
	response->AddTag(clients);

	// Add servers
	CECEmptyTag servers(EC_TAG_SERVER);
	std::vector<const CServer *> serverlist = theApp->serverlist->CopySnapshot();
	uint32 nrServers = serverlist.size();
	for (uint32 i = 0; i < nrServers; i++) {
		const CServer *cur_server = serverlist[i];
		CValueMap &valuemap = tagmap.GetValueMap(cur_server->ECID());
		servers.AddTag(CEC_Server_Tag(cur_server, &valuemap));
	}
	response->AddTag(servers);

	// Add friends
	CECEmptyTag friends(EC_TAG_FRIEND);
	for (CFriendList::const_iterator it = theApp->friendlist->begin(); it != theApp->friendlist->end();
		++it) {
		const CFriend *cur_friend = *it;
		CValueMap &valuemap = tagmap.GetValueMap(cur_friend->ECID());
		friends.AddTag(CEC_Friend_Tag(cur_friend, &valuemap));
	}
	response->AddTag(friends);

	return response;
}

static CECPacket *Get_EC_Response_GetClientQueue(const CECPacket *request, CObjTagMap &tagmap, int op)
{
	CECPacket *response = new CECPacket(op);

	EC_DETAIL_LEVEL detail_level = request->GetDetailLevel();

	// request can contain list of queried items (not for incremental update of course)
	CTagSet<uint32, EC_TAG_CLIENT> queryitems(request);

	const CClientRefList &clients = theApp->uploadqueue->GetUploadingList();
	CClientRefList::const_iterator it = clients.begin();
	for (; it != clients.end(); ++it) {
		CUpDownClient *cur_client = it->GetClient();

		if (!cur_client) { // shouldn't happen
			continue;
		}
		if (!queryitems.empty() && !queryitems.count(cur_client->ECID())) {
			continue;
		}
		CValueMap *valuemap = NULL;
		if (detail_level == EC_DETAIL_INC_UPDATE) {
			valuemap = &tagmap.GetValueMap(cur_client->ECID());
		}
		CEC_UpDownClient_Tag cli_tag(cur_client, detail_level, valuemap);

		response->AddTag(cli_tag);
	}

	return response;
}

// Build a CEC_SharedFile_Tag for the per-file cache. The output is self-contained --
// the encoder is reset before each Encode call in FULL mode -- so a local encoder
// suffices. Caller owns the returned tag.
static CECTag *BuildSharedFileCacheTag(const void *file_v)
{
	const CKnownFile *cur_file = static_cast<const CKnownFile *>(file_v);
	CEC_SharedFile_Tag *filetag = new CEC_SharedFile_Tag(cur_file, EC_DETAIL_FULL);
	CKnownFile_Encoder enc(cur_file);
	enc.ResetEncoder();
	enc.Encode(filetag);
	return filetag;
}

// Same shape for partfiles.
static CECTag *BuildPartFileCacheTag(const void *file_v)
{
	const CPartFile *cur_file = static_cast<const CPartFile *>(file_v);
	CEC_PartFile_Tag *filetag = new CEC_PartFile_Tag(cur_file, EC_DETAIL_FULL);
	CPartFile_Encoder enc(cur_file);
	enc.ResetEncoder();
	enc.Encode(filetag);
	return filetag;
}

// Two daemon-wide caches. Each holds one pre-serialized blob per file in its domain,
// freshness-stamped with the file's m_ecGen at build time. A request rebuilds only
// entries whose file gen has advanced past the cached gen -- the same per-file
// freshness primitive the INC_UPDATE path uses.
static CECFullResponseCache s_sharedFilesFullCache(BuildSharedFileCacheTag);
static CECFullResponseCache s_downloadQueueFullCache(BuildPartFileCacheTag);

static CECPacket *Get_EC_Response_PartFile_Cmd(const CECPacket *request)
{
	CECPacket *response = NULL;

	// request can contain multiple files.
	for (CECPacket::const_iterator it1 = request->begin(); it1 != request->end(); ++it1) {
		const CECTag &hashtag = *it1;

		if (hashtag.GetTagName() != EC_TAG_PARTFILE || !hashtag.IsMD4()) {
			delete response;
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("Invalid partfile command target.")));
			break;
		}

		CMD4Hash hash = hashtag.GetMD4Data();
		CPartFile *pfile = theApp->downloadqueue->GetFileByID(hash);

		if (!pfile) {
			AddLogLineN(CFormat(_("Remote PartFile command failed: FileHash not found: %s")) %
				    hash.Encode());
			delete response;
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				CFormat(wxString(wxTRANSLATE("FileHash not found: %s"))) % hash.Encode()));
			// return response;
			break;
		}
		// Optional identity guard: older EC clients continue to address files by hash.
		// A GUI selection must not act on a replacement created while its dialog was open.
		const CECTag *expectedId = hashtag.GetTagByName(EC_TAG_ECID);
		if (expectedId && (!expectedId->IsInt() || expectedId->GetInt() != pfile->ECID())) {
			delete response;
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE("The selected download has changed. Refresh and try again.")));
			return response;
		}
		switch (request->GetOpCode()) {
		case EC_OP_PARTFILE_SWAP_A4AF_THIS:
			CoreNotify_PartFile_Swap_A4AF(pfile);
			break;
		case EC_OP_PARTFILE_SWAP_A4AF_THIS_AUTO:
			CoreNotify_PartFile_Swap_A4AF_Auto(pfile);
			break;
		case EC_OP_PARTFILE_SET_A4AF_AUTO:
			// Set, rather than flip. The op above cannot express "make it true": a caller
			// that cannot see the current value cannot ask for a particular one, and a
			// repeated request undoes itself. That is fine for the GUI menu item driving it,
			// and wrong for an HTTP API, where a library may retry without the caller
			// knowing. SetA4AFAuto() only marks the file EC-changed when the value actually
			// moves, so re-sending the value it already holds costs nothing.
			pfile->SetA4AFAuto(hashtag.GetFirstTagSafe()->GetInt() != 0);
			break;
		case EC_OP_PARTFILE_SWAP_A4AF_OTHERS:
			CoreNotify_PartFile_Swap_A4AF_Others(pfile);
			break;
		case EC_OP_PARTFILE_PAUSE:
			pfile->PauseFile();
			break;
		case EC_OP_PARTFILE_RESUME:
			pfile->ResumeFile();
			pfile->SavePartFile();
			break;
		case EC_OP_PARTFILE_STOP:
			pfile->StopFile();
			break;
		case EC_OP_PARTFILE_PRIO_SET: {
			uint8 prio = hashtag.GetFirstTagSafe()->GetInt();
			if (prio == PR_AUTO) {
				pfile->SetAutoDownPriority(1);
			} else {
				pfile->SetAutoDownPriority(0);
				pfile->SetDownPriority(prio);
			}
		} break;
		case EC_OP_PARTFILE_DELETE: {
			// Legacy multi-file cancel skips finished and hashing entries and still
			// cancels active entries later in the same packet.
			if (pfile->IsCompleted() || !CanCancelDownload(pfile->GetStatus())) {
				if (!response) {
					response = new CECPacket(EC_OP_FAILED);
					response->AddTag(CECTag(EC_TAG_STRING,
						CFormat(wxString(wxTRANSLATE("Cannot cancel a hashing or "
									     "finished download: %s"))) %
							pfile->GetFileName()));
				}
				break;
			}
			const CECTag *expectedName = hashtag.GetTagByName(EC_TAG_PARTFILE_NAME);
			const CECTag *expectedDir = hashtag.GetTagByName(EC_TAG_KNOWNFILE_PATH);
			if ((expectedName && (!expectedName->IsString() ||
						     expectedName->GetStringData() !=
							     pfile->GetFileName().GetPrintable())) ||
				(expectedDir && (!expectedDir->IsString() ||
							expectedDir->GetStringData() !=
								pfile->GetFilePath().GetPrintable()))) {
				delete response;
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("The selected download has changed or is completing. "
						    "Refresh and try again.")));
				return response;
			}
			if (thePrefs::StartNextFile() && (pfile->GetStatus() != PS_PAUSED)) {
				theApp->downloadqueue->StartNextFile(pfile);
			}
			pfile->Delete();
			break;
		}

		case EC_OP_PARTFILE_SET_CAT: {
			// A completing download reads its category's path, so an index past the list
			// must not be stored.
			const uint64 cat = hashtag.GetFirstTagSafe()->GetInt();
			if (cat >= theApp->glob_prefs->GetCatCount()) {
				if (!response) {
					response = new CECPacket(EC_OP_FAILED);
					response->AddTag(CECTag(EC_TAG_STRING,
						CFormat(wxString(wxTRANSLATE("No such category: %u"))) %
							cat));
				}
				break;
			}
			pfile->SetCategory(static_cast<uint8>(cat));
		} break;

		default:
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("OOPS! OpCode processing error!")));
			break;
		}
	}
	if (!response) {
		response = new CECPacket(EC_OP_NOOP);
	}
	return response;
}

static CECPacket *Get_EC_Response_Server_Add(const CECPacket *request)
{
	CECPacket *response = NULL;

	wxString full_addr = request->GetTagByNameSafe(EC_TAG_SERVER_ADDRESS)->GetStringData();
	wxString name = request->GetTagByNameSafe(EC_TAG_SERVER_NAME)->GetStringData();

	wxString s_ip = full_addr.Left(full_addr.Find(':'));
	wxString s_port = full_addr.Mid(full_addr.Find(':') + 1);

	long port = StrToULong(s_port);
	CServer *toadd = new CServer(port, s_ip);
	toadd->SetListName(name.IsEmpty() ? full_addr : name);

	if (theApp->AddServer(toadd, true)) {
		response = new CECPacket(EC_OP_NOOP);
	} else {
		response = new CECPacket(EC_OP_FAILED);
		// wxTRANSLATE (not _()) so the wire string stays English: the API contract
		// is English text / C-locale numbers, and webapi relays this verbatim.
		response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Server not added")));
		delete toadd;
	}

	return response;
}

static CECPacket *Get_EC_Response_Server(const CECPacket *request)
{
	CECPacket *response = NULL;
	const CECTag *srv_tag = request->GetTagByName(EC_TAG_SERVER);
	CServer *srv = 0;
	if (srv_tag) {
		srv = theApp->serverlist->GetServerByIPTCP(
			srv_tag->GetIPv4Data().IP(), srv_tag->GetIPv4Data().m_port);
		// server tag passed, but server not found
		if (!srv) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				CFormat(wxString(wxTRANSLATE("server not found: %s"))) %
					srv_tag->GetIPv4Data().StringIP()));
			return response;
		}
	}
	switch (request->GetOpCode()) {
	case EC_OP_SERVER_DISCONNECT:
		theApp->serverconnect->Disconnect();
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_SERVER_REMOVE:
		if (srv && theApp->serverlist->RemoveServer(srv, true)) {
			response = new CECPacket(EC_OP_NOOP);
		} else if (srv) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE(
					"You are connected to the server you are trying to delete. please "
					"disconnect first.")));
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("need to define server to be removed")));
		}
		break;
	case EC_OP_SERVER_CONNECT:
		if (thePrefs::GetNetworkED2K()) {
			if (srv) {
				theApp->serverconnect->ConnectToServer(srv);
				response = new CECPacket(EC_OP_NOOP);
			} else {
				theApp->serverconnect->ConnectToAnyServer();
				response = new CECPacket(EC_OP_NOOP);
			}
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("eD2k is disabled in preferences.")));
		}
		break;
	}
	if (!response) {
		response = new CECPacket(EC_OP_FAILED);
		response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("OOPS! OpCode processing error!")));
	}
	return response;
}

// Allocate + register a browse ("View Files") search ID in the shared EC search ring.
// Reuses the ed2k bottom-half allocator: a browse is just another addressable result
// set, so it draws from the same disjoint id space and LRU eviction as a normal
// search.
//
// The one invariant this file's kind reporting rests on: SearchType is cast straight
// to uint8 for EC_TAG_SEARCH_LIFECYCLE_KIND, so its members have to carry the
// EC_SEARCH_TYPE numbers -- stated where the compiler checks it, because a comment
// saying so is what let a browse nearly be given 3.
static_assert(static_cast<int>(LocalSearch) == EC_SEARCH_LOCAL,
	"SearchType and EC_SEARCH_TYPE must agree: LocalSearch");
static_assert(static_cast<int>(GlobalSearch) == EC_SEARCH_GLOBAL,
	"SearchType and EC_SEARCH_TYPE must agree: GlobalSearch");
static_assert(
	static_cast<int>(KadSearch) == EC_SEARCH_KAD, "SearchType and EC_SEARCH_TYPE must agree: KadSearch");
static_assert(static_cast<int>(BrowseSearch) == EC_SEARCH_BROWSE,
	"SearchType and EC_SEARCH_TYPE must agree: BrowseSearch");
static_assert(
	static_cast<int>(AllSearch) == EC_SEARCH_ALL, "SearchType and EC_SEARCH_TYPE must agree: AllSearch");

static uint32 AllocateBrowseSearchId();
// Undo an AllocateBrowseSearchId() whose browse never started. Drops the results and
// the registry's own bookkeeping together: RemoveResults() alone keeps one of the ring
// slots until it evicts a live search.
static void ReleaseBrowseSearchId(uint32 id);

// Reply to a browse request. Multi-search clients get the allocated search ID (and
// the echoed optimistic ref) so amuleGUI can rekey its tab; legacy clients get the
// historical empty acknowledgement.
static CECPacket *BuildBrowseReply(uint32 browseId, const CECTag *reftag)
{
	if (browseId == 0) {
		return new CECPacket(EC_OP_NOOP);
	}
	// EC_OP_STRINGS with both SEARCH_ID + SEARCH_REF is exactly what the search START
	// reply sends, so amuleGUI's CSearchListRem::HandlePacket rekeys the optimistic
	// browse tab and starts polling its progress via the same path.
	CECPacket *reply = new CECPacket(EC_OP_STRINGS);
	reply->AddTag(CECTag(EC_TAG_SEARCH_ID, browseId));
	if (reftag) {
		reply->AddTag(CECTag(EC_TAG_SEARCH_REF, static_cast<uint32>(reftag->GetInt())));
	}
	return reply;
}

static CECPacket *Get_EC_Response_Friend(const CECPacket *request, bool multiSearch)
{
	CECPacket *response = NULL;
	const CECTag *tag = request->GetTagByName(EC_TAG_FRIEND_ADD);
	if (tag) {
		const CECTag *subtag = tag->GetTagByName(EC_TAG_CLIENT);
		if (subtag) {
			CUpDownClient *client = theApp->clientlist->FindClientByECID(subtag->GetInt());
			if (client) {
				theApp->friendlist->AddFriend(CCLIENTREF(
					client, "Get_EC_Response_Friend theApp->friendlist->AddFriend"));
				response = new CECPacket(EC_OP_NOOP);
			}
		} else {
			const CECTag *hashtag = tag->GetTagByName(EC_TAG_FRIEND_HASH);
			const CECTag *iptag = tag->GetTagByName(EC_TAG_FRIEND_IP);
			const CECTag *porttag = tag->GetTagByName(EC_TAG_FRIEND_PORT);
			const CECTag *nametag = tag->GetTagByName(EC_TAG_FRIEND_NAME);
			if (hashtag && iptag && porttag && nametag) {
				theApp->friendlist->AddFriend(hashtag->GetMD4Data(),
					iptag->GetInt(),
					porttag->GetInt(),
					nametag->GetStringData());
				response = new CECPacket(EC_OP_NOOP);
			}
		}
	} else if ((tag = request->GetTagByName(EC_TAG_FRIEND_REMOVE))) {
		const CECTag *subtag = tag->GetTagByName(EC_TAG_FRIEND);
		if (subtag) {
			CFriend *Friend = theApp->friendlist->FindFriend(subtag->GetInt());
			if (Friend) {
				theApp->friendlist->RemoveFriend(Friend);
			}
			// Idempotent: the desired end state of REMOVE is "friend not in the list",
			// already true if FindFriend returned null (transient sync skew between
			// amulegui's local view and m_FriendList). Returning EC_OP_FAILED forces the GUI
			// into a resend / hang loop on a stale ECID.
			response = new CECPacket(EC_OP_NOOP);
		}
	} else if ((tag = request->GetTagByName(EC_TAG_FRIEND_FRIENDSLOT))) {
		const CECTag *subtag = tag->GetTagByName(EC_TAG_FRIEND);
		if (subtag) {
			CFriend *Friend = theApp->friendlist->FindFriend(subtag->GetInt());
			if (Friend) {
				theApp->friendlist->SetFriendSlot(Friend, tag->GetInt() != 0);
				response = new CECPacket(EC_OP_NOOP);
			}
		}
	} else if ((tag = request->GetTagByName(EC_TAG_FRIEND_SHARED))) {
		// Browse ("View Files") over EC. For a multi-search-capable client the daemon
		// allocates a real, wire-safe search ID, registers it in the ring and pins it on
		// the target client so ProcessSharedFileList files the returned listing under it;
		// the reply carries that ID, echoing the GUI's optimistic EC_TAG_SEARCH_REF, so
		// amuleGUI rekeys its browse tab. Legacy clients keep the old fire-and-forget
		// EC_OP_NOOP.
		//
		// The ID is allocated per branch, once the target peer is known and only if it has
		// no browse running -- see browseInFlightId below.
		const CECTag *reftag = tag->GetTagByName(EC_TAG_SEARCH_REF);
		// A browse failure needs the correlation token for the same reason a failed search
		// start does: amuleGUI created its optimistic browse tab before sending and has no
		// other way to tell which browse this verdict answers. "Client not found." is the
		// ordinary case -- the peer gets reaped between the user seeing the row and
		// clicking View Files.
		auto browseFailure = [reftag](const wxString &msg) {
			CECPacket *fail = new CECPacket(EC_OP_FAILED);
			fail->AddTag(CECTag(EC_TAG_STRING, msg));
			if (reftag) {
				fail->AddTag(
					CECTag(EC_TAG_SEARCH_REF, static_cast<uint32>(reftag->GetInt())));
			}
			return fail;
		};
		// A browse of a peer that is already being browsed joins that browse instead of
		// minting a second identity for it. CUpDownClient::RequestSharedFileList() declines
		// to re-ask a peer that is still answering, so a freshly allocated ID would never
		// be stamped with a lifecycle -- while PinBrowseSearchId has already repointed every
		// later status write away from the first ID, leaving it BROWSE_IN_PROGRESS with
		// nothing able to terminalize it. Returns 0 when the peer has no browse running.
		auto browseInFlightId = [](const CUpDownClient *peer) -> uint32 {
			return peer != nullptr ? theApp->browsemanager->SearchIdFor(peer) : 0;
		};
		// Same reply as a fresh browse, pointing at the browse that is really running: no
		// allocation (the second ID would be stranded), no RegisterBrowseSearch (it would
		// restamp m_searchStartTimes), no repoint, no re-request. A legacy client still gets
		// its historical EC_OP_NOOP.
		auto joinBrowse = [&](uint32 inFlightId) {
			return BuildBrowseReply(multiSearch ? inFlightId : 0, reftag);
		};
		const CECTag *subtag = tag->GetTagByName(EC_TAG_FRIEND);
		if (subtag) {
			CFriend *Friend = theApp->friendlist->FindFriend(subtag->GetInt());
			if (Friend) {
				// The linked client need not exist yet -- CFriendList::RequestSharedFileList
				// creates it -- and without one there is by definition no browse to join.
				const CClientRef &linked = Friend->GetLinkedClient();
				const uint32 inFlight =
					browseInFlightId(linked.IsLinked() ? linked.GetClient() : nullptr);
				if (inFlight) {
					response = joinBrowse(inFlight);
				} else {
					const uint32 browseId = multiSearch ? AllocateBrowseSearchId() : 0;
					// Describe the browse before the results start arriving, so
					// the search list can report it as one (kind + peer name)
					// rather than as a nameless search of the scalar kind.
					if (browseId) {
						theApp->searchlist->RegisterBrowseSearch(
							browseId, Friend->GetName(), subtag->GetInt());
					}
					const CFriendList::BrowseResult asked =
						theApp->friendlist->RequestSharedFileList(Friend, browseId);
					if (asked == CFriendList::BrowseResult::Started) {
						response = BuildBrowseReply(browseId, reftag);
					} else {
						// Nothing was asked under this id, so nothing will
						// answer or time out under it: release it, or the
						// tab it names sits pending for the whole session.
						if (browseId) {
							ReleaseBrowseSearchId(browseId);
						}
						// The callee resolves its client by hash, which can
						// find one the check above could not: that looked at
						// the record's linkage, which is empty for a friend
						// added by address. Ask again now that linking has
						// happened, so a browse already running is joined
						// rather than reported as a missing address.
						const CClientRef &nowLinked = Friend->GetLinkedClient();
						const uint32 running = browseInFlightId(
							nowLinked.IsLinked() ? nowLinked.GetClient()
									     : nullptr);
						if (asked == CFriendList::BrowseResult::AlreadyRunning &&
							running) {
							response = joinBrowse(running);
						} else {
							response = browseFailure(wxTRANSLATE(
								"No address known for that friend yet."));
						}
					}
				}
			} else {
				response = browseFailure(wxTRANSLATE("Friend not found."));
			}
		} else if ((subtag = tag->GetTagByName(EC_TAG_CLIENT))) {
			CUpDownClient *client = theApp->clientlist->FindClientByECID(subtag->GetInt());
			if (client) {
				const uint32 inFlight = browseInFlightId(client);
				if (inFlight) {
					response = joinBrowse(inFlight);
				} else {
					const uint32 browseId = multiSearch ? AllocateBrowseSearchId() : 0;
					if (browseId) {
						theApp->searchlist->RegisterBrowseSearch(
							browseId, client->GetUserName(), client->ECID());
					}
					client->PinBrowseSearchId(browseId);
					client->RequestSharedFileList();
					response = BuildBrowseReply(browseId, reftag);
				}
			} else {
				response = browseFailure(wxTRANSLATE("Client not found."));
			}
		} else {
			response = browseFailure(
				wxTRANSLATE("EC_TAG_FRIEND_SHARED requires EC_TAG_FRIEND or EC_TAG_CLIENT."));
		}
	}

	if (!response) {
		response = new CECPacket(EC_OP_FAILED);
		response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("OOPS! OpCode processing error!")));
	}
	return response;
}

namespace
{
// Global multi-search registry, shared across all EC connections (EC runs
// synchronously on the main thread, so no locking is needed). Bounds the daemon's
// retained EC searches to kMaxEcSearches, evicting the least-recently-touched --
// which also stops a still-running Kad search via RemoveResults. Legacy clients
// bypass this and keep the sentinel bucket.
constexpr std::size_t kMaxEcSearches = 20;

class CEcSearchRegistry
{
public:
	// Register a just-started search as most-recently-used and current.
	void Register(uint32 id)
	{
		Admit(id);
		m_current = id;
	}

	// Track a search for eviction without making it current: a peer browse is not a
	// search anyone would address without its id.
	void Admit(uint32 id)
	{
		Touch(id);
		while (m_lru.size() > kMaxEcSearches) {
			uint32 victim = m_lru.back();
			m_lru.pop_back();
			// Frees the result bucket and stops a still-running Kad search.
			theApp->searchlist->RemoveResults(victim);
			if (m_current == victim) {
				m_current = 0;
			}
		}
	}

	// Move an accessed search to most-recently-used.
	void Touch(uint32 id)
	{
		m_lru.remove(id);
		m_lru.push_front(id);
	}

	bool Has(uint32 id) const { return std::find(m_lru.begin(), m_lru.end(), id) != m_lru.end(); }

	// Drop id from the ring/current without touching core search state. For a search
	// this registry tracks, call alongside the caller's own unconditional
	// CSearchList::RemoveResults, instead of Close(), when the id may or may not be one
	// this registry knows about.
	void Forget(uint32 id)
	{
		m_lru.remove(id);
		if (m_current == id) {
			m_current = 0;
		}
	}

	// Most-recently-started search (0 = none); the id-less default for a connection that
	// has not started one.
	uint32 Current() const { return m_current; }

	// All active search IDs (MRU order). Used by the INC_UPDATE union poll
	// so amulegui's single result container holds every open search at once.
	const std::list<uint32> &ActiveIds() const { return m_lru; }

private:
	std::list<uint32> m_lru; // front = most-recently-used
	uint32 m_current = 0;
};

CEcSearchRegistry s_ecSearches;
} // namespace

void RegisterRestoredSearch(uint32 searchID)
{
	s_ecSearches.Register(searchID);
}

static void ReleaseBrowseSearchId(uint32 id)
{
	theApp->searchlist->RemoveResults(id);
	// Guarded like the stop path: only touch the registry for an id it tracks.
	if (s_ecSearches.Has(id)) {
		s_ecSearches.Forget(id);
	}
}

static uint32 AllocateBrowseSearchId()
{
	uint32 id = theApp->searchlist->AllocateEd2kId();
	s_ecSearches.Admit(id);
	return id;
}

uint32 CECServerSocket::DefaultSearchId() const
{
	return m_currentSearchId ? m_currentSearchId : s_ecSearches.Current();
}

static CECPacket *Get_EC_Response_Search_Results(const CECPacket *request,
	bool partial_update_active,
	std::set<uint32> &io_lastSentSearchIds,
	wxUIntPtr searchID)
{
	CECPacket *response = new CECPacket(EC_OP_SEARCH_RESULTS);

	EC_DETAIL_LEVEL detail_level = request->GetDetailLevel();
	//
	// request can contain list of queried items
	CTagSet<uint32, EC_TAG_SEARCHFILE> queryitems(request);

	// EC_TAG_FILE_REMOVED tombstoning is wired only for the EC_DETAIL_UPDATE polling
	// path, and only when the client opted into the partial-update
	// protocol at auth. The EC_DETAIL_INC_UPDATE dispatch (amulegui) takes the tagmap
	// overload below; EC_DETAIL_FULL callers are unchanged. The queryitems.empty() check
	// excludes per-ID subset queries: tombstoning is meaningful only when polling the
	// whole set.
	const bool tombstone_path =
		partial_update_active && detail_level == EC_DETAIL_UPDATE && queryitems.empty();

	// Result grouping: a caller that wants the same-hash/same-size/different-filename
	// children (the expandable tree the GUI shows) opts in by adding an empty
	// EC_TAG_SEARCH_PARENT flag to the request. Without it this path stays parents-only,
	// so amulecmd is unchanged. Children carry their parent's ECID via
	// EC_TAG_SEARCH_PARENT so the client can rebuild the tree.
	const bool want_children = request->GetTagByName(EC_TAG_SEARCH_PARENT) != nullptr;

	std::set<uint32> current_ids;

	const CSearchResultList &list = theApp->searchlist->GetSearchResults(searchID);
	CSearchResultList::const_iterator it = list.begin();
	while (it != list.end()) {
		CSearchFile *sf = *it++;
		if (!queryitems.empty() && !queryitems.count(sf->ECID())) {
			continue;
		}
		if (tombstone_path) {
			current_ids.insert(sf->ECID());
		}
		response->AddTag(CEC_SearchFile_Tag(sf, detail_level));
		if (want_children && sf->HasChildren()) {
			for (CSearchFile *sfc : sf->GetChildren()) {
				if (tombstone_path) {
					current_ids.insert(sfc->ECID());
				}
				response->AddTag(CEC_SearchFile_Tag(sfc, detail_level));
			}
		}
	}

	if (tombstone_path) {
		// One EC_TAG_FILE_REMOVED per result that was in the previous response but is no
		// longer in the daemon's searchlist -- typically because the user started a new
		// search, which clears the list. A partial-update client expects explicit deletions;
		// without these markers it sees no signal to drop the old results, so they
		// accumulate across searches.
		for (std::set<uint32>::const_iterator i = io_lastSentSearchIds.begin();
			i != io_lastSentSearchIds.end();
			++i) {
			if (!current_ids.count(*i)) {
				response->AddTag(CECTag(EC_TAG_FILE_REMOVED, *i));
			}
		}
		io_lastSentSearchIds.swap(current_ids);
	}
	return response;
}

static CECPacket *Get_EC_Response_Search_Results(CObjTagMap &tagmap, wxUIntPtr searchID)
{
	CECPacket *response = new CECPacket(EC_OP_SEARCH_RESULTS);

	const CSearchResultList &list = theApp->searchlist->GetSearchResults(searchID);
	CSearchResultList::const_iterator it = list.begin();
	while (it != list.end()) {
		CSearchFile *sf = *it++;
		CValueMap &valuemap = tagmap.GetValueMap(sf->ECID());
		response->AddTag(CEC_SearchFile_Tag(sf, EC_DETAIL_INC_UPDATE, &valuemap));
		// Add the children
		if (sf->HasChildren()) {
			const CSearchResultList &children = sf->GetChildren();
			for (size_t i = 0; i < children.size(); ++i) {
				CSearchFile *sfc = children.at(i);
				CValueMap &valuemap1 = tagmap.GetValueMap(sfc->ECID());
				response->AddTag(CEC_SearchFile_Tag(sfc, EC_DETAIL_INC_UPDATE, &valuemap1));
			}
		}
	}
	return response;
}

// Multi-search INC_UPDATE union poll (amulegui): amulegui runs every open search
// through a single result container, so emit the results of *all* active searches in
// one reply, tagging each with its EC_TAG_SEARCH_ID. Only reached for
// m_multiSearchActive clients.
//
// Enumerates CSearchList::GetKnownSearchIds() -- every search AND "View Files" browse
// tab the core holds, started by the monolithic GUI or by any EC client -- rather
// than s_ecSearches.ActiveIds(), which only ever holds EC-initiated searches. A
// monolithic-started search's results would otherwise never reach amulegui even once
// Get_EC_Response_Search_List learned to enumerate it: the two have to agree on the
// same set, or a discovered tab appears and never fills. Browses need no second
// source: every one reaches RegisterBrowseSearch before its request goes out.
//
// s_ecSearches keeps governing EC-client lifecycle and eviction only -- folding
// monolithic searches into that 20-entry LRU would let unrelated EC traffic evict,
// and so stop, a local user's own still-running Kad search.
static CECPacket *Get_EC_Response_Search_Results_Union(
	CObjTagMap &tagmap, bool partial_update_active, std::set<uint32> &io_lastSentResultIds)
{
	CECPacket *response = new CECPacket(EC_OP_SEARCH_RESULTS);
	// Incremental: unchanged fields are diffed out via the per-connection valuemap, keyed
	// by the globally-unique ECID. Safe because amulegui's container retains its items
	// across searches, so a result is never re-created from a diffed tag.
	//
	// `current_ids` is every result the client is currently believed to hold, so the
	// partial-update path below can synthesize removals by diffing against the previous
	// cycle instead of relying on absence.
	std::set<uint32> current_ids;

	auto emitOne = [&](CSearchFile *sf, uint32 sid) {
		const uint32 ecid = sf->ECID();
		current_ids.insert(ecid);
		const bool known = io_lastSentResultIds.count(ecid) != 0;
		CValueMap &valuemap = tagmap.GetValueMap(ecid);
		// The owning search ID never changes for a result, so it only has to travel once
		// per connection -- but only once removal is explicit. A legacy client deletes
		// anything missing from the reply and would then re-create the item from a later
		// diffed tag, which must still carry the ID to be attributable to a tab.
		const uint32 attribute_sid = (partial_update_active && known) ? 0 : sid;
		CEC_SearchFile_Tag tag(sf, EC_DETAIL_INC_UPDATE, &valuemap, attribute_sid);
		if (partial_update_active && known && !tag.HasChildTags()) {
			// Nothing about this result changed since the client's last view. Absence no
			// longer implies deletion for this client, so the whole tag can go. This is what
			// makes an idle search cost nothing: previously every result re-sent its envelope
			// and its search ID on every poll, forever.
			return;
		}
		response->AddTag(tag);
	};

	auto emitResultsFor = [&](uint32 sid) {
		const CSearchResultList &list = theApp->searchlist->GetSearchResults(sid);
		for (CSearchFile *sf : list) {
			emitOne(sf, sid);
			if (sf->HasChildren()) {
				for (CSearchFile *sfc : sf->GetChildren()) {
					emitOne(sfc, sid);
				}
			}
		}
	};
	// GetKnownSearchIds() covers browses too: RequestSharedFileList registers every one
	// of them, by either route, before the request goes out, and RemoveResults drops the
	// registration and the browse together.
	for (const auto &entry : theApp->searchlist->GetKnownSearchIds()) {
		emitResultsFor(entry.first);
	}

	if (partial_update_active) {
		// One EC_TAG_FILE_REMOVED per result the client was told about that the core no
		// longer holds -- a closed or evicted search, or a results list replaced by a new
		// search on the same ID. Reuses the knownfile tombstone rather than inventing a
		// second one: the meaning and the payload are identical.
		for (uint32 id : io_lastSentResultIds) {
			if (!current_ids.count(id)) {
				response->AddTag(CECTag(EC_TAG_FILE_REMOVED, id));
				// Drop the diff state with the result. ECIDs are handed out
				// monotonically so reuse is not expected, but a stale valuemap
				// would diff away the very fields a re-created result needs.
				tagmap.EraseValueMap(id);
			}
		}
		io_lastSentResultIds.swap(current_ids);
	}
	return response;
}

// Enumerates every search the core currently holds so a client that never started
// any of them locally -- a freshly (re)connected amulegui, a stateless amuleapi
// request, or a search typed into the monolithic GUI -- can discover what to ask
// about and build tabs for it. One entry per known search: EC_TAG_SEARCH_ID as the
// entry's own value, with name/kind/state as children. Only reached for
// m_multiSearchActive clients: a legacy client has no concept of more than the single
// sentinel search.
//
// Browses are enumerated here too, because a browse now carries a name, a recorded
// kind and its peer's ECID (RegisterBrowseSearch), which is exactly what lets a
// remote GUI rebuild it as a browse tab rather than a nameless search.
// RegisterBrowseSearch writing m_searchStrings is what puts them in reach of
// GetKnownSearchIds(); it is deliberate, not incidental.
//
// amuleapi decodes the two wire values written below from raw numeric literals, since
// it cannot include SearchList.h. This file can see both CSearchList's enums and the
// EC ones, so it is the one place that can catch a reorder at compile time.
static_assert(CSearchList::SEARCH_LIFECYCLE_IDLE == 0 && CSearchList::SEARCH_LIFECYCLE_RUNNING == 1 &&
		      CSearchList::SEARCH_LIFECYCLE_FINISHED == 2,
	"CSearchList::SearchLifecycleState numeric values must stay in sync with "
	"the wire values EC_TAG_SEARCH_LIFECYCLE_STATE carries and Api.cpp's "
	"SearchLifecycleStateToString decodes");
static_assert(static_cast<int>(LocalSearch) == static_cast<int>(EC_SEARCH_LOCAL) &&
		      static_cast<int>(GlobalSearch) == static_cast<int>(EC_SEARCH_GLOBAL) &&
		      static_cast<int>(KadSearch) == static_cast<int>(EC_SEARCH_KAD),
	"CSearchList::SearchType must stay numerically aligned with EC_SEARCH_TYPE "
	"since EC_TAG_SEARCH_LIFECYCLE_KIND carries a SearchType value that "
	"amuleapi's SearchKindToString (Api.cpp) decodes against EC_SEARCH_*");

static CECPacket *Get_EC_Response_Search_List()
{
	CECPacket *response = new CECPacket(EC_OP_SEARCH_LIST);

	for (const auto &known : theApp->searchlist->GetKnownSearchIds()) {
		uint32 sid = known.first;
		CECTag entry(EC_TAG_SEARCH_ID, sid);
		entry.AddTag(CECTag(EC_TAG_SEARCH_STATUS, theApp->searchlist->GetSearchBarStatusById(sid)));
		entry.AddTag(CECTag(EC_TAG_SEARCH_ED2K_ACTIVE,
			static_cast<uint8>(theApp->searchlist->HasEd2kComponent(sid))));
		entry.AddTag(CECTag(EC_TAG_SEARCH_KAD_ACTIVE,
			static_cast<uint8>(theApp->searchlist->HasKadComponent(sid))));
		// known.second is the same string GetSearchStringById(sid) would
		// look up -- already have it from this map entry, no need to re-find.
		entry.AddTag(EC_TAG_SEARCH_NAME, known.second);
		// The start parameters, so a client adopting the listing can rebuild the search form
		// from what the search was started with. Absent for a browse or a restore without a
		// recorded form.
		if (const CSearchList::CSearchParams *params = theApp->searchlist->GetSearchParams(sid)) {
			if (!params->typeText.IsEmpty()) {
				entry.AddTag(EC_TAG_SEARCH_FILE_TYPE, params->typeText);
			}
			if (!params->extension.IsEmpty()) {
				entry.AddTag(EC_TAG_SEARCH_EXTENSION, params->extension);
			}
			entry.AddTag(EC_TAG_SEARCH_MIN_SIZE, static_cast<uint64_t>(params->minSize));
			entry.AddTag(EC_TAG_SEARCH_MAX_SIZE, static_cast<uint64_t>(params->maxSize));
			entry.AddTag(EC_TAG_SEARCH_AVAILABILITY, static_cast<uint32_t>(params->availability));
			entry.AddTag(
				EC_TAG_SEARCH_MIN_BITRATE, static_cast<uint64_t>(params->minBitrateKbps));
			entry.AddTag(EC_TAG_SEARCH_MIN_LENGTH, static_cast<uint64_t>(params->minLength));
			if (!params->codec.empty()) {
				entry.AddTag(EC_TAG_SEARCH_CODEC, params->codec);
			}
			if (!params->title.empty()) {
				entry.AddTag(EC_TAG_SEARCH_TITLE, params->title);
			}
			if (!params->album.empty()) {
				entry.AddTag(EC_TAG_SEARCH_ALBUM, params->album);
			}
			if (!params->artist.empty()) {
				entry.AddTag(EC_TAG_SEARCH_ARTIST, params->artist);
			}
		}
		// A browse also carries the peer it is listing: without it a remote GUI cannot
		// build a browse tab at all, since a tab with no ecid is by definition not a
		// browse (CSearchListCtrl::IsBrowse).
		const uint32 browsePeer = theApp->searchlist->GetBrowsePeerEcid(sid);
		if (browsePeer) {
			entry.AddTag(CECTag(EC_TAG_CLIENT, browsePeer));
		}
		entry.AddTag(EC_TAG_SEARCH_LIFECYCLE_KIND,
			static_cast<uint64_t>(
				static_cast<uint8>(theApp->searchlist->GetSearchLifecycleKindById(sid))));
		entry.AddTag(EC_TAG_SEARCH_LIFECYCLE_STATE,
			static_cast<uint64_t>(
				static_cast<uint8>(theApp->searchlist->GetSearchLifecycleStateById(sid))));
		// How many hits this search is holding. A client that adopts the whole listing and
		// fetches results per tab on activation has no other way to label a tab it has not
		// opened yet -- and eagerly fetching every search's results to learn one integer
		// each is what the lazy fetch avoids.
		entry.AddTag(CECTag(EC_TAG_SEARCH_RESULT_COUNT,
			static_cast<uint32>(theApp->searchlist->GetSearchResults(sid).size())));
		// And the percent, so a client discovering a *running* search reports the daemon's
		// real ramp from first sight rather than 0 until the next poll. Both tags are
		// already emitted on the per-id progress reply.
		entry.AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_PERCENT,
			theApp->searchlist->GetSearchLifecyclePercentById(sid)));
		response->AddTag(entry);
	}

	return response;
}

// Emit one search's progress into `out`: the reply packet itself for a request naming
// a single EC_TAG_SEARCH_ID, or one child entry per search for the union form below.
// Both callers share this function so the two shapes cannot drift.
//
// A browse ("View Files") ID is not a CSearchList search: report its lifecycle from
// the persisted browse state (browsing / finished / failed) plus the bar, keyed by
// search ID, and the running result count. Reading the persisted state -- rather than
// the browsing client, which is transient and, for a browse that fails on disconnect,
// reaped before the next poll -- means the terminal "failed" still reaches amuleGUI
// so its tab marker flips. EC_TAG_SEARCH_BROWSE_STATUS is the discriminator.
//
// EC_TAG_SEARCH_STATUS MUST be added first in both branches: the GUI reads the
// reply's (or the entry's) first tag via GetFirstTagSafe.
static void AppendSearchProgress(CECTag &out, wxUIntPtr sid)
{
	if (theApp->browsemanager->Has(static_cast<uint32>(sid))) {
		const browse::State bstate = theApp->browsemanager->StateOf(static_cast<uint32>(sid));
		const uint8 browseStatus =
			static_cast<uint8>(bstate == browse::State::InProgress ? BROWSE_IN_PROGRESS
					   : bstate == browse::State::Finished ? BROWSE_FINISHED
									       : BROWSE_FAILED);
		// Bar value (0..100 running, 0xffff done/failed) so amuleGUI drives the browse
		// tab's gauge via the same UpdateSearchProgress path as a search.
		const uint16 bar = static_cast<uint16>(theApp->searchlist->GetSearchBarStatusById(sid));
		out.AddTag(CECTag(EC_TAG_SEARCH_STATUS, bar));
		out.AddTag(CECTag(EC_TAG_SEARCH_BROWSE_STATUS, browseStatus));
		out.AddTag(CECTag(EC_TAG_SEARCH_ID, static_cast<uint32>(sid)));
		// The peer's nickname, for a browse. Same tag and same source as the search list's,
		// so a client polling progress can name what it is reporting on without a second
		// round trip for the list.
		out.AddTag(EC_TAG_SEARCH_NAME, theApp->searchlist->GetSearchStringById(sid));
		out.AddTag(CECTag(EC_TAG_SEARCH_RESULT_COUNT,
			static_cast<uint32>(theApp->searchlist->GetSearchResults(sid).size())));
		// Also emit the standard lifecycle tags, mapped from the browse status, so amuleapi
		// consumes a browse through their existing SEARCH_PROGRESS handling with
		// no special-casing: browsing -> RUNNING, finished/failed -> FINISHED. Percent is
		// the dir-based bar value.
		const bool browsing = browseStatus == BROWSE_IN_PROGRESS;
		out.AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_STATE,
			static_cast<uint8>(browsing ? CSearchList::SEARCH_LIFECYCLE_RUNNING
						    : CSearchList::SEARCH_LIFECYCLE_FINISHED)));
		out.AddTag(CECTag(
			EC_TAG_SEARCH_LIFECYCLE_PERCENT, static_cast<uint8>(bar == 0xffff ? 100 : bar)));
		return;
	}
	// Per-ID lifecycle. STATE / PERCENT / RESULT_COUNT are addressed by the
	// search ID.
	const CSearchList::SearchLifecycleState st = theApp->searchlist->GetSearchLifecycleStateById(sid);
	const uint8 pct = theApp->searchlist->GetSearchLifecyclePercentById(sid);
	// EC_TAG_SEARCH_STATUS: the overloaded sentinel the GUI decodes in
	// Search_Update_Progress -- a finished Kad search reports 0xfffe (clears the "!"
	// marker and resets the bar), a finished ed2k search 0xffff, otherwise the running
	// percent. Shared with the monolithic bar.
	out.AddTag(CECTag(EC_TAG_SEARCH_STATUS, theApp->searchlist->GetSearchBarStatusById(sid)));
	// Echo the ID so the client can confirm which search this is for.
	out.AddTag(CECTag(EC_TAG_SEARCH_ID, static_cast<uint32>(sid)));
	// ...and the query it was started with, so a progress reply is readable on its own:
	// a client that polls progress per tab should not have to fetch the list as well
	// just to label it.
	out.AddTag(EC_TAG_SEARCH_NAME, theApp->searchlist->GetSearchStringById(sid));
	out.AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_STATE, static_cast<uint8>(st)));
	// Per-id kind (not the scalar): a multi-search client polls each tab by id and needs
	// THIS search's real type, e.g. to enable the Kad-only "More" button on the right
	// tab.
	out.AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_KIND,
		static_cast<uint8>(theApp->searchlist->GetSearchLifecycleKindById(sid))));
	out.AddTag(CECTag(EC_TAG_SEARCH_RESULT_COUNT,
		static_cast<uint32>(theApp->searchlist->GetSearchResults(sid).size())));
	out.AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_PERCENT, pct));
	out.AddTag(CECTag(EC_TAG_SEARCH_ED2K_ACTIVE,
		static_cast<uint8>(theApp->searchlist->HasEd2kComponent(static_cast<uint32>(sid)))));
	out.AddTag(CECTag(EC_TAG_SEARCH_KAD_ACTIVE,
		static_cast<uint8>(theApp->searchlist->HasKadComponent(static_cast<uint32>(sid)))));
}

// Progress for every search this connection could hold a tab for, one child per
// search, so a client with N open tabs polls once instead of N times.
//
// Enumerates searches *and* browse ids -- unlike Get_EC_Response_Search_List, which is
// deliberately narrow because it drives tab *discovery*. Nothing is discovered here:
// a client only ever looks up ids it already has tabs for.
//
// There is no EC_TAG_SEARCH_EXPIRED in the union. The per-id form needs it because a
// reply about one id is otherwise indistinguishable from silence; here the whole set
// is present, so a client treats any tab whose id is absent as expired -- which also
// catches an LRU eviction the per-id form only notices when it polls that id.
static CECPacket *Get_EC_Response_Search_Progress_Union(const CECPacket *request)
{
	CECPacket *response = new CECPacket(EC_OP_SEARCH_PROGRESS);

	// The ids the client is actually tracking, when it names them. It costs nothing to
	// carry and it keeps the LRU meaning what it meant before: Touch marks the searches
	// a client still has open. Touching everything the daemon holds would make an
	// abandoned search as protected as a live tab.
	std::vector<uint32> wanted;
	for (const CECTag &tag : *request) {
		if (tag.GetTagName() == EC_TAG_SEARCH_ID) {
			wanted.push_back(static_cast<uint32>(tag.GetInt()));
		}
	}

	auto emitOne = [&](wxUIntPtr sid) {
		// Same guard as the per-id path: Touch() on an id the registry does not
		// know would silently insert it, growing the ring past kMaxEcSearches.
		if (s_ecSearches.Has(static_cast<uint32>(sid))) {
			s_ecSearches.Touch(static_cast<uint32>(sid));
		}
		CECTag entry(EC_TAG_SEARCH_ID, static_cast<uint32>(sid));
		AppendSearchProgress(entry, sid);
		response->AddTag(entry);
	};

	if (!wanted.empty()) {
		// Answer about the ids the client named, resolving each exactly as the per-id form
		// does. Deliberately NOT a walk of the daemon's own maps filtered by these ids: a
		// Kad search is addressed by an id with the high bit set, which is not the key
		// those maps are stored under, so filtering silently dropped every Kad search and
		// the client read that as expiry.
		for (uint32 want : wanted) {
			// The gate the per-id path uses -- the core's own knowledge, which covers
			// browse ids too (see IsKnownSearchId). An id that fails it is left out, and
			// its absence is how the client learns it expired.
			if (want == 0 || !theApp->searchlist->IsKnownSearchId(want)) {
				continue;
			}
			emitOne(want);
		}
		return response;
	}

	// No ids named: report everything the daemon holds. Used by a stateless caller that
	// has no tracked set to enumerate. Browses included; see the union poll above.
	for (const auto &known : theApp->searchlist->GetKnownSearchIds()) {
		emitOne(known.first);
	}

	return response;
}

static CECPacket *Get_EC_Response_Search_Results_Download(const CECPacket *request)
{
	bool allFound = true;
	for (CECPacket::const_iterator it = request->begin(); it != request->end(); ++it) {
		const CECTag &tag = *it;
		// Read the category by name (both amulegui and amuleapi send it as
		// EC_TAG_PARTFILE_CAT) rather than "first child", so an optional EC_TAG_SEARCHFILE
		// selector below can ride alongside it.
		uint8 category = 0;
		if (const CECTag *catTag = tag.GetTagByName(EC_TAG_PARTFILE_CAT)) {
			category = catTag->GetInt();
		}
		// Issue #431: an optional EC_TAG_SEARCHFILE child carries a search result's ECID,
		// selecting one specific same-hash/different-name grouped result so it downloads
		// under that chosen filename. Without it, download the first result matching the
		// hash (the parent) -- the unchanged behaviour.
		if (const CECTag *ecidTag = tag.GetTagByName(EC_TAG_SEARCHFILE)) {
			allFound &= theApp->searchlist->AddFileToDownloadByEcid(ecidTag->GetInt(), category);
		} else {
			allFound &= theApp->searchlist->AddFileToDownloadByHash(tag.GetMD4Data(), category);
		}
	}
	if (allFound) {
		return new CECPacket(EC_OP_STRINGS);
	}
	// Answering success here let a client report a download that never happened, e.g. one
	// promoted from a search that had already been closed.
	CECPacket *response = new CECPacket(EC_OP_FAILED);
	response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No open search holds this result.")));
	return response;
}

static CECPacket *Get_EC_Response_Search_Stop(const CECPacket *request, bool multiSearch, uint32 defaultSid)
{
	CECPacket *reply = new CECPacket(EC_OP_MISC_DATA);
	if (multiSearch) {
		// Per-ID stop. No ID means defaultSid. Gate on the core's own
		// knowledge (CSearchList::IsKnownSearchId), not s_ecSearches: a monolithic-started
		// search is known to the core but was never Register()'d into that EC-only
		// registry, so gating on the registry alone silently no-ops both Stop and Close
		// for it.
		const CECTag *idTag = request->GetTagByName(EC_TAG_SEARCH_ID);
		uint32 sid = idTag ? static_cast<uint32>(idTag->GetInt()) : defaultSid;
		if (sid != 0 && theApp->searchlist->IsKnownSearchId(sid)) {
			if (request->GetTagByName(EC_TAG_SEARCH_CLOSE)) {
				// Tab close: stop activity, free results, drop from the ring. Free the
				// core's state unconditionally -- that is what actually stops a running Kad
				// search and erases the per-id maps, including m_searchStrings, which is
				// what stops the search reappearing as a discovered tab. Only touch the
				// registry's own bookkeeping for a search it tracks.
				theApp->searchlist->RemoveResults(sid);
				if (s_ecSearches.Has(sid)) {
					s_ecSearches.Forget(sid);
				}
			} else {
				// Stop button: halt activity but keep the results.
				theApp->searchlist->StopSearchById(sid);
			}
		}
	} else {
		theApp->searchlist->StopSearch();
	}
	return reply;
}

static CECPacket *Get_EC_Response_Search_Request_More(
	const CECPacket *request, bool multiSearch, uint32 defaultSid)
{
	// "More" button (Kad-only): re-ask already-queried peers for a wider result
	// frontier for one search. RequestMoreResults logs what actually happened,
	// and that line is forwarded back over EC; the reply carries the other half,
	// whether a LATER press could still widen the search.
	CECPacket *reply = new CECPacket(EC_OP_MISC_DATA);
	// Per-ID. No ID means defaultSid. Gate on the core's own
	// knowledge, not s_ecSearches -- see Get_EC_Response_Search_Stop: a
	// monolithic-started Kad search's "More results" would otherwise do nothing.
	const CECTag *idTag = request->GetTagByName(EC_TAG_SEARCH_ID);
	uint32 sid = idTag ? static_cast<uint32>(idTag->GetInt()) : (multiSearch ? defaultSid : 0);
	bool reaskable = false;
	if (sid != 0 && (!multiSearch || theApp->searchlist->IsKnownSearchId(sid))) {
		reaskable = theApp->searchlist->RequestMoreResults(sid);
	}
	// Emitted on BOTH paths, including the unknown-id early-out above, which leaves it
	// false -- a search the core does not hold is terminal by definition. That way an
	// absent tag means exactly one thing: a daemon older than this reply, whose answer
	// is unknown rather than "exhausted".
	reply->AddTag(CECTag(EC_TAG_SEARCH_MORE_REASKABLE, static_cast<uint8>(reaskable ? 1 : 0)));
	// Echo which search the verdict is about. The request may not have named one, and a
	// client with several tabs open cannot attribute a bare reply to any of them -- the
	// replies are not correlated any other way.
	if (sid != 0) {
		reply->AddTag(CECTag(EC_TAG_SEARCH_ID, sid));
	}
	return reply;
}

static CECPacket *Get_EC_Response_Search(const CECPacket *request, bool multiSearch, uint32 &o_startedId)
{
	wxString response;

	const CEC_Search_Tag *search_request =
		static_cast<const CEC_Search_Tag *>(request->GetFirstTagSafe());

	CSearchList::CSearchParams params;
	params.searchString = search_request->SearchText();
	params.typeText = search_request->SearchFileType();
	params.extension = search_request->SearchExt();
	params.minSize = search_request->MinSize();
	params.maxSize = search_request->MaxSize();
	params.availability = search_request->Avail();
	params.minBitrateKbps = static_cast<uint32_t>(search_request->MinBitrate());
	params.minLength = static_cast<uint32_t>(search_request->MinLength());
	params.codec = search_request->Codec();
	params.title = search_request->Title();
	params.album = search_request->Album();
	params.artist = search_request->Artist();

	EC_SEARCH_TYPE search_type = search_request->SearchType();
	uint32 op = EC_OP_FAILED;
	uint32 search_id = 0xffffffff;
	bool started = false;

	if (search_type == EC_SEARCH_WEB) {
		response = wxTRANSLATE("WebSearch from remote interface makes no sense.");
	} else if (search_request->MinBitrate() > SEARCH_MAX_MIN_BITRATE_KBPS ||
		   search_request->MinLength() > SEARCH_MAX_MIN_DURATION_SECONDS) {
		response = wxTRANSLATE("Invalid media search filter.");
	} else if (search_type == EC_SEARCH_BROWSE) {
		// Reported by the daemon, never accepted here: a browse is started by
		// EC_OP_FRIEND, and the mapping below would otherwise fall through its final
		// ternary and quietly start a local search.
		response = wxTRANSLATE("A browse is not a search that can be started.");
	} else {
		SearchType core_search_type = (search_type == EC_SEARCH_GLOBAL) ? GlobalSearch
					      : (search_type == EC_SEARCH_KAD)  ? KadSearch
					      : (search_type == EC_SEARCH_ALL)  ? AllSearch
										: LocalSearch;

		if (multiSearch) {
			// The core replaces an in-flight eD2k search only after validating the
			// new request; a failed START leaves the existing search running.
			// The daemon allocates the ID (no sentinel): ed2k gets a bottom-half ID; a Kad
			// search self-allocates a top-half ID inside StartNewSearch, which overwrites
			// this seed and we read the real ID back.
			search_id = theApp->searchlist->AllocateEd2kId();
		} else {
			// Legacy single-search sentinel path (unchanged): wipe the one
			// bucket and reuse 0xffffffff.
			theApp->searchlist->RemoveResults(0xffffffff);
			search_id = 0xffffffff;
		}

		wxString error = theApp->searchlist->StartNewSearch(&search_id, core_search_type, params);
		if (!error.IsEmpty()) {
			response = error;
		} else {
			response = wxTRANSLATE("Search in progress. Refetch results in a moment!");
			op = EC_OP_STRINGS;
			started = true;
			if (multiSearch) {
				// Register whatever ID the core settled on (the Kad ID for a Kad
				// search) as most-recently-used + current, evicting the
				// least-recently-used search if over the ring's cap.
				s_ecSearches.Register(search_id);
				o_startedId = search_id;
			}
		}
	}

	CECPacket *reply = new CECPacket(op);
	// error or search in progress
	reply->AddTag(CECTag(EC_TAG_STRING, response));
	if (multiSearch && started) {
		// Hand the daemon-allocated ID back so the client can address this
		// search.
		reply->AddTag(CECTag(EC_TAG_SEARCH_ID, search_id));
		reply->AddTag(CECTag(EC_TAG_SEARCH_ED2K_ACTIVE,
			static_cast<uint8>(theApp->searchlist->HasEd2kComponent(search_id))));
		reply->AddTag(CECTag(EC_TAG_SEARCH_KAD_ACTIVE,
			static_cast<uint8>(theApp->searchlist->HasKadComponent(search_id))));
	}
	if (multiSearch) {
		// Echo the client's correlation token (if any) on BOTH outcomes, not just success:
		// the client created its optimistic tab before sending and has no other way to tell
		// which start this verdict answers. On failure it needs the token to drop that
		// phantom tab and release the discovery deferral -- otherwise the id sits in
		// m_pendingSearchStarts until the user happens to close exactly that tab, with an
		// EC_OP_SEARCH_LIST round trip every tick and discovery off in the meantime.
		const CECTag *ref = request->GetTagByName(EC_TAG_SEARCH_REF);
		if (ref) {
			reply->AddTag(CECTag(EC_TAG_SEARCH_REF, static_cast<uint32>(ref->GetInt())));
		}
	}

	return reply;
}

static CECPacket *Get_EC_Response_Set_SharedFile_Prio(const CECPacket *request)
{
	CECPacket *response = new CECPacket(EC_OP_NOOP);
	for (CECPacket::const_iterator it = request->begin(); it != request->end(); ++it) {
		const CECTag &tag = *it;
		CMD4Hash hash = tag.GetMD4Data();
		uint8 prio = tag.GetFirstTagSafe()->GetInt();
		CKnownFile *cur_file = theApp->sharedfiles->GetFileByID(hash);
		if (!cur_file) {
			continue;
		}
		if (prio == PR_AUTO) {
			cur_file->SetAutoUpPriority(1);
			cur_file->UpdateAutoUpPriority();
		} else {
			cur_file->SetAutoUpPriority(0);
			cur_file->SetUpPriority(prio);
		}
		Notify_SharedFilesUpdateItem(cur_file);
	}

	return response;
}

void CPartFile_Encoder::Encode(CECTag *parent)
{
	// Source part frequencies
	CKnownFile_Encoder::Encode(parent);

	// Gaps
	const CGapList &gaplist = m_PartFile()->GetGapList();
	const size_t gap_list_size = gaplist.size();
	ArrayOfUInts64 gaps;
	gaps.reserve(gap_list_size * 2);

	for (CGapList::const_iterator curr_pos = gaplist.begin(); curr_pos != gaplist.end(); ++curr_pos) {
		gaps.push_back(curr_pos.start());
		gaps.push_back(curr_pos.end());
	}

	int gap_enc_size = 0;
	bool changed;
	const uint8 *gap_enc_data = m_gap_status.Encode(gaps, gap_enc_size, changed);
	if (changed) {
		parent->AddTag(CECTag(EC_TAG_PARTFILE_GAP_STATUS, gap_enc_size, (void *)gap_enc_data));
	}
	delete[] gap_enc_data;

	// Requested blocks
	ArrayOfUInts64 req_buffer;
	const CPartFile::CReqBlockPtrList &requestedblocks = m_PartFile()->GetRequestedBlockList();
	CPartFile::CReqBlockPtrList::const_iterator curr_pos2 = requestedblocks.begin();

	for (; curr_pos2 != requestedblocks.end(); ++curr_pos2) {
		Requested_Block_Struct *block = *curr_pos2;
		req_buffer.push_back(block->StartOffset);
		req_buffer.push_back(block->EndOffset);
	}
	int req_enc_size = 0;
	const uint8 *req_enc_data = m_req_status.Encode(req_buffer, req_enc_size, changed);
	if (changed) {
		parent->AddTag(CECTag(EC_TAG_PARTFILE_REQ_STATUS, req_enc_size, (void *)req_enc_data));
	}
	delete[] req_enc_data;

	// Source names -- first count occurrence of all source names
	CECEmptyTag sourceNames(EC_TAG_PARTFILE_SOURCE_NAMES);
	typedef std::map<wxString, int> strIntMap;
	strIntMap nameMap;
	const CPartFile::SourceSet &sources = m_PartFile()->GetSourceList();
	for (CPartFile::SourceSet::const_iterator it = sources.begin(); it != sources.end(); ++it) {
		const CClientRef &cur_src = *it;
		if (cur_src.GetRequestFile() != m_file || cur_src.GetClientFilename().Length() == 0) {
			continue;
		}
		const wxString &name = cur_src.GetClientFilename();
		strIntMap::iterator itm = nameMap.find(name);
		if (itm == nameMap.end()) {
			nameMap[name] = 1;
		} else {
			itm->second++;
		}
	}
	// Go through our last list
	for (SourcenameItemMap::iterator it1 = m_sourcenameItemMap.begin();
		it1 != m_sourcenameItemMap.end();) {
		SourcenameItemMap::iterator it2 = it1++;
		strIntMap::iterator itm = nameMap.find(it2->second.name);
		if (itm == nameMap.end()) {
			// name doesn't exist anymore, tell client to forget it
			CECTag tag(EC_TAG_PARTFILE_SOURCE_NAMES, it2->first);
			tag.AddTag(CECIntTag(EC_TAG_PARTFILE_SOURCE_NAMES_COUNTS, 0));
			sourceNames.AddTag(tag);
			// and forget it
			m_sourcenameItemMap.erase(it2);
		} else {
			// update count if it changed
			if (it2->second.count != itm->second) {
				CECTag tag(EC_TAG_PARTFILE_SOURCE_NAMES, it2->first);
				tag.AddTag(CECIntTag(EC_TAG_PARTFILE_SOURCE_NAMES_COUNTS, itm->second));
				sourceNames.AddTag(tag);
				it2->second.count = itm->second;
			}
			// remove it from nameMap so that only new names are left there
			nameMap.erase(itm);
		}
	}
	// Add new names
	for (strIntMap::iterator it3 = nameMap.begin(); it3 != nameMap.end(); ++it3) {
		int id = ++m_sourcenameID;
		CECIntTag tag(EC_TAG_PARTFILE_SOURCE_NAMES, id);
		tag.AddTag(CECTag(EC_TAG_PARTFILE_SOURCE_NAMES, it3->first));
		tag.AddTag(CECIntTag(EC_TAG_PARTFILE_SOURCE_NAMES_COUNTS, it3->second));
		sourceNames.AddTag(tag);
		// remember it
		m_sourcenameItemMap[id] = SourcenameItem(it3->first, it3->second);
	}
	if (sourceNames.HasChildTags()) {
		parent->AddTag(sourceNames);
	}
}

void CPartFile_Encoder::ResetEncoder()
{
	CKnownFile_Encoder::ResetEncoder();
	m_gap_status.ResetEncoder();
	m_req_status.ResetEncoder();
}

void CKnownFile_Encoder::Encode(CECTag *parent)
{
	// Source part frequencies. Reference to the availability list.
	const ArrayOfUInts16 &list = m_file->IsPartFile()
					     ? static_cast<const CPartFile *>(m_file)->m_SrcpartFrequency
					     : m_file->m_AvailPartFrequency;
	// Don't add tag if available parts aren't populated yet.
	if (!list.empty()) {
		int part_enc_size;
		bool changed;
		const uint8 *part_enc_data = m_enc_data.Encode(list, part_enc_size, changed);
		if (changed) {
			parent->AddTag(CECTag(EC_TAG_PARTFILE_PART_STATUS, part_enc_size, part_enc_data));
		}
		delete[] part_enc_data;
	}
}

static CECPacket *GetStatsGraphs(const CECPacket *request)
{
	CECPacket *response = NULL;

	switch (request->GetDetailLevel()) {
	case EC_DETAIL_WEB:
	case EC_DETAIL_FULL: {
		double dTimestamp = 0.0;
		if (request->GetTagByName(EC_TAG_STATSGRAPH_LAST) != NULL) {
			dTimestamp = request->GetTagByName(EC_TAG_STATSGRAPH_LAST)->GetDoubleData();
		}
		uint16 nScale = request->GetTagByNameSafe(EC_TAG_STATSGRAPH_SCALE)->GetInt();
		uint16 nMaxPoints = request->GetTagByNameSafe(EC_TAG_STATSGRAPH_WIDTH)->GetInt();
		uint32 *graphData = NULL;
		uint32 *connData = NULL;
		uint64 sessionDl = 0, sessionUl = 0, sessionKad = 0;
		double sessionTimespan = 0.0;
		unsigned int numPoints = theApp->m_statistics->GetHistoryForGui(nMaxPoints,
			(double)nScale,
			&dTimestamp,
			&graphData,
			&connData,
			sessionDl,
			sessionUl,
			sessionKad,
			sessionTimespan);
		if (numPoints) {
			response = new CECPacket(EC_OP_STATSGRAPHS);
			response->AddTag(
				CECTag(EC_TAG_STATSGRAPH_DATA, 4 * numPoints * sizeof(uint32), graphData));
			// Per-point active uploads / active downloads. Older
			// amulegui builds simply ignore the unknown tag.
			response->AddTag(CECTag(
				EC_TAG_STATSGRAPH_DATA_CONN, 2 * numPoints * sizeof(uint32), connData));
			delete[] graphData;
			delete[] connData;
			// Latest session totals -- let amulegui compute the same kBytesReceived /
			// sTimestamp session average monolithic shows, instead of falling back to a
			// GUI-local integral.
			response->AddTag(CECTag(EC_TAG_STATSGRAPH_SESSION_DL, sessionDl));
			response->AddTag(CECTag(EC_TAG_STATSGRAPH_SESSION_UL, sessionUl));
			response->AddTag(CECTag(EC_TAG_STATSGRAPH_SESSION_KAD, sessionKad));
			response->AddTag(CECTag(EC_TAG_STATSGRAPH_SESSION_TIMESPAN, sessionTimespan));
			// How deep we can actually answer at the requested scale, so the client can cap
			// its next request instead of guessing. Over-asking gets a record repeated rather
			// than an error, and without timestamps on the wire the client cannot see it.
			response->AddTag(
				CECTag(EC_TAG_STATSGRAPH_DEPTH, (uint16)CStatistics::GetPointsPerRange()));
			response->AddTag(CECTag(EC_TAG_STATSGRAPH_LAST, dTimestamp));
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No points for graph.")));
		}
		break;
	}
	case EC_DETAIL_INC_UPDATE:
	case EC_DETAIL_UPDATE:
	case EC_DETAIL_CMD:
		// No graphs
		response = new CECPacket(EC_OP_FAILED);
		response->AddTag(CECTag(
			EC_TAG_STRING, wxTRANSLATE("Your client is not configured for this detail level.")));
		break;
	}
	if (!response) {
		response = new CECPacket(EC_OP_FAILED);
		// Unknown reason
	}

	return response;
}

CECPacket *CECServerSocket::ProcessRequest2(const CECPacket *request)
{

	if (!request) {
		return 0;
	}

	CECPacket *response = NULL;

	switch (request->GetOpCode()) {
	// Misc commands
	case EC_OP_SHUTDOWN:
		if (!theApp->IsOnShutDown()) {
			response = new CECPacket(EC_OP_NOOP);
			AddLogLineC(_("External Connection: shutdown requested"));
#ifndef AMULE_DAEMON
			{
				wxCloseEvent evt;
				evt.SetCanVeto(false);
				theApp->ShutDown(evt);
			}
#else
			theApp->ExitMainLoop();
#endif
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Already shutting down.")));
		}
		break;
	case EC_OP_ADD_LINK: {
		// Aggregate the per-link results into a single response: every iteration used to
		// overwrite the previous one, so a batch of N-1 successes followed by one failure
		// looked like a total failure, and vice versa.
		int successCount = 0;
		int failCount = 0;
		for (CECPacket::const_iterator it = request->begin(); it != request->end(); ++it) {
			const CECTag &tag = *it;
			wxString link = tag.GetStringData();
			int category = 0;
			const CECTag *cattag = tag.GetTagByName(EC_TAG_PARTFILE_CAT);
			if (cattag) {
				category = cattag->GetInt();
			}
			AddLogLineC(CFormat(_("ExternalConn: adding link '%s'.")) % link);
			if (theApp->downloadqueue->AddLink(link, category)) {
				++successCount;
			} else {
				// Per-link error reasons are already printed by AddLink().
				++failCount;
			}
		}
		if (failCount == 0) {
			response = new CECPacket(EC_OP_NOOP);
		} else if (successCount == 0) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("Invalid link or already on list.")));
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				CFormat(wxString(
					wxTRANSLATE("%d of %d links failed (invalid or already on list)."))) %
					failCount % (failCount + successCount)));
		}
		break;
	}
	// Status requests
	case EC_OP_STAT_REQ:
		response = Get_EC_Response_StatRequest(request, m_LoggerAccess);
		response->AddTag(CEC_ConnState_Tag(request->GetDetailLevel()));
		break;
	case EC_OP_VERSION_CHECK:
		// On-demand version check trigger (amuleapi's POST /version/check).
		// Fire-and-forget: StartVersionCheck() kicks off the async fetch and the result is
		// relayed later via the stats response. EC_OP_NOOP = accepted; EC_OP_FAILED =
		// throttled or compiled out.
#ifdef ENABLE_VERSION_CHECK
		if (theApp->StartVersionCheck()) {
			response = new CECPacket(EC_OP_NOOP);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(
				EC_TAG_STRING, wxTRANSLATE("Version check throttled; try again shortly.")));
		}
#else
		response = new CECPacket(EC_OP_FAILED);
		response->AddTag(
			CECTag(EC_TAG_STRING, wxTRANSLATE("Version check is not available on this daemon.")));
#endif
		break;
	case EC_OP_GET_CONNSTATE:
		response = new CECPacket(EC_OP_MISC_DATA);
		response->AddTag(CEC_ConnState_Tag(request->GetDetailLevel()));
		break;
	case EC_OP_GET_SHARED_FILES:
		if (request->GetDetailLevel() == EC_DETAIL_FULL &&
			CTagSet<uint32, EC_TAG_KNOWNFILE>(request).empty() &&
			(m_my_flags & EC_FLAG_UTF8_NUMBERS) && (m_my_flags & EC_FLAG_LARGE_TAG_COUNT)) {
			// Per-file bytes cache: a daemon-wide map<ECID, bytes> keyed off
			// CKnownFile::s_globalEcGen, rebuilding only entries whose gen advanced since last
			// use. Concatenated and written through the connection's socket with the same
			// per-connection compression WritePacket uses.
			std::vector<CKnownFile *> snapshot;
			theApp->sharedfiles->CopyFileList(snapshot);
			std::vector<CECFullResponseCache::FileRef> refs;
			refs.reserve(snapshot.size());
			for (size_t i = 0; i < snapshot.size(); ++i) {
				if (!snapshot[i])
					continue;
				CECFullResponseCache::FileRef r;
				r.file = snapshot[i];
				r.ecid = snapshot[i]->ECID();
				r.gen = snapshot[i]->GetECGen();
				refs.push_back(r);
			}
			std::vector<std::shared_ptr<const std::vector<unsigned char>>> blobs =
				s_sharedFilesFullCache.GetBlobs(refs);
			s_sharedFilesFullCache.PruneOutsideOf(refs);
			SendCachedBodyResponse(EC_OP_SHARED_FILES, blobs);
			return NULL;
		}
		if (request->GetDetailLevel() != EC_DETAIL_INC_UPDATE) {
			response = Get_EC_Response_FileList<CKnownFile, CEC_SharedFile_Tag, EC_TAG_KNOWNFILE>(
				request,
				EC_OP_SHARED_FILES,
				*theApp->sharedfiles,
				m_FileEncoder,
				m_lastEcGenSeenShared,
				m_partialUpdateActive,
				m_lastSentSharedFileIds,
				m_sentWithDetailIdsShared);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("Use GET_UPDATE for incremental detail.")));
		}
		break;
	case EC_OP_GET_DLOAD_QUEUE:
		if (request->GetDetailLevel() == EC_DETAIL_FULL &&
			CTagSet<uint32, EC_TAG_PARTFILE>(request).empty() &&
			(m_my_flags & EC_FLAG_UTF8_NUMBERS) && (m_my_flags & EC_FLAG_LARGE_TAG_COUNT)) {
			std::vector<CPartFile *> snapshot;
			theApp->downloadqueue->CopyFileList(snapshot);
			std::vector<CECFullResponseCache::FileRef> refs;
			refs.reserve(snapshot.size());
			for (size_t i = 0; i < snapshot.size(); ++i) {
				if (!snapshot[i])
					continue;
				CECFullResponseCache::FileRef r;
				r.file = snapshot[i];
				r.ecid = snapshot[i]->ECID();
				r.gen = snapshot[i]->GetECGen();
				refs.push_back(r);
			}
			std::vector<std::shared_ptr<const std::vector<unsigned char>>> blobs =
				s_downloadQueueFullCache.GetBlobs(refs);
			s_downloadQueueFullCache.PruneOutsideOf(refs);
			SendCachedBodyResponse(EC_OP_DLOAD_QUEUE, blobs);
			return NULL;
		}
		if (request->GetDetailLevel() != EC_DETAIL_INC_UPDATE) {
			response = Get_EC_Response_FileList<CPartFile, CEC_PartFile_Tag, EC_TAG_PARTFILE>(
				request,
				EC_OP_DLOAD_QUEUE,
				*theApp->downloadqueue,
				m_FileEncoder,
				m_lastEcGenSeenPart,
				m_partialUpdateActive,
				m_lastSentPartFileIds,
				m_sentWithDetailIdsPart);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("Use GET_UPDATE for incremental detail.")));
		}
		break;
	case EC_OP_GET_CLIENT_HISTORY:
		response = Get_EC_Response_ClientHistory();
		break;

	// This will evolve into an update-all for inc tags
	case EC_OP_GET_UPDATE:
		if (request->GetDetailLevel() == EC_DETAIL_INC_UPDATE) {
			response = Get_EC_Response_GetUpdate(m_FileEncoder,
				m_obj_tagmap,
				m_lastEcGenSeen,
				m_partialUpdateActive,
				m_pagingFirstUpdate,
				m_lastSentFileIds);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(
				EC_TAG_STRING, wxTRANSLATE("GET_UPDATE requires incremental detail.")));
		}
		break;
	case EC_OP_GET_ULOAD_QUEUE:
		response = Get_EC_Response_GetClientQueue(request, m_obj_tagmap, EC_OP_ULOAD_QUEUE);
		break;
	case EC_OP_PARTFILE_SWAP_A4AF_THIS:
	case EC_OP_PARTFILE_SWAP_A4AF_THIS_AUTO:
	case EC_OP_PARTFILE_SET_A4AF_AUTO:
	case EC_OP_PARTFILE_SWAP_A4AF_OTHERS:
	case EC_OP_PARTFILE_PAUSE:
	case EC_OP_PARTFILE_RESUME:
	case EC_OP_PARTFILE_STOP:
	case EC_OP_PARTFILE_PRIO_SET:
	case EC_OP_PARTFILE_DELETE:
	case EC_OP_PARTFILE_SET_CAT:
		response = Get_EC_Response_PartFile_Cmd(request);
		break;
	case EC_OP_SHAREDFILES_RELOAD:
		// Scheduled, not performed: the walk would otherwise run inline in
		// this handler and every EC client would wait out the whole thing.
		if (const CECTag *folder = request->GetTagByName(EC_TAG_SHAREDDIR)) {
			// One folder, and the shared folders below it, instead of every share root.
			if (theApp->sharedfiles->RequestFolderRescan(CPath(folder->GetStringData())) == 0) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Folder is not shared.")));
				break;
			}
		} else {
			theApp->sharedfiles->RequestReload();
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_GET_SHARED_DIRS:
		response = Get_EC_Response_GetSharedDirs();
		break;
	case EC_OP_SET_SHARED_DIRS:
		response = Get_EC_Response_SetSharedDirs(request);
		break;
	case EC_OP_SHARED_SET_PRIO:
		response = Get_EC_Response_Set_SharedFile_Prio(request);
		break;
	case EC_OP_KNOWNFILE_DELETE: {
		const CECTag *hash = request->GetTagByName(EC_TAG_KNOWNFILE);
		const CECTag *ecid = request->GetTagByName(EC_TAG_ECID);
		const CECTag *directory = request->GetTagByName(EC_TAG_KNOWNFILE_PATH);
		const CECTag *name = request->GetTagByName(EC_TAG_PARTFILE_NAME);
		wxString error;
		bool ok = false;
		if (!hash || !hash->IsMD4() || !ecid || !ecid->IsInt() || !ecid->GetInt() ||
			ecid->GetInt() > UINT32_MAX || !directory || !directory->IsString() || !name ||
			!name->IsString()) {
			error = _("Invalid complete-file deletion target.");
		} else {
			ok = theApp->sharedfiles->DeleteFileFromDisk(hash->GetMD4Data(),
				     ecid->GetInt(),
				     directory->GetStringData(),
				     name->GetStringData(),
				     error) == CSharedFileList::DeleteFileResult::Deleted;
		}
		response = new CECPacket(ok ? EC_OP_NOOP : EC_OP_FAILED);
		if (!ok) {
			response->AddTag(CECTag(EC_TAG_STRING, error));
		}
		break;
	}
	case EC_OP_RENAME_FILE: {
		CMD4Hash fileHash = request->GetTagByNameSafe(EC_TAG_KNOWNFILE)->GetMD4Data();
		wxString newName = request->GetTagByNameSafe(EC_TAG_PARTFILE_NAME)->GetStringData();
		// search first in downloadqueue - it might be in known files as well
		CKnownFile *file = theApp->downloadqueue->GetFileByID(fileHash);
		if (!file) {
			file = theApp->knownfiles->FindKnownFileByID(fileHash);
		}
		if (!file) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("File not found.")));
			break;
		}
		if (newName.IsEmpty()) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Invalid file name.")));
			break;
		}

		if (theApp->sharedfiles->RenameFile(file, CPath(newName))) {
			response = new CECPacket(EC_OP_NOOP);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Unable to rename file.")));
		}

		break;
	}
	case EC_OP_CLEAR_COMPLETED: {
		ListOfUInts32 toClear;
		for (CECTag::const_iterator it = request->begin(); it != request->end(); ++it) {
			if (it->GetTagName() == EC_TAG_ECID) {
				toClear.push_back(it->GetInt());
			}
		}
		theApp->downloadqueue->ClearCompleted(toClear);
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	case EC_OP_CLIENT_BAN:
	case EC_OP_CLIENT_UNBAN: {
		const CECTag *target = request->GetTagByName(EC_TAG_CLIENT);
		CUpDownClient *client = (target && target->IsInt())
						? theApp->clientlist->FindClientByECID(target->GetInt())
						: nullptr;
		if (!client) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Client not found.")));
			break;
		}
		if (request->GetOpCode() == EC_OP_CLIENT_BAN) {
			// A slot held by a banned client sends nothing and is never rotated out, so
			// the slot ends first, also while we are still connecting to start it. A client
			// without a slot is left alone. The removal sets US_NONE, which Ban() overwrites.
			theApp->uploadqueue->RemoveFromUploadQueue(client, "banned");
			client->Ban();
		} else if (client->GetUploadState() == US_BANNED || client->IsBanned()) {
			// Only a client that is banned: UnBan() resets the upload state to none, which
			// would end the slot of a client that is uploading right now.
			client->UnBan();
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	case EC_OP_CLIENT_SWAP_TO_ANOTHER_FILE: {
		// Report what happened rather than answering NOOP either way. The swap is
		// best-effort in the core -- it refuses a peer that is actively sending, and a peer
		// that is not an A4AF source of the target has nowhere to go -- and a caller that
		// cannot tell those apart from success can only guess.
		uint32 idClient = request->GetTagByNameSafe(EC_TAG_CLIENT)->GetInt();
		CUpDownClient *client = theApp->clientlist->FindClientByECID(idClient);
		CMD4Hash idFile = request->GetTagByNameSafe(EC_TAG_PARTFILE)->GetMD4Data();
		CPartFile *file = theApp->downloadqueue->GetFileByID(idFile);
		if (!client) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Client not found.")));
		} else if (!file) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("File not found.")));
		} else if (!client->SwapToAnotherFile(true, false, false, file)) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(
				EC_TAG_STRING, wxTRANSLATE("Client could not be swapped to that file.")));
		} else {
			response = new CECPacket(EC_OP_NOOP);
		}
		break;
	}
	case EC_OP_SHARED_FILE_SET_COMMENT: {
		CMD4Hash hash = request->GetTagByNameSafe(EC_TAG_KNOWNFILE)->GetMD4Data();
		CKnownFile *file = theApp->sharedfiles->GetFileByID(hash);
		if (file) {
			wxString newComment =
				request->GetTagByNameSafe(EC_TAG_KNOWNFILE_COMMENT)->GetStringData();
			uint64 newRating = request->GetTagByNameSafe(EC_TAG_KNOWNFILE_RATING)->GetInt();
			if (newRating > 5) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(
					EC_TAG_STRING, wxTRANSLATE("Rating must be between 0 and 5.")));
				break;
			}
			if (newRating != 0 && !file->CanRate()) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("A rating requires a complete file without known "
						    "corruption.")));
				break;
			}
			CoreNotify_KnownFile_Comment_Set(file, newComment, static_cast<int8>(newRating));
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	case EC_OP_VERIFY_LOCAL_DATA: {
		CMD4Hash hash = request->GetTagByNameSafe(EC_TAG_KNOWNFILE)->GetMD4Data();
		CKnownFile *file = theApp->sharedfiles->GetFileByID(hash);
		if (file) {
			theApp->sharedfiles->VerifyLocalData(file);
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	case EC_OP_SHARED_FILE_SEARCH_KAD_NOTES: {
		CMD4Hash hash = request->GetTagByNameSafe(EC_TAG_KNOWNFILE)->GetMD4Data();
		// Notes are requested from the download-comments dialog or a search result: try the
		// download queue first, then the shared list, then the current search results.
		CAbstractFile *file = theApp->downloadqueue->GetFileByID(hash);
		if (!file) {
			file = theApp->sharedfiles->GetFileByID(hash);
		}
		if (!file) {
			file = theApp->searchlist->GetSearchFileByID(hash);
		}
		if (file && file->RequestKadNoteSearch()) {
			// One Kad NOTES lookup runs per hash, but the same file can be shown in several
			// open search tabs (one CSearchFile each). RequestKadNoteSearch set the running
			// flag only on the object it ran on; mirror it onto every same-hash search result
			// so each tab shows the in-flight lookup. The flag is cleared on all of them when
			// the CSearch ends.
			std::vector<CSearchFile *> searchFiles;
			theApp->searchlist->GetAllSearchFilesByID(hash, searchFiles);
			for (CSearchFile *sf : searchFiles) {
				sf->SetKadCommentSearchRunning(true);
			}
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	}

	// Server commands
	case EC_OP_SERVER_ADD:
		response = Get_EC_Response_Server_Add(request);
		break;
	case EC_OP_SERVER_DISCONNECT:
	case EC_OP_SERVER_CONNECT:
	case EC_OP_SERVER_REMOVE:
		response = Get_EC_Response_Server(request);
		break;
	case EC_OP_GET_SERVER_LIST: {
		response = new CECPacket(EC_OP_SERVER_LIST);
		if (!thePrefs::GetNetworkED2K()) {
			// Kad only: just send an empty list
			break;
		}
		EC_DETAIL_LEVEL detail_level = request->GetDetailLevel();
		std::vector<const CServer *> servers = theApp->serverlist->CopySnapshot();
		for (std::vector<const CServer *>::const_iterator it = servers.begin(); it != servers.end();
			++it) {
			response->AddTag(CEC_Server_Tag(*it, detail_level));
		}
	} break;
	case EC_OP_SERVER_UPDATE_FROM_URL: {
		const CECTag *urlTag = request->GetFirstTagSafe();
		if (request->GetTagCount() > 1 || (request->GetTagCount() && !urlTag->IsString())) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, _("Invalid URL")));
			break;
		}
		wxString url = urlTag->GetStringData();

		// An empty URL updates the configured list; explicit URLs are never saved.

		wxString error;
		if (theApp->serverlist->UpdateServerMetFromURL(url, false, false, &error)) {
			response = new CECPacket(EC_OP_NOOP);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, error));
			if (theApp->serverlist->IsServerMetDownloading())
				response->AddTag(CECTag(EC_TAG_SERVER_UPDATE_BUSY, static_cast<uint8>(1)));
		}
		break;
	}
	case EC_OP_SERVER_SET_STATIC_PRIO: {
		uint32 ecid = request->GetTagByNameSafe(EC_TAG_SERVER)->GetInt();
		CServer *server = theApp->serverlist->GetServerByECID(ecid);
		if (server) {
			const CECTag *staticTag = request->GetTagByName(EC_TAG_SERVER_STATIC);
			if (staticTag) {
				theApp->serverlist->SetStaticServer(server, staticTag->GetInt() > 0);
			}
			const CECTag *prioTag = request->GetTagByName(EC_TAG_SERVER_PRIO);
			if (prioTag) {
				theApp->serverlist->SetServerPrio(server, prioTag->GetInt());
			}
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	// Friends
	case EC_OP_FRIEND:
		response = Get_EC_Response_Friend(request, m_multiSearchActive);
		break;

	// IPFilter
	case EC_OP_IPFILTER_RELOAD:
		NotifyAlways_IPFilter_Reload();
		response = new CECPacket(EC_OP_NOOP);
		break;

	case EC_OP_IPFILTER_UPDATE: {
		wxString url = request->GetFirstTagSafe()->GetStringData();
		if (url.IsEmpty()) {
			url = thePrefs::IPFilterURL();
		}
		NotifyAlways_IPFilter_Update(url);
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	// Search
	case EC_OP_SEARCH_START:
		response = Get_EC_Response_Search(request, m_multiSearchActive, m_currentSearchId);
		break;

	case EC_OP_SEARCH_STOP:
		response = Get_EC_Response_Search_Stop(request, m_multiSearchActive, DefaultSearchId());
		break;

	case EC_OP_SEARCH_REQUEST_MORE:
		response =
			Get_EC_Response_Search_Request_More(request, m_multiSearchActive, DefaultSearchId());
		break;

	case EC_OP_SEARCH_LIST:
		// Legacy (non-multi) clients have only the single sentinel search
		// and no tab-per-id concept, so there is nothing to enumerate.
		response = m_multiSearchActive ? Get_EC_Response_Search_List()
					       : new CECPacket(EC_OP_SEARCH_LIST);
		break;

	case EC_OP_SEARCH_RESULTS: {
		const bool incUpdate = (request->GetDetailLevel() == EC_DETAIL_INC_UPDATE);
		// amulegui (multi + INC_UPDATE) polls all its searches at once: return
		// the union, each result tagged with its search ID (see the handler).
		if (m_multiSearchActive && incUpdate) {
			response = Get_EC_Response_Search_Results_Union(
				m_obj_tagmap, m_partialSearchActive, m_lastSentSearchResultIds);
			break;
		}
		// Otherwise address a specific search by EC_TAG_SEARCH_ID (no ID means
		// DefaultSearchId()) -- amulecmd / amuleapi use FULL. Legacy (non-multi)
		// clients keep the single 0xffffffff sentinel.
		wxUIntPtr sid = 0xffffffff;
		if (m_multiSearchActive) {
			const CECTag *idTag = request->GetTagByName(EC_TAG_SEARCH_ID);
			uint32 want = idTag ? static_cast<uint32>(idTag->GetInt()) : DefaultSearchId();
			// Gate on the core's own knowledge (CSearchList::IsKnownSearchId), not
			// s_ecSearches: that registry only ever holds EC-initiated searches, so gating on
			// it reports a monolithic-started search as expired even while it is still
			// running.
			if (want == 0 || !theApp->searchlist->IsKnownSearchId(want)) {
				// Evicted or never-known: tell the client it expired rather
				// than returning a misleading empty result set.
				response = new CECPacket(EC_OP_SEARCH_RESULTS);
				response->AddTag(CECEmptyTag(EC_TAG_SEARCH_EXPIRED));
				break;
			}
			// Only bump the EC-session LRU for a search the registry actually tracks --
			// Touch() on an id it does not know would silently insert it (push_front has no
			// "was it found" guard), growing the ring past kMaxEcSearches for ids Register()
			// never admitted.
			if (s_ecSearches.Has(want)) {
				s_ecSearches.Touch(want);
			}
			sid = want;
		}
		if (incUpdate) {
			response = Get_EC_Response_Search_Results(m_obj_tagmap, sid);
		} else {
			response = Get_EC_Response_Search_Results(
				request, m_partialUpdateActive, m_lastSentSearchIds, sid);
		}
		break;
	}

	case EC_OP_GET_KAD_LOOKUPS: {
		response = new CECPacket(EC_OP_GET_KAD_LOOKUPS);
		std::vector<Kademlia::LookupSnapshot> active;
		std::deque<Kademlia::LookupSnapshot> recent;
		Kademlia::CSearchManager::GetLookupSnapshots(active, recent);
		Kademlia::AddLookupDiagnosticsTags(
			*response, Kademlia::MakeLookupReports(active, recent, ::GetTickCount64()));
		break;
	}

	case EC_OP_SEARCH_PROGRESS: {
		// Union form, decided before anything is allocated. A client that advertised
		// EC_TAG_CAN_SEARCH_PROGRESS_UNION always gets the union shape: naming ids narrows
		// which searches come back, it does not opt back into the single-search reply.
		// Gating on "no ids named" instead would answer such a client about its FIRST id
		// only.
		if (m_multiSearchActive && m_searchProgressUnionActive) {
			response = Get_EC_Response_Search_Progress_Union(request);
			break;
		}
		response = new CECPacket(EC_OP_SEARCH_PROGRESS);
		wxUIntPtr sid = 0xffffffff;
		if (m_multiSearchActive) {
			const CECTag *idTag = request->GetTagByName(EC_TAG_SEARCH_ID);
			uint32 want = idTag ? static_cast<uint32>(idTag->GetInt()) : DefaultSearchId();
			// See the matching comment in the EC_OP_SEARCH_RESULTS case above: gate on the
			// core's own knowledge, not the EC-only registry, so a monolithic-started
			// search's progress isn't reported as expired.
			if (want == 0 || !theApp->searchlist->IsKnownSearchId(want)) {
				response->AddTag(CECEmptyTag(EC_TAG_SEARCH_EXPIRED));
				// Echo the id this verdict is about. amulegui reads the whole progress
				// reply under `if (idTag)` -- it has to, since it polls several searches
				// and the replies are not correlated any other way -- so an EXPIRED
				// carrying no id was silently unreadable: the tab for a search the core
				// had already freed stayed open forever, its results dropped by the next
				// union poll. `want` is safe to echo even for an unknown id: it is the
				// value the client itself just asked about.
				if (want != 0) {
					response->AddTag(CECTag(EC_TAG_SEARCH_ID, want));
				}
				break;
			}
			if (s_ecSearches.Has(want)) {
				s_ecSearches.Touch(want);
			}
			sid = want;
			AppendSearchProgress(*response, sid);
			break;
		}
		// EC_TAG_SEARCH_STATUS: unchanged overloaded sentinel for pre-3.1
		// consumers (amulegui / amulecmd).
		response->AddTag(CECTag(EC_TAG_SEARCH_STATUS, theApp->searchlist->GetSearchProgress()));
		// New unambiguous lifecycle tags (3.1+). Modern consumers like
		// amuleapi prefer these and skip the sentinel decode entirely.
		response->AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_STATE,
			static_cast<uint8>(theApp->searchlist->GetSearchLifecycleState())));
		response->AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_KIND,
			static_cast<uint8>(theApp->searchlist->GetSearchLifecycleKind())));
		response->AddTag(CECTag(EC_TAG_SEARCH_RESULT_COUNT,
			static_cast<uint32>(theApp->searchlist->GetCurrentSearchResultCount())));
		// Unified 0..100 completion. Global = real server-queue percent;
		// Kad = cosmetic time-ramp; FINISHED snaps any kind to 100.
		response->AddTag(CECTag(EC_TAG_SEARCH_LIFECYCLE_PERCENT,
			static_cast<uint8>(theApp->searchlist->GetSearchLifecyclePercent())));
		break;
	}

	case EC_OP_DOWNLOAD_SEARCH_RESULT:
		response = Get_EC_Response_Search_Results_Download(request);
		break;
	// Preferences
	case EC_OP_GET_PREFERENCES:
		response = new CEC_Prefs_Packet(
			request->GetTagByNameSafe(EC_TAG_SELECT_PREFS)->GetInt(), request->GetDetailLevel());
		break;
	case EC_OP_SET_PREFERENCES: {
		bool changesPassword = false;
		unsigned remoteGroups = 0;
		for (const auto &group : *request) {
			if (group.GetTagName() == EC_TAG_PREFS_REMOTECTRL) {
				++remoteGroups;
				if (group.GetTagByName(EC_TAG_EXTERNALCONN_PASSWD))
					changesPassword = true;
			}
		}
		// GetTagByName below reads only the first group, so a request carrying a
		// second one would authorize against one group and apply the other.
		if (remoteGroups > 1) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE("Duplicate remote-control preference groups are not allowed.")));
			break;
		}
		if (changesPassword && m_srpCredential != ECSRP::Password) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE(
					"Only password-authenticated sessions may change the EC password.")));
			break;
		}
		// Validate before Apply() can mutate any other preference. Commit only
		// after the fallible port rebind, so a failed reply never hides a rotation.
		const auto *remote = request->GetTagByName(EC_TAG_PREFS_REMOTECTRL);
		const auto *password = remote ? remote->GetTagByName(EC_TAG_EXTERNALCONN_PASSWD) : nullptr;
		wxString nextPassword;
		wxString preparedVerifier;
		if (password) {
			if (!password->IsMD4() || password->GetTagCount() != 0 ||
				!ECSRP::IsPasswordDigest(
					std::string(password->GetMD4Data().Encode().utf8_str()))) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("Could not update EC password verifier.")));
				break;
			}
			nextPassword = password->GetMD4Data().Encode();
			// Derive the verifier before Apply() touches anything, so a
			// generation failure rejects the whole edit with nothing applied.
			try {
				preparedVerifier = ECSRP::PrepareCredential(nextPassword);
			} catch (const std::exception &) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("Could not update EC password verifier.")));
				break;
			}
		}
		const bool ed2kWasEnabled = thePrefs::GetNetworkED2K();
		const bool kadWasEnabled = thePrefs::GetNetworkKademlia();
		const uint16 oldTcpPort = thePrefs::GetPort();
		const uint16 oldUdpPort = thePrefs::GetUDPPort();
		// Keep value snapshots: Apply() mutates both stored preference strings.
		// NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
		const wxString oldBindAddress(thePrefs::GetAddress());
		// NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
		const wxString oldBindInterface(thePrefs::GetNetworkInterface());
		bool portRebindFailed = false;
		wxString networkMessage;
		// Folder refusals are partial applies, but must not silently rotate the
		// credential when the client will receive EC_OP_FAILED.
		wxArrayString refusedDirs;
		try {
			if (!static_cast<const CEC_Prefs_Packet *>(request)->Apply(&refusedDirs)) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					CFormat(_("Could not save server list sources to %s. Check the URLs "
						  "and file "
						  "permissions.")) %
						(thePrefs::GetConfigDir() + "addresses.dat")));
				break;
			}
		} catch (const std::exception &) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Could not apply preferences.")));
			break;
		}
		// Apply() left any amuleapi password the client sent sitting in the
		// preferences as a pending request; this is what turns it into a
		// stored, stretched record in amuleapi-passwords. Logged rather than
		// returned as an EC error: the rest of the preferences applied fine.
		wxString credentialError;
		if (!AmuleApiCredentials::ApplyPrefs(credentialError)) {
			AddLogErrorC(
				CFormat(_("Could not save the amuleapi password: %s")) % credentialError);
		}
		theApp->glob_prefs->Save();
		// Remote preference clients (amulegui and the text client) apply
		// connection settings through this EC operation.
		// Rebind only the changed P2P endpoints; keep the EC listener
		// and its active clients untouched.
		const bool portsChanged =
			oldTcpPort != thePrefs::GetPort() || oldUdpPort != thePrefs::GetUDPPort();
		if (portsChanged && oldBindAddress == thePrefs::GetAddress() &&
			oldBindInterface == thePrefs::GetNetworkInterface() && theApp->IsRunning()) {
			if (!theApp->RebindP2PSockets(oldTcpPort != thePrefs::GetPort(),
				    oldUdpPort != thePrefs::GetUDPPort(),
				    oldTcpPort,
				    &networkMessage)) {
				thePrefs::SetPort(oldTcpPort);
				thePrefs::SetUDPPort(oldUdpPort);
				theApp->glob_prefs->Save();
				AddLogWarningC(networkMessage);
				portRebindFailed = true;
			}
		}
		if (thePrefs::IsFilteringClients()) {
			theApp->clientlist->FilterQueues();
		}
		if (thePrefs::IsFilteringServers()) {
			theApp->serverlist->FilterServers();
		}
		theApp->ApplyNetworkChange(ed2kWasEnabled, kadWasEnabled);
#ifdef ENABLE_IPV6
		// Act on an AdvertiseIPv6 change now, not at the next periodic refresh.
		AdvertisedIPv6ForPeers();
#endif
		const bool dirsRefused = !refusedDirs.IsEmpty();
		if (password && !portRebindFailed && !dirsRefused) {
			if (!thePrefs::SetECPasswordVerifier(preparedVerifier)) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("Could not update EC password verifier. The other "
						    "preferences were saved.")));
				break;
			}
			AddLogLineN(CFormat(_("EC password changed by %s")) % GetPeer());
		}
		response = new CECPacket((portRebindFailed || dirsRefused) ? EC_OP_FAILED : EC_OP_NOOP);
		wxString failureMessage = portRebindFailed ? networkMessage : wxString();
		if (dirsRefused) {
			// One rejected-directory tag per refused folder, carrying reason code 3 (outside
			// the allowed roots) -- the same structure the EC_OP_SET_SHARED_DIRS reply uses, so
			// a client has one parser for a rejected folder. The old incoming/temp/shared values
			// were kept; the rest of the packet applied. A plain-text line follows for simple
			// clients that do not read the codes.
			for (const wxString &dir : refusedDirs) {
				CECTag rejected(EC_TAG_SHAREDDIR_REJECTED, dir);
				rejected.AddTag(CECTag(
					EC_TAG_SHAREDDIR_ERROR, (uint8)EC_SHAREDDIR_ERR_OUTSIDE_ROOTS));
				response->AddTag(rejected);
			}
			if (!failureMessage.IsEmpty()) {
				failureMessage += '\n';
			}
			failureMessage += _("One or more folders were outside the allowed remote directories "
					    "and were left unchanged.");
		}
		if (password && (portRebindFailed || dirsRefused)) {
			if (!failureMessage.IsEmpty()) {
				failureMessage += '\n';
			}
			failureMessage += _("The EC password was not changed.");
		}
		if (!failureMessage.IsEmpty()) {
			// Keep all details in one string: EC clients may read only the first
			// or last tag with a given name.
			response->AddTag(CECTag(EC_TAG_STRING, failureMessage));
		}
		break;
	}

	case EC_OP_CREATE_CATEGORY:
		if (request->GetTagCount() == 1) {
			CEC_Category_Tag tag(
				*static_cast<const CEC_Category_Tag *>(request->GetFirstTagSafe()));
			const CPath catPath(tag.Path());
			if (theApp->glob_prefs->GetCatCount() >= CPreferences::MaxCategories) {
				// Past 255 a category would be numbered 256, which wraps to 0 in
				// UpdateCategory and lands its settings on the default category. The GUIs
				// stop earlier, see CPreferences::MaxCategories. No EC_TAG_CATEGORY_PATH,
				// as with the refusal below.
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(
					EC_TAG_STRING, wxTRANSLATE("Only 99 categories are supported.")));
				break;
			}
			if (catPath.IsOk() && !theApp->glob_prefs->IsRemoteDirChangeAllowed(catPath)) {
				// The category's download folder is outside the allowed roots: refuse to
				// create the category (code 3) rather than silently falling back to the
				// incoming dir. Nothing is created and no refresh is signalled. Deliberately
				// WITHOUT EC_TAG_CATEGORY_PATH, which on a failed category reply means
				// "applied, path kept" -- a success -- see EC_OP_UPDATE_CATEGORY below. The
				// refused folder is named with the same EC_TAG_SHAREDDIR_REJECTED / code 3
				// structure the directory routes use, so a client has one parser for an
				// out-of-root folder whichever operation set it.
				response = new CECPacket(EC_OP_FAILED);
				CECTag rejected(EC_TAG_SHAREDDIR_REJECTED, catPath.GetRaw());
				rejected.AddTag(CECTag(
					EC_TAG_SHAREDDIR_ERROR, (uint8)EC_SHAREDDIR_ERR_OUTSIDE_ROOTS));
				response->AddTag(rejected);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("The category folder is outside the allowed remote "
						    "directories.")));
				break;
			}
			if (catPath.IsOk()) {
				// Store the canonical (symlink/junction-resolved) path we just validated,
				// like the incoming/temp/shared routes, so it cannot be re-resolved later
				// through a repointed link. An empty path falls back to the incoming dir
				// inside CreateCategory, so it is left untouched.
				tag.CanonicalizeStoredPath();
			}
			if (tag.Create()) {
				response = new CECPacket(EC_OP_NOOP);
			} else {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(
					CECTag(EC_TAG_CATEGORY, theApp->glob_prefs->GetCatCount() - 1));
				response->AddTag(CECTag(EC_TAG_CATEGORY_PATH, tag.Path()));
			}
			Notify_CategoryAdded();
		} else {
			response = new CECPacket(EC_OP_NOOP);
		}
		break;
	case EC_OP_UPDATE_CATEGORY:
		if (request->GetTagCount() == 1) {
			CEC_Category_Tag tag(
				*static_cast<const CEC_Category_Tag *>(request->GetFirstTagSafe()));
			if (tag.GetInt() >= theApp->glob_prefs->GetCatCount()) {
				// No such category. Deliberately WITHOUT EC_TAG_CATEGORY_PATH: on a failed
				// update that tag means "everything but the path was applied, and here is
				// the path kept instead", which clients answer as a success. Emitting it
				// here would report a category that does not exist as updated. The index
				// is whatever the client sent -- it used to be indexed straight into
				// m_CatList.
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_CATEGORY, tag.GetInt()));
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No such category.")));
				// No Notify either: there is nothing to refresh, and the
				// monolithic handler would index on this same value.
				break;
			}
			{
				const CPath newCatPath(tag.Path());
				if (newCatPath.IsOk() &&
					!newCatPath.IsSameDir(theApp->glob_prefs->GetCatPath(tag.GetInt())) &&
					!theApp->glob_prefs->IsRemoteDirChangeAllowed(newCatPath)) {
					// A real change of the category folder to a location outside the
					// allowed roots (code 3): refuse the whole update and leave the
					// category unchanged. Only a change is checked -- keeping the current
					// path passes. WITHOUT EC_TAG_CATEGORY_PATH, which on a failed update
					// reads as "applied, path kept" (a success), like the "No such
					// category." case above. The refused folder is named with the same
					// EC_TAG_SHAREDDIR_REJECTED / code 3 structure the directory routes
					// use.
					response = new CECPacket(EC_OP_FAILED);
					response->AddTag(CECTag(EC_TAG_CATEGORY, tag.GetInt()));
					CECTag rejected(EC_TAG_SHAREDDIR_REJECTED, newCatPath.GetRaw());
					rejected.AddTag(CECTag(EC_TAG_SHAREDDIR_ERROR,
						(uint8)EC_SHAREDDIR_ERR_OUTSIDE_ROOTS));
					response->AddTag(rejected);
					response->AddTag(CECTag(EC_TAG_STRING,
						wxTRANSLATE(
							"The category folder is outside the allowed remote "
							"directories.")));
					break;
				}
				if (newCatPath.IsOk() &&
					!newCatPath.IsSameDir(theApp->glob_prefs->GetCatPath(tag.GetInt()))) {
					// A permitted change of the category folder: store the canonical
					// (symlink/junction-resolved) path we just checked, like the
					// incoming/temp/shared routes. An unchanged path keeps its stored
					// value.
					tag.CanonicalizeStoredPath();
				}
			}
			if (tag.Apply()) {
				response = new CECPacket(EC_OP_NOOP);
			} else {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_CATEGORY, tag.GetInt()));
				response->AddTag(CECTag(EC_TAG_CATEGORY_PATH, tag.Path()));
			}
			Notify_CategoryUpdate(tag.GetInt());
		} else {
			response = new CECPacket(EC_OP_NOOP);
		}
		break;
	case EC_OP_DELETE_CATEGORY:
		// Rejections answer EC_OP_FAILED, not the blanket EC_OP_NOOP this used to send:
		// the guards downstream discard these silently, so a client could not tell a
		// completed delete from a discarded one. Never attach EC_TAG_CATEGORY_PATH -- on a
		// failed category command clients read it as success.
		if (request->GetTagCount() != 1) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Malformed category request.")));
		} else {
			const uint32 cat = request->GetFirstTagSafe()->GetInt();
			if (cat == 0) {
				// The "all downloads" bucket, which CategoryDelete refuses.
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_CATEGORY, cat));
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("The default category cannot be deleted.")));
			} else if (cat >= theApp->glob_prefs->GetCatCount()) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_CATEGORY, cat));
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No such category.")));
			} else {
				// this does not only update the gui, but actually deletes the cat
				Notify_CategoryDelete(cat);
				response = new CECPacket(EC_OP_NOOP);
			}
		}
		break;

	// Logging
	case EC_OP_ADDLOGLINE:
		// cppcheck-suppress duplicateBranch
		if (request->GetTagByName(EC_TAG_LOG_TO_STATUS) != NULL) {
			AddLogLineC(request->GetTagByNameSafe(EC_TAG_STRING)->GetStringData());
		} else {
			AddLogLineN(request->GetTagByNameSafe(EC_TAG_STRING)->GetStringData());
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_ADDDEBUGLOGLINE:
		// cppcheck-suppress duplicateBranch
		if (request->GetTagByName(EC_TAG_LOG_TO_STATUS) != NULL) {
			AddDebugLogLineC(
				logGeneral, request->GetTagByNameSafe(EC_TAG_STRING)->GetStringData());
		} else {
			AddDebugLogLineN(
				logGeneral, request->GetTagByNameSafe(EC_TAG_STRING)->GetStringData());
		}
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_GET_LOG:
		response = new CECPacket(EC_OP_LOG);
		response->AddTag(CECTag(EC_TAG_STRING, theApp->GetLog(false)));
		break;
	case EC_OP_GET_DEBUGLOG:
		response = new CECPacket(EC_OP_DEBUGLOG);
		response->AddTag(CECTag(EC_TAG_STRING, theApp->GetDebugLog(false)));
		break;
	case EC_OP_RESET_LOG:
		theApp->GetLog(true);
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_RESET_DEBUGLOG:
		theApp->GetDebugLog(true);
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_GET_LAST_LOG_ENTRY: {
		wxString tmp = theApp->GetLog(false);
		if (tmp.Last() == '\n') {
			tmp.RemoveLast();
		}
		response = new CECPacket(EC_OP_LOG);
		response->AddTag(CECTag(EC_TAG_STRING, tmp.AfterLast('\n')));
	} break;
	case EC_OP_GET_SERVERINFO:
		response = new CECPacket(EC_OP_SERVERINFO);
		response->AddTag(CECTag(EC_TAG_STRING, theApp->GetServerLog(false)));
		break;
	case EC_OP_CLEAR_SERVERINFO:
		theApp->GetServerLog(true);
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_GET_CHAT_MESSAGES: {
		// Non-destructive backfill of ONE session's history, for a client opening a
		// conversation it has no transcript for. The polling path is
		// EC_OP_GET_CHAT_SESSIONS; this exists so opening an old tab does not have to
		// replay the whole store.
		if (!request->GetTagByName(EC_TAG_CHAT_PEER_HASH) &&
			!request->GetTagByName(EC_TAG_CHAT_CLIENT_ID)) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Missing chat session id")));
			break;
		}
		// A legacy client reads the conversation it holds under that GUI_ID, not the
		// peer's whole transcript.
		const uint64 legacyView = m_chatPeerHashActive ? 0 : ChatTargetGuiId(request);
		const CChatSessionStore::Session *session =
			legacyView ? theApp->chatsessions->FindLegacy(legacyView)
				   : ResolveChatSessionTarget(request);
		if (!session) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No such chat session")));
			break;
		}
		response = new CECPacket(EC_OP_CHAT_MESSAGES);
		response->AddTag(CECTag(EC_TAG_CHAT_MSG_ID, theApp->chatsessions->LastMsgId()));
		response->AddTag(EncodeChatSession(
			*session, ChatCursorFrom(request), m_chatPeerHashActive, legacyView));
		break;
	}
	case EC_OP_REFRESH_MEDIA_METADATA: {
		// Re-extract media metadata: for one file when the request names a hash, otherwise
		// for the whole share. Answers immediately with how many probes were queued -- the
		// work happens on the media-probe worker.
		//
		// Disabled or helperless is not the same answer as "nothing was eligible", and both used to
		// arrive as queued = 0. A caller cannot act on that: a share with no media in it
		// legitimately queues nothing. Answered first, and as a failure, so REST turns it
		// into an error naming the reason.
		if (!thePrefs::GetMediaMetadataEnabled()) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE("Media metadata extraction is disabled in preferences")));
			break;
		}
		if (!thePrefs::IsMediaMetadataAvailable()) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE("Media metadata extraction is unavailable: the helper is missing "
					    "or its OS restrictions failed. See the core log for details.")));
			break;
		}
		// Every EC_TAG_KNOWNFILE child, not just the first: the GUI sends one request for a
		// whole selection rather than one packet per file, which would stall its own
		// polling on the request fifo.
		std::vector<CMD4Hash> hashes;
		for (const CECTag &child : *request) {
			if (child.GetTagName() == EC_TAG_KNOWNFILE) {
				hashes.push_back(child.GetMD4Data());
			}
		}
		unsigned queued = 0;
		if (hashes.size() > 1) {
			queued = theApp->sharedfiles->RefreshMediaMetadata(hashes);
		} else if (!hashes.empty()) {
			const CMD4Hash hash = hashes.front();
			if (!theApp->sharedfiles->RefreshMediaMetadata(hash)) {
				// The caller already resolved the hash against its own snapshot, so "no
				// such file" is not the reason by the time this runs -- what is left is a
				// file whose extension is not audio/video, or an in-progress download.
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("File is not eligible for media metadata "
						    "extraction (not an audio/video file, or an "
						    "incomplete download)")));
				break;
			}
			queued = 1;
		} else {
			queued = theApp->sharedfiles->RefreshAllMediaMetadata();
		}
		response = new CECPacket(EC_OP_NOOP);
		response->AddTag(CECTag(EC_TAG_KNOWNFILE_MEDIA_QUEUED, static_cast<uint32>(queued)));
		break;
	}
	case EC_OP_GET_CHAT_SESSIONS: {
		// The per-tick workhorse: the session list AND every message newer than the
		// client's cursor in one roundtrip, so an idle connection costs one small packet
		// and a busy one needs no follow-up query.
		const uint32 cursor = ChatCursorFrom(request);
		response = new CECPacket(EC_OP_CHAT_SESSIONS);
		// Top-level cursor even when nothing came back, so a client can advance past
		// messages that were evicted rather than re-asking for them forever.
		response->AddTag(CECTag(EC_TAG_CHAT_MSG_ID, theApp->chatsessions->LastMsgId()));
		if (!m_chatPeerHashActive) {
			// Keyed by GUI_ID, as 3.1.0 did: one conversation per route, so a peer that
			// changes route keeps its old conversation and gets a new one.
			for (const auto &view : theApp->chatsessions->LegacySessions()) {
				response->AddTag(EncodeChatSession(
					*view.session, cursor, false, view.gui_id, request));
			}
			break;
		}
		for (const CChatSessionStore::Session *session : theApp->chatsessions->Sessions()) {
			// A hash identifies a session unambiguously regardless of its route, so it may
			// skip the safe-legacy-projection check below -- but only for a connection
			// that confirmed it understands the hash tag; an old one would still merge
			// two such sessions under one legacy id.
			const bool uniquelyHashed = m_chatPeerHashActive && !session->peer.Hash().IsEmpty();
			if (!uniquelyHashed &&
				theApp->chatsessions->FindLegacy(session->LegacyGuiId()) != session) {
				continue;
			}
			// Sessions with nothing new are still listed, with no message children: that is
			// how a client that connected late learns the session exists, and how every
			// client learns a session it is tracking was closed elsewhere.
			response->AddTag(
				EncodeChatSession(*session, cursor, m_chatPeerHashActive, 0, request));
		}
		break;
	}
	case EC_OP_CHAT_SEND: {
		const CECTag *textTag = request->GetTagByName(EC_TAG_CHAT);
		const wxString text = textTag ? textTag->GetStringData() : wxString();
		if (text.IsEmpty()) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Empty chat message")));
			break;
		}
		const CECTag *captcha = request->GetTagByName(EC_TAG_CHAT_CAPTCHA_ID);
		// An expired dialog must never open a new provisional conversation.
		const auto *captchaSession = captcha ? ResolveChatSessionTarget(request) : nullptr;
		const CChatPeer peer = captcha ? (captchaSession ? captchaSession->peer : CChatPeer())
					       : ResolveChatSendTarget(request);
		if (captcha) {
			const auto *client = theApp->clientlist->FindChatClient(peer);
			if (!captcha->GetInt() || !client ||
				client->GetPendingChatCaptchaId() != captcha->GetInt() || !captchaSession) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING,
					wxTRANSLATE("CAPTCHA challenge is no longer pending")));
				break;
			}
		}
		if (peer.IsEmpty()) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Unknown chat target")));
			break;
		}
		// A legacy client files the message under the conversation it wrote in, even when
		// the peer has since moved to another route.
		const uint64 legacyRoute = m_chatPeerHashActive ? 0 : ChatTargetGuiId(request);
		const auto result = theApp->clientlist->SendChatMessage(peer, text, legacyRoute);
		if (result == CClientList::ChatSendResult::Unavailable) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING,
				wxTRANSLATE("Chat unavailable: peer identity or route is not available")));
			break;
		}
		// Queued while connecting is still success; do not claim a queued send failed.
		response = new CECPacket(EC_OP_NOOP);
		// The session now holds the route the send just resolved (freshly dialled or
		// already known), so its projection is current even for a peer sent by hash.
		const auto *sentSession = theApp->chatsessions->Find(peer);
		uint64 replyId = legacyRoute;
		if (!replyId && sentSession) {
			replyId = sentSession->LegacyGuiId();
		}
		response->AddTag(CECTag(EC_TAG_CHAT_CLIENT_ID, replyId));
		if (m_chatPeerHashActive && !peer.Hash().IsEmpty()) {
			response->AddTag(CECTag(EC_TAG_CHAT_PEER_HASH, peer.Hash()));
		}
		response->AddTag(CECTag(EC_TAG_CHAT_MSG_ID, theApp->chatsessions->LastMsgId()));
		break;
	}
	case EC_OP_CHAT_CLOSE_SESSION: {
		if (!request->GetTagByName(EC_TAG_CHAT_PEER_HASH) &&
			!request->GetTagByName(EC_TAG_CHAT_CLIENT_ID)) {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Missing chat session id")));
			break;
		}
		CChatPeer peer;
		if (const uint64 legacyView = m_chatPeerHashActive ? 0 : ChatTargetGuiId(request)) {
			// A legacy client closes the conversation it holds under that GUI_ID. The
			// peer's session survives while other routes still hold messages.
			const auto closed = theApp->chatsessions->CloseLegacy(legacyView, peer);
			if (closed == CChatSessionStore::LegacyClose::None) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No such chat session")));
				break;
			}
			if (closed == CChatSessionStore::LegacyClose::View) {
				response = new CECPacket(EC_OP_NOOP);
				break;
			}
		} else {
			const CChatSessionStore::Session *session = ResolveChatSessionTarget(request);
			if (!session) {
				response = new CECPacket(EC_OP_FAILED);
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("No such chat session")));
				break;
			}
			peer = session->peer;
		}
		theApp->clientlist->CloseChatSession(peer);
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	// Statistics
	case EC_OP_GET_STATSGRAPHS:
		response = GetStatsGraphs(request);
		break;
	case EC_OP_GET_STATSTREE: {
		theApp->m_statistics->UpdateStatsTree();
		response = new CECPacket(EC_OP_STATSTREE);
		CECTag *tree =
			theStats::GetECStatTree(request->GetTagByNameSafe(EC_TAG_STATTREE_CAPPING)->GetInt());
		if (tree) {
			response->AddTag(*tree);
			delete tree;
		}
		if (request->GetDetailLevel() == EC_DETAIL_WEB) {
			// Same short form as the AUTH_OK handshake above, so clients
			// never see two spellings of one build.
			response->AddTag(CECTag(EC_TAG_SERVER_VERSION, GetShortMuleVersion()));
			response->AddTag(CECTag(EC_TAG_USER_NICK, thePrefs::GetUserNick()));
		}
		break;
	}

	// Kad
	case EC_OP_KAD_START:
		if (thePrefs::GetNetworkKademlia()) {
			response = new CECPacket(EC_OP_NOOP);
			if (!Kademlia::CKademlia::IsRunning()) {
				Kademlia::CKademlia::Start();
				theApp->ShowConnectionState();
			}
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("Kad is disabled in preferences.")));
		}
		break;
	case EC_OP_KAD_STOP:
		theApp->StopKad();
		theApp->ShowConnectionState();
		response = new CECPacket(EC_OP_NOOP);
		break;
	case EC_OP_KAD_UPDATE_FROM_URL: {
		wxString url = request->GetFirstTagSafe()->GetStringData();

		// Save the new url, and update the UI (if not amuled).
		Notify_NodesURLChanged(url);
		thePrefs::SetKadNodesUrl(url);

		theApp->UpdateNotesDat(url);
		response = new CECPacket(EC_OP_NOOP);
		break;
	}
	case EC_OP_KAD_BOOTSTRAP_FROM_IP:
		if (thePrefs::GetNetworkKademlia()) {
			theApp->BootstrapKad(request->GetTagByNameSafe(EC_TAG_BOOTSTRAP_IP)->GetInt(),
				request->GetTagByNameSafe(EC_TAG_BOOTSTRAP_PORT)->GetInt());
			theApp->ShowConnectionState();
			response = new CECPacket(EC_OP_NOOP);
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(
				CECTag(EC_TAG_STRING, wxTRANSLATE("Kad is disabled in preferences.")));
		}
		break;

	// Networks. These requests are currently used only in the text client.
	case EC_OP_CONNECT:
		if (thePrefs::GetNetworkED2K()) {
			response = new CECPacket(EC_OP_STRINGS);
			if (theApp->IsConnectedED2K()) {
				response->AddTag(
					CECTag(EC_TAG_STRING, wxTRANSLATE("Already connected to eD2k.")));
			} else {
				theApp->serverconnect->ConnectToAnyServer();
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Connecting to eD2k...")));
			}
		}
		if (thePrefs::GetNetworkKademlia()) {
			if (!response) {
				response = new CECPacket(EC_OP_STRINGS);
			}
			if (theApp->IsConnectedKad()) {
				response->AddTag(
					CECTag(EC_TAG_STRING, wxTRANSLATE("Already connected to Kad.")));
			} else {
				theApp->StartKad();
				response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("Connecting to Kad...")));
			}
		}
		if (response) {
			theApp->ShowConnectionState();
		} else {
			response = new CECPacket(EC_OP_FAILED);
			response->AddTag(CECTag(EC_TAG_STRING, wxTRANSLATE("All networks are disabled.")));
		}
		break;
	case EC_OP_DISCONNECT:
		if (theApp->IsConnected()) {
			response = new CECPacket(EC_OP_STRINGS);
			if (theApp->IsConnectedED2K()) {
				theApp->serverconnect->Disconnect();
				response->AddTag(
					CECTag(EC_TAG_STRING, wxTRANSLATE("Disconnected from eD2k.")));
			}
			if (theApp->IsConnectedKad()) {
				theApp->StopKad();
				response->AddTag(
					CECTag(EC_TAG_STRING, wxTRANSLATE("Disconnected from Kad.")));
			}
			theApp->ShowConnectionState();
		} else {
			response = new CECPacket(EC_OP_NOOP);
		}
		break;
	}
	if (!response) {
		AddLogLineN(CFormat(_("External Connection: invalid opcode received: %#x")) %
			    request->GetOpCode());
		wxFAIL;
		response = new CECPacket(EC_OP_FAILED);
		response->AddTag(
			CECTag(EC_TAG_STRING, wxTRANSLATE("Invalid opcode (wrong protocol version?)")));
	}
	return response;
}

// Notification-based EC below. Notifications are sorted by priority for possible
// throttling.

// Core general status
ECStatusMsgSource::ECStatusMsgSource()
{
	m_last_ed2k_status_sent = 0xffffffff;
	m_last_kad_status_sent = 0xffffffff;
	m_server = (void *)0xffffffff;
}

uint32 ECStatusMsgSource::GetEd2kStatus()
{
	if (theApp->IsConnectedED2K()) {
		return theApp->GetED2KID();
	} else if (theApp->serverconnect->IsConnecting()) {
		return 1;
	} else {
		return 0;
	}
}

uint32 ECStatusMsgSource::GetKadStatus()
{
	if (theApp->IsConnectedKad()) {
		return 1;
	} else if (Kademlia::CKademlia::IsFirewalled()) {
		return 2;
	} else if (Kademlia::CKademlia::IsRunning()) {
		return 3;
	}
	return 0;
}

CECPacket *ECStatusMsgSource::GetNextPacket()
{
	if ((m_last_ed2k_status_sent != GetEd2kStatus()) || (m_last_kad_status_sent != GetKadStatus()) ||
		(m_server != theApp->serverconnect->GetCurrentServer())) {

		m_last_ed2k_status_sent = GetEd2kStatus();
		m_last_kad_status_sent = GetKadStatus();
		m_server = theApp->serverconnect->GetCurrentServer();

		CECPacket *response = new CECPacket(EC_OP_STATS);
		response->AddTag(CEC_ConnState_Tag(EC_DETAIL_UPDATE));
		return response;
	}
	return 0;
}

// Downloading files
ECPartFileMsgSource::ECPartFileMsgSource()
{
	std::vector<CPartFile *> snapshot;
	theApp->downloadqueue->CopyFileList(snapshot);
	for (std::vector<CPartFile *>::const_iterator it = snapshot.begin(); it != snapshot.end(); ++it) {
		CPartFile *cur_file = *it;
		PARTFILE_STATUS status = { true, false, false, false, true, cur_file };
		m_dirty_status[cur_file->GetFileHash()] = status;
	}
}

void ECPartFileMsgSource::SetDirty(const CPartFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	if (m_dirty_status.find(filehash) != m_dirty_status.end()) {
		m_dirty_status[filehash].m_dirty = true;
		;
	}
}

void ECPartFileMsgSource::SetNew(const CPartFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	wxASSERT(m_dirty_status.find(filehash) == m_dirty_status.end());
	PARTFILE_STATUS status = { true, false, false, false, true, file };
	m_dirty_status[filehash] = status;
}

void ECPartFileMsgSource::SetCompleted(const CPartFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	wxASSERT(m_dirty_status.find(filehash) != m_dirty_status.end());

	m_dirty_status[filehash].m_finished = true;
}

void ECPartFileMsgSource::SetRemoved(const CPartFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	wxASSERT(m_dirty_status.find(filehash) != m_dirty_status.end());

	m_dirty_status[filehash].m_removed = true;
}

CECPacket *ECPartFileMsgSource::GetNextPacket()
{
	for (std::map<CMD4Hash, PARTFILE_STATUS>::iterator it = m_dirty_status.begin();
		it != m_dirty_status.end();
		it++) {
		if (it->second.m_new || it->second.m_dirty || it->second.m_removed) {
			CMD4Hash filehash = it->first;

			const CPartFile *partfile = it->second.m_file;

			CECPacket *packet = new CECPacket(EC_OP_DLOAD_QUEUE);
			if (it->second.m_removed) {
				CECTag tag(EC_TAG_PARTFILE, filehash);
				packet->AddTag(tag);
				m_dirty_status.erase(it);
			} else {
				CEC_PartFile_Tag tag(
					partfile, it->second.m_new ? EC_DETAIL_FULL : EC_DETAIL_UPDATE);
				packet->AddTag(tag);
			}
			m_dirty_status[filehash].m_new = false;
			m_dirty_status[filehash].m_dirty = false;

			return packet;
		}
	}
	return 0;
}

// Shared files - similar to downloading
ECKnownFileMsgSource::ECKnownFileMsgSource()
{
	std::vector<CKnownFile *> snapshot;
	theApp->sharedfiles->CopyFileList(snapshot);
	for (std::vector<CKnownFile *>::const_iterator it = snapshot.begin(); it != snapshot.end(); ++it) {
		const CKnownFile *cur_file = *it;
		KNOWNFILE_STATUS status = { true, false, false, true, cur_file };
		m_dirty_status[cur_file->GetFileHash()] = status;
	}
}

void ECKnownFileMsgSource::SetDirty(const CKnownFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	if (m_dirty_status.find(filehash) != m_dirty_status.end()) {
		m_dirty_status[filehash].m_dirty = true;
		;
	}
}

void ECKnownFileMsgSource::SetNew(const CKnownFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	wxASSERT(m_dirty_status.find(filehash) == m_dirty_status.end());
	KNOWNFILE_STATUS status = { true, false, false, true, file };
	m_dirty_status[filehash] = status;
}

void ECKnownFileMsgSource::SetRemoved(const CKnownFile *file)
{
	CMD4Hash filehash = file->GetFileHash();
	wxASSERT(m_dirty_status.find(filehash) != m_dirty_status.end());

	m_dirty_status[filehash].m_removed = true;
}

CECPacket *ECKnownFileMsgSource::GetNextPacket()
{
	for (std::map<CMD4Hash, KNOWNFILE_STATUS>::iterator it = m_dirty_status.begin();
		it != m_dirty_status.end();
		it++) {
		if (it->second.m_new || it->second.m_dirty || it->second.m_removed) {
			CMD4Hash filehash = it->first;

			const CKnownFile *partfile = it->second.m_file;

			CECPacket *packet = new CECPacket(EC_OP_SHARED_FILES);
			if (it->second.m_removed) {
				CECTag tag(EC_TAG_PARTFILE, filehash);
				packet->AddTag(tag);
				m_dirty_status.erase(it);
			} else {
				CEC_SharedFile_Tag tag(
					partfile, it->second.m_new ? EC_DETAIL_FULL : EC_DETAIL_UPDATE);
				packet->AddTag(tag);
			}
			m_dirty_status[filehash].m_new = false;
			m_dirty_status[filehash].m_dirty = false;

			return packet;
		}
	}
	return 0;
}

// Notification about search status
ECSearchMsgSource::ECSearchMsgSource() {}

CECPacket *ECSearchMsgSource::GetNextPacket()
{
	if (m_dirty_status.empty()) {
		return 0;
	}

	CECPacket *response = new CECPacket(EC_OP_SEARCH_RESULTS);
	for (std::map<CMD4Hash, SEARCHFILE_STATUS>::iterator it = m_dirty_status.begin();
		it != m_dirty_status.end();
		it++) {

		if (it->second.m_new) {
			response->AddTag(CEC_SearchFile_Tag(it->second.m_file, EC_DETAIL_FULL));
			it->second.m_new = false;
		} else if (it->second.m_dirty) {
			response->AddTag(CEC_SearchFile_Tag(it->second.m_file, EC_DETAIL_UPDATE));
		}
	}

	return response;
}

void ECSearchMsgSource::FlushStatus()
{
	m_dirty_status.clear();
}

void ECSearchMsgSource::SetDirty(const CSearchFile *file)
{
	if (m_dirty_status.count(file->GetFileHash())) {
		m_dirty_status[file->GetFileHash()].m_dirty = true;
	} else {
		m_dirty_status[file->GetFileHash()].m_new = true;
		m_dirty_status[file->GetFileHash()].m_dirty = true;
		m_dirty_status[file->GetFileHash()].m_child_dirty = true;
		m_dirty_status[file->GetFileHash()].m_file = file;
	}
}

void ECSearchMsgSource::SetChildDirty(const CSearchFile *file)
{
	m_dirty_status[file->GetFileHash()].m_child_dirty = true;
}

// Notification about uploading clients
CECPacket *ECClientMsgSource::GetNextPacket()
{
	return 0;
}

// Notification iface per-client
ECNotifier::ECNotifier() {}

ECNotifier::~ECNotifier()
{
	while (m_msg_source.begin() != m_msg_source.end())
		Remove_EC_Client(m_msg_source.begin()->first);
}

CECPacket *ECNotifier::GetNextPacket(ECUpdateMsgSource *msg_source_array[])
{
	CECPacket *packet = 0;
	// priority 0 is highest
	for (int i = 0; i < EC_STATUS_LAST_PRIO; i++) {
		if ((packet = msg_source_array[i]->GetNextPacket()) != 0) {
			break;
		}
	}
	return packet;
}

CECPacket *ECNotifier::GetNextPacket(CECServerSocket *sock)
{
	// OnOutput is called for a first time before socket is registered
	if (m_msg_source.count(sock)) {
		ECUpdateMsgSource **notifier_array = m_msg_source[sock];
		if (!notifier_array) {
			return 0;
		}
		CECPacket *packet = GetNextPacket(notifier_array);
		// printf("[EC] next update packet; opcode=%x\n",packet ? packet->GetOpCode() : 0xff);
		return packet;
	} else {
		return 0;
	}
}

// Interface to notification macros
void ECNotifier::DownloadFile_SetDirty(const CPartFile *file)
{
	for (std::map<CECServerSocket *, ECUpdateMsgSource **>::iterator i = m_msg_source.begin();
		i != m_msg_source.end();
		++i) {
		CECServerSocket *sock = i->first;
		if (sock->HaveNotificationSupport()) {
			ECUpdateMsgSource **notifier_array = i->second;
			static_cast<ECPartFileMsgSource *>(notifier_array[EC_PARTFILE])->SetDirty(file);
		}
	}
	NextPacketToSocket();
}

void ECNotifier::DownloadFile_RemoveFile(const CPartFile *file)
{
	for (std::map<CECServerSocket *, ECUpdateMsgSource **>::iterator i = m_msg_source.begin();
		i != m_msg_source.end();
		++i) {
		ECUpdateMsgSource **notifier_array = i->second;
		static_cast<ECPartFileMsgSource *>(notifier_array[EC_PARTFILE])->SetRemoved(file);
	}
	NextPacketToSocket();
}

void ECNotifier::DownloadFile_RemoveSource(const CPartFile *)
{
	// per-partfile source list is not supported (yet), and IMHO quite useless
}

void ECNotifier::DownloadFile_AddFile(const CPartFile *file)
{
	for (std::map<CECServerSocket *, ECUpdateMsgSource **>::iterator i = m_msg_source.begin();
		i != m_msg_source.end();
		++i) {
		ECUpdateMsgSource **notifier_array = i->second;
		static_cast<ECPartFileMsgSource *>(notifier_array[EC_PARTFILE])->SetNew(file);
	}
	NextPacketToSocket();
}

void ECNotifier::DownloadFile_AddSource(const CPartFile *)
{
	// per-partfile source list is not supported (yet), and IMHO quite useless
}

void ECNotifier::SharedFile_AddFile(const CKnownFile *file)
{
	for (std::map<CECServerSocket *, ECUpdateMsgSource **>::iterator i = m_msg_source.begin();
		i != m_msg_source.end();
		++i) {
		ECUpdateMsgSource **notifier_array = i->second;
		static_cast<ECKnownFileMsgSource *>(notifier_array[EC_KNOWN])->SetNew(file);
	}
	NextPacketToSocket();
}

void ECNotifier::SharedFile_RemoveFile(const CKnownFile *file)
{
	for (std::map<CECServerSocket *, ECUpdateMsgSource **>::iterator i = m_msg_source.begin();
		i != m_msg_source.end();
		++i) {
		ECUpdateMsgSource **notifier_array = i->second;
		static_cast<ECKnownFileMsgSource *>(notifier_array[EC_KNOWN])->SetRemoved(file);
	}
	NextPacketToSocket();
}

void ECNotifier::SharedFile_RemoveAllFiles()
{
	// need to figure out what to do here
}

void ECNotifier::Add_EC_Client(CECServerSocket *sock)
{
	ECUpdateMsgSource **notifier_array = new ECUpdateMsgSource *[EC_STATUS_LAST_PRIO];
	notifier_array[EC_STATUS] = new ECStatusMsgSource();
	notifier_array[EC_SEARCH] = new ECSearchMsgSource();
	notifier_array[EC_PARTFILE] = new ECPartFileMsgSource();
	notifier_array[EC_CLIENT] = new ECClientMsgSource();
	notifier_array[EC_KNOWN] = new ECKnownFileMsgSource();

	m_msg_source[sock] = notifier_array;
}

void ECNotifier::Remove_EC_Client(CECServerSocket *sock)
{
	if (m_msg_source.count(sock)) {
		ECUpdateMsgSource **notifier_array = m_msg_source[sock];

		m_msg_source.erase(sock);

		for (int i = 0; i < EC_STATUS_LAST_PRIO; i++) {
			delete notifier_array[i];
		}
		delete[] notifier_array;
	}
}

void ECNotifier::NextPacketToSocket()
{
	for (std::map<CECServerSocket *, ECUpdateMsgSource **>::iterator i = m_msg_source.begin();
		i != m_msg_source.end();
		++i) {
		CECServerSocket *sock = i->first;
		if (sock->HaveNotificationSupport() && !sock->DataPending()) {
			ECUpdateMsgSource **notifier_array = i->second;
			// Same ownership contract as WriteDoneAndQueueEmpty: the CECPacket from
			// GetNextPacket is caller-owned and SendPacket only serialises it, so wrap it to
			// be freed at scope exit.
			CSmartPtr<CECPacket> packet(GetNextPacket(notifier_array));
			if (packet) {
				// printf("[EC] sending update packet; opcode=%x\n",packet->GetOpCode());
				sock->SendPacket(packet.get());
			}
		}
	}
}

// File_checked_for_headers
