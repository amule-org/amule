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
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
//
// Pure EC-tag-to-State translation layer. No CamuleapiApp dependency
// -- the per-tick orchestration (`RefresherTick` + `TwoPhaseRefresh`)
// lives in RefresherTick.cpp so the unit tests can link these
// transformations in isolation.

#include "Refresher.h"
#include "../LogText.h"

#include "ClientTagNames.h" // Needed for the shared client-tag token decoders

#include "PrefsSchema.h"

#include "State.h"

#include "Constants.h"                            // PS_* / PR_* / US_* / DS_* / OBST_* enums
#include "SourceRoutePolicy.h"                    // ESourceRoute and the contact-route helpers
#include "OtherFunctions.h"                       // GetFiletypeByName for the search-result `type`
#include <common/Path.h>                          // CPath
#include "ClientList.h"                           // buddyState enum (Disconnected/Connecting/Connected)
#include "ClientCredits.h"                        // EIdentState (IS_NOTAVAILABLE / IS_IDENTIFIED / ...)
#include "Server.h"                               // SRV_PR_* server priority constants
#include "RLE.h"                                  // PartFileEncoderData (stateful gap/part decoder)
#include "Types.h"                                // ArrayOfUInts16 / ArrayOfUInts64
#include "include/protocol/ed2k/ClientSoftware.h" // SO_* client-software enum
#include "kademlia/utils/UInt128.h"               // CUInt128 (EC_TAG_KAD_ID payload)

#include <ec/cpp/ECSpecialTags.h>
#include <ec/cpp/ECPacket.h>

#include <tags/FileTags.h> // ED2KFTSTR_* search terms for SearchFileTypeTerm

#include <map>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace webapi
{

const char *ClientSoftwareName(std::uint32_t code)
{
	// Subset that covers the bulk of the live ed2k population -- every client we would ever
	// realistically meet on the wire. SO_UNKNOWN and SO_COMPAT_UNK collapse to "unknown" /
	// "compat" so consumers see a stable label even when amuled could not fingerprint the
	// peer's software.
	switch (code) {
	case SO_EMULE:
		return "emule";
	case SO_CDONKEY:
		return "cdonkey";
	case SO_LXMULE:
		return "lxmule";
	case SO_AMULE:
		return "amule";
	case SO_SHAREAZA:
	case SO_NEW2_SHAREAZA:
	case SO_NEW_SHAREAZA:
		return "shareaza";
	case SO_EMULEPLUS:
		return "emule_plus";
	case SO_HYDRANODE:
		return "hydranode";
	case SO_NEW2_MLDONKEY:
	case SO_MLDONKEY:
	case SO_NEW_MLDONKEY:
		return "mldonkey";
	case SO_LPHANT:
		return "lphant";
	case SO_EDONKEYHYBRID:
		return "edonkey_hybrid";
	case SO_EDONKEY:
		return "edonkey";
	case SO_OLDEMULE:
		return "old_emule";
	case SO_UNKNOWN:
		return "unknown";
	case SO_COMPAT_UNK:
		return "compat";
	default:
		return "unknown";
	}
}
const char *ClientObfuscationName(std::uint8_t code)
{
	switch (code) {
	case OBST_UNDEFINED:
		return "undefined";
	case OBST_ENABLED:
		return "enabled";
	case OBST_SUPPORTED:
		return "supported";
	case OBST_NOT_SUPPORTED:
		return "not_supported";
	case OBST_DISABLED:
		return "disabled";
	default:
		return "unknown";
	}
}
// Map the route nibble of EC_TAG_CLIENT_CONTACT_ROUTE (ESourceRoute, SourceRoutePolicy.h) to a
// stable lowercase token. Empty when no contact has been attempted, which reads as null.
std::string ContactRouteName(std::uint8_t packed)
{
	switch (UnpackContactRoute(packed)) {
	case EContactRouteReport::Dial:
		return "dial";
	case EContactRouteReport::DirectUdpCallback:
		return "direct_udp_callback";
	case EContactRouteReport::ServerCallback:
		return "server_callback";
	case EContactRouteReport::KadBuddy:
		return "kad_buddy";
	case EContactRouteReport::ForeignNatCallback:
		return "foreign_nat_callback";
	case EContactRouteReport::ServerHolePunch:
		return "server_hole_punch";
	case EContactRouteReport::NatCallback:
		return "nat_callback";
	case EContactRouteReport::DirectNatT:
		return "direct_natt";
	case EContactRouteReport::None:
		break;
	}
	return std::string();
}

// Map the route nibble of EC_TAG_CLIENT_CONNECTION_ROUTE (EConnectionRoute, SourceRoutePolicy.h)
// to a stable lowercase token. Empty before the first connection, which reads as null.
std::string ConnectionRouteName(std::uint8_t packed)
{
	switch (UnpackConnectionRoute(packed)) {
	case EConnectionRoute::Dial:
		return "dial";
	case EConnectionRoute::Inbound:
		return "inbound";
	case EConnectionRoute::ServerCallback:
		return "server_callback";
	case EConnectionRoute::KadBuddyCallback:
		return "kad_buddy_callback";
	case EConnectionRoute::DirectUdpCallback:
		return "direct_udp_callback";
	case EConnectionRoute::ForeignNatCallback:
		return "foreign_nat_callback";
	case EConnectionRoute::ServerHolePunch:
		return "server_hole_punch";
	case EConnectionRoute::NatCallback:
		return "nat_callback";
	case EConnectionRoute::AnsweredServerCallback:
		return "answered_server_callback";
	case EConnectionRoute::AnsweredKadCallback:
		return "answered_kad_buddy_callback";
	case EConnectionRoute::AnsweredDirectCallback:
		return "answered_direct_udp_callback";
	case EConnectionRoute::AnsweredNatCallback:
		return "answered_nat_callback";
	case EConnectionRoute::KadBuddyRendezvous:
		return "kad_buddy_rendezvous";
	case EConnectionRoute::AnsweredKadBuddyRendezvous:
		return "answered_kad_buddy_rendezvous";
	case EConnectionRoute::None:
		break;
	}
	return std::string();
}

std::string ConnectionTransportName(std::uint8_t packed)
{
	switch (UnpackConnectionTransport(packed)) {
	case EConnectionTransport::UTP:
		return "utp";
	case EConnectionTransport::QUIC:
		return "quic";
	case EConnectionTransport::TCP:
		break;
	}
	return "tcp";
}

namespace
{

const char *Ed2kStateString(const CEC_ConnState_Tag *conn)
{
	if (!conn)
		return "disconnected";
	if (conn->IsConnectedED2K())
		return "connected";
	if (conn->IsConnectingED2K())
		return "connecting";
	return "disconnected";
}

const char *KadStateString(const CEC_ConnState_Tag *conn)
{
	// Kad has a "running but disconnected" mode (peer-discovery active, no contact-routing
	// yet); collapse it into "connecting" so the API surface uses three states uniformly for
	// both networks.
	if (!conn || !conn->IsKadRunning())
		return "disabled";
	if (conn->IsConnectedKademlia())
		return "connected";
	return "connecting";
}

// As above, but an unset address formats as empty rather than "0.0.0.0". The peer and
// server fields use 0 for "not known" and emit the key as null on it, whereas the Kad
// fields report the quad verbatim -- the only difference there has ever been between
// these two.
std::string FormatClientIpv4(std::uint32_t ip_lsb_first)
{
	return ip_lsb_first == 0 ? std::string() : IPv4ToDotted(ip_lsb_first);
}

} // namespace

void ParseStatusFromPacket(const CECPacket *resp, StatusSnapshot &out)
{
	if (!resp)
		return;

	const CEC_ConnState_Tag *conn =
		static_cast<const CEC_ConnState_Tag *>(resp->GetTagByName(EC_TAG_CONNSTATE));

	out.ed2k_state = Ed2kStateString(conn);
	out.kad_state = KadStateString(conn);

	if (conn) {
		// Only meaningful while connected: with no EC_TAG_ED2K_ID the id reads 0, and
		// HasLowID() is "id < HIGHEST_LOWID_ED2K_KAD", so a disconnected daemon would
		// otherwise be reported as a LowID.
		out.ed2k_high_id = conn->IsConnectedED2K() && !conn->HasLowID();
		// Gated: IsKadFirewalled() reads a connstate bit that survives a disconnect, so an
		// unconnected daemon answered `true` -- a reachability verdict about a network it is
		// not on.
		if (conn->IsConnectedKademlia()) {
			out.kad_firewalled_tcp = conn->IsKadFirewalled();
			out.has_kad_firewalled_tcp = true;
		}
		if (conn->IsConnectedED2K()) {
			// 0xffffffff is the "connect in flight, no id yet" sentinel
			// (ECSpecialCoreTags.cpp) and must not reach a consumer.
			const std::uint32_t id = static_cast<std::uint32_t>(conn->GetEd2kId());
			if (id != 0xffffffffu) {
				out.ed2k_user_id = id;
				// A HighID *is* our public address, LSB-first, the same layout
				// EC_TAG_CLIENT_USER_IP uses. A LowID is a small number the server
				// picked and carries no address.
				if (out.ed2k_high_id) {
					out.ed2k_public_ip = IPv4ToDotted(id);
				}
			}
			const CECTag *server = conn->GetTagByName(EC_TAG_SERVER);
			if (server) {
				const CECTag *name = server->GetTagByName(EC_TAG_SERVER_NAME);
				if (name) {
					out.server_name = std::string(name->GetStringData().utf8_str());
				}
				// Not StringIP(): every overload appends ":port" and wraps the result
				// in brackets, which would contradict `server_ip`'s declared dotted-quad
				// contract. The port stays in
				// `server_port`.
				out.server_ip = FormatClientIpv4(server->GetIPv4Data().IP());
				out.server_port = server->GetIPv4Data().m_port;
			}
			uint32 ed2kSince = 0;
			if (conn->GetED2KConnectedSince(ed2kSince)) {
				out.ed2k_connected_since = ed2kSince;
			}
		}
		if (conn->IsConnectedKademlia()) {
			uint32 kadSince = 0;
			if (conn->GetKadConnectedSince(kadSince)) {
				out.kad_connected_since = kadSince;
			}
		}
		out.ipv6_reported = conn->GetIPv6State(out.ipv6_state);
		wxString ipv6PublicIP;
		if (out.ipv6_reported && conn->GetIPv6PublicIP(ipv6PublicIP)) {
			out.ipv6_public_ip = std::string(ipv6PublicIP.utf8_str());
		}
	}

	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_DL_SPEED)) {
		out.download_bytes_per_second = static_cast<std::uint64_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_UL_SPEED)) {
		out.upload_bytes_per_second = static_cast<std::uint64_t>(t->GetInt());
	}
	auto optional_stat = [&](ec_tagname_t name, OptionalStat &value) {
		if (const CECTag *tag = resp->GetTagByName(name)) {
			value.value = tag->GetInt();
			value.present = true;
		}
	};
	optional_stat(EC_TAG_STATS_SESSION_SENT_BYTES, out.session_sent_bytes);
	optional_stat(EC_TAG_STATS_SESSION_RECEIVED_BYTES, out.session_received_bytes);
	optional_stat(EC_TAG_STATS_ACTIVE_CONNECTIONS, out.active_connections);
	optional_stat(EC_TAG_STATS_UPTIME_SECONDS, out.uptime_seconds);
	optional_stat(EC_TAG_STATS_CPU_MILLISECONDS, out.cpu_milliseconds);
	optional_stat(EC_TAG_STATS_RESIDENT_MEMORY_BYTES, out.resident_memory_bytes);
	optional_stat(EC_TAG_STATS_TOTAL_SENT_BYTES, out.total_sent_bytes);
	optional_stat(EC_TAG_STATS_TOTAL_RECEIVED_BYTES, out.total_received_bytes);
	optional_stat(EC_TAG_STATS_UL_SPEED_LIMIT, out.upload_limit_bytes_per_second);
	optional_stat(EC_TAG_STATS_DL_SPEED_LIMIT, out.download_limit_bytes_per_second);
	optional_stat(EC_TAG_STATS_SHARED_FILE_COUNT, out.shared_file_count);
	optional_stat(EC_TAG_STATS_BANNED_COUNT, out.banned_client_count);

	// Overhead rates and free space ride the same EC_DETAIL_FULL response. The two disk
	// figures are cast through int64 on purpose: amuled's FREE_SPACE_UNKNOWN is -1 and the
	// serializer casts it to uint64, so an unsigned read would turn "unknown" into
	// 18446744073709551615.
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_UP_OVERHEAD)) {
		out.upload_overhead_bytes_per_second = static_cast<std::uint64_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_DOWN_OVERHEAD)) {
		out.download_overhead_bytes_per_second = static_cast<std::uint64_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_TEMP_FREE_SPACE)) {
		out.temp_free_bytes = static_cast<std::int64_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_INCOMING_FREE_SPACE)) {
		out.incoming_free_bytes = static_cast<std::int64_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_UL_QUEUE_LEN)) {
		out.ul_queue_len = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_TOTAL_SRC_COUNT)) {
		out.total_src_count = static_cast<std::uint32_t>(t->GetInt());
	}
	// ed2k network aggregate -- the same EC_OP_STAT_REQ response already carries KAD_USERS /
	// KAD_FILES, plus ED2K_USERS / ED2K_FILES next to them, so /status can surface
	// ed2k.network.{users,files} with no extra roundtrip.
	//
	// Gated on being connected: amuled emits these tags unconditionally, above its own `if
	// (IsConnected())` block, and CServerList::GetUserFileStatus sums the whole known server
	// list, so nothing zeroes them on disconnect.
	if (out.ed2k_state == "connected") {
		if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_ED2K_USERS)) {
			out.ed2k_users = static_cast<std::uint32_t>(t->GetInt());
		}
		if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_ED2K_FILES)) {
			out.ed2k_files = static_cast<std::uint32_t>(t->GetInt());
		}
		out.has_ed2k_network = true;
	}
	// Version-check result, present only once the daemon has completed a check.
	// LATEST carries the release string; OUTDATED is an empty presence marker.
	if (const CECTag *t = resp->GetTagByName(EC_TAG_GENERAL_VERSION_CHECK_LATEST)) {
		out.version_check_done = true;
		out.version_check_latest = std::string(t->GetStringData().utf8_str());
		out.version_check_outdated =
			resp->GetTagByName(EC_TAG_GENERAL_VERSION_CHECK_OUTDATED) != nullptr;
		if (const CECTag *ts = resp->GetTagByName(EC_TAG_GENERAL_VERSION_CHECK_TIMESTAMP)) {
			out.version_check_timestamp = static_cast<std::uint64_t>(ts->GetInt());
		}
	}
	// Nickname intentionally absent: it is not shipped in the EC_OP_STAT_REQ
	// response, and /preferences exposes it instead.
}

namespace
{

// PartFile status code (PS_*, Constants.h) -> wire string. amule has more codes than the
// API surface. "downloading" is overloaded: it covers PS_READY (the daemon's
// "transferring" state) AND PS_EMPTY (no sources right now but the file is not paused) --
// clients distinguish by reading `speed_bytes_per_second` and `sources.transferring`.
const char *DownloadStatusName(std::uint8_t ps_code, bool stopped)
{
	// PS_COMPLETE / PS_COMPLETING take priority over `stopped`: amuled holds finished
	// downloads in `m_completedDownloads` with EC_TAG_PARTFILE_STOPPED set, so a naive `if
	// (stopped) return "paused"` early-out masks every cleared-pending file as still-paused.
	// The "completed" wire string is reserved for "in m_completedDownloads, awaiting clear".
	if (ps_code == PS_COMPLETE)
		return "completed";
	if (ps_code == PS_COMPLETING)
		return "completing";

	if (stopped)
		return "stopped"; // stop = pause + drop all sources +
				  // stop searching; the daemon reports it as PS_PAUSED with
				  // EC_TAG_PARTFILE_STOPPED set, surfaced here as a distinct
				  // wire status so clients can tell it apart from a plain
				  // pause (see /downloads PATCH status="stopped")
	switch (ps_code) {
	case PS_READY:
		return "downloading";
	case PS_EMPTY:
		return "downloading";
	case PS_WAITING_FOR_HASH:
		return "waiting";
	case PS_HASHING:
		return "hashing";
	case PS_ERROR:
		return "erroneous";
	case PS_INSUFFICIENT:
		return "insufficient_disk";
	case PS_PAUSED:
		return "paused";
	case PS_ALLOCATING:
		return "allocating";
	default:
		return "unknown";
	}
}

// The auto-priority flag is encoded as `prio + 10`, NOT bit-7 (`& 0x80`) -- the pattern
// amule-remote-gui.cpp uses. Same encoding for EC_TAG_KNOWNFILE_PRIO (shared, up-side) and
// EC_TAG_PARTFILE_PRIO (downloads, down-side). Using bit-7 here silently mis-labels every
// auto-priority entry as "normal", because the PR_* enum values are tiny and never overlap
// 0x80.
constexpr std::uint8_t kAutoPriorityOffset = 10;

// Decodes the shared `+ 10` auto-flag offset carried by both EC_TAG_PARTFILE_PRIO and
// EC_TAG_KNOWNFILE_PRIO: a raw code >= 10 is an auto entry whose base level is `raw - 10`.
// Returns the base level as a wire string and reports the auto flag via `auto_out`.
const char *PriorityName(std::uint8_t pr_code_raw, bool &auto_out)
{
	std::uint8_t pr;
	if (pr_code_raw >= kAutoPriorityOffset) {
		pr = pr_code_raw - kAutoPriorityOffset;
		auto_out = true;
	} else {
		pr = pr_code_raw;
		auto_out = false;
	}
	switch (pr) {
	case PR_VERY_LOW:
		return "very_low";
	case PR_LOW:
		return "low";
	case PR_NORMAL:
		return "normal";
	case PR_HIGH:
		return "high";
	case PR_VERYHIGH:
		return "release";
	case PR_AUTO:
		auto_out = true;
		return "auto";
	default:
		return "normal";
	}
}

} // namespace

