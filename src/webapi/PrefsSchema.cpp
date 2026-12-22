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
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307, USA
//

#include "PrefsSchema.h"

#include "SourceSearchLimits.h"
#include "KadServedBuddyPolicy.h" // Needed for KAD_SERVED_BUDDIES
#include "WriteBufferLimits.h"

#include <cstring>
#include <type_traits>

namespace webapi
{

namespace
{

// Enum value tables. Order is the wire order: an entry's index is the integer
// the daemon stores, so entries may be appended but never reordered.
const char *const kProxyTypes[] = { "socks5", "socks4", "http", "socks4a", nullptr };
const char *const kSharedFilesVisibility[] = { "everybody", "friends", "nobody", nullptr };
const char *const kIp2CountrySources[] = { "dbip", "maxmind", "custom", nullptr };
// The stored AddressFamilies values and EIPv6AdvertisingMode.
const char *const kIpVersions[] = { "ipv4_only", "ipv4_and_ipv6", nullptr };
const char *const kIPv6Advertising[] = { "when_verified", "always", "never", nullptr };
// NatTPreferredTransport.
const char *const kNatTTransports[] = { "quic", "utp", nullptr };
// LogLevel.
const char *const kLogLevels[] = { "debug", "info", "warn", "error", nullptr };

// Everything from here to the matching `clang-format on` is a data table, not code, and is kept
// one row per field so it reads as a specification. ColumnLimit is 110 and the longest row is
// ~184 characters, so the formatter would break every row across seven lines -- costing the
// property this table exists for: adding a preference stays a one-line diff.
//
// clang-format off

// Address-of-member accessor with a compile-time guard that the row's declared PrefType matches
// the member's real C++ type. Getting the two out of step is the one way a table row could be
// quietly wrong, so it is a build error.
#define PREF_MEMBER(memb, cpp_type) \
	[](PreferencesSnapshot &p) -> void * { \
		static_assert(std::is_same<decltype(p.memb), cpp_type>::value, \
			"PrefsSchema: declared PrefType does not match the type of " #memb); \
		return &p.memb; \
	}

#define PREF_BOOL(cat, key, tag, enc, inv, acc, memb) \
	{cat, key, tag, PrefType::Bool, enc, inv, acc, 0u, nullptr, nullptr, PREF_MEMBER(memb, bool), 0}

// Same as PREF_BOOL but the tag is read out of a different EC group than the
// one this field's JSON category maps to.
#define PREF_BOOL_INGROUP(cat, key, tag, enc, acc, memb, group) \
	{cat, key, tag, PrefType::Bool, enc, false, acc, 0u, nullptr, nullptr, PREF_MEMBER(memb, bool), group}

// Capability-gated: PATCH answers 409 when the named sibling bool is false.
#define PREF_BOOL_GATED(cat, key, tag, enc, inv, acc, memb, gate) \
	{cat, key, tag, PrefType::Bool, enc, inv, acc, 0u, nullptr, gate, PREF_MEMBER(memb, bool), 0}

#define PREF_U16(cat, key, tag, maxv, acc, memb) \
	{cat, key, tag, PrefType::Uint16, PrefEnc::Value, false, acc, maxv, nullptr, nullptr, PREF_MEMBER(memb, std::uint16_t), 0}

#define PREF_U32(cat, key, tag, maxv, acc, memb) \
	{cat, key, tag, PrefType::Uint32, PrefEnc::Value, false, acc, maxv, nullptr, nullptr, PREF_MEMBER(memb, std::uint32_t), 0}

// Same as PREF_U32 but the API value is the EC value divided by `scale`.
#define PREF_U32_SCALED(cat, key, tag, maxv, acc, memb, scale) \
	{cat, key, tag, PrefType::Uint32, PrefEnc::Value, false, acc, maxv, nullptr, nullptr, PREF_MEMBER(memb, std::uint32_t), 0, scale}

// Numeric rows whose real domain is narrower than their type. `minv`/`maxv` are both inclusive
// and both rejected with a 400; `stepv` is the granularity the core stores at, 0 when the row is
// not quantised.
#define PREF_U32_DOMAIN(cat, key, tag, minv, maxv, stepv, acc, memb) \
	{cat, key, tag, PrefType::Uint32, PrefEnc::Value, false, acc, maxv, nullptr, nullptr, \
		PREF_MEMBER(memb, std::uint32_t), 0, 0, minv, stepv}

// Capability-gated, and null while the capability is false.
#define PREF_U32_DOMAIN_GATED_NULL(cat, key, tag, minv, maxv, acc, memb, gate) \
	{cat, key, tag, PrefType::Uint32, PrefEnc::Value, false, acc, maxv, nullptr, gate, \
		PREF_MEMBER(memb, std::uint32_t), 0, 0, minv, 0, true}

#define PREF_U16_DOMAIN(cat, key, tag, minv, maxv, acc, memb) \
	{cat, key, tag, PrefType::Uint16, PrefEnc::Value, false, acc, maxv, nullptr, nullptr, \
		PREF_MEMBER(memb, std::uint16_t), 0, 0, minv, 0}

// Scaled and bounded: bounds are in the API's unit, applied before scaling.
#define PREF_U32_SCALED_DOMAIN(cat, key, tag, minv, maxv, acc, memb, scale) \
	{cat, key, tag, PrefType::Uint32, PrefEnc::Value, false, acc, maxv, nullptr, nullptr, \
		PREF_MEMBER(memb, std::uint32_t), 0, scale, minv, 0}

#define PREF_STR(cat, key, tag, acc, memb) \
	{cat, key, tag, PrefType::String, PrefEnc::Value, false, acc, 0u, nullptr, nullptr, PREF_MEMBER(memb, std::string), 0}

#define PREF_STRARR(cat, key, tag, acc, memb) \
	{cat, key, tag, PrefType::StringArray, PrefEnc::Value, false, acc, 0u, nullptr, nullptr, PREF_MEMBER(memb, std::vector<std::string>), 0}

// Capability-gated, and null while the capability is false.
#define PREF_STRARR_GATED_NULL(cat, key, tag, acc, memb, gate) \
	{cat, key, tag, PrefType::StringArray, PrefEnc::Value, false, acc, 0u, nullptr, gate, PREF_MEMBER(memb, std::vector<std::string>), 0, 0, 0, 0, true}

#define PREF_ENUM(cat, key, tag, names, acc, memb) \
	{cat, key, tag, PrefType::Enum, PrefEnc::Value, false, acc, 0u, names, nullptr, PREF_MEMBER(memb, std::string), 0}

// Capability-gated, and null while the capability is false.
#define PREF_ENUM_GATED_NULL(cat, key, tag, names, acc, memb, gate) \
	{cat, key, tag, PrefType::Enum, PrefEnc::Value, false, acc, 0u, names, gate, PREF_MEMBER(memb, std::string), 0, 0, 0, 0, true}

#define PREF_MD4(cat, key, tag, acc, memb) \
	{cat, key, tag, PrefType::Md4Hex, PrefEnc::Value, false, acc, 0u, nullptr, nullptr, PREF_MEMBER(memb, std::string), 0}

// Write-only rows have no backing member: nothing is ever read back for them.
#define PREF_PASSWD_PLAIN(cat, key, tag) \
	{cat, key, tag, PrefType::String, PrefEnc::Value, false, PrefAccess::WriteOnly, 0u, nullptr, nullptr, nullptr, 0}

#define PREF_PASSWD_HASHED(cat, key, tag) \
	{cat, key, tag, PrefType::Md4Hex, PrefEnc::Value, false, PrefAccess::WriteOnly, 0u, nullptr, nullptr, nullptr, 0}

// Rejected rows carry no usable tag; they exist so the PATCH walker can answer
// with a pointer to the endpoint that does own the field.
#define PREF_REJECT(cat, key) \
	{cat, key, 0, PrefType::String, PrefEnc::Value, false, PrefAccess::Rejected, 0u, nullptr, nullptr, nullptr, 0}

// Retired rows carry no tag either: they read as the snapshot default and PATCH ignores them.
#define PREF_RETIRED(cat, key, type, cpp_type, memb) \
	{cat, key, 0, type, PrefEnc::Value, false, PrefAccess::Retired, 0u, nullptr, nullptr, PREF_MEMBER(memb, cpp_type), 0}

#define PREF_RETIRED_WRITEONLY(cat, key) \
	{cat, key, 0, PrefType::String, PrefEnc::Value, false, PrefAccess::Retired, 0u, nullptr, nullptr, nullptr, 0}

const PrefField kSchema[] = {
	// [general]
	// Value, not Presence: the core emits EC_TAG_GENERAL_CHECK_NEW_VERSION unconditionally as a
	// value tag, so presence-decoding it pinned the answer to true and a read-modify-write of any
	// other preference re-enabled it.
	PREF_BOOL("general", "version_check_enabled", EC_TAG_GENERAL_CHECK_NEW_VERSION, PrefEnc::Value, false, PrefAccess::ReadWrite, version_check_enabled),
	PREF_STR("general", "daemon_host_name", EC_TAG_USER_HOST, PrefAccess::ReadOnly, daemon_host_name),
	PREF_STR("general", "nickname", EC_TAG_USER_NICK, PrefAccess::ReadWrite, nickname),
	PREF_MD4("general", "user_hash", EC_TAG_USER_HASH, PrefAccess::ReadOnly, user_hash),

	// [connection]
	PREF_BOOL("connection", "autoconnect", EC_TAG_CONN_AUTOCONNECT, PrefEnc::Presence, false, PrefAccess::ReadWrite, autoconnect),
	PREF_STR("connection", "bind_address", EC_TAG_CONN_BIND_ADDRESS, PrefAccess::ReadWrite, bind_address),
	PREF_STR("connection", "bind_interface", EC_TAG_CONN_BIND_INTERFACE, PrefAccess::ReadWrite, bind_interface),
	// The GUI spin control floor; the setter stores any value as is.
	PREF_U32_DOMAIN("connection", "download_capacity_kibibytes_per_second", EC_TAG_CONN_DL_CAP, 3u, 1000000u, 0u, PrefAccess::ReadWrite, download_capacity_kibibytes_per_second),
	PREF_BOOL("connection", "extended_udp_port_enabled", EC_TAG_CONN_UDP_DISABLE, PrefEnc::Presence, true, PrefAccess::ReadWrite, extended_udp_port_enabled),
	PREF_U32("connection", "max_connection_count", EC_TAG_CONN_MAX_CONN, 65535u, PrefAccess::ReadWrite, max_connection_count),
	PREF_U32("connection", "max_download_kibibytes_per_second", EC_TAG_CONN_MAX_DL, 1000000000u, PrefAccess::ReadWrite, max_download_kibibytes_per_second),
	PREF_U32("connection", "max_sources_per_file_count", EC_TAG_CONN_MAX_FILE_SOURCES, 65535u, PrefAccess::ReadWrite, max_sources_per_file_count),
	PREF_U32("connection", "max_upload_kibibytes_per_second", EC_TAG_CONN_MAX_UL, 1000000000u, PrefAccess::ReadWrite, max_upload_kibibytes_per_second),
	PREF_BOOL("connection", "ed2k_enabled", EC_TAG_NETWORK_ED2K, PrefEnc::Presence, false, PrefAccess::ReadWrite, ed2k_enabled),
	PREF_BOOL("connection", "kad_enabled", EC_TAG_NETWORK_KADEMLIA, PrefEnc::Presence, false, PrefAccess::ReadWrite, kad_enabled),
	PREF_BOOL("connection", "proxy_auth_enabled", EC_TAG_PROXY_AUTH, PrefEnc::Value, false, PrefAccess::ReadWrite, proxy_auth_enabled),
	PREF_BOOL("connection", "proxy_enabled", EC_TAG_PROXY_ENABLE, PrefEnc::Value, false, PrefAccess::ReadWrite, proxy_enabled),
	PREF_STR("connection", "proxy_host", EC_TAG_PROXY_HOST, PrefAccess::ReadWrite, proxy_host),
	PREF_U16("connection", "proxy_port", EC_TAG_PROXY_PORT, 65535u, PrefAccess::ReadWrite, proxy_port),
	PREF_ENUM("connection", "proxy_type", EC_TAG_PROXY_TYPE, kProxyTypes, PrefAccess::ReadWrite, proxy_type),
	PREF_STR("connection", "proxy_user", EC_TAG_PROXY_USER, PrefAccess::AdminRead, proxy_user),
	PREF_BOOL("connection", "reconnect_on_connection_loss", EC_TAG_CONN_RECONNECT, PrefEnc::Presence, false, PrefAccess::ReadWrite, reconnect_on_connection_loss),
	PREF_BOOL("connection", "extra_upload_slots_enabled", EC_TAG_CONN_EXTRA_UPLOAD_SLOTS, PrefEnc::Presence, false, PrefAccess::ReadWrite, extra_upload_slots_enabled),
	// 65532, not 65535: SetPort() substitutes DEFAULT_TCP_PORT when val + 3 exceeds 65535, the
	// server UDP socket being TCP+3. A 65534 here was a 200 that left the daemon on 4662.
	PREF_U16_DOMAIN("connection", "tcp_port", EC_TAG_CONN_TCP_PORT, 1u, 65532u, PrefAccess::ReadWrite, tcp_port),
	PREF_U16("connection", "udp_port", EC_TAG_CONN_UDP_PORT, 65535u, PrefAccess::ReadWrite, udp_port),
	PREF_U32_DOMAIN("connection", "upload_capacity_kibibytes_per_second", EC_TAG_CONN_UL_CAP, 3u, 1000000u, 0u, PrefAccess::ReadWrite, upload_capacity_kibibytes_per_second),
	// Floor of 1: SetSlotAllocation clamps anything lower up to 1, so
	// without the bound a 0 answered 200 and read back as 1.
	PREF_U32_DOMAIN("connection", "upload_slot_min_kibibytes_per_second", EC_TAG_CONN_SLOT_ALLOCATION, 1u, 65535u, 0u, PrefAccess::ReadWrite, upload_slot_min_kibibytes_per_second),
	PREF_BOOL_INGROUP("connection", "upnp_supported", EC_TAG_GENERAL_UPNP_AVAILABLE, PrefEnc::Value, PrefAccess::ReadOnly, upnp_supported, EC_TAG_PREFS_GENERAL),
	PREF_BOOL("connection", "upnp_enabled", EC_TAG_CONN_UPNP_ENABLED, PrefEnc::Value, false, PrefAccess::ReadWrite, upnp_enabled),
	PREF_U16("connection", "upnp_control_point_port", EC_TAG_CONN_UPNP_TCP_PORT, 65535u, PrefAccess::ReadWrite, upnp_control_point_port),
	// Presence of the mode tag, the one a write sends.
	PREF_BOOL("connection", "ipv6_supported", EC_TAG_CONN_ADVERTISE_IPV6_MODE, PrefEnc::Presence, false, PrefAccess::ReadOnly, ipv6_supported),
	PREF_ENUM_GATED_NULL("connection", "ip_versions", EC_TAG_CONN_ADDRESS_FAMILIES, kIpVersions, PrefAccess::ReadWrite, ip_versions, "ipv6_supported"),
	PREF_ENUM_GATED_NULL("connection", "ipv6_advertising", EC_TAG_CONN_ADVERTISE_IPV6_MODE, kIPv6Advertising, PrefAccess::ReadWrite, ipv6_advertising, "ipv6_supported"),
	// Presence of the transport tag, which only a NAT-T daemon sends.
	PREF_BOOL("connection", "natt_supported", EC_TAG_CONN_NATT_PREFERRED_TRANSPORT, PrefEnc::Presence, false, PrefAccess::ReadOnly, natt_supported),
	PREF_BOOL_INGROUP("connection", "natt_utp_supported", EC_TAG_GENERAL_NATT_UTP_AVAILABLE, PrefEnc::Value, PrefAccess::ReadOnly, natt_utp_supported, EC_TAG_PREFS_GENERAL),
	PREF_BOOL_INGROUP("connection", "natt_quic_supported", EC_TAG_GENERAL_NATT_QUIC_AVAILABLE, PrefEnc::Value, PrefAccess::ReadOnly, natt_quic_supported, EC_TAG_PREFS_GENERAL),
	PREF_ENUM_GATED_NULL("connection", "natt_preferred_transport", EC_TAG_CONN_NATT_PREFERRED_TRANSPORT, kNatTTransports, PrefAccess::ReadWrite, natt_preferred_transport, "natt_supported"),
	PREF_PASSWD_PLAIN("connection", "proxy_password", EC_TAG_PROXY_PASSWORD),

	// [directories]
	PREF_BOOL("directories", "rescan_on_startup", EC_TAG_DIRECTORIES_AUTO_RESCAN, PrefEnc::Presence, false, PrefAccess::ReadWrite, directories.rescan_on_startup),
	PREF_STR("directories", "exclude_patterns", EC_TAG_DIRECTORIES_EXCLUDE_PATTERNS, PrefAccess::ReadWrite, directories.exclude_patterns),
	PREF_BOOL("directories", "exclude_patterns_use_regex", EC_TAG_DIRECTORIES_EXCLUDE_REGEX, PrefEnc::Value, false, PrefAccess::ReadWrite, directories.exclude_patterns_use_regex),
	PREF_BOOL("directories", "follow_symlinks", EC_TAG_DIRECTORIES_FOLLOW_SYMLINKS, PrefEnc::Presence, false, PrefAccess::DaemonLocal, directories.follow_symlinks),
	PREF_STR("directories", "incoming_path", EC_TAG_DIRECTORIES_INCOMING, PrefAccess::ReadWrite, directories.incoming_path),
	// Read-only: the daemon's allowed roots for remote folder changes (incoming / temp / shared /
	// category). Daemon-local config, reported for display; ignored if sent on PATCH.
	PREF_STRARR("directories", "allowed_remote_roots", EC_TAG_DIRECTORIES_ALLOWED_ROOTS, PrefAccess::ReadOnly, directories.allowed_remote_roots),
	PREF_BOOL("directories", "share_hidden", EC_TAG_DIRECTORIES_SHARE_HIDDEN, PrefEnc::Presence, false, PrefAccess::ReadWrite, directories.share_hidden),
	PREF_STRARR("directories", "shared_paths", EC_TAG_DIRECTORIES_SHARED, PrefAccess::ReadWrite, directories.shared_paths),
	PREF_STR("directories", "temp_path", EC_TAG_DIRECTORIES_TEMP, PrefAccess::ReadWrite, directories.temp_path),

	// [files]
	PREF_BOOL("files", "add_new_downloads_paused", EC_TAG_FILES_NEW_PAUSED, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.add_new_downloads_paused),
	PREF_BOOL("files", "trust_unverified_aich_hashes", EC_TAG_FILES_AICH_TRUST, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.trust_unverified_aich_hashes),
	PREF_BOOL("files", "create_sparse_files", EC_TAG_FILES_CREATE_NORMAL, PrefEnc::Presence, true, PrefAccess::ReadWrite, files.create_sparse_files),
	PREF_BOOL("files", "endgame_mode_enabled", EC_TAG_FILES_ENDGAME, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.endgame_mode_enabled),
	PREF_STR("files", "ffprobe_path", EC_TAG_FILES_MEDIA_FFPROBE_PATH, PrefAccess::DaemonLocal, files.ffprobe_path),
	PREF_BOOL("files", "ich_enabled", EC_TAG_FILES_ICH_ENABLED, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.ich_enabled),
	PREF_BOOL("files", "media_metadata_enabled", EC_TAG_FILES_MEDIA_METADATA_ENABLED, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.media_metadata_enabled),
	PREF_BOOL("files", "media_metadata_available", EC_TAG_FILES_MEDIA_METADATA_AVAILABLE, PrefEnc::Value, false, PrefAccess::ReadOnly, files.media_metadata_available),
	PREF_U32("files", "shared_file_reverify_days", EC_TAG_FILES_SHARED_REVERIFY_DAYS, 3650, PrefAccess::ReadWrite, files.shared_file_reverify_days),
	PREF_U32("files", "min_free_space_mebibytes", EC_TAG_FILES_MIN_FREE_SPACE, 0xFFFFFFFFu, PrefAccess::ReadWrite, files.min_free_space_mebibytes),
	PREF_BOOL_GATED("files", "mmap_enabled", EC_TAG_FILES_MMAP_ENABLED, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.mmap_enabled, "mmap_supported"),
	PREF_BOOL("files", "mmap_supported", EC_TAG_FILES_MMAP_SUPPORTED, PrefEnc::Presence, false, PrefAccess::ReadOnly, files.mmap_supported),
	PREF_BOOL("files", "new_downloads_auto_priority_enabled", EC_TAG_FILES_NEW_AUTO_DL_PRIO, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.new_downloads_auto_priority_enabled),
	PREF_BOOL("files", "new_shared_files_auto_priority_enabled", EC_TAG_FILES_NEW_AUTO_UL_PRIO, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.new_shared_files_auto_priority_enabled),
	PREF_BOOL("files", "preallocate_full_file_size", EC_TAG_FILES_ALLOC_FULL_SIZE, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.preallocate_full_file_size),
	PREF_BOOL("files", "prioritize_first_last_chunks", EC_TAG_FILES_PREVIEW_PRIO, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.prioritize_first_last_chunks),
	PREF_BOOL("files", "save_sources_for_rare_files", EC_TAG_FILES_SAVE_SOURCES, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.save_sources_for_rare_files),
	PREF_BOOL("files", "on_finished_start_next_alphabetically", EC_TAG_FILES_START_NEXT_ALPHA, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.on_finished_start_next_alphabetically),
	PREF_BOOL("files", "on_finished_start_next_paused", EC_TAG_FILES_START_NEXT_PAUSED, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.on_finished_start_next_paused),
	PREF_BOOL("files", "on_finished_start_next_in_same_category", EC_TAG_FILES_RESUME_SAME_CAT, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.on_finished_start_next_in_same_category),
	PREF_BOOL("files", "stop_on_low_disk_space", EC_TAG_FILES_CHECK_FREE_SPACE, PrefEnc::Presence, false, PrefAccess::ReadWrite, files.stop_on_low_disk_space),

	// [servers]
	PREF_BOOL("servers", "update_list_at_startup", EC_TAG_SERVERS_AUTO_UPDATE, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.update_list_at_startup),
	PREF_BOOL("servers", "autoconnect_static_servers_only", EC_TAG_SERVERS_AUTOCONN_STATIC_ONLY, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.autoconnect_static_servers_only),
	PREF_U32("servers", "dead_server_retry_count", EC_TAG_SERVERS_DEAD_SERVER_RETRIES, 65535u, PrefAccess::ReadWrite, servers.dead_server_retry_count),
	PREF_BOOL("servers", "manual_servers_high_priority", EC_TAG_SERVERS_MANUAL_HIGH_PRIO, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.manual_servers_high_priority),
	PREF_BOOL("servers", "accelerated_publication_enabled", EC_TAG_SERVERS_ED2K_ACCELERATED_PUBLICATION, PrefEnc::Value, false, PrefAccess::ReadWrite, servers.accelerated_publication_enabled),
	PREF_BOOL("servers", "remove_dead_servers", EC_TAG_SERVERS_REMOVE_DEAD, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.remove_dead_servers),
	PREF_BOOL("servers", "safe_server_connect_enabled", EC_TAG_SERVERS_SAFE_SERVER_CONNECT, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.safe_server_connect_enabled),
	PREF_BOOL("servers", "smart_lowid_check_enabled", EC_TAG_SERVERS_SMART_ID_CHECK, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.smart_lowid_check_enabled),
	PREF_BOOL("servers", "update_list_from_client", EC_TAG_SERVERS_ADD_FROM_CLIENT, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.update_list_from_client),
	PREF_BOOL("servers", "update_list_from_server", EC_TAG_SERVERS_ADD_FROM_SERVER, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.update_list_from_server),
	PREF_STR("servers", "update_url", EC_TAG_SERVERS_UPDATE_URL, PrefAccess::AdminRead, servers.update_url),
	PREF_STRARR("servers", "update_urls", EC_TAG_SERVERS_URL_LIST, PrefAccess::AdminRead, servers.update_urls),
	PREF_BOOL("servers", "server_priority_system_enabled", EC_TAG_SERVERS_USE_SCORE_SYSTEM, PrefEnc::Presence, false, PrefAccess::ReadWrite, servers.server_priority_system_enabled),

	// [security]
	PREF_BOOL("security", "ipfilter_auto_update_enabled", EC_TAG_IPFILTER_AUTO_UPDATE, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.ipfilter_auto_update_enabled),
	PREF_U32("security", "ipfilter_min_access_level", EC_TAG_IPFILTER_LEVEL, 255u, PrefAccess::ReadWrite, security.ipfilter_min_access_level),
	PREF_BOOL("security", "ipfilter_clients_enabled", EC_TAG_IPFILTER_CLIENTS, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.ipfilter_clients_enabled),
	PREF_BOOL("security", "ipfilter_include_lan_ips", EC_TAG_IPFILTER_FILTER_LAN, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.ipfilter_include_lan_ips),
	PREF_BOOL("security", "ipfilter_servers_enabled", EC_TAG_IPFILTER_SERVERS, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.ipfilter_servers_enabled),
	PREF_STR("security", "ipfilter_update_url", EC_TAG_IPFILTER_UPDATE_URL, PrefAccess::AdminRead, security.ipfilter_update_url),
	PREF_BOOL("security", "protocol_obfuscation_enabled", EC_TAG_SECURITY_OBFUSCATION_SUPPORTED, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.protocol_obfuscation_enabled),
	PREF_BOOL("security", "obfuscation_requested", EC_TAG_SECURITY_OBFUSCATION_REQUESTED, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.obfuscation_requested),
	PREF_BOOL("security", "obfuscation_required", EC_TAG_SECURITY_OBFUSCATION_REQUIRED, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.obfuscation_required),
	PREF_BOOL("security", "reject_spoofed_source_ips", EC_TAG_IPFILTER_PARANOID, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.reject_spoofed_source_ips),
	PREF_BOOL("security", "kad_node_protection_enabled", EC_TAG_SECURITY_KAD_NODE_PROTECTION, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.kad_node_protection_enabled),
	PREF_ENUM("security", "shared_files_visibility", EC_TAG_SECURITY_CAN_SEE_SHARES, kSharedFilesVisibility, PrefAccess::ReadWrite, security.shared_files_visibility),
	PREF_BOOL("security", "secure_identification_enabled", EC_TAG_SECURITY_USE_SECIDENT, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.secure_identification_enabled),
	PREF_BOOL("security", "system_ipfilter_enabled", EC_TAG_IPFILTER_SYSTEM, PrefEnc::Presence, false, PrefAccess::ReadWrite, security.system_ipfilter_enabled),

	// [message_filter]
	PREF_BOOL("message_filter", "advanced_spam_filter_supported", EC_TAG_MSGFILTER_ADVANCED, PrefEnc::Presence, false, PrefAccess::ReadOnly, message_filter.advanced_spam_filter_supported),
	PREF_BOOL_GATED("message_filter", "advanced_spam_filter", EC_TAG_MSGFILTER_ADVANCED, PrefEnc::Value, false, PrefAccess::ReadWrite, message_filter.advanced_spam_filter, "advanced_spam_filter_supported"),
	PREF_BOOL_GATED("message_filter", "use_captchas", EC_TAG_MSGFILTER_CAPTCHA, PrefEnc::Value, false, PrefAccess::ReadWrite, message_filter.use_captchas, "advanced_spam_filter_supported"),
	PREF_BOOL("message_filter", "accept_from_friends_only", EC_TAG_MSGFILTER_FRIENDS, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.accept_from_friends_only),
	PREF_BOOL("message_filter", "accept_from_known_clients_only", EC_TAG_MSGFILTER_SECURE, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.accept_from_known_clients_only),
	PREF_BOOL("message_filter", "filter_by_keyword", EC_TAG_MSGFILTER_BY_KEYWORD, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.filter_by_keyword),
	PREF_STR("message_filter", "comment_keywords", EC_TAG_MSGFILTER_COMMENT_KEYWORDS, PrefAccess::ReadWrite, message_filter.comment_keywords),
	PREF_BOOL("message_filter", "enabled", EC_TAG_MSGFILTER_ENABLED, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.enabled),
	PREF_BOOL("message_filter", "filter_all_messages", EC_TAG_MSGFILTER_ALL, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.filter_all_messages),
	PREF_BOOL("message_filter", "filter_comments", EC_TAG_MSGFILTER_FILTER_COMMENTS, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.filter_comments),
	PREF_STR("message_filter", "keywords", EC_TAG_MSGFILTER_KEYWORDS, PrefAccess::ReadWrite, message_filter.keywords),
	PREF_BOOL("message_filter", "log_filtered_messages", EC_TAG_MSGFILTER_SHOW_IN_LOG, PrefEnc::Presence, false, PrefAccess::ReadWrite, message_filter.log_filtered_messages),

	// [remote_controls.webserver]
	// The core no longer has a web server. The rows stay because /api/v1/ is frozen; remove them
	// in /api/v2/.
	PREF_RETIRED("remote_controls.webserver", "enabled", PrefType::Bool, bool, remote_controls.webserver.enabled),
	PREF_RETIRED("remote_controls.webserver", "guest_enabled", PrefType::Bool, bool, remote_controls.webserver.guest_enabled),
	PREF_RETIRED("remote_controls.webserver", "port", PrefType::Uint32, std::uint32_t, remote_controls.webserver.port),
	PREF_RETIRED("remote_controls.webserver", "refresh_seconds", PrefType::Uint32, std::uint32_t, remote_controls.webserver.refresh_seconds),
	PREF_RETIRED("remote_controls.webserver", "template_name", PrefType::String, std::string, remote_controls.webserver.template_name),
	PREF_RETIRED("remote_controls.webserver", "gzip_enabled", PrefType::Bool, bool, remote_controls.webserver.gzip_enabled),
	PREF_RETIRED_WRITEONLY("remote_controls.webserver", "password"),
	PREF_RETIRED_WRITEONLY("remote_controls.webserver", "guest_password"),

	// [remote_controls.amuleapi]
	PREF_STR("remote_controls.amuleapi", "bind_address", EC_TAG_AMULEAPI_BIND, PrefAccess::ReadWrite, remote_controls.amuleapi.bind_address),
	PREF_BOOL("remote_controls.amuleapi", "enabled", EC_TAG_AMULEAPI_AUTORUN, PrefEnc::Presence, false, PrefAccess::ReadWrite, remote_controls.amuleapi.enabled),
	PREF_U32("remote_controls.amuleapi", "port", EC_TAG_AMULEAPI_PORT, 65535u, PrefAccess::ReadWrite, remote_controls.amuleapi.port),
	PREF_REJECT("remote_controls.amuleapi", "password"),
	PREF_REJECT("remote_controls.amuleapi", "guest_password"),
	PREF_REJECT("remote_controls.amuleapi", "guest_enabled"),
	// The EC listener's settings. Read-only: they take effect only on a restart, and the
	// password itself never leaves the daemon.
	PREF_BOOL("remote_controls.external_connections", "enabled", EC_TAG_EXTERNALCONN_ENABLED, PrefEnc::Value, false, PrefAccess::ReadOnly, remote_controls.external_connections.enabled),
	PREF_STR("remote_controls.external_connections", "bind_address", EC_TAG_EXTERNALCONN_ADDRESS, PrefAccess::ReadOnly, remote_controls.external_connections.bind_address),
	PREF_STR("remote_controls.external_connections", "bind_interface", EC_TAG_EXTERNALCONN_INTERFACE, PrefAccess::ReadOnly, remote_controls.external_connections.bind_interface),
	PREF_U32("remote_controls.external_connections", "port", EC_TAG_EXTERNALCONN_PORT, 65535u, PrefAccess::ReadOnly, remote_controls.external_connections.port),
	PREF_BOOL("remote_controls.external_connections", "upnp_enabled", EC_TAG_EXTERNALCONN_UPNP, PrefEnc::Value, false, PrefAccess::ReadOnly, remote_controls.external_connections.upnp_enabled),
	PREF_BOOL("remote_controls.external_connections", "encryption_required", EC_TAG_EXTERNALCONN_REQUIRE_ENCRYPTION, PrefEnc::Value, false, PrefAccess::ReadOnly, remote_controls.external_connections.encryption_required),
	PREF_BOOL("remote_controls.external_connections", "password_set", EC_TAG_EXTERNALCONN_PASSWD_SET, PrefEnc::Value, false, PrefAccess::ReadOnly, remote_controls.external_connections.password_set),

	// [online_signature]
	PREF_STR("online_signature", "directory", EC_TAG_ONLINESIG_DIRECTORY, PrefAccess::DaemonLocal, online_signature.directory),
	PREF_BOOL("online_signature", "enabled", EC_TAG_ONLINESIG_ENABLED, PrefEnc::Presence, false, PrefAccess::ReadWrite, online_signature.enabled),
	// 65535, not the uint32 ceiling: CPreferences::SetOSUpdate takes a uint16, so anything larger
	// wraps on the way in -- 86400 (daily) became 20864 and the PATCH still reported success.
	PREF_U32("online_signature", "update_frequency_seconds", EC_TAG_ONLINESIG_UPDATE, 65535u, PrefAccess::ReadWrite, online_signature.update_frequency_seconds),

	// [advanced] (EC group: CORETWEAKS)
	// s_iFileBufferSize is a uint8 holding val/15000, so the domain is 255 blocks of 15000 bytes
	// and nothing between them.
	PREF_U32_DOMAIN("advanced", "file_buffer_bytes", EC_TAG_CORETW_FILEBUFFER, 0u, 3825000u, 15000u, PrefAccess::ReadWrite, advanced.file_buffer_bytes),
	PREF_BOOL("advanced", "write_buffer_limit_supported", EC_TAG_CORETW_WRITE_BUFFER_LIMIT_MIB, PrefEnc::Presence, false, PrefAccess::ReadOnly, advanced.write_buffer_limit_supported),
	PREF_U32_DOMAIN_GATED_NULL("advanced", "write_buffer_limit_mebibytes", EC_TAG_CORETW_WRITE_BUFFER_LIMIT_MIB, WriteBufferLimits::minMiB, WriteBufferLimits::maxMiB, PrefAccess::ReadWrite, advanced.write_buffer_limit_mebibytes, "write_buffer_limit_supported"),
	// The core clamps these, so a value outside the range would be changed, not stored.
	PREF_U32_DOMAIN("advanced", "kad_max_concurrent_source_search_count", EC_TAG_CORETW_KAD_MAX_SEARCHES, KAD_MAX_SOURCE_SEARCHES.min, KAD_MAX_SOURCE_SEARCHES.max, 0u, PrefAccess::ReadWrite, advanced.kad_max_concurrent_source_search_count),
	PREF_BOOL("advanced", "kad_max_served_buddies_supported", EC_TAG_CORETW_KAD_MAX_SERVED_BUDDIES, PrefEnc::Presence, false, PrefAccess::ReadOnly, advanced.kad_max_served_buddies_supported),
	PREF_U32_DOMAIN_GATED_NULL("advanced", "kad_max_served_buddies", EC_TAG_CORETW_KAD_MAX_SERVED_BUDDIES, Kademlia::KAD_SERVED_BUDDIES.min, Kademlia::KAD_SERVED_BUDDIES.max, PrefAccess::ReadWrite, advanced.kad_max_served_buddies, "kad_max_served_buddies_supported"),
	PREF_U32_SCALED_DOMAIN("advanced", "kad_source_reask_minutes", EC_TAG_CORETW_KAD_REASK_MS, KAD_SOURCE_REASK_MINUTES.min, KAD_SOURCE_REASK_MINUTES.max, PrefAccess::ReadWrite, advanced.kad_source_reask_minutes, 60000u),
	// s_MaxConperFive is a uint16; 70000 wrapped to 4464.
	PREF_U32_DOMAIN("advanced", "max_new_connections_per_5_seconds", EC_TAG_CORETW_MAX_CONN_PER_FIVE, 0u, 65535u, 0u, PrefAccess::ReadWrite, advanced.max_new_connections_per_5_seconds),
	// s_iQueueSize is a uint8 holding val/100: 255 hundreds, nothing between.
	PREF_U32_DOMAIN("advanced", "max_upload_queue_client_count", EC_TAG_CORETW_UL_QUEUE, 0u, 25500u, 100u, PrefAccess::ReadWrite, advanced.max_upload_queue_client_count),
	PREF_U32_SCALED("advanced", "server_keepalive_timeout_minutes", EC_TAG_CORETW_SRV_KEEPALIVE_TIMEOUT, 71582u, PrefAccess::ReadWrite, advanced.server_keepalive_timeout_minutes, 60000u),
	PREF_U32_SCALED_DOMAIN("advanced", "source_reask_minutes", EC_TAG_CORETW_SOURCE_REASK_MS, SOURCE_REASK_MINUTES.min, SOURCE_REASK_MINUTES.max, PrefAccess::ReadWrite, advanced.source_reask_minutes, 60000u),
	// Deprecated: true when log_level is "debug". Kept for clients that predate log_level.
	PREF_BOOL("advanced", "verbose_logging", EC_TAG_CORETW_VERBOSE, PrefEnc::Presence, false, PrefAccess::ReadWrite, advanced.verbose_logging),
	PREF_BOOL("advanced", "log_level_supported", EC_TAG_CORETW_LOG_LEVEL, PrefEnc::Presence, false, PrefAccess::ReadOnly, advanced.log_level_supported),
	PREF_ENUM_GATED_NULL("advanced", "log_level", EC_TAG_CORETW_LOG_LEVEL, kLogLevels, PrefAccess::ReadWrite, advanced.log_level, "log_level_supported"),
	// The category list is always sent by a core that can apply these, so its presence is the capability.
	PREF_BOOL("advanced", "debug_categories_supported", EC_TAG_CORETW_DEBUG_CATEGORIES, PrefEnc::Presence, false, PrefAccess::ReadOnly, advanced.debug_categories_supported),
	PREF_BOOL_GATED("advanced", "verbose_logging_logfile_only", EC_TAG_CORETW_VERBOSE_LOGFILE, PrefEnc::Value, false, PrefAccess::ReadWrite, advanced.verbose_logging_logfile_only, "debug_categories_supported"),
	PREF_STRARR_GATED_NULL("advanced", "debug_categories", EC_TAG_CORETW_DEBUG_CATEGORIES, PrefAccess::ReadOnly, advanced.debug_categories, "debug_categories_supported"),
	PREF_STRARR_GATED_NULL("advanced", "debug_categories_enabled", EC_TAG_CORETW_DEBUG_CATEGORIES_ENABLED, PrefAccess::ReadWrite, advanced.debug_categories_enabled, "debug_categories_supported"),

	// [kad] (EC group: KADEMLIA)
	PREF_STR("kad", "update_url", EC_TAG_KADEMLIA_UPDATE_URL, PrefAccess::AdminRead, kad.update_url),
	// A 3.2+ core always sends PROTOCOL10 as a value tag, so its presence is the capability: a
	// pre-3.2 core neither sends nor applies the two options below.
	PREF_BOOL("kad", "protocol10_supported", EC_TAG_KADEMLIA_PROTOCOL10, PrefEnc::Presence, false, PrefAccess::ReadOnly, kad.protocol10_supported),
	PREF_BOOL_GATED("kad", "protocol10_enabled", EC_TAG_KADEMLIA_PROTOCOL10, PrefEnc::Value, false, PrefAccess::ReadWrite, kad.protocol10_enabled, "protocol10_supported"),
	PREF_BOOL_GATED("kad", "strict_aich_publishers", EC_TAG_KADEMLIA_STRICT_AICH_PUBLISHERS, PrefEnc::Value, false, PrefAccess::ReadWrite, kad.strict_aich_publishers, "protocol10_supported"),

	// [geoip] (EC group: IP2COUNTRY)
	PREF_BOOL("geoip", "auto_update_enabled", EC_TAG_IP2COUNTRY_AUTO_UPDATE, PrefEnc::Value, false, PrefAccess::ReadWrite, geoip.auto_update_enabled),
	PREF_STR("geoip", "custom_update_url", EC_TAG_IP2COUNTRY_CUSTOM_URL, PrefAccess::AdminRead, geoip.custom_update_url),
	PREF_BOOL("geoip", "db_loaded", EC_TAG_IP2COUNTRY_DB_LOADED, PrefEnc::Value, false, PrefAccess::ReadOnly, geoip.db_loaded),
	PREF_STR("geoip", "db_path", EC_TAG_IP2COUNTRY_DB_PATH, PrefAccess::ReadOnly, geoip.db_path),
	PREF_BOOL("geoip", "download_in_progress", EC_TAG_IP2COUNTRY_DOWNLOADING, PrefEnc::Value, false, PrefAccess::ReadOnly, geoip.download_in_progress),
	PREF_BOOL("geoip", "enabled", EC_TAG_IP2COUNTRY_ENABLED, PrefEnc::Value, false, PrefAccess::ReadWrite, geoip.enabled),
	PREF_STR("geoip", "last_update_status", EC_TAG_IP2COUNTRY_LAST_RESULT, PrefAccess::ReadOnly, geoip.last_update_status),
	PREF_STR("geoip", "loaded_source", EC_TAG_IP2COUNTRY_LOADED_SOURCE, PrefAccess::ReadOnly, geoip.loaded_source),
	PREF_STR("geoip", "maxmind_license", EC_TAG_IP2COUNTRY_MAXMIND_LICENSE, PrefAccess::AdminRead, geoip.maxmind_license),
	PREF_ENUM("geoip", "source", EC_TAG_IP2COUNTRY_SOURCE, kIp2CountrySources, PrefAccess::ReadWrite, geoip.source),
	PREF_BOOL("geoip", "supported", EC_TAG_IP2COUNTRY_SUPPORTED, PrefEnc::Value, false, PrefAccess::ReadOnly, geoip.supported),
	// `update_now` is POST /geoip/update, an action, not a setting. The row stays Rejected
	// so a client sending it here is told where it went.
	PREF_REJECT("geoip", "update_now"),
};

const PrefCategory kCategories[] = {
	{"general", EC_TAG_PREFS_GENERAL, 0},
	{"connection", EC_TAG_PREFS_CONNECTIONS, 0},
	{"directories", EC_TAG_PREFS_DIRECTORIES, 0},
	{"files", EC_TAG_PREFS_FILES, 0},
	{"servers", EC_TAG_PREFS_SERVERS, 0},
	{"security", EC_TAG_PREFS_SECURITY, 0},
	{"message_filter", EC_TAG_PREFS_MESSAGEFILTER, 0},
	// All nested remote-control sub-objects pack into the one EC group.
	{"remote_controls.webserver", EC_TAG_PREFS_REMOTECTRL, 0},
	{"remote_controls.amuleapi", EC_TAG_PREFS_REMOTECTRL, 0},
	{"remote_controls.external_connections", EC_TAG_PREFS_REMOTECTRL, EC_TAG_EXTERNALCONN_PORT},
	{"online_signature", EC_TAG_PREFS_ONLINESIG, 0},
	// `advanced`, not `core_tweaks`: there is no such amule.conf section, "core"
	// means nothing to an API consumer, and the desktop tab is called Advanced.
	{"advanced", EC_TAG_PREFS_CORETWEAKS, 0},
	// Everything else in the API says kad.
	{"kad", EC_TAG_PREFS_KADEMLIA, 0},
	// The rest of the API says GeoIP (country_code, /flags/{code}.png).
	{"geoip", EC_TAG_PREFS_IP2COUNTRY},
};

// clang-format on

} // namespace

const PrefField *PrefSchema()
{
	return kSchema;
}

std::size_t PrefSchemaSize()
{
	return sizeof(kSchema) / sizeof(kSchema[0]);
}

const PrefCategory *PrefCategories()
{
	return kCategories;
}

std::size_t PrefCategoryCount()
{
	return sizeof(kCategories) / sizeof(kCategories[0]);
}

ec_tagname_t PrefGroupTagFor(const char *category)
{
	for (std::size_t i = 0; i < PrefCategoryCount(); ++i) {
		if (std::strcmp(kCategories[i].name, category) == 0)
			return kCategories[i].group_tag;
	}
	return 0;
}

bool PrefGateOpen(const PrefField &f, const PreferencesSnapshot &p)
{
	if (!f.gated_by)
		return true;
	for (const PrefField &cap : kSchema) {
		if (std::strcmp(cap.category, f.category) == 0 && std::strcmp(cap.key, f.gated_by) == 0)
			return *static_cast<bool *>(cap.member(const_cast<PreferencesSnapshot &>(p)));
	}
	return true;
}

} // namespace webapi