namespace
{

// Lowercase 32-char hex MD4 from a tag.
std::string TagHashLower(const CEC_SharedFile_Tag *sf)
{
	std::string h(sf->FileHashString().utf8_str());
	std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return std::tolower(c); });
	return h;
}

// Decode the base CKnownFile detail tags carried by BOTH EC_TAG_PARTFILE and
// EC_TAG_KNOWNFILE (via the CEC_SharedFile_Tag base ctor), so the download and shared
// detail endpoints share one decode. Detail-only, and INC-safe: only assigns when a tag is
// present this frame.
void MergeKnownFileDetail(const CECTag *t, FileSnapshot &f)
{
	if (const CECTag *aich = t->GetTagByName(EC_TAG_KNOWNFILE_AICH_MASTERHASH))
		f.aich_hash = std::string(aich->GetStringData().utf8_str());
	std::uint32_t q = 0;
	if (t->AssignIfExist(EC_TAG_KNOWNFILE_ON_QUEUE, q))
		f.queued_count = q;
	if (const CECTag *fn = t->GetTagByName(EC_TAG_KNOWNFILE_FILENAME))
		f.part_met_basename = std::string(fn->GetStringData().utf8_str());
	if (const CECTag *pathTag = t->GetTagByName(EC_TAG_KNOWNFILE_PATH))
		f.on_disk_dir = std::string(pathTag->GetStringData().utf8_str());
	// The user's own comment + rating (issue #419).
	if (const CECTag *cm = t->GetTagByName(EC_TAG_KNOWNFILE_COMMENT))
		f.comment = std::string(cm->GetStringData().utf8_str());
	std::uint32_t rt = 0;
	if (t->AssignIfExist(EC_TAG_KNOWNFILE_RATING, rt))
		f.rating = static_cast<std::int32_t>(rt);
	// Audio/video media metadata. amuled emits these only for probed files, so
	// any one present this frame marks the file as having media.
	{
		std::uint32_t v = 0;
		if (t->AssignIfExist(EC_TAG_KNOWNFILE_MEDIA_LENGTH, v)) {
			f.media.duration_seconds = v;
		}
		if (t->AssignIfExist(EC_TAG_KNOWNFILE_MEDIA_BITRATE, v)) {
			f.media.bitrate_kilobits_per_second = v;
		}
	}
	if (const CECTag *x = t->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_CODEC)) {
		f.media.codec = std::string(x->GetStringData().utf8_str());
	}
	if (const CECTag *x = t->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_ARTIST)) {
		f.media.artist = std::string(x->GetStringData().utf8_str());
	}
	if (const CECTag *x = t->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_ALBUM)) {
		f.media.album = std::string(x->GetStringData().utf8_str());
	}
	if (const CECTag *x = t->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_TITLE)) {
		f.media.title = std::string(x->GetStringData().utf8_str());
	}
	// Derived from what the snapshot now holds rather than latched true by whichever tag
	// happened to arrive. A zero / empty value is the daemon clearing that field, so latching
	// would report has_media on a file whose every field has since been cleared.
	f.has_media = f.media.duration_seconds != 0 || f.media.bitrate_kilobits_per_second != 0 ||
		      !f.media.codec.empty() || !f.media.artist.empty() || !f.media.album.empty() ||
		      !f.media.title.empty();
}

// Merge a CEC_PartFile_Tag's PRESENT child tags into an existing FileSnapshot. Absent tags
// leave the corresponding field unchanged -- that is the point of INC mode. Identity (name,
// ed2k_link, size, priority) lives at the top level because both walkers populate it;
// download-specific stats land in `f.download`. The caller sets f.ecid + f.hash on first
// encounter and flips f.is_downloading. `is_new` is used only for the status-string
// re-derive.
void MergePartFileTag(const CEC_PartFile_Tag *pf, FileSnapshot &f, bool is_new)
{
	wxString fn;
	if (pf->FileName(fn)) {
		f.name = std::string(fn.utf8_str());
	}
	{
		const wxString link = pf->FileEd2kLink();
		if (!link.IsEmpty()) {
			f.ed2k_link = std::string(link.utf8_str());
		}
	}
	{
		std::uint64_t v = f.size;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SIZE_FULL, v))
			f.size = v;
	}
	{
		std::uint64_t v = f.download.completed_bytes;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SIZE_DONE, v))
			f.download.completed_bytes = v;
	}
	{
		std::uint64_t v = f.download.transferred_bytes;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SIZE_XFER, v))
			f.download.transferred_bytes = v;
	}
	{
		std::uint32_t v = f.download.speed_bytes_per_second;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SPEED, v))
			f.download.speed_bytes_per_second = v;
	}
	{
		// Status + stopped flag interact -- re-derive the wire string
		// whenever either changed.
		std::uint8_t fs = 0;
		bool stopped = false;
		const bool fs_present = pf->AssignIfExist(EC_TAG_PARTFILE_STATUS, fs);
		const bool stop_present = pf->AssignIfExist(EC_TAG_PARTFILE_STOPPED, stopped);
		if (fs_present || stop_present || is_new) {
			f.download.status = DownloadStatusName(
				fs_present ? fs : pf->FileStatus(), stop_present ? stopped : pf->Stopped());
		}
	}
	{
		std::uint8_t pr_raw = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_PRIO, pr_raw)) {
			bool prio_auto = false;
			f.download.priority = PriorityName(pr_raw, prio_auto);
			f.download.priority_auto = prio_auto;
		}
	}
	{
		// Upload priority also rides on the partfile tag (the base CEC_SharedFile_Tag ctor adds
		// EC_TAG_KNOWNFILE_PRIO). Capture it here, from the file's first downloading tick, so a
		// partfile that starts sharing only later still has a shared `priority`: by then the tag
		// is suppressed.
		std::uint8_t up_raw = 0;
		if (pf->AssignIfExist(EC_TAG_KNOWNFILE_PRIO, up_raw)) {
			bool up_auto = false;
			f.shared.priority = PriorityName(up_raw, up_auto);
			f.shared.priority_auto = up_auto;
		}
	}
	{
		std::uint32_t cat = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_CAT, cat))
			f.download.category = cat;
	}
	{
		std::uint16_t v = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT, v))
			f.download.sources_total = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_NOT_CURRENT, v))
			f.download.sources_unavailable = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_XFER, v))
			f.download.sources_transferring = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_A4AF, v))
			f.download.sources_a4af = v;
	}
	{
		std::uint32_t v = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_LAST_RECV, v))
			f.download.last_received_at = v;
	}
	// Detail-only fields (surfaced on GET /downloads/{hash} only).
	{
		std::uint32_t v = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_LAST_SEEN_COMP, v))
			f.download.last_seen_complete_at = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_DOWNLOAD_ACTIVE, v))
			f.download.active_seconds = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_SAVED_ICH, v))
			f.download.ich_recovered_packet_count = v;
	}
	{
		std::uint16_t v = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_AVAILABLE_PARTS, v))
			f.download.available_part_count = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_HASHED_PART_COUNT, v))
			f.download.hashed_part_count = v;
	}
	{
		std::uint64_t v = 0;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_LOST_CORRUPTION, v))
			f.download.lost_to_corruption_bytes = v;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_GAINED_COMPRESSION, v))
			f.download.gained_by_compression_bytes = v;
	}
	// Per-source comments/ratings. The EC container packs four children per source, evaluated
	// by index: username, filename, rating (int8; -1 = unrated), comment. Rebuild whenever the
	// container is present -- it is CValueMap-suppressed when unchanged, so absent keeps the
	// prior list.
	if (const CECTag *cont = pf->GetTagByName(EC_TAG_PARTFILE_COMMENTS)) {
		std::vector<const CECTag *> kids;
		for (const CECTag &kid : *cont)
			kids.push_back(&kid);
		f.download.source_comments.clear();
		for (std::size_t i = 0; i + 3 < kids.size(); i += 4) {
			FileSnapshot::DownloadSide::SourceComment c;
			c.username = std::string(kids[i]->GetStringData().utf8_str());
			c.filename = std::string(kids[i + 1]->GetStringData().utf8_str());
			c.rating =
				static_cast<std::int32_t>(static_cast<std::int64_t>(kids[i + 2]->GetInt()));
			c.comment = std::string(kids[i + 3]->GetStringData().utf8_str());
			f.download.source_comments.push_back(std::move(c));
		}
	}
	// Whether an on-demand Kad notes lookup is currently running (issue #434).
	if (const CECTag *ks = pf->GetTagByName(EC_TAG_PARTFILE_KAD_COMMENT_SEARCHING)) {
		f.download.kad_comment_searching = ks->GetInt() != 0;
	}
	// Source-reported filenames. amuled delta-encodes the container keyed by a stable per-name
	// id: a child carrying a name subtag is a new/updated entry, a child with COUNTS==0 and no
	// name is a removal, otherwise a count update. The container is only sent when something
	// changed.
	if (const CECTag *names = pf->GetTagByName(EC_TAG_PARTFILE_SOURCE_NAMES)) {
		for (const CECTag &child : *names) {
			const std::uint32_t id = static_cast<std::uint32_t>(child.GetInt());
			const CECTag *name_tag = child.GetTagByName(EC_TAG_PARTFILE_SOURCE_NAMES);
			const CECTag *count_tag = child.GetTagByName(EC_TAG_PARTFILE_SOURCE_NAMES_COUNTS);
			const std::uint32_t count =
				count_tag ? static_cast<std::uint32_t>(count_tag->GetInt()) : 0;
			if (name_tag) {
				FileSnapshot::DownloadSide::SourceName sn;
				sn.name = std::string(name_tag->GetStringData().utf8_str());
				sn.count = count;
				f.download.source_names[id] = std::move(sn);
			} else if (count == 0) {
				f.download.source_names.erase(id);
			} else {
				auto mit = f.download.source_names.find(id);
				if (mit != f.download.source_names.end())
					mit->second.count = count;
			}
		}
	}
	// A4AF (issue #421): the auto flag + the full source-ECID list.
	{
		bool v = false;
		if (pf->AssignIfExist(EC_TAG_PARTFILE_A4AFAUTO, v))
			f.download.a4af_auto = v;
	}
	// amuled rebuilds the whole A4AF-source container when it changes, so
	// replace the list wholesale when present (absent = unchanged, keep).
	if (const CECTag *a4af = pf->GetTagByName(EC_TAG_PARTFILE_A4AF_SOURCES)) {
		f.download.a4af_sources.clear();
		for (const CECTag &src : *a4af)
			f.download.a4af_sources.push_back(static_cast<std::uint32_t>(src.GetInt()));
	}
	// Base CKnownFile detail tags (aich_hash, upload_queue_count, part_file_name).
	MergeKnownFileDetail(pf, f);
	// Recompute percent unconditionally -- both inputs may have moved.
	f.download.percent = (f.size > 0) ? (static_cast<double>(f.download.completed_bytes) * 100.0 /
						    static_cast<double>(f.size))
					  : 0.0;
}

// State-code -> wire-string decoders for the four enums amule ships on
// EC_TAG_CLIENT_*_STATE. Wire forms are snake_case names of our own, not the Constants.h
// identifiers lowercased, and all fall back to "unknown".

const char *ClientUploadStateName(std::uint8_t code)
{
	switch (code) {
	case US_UPLOADING:
		return "uploading";
	case US_ONUPLOADQUEUE:
		return "queued";
	case US_WAITCALLBACK:
		return "waiting_callback";
	case US_CONNECTING:
		return "connecting";
	case US_PENDING:
		return "pending";
	case US_LOWTOLOWIP:
		return "low_to_low_ip";
	case US_BANNED:
		return "banned";
	case US_ERROR:
		return "error";
	case US_NONE:
		return "idle";
	default:
		return "unknown";
	}
}

const char *ClientDownloadStateName(std::uint8_t code)
{
	switch (code) {
	case DS_DOWNLOADING:
		return "downloading";
	case DS_ONQUEUE:
		return "queued";
	case DS_CONNECTED:
		return "connected";
	case DS_CONNECTING:
		return "connecting";
	case DS_WAITCALLBACK:
		return "waiting_callback";
	case DS_WAITCALLBACKKAD:
		return "waiting_callback_kad";
	case DS_REQHASHSET:
		return "requesting_hashset";
	case DS_NONEEDEDPARTS:
		return "no_needed_parts";
	case DS_TOOMANYCONNS:
		return "too_many_connections";
	case DS_TOOMANYCONNSKAD:
		return "too_many_connections_kad";
	case DS_LOWTOLOWIP:
		return "low_to_low_ip";
	case DS_BANNED:
		return "banned";
	case DS_ERROR:
		return "error";
	case DS_NONE:
		return "idle";
	case DS_REMOTEQUEUEFULL:
		return "remote_queue_full";
	default:
		return "unknown";
	}
}

const char *ClientIdentStateName(std::uint8_t code)
{
	switch (code) {
	case IS_NOTAVAILABLE:
		return "not_available";
	case IS_IDNEEDED:
		return "id_needed";
	case IS_IDENTIFIED:
		return "identified";
	case IS_IDFAILED:
		return "id_failed";
	case IS_IDBADGUY:
		return "bad_guy";
	default:
		return "unknown";
	}
}

// Decode one per-part BitVector tag into a bool vector.
//
// Two shapes on the wire, and the empty one is the trap: for EC_TAG_CLIENT_PART_STATUS the
// core sends a tag with no payload when the peer holds EVERY part, so an empty tag means
// "full", not "unknown". The caller learns that through `out_all` because the true length
// is the file's part count, which is known only where the row is rendered.
//
// The shorthand is download-side ONLY. EC_TAG_CLIENT_UPLOAD_PART_STATUS is always sent as
// a buffer, so a full uploader arrives as an all-ones bitmap. An empty UPLOAD tag is narrow
// but possible -- a zero-byte file, for which CKnownFile sets part count 0 -- and is dropped
// by the renderer's `part_count == 0` guard, which is therefore load-bearing, not dead code.
//
// The buffer holds ceil(bits/8) bytes, so decoding yields a multiple of 8 and the tail
// beyond the file's part count is padding for the renderer to trim.
void DecodePartStatusTag(const CECTag *client_tag,
	ec_tagname_t tag_name,
	std::vector<bool> &out_bits,
	bool &out_all,
	bool &out_present)
{
	const CECTag *t = client_tag->GetTagByName(tag_name);
	if (!t) {
		return; // absent => unchanged
	}
	out_present = true;
	if (!t->IsCustom() || t->GetTagDataLen() == 0) {
		out_all = true;
		out_bits.clear();
		return;
	}
	out_all = false;
	const auto *buf = static_cast<const std::uint8_t *>(t->GetTagData());
	const std::size_t len = t->GetTagDataLen();
	out_bits.assign(len * 8, false);
	for (std::size_t i = 0; i < len * 8; ++i) {
		out_bits[i] = (buf[i / 8] & (1u << (i & 7))) != 0;
	}
}

// Merge a `CEC_UpDownClient_Tag` into an existing ClientSnapshot. On a cache-miss the
// caller pre-populates ecid + hashes; on a hit the AssignIfExist pattern leaves cached
// values intact when the tag is CValueMap-suppressed.
void MergeClientTag(const CEC_UpDownClient_Tag *c, ClientSnapshot &cs, bool is_new, const FileMap &files)
{
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_NAME)) {
		cs.client_name = std::string(t->GetStringData().utf8_str());
	}
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_HASH)) {
		cs.user_hash = std::string(t->GetMD4Data().Encode().Lower().utf8_str());
	}
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_USER_IP, v))
			cs.ip = FormatClientIpv4(v);
	}
	// Present and empty means the address went; absent means unchanged, or an older daemon.
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_USER_IPV6)) {
		cs.ipv6 = std::string(t->GetStringData().utf8_str());
	}
	{
		std::uint16_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_USER_PORT, v))
			cs.port = v;
	}
	// Peer country ISO code (#439). Tag-present (even empty) is the daemon's
	// authoritative answer; tag-absent leaves the cached value intact.
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_COUNTRY)) {
		cs.country_code = std::string(t->GetStringData().utf8_str());
	}
	std::uint32_t soft_code = static_cast<std::uint32_t>(SO_UNKNOWN);
	if (c->AssignIfExist(EC_TAG_CLIENT_SOFTWARE, soft_code))
		cs.software = ClientSoftwareName(soft_code);

	// software_version: the daemon formats this with gettext -- an unidentified peer yields
	// _("Unknown"), which is "Desconocido" on a Spanish daemon and would leak the daemon locale
	// into the English-only API. So key off the locale-independent numeric software code
	// instead: a peer the daemon could not identify (SO_UNKNOWN, exactly the branch that sets
	// the translated string) never has the string read at all, and is left empty -- which
	// reaches the wire as null, since software_version is free text, not an enum.
	if (!cs.software.empty() && cs.software != "unknown") {
		if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_SOFT_VER_STR)) {
			cs.software_version = std::string(t->GetStringData().utf8_str());
		}
	} else {
		cs.software_version.clear();
	}
	// reported_os is the peer's own self-reported OS string (raw external data,
	// not gettext-translated), so it carries no locale leak. Often empty.
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_OS_INFO)) {
		cs.reported_os = std::string(t->GetStringData().utf8_str());
	}
	{
		std::uint8_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_UPLOAD_STATE, v)) {
			cs.upload_state = ClientUploadStateName(v);
		} else if (is_new) {
			cs.upload_state = "unknown";
		}
	}
	{
		std::uint8_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_DOWNLOAD_STATE, v)) {
			cs.download_state = ClientDownloadStateName(v);
		} else if (is_new) {
			cs.download_state = "unknown";
		}
	}
	{
		// Absent on a core older than the tag: the guard leaves 0, no ask scheduled.
		std::uint64_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_NEXT_ASK_AT, v)) {
			cs.next_ask_at = v;
		}
	}
	{
		std::uint8_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_IDENT_STATE, v)) {
			cs.ident_state = ClientIdentStateName(v);
		} else if (is_new) {
			cs.ident_state = "unknown";
		}
	}
	{
		// Tag-present is the daemon's answer either way; tag-absent leaves the cached value
		// alone. has_connected stays false only for a daemon that never sends it at all, and
		// that reaches the wire as null.
		bool v = false;
		if (c->AssignIfExist(EC_TAG_CLIENT_CONNECTED, v)) {
			cs.connected = v;
			cs.has_connected = true;
		}
	}
	// REMOTE_FILENAME = the file we are downloading from this peer
	// (`m_clientFilename`, set from OP_REQFILENAMEANSWER). INC_UPDATE only.
	wxString fn;
	if (c->RemoteFilename(fn)) {
		cs.download_file_name = std::string(fn.utf8_str());
	}
	// UPLOAD_FILE / REQUEST_FILE carry amuled-side ECIDs (the unified m_FileEncoder map's
	// IDs), which is what `files` is keyed by, so resolve to MD4 hashes with a lookup per
	// transferring peer. Empty hash if the ECID is not there -- the file may have been removed
	// between the file walkers and this one.
	//
	// A zero ECID is the core saying "no file", not "unchanged". Reading 0 as absent left the
	// last hash cached forever, so a peer that finished downloading kept its `role: "source"`
	// row for as long as it stayed in clientlist.
	//
	// Whenever the hash moves, the matching per-part bitmap has to go with it:
	// CUpDownClient::SetReqFile clears m_downPartStatus without repopulating it and the core
	// then sends no PART_STATUS until the peer answers for the new file, so a bitmap kept
	// across the change describes the OLD file.
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_UPLOAD_FILE, v)) {
			std::string next;
			if (v != 0) {
				const auto it = files.find(v);
				if (it != files.end())
					next = it->second.hash;
			}
			if (next != cs.upload_file_hash) {
				cs.upload_file_hash = std::move(next);
				cs.upload_part_status.clear();
				cs.upload_part_status_all = false;
				cs.has_upload_part_status = false;
			}
		}
	}
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_REQUEST_FILE, v)) {
			std::string next;
			if (v != 0) {
				const auto it = files.find(v);
				if (it != files.end())
					next = it->second.hash;
			}
			if (next != cs.download_file_hash) {
				cs.download_file_hash = std::move(next);
				cs.part_status.clear();
				cs.part_status_all = false;
				cs.has_part_status = false;
			}
		}
	}
	{
		std::uint64_t v = cs.uploaded_bytes_session;
		if (c->AssignIfExist(EC_TAG_CLIENT_UPLOAD_SESSION, v))
			cs.uploaded_bytes_session = v;
	}
	{
		std::uint64_t v = cs.downloaded_bytes_session;
		if (c->AssignIfExist(EC_TAG_PARTFILE_SIZE_XFER, v))
			cs.downloaded_bytes_session = v;
	}
	{
		std::uint64_t v = cs.uploaded_bytes_total;
		if (c->AssignIfExist(EC_TAG_CLIENT_UPLOAD_TOTAL, v))
			cs.uploaded_bytes_total = v;
	}
	{
		std::uint64_t v = cs.downloaded_bytes_total;
		if (c->AssignIfExist(EC_TAG_CLIENT_DOWNLOAD_TOTAL, v))
			cs.downloaded_bytes_total = v;
	}
	{
		std::uint32_t v = cs.upload_speed_bytes_per_second;
		if (c->AssignIfExist(EC_TAG_CLIENT_UP_SPEED, v))
			cs.upload_speed_bytes_per_second = v;
	}
	{
		// EC_TAG_CLIENT_DOWN_SPEED is emitted as a double-encoded CECTag (KBps as a double).
		// AssignIfExist with a uint will not pick it up cleanly, so extract via the typed read
		// and convert.
		if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_DOWN_SPEED)) {
			const double kBps = t->GetDoubleData();
			cs.download_speed_bytes_per_second = static_cast<std::uint32_t>(kBps * 1024.0);
		}
	}
	{
		std::uint32_t v = cs.upload_queue_position;
		if (c->AssignIfExist(EC_TAG_CLIENT_WAITING_POSITION, v))
			cs.upload_queue_position = v;
	}
	{
		std::uint64_t v = cs.upload_wait_started_at;
		if (c->AssignIfExist(EC_TAG_CLIENT_UPLOAD_WAIT_STARTED_AT, v))
			cs.upload_wait_started_at = v;
	}
	{
		std::uint64_t v = cs.last_upload_request_at;
		if (c->AssignIfExist(EC_TAG_CLIENT_LAST_UPLOAD_REQUEST_AT, v))
			cs.last_upload_request_at = v;
	}
	{
		std::uint16_t v = cs.upload_turn_failures;
		if (c->AssignIfExist(EC_TAG_CLIENT_UPLOAD_TURN_FAILURES, v))
			cs.upload_turn_failures = v;
	}
	{
		std::uint16_t v = cs.remote_queue_position;
		if (c->AssignIfExist(EC_TAG_CLIENT_REMOTE_QUEUE_RANK, v))
			cs.remote_queue_position = v;
	}
	{
		std::uint32_t v = cs.score;
		if (c->AssignIfExist(EC_TAG_CLIENT_SCORE, v))
			cs.score = v;
	}
	{
		std::uint8_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_OBFUSCATION_STATUS, v)) {
			cs.obfuscation_state = ClientObfuscationName(v);
		}
	}
	{
		// Taken as delivered. The daemon already dropped the bits it does not know
		// (CPeerCapabilities::SetFromWire), and re-masking here would put a second copy of that
		// mask in the tree, free to drift from the one that saw the handshake.
		std::uint32_t v = cs.protocol_extensions;
		if (c->AssignIfExist(EC_TAG_CLIENT_MOD_CAPABILITIES, v))
			cs.protocol_extensions = v;
	}
	{
		bool v = false;
		if (c->AssignIfExist(EC_TAG_CLIENT_FRIEND_SLOT, v))
			cs.friend_slot = v;
	}

	// --- Detail-only fields -----------------------------
	// All already on the INC_UPDATE wire but not surfaced by the list.
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_USER_ID, v)) {
			cs.ed2k_user_id = v;
			// A LowID peer has a hybrid id below 0x1000000 (IsLowID()); inline the
			// ed2k-stable ceiling rather than drag the core header in here.
			const std::uint32_t kLowIdCeiling = 16777216u;
			cs.high_id = v >= kLowIdCeiling;
		}
	}
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_SERVER_IP, v))
			cs.server_ip = FormatClientIpv4(v);
	}
	{
		std::uint16_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_SERVER_PORT, v))
			cs.server_port = v;
	}
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_SERVER_NAME)) {
		cs.server_name = std::string(t->GetStringData().utf8_str());
	}
	{
		std::uint16_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_KAD_PORT, v))
			cs.kad_port = v;
	}
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_FROM, v))
			cs.source_origin = SourceOriginName(v);
	}
	{
		// Absent on a core older than the tag: the guard leaves the mask empty, and the row
		// then reports the one channel EC_TAG_CLIENT_FROM carries.
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_FROM_MASK, v))
			cs.source_origins_mask = v;
	}
	{
		// Absent on a core older than the tag: the guard leaves the defaults.
		std::uint8_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_CONTACT_ROUTE, v)) {
			cs.contact_route = ContactRouteName(v);
			cs.route_unproven = ContactRouteIsUnproven(v);
			cs.route_from_fallback = ContactRouteFromFallback(v);
			cs.route_ipv6 = ContactRouteOverIPv6(v);
			cs.route_attempt_ended = ContactRouteEnded(v);
		}
	}
	{
		// Absent on a core older than the tag: the guard leaves the defaults.
		std::uint8_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_CONNECTION_ROUTE, v)) {
			cs.connection_route = ConnectionRouteName(v);
			// The rest describe a connection, so they wait for one.
			const bool known = !cs.connection_route.empty();
			cs.connection_transport = known ? ConnectionTransportName(v) : std::string();
			cs.connection_ipv6 = known && ConnectionOverIPv6(v);
			cs.connection_proxied = known && ConnectionViaProxy(v);
		}
	}
	// PARTFILE_NAME rides inside the client tag only while the peer is
	// downloading from us; leave the cached value when absent.
	if (const CECTag *t = c->GetTagByName(EC_TAG_PARTFILE_NAME)) {
		cs.upload_file_name = std::string(t->GetStringData().utf8_str());
	}
	// Per-part bitmaps. Both tags carry a raw BitVector buffer, bit i at buffer[i / 8] & (1 <<
	// (i & 7)) -- LSB-first within each byte, matching BitVector::s_posMask. An EMPTY tag is
	// the core's shorthand for "has every part" on the DOWNLOAD tag only; see
	// DecodePartStatusTag.
	DecodePartStatusTag(
		c, EC_TAG_CLIENT_PART_STATUS, cs.part_status, cs.part_status_all, cs.has_part_status);
	DecodePartStatusTag(c,
		EC_TAG_CLIENT_UPLOAD_PART_STATUS,
		cs.upload_part_status,
		cs.upload_part_status_all,
		cs.has_upload_part_status);
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_NEXT_REQUESTED_PART, v)) {
			cs.next_requested_part = static_cast<std::uint16_t>(v);
			cs.has_next_requested_part = true;
		}
	}
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_LAST_DOWNLOADING_PART, v)) {
			cs.last_downloading_part = static_cast<std::uint16_t>(v);
			cs.has_last_downloading_part = true;
		}
	}
	{
		std::uint32_t v = 0;
		if (c->AssignIfExist(EC_TAG_CLIENT_AVAILABLE_PARTS, v)) {
			cs.parts_offered_count = v;
			cs.has_parts_offered_count = true;
		}
	}
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_MOD_VERSION)) {
		cs.client_mod_name = std::string(t->GetStringData().utf8_str());
	}
	if (c->GetTagByName(EC_TAG_CLIENT_SOFT_VER_STR) || c->GetTagByName(EC_TAG_CLIENT_MOD_VERSION)) {
		cs.software_version = std::string(
			CEC_UpDownClient_Tag::StripModSuffix(wxString::FromUTF8(cs.software_version.c_str()),
				wxString::FromUTF8(cs.client_mod_name.c_str()))
				.utf8_str());
	}
	{
		bool v = false;
		if (c->AssignIfExist(EC_TAG_CLIENT_DISABLE_VIEW_SHARED, v))
			cs.view_shared_disabled = v;
	}

	// --- Friend status + DL/UP modifier ----
	// Absent on an older core; the AssignIfExist guards leave the defaults.
	{
		bool v = false;
		if (c->AssignIfExist(EC_TAG_CLIENT_IS_FRIEND, v))
			cs.is_friend = v;
	}
	if (const CECTag *t = c->GetTagByName(EC_TAG_CLIENT_SCORE_RATIO)) {
		cs.credit_ratio = t->GetDoubleData();
		// The core sends 0 for a peer whose hello has not attached a credit record yet; a
		// real modifier is never below 1.
		cs.has_credit_ratio = cs.credit_ratio > 0;
	}
}

void MergeSharedTag(const CEC_SharedFile_Tag *sf, FileSnapshot &f)
{
	wxString fn;
	if (sf->FileName(fn)) {
		f.name = std::string(fn.utf8_str());
	}
	{
		const wxString link = sf->FileEd2kLink();
		if (!link.IsEmpty()) {
			f.ed2k_link = std::string(link.utf8_str());
		}
	}
	{
		std::uint64_t v = f.size;
		if (sf->AssignIfExist(EC_TAG_PARTFILE_SIZE_FULL, v))
			f.size = v;
	}
	{
		std::uint64_t v = f.shared.uploaded_bytes_session;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_XFERRED, v))
			f.shared.uploaded_bytes_session = v;
	}
	{
		std::uint64_t v = f.shared.uploaded_bytes_total;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_XFERRED_ALL, v))
			f.shared.uploaded_bytes_total = v;
	}
	{
		std::uint32_t v = f.shared.request_count_session;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_REQ_COUNT, v))
			f.shared.request_count_session = v;
	}
	{
		std::uint32_t v = f.shared.request_count_total;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_REQ_COUNT_ALL, v))
			f.shared.request_count_total = v;
	}
	{
		std::uint32_t v = f.shared.accepted_request_count_session;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_ACCEPT_COUNT, v))
			f.shared.accepted_request_count_session = v;
	}
	{
		std::uint32_t v = f.shared.accepted_request_count_total;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_ACCEPT_COUNT_ALL, v))
			f.shared.accepted_request_count_total = v;
	}
	{
		std::uint16_t v = 0;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_COMPLETE_SOURCES, v))
			f.shared.complete_sources = v;
		// Detail-only complete-sources range (GET /shared/{hash}).
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_COMPLETE_SOURCES_LOW, v))
			f.shared.complete_sources_low = v;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_COMPLETE_SOURCES_HIGH, v))
			f.shared.complete_sources_high = v;

		// Parts hashed so far by a Verify Local Data or an AICH hashset rebuild over this
		// complete share. Rides every update tick, CValueMap-suppressed when unchanged, so it
		// moves only while a hash is running. The partfile equivalent is decoded into
		// download.hashed_part_count above.
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_HASHED_PART_COUNT, v))
			f.shared.hashing_progress = v;
	}
	{
		std::uint8_t pr = 0;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_PRIO, pr)) {
			bool sh_auto = false;
			f.shared.priority = PriorityName(pr, sh_auto);
			f.shared.priority_auto = sh_auto;
		}
	}
	// Live upload activity + timestamps (issue #466).
	{
		std::uint32_t v = f.shared.upload_speed_bytes_per_second;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_UPLOAD_SPEED, v))
			f.shared.upload_speed_bytes_per_second = v;
	}
	{
		std::uint16_t v = f.shared.uploading_client_count;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_UPLOADING_COUNT, v))
			f.shared.uploading_client_count = v;
	}
	{
		std::uint32_t v = f.shared.last_upload;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_LAST_UPLOAD, v))
			f.shared.last_upload = v;
	}
	{
		std::uint32_t v = f.shared.shared_since;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_SHARED_SINCE, v))
			f.shared.shared_since = v;
	}
	// Base CKnownFile detail tags (aich_hash, queued_count, path source).
	MergeKnownFileDetail(sf, f);
}

} // namespace

// --- Downloads (EC_TAG_PARTFILE)

namespace
{

// Apply the stateful RLE decode for the gap + part-status blobs on one partfile tag.
// Allocates `rle_state[ecid]` if absent; mutates it on each call (XOR-deltas against the
// prior decoded buffer). HTTP handlers read the output without touching the decoder state.
void DecodeRleBlobsForPartFile(
	const CEC_PartFile_Tag *pf, FileSnapshot &f, std::map<std::uint32_t, PartFileEncoderData> &rle_state)
{
	const std::uint32_t ecid = pf->ID();
	PartFileEncoderData &enc = rle_state[ecid];

	if (const CECTag *gap_tag = pf->GetTagByName(EC_TAG_PARTFILE_GAP_STATUS)) {
		ArrayOfUInts64 gaps;
		enc.DecodeGaps(gap_tag, gaps);
		f.download.decoded_gaps.assign(gaps.begin(), gaps.end());
	}
	if (const CECTag *part_tag = pf->GetTagByName(EC_TAG_PARTFILE_PART_STATUS)) {
		ArrayOfUInts16 parts;
		enc.DecodeParts(part_tag, parts);
		f.download.decoded_part_sources.assign(parts.begin(), parts.end());
	}
}

// Same stateful decode for the availability blob on one *knownfile* tag -- a complete
// shared file, which carries EC_TAG_PARTFILE_PART_STATUS but no gap/req blobs. Output backs
// the shared "Obtained Parts" bar.
//
// Shares `rle_state` with the partfile decoder above on purpose; see the note on
// ApplyGetUpdateToShared in Refresher.h for why one map per ECID is the correct mirror of
// the daemon's encoder set.
void DecodeRleBlobsForSharedFile(const CEC_SharedFile_Tag *sf,
	FileSnapshot &f,
	std::map<std::uint32_t, PartFileEncoderData> &rle_state)
{
	const CECTag *part_tag = sf->GetTagByName(EC_TAG_PARTFILE_PART_STATUS);
	if (!part_tag)
		return;
	ArrayOfUInts16 parts;
	rle_state[sf->ID()].DecodeParts(part_tag, parts);
	f.shared.decoded_part_sources.assign(parts.begin(), parts.end());
}

// Clear the shared *session statistics* on a share-role-off transition while preserving the
// upload priority. The stats are per-share-session and must not survive; the upload
// priority is a persistent file attribute that amuled CValueMap-suppresses once sent, so
// wiping it here would strand a partfile that re-shares later with an empty `priority`.
void ClearSharedRoleKeepPriority(FileSnapshot &f)
{
	std::string prio = std::move(f.shared.priority);
	const bool prio_auto = f.shared.priority_auto;
	f.shared = FileSnapshot::SharedSide{};
	f.shared.priority = std::move(prio);
	f.shared.priority_auto = prio_auto;
}

} // namespace

void ApplyGetUpdateToDownloads(
	const CECPacket *resp, FileMap &cache, std::map<std::uint32_t, PartFileEncoderData> &rle_state)
{
	if (!resp)
		return;

	// Walk the response top level. Three tag-name dispatches: EC_TAG_PARTFILE sets
	// is_downloading and merges the download side; EC_TAG_FILE_REMOVED clears the download
	// role, dropping the entry if it had no shared role either; everything else is handled by
	// the sibling walkers.
	for (CECPacket::const_iterator it = resp->begin(); it != resp->end(); ++it) {
		const CECTag *t = &*it;
		const ec_tagname_t name = t->GetTagName();

		if (name == EC_TAG_FILE_REMOVED) {
			const std::uint32_t ecid = static_cast<std::uint32_t>(t->GetInt());
			auto fit = cache.find(ecid);
			if (fit != cache.end()) {
				cache.SetDownloading(fit, false);
				// Reset the download sub-block so a future role-true transition (or
				// even a stale FindDownload lookup after the role flag was checked)
				// cannot surface stats from this dead downloading period.
				fit->second.download = FileSnapshot::DownloadSide{};
				if (!fit->second.is_shared)
					cache.erase(fit);
			}
			rle_state.erase(ecid);
			continue;
		}
		if (name != EC_TAG_PARTFILE)
			continue;

		const CEC_PartFile_Tag *pf = static_cast<const CEC_PartFile_Tag *>(t);
		const std::uint32_t ecid = pf->ID();

		auto map_it = cache.find(ecid);
		if (map_it == cache.end()) {
			// Brand-new ECID. INC_UPDATE ships HASH/NAME/SIZE on first encounter,
			// so the insert is fully populated in one pass.
			FileSnapshot f;
			f.ecid = ecid;
			f.hash = TagHashLower(pf);
			f.is_downloading = true;
			MergePartFileTag(pf, f, /*is_new=*/true);
			DecodeRleBlobsForPartFile(pf, f, rle_state);
			cache.emplace(ecid, std::move(f));
		} else {
			cache.SetDownloading(map_it, true);
			MergePartFileTag(pf, map_it->second, /*is_new=*/false);
			DecodeRleBlobsForPartFile(pf, map_it->second, rle_state);
		}
	}
}

void ApplyGetUpdateToShared(
	const CECPacket *resp, FileMap &cache, std::map<std::uint32_t, PartFileEncoderData> &rle_state)
{
	if (!resp)
		return;

	// amuled's "shared files" surface is the union of completed knownfiles (EC_TAG_KNOWNFILE,
	// always shared) and partfiles with IsShared()==true (>=1 chunk complete ->
	// EC_TAG_PARTFILE with an EC_TAG_PARTFILE_SHARED child). CEC_PartFile_Tag derives from
	// CEC_SharedFile_Tag, so we cast and pass through MergeSharedTag.
	//
	// EC_TAG_PARTFILE_SHARED is CValueMap-suppressed when unchanged: present-and-true sets
	// is_shared and merges; present-and-false clears it (the file stays in m_files if still
	// downloading); absent preserves.
	for (CECPacket::const_iterator it = resp->begin(); it != resp->end(); ++it) {
		const CECTag *t = &*it;
		const ec_tagname_t name = t->GetTagName();

		if (name == EC_TAG_FILE_REMOVED) {
			const std::uint32_t ecid = static_cast<std::uint32_t>(t->GetInt());
			auto fit = cache.find(ecid);
			if (fit != cache.end()) {
				cache.SetShared(fit, false);
				if (!fit->second.is_downloading)
					cache.erase(fit);
				else
					ClearSharedRoleKeepPriority(fit->second);
			}
			continue;
		}
		if (name != EC_TAG_KNOWNFILE && name != EC_TAG_PARTFILE)
			continue;

		const CEC_SharedFile_Tag *sf = static_cast<const CEC_SharedFile_Tag *>(t);
		const std::uint32_t ecid = sf->ID();

		if (name == EC_TAG_PARTFILE) {
			const CECTag *shared_flag = sf->GetTagByName(EC_TAG_PARTFILE_SHARED);
			if (shared_flag) {
				const bool is_shared = (shared_flag->GetInt() != 0);
				if (!is_shared) {
					// Partfile is_shared transitioned false, or arrived
					// unshared. Reset the shared session stats; the entry stays
					// in m_files because the downloading role may still hold it,
					// and if it does not the downloads-walker FILE_REMOVED drops it.
					auto fit = cache.find(ecid);
					if (fit != cache.end()) {
						cache.SetShared(fit, false);
						ClearSharedRoleKeepPriority(fit->second);
					}
					continue;
				}
				// is_shared == true → fall through to the merge below.
			} else {
				// Flag suppressed (no change). Only meaningful for an
				// entry we already know was shared.
				const auto fit = cache.find(ecid);
				if (fit == cache.end() || !fit->second.is_shared)
					continue;
			}
		}

		auto map_it = cache.find(ecid);
		if (map_it == cache.end()) {
			// Brand-new ECID to the unified map (a knownfile arriving without a
			// prior downloads-walker tick -- its first frame ships HASH).
			FileSnapshot f;
			f.ecid = ecid;
			f.hash = TagHashLower(sf);
			f.is_shared = true;
			MergeSharedTag(sf, f);
			if (name == EC_TAG_KNOWNFILE)
				DecodeRleBlobsForSharedFile(sf, f, rle_state);
			cache.emplace(ecid, std::move(f));
		} else {
			// Existing entry -- flip is_shared on, merge fields. If hash arrived and we do not
			// already have one (rare: a prior partfile-walker tick had it suppressed), capture it
			// now.
			if (map_it->second.hash.empty()) {
				const std::string h = TagHashLower(sf);
				if (!h.empty())
					cache.SetHash(map_it, h);
			}
			cache.SetShared(map_it, true);
			MergeSharedTag(sf, map_it->second);
			// PARTFILE tags are decoded by the downloads walker, which already ran on this same
			// response; decoding them again would apply the XOR delta twice and desync the
			// decoder for good.
			if (name == EC_TAG_KNOWNFILE)
				DecodeRleBlobsForSharedFile(sf, map_it->second, rle_state);
		}
	}
}

// --- Clients (rides on the EC_TAG_CLIENT container inside the
// consolidated GET_UPDATE response).

void ApplyGetUpdateToClients(
	const CECPacket *resp, std::map<std::uint32_t, ClientSnapshot> &cache, const FileMap &files)
{
	if (!resp)
		return;
	const CECTag *container = resp->GetTagByName(EC_TAG_CLIENT);
	if (!container)
		return;

	// Walk the per-client children. Every alive client in theApp->clientlist surfaces here
	// every tick -- the outer per-client tag is added unconditionally, only the children are
	// CValueMap-suppressed. So this uses "seen this tick = keep, absent = evict": there is no
	// FILE_REMOVED equivalent for clients.
	std::set<std::uint32_t> seen;
	for (CECTag::const_iterator it = container->begin(); it != container->end(); ++it) {
		const CECTag *t = &*it;
		if (t->GetTagName() != EC_TAG_CLIENT)
			continue;
		const CEC_UpDownClient_Tag *cli = static_cast<const CEC_UpDownClient_Tag *>(t);
		const std::uint32_t ecid = cli->ID();
		seen.insert(ecid);

		auto map_it = cache.find(ecid);
		if (map_it == cache.end()) {
			ClientSnapshot fresh;
			fresh.ecid = ecid;
			MergeClientTag(cli, fresh, /*is_new=*/true, files);
			cache.emplace(ecid, std::move(fresh));
		} else {
			MergeClientTag(cli, map_it->second, /*is_new=*/false, files);
		}
	}

	// Evict cache entries not seen this tick -- gone from the amuled side (peer
	// disconnected, dropped from queue, banned out of the visible set).
	for (auto it = cache.begin(); it != cache.end();) {
		if (seen.find(it->first) == seen.end()) {
			it = cache.erase(it);
		} else {
			++it;
		}
	}
}

// --- /kad (rides on STAT_REQ response) ---------------------------------

namespace
{

const char *KadBuddyStatusName(std::uint32_t status_code)
{
	// EC ships the `buddyState` enum (ClientList.h) value directly. Using the enum names rather
	// than literal 0/1/2 so a future reorder of buddyState cannot silently re-label the wire.
	switch (static_cast<buddyState>(status_code)) {
	case Disconnected:
		return "no_buddy";
	case Connecting:
		return "connecting";
	case Connected:
		return "connected";
	default:
		return "unknown";
	}
}

} // namespace

bool ParseSearchProgressUnion(const CECPacket *resp,
	std::map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> &out,
	std::map<std::uint32_t, bool> *kad_activity)
{
	// Opcode gate, not a child-count gate: see the header. A reply we cannot parse must NOT
	// reach the caller as an empty union, because the caller reads absence as expiry and would
	// retire every tracked search at once.
	if (!resp || resp->GetOpCode() != EC_OP_SEARCH_PROGRESS) {
		return false;
	}
	for (const CECTag &entry : *resp) {
		if (entry.GetTagName() != EC_TAG_SEARCH_ID) {
			continue;
		}
		std::uint32_t pct = 0;
		std::uint32_t st = 0;
		if (const CECTag *t = entry.GetTagByName(EC_TAG_SEARCH_LIFECYCLE_PERCENT)) {
			pct = static_cast<std::uint32_t>(t->GetInt());
		}
		if (const CECTag *t = entry.GetTagByName(EC_TAG_SEARCH_LIFECYCLE_STATE)) {
			st = static_cast<std::uint32_t>(t->GetInt());
		}
		const auto sid = static_cast<std::uint32_t>(entry.GetInt());
		out[sid] = { pct, st };
		if (kad_activity) {
			if (const CECTag *t = entry.GetTagByName(EC_TAG_SEARCH_KAD_ACTIVE)) {
				(*kad_activity)[sid] = t->GetInt() != 0;
			}
		}
	}
	return true;
}

void ParseKadFromPacket(const CECPacket *resp, KadSnapshot &out)
{
	if (!resp)
		return;

	const CEC_ConnState_Tag *conn =
		static_cast<const CEC_ConnState_Tag *>(resp->GetTagByName(EC_TAG_CONNSTATE));

	out.state = KadStateString(conn);
	if (conn) {
		// Gated like the /status copy of this field: IsKadFirewalled() reads a connstate bit
		// that outlives the disconnect, so an unconnected daemon reported a reachability verdict
		// it had not measured.
		if (conn->IsConnectedKademlia()) {
			out.firewalled_tcp = conn->IsKadFirewalled();
			out.has_firewalled_tcp = true;
		}
		// Our own node id. amuled ships EC_TAG_KAD_ID only while Kad is running, which is the
		// same condition KadStateString() reports as anything other than "disabled" -- so an
		// absent sub-tag leaves the field empty rather than emitting a zero id that would read
		// as a real (all-zero) identity. Lowercased to match every other hex identifier this API
		// emits.
		CUInt128 kadID;
		if (conn->GetKadID(kadID)) {
			out.node_id = std::string(kadID.ToHexString().Lower().utf8_str());
		}
	}

	// Gated on `connected`, unlike the tags below, which amuled already gates itself. These
	// can arrive before Kad connects: `users`/`files` are the last persisted estimate, `nodes`
	// is our own routing-table size -- measured at 2 with Kad fully stopped -- and the index
	// counters ship once the saved index is adopted.
	if (out.state == "connected") {
		if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_KAD_USERS)) {
			out.users = static_cast<std::uint32_t>(t->GetInt());
		}
		if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_KAD_FILES)) {
			out.files = static_cast<std::uint32_t>(t->GetInt());
		}
		if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_KAD_NODES)) {
			out.nodes = static_cast<std::uint32_t>(t->GetInt());
		}
		out.has_network = true;
		// amuled ships the four index counters together, so one stands for the set.
		out.has_indexed = resp->GetTagByName(EC_TAG_STATS_KAD_INDEXED_LOAD) != nullptr;
		if (out.has_indexed) {
			out.indexed_sources = static_cast<std::uint32_t>(
				resp->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_SOURCES)->GetInt());
			out.indexed_keywords = static_cast<std::uint32_t>(
				resp->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_KEYWORDS)->GetInt());
			out.indexed_notes = static_cast<std::uint32_t>(
				resp->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_NOTES)->GetInt());
			out.indexed_load = static_cast<std::uint32_t>(
				resp->GetTagByNameSafe(EC_TAG_STATS_KAD_INDEXED_LOAD)->GetInt());
		}
	}

	// These ship only when Kad is connected (server gates them at
	// ExternalConn.cpp `if (Kademlia::CKademlia::IsConnected())`).
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_KAD_FIREWALLED_UDP)) {
		out.firewalled_udp = (t->GetInt() != 0);
		out.has_firewalled_udp = true;
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_KAD_IP_ADDRESS)) {
		out.public_ip = IPv4ToDotted(static_cast<std::uint32_t>(t->GetInt()));
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_KAD_IN_LAN_MODE)) {
		out.lan_mode = (t->GetInt() != 0);
		out.has_lan_mode = true;
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_BUDDY_STATUS)) {
		out.buddy_status = KadBuddyStatusName(static_cast<std::uint32_t>(t->GetInt()));
		// The group's flag: amuled ships status/ip/port together inside its
		// connected gate, and status is the one that is always in the set.
		out.has_buddy = true;
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_BUDDY_IP)) {
		out.buddy_ip = IPv4ToDotted(static_cast<std::uint32_t>(t->GetInt()));
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_BUDDY_PORT)) {
		out.buddy_port = static_cast<std::uint16_t>(t->GetInt());
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATS_BUDDY_SERVED_LIMIT)) {
		out.served_limit = static_cast<std::uint32_t>(t->GetInt());
		out.served_count = static_cast<std::uint32_t>(
			resp->GetTagByNameSafe(EC_TAG_STATS_BUDDY_SERVED)->GetInt());
		out.has_served = true;
	}
	if (const CECTag *buddy = resp->GetTagByName(EC_TAG_KAD_BUDDY)) {
		const auto get = [buddy](ec_tagname_t name) -> std::uint64_t {
			return buddy->GetTagByNameSafe(name)->GetInt();
		};
		KadBuddyServingSnapshot &serving = out.buddy_serving;
		serving.pending_count = get(EC_TAG_KAD_BUDDY_PENDING);
		serving.served_seconds = get(EC_TAG_KAD_BUDDY_SERVING_SECONDS);
		serving.requests.received = get(EC_TAG_KAD_BUDDY_SERVING_REQUESTS);
		serving.requests.offered = get(EC_TAG_KAD_BUDDY_SERVING_OFFERED);
		serving.requests.refused_firewalled = get(EC_TAG_KAD_BUDDY_SERVING_REFUSED_FIREWALLED);
		serving.requests.refused_full = get(EC_TAG_KAD_BUDDY_SERVING_REFUSED_FULL);
		serving.requests.refused_conflict = get(EC_TAG_KAD_BUDDY_SERVING_REFUSED_CONFLICT);
		serving.requests.rate_limited = get(EC_TAG_KAD_BUDDY_SERVING_RATE_LIMITED);
		serving.requests.expired = get(EC_TAG_KAD_BUDDY_SERVING_OFFERS_EXPIRED);
		serving.requests.superseded = get(EC_TAG_KAD_BUDDY_SERVING_OFFERS_SUPERSEDED);
		serving.requests.duplicate = get(EC_TAG_KAD_BUDDY_SERVING_OFFERS_DUPLICATE);
		serving.requests.evicted = get(EC_TAG_KAD_BUDDY_SERVING_OFFERS_EVICTED);
		serving.requests.refused_same_ip = get(EC_TAG_KAD_BUDDY_SERVING_REFUSED_SAME_IP);
		serving.requests.natt = get(EC_TAG_KAD_BUDDY_SERVING_REQUESTS_NATT);
		serving.buddies.started = get(EC_TAG_KAD_BUDDY_SERVING_STARTED);
		serving.buddies.released_extra = get(EC_TAG_KAD_BUDDY_SERVING_RELEASED_EXTRA);
		serving.buddies.ended = get(EC_TAG_KAD_BUDDY_SERVING_ENDED);
		serving.buddies.timed_out = get(EC_TAG_KAD_BUDDY_SERVING_TIMED_OUT);
		serving.callbacks.relayed = get(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS);
		serving.callbacks.relayed_bytes = get(EC_TAG_KAD_BUDDY_SERVING_CALLBACK_BYTES);
		serving.callbacks.no_buddy = get(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_NO_BUDDY);
		serving.callbacks.mismatched = get(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_MISMATCHED);
		serving.callbacks.rate_limited = get(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_RATE_LIMITED);
		serving.callbacks.peak_requests_per_minute =
			get(EC_TAG_KAD_BUDDY_SERVING_CALLBACK_REQUESTS_PEAK);
		serving.reasks.relayed = get(EC_TAG_KAD_BUDDY_SERVING_REASKS);
		serving.reasks.relayed_bytes = get(EC_TAG_KAD_BUDDY_SERVING_REASK_BYTES);
		serving.reasks.no_buddy = get(EC_TAG_KAD_BUDDY_SERVING_REASKS_NO_BUDDY);
		serving.reasks.mismatched = get(EC_TAG_KAD_BUDDY_SERVING_REASKS_MISMATCHED);
		serving.reasks.malformed = get(EC_TAG_KAD_BUDDY_SERVING_REASKS_MALFORMED);
		serving.callbacks.over_budget = get(EC_TAG_KAD_BUDDY_SERVING_CALLBACKS_OVER_BUDGET);
		serving.reasks.over_budget = get(EC_TAG_KAD_BUDDY_SERVING_REASKS_OVER_BUDGET);
		serving.peak_relayed_bytes_per_minute = get(EC_TAG_KAD_BUDDY_SERVING_RELAY_BYTES_PEAK);
		KadBuddyOwnSnapshot &own = out.buddy_own;
		own.search_count = get(EC_TAG_KAD_BUDDY_OWN_SEARCHES);
		own.held_search_count = get(EC_TAG_KAD_BUDDY_OWN_SEARCHES_HELD);
		own.needed_seconds = get(EC_TAG_KAD_BUDDY_OWN_NEEDED_SECONDS);
		own.missing_seconds = get(EC_TAG_KAD_BUDDY_OWN_MISSING_SECONDS);
		own.connected_seconds = get(EC_TAG_KAD_BUDDY_OWN_SECONDS);
		own.requests.sent = get(EC_TAG_KAD_BUDDY_OWN_REQUESTS);
		own.requests.skipped = get(EC_TAG_KAD_BUDDY_OWN_REQUESTS_SKIPPED);
		own.requests.offered = get(EC_TAG_KAD_BUDDY_OWN_OFFERS);
		own.connections.attempted = get(EC_TAG_KAD_BUDDY_OWN_CONNECT_ATTEMPTS);
		own.connections.failed = get(EC_TAG_KAD_BUDDY_OWN_CONNECT_FAILURES);
		own.buddies.started = get(EC_TAG_KAD_BUDDY_OWN_CONNECTED);
		own.buddies.ended = get(EC_TAG_KAD_BUDDY_OWN_ENDED);
		own.buddies.timed_out = get(EC_TAG_KAD_BUDDY_OWN_TIMED_OUT);
		own.received_callback_count = get(EC_TAG_KAD_BUDDY_OWN_CALLBACKS);
		own.received_reask_count = get(EC_TAG_KAD_BUDDY_OWN_REASKS);
		// An older daemon sends none of these, and reads as zero like any absent counter here.
		own.rendezvous.received = get(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_RECEIVED);
		own.rendezvous.malformed = get(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_MALFORMED);
		own.rendezvous.no_shared_transport = get(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_NO_SHARED_TRANSPORT);
		own.rendezvous.accepted = get(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_ACCEPTED);
		own.rendezvous.connected = get(EC_TAG_KAD_BUDDY_OWN_RENDEZVOUS_CONNECTED);
		own.requested_rendezvous.started = get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_STARTED);
		own.requested_rendezvous.sent = get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_SENT);
		own.requested_rendezvous.punched = get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_PUNCHED);
		own.requested_rendezvous.fallback_dials =
			get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_FALLBACK_DIALS);
		own.requested_rendezvous.connected = get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_CONNECTED);
		own.requested_rendezvous.timed_out = get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_TIMED_OUT);
		own.requested_rendezvous.no_rendezvous =
			get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_NO_RENDEZVOUS);
		own.requested_rendezvous.failed = get(EC_TAG_KAD_BUDDY_OWN_REQUESTED_RENDEZVOUS_FAILED);
		out.natt_direct_served.received = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_RECEIVED);
		out.natt_direct_served.no_shared_transport =
			get(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_NO_SHARED_TRANSPORT);
		out.natt_direct_served.accepted = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_ACCEPTED);
		out.natt_direct_served.connected = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_CONNECTED);
		out.natt_direct_requested.started = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_STARTED);
		out.natt_direct_requested.sent = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_SENT);
		out.natt_direct_requested.punched = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_PUNCHED);
		out.natt_direct_requested.fallback_dials =
			get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_FALLBACK_DIALS);
		out.natt_direct_requested.connected = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_CONNECTED);
		out.natt_direct_requested.timed_out = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_TIMED_OUT);
		out.natt_direct_requested.failed = get(EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_FAILED);
		out.has_buddy_counters = true;
	}
}

// --- /logs/amule (incremental, piggybacks on STAT_REQ) -----------------

void ParseAmuleLogFromPacket(const CECPacket *resp, std::vector<std::string> &out_new_lines)
{
	out_new_lines.clear();
	if (!resp)
		return;
	// `EC_TAG_STATS_LOGGER_MESSAGE` is a parent tag with child EC_TAG_STRING entries, one per
	// new log line drained from the per-connection CLoggerAccess cursor. Absent when there is
	// nothing new since our last tick.
	const CECTag *logger = resp->GetTagByName(EC_TAG_STATS_LOGGER_MESSAGE);
	if (!logger)
		return;
	for (CECTag::const_iterator it = logger->begin(); it != logger->end(); ++it) {
		const CECTag *t = &*it;
		if (t->GetTagName() != EC_TAG_STRING)
			continue;
		out_new_lines.emplace_back(ECLogToText(t->GetStringData()).utf8_str());
	}
}

// --- /servers (rides on GET_UPDATE response) ---------------------------

// SRV_PR_* constants live in Server.h. The values are not monotone with priority (NORMAL=0,
// HIGH=1, LOW=2), which is why the named macros are used instead of literal 0/1/2. The two
// directions are kept adjacent, and covered by a round-trip test, because that order is
// what a second implementation elsewhere would get wrong.
const char *ServerPriorityName(std::uint32_t prio_code)
{
	switch (prio_code) {
	case SRV_PR_NORMAL:
		return "normal";
	case SRV_PR_HIGH:
		return "high";
	case SRV_PR_LOW:
		return "low";
	default:
		return "normal";
	}
}

bool ServerPriorityCode(const std::string &name, std::uint32_t &out_code)
{
	if (name == "normal") {
		out_code = SRV_PR_NORMAL;
	} else if (name == "high") {
		out_code = SRV_PR_HIGH;
	} else if (name == "low") {
		out_code = SRV_PR_LOW;
	} else {
		return false;
	}
	return true;
}

namespace
{

// Build (or merge into) a ServerSnapshot from one per-server tag. Identity-only tags
// (name/description/version/IPv4) are subject to CValueMap suppression, so for an existing
// entry the cached value is left alone when the source is empty.
void MergeServerTag(const CEC_Server_Tag *st, ServerSnapshot &s, bool is_new)
{
	s.ecid = st->ID();
	{
		wxString tmp;
		const std::string n = std::string(st->ServerName(&tmp).utf8_str());
		if (is_new || !n.empty())
			s.name = n;
	}
	{
		wxString tmp;
		const std::string d = std::string(st->ServerDesc(&tmp).utf8_str());
		if (is_new || !d.empty())
			s.description = d;
	}
	{
		wxString tmp;
		const std::string v = std::string(st->ServerVersion(&tmp).utf8_str());
		if (is_new || !v.empty())
			s.version = v;
	}
	// Server host country ISO code (#440). Tag-present (even empty) is the
	// daemon's authoritative answer; tag-absent leaves the cached value intact.
	if (const CECTag *t = st->GetTagByName(EC_TAG_SERVER_COUNTRY)) {
		s.country_code = std::string(t->GetStringData().utf8_str());
	}
	// IP + port shipping shape varies by EC detail level. FULL/WEB/UPDATE (amulecmd)
	// pack them into the OUTER tag as IPv4 data (st->GetIPv4Data()). INC_UPDATE /
	// GET_UPDATE (amulegui, amuleapi) ship them as CHILD tags EC_TAG_SERVER_IP +
	// EC_TAG_SERVER_PORT; the outer tag carries the ECID instead, so GetIPv4Data() returns
	// all-zeros and /servers[].address silently degrades to "0.0.0.0:0". Try the child-tag
	// shape first; fall back to GetIPv4Data() so any future use of FULL detail still works.
	{
		std::uint32_t ip_he = 0;
		std::uint16_t port = 0;
		const bool have_ip = st->AssignIfExist(EC_TAG_SERVER_IP, ip_he);
		const bool have_port = st->AssignIfExist(EC_TAG_SERVER_PORT, port);
		if (have_ip || have_port) {
			if (have_ip)
				s.ip = ip_he;
			if (have_port)
				s.port = port;
			// Build "1.2.3.4:port" once we have both halves.
			if (s.ip != 0 && s.port != 0) {
				char buf[32];
				std::snprintf(buf,
					sizeof(buf),
					"%u.%u.%u.%u:%u",
					static_cast<unsigned>((s.ip) & 0xFFu),
					static_cast<unsigned>((s.ip >> 8) & 0xFFu),
					static_cast<unsigned>((s.ip >> 16) & 0xFFu),
					static_cast<unsigned>((s.ip >> 24) & 0xFFu),
					static_cast<unsigned>(s.port));
				s.address = buf;
			}
		}
		// No FULL-detail fallback to st->GetIPv4Data() here: the refresher only ever asks for
		// EC_DETAIL_INC_UPDATE, and reading it trips a libec Debug-build assertion on non-IPv4
		// outer tags -- which aborts the test process before any assertion in our own code can
		// run.
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_PING, v))
			s.ping_ms = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_FAILED, v))
			s.failed_count = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_USERS, v))
			s.users = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_USERS_MAX, v))
			s.max_users = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_FILES, v))
			s.files = v;
	}
	// Publishing limits and wire capability flags. Both server-tag builders emit all four, so
	// the initial list and the incremental updates carry them alike; a suppressed unchanged tag
	// leaves the cached value intact.
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_FILES_SOFT, v))
			s.soft_file_limit = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_FILES_HARD, v))
			s.hard_file_limit = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_TCP_FLAGS, v))
			s.tcp_flags = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_UDP_FLAGS, v))
			s.udp_flags = v;
	}
	{
		std::uint32_t v = 0;
		if (st->AssignIfExist(EC_TAG_SERVER_PRIO, v)) {
			s.priority = ServerPriorityName(v);
		} else if (is_new) {
			s.priority = "normal";
		}
	}
	{
		bool v = false;
		if (st->AssignIfExist(EC_TAG_SERVER_STATIC, v))
			s.is_static = v;
	}
}

} // namespace

// Same container shape as the servers walker above: GET_UPDATE wraps every friend in one
// EC_TAG_FRIEND container, per-field values are suppressed when unchanged, and the
// container is always the complete list -- so "not seen this tick" means the friend was
// removed on the daemon side.
static void MergeFriendTag(const CEC_Friend_Tag *ft, FriendSnapshot &f, bool is_new)
{
	f.ecid = ft->ID();
	{
		wxString tmp;
		if (ft->Name(tmp) || is_new)
			f.name = std::string(tmp.utf8_str());
	}
	{
		CMD4Hash hash;
		if (ft->UserHash(hash)) {
			// A friend added by ip:port carries an empty hash; keep it empty rather
			// than writing out 32 zeroes, which would read as a real hash.
			f.user_hash = hash.IsEmpty() ? std::string()
						     : std::string(hash.Encode().Lower().utf8_str());
		}
	}
	{
		std::uint32_t ip = 0;
		if (ft->IP(ip))
			f.ip = FormatClientIpv4(ip);
	}
	{
		std::uint16_t port = 0;
		if (ft->Port(port))
			f.port = port;
	}
	{
		// 0 means the friend is not linked to a live client right now. The
		// daemon does send the transition, so an absent tag means unchanged.
		std::uint32_t client = 0;
		if (ft->Client(client))
			f.client_ecid = client;
	}
	{
		// Echoed from the linked client by the daemon. Linked but not connected is the ordinary
		// case for an offline friend, and is exactly what client_ecid alone could not express.
		bool v = false;
		if (ft->AssignIfExist(EC_TAG_CLIENT_CONNECTED, v)) {
			f.connected = v;
			f.has_connected = true;
		}
	}
	{
		// Absent on daemons that predate the tag being serialized; the
		// snapshot then keeps its default false.
		bool slot = false;
		if (ft->FriendSlot(slot))
			f.friend_slot = slot;
	}
}

void ApplyChatSessions(const CECPacket *resp,
	std::vector<ChatSessionSnapshot> &cache,
	std::uint32_t &cursor,
	std::vector<ChatSessionSnapshot> &out_new_messages,
	std::vector<ChatSessionClosure> &out_closed)
{
	if (!resp)
		return;

	// Index what we already hold so the incremental messages can be carried
	// over: the reply only contains what is newer than the cursor we sent.
	std::map<std::string, ChatSessionSnapshot> previous;
	for (ChatSessionSnapshot &s : cache) {
		const std::string key = s.IdentityKey();
		previous.emplace(key, std::move(s));
	}

	std::vector<ChatSessionSnapshot> fresh;
	std::set<std::string> present;
	std::map<std::uint64_t, unsigned> route_count;
	for (const CECTag &tag : *resp) {
		if (tag.GetTagName() == EC_TAG_CHAT_SESSION && tag.GetInt() != 0)
			++route_count[tag.GetInt()];
	}

	for (const CECTag &tag : *resp) {
		const CECTag *t = &tag;
		if (t->GetTagName() != EC_TAG_CHAT_SESSION)
			continue;

		ChatSessionSnapshot session;
		session.gui_id = t->GetInt();
		session.shared_route = session.gui_id && route_count[session.gui_id] > 1;
		if (const CECTag *hashTag = t->GetTagByName(EC_TAG_CHAT_PEER_HASH)) {
			const auto hash = hashTag->GetMD4Data();
			if (!hash.IsEmpty())
				session.peer_hash = std::string(hash.Encode().Lower().utf8_str());
		}
		present.insert(session.IdentityKey());
		// GUI_ID is (ip << 16) | port, with the IP in the same byte order EC_TAG_CLIENT_USER_IP
		// uses, so it renders with the peer formatter every other address on this surface goes
		// through.
		if (session.gui_id != 0)
			session.ip = FormatClientIpv4(static_cast<std::uint32_t>(session.gui_id >> 16));
		session.port = static_cast<std::uint16_t>(session.gui_id & 0xFFFFu);

		if (const CECTag *nameTag = t->GetTagByName(EC_TAG_CHAT_PEER_NAME))
			session.name = std::string(nameTag->GetStringData().utf8_str());
		if (const CECTag *clientTag = t->GetTagByName(EC_TAG_CLIENT))
			session.client_ecid = static_cast<std::uint32_t>(clientTag->GetInt());
		// Sent alongside EC_TAG_CLIENT whenever there is a live peer at all.
		if (const CECTag *connTag = t->GetTagByName(EC_TAG_CLIENT_CONNECTED)) {
			session.connected = connTag->GetInt() != 0;
			session.has_connected = true;
		}
		if (const CECTag *friendTag = t->GetTagByName(EC_TAG_FRIEND))
			session.friend_ecid = static_cast<std::uint32_t>(friendTag->GetInt());

		if (const CECTag *pending = t->GetTagByName(EC_TAG_CHAT_CAPTCHA_ID))
			session.pending_captcha_id = static_cast<std::uint32_t>(pending->GetInt());
		if (session.pending_captcha_id) {
			if (const CECTag *image = t->GetTagByName(EC_TAG_CHAT_CAPTCHA_IMAGE))
				session.pending_captcha_image =
					std::string(image->GetStringData().utf8_str());
		}

		// Carry over the history this tick's reply did not repeat.
		auto prev = previous.find(session.IdentityKey());
		// Promote only a provisional route identity, never another hash at this endpoint.
		if (prev == previous.end() && !session.peer_hash.empty() && session.gui_id != 0 &&
			route_count[session.gui_id] == 1) {
			prev = previous.find("gui:" + std::to_string(session.gui_id));
			if (prev != previous.end())
				present.insert(prev->first);
		}
		if (prev != previous.end()) {
			if (prev->second.PeerKey() != session.PeerKey())
				out_closed.push_back({ prev->second.PeerKey(), prev->second.peer_hash });
			if (session.pending_captcha_id &&
				session.pending_captcha_id == prev->second.pending_captcha_id &&
				session.pending_captcha_image.empty())
				session.pending_captcha_image = prev->second.pending_captcha_image;
			session.messages = std::move(prev->second.messages);
			// A name the daemon stops sending must not blank one we have.
			if (session.name.empty())
				session.name = prev->second.name;
		}

		ChatSessionSnapshot arrivals;
		arrivals.peer_hash = session.peer_hash;
		arrivals.gui_id = session.gui_id;
		arrivals.ip = session.ip;
		arrivals.port = session.port;
		arrivals.shared_route = session.shared_route;
		arrivals.name = session.name;
		arrivals.client_ecid = session.client_ecid;
		arrivals.friend_ecid = session.friend_ecid;

		for (const CECTag &child : *t) {
			const CECTag *m = &child;
			if (m->GetTagName() != EC_TAG_CHAT_MESSAGE)
				continue;
			ChatMessageSnapshot msg;
			msg.text = std::string(m->GetStringData().utf8_str());
			if (const CECTag *idTag = m->GetTagByName(EC_TAG_CHAT_MSG_ID))
				msg.id = static_cast<std::uint32_t>(idTag->GetInt());
			if (const CECTag *dirTag = m->GetTagByName(EC_TAG_CHAT_DIRECTION))
				msg.outgoing = dirTag->GetInt() != 0;
			if (const CECTag *tsTag = m->GetTagByName(EC_TAG_CHAT_TIMESTAMP))
				msg.timestamp = static_cast<std::uint32_t>(tsTag->GetInt());
			if (const CECTag *kindTag = m->GetTagByName(EC_TAG_CHAT_MESSAGE_KIND)) {
				const auto kind = kindTag->GetInt();
				if (kind == 1) {
					if (const CECTag *image =
							m->GetTagByName(EC_TAG_CHAT_CAPTCHA_IMAGE)) {
						msg.kind = 1;
						msg.captcha_image =
							std::string(image->GetStringData().utf8_str());
					}
				} else if (kind == 2) {
					if (const CECTag *status =
							m->GetTagByName(EC_TAG_CHAT_CAPTCHA_STATUS)) {
						if (status->GetInt() <= 2) {
							msg.kind = 2;
							msg.captcha_status =
								static_cast<std::uint8_t>(status->GetInt());
						}
					}
				}
			}
			if (msg.id == session.pending_captcha_id && msg.kind == 1)
				session.pending_captcha_image = msg.captcha_image;
			session.messages.push_back(msg);
			arrivals.messages.push_back(msg);
		}

		// Mirror the daemon's own retention so a long-lived amuleapi does
		// not accumulate what the core has already dropped.
		const std::size_t kMaxPerSession = 200;
		if (session.messages.size() > kMaxPerSession) {
			session.messages.erase(session.messages.begin(),
				session.messages.end() - static_cast<std::ptrdiff_t>(kMaxPerSession));
		}

		arrivals.pending_captcha_id = session.pending_captcha_id;
		arrivals.pending_captcha_image = session.pending_captcha_image;
		arrivals.pending_captcha_changed =
			prev == previous.end()
				? session.pending_captcha_id != 0
				: prev->second.pending_captcha_id != session.pending_captcha_id ||
					  prev->second.pending_captcha_image != session.pending_captcha_image;
		if (!arrivals.messages.empty() || arrivals.pending_captcha_changed)
			out_new_messages.push_back(std::move(arrivals));
		fresh.push_back(std::move(session));
	}

	// Absent from the reply means closed on the daemon. Reported so the event layer can emit
	// chat_session_closed; the vector is replaced wholesale below, which is what actually drops
	// it.
	for (const auto &kv : previous) {
		if (!present.count(kv.first)) {
			out_closed.push_back({ kv.second.PeerKey(), kv.second.peer_hash });
		}
	}

	cache = std::move(fresh);

	if (const CECTag *cursorTag = resp->GetTagByName(EC_TAG_CHAT_MSG_ID))
		cursor = static_cast<std::uint32_t>(cursorTag->GetInt());
}

void ApplyGetUpdateToFriends(const CECPacket *resp, std::map<std::uint32_t, FriendSnapshot> &cache)
{
	if (!resp)
		return;
	const CECTag *container = resp->GetTagByName(EC_TAG_FRIEND);
	if (!container)
		return;

	std::set<std::uint32_t> seen;
	for (const CECTag &child : *container) {
		if (child.GetTagName() != EC_TAG_FRIEND)
			continue;
		const CEC_Friend_Tag *ft = static_cast<const CEC_Friend_Tag *>(&child);
		const std::uint32_t ecid = ft->ID();
		seen.insert(ecid);

		auto map_it = cache.find(ecid);
		if (map_it == cache.end()) {
			FriendSnapshot fresh;
			MergeFriendTag(ft, fresh, /*is_new=*/true);
			cache.emplace(ecid, std::move(fresh));
		} else {
			MergeFriendTag(ft, map_it->second, /*is_new=*/false);
		}
	}

	for (auto it = cache.begin(); it != cache.end();) {
		if (seen.find(it->first) == seen.end()) {
			it = cache.erase(it);
		} else {
			++it;
		}
	}
}

void ApplyGetUpdateToServers(const CECPacket *resp, std::map<std::uint32_t, ServerSnapshot> &cache)
{
	if (!resp)
		return;
	// Find the EC_TAG_SERVER container at top level. Unlike the legacy EC_OP_GET_SERVER_LIST
	// shape (one EC_TAG_SERVER per server at the response root), GET_UPDATE wraps them in one
	// container of the same name.
	const CECTag *container = resp->GetTagByName(EC_TAG_SERVER);
	if (!container)
		return;

	// The container always carries the FULL current server list (no FILE_REMOVED markers for
	// servers), but individual per-server fields are CValueMap-suppressed on unchanged values.
	// Two consequences: servers absent from the response are gone on amuled's side, so evict by
	// "not seen this tick"; and for servers already cached, identity tags may be absent this
	// tick, which MergeServerTag leaves alone.
	std::set<std::uint32_t> seen;
	for (CECTag::const_iterator it = container->begin(); it != container->end(); ++it) {
		const CECTag *t = &*it;
		if (t->GetTagName() != EC_TAG_SERVER)
			continue;
		const CEC_Server_Tag *st = static_cast<const CEC_Server_Tag *>(t);
		const std::uint32_t ecid = st->ID();
		seen.insert(ecid);

		auto map_it = cache.find(ecid);
		if (map_it == cache.end()) {
			ServerSnapshot fresh;
			MergeServerTag(st, fresh, /*is_new=*/true);
			cache.emplace(ecid, std::move(fresh));
		} else {
			MergeServerTag(st, map_it->second, /*is_new=*/false);
		}
	}

	// Evict cache entries not seen this tick -- gone on the amuled side, or a
	// fresh connection is rebuilding the list from a different serverlist source.
	for (auto it = cache.begin(); it != cache.end();) {
		if (seen.find(it->first) == seen.end()) {
			it = cache.erase(it);
		} else {
			++it;
		}
	}
}

// --- /stats/tree -------------------------------------------------------

namespace
{

// EC value type -> stable lowercase API string. Mirrors the EC_VALUE_* enum;
// the numeric value is carried raw so clients format and localize.
const char *ECStatValueTypeName(int type)
{
	switch (type) {
	case EC_VALUE_INTEGER:
		return "integer";
	case EC_VALUE_ISTRING:
		// Both ISTRING and ISHORT are plain integers the desktop happens to render abbreviated
		// ("12.5k"). That is a wx formatter choice with nothing a REST client can act on, so they
		// collapse onto the same token.
		return "integer";
	case EC_VALUE_BYTES:
		return "bytes";
	case EC_VALUE_ISHORT:
		return "integer";
	case EC_VALUE_TIME:
		return "time";
	case EC_VALUE_SPEED:
		return "speed";
	case EC_VALUE_STRING:
		return "string";
	case EC_VALUE_DOUBLE:
		return "double";
	default:
		return "integer";
	}
}

// Extract one EC_TAG_STAT_NODE_VALUE as a typed value, raw and untranslated.
// Recurses one level for the optional nested "(total ...)" value.
void ExtractStatsValue(const CECTag *v, StatsTreeValue &out)
{
	const CECTag *vt = v->GetTagByName(EC_TAG_STAT_VALUE_TYPE);
	const int type = vt != nullptr ? (int)vt->GetInt() : EC_VALUE_INTEGER;
	out.type = ECStatValueTypeName(type);
	switch (type) {
	case EC_VALUE_STRING:
		// The wire string is English (daemon uses wxTRANSLATE); the API must
		// relay it verbatim and never translate -- that is a client concern.
		out.kind = StatsTreeValue::Str;
		out.str = std::string(v->GetStringData().utf8_str());
		break;
	case EC_VALUE_DOUBLE:
		out.kind = StatsTreeValue::Dbl;
		out.dbl = v->GetDoubleData();
		break;
	default:
		out.kind = StatsTreeValue::Num;
		out.num = v->GetInt();
		break;
	}
	// Locale-independent sentinel token, when the daemon tagged this value.
	// Additive: the English string above is left intact.
	const CECTag *et = v->GetTagByName(EC_TAG_STAT_VALUE_ENUM);
	if (et) {
		out.enum_token = std::string(et->GetStringData().utf8_str());
	}
	const CECTag *nested = v->GetTagByName(EC_TAG_STAT_NODE_VALUE);
	if (nested) {
		StatsTreeValue e;
		ExtractStatsValue(nested, e);
		out.extra.push_back(std::move(e));
	}
}

void ParseStatsTreeNode(const CECTag *node, StatsTreeNode &out)
{
	const CEC_StatTree_Node_Tag *n = static_cast<const CEC_StatTree_Node_Tag *>(node);
	// Untranslated English label template exactly as EC carries it (e.g.
	// "Uptime: %s"); NOT GetDisplayString(), which translates and locale-formats.
	out.label = std::string(n->GetStringData().utf8_str());
	// Stable machine key, if the daemon set one. Legacy daemons omit the
	// tag; out.key stays empty and is dropped from the JSON.
	const CECTag *keyTag = n->GetTagByName(EC_TAG_STAT_NODE_KEY);
	if (keyTag) {
		out.key = std::string(keyTag->GetStringData().utf8_str());
	}
	// Raw machine value (client version / OS string) for data-labelled
	// nodes. Legacy daemons omit it; out.raw stays empty and is dropped.
	const CECTag *rawTag = n->GetTagByName(EC_TAG_STAT_NODE_RAW);
	if (rawTag) {
		out.raw = std::string(rawTag->GetStringData().utf8_str());
	}
	// Raw numeric ratio (download-per-upload), only present on the ratio node
	// and only when the daemon could compute it. Legacy daemons omit both.
	const CECTag *ratioTag = n->GetTagByName(EC_TAG_STAT_NODE_RATIO);
	if (ratioTag) {
		out.has_ratio_session = true;
		out.ratio_session = ratioTag->GetDoubleData();
	}
	const CECTag *ratioTotalTag = n->GetTagByName(EC_TAG_STAT_NODE_RATIO_TOTAL);
	if (ratioTotalTag) {
		out.has_ratio_total = true;
		out.ratio_total = ratioTotalTag->GetDoubleData();
	}
	for (CECTag::const_iterator it = n->begin(); it != n->end(); ++it) {
		if (it->GetTagName() == EC_TAG_STAT_NODE_VALUE) {
			StatsTreeValue v;
			ExtractStatsValue(&*it, v);
			out.values.push_back(std::move(v));
		} else if (it->GetTagName() == EC_TAG_STATTREE_NODE) {
			StatsTreeNode child;
			ParseStatsTreeNode(&*it, child);
			out.children.push_back(std::move(child));
		}
	}
}

} // namespace

void ParseStatsTreeFromPacket(const CECPacket *resp, StatsTreeNode &out)
{
	out.label.clear();
	out.values.clear();
	out.children.clear();
	if (!resp)
		return;
	// amuled emits a single root EC_TAG_STATTREE_NODE whose label is always an unlabeled
	// container, so it is dropped and its direct children surface at the top level.
	const CECTag *root = resp->GetTagByName(EC_TAG_STATTREE_NODE);
	if (!root)
		return;
	for (CECTag::const_iterator it = root->begin(); it != root->end(); ++it) {
		if (it->GetTagName() != EC_TAG_STATTREE_NODE)
			continue;
		StatsTreeNode child;
		ParseStatsTreeNode(&*it, child);
		out.children.push_back(std::move(child));
	}
}

// --- /stats/graphs/{graph} --------------------------------------------

namespace
{

// EC_TAG_STATSGRAPH_DATA is a binary blob of N interleaved uint32 channels, each value
// pre-converted to network byte order via ENDIAN_HTONL on the amuled side (Statistics.cpp),
// so it has to be swapped back to host order before consumption.
std::uint32_t BigEndianToHost32(const std::uint8_t *p)
{
	return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
	       (static_cast<std::uint32_t>(p[2]) << 8) | (static_cast<std::uint32_t>(p[3]));
}

void UnpackInterleavedUint32(const std::uint8_t *bytes,
	std::size_t byte_len,
	unsigned num_channels,
	std::vector<std::vector<std::uint32_t>> &out_channels)
{
	out_channels.assign(num_channels, std::vector<std::uint32_t>{});
	if (!bytes || byte_len == 0 || num_channels == 0)
		return;
	const std::size_t total_u32s = byte_len / sizeof(std::uint32_t);
	const std::size_t num_points = total_u32s / num_channels;
	for (unsigned c = 0; c < num_channels; ++c) {
		out_channels[c].reserve(num_points);
	}
	for (std::size_t p = 0; p < num_points; ++p) {
		for (unsigned c = 0; c < num_channels; ++c) {
			out_channels[c].push_back(
				BigEndianToHost32(bytes + (p * num_channels + c) * sizeof(std::uint32_t)));
		}
	}
}

// Keep only the newest `keep` samples. The series arrive oldest-first, so
// the tail is what survives.
void TruncateToLast(std::vector<std::uint32_t> &v, std::uint32_t keep)
{
	if (keep > 0 && v.size() > static_cast<std::size_t>(keep)) {
		v.erase(v.begin(), v.end() - keep);
	}
}

} // namespace

void ParseGraphsFromPacket(const CECPacket *resp, StatsGraphs &out)
{
	out = StatsGraphs{};
	if (!resp)
		return;

	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATSGRAPH_DATA)) {
		// 4 interleaved channels per amuled-side layout (Statistics.cpp):
		//  ch0 = kBpsDownCur * 1024  (bytes per second)
		//  ch1 = kBpsUpCur   * 1024  (bytes per second)
		//  ch2 = cntConnections      (active client connections)
		//  ch3 = kadNodesCur         (Kad nodes currently routed)
		std::vector<std::vector<std::uint32_t>> channels;
		UnpackInterleavedUint32(static_cast<const std::uint8_t *>(t->GetTagData()),
			t->GetTagDataLen(),
			/*num_channels=*/4,
			channels);
		if (channels.size() >= 4) {
			out.download_bytes_per_second = std::move(channels[0]);
			out.upload_bytes_per_second = std::move(channels[1]);
			out.connections = std::move(channels[2]);
			out.kad_nodes = std::move(channels[3]);
		}
	}
	if (const CECTag *t = resp->GetTagByName(EC_TAG_STATSGRAPH_DATA_CONN)) {
		// 2 interleaved channels, filled by the same amuled loop and from the same records as
		// EC_TAG_STATSGRAPH_DATA, so index i lines up across both:
		//  ch0 = cntUploads   (peers we are pushing to)
		//  ch1 = cntDownloads (peers we are pulling from)
		std::vector<std::vector<std::uint32_t>> channels;
		UnpackInterleavedUint32(static_cast<const std::uint8_t *>(t->GetTagData()),
			t->GetTagDataLen(),
			/*num_channels=*/2,
			channels);
		if (channels.size() >= 2) {
			out.active_uploads = std::move(channels[0]);
			out.active_downloads = std::move(channels[1]);
		}
	}

	// How many records a resolution range holds. Ask for more and the daemon repeats records
	// instead of failing, which the caller cannot detect since no timestamps are on the wire --
	// so this bounds every series below. Absent on daemons predating the tag.
	{
		std::uint16_t depth = 0;
		if (resp->AssignIfExist(EC_TAG_STATSGRAPH_DEPTH, depth) && depth > 0) {
			out.max_points = depth;
		}
	}

	// The daemon divides both byte counters by 1024 before sending
	// (Statistics.cpp, RecordHistory), so scale back to make the unit true.
	if (resp->AssignIfExist(EC_TAG_STATSGRAPH_SESSION_DL, out.session_download_bytes)) {
		out.session_download_bytes *= 1024;
	}
	if (resp->AssignIfExist(EC_TAG_STATSGRAPH_SESSION_UL, out.session_upload_bytes)) {
		out.session_upload_bytes *= 1024;
	}
	// Not bytes: the time-integral of the Kad node count. Passed through
	// unscaled -- it is only meaningful divided by the session duration.
	resp->AssignIfExist(EC_TAG_STATSGRAPH_SESSION_KAD, out.session_kad_node_seconds);
	resp->AssignIfExist(EC_TAG_STATSGRAPH_SESSION_TIMESPAN, out.session_duration_seconds);

	// Drop anything past the daemon's per-range depth. Beyond it the walk hands back repeated
	// records, and reconstructing a time axis over those draws them as distinct samples --
	// silently compressing time across the plot.
	TruncateToLast(out.download_bytes_per_second, out.max_points);
	TruncateToLast(out.upload_bytes_per_second, out.max_points);
	TruncateToLast(out.connections, out.max_points);
	TruncateToLast(out.kad_nodes, out.max_points);
	TruncateToLast(out.active_uploads, out.max_points);
	TruncateToLast(out.active_downloads, out.max_points);
}

// --- /search/results (full fetch per tick) -----------------------------

namespace
{
// CSearchFile::DownloadStatus (SearchFile.h) → wire string (issue #429).
// Values are ABI-stable (serialized over EC as EC_TAG_PARTFILE_STATUS).
const char *SearchStatusName(std::uint32_t code)
{
	switch (code) {
	case 0: // NEW
		return "new";
	case 1: // DOWNLOADED
		return "downloaded";
	case 2: // QUEUED
		return "queued";
	case 3: // CANCELED
		return "canceled";
	case 4: // QUEUEDCANCELED
		return "queued_canceled";
	default:
		return "new";
	}
}

} // namespace

// Definition of the shared token helper declared in Refresher.h; see there
// for why there is only one.
std::string FileTypeToken(const std::string &name)
{
	const wxString desc =
		GetFiletypeByName(CPath(wxString::FromUTF8(name.c_str())), /*translated=*/false);
	std::string s(desc.utf8_str());
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	// GetFiletypeDesc() returns UI labels, and lowercasing them left three problems in one
	// enum: plurals where the token names ONE file's type, a hyphen where every other enum
	// token is snake_case, and "any" for unknown.
	static const std::map<std::string, std::string> kNormalised = {
		{ "videos", "video" },
		{ "audio", "audio" },
		{ "archives", "archive" },
		{ "disc images", "disc_image" },
		{ "pictures", "picture" },
		{ "texts", "text" },
		{ "programs", "program" },
		{ "any", "unknown" },
	};
	const auto it = kNormalised.find(s);
	// An unrecognised label means the core grew a type this build does not
	// know; "unknown" is the honest answer, and matches what "any" meant.
	return it != kNormalised.end() ? it->second : std::string("unknown");
}

namespace
{

// "unknown" is deliberately absent: the rows report it for a file whose extension names no
// category, and ed2k has no term for that, so a search filtered on it would quietly match nothing.
// Rejecting it says so instead. Ordered as the desktop's dropdown is, because the error message
// lists them in this order.
const std::pair<const char *, const wxChar *> kSearchFileTypes[] = {
	{ "audio", ED2KFTSTR_AUDIO },
	{ "video", ED2KFTSTR_VIDEO },
	{ "picture", ED2KFTSTR_IMAGE },
	{ "text", ED2KFTSTR_DOCUMENT },
	{ "program", ED2KFTSTR_PROGRAM },
	{ "archive", ED2KFTSTR_ARCHIVE },
	{ "disc_image", ED2KFTSTR_CDIMAGE },
};

} // namespace

std::string SearchFileTypeTerm(const std::string &token)
{
	for (const auto &entry : kSearchFileTypes) {
		if (token == entry.first) {
			return std::string(wxString(entry.second).utf8_str());
		}
	}
	return std::string();
}

std::string SearchFileTypeToken(const std::string &term)
{
	for (const auto &entry : kSearchFileTypes) {
		if (term == std::string(wxString(entry.second).utf8_str())) {
			return entry.first;
		}
	}
	return std::string();
}

std::string SearchFileTypeTokenList()
{
	std::string list;
	for (const auto &entry : kSearchFileTypes) {
		if (!list.empty()) {
			list += ", ";
		}
		list += '"';
		list += entry.first;
		list += '"';
	}
	return list;
}

// Merge one EC_TAG_SEARCHFILE onto a result, writing only the fields the tag actually
// carries. This is the whole contract of the incremental union poll: the daemon diffs a
// result against what it last sent us and emits only what moved, so an absent field means
// "unchanged", never "cleared".
void MergeSearchResultTag(const CEC_SearchFile_Tag *sf, SearchResult &r)
{
	r.ecid = sf->ID();
	// Identity and the immutable descriptors. Under INC_UPDATE these travel once and are diffed
	// away afterwards, and the accessors go through GetTagByNameSafe -- an absent tag reads as
	// "" or 0, which would wipe the field. So each is written only when its tag is actually on
	// this packet.
	if (sf->GetTagByName(EC_TAG_PARTFILE_HASH)) {
		std::string h(sf->FileHashString().utf8_str());
		std::transform(
			h.begin(), h.end(), h.begin(), [](unsigned char c) { return std::tolower(c); });
		r.hash = std::move(h);
	}
	if (sf->GetTagByName(EC_TAG_PARTFILE_NAME)) {
		r.name = std::string(sf->FileName().utf8_str());
	}
	if (sf->GetTagByName(EC_TAG_PARTFILE_SIZE_FULL)) {
		r.size = sf->SizeFull();
	}
	{
		std::uint32_t v = 0;
		if (sf->AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT, v))
			r.source_count = v;
	}
	{
		std::uint32_t v = 0;
		if (sf->AssignIfExist(EC_TAG_PARTFILE_SOURCE_COUNT_XFER, v))
			r.complete_source_count = v;
	}
	// Grouping: a child hit carries its parent's ECID in EC_TAG_SEARCH_PARENT.
	// Folded into the parent's children[] in the second pass below.
	{
		std::uint32_t v = 0;
		if (sf->AssignIfExist(EC_TAG_SEARCH_PARENT, v)) {
			r.parent_ecid = v;
			r.has_parent = true;
		}
	}
	{
		std::uint8_t v = 0;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_RATING, v))
			r.rating = v;
	}
	// Download status: amuled packs the CSearchFile status in EC_TAG_PARTFILE_STATUS.
	// `already_downloaded` is not its own field on the wire -- AlreadyHave() reads the same tag
	// -- so both move together. Writing the absent case as status 0 would report every
	// unchanged result as "new".
	{
		std::uint32_t v = 0;
		if (sf->AssignIfExist(EC_TAG_PARTFILE_STATUS, v)) {
			r.status = SearchStatusName(v);
			r.already_downloaded = sf->AlreadyHave();
		}
	}
	// Derived from the filename, so it is recomputed whenever the name is.
	if (!r.name.empty()) {
		r.type = FileTypeToken(r.name);
	}
	// Browse-only: the folder this file sits in inside the peer's share. The core attaches it
	// to results filed from a shared-file listing and nothing else, so an ordinary server/Kad
	// hit leaves it empty.
	if (const CECTag *x = sf->GetTagByName(EC_TAG_SEARCHFILE_DIRECTORY)) {
		r.directory = std::string(x->GetStringData().utf8_str());
	}
	// Media metadata, present when the hit carried FT_MEDIA_* tags. On a locally known file
	// those are our own probe's values; on a remote hit they are whatever the responding server
	// advertised, which is not validated anywhere and can contradict the file (a .pdf with a
	// runtime and an xvid codec is a real observed result). Passed through as sent -- the API
	// documents the search-result `media` as unverified.
	{
		std::uint32_t v = 0;
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_MEDIA_LENGTH, v)) {
			r.media.duration_seconds = v;
		}
		if (sf->AssignIfExist(EC_TAG_KNOWNFILE_MEDIA_BITRATE, v)) {
			r.media.bitrate_kilobits_per_second = v;
		}
	}
	if (const CECTag *x = sf->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_CODEC)) {
		r.media.codec = std::string(x->GetStringData().utf8_str());
	}
	if (const CECTag *x = sf->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_ARTIST)) {
		r.media.artist = std::string(x->GetStringData().utf8_str());
	}
	if (const CECTag *x = sf->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_ALBUM)) {
		r.media.album = std::string(x->GetStringData().utf8_str());
	}
	if (const CECTag *x = sf->GetTagByName(EC_TAG_KNOWNFILE_MEDIA_TITLE)) {
		r.media.title = std::string(x->GetStringData().utf8_str());
	}
	// Derived from the fields, exactly as MergeKnownFileDetail does for a shared file. Both
	// paths share AddMediaTagsPresent on the daemon side, so either can be sent a zero / empty
	// "this field is gone" tag -- latching on any tag being present would mark a result as
	// having media with every field blank.
	r.has_media = r.media.duration_seconds != 0 || r.media.bitrate_kilobits_per_second != 0 ||
		      !r.media.codec.empty() || !r.media.artist.empty() || !r.media.album.empty() ||
		      !r.media.title.empty();
	// On-demand Kad community ratings/comments. Same 4-children-per-entry positional container
	// the download side uses (username, filename, rating, comment).
	//
	// This container is the one field where absence is a value, not silence: it is built only
	// when there are notes and is added without the valuemap, so it is never diffed away. An
	// absent one means "no notes", and a present one replaces the set rather than appending.
	// The searching flag beside it goes through the valuemap like everything else.
	r.comments.clear();
	if (const CECTag *cont = sf->GetTagByName(EC_TAG_PARTFILE_COMMENTS)) {
		std::vector<const CECTag *> kids;
		for (const CECTag &kid : *cont)
			kids.push_back(&kid);
		for (std::size_t i = 0; i + 3 < kids.size(); i += 4) {
			SearchResult::Comment c;
			c.username = std::string(kids[i]->GetStringData().utf8_str());
			c.filename = std::string(kids[i + 1]->GetStringData().utf8_str());
			c.rating =
				static_cast<std::int32_t>(static_cast<std::int64_t>(kids[i + 2]->GetInt()));
			c.comment = std::string(kids[i + 3]->GetStringData().utf8_str());
			r.comments.push_back(std::move(c));
		}
	}
	{
		std::uint32_t v = 0;
		if (sf->AssignIfExist(EC_TAG_PARTFILE_KAD_COMMENT_SEARCHING, v))
			r.kad_comment_searching = v != 0;
	}
}

// Rebuild the folded view (`results`) from the flat merge target (`raw`). Kept as a pass
// over `raw` rather than merged into directly: a grouped child is addressable by its own
// ECID on the wire and gets diffed tags of its own, so it has to stay in `raw`, while every
// reader wants it nested in its parent.
void RebuildFoldedResults(
	const std::map<std::uint32_t, SearchResult> &raw, std::map<std::uint32_t, SearchResult> &out)
{
	out.clear();
	// Parents first, so a child always finds its parent already present.
	for (const auto &kv : raw) {
		if (!kv.second.has_parent)
			out.emplace(kv.first, kv.second);
	}
	// Then fold each child into its parent's children[], so the API serves one row per hash+size
	// with the alternative filenames nested. A child whose parent is not in the set -- which
	// should not happen -- is promoted to a top-level row instead, so nothing is silently lost.
	for (const auto &kv : raw) {
		const SearchResult &child = kv.second;
		if (!child.has_parent)
			continue;
		auto pit = out.find(child.parent_ecid);
		if (pit == out.end()) {
			out.emplace(kv.first, child);
			continue;
		}
		SearchResult::Child c;
		c.ecid = child.ecid;
		c.name = child.name;
		c.hash = child.hash;
		c.source_count = child.source_count;
		c.complete_source_count = child.complete_source_count;
		c.directory = child.directory;
		pit->second.children.push_back(std::move(c));
	}
}

// Apply one incremental multi-search union reply across every search slot.
//
// The reply is not per-search: it carries every result of every search the daemon holds,
// and it carries them incrementally. Two consequences.
//
// First, EC_TAG_SEARCH_ID travels only the first time the daemon tells us about a result --
// after that the tag is diffed away, because a result never changes owner. So a tag without
// one is attributed through `owner`.
//
// Second, absence no longer means deletion: removal is explicit, as one EC_TAG_FILE_REMOVED
// per gone ECID. Sweeping "anything missing is gone" here would delete the whole result set
// on the first quiet poll.
void ApplySearchUnion(const CECPacket *resp,
	std::map<std::uint32_t, SearchSlot> &slots,
	std::map<std::uint32_t, std::uint32_t> &owner,
	std::uint32_t default_sid)
{
	if (!resp)
		return;
	// Slots that actually took a change, so the fold below only re-runs for
	// those rather than for every open search on every poll.
	std::set<std::uint32_t> touched;

	for (const CECTag &tag : *resp) {
		const CECTag *t = &tag;

		if (t->GetTagName() == EC_TAG_FILE_REMOVED) {
			const std::uint32_t ecid = static_cast<std::uint32_t>(t->GetInt());
			const auto oit = owner.find(ecid);
			if (oit == owner.end())
				continue;
			const auto sit = slots.find(oit->second);
			if (sit == slots.end()) {
				owner.erase(oit);
				continue;
			}
			if (sit->second.detached) {
				// The daemon evicted this whole search and is tombstoning its results on
				// the way out. Retirement deliberately keeps them for late reads, so the
				// removals are ignored -- and the index entries with them, since nothing
				// else will re-establish them.
				continue;
			}
			if (sit->second.raw.erase(ecid) != 0)
				touched.insert(oit->second);
			owner.erase(oit);
			continue;
		}

		if (t->GetTagName() != EC_TAG_SEARCHFILE)
			continue;
		const CEC_SearchFile_Tag *sf = static_cast<const CEC_SearchFile_Tag *>(t);
		const std::uint32_t ecid = sf->ID();

		// Present on a result's first appearance, diffed away afterwards.
		//
		// The index is written only once this tag is known to be applicable: a slot that turns
		// out to be missing or detached takes an early exit, and an entry written ahead of those
		// would outlive the slot it points at.
		std::uint32_t sid = 0;
		bool sid_is_new = false;
		if (const CECTag *x = sf->GetTagByName(EC_TAG_SEARCH_ID)) {
			sid = static_cast<std::uint32_t>(x->GetInt());
			sid_is_new = true;
		} else if (default_sid != 0) {
			// A per-search reply: every tag in it belongs to the search the
			// caller asked for, and that form carries no id of its own.
			sid = default_sid;
			sid_is_new = true;
		} else {
			const auto oit = owner.find(ecid);
			if (oit == owner.end()) {
				// A diffed tag for a result we have no record of. Only reachable if our
				// slot went away while the daemon still believed we held it, and inventing
				// a slot would produce a search with no lifecycle state.
				continue;
			}
			sid = oit->second;
		}

		const auto sit = slots.find(sid);
		if (sit == slots.end()) {
			// Results for a search this session has no slot for -- one started in amulegui or the
			// monolithic GUI, since the union responder walks every search the core holds.
			// Dropped rather than auto-created: MarkSearchStarted / discovery own slot creation
			// and the lifecycle state. Whoever creates the slot re-reads the search in full
			// instead, via FetchOneSearchFull, which bypasses the differential stream.
			owner.erase(ecid);
			continue;
		}
		if (sit->second.detached) {
			// Frozen: the daemon no longer holds this search, so anything
			// arriving for it is the tail of an eviction, not an update.
			continue;
		}
		if (sid_is_new)
			owner[ecid] = sid;
		auto &slot_results = sit->second.raw;
		const auto existing = slot_results.find(ecid);
		if (existing == slot_results.end()) {
			// First sight of this result. Seed the fields whose "absent" reading differs between
			// a fresh row and a diff: status has no sensible empty value, and merging onto a
			// default-constructed SearchResult would leave it "", which is not a state any
			// consumer knows.
			SearchResult fresh;
			fresh.ecid = ecid;
			fresh.status = SearchStatusName(0);
			MergeSearchResultTag(sf, fresh);
			slot_results.emplace(ecid, std::move(fresh));
		} else {
			MergeSearchResultTag(sf, existing->second);
			existing->second.ecid = ecid;
		}
		touched.insert(sid);
	}

	for (std::uint32_t sid : touched) {
		const auto sit = slots.find(sid);
		if (sit != slots.end())
			RebuildFoldedResults(sit->second.raw, sit->second.results);
	}
}

void ApplySearchFullReply(const CECPacket *resp,
	std::map<std::uint32_t, SearchSlot> &slots,
	std::map<std::uint32_t, std::uint32_t> &owner,
	std::uint32_t search_id,
	bool replace)
{
	auto sit = slots.find(search_id);
	if (sit == slots.end())
		return;
	if (replace) {
		// Drop the old rows AND their index entries: the reply below re-adds an
		// entry for every result it carries, so anything not re-added is gone.
		for (const auto &entry : sit->second.raw)
			owner.erase(entry.first);
		sit->second.raw.clear();
	}
	ApplySearchUnion(resp, slots, owner, search_id);
	sit = slots.find(search_id);
	if (sit == slots.end())
		return;
	// ApplySearchUnion only refolds slots it touched, and an empty reply touches
	// nothing -- exactly the case where the stale fold has to be cleared.
	if (replace) {
		RebuildFoldedResults(sit->second.raw, sit->second.results);
		// Only a replace answers the question the flag asks. A merge re-reads every row the
		// daemon still has, but it cannot remove one it has dropped -- the tombstones went out in
		// the union reply that was lost. Clearing the flag here would leave those rows in place
		// for the life of the slot.
		sit->second.needs_resync = false;
	}
}

// --- Search-progress, daemon-supplied lifecycle path -------------------
//
// Reads EC_TAG_SEARCH_LIFECYCLE_STATE from the EC_OP_SEARCH_PROGRESS response. No sentinel
// decode, no `saw_in_progress` tracking, no defensive timeout: the daemon's flag is the
// source of truth, and amuleapi pins a version that carries the tag.
SearchProgressSnapshot AdvanceSearchProgress(const SearchProgressSnapshot &prev,
	std::uint32_t lifecycle_state,
	std::uint32_t pct_now,
	int kad_active)
{
	SearchProgressSnapshot next = prev;
	if (lifecycle_state == 2 /* SEARCH_LIFECYCLE_FINISHED */) {
		next.percent = 100;
		next.complete = true;
		next.active = false;
	} else if (lifecycle_state == 1 /* SEARCH_LIFECYCLE_RUNNING */) {
		next.complete = false;
		next.active = true;
		// Unified 0..100 the daemon already computed for this search kind (global
		// = real server-queue percent; Kad = cosmetic time-ramp; local = instant).
		next.percent = (pct_now > 100) ? 100 : pct_now;
	} else {
		// SEARCH_LIFECYCLE_IDLE -- refresher shouldn't be calling us
		// in this state (active was true on entry), but stay defensive.
		next.complete = false;
		next.active = false;
		next.percent = 0;
	}
	next.kad_active = next.active && (kad_active >= 0 ? kad_active != 0 : next.kind == "kad");
	return next;
}

// --- /preferences + /categories (one EC roundtrip) ---------------------

namespace
{

void ParseCategoryTag(const CECTag *cat_tag, CategorySnapshot &c)
{
	const CEC_Category_Tag *ct = static_cast<const CEC_Category_Tag *>(cat_tag);
	// Category index lives in the tag's int payload, set by CECTag(name,
	// cat_index) at construction (ECSpecialCoreTags.cpp category ctor).
	c.index = static_cast<std::uint32_t>(ct->GetInt());
	c.name = std::string(ct->Name().utf8_str());
	c.path = std::string(ct->Path().utf8_str());
	c.comment = std::string(ct->Comment().utf8_str());
	c.color = ct->Color();
	c.priority_code = ct->Prio();
	// Reuse the download-priority namer -- categories share the PR_* code space.
	{
		bool _ignore = false;
		c.priority = PriorityName(c.priority_code, _ignore);
	}
}

void ParseGeneralPrefs(const CECTag *gen, PreferencesSnapshot &out)
{
	if (const CECTag *t = gen->GetTagByName(EC_TAG_USER_NICK)) {
		out.nickname = std::string(t->GetStringData().utf8_str());
	}
	if (const CECTag *t = gen->GetTagByName(EC_TAG_USER_HASH)) {
		out.user_hash = std::string(t->GetMD4Data().Encode().Lower().utf8_str());
	}
	if (const CECTag *t = gen->GetTagByName(EC_TAG_USER_HOST)) {
		out.daemon_host_name = std::string(t->GetStringData().utf8_str());
	}
	// Read the value, not the tag's presence: the core always sends this one,
	// so presence-testing it could only ever answer true.
	if (const CECTag *t = gen->GetTagByName(EC_TAG_GENERAL_CHECK_NEW_VERSION)) {
		out.version_check_enabled = (t->GetInt() != 0);
	}
	// Capability: 3.1+ daemons always send this bool (true when built with
	// ENABLE_VERSION_CHECK, false when compiled out). Absent means a pre-3.1 daemon that cannot
	// relay a result over EC anyway, so it stays false.
	if (const CECTag *t = gen->GetTagByName(EC_TAG_GENERAL_VERSION_CHECK_AVAILABLE)) {
		out.version_check_available = t->GetInt() != 0;
	}
	if (const CECTag *t = gen->GetTagByName(EC_TAG_GENERAL_UPNP_AVAILABLE)) {
		out.upnp_supported = t->GetInt() != 0;
	}
}

void ParseConnectionPrefs(const CECTag *conn, PreferencesSnapshot &out)
{
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_MAX_UL)) {
		out.max_upload_kibibytes_per_second = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_MAX_DL)) {
		out.max_download_kibibytes_per_second = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_SLOT_ALLOCATION)) {
		out.upload_slot_min_kibibytes_per_second = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_DL_CAP)) {
		out.download_capacity_kibibytes_per_second = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_UL_CAP)) {
		out.upload_capacity_kibibytes_per_second = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_TCP_PORT)) {
		out.tcp_port = static_cast<std::uint16_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_UDP_PORT)) {
		out.udp_port = static_cast<std::uint16_t>(t->GetInt());
	}
	// EmptyTag markers (presence = true, absence = false). Positive sense: the
	// daemon emits EC_TAG_CONN_UDP_DISABLE only when the port is off.
	out.extended_udp_port_enabled = conn->GetTagByName(EC_TAG_CONN_UDP_DISABLE) == nullptr;
	out.autoconnect = conn->GetTagByName(EC_TAG_CONN_AUTOCONNECT) != nullptr;
	out.reconnect_on_connection_loss = conn->GetTagByName(EC_TAG_CONN_RECONNECT) != nullptr;
	out.extra_upload_slots_enabled = conn->GetTagByName(EC_TAG_CONN_EXTRA_UPLOAD_SLOTS) != nullptr;
	out.ed2k_enabled = conn->GetTagByName(EC_TAG_NETWORK_ED2K) != nullptr;
	out.kad_enabled = conn->GetTagByName(EC_TAG_NETWORK_KADEMLIA) != nullptr;
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_BIND_ADDRESS)) {
		out.bind_address = std::string(t->GetStringData().utf8_str());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_BIND_INTERFACE)) {
		out.bind_interface = std::string(t->GetStringData().utf8_str());
	}
	// Proxy (password is write-only: deliberately not read here).
	if (const CECTag *t = conn->GetTagByName(EC_TAG_PROXY_ENABLE)) {
		out.proxy_enabled = t->GetInt() != 0;
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_PROXY_TYPE)) {
		// Wire int -> API enum string (#655). An out-of-range value leaves
		// the field empty rather than inventing a type the daemon never sent.
		switch (t->GetInt()) {
		case 0:
			out.proxy_type = "socks5";
			break;
		case 1:
			out.proxy_type = "socks4";
			break;
		case 2:
			out.proxy_type = "http";
			break;
		case 3:
			out.proxy_type = "socks4a";
			break;
		default:
			out.proxy_type.clear();
			break;
		}
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_PROXY_HOST)) {
		out.proxy_host = std::string(t->GetStringData().utf8_str());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_PROXY_PORT)) {
		out.proxy_port = static_cast<std::uint16_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_PROXY_AUTH)) {
		out.proxy_auth_enabled = t->GetInt() != 0;
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_PROXY_USER)) {
		out.proxy_user = std::string(t->GetStringData().utf8_str());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_UPNP_ENABLED)) {
		out.upnp_enabled = t->GetInt() != 0;
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_UPNP_TCP_PORT)) {
		out.upnp_control_point_port = static_cast<std::uint16_t>(t->GetInt());
	}

	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_MAX_FILE_SOURCES)) {
		out.max_sources_per_file_count = static_cast<std::uint32_t>(t->GetInt());
	}
	if (const CECTag *t = conn->GetTagByName(EC_TAG_CONN_MAX_CONN)) {
		out.max_connection_count = static_cast<std::uint32_t>(t->GetInt());
	}
}

// --- Extended EC-carried preference categories ------
//
// One walk over the declarative field table in PrefsSchema.cpp replaces the twelve
// hand-written per-category parsers this used to be.
//
// Boolean encoding follows the core serializer (ECSpecialMuleTags.cpp): most bools are
// emitted as a bare CECEmptyTag only when true, so presence == true and absence must
// actively write `false`; a few are emitted as a value tag every time, and those leave the
// member at its default when the tag is missing. That difference is the PrefEnc column.

void ApplyPrefFieldFromTag(const PrefField &f, const CECTag *group, PreferencesSnapshot &out)
{
	if (!f.member || f.access == PrefAccess::Retired)
		return; // write-only or retired row: nothing is ever read back

	const CECTag *t = group->GetTagByName(f.tag);

	if (f.type == PrefType::Bool && f.enc == PrefEnc::Presence) {
		// Presence tags carry their answer in absence too, so this assigns
		// unconditionally. `invert` covers EC_TAG_CONN_UDP_DISABLE.
		const bool present = (t != nullptr);
		*static_cast<bool *>(f.member(out)) = f.invert ? !present : present;
		return;
	}

	if (!t)
		return; // absent value tag: keep the snapshot default

	switch (f.type) {
	case PrefType::Bool: {
		const bool v = (t->GetInt() != 0);
		*static_cast<bool *>(f.member(out)) = f.invert ? !v : v;
		break;
	}
	case PrefType::Uint16:
		*static_cast<std::uint16_t *>(f.member(out)) = static_cast<std::uint16_t>(t->GetInt());
		break;
	case PrefType::Uint32: {
		// ec_scale != 0 means EC and the API use different units. Division is exact for the three
		// rows that use it -- the core stores whole minutes and multiplies on the way out -- so
		// nothing is lost here.
		const std::uint64_t raw = static_cast<std::uint64_t>(t->GetInt());
		*static_cast<std::uint32_t *>(f.member(out)) =
			static_cast<std::uint32_t>(f.ec_scale ? raw / f.ec_scale : raw);
		break;
	}
	case PrefType::String:
		*static_cast<std::string *>(f.member(out)) = std::string(t->GetStringData().utf8_str());
		break;
	case PrefType::Md4Hex:
		*static_cast<std::string *>(f.member(out)) =
			std::string(t->GetMD4Data().Encode().Lower().utf8_str());
		break;
	case PrefType::StringArray: {
		auto &vec = *static_cast<std::vector<std::string> *>(f.member(out));
		vec.clear();
		for (const CECTag &child : *t) {
			if (child.GetTagName() == EC_TAG_STRING)
				vec.emplace_back(child.GetStringData().utf8_str());
		}
		break;
	}
	case PrefType::Enum: {
		// The wire carries the index into the row's name table. An out-of-range value leaves the
		// default rather than inventing a member the daemon never named. GetInt() is unsigned, so
		// the index stays unsigned: a signed copy would narrow, and the >= 0 half of the range
		// check would be dead.
		const std::uint64_t idx = t->GetInt();
		std::uint64_t n = 0;
		while (f.enum_names[n] != nullptr)
			++n;
		if (idx < n)
			*static_cast<std::string *>(f.member(out)) = f.enum_names[idx];
		break;
	}
	}
}

} // namespace

void ParsePreferencesFromPacket(
	const CECPacket *resp, PreferencesSnapshot &out_prefs, std::vector<CategorySnapshot> &out_cats)
{
	out_cats.clear();
	if (!resp)
		return;

	// A previous connection's value must not imply support on an older daemon.
	out_prefs.advanced.write_buffer_limit_supported = false;
	out_prefs.advanced.write_buffer_limit_mebibytes = 0;
	out_prefs.advanced.kad_max_served_buddies_supported = false;
	out_prefs.advanced.kad_max_served_buddies = 0;
	out_prefs.advanced.debug_categories_supported = false;
	out_prefs.advanced.log_level_supported = false;
	out_prefs.advanced.log_level = "info";
	out_prefs.advanced.verbose_logging_logfile_only = false;
	out_prefs.advanced.debug_categories.clear();
	out_prefs.advanced.debug_categories_enabled.clear();
	// The daemon's own fallback for an out-of-range value.
	out_prefs.ip_versions = "ipv4_only";
	out_prefs.ipv6_advertising = "when_verified";
	out_prefs.natt_preferred_transport = "quic";

	// Each prefs sub-section is one top-level CECEmptyTag with named child
	// fields; the table says which section every field lives in.
	for (std::size_t i = 0; i < PrefSchemaSize(); ++i) {
		const PrefField &f = PrefSchema()[i];
		const ec_tagname_t group_tag = f.read_group != 0 ? f.read_group : PrefGroupTagFor(f.category);
		if (const CECTag *group = resp->GetTagByName(group_tag))
			ApplyPrefFieldFromTag(f, group, out_prefs);
	}

	out_prefs.unknown_categories.clear();
	for (std::size_t c = 0; c < PrefCategoryCount(); ++c) {
		const PrefCategory &cat = PrefCategories()[c];
		if (cat.known_by == 0)
			continue;
		const CECTag *group = resp->GetTagByName(cat.group_tag);
		if (!group || !group->GetTagByName(cat.known_by))
			out_prefs.unknown_categories.insert(cat.name);
	}

	// Capability flag that is not a /preferences field: it is reported by /version, so it has
	// no schema row. Absent means a pre-3.1 daemon that cannot relay a result over EC anyway,
	// so it stays false.
	if (const CECTag *gen = resp->GetTagByName(EC_TAG_PREFS_GENERAL)) {
		if (const CECTag *t = gen->GetTagByName(EC_TAG_GENERAL_VERSION_CHECK_AVAILABLE))
			out_prefs.version_check_available = (t->GetInt() != 0);
	}

	if (const CECTag *cats = resp->GetTagByName(EC_TAG_PREFS_CATEGORIES)) {
		for (CECTag::const_iterator it = cats->begin(); it != cats->end(); ++it) {
			const CECTag *cat = &*it;
			if (cat->GetTagName() != EC_TAG_CATEGORY)
				continue;
			CategorySnapshot c;
			ParseCategoryTag(cat, c);
			out_cats.push_back(std::move(c));
		}
	}
}

// RefresherTick + TwoPhaseRefresh live in RefresherTick.cpp so this TU stays App-free and
// the unit tests can link the Apply* functions without pulling in wxApp /
// ExternalConnector.

} // namespace webapi
