// Preferences view, aligned with the desktop amuleGUI PrefsUnifiedDlg: same
// page order and grouping, horizontal category tabs on top. Reads /preferences
// into one shared form state (edits survive tab switches), PATCHes the editable
// subset back with a single Apply. Admin-only edit; guest sees a read-only form.
//
// A tab is a UI grouping; the API groups preferences into categories. Most tabs
// map to one category (tab.cat), but some don't: Proxy draws the proxy_* fields
// out of the "connection" category into its own tab (like the desktop Proxy
// page), and Advanced pulls files.mmap_enabled in next to the core tweaks. So
// every field's real API category is `f.cat || tab.cat`, and that is what keys
// the form state and the PATCH body. A category may itself be a dotted path
// into a nested payload object ("remote_controls.amuleapi"); the form state
// stays flat and only the GET read / PATCH build walk the path. A group's
// `after` marker appends a panel that is not preferences at all (see
// AmuleApiCredentials).

import { api } from "../api.js";
import { html, useTabState, useState, useEffect } from "../dom.js";
import { Placeholder, toast, Tabs, confirmDialog } from "../components.js";
import { Icon } from "../icons.js";
import { SharedDirectories } from "./shared-dirs.js";
import { t, terr, getLang, setLang, LANGS, langName } from "../i18n.js";
import { getTheme, setTheme } from "../theme.js";
import { clearPrefs, GRAPH_RANGES, loadGraphInterval, saveGraphInterval } from "../store.js";

// Field types: text (default), int, bool, select, password, server_sources,
// checklist (a string array, one checkbox per name in the sibling `optionsKey`),
// radio (one of `options`; an option with its own `gatedBy` is disabled while that flag is false).
// Flags: readonly (shown disabled, never sent), hidden (loaded but never shown or
// sent: a bool capability flag that gates others, or data another field reads),
// gatedBy (disabled when values[k] === false; skipped on
// save only when k is a hidden capability flag), gatedByAny (the same, but only
// when every listed k is false), gatedByFilled (disabled while the text field k
// is not empty), warnWhen(values) / warnKey (a warning shown under the field
// while warnWhen returns true),
// password (write-only, only sent when non-empty), adminOnly (a credential the
// API does not return to guests, so a guest is not shown the row), scale (int shown/edited
// in value/scale units, e.g.
// ms stored but minutes shown), cat (override the tab's API category),
// action (an endpoint the field POSTs to, see runAction — the endpoint
// persists whatever it is given itself, so no Apply needed). On a text field
// `action.body` names the JSON field the typed value is sent as, and the row
// grows a trailing icon button; a `button` field is the same action with no
// value to send, rendered as a standalone button and never part of the PATCH.
// changedOnly: sent only when it differs from the daemon's last known value, so
// an Apply cannot undo another client's change.
// confirmKey (bool): a dictionary key whose message the user confirms before the
// checkbox is checked; Cancel leaves it unchecked.
// A tab, group or field `hideWhen(values)` omits it entirely when it returns true; a hidden
// field is not sent either. A field's `disableWhen(values)` disables it the same way.
// SLOT_SCALING_MIN_UPLOAD in src/include/common/Constants.h: below this upload limit
// (KiB/s) extra upload slots do nothing.
const SLOT_SCALING_MIN_UPLOAD = 10;
const extraSlotsUsable = (v) =>
  (v["connection.max_upload_kibibytes_per_second"] || 0) >= SLOT_SCALING_MIN_UPLOAD;

const PROXY_TYPES = [
  { value: "socks5", labelKey: "prefs_opt_proxy_socks5" },
  { value: "socks4", labelKey: "prefs_opt_proxy_socks4" },
  { value: "http", labelKey: "prefs_opt_proxy_http" },
  { value: "socks4a", labelKey: "prefs_opt_proxy_socks4a" },
];

// security.shared_files_visibility is a 3-state enum string, not a bool.
const SEE_SHARES = [
  { value: "everybody", labelKey: "prefs_opt_see_shares_everybody" },
  { value: "friends", labelKey: "prefs_opt_see_shares_friends" },
  { value: "nobody", labelKey: "prefs_opt_see_shares_nobody" },
];
const IP_VERSIONS = [
  { value: "ipv4_only", labelKey: "prefs_opt_ip_versions_ipv4_only" },
  { value: "ipv4_and_ipv6", labelKey: "prefs_opt_ip_versions_ipv4_and_ipv6" },
];
const IPV6_ADVERTISING = [
  { value: "when_verified", labelKey: "prefs_opt_ipv6_advertising_when_verified" },
  { value: "always", labelKey: "prefs_opt_ipv6_advertising_always" },
  { value: "never", labelKey: "prefs_opt_ipv6_advertising_never" },
];
// advanced.log_level, in the daemon's order.
const LOG_LEVELS = [
  { value: "debug", labelKey: "prefs_opt_log_level_debug" },
  { value: "info", labelKey: "prefs_opt_log_level_info" },
  { value: "warn", labelKey: "prefs_opt_log_level_warn" },
  { value: "error", labelKey: "prefs_opt_log_level_error" },
];
// Transport names read the same in every language.
const NATT_TRANSPORTS = [
  { value: "quic", label: "QUIC", gatedBy: "natt_quic_supported" },
  { value: "utp", label: "uTP", gatedBy: "natt_utp_supported" },
];
const GEOIP_SOURCES = [
  { value: "dbip", labelKey: "prefs_opt_source_dbip" },
  { value: "maxmind", labelKey: "prefs_opt_source_maxmind" },
  { value: "custom", labelKey: "prefs_opt_source_custom" },
];

// WebUI is client-only (browser localStorage, not the /preferences API); the
// rest follow the desktop pages[] order (skipping pages the API does not expose:
// Interface, Statistics, Events). Empty groups keep the generic
// read/collect loops no-ops for WebUI; its body is rendered by WebUiSettings.
const TABS = [
  { id: "webui", labelKey: "prefs_webui", noteKey: "prefs_webui_warning", webui: true, groups: [] },
  { id: "general", labelKey: "prefs_general", cat: "general", groups: [
    { legendKey: "prefs_group_general", fields: [
      { key: "nickname", type: "text" },
      { key: "version_check_enabled", type: "bool" },
      { key: "daemon_host_name", type: "text", readonly: true },
      { key: "user_hash", type: "text", readonly: true },
    ] },
  ] },
  { id: "connection", labelKey: "prefs_connection", cat: "connection", groups: [
    { legendKey: "prefs_group_capacity", fields: [
      { key: "download_capacity_kibibytes_per_second", type: "int", min: 3, max: 1000000 },
      { key: "upload_capacity_kibibytes_per_second", type: "int", min: 3, max: 1000000 },
    ] },
    { legendKey: "prefs_group_bandwidth", fields: [
      { key: "max_download_kibibytes_per_second", type: "int", min: 0, max: 1000000 },
      { key: "max_upload_kibibytes_per_second", type: "int", min: 0, max: 1000000 },
      { key: "upload_slot_min_kibibytes_per_second", type: "int", min: 1, max: 65535 },
      { key: "extra_upload_slots_enabled", type: "bool",
        disableWhen: (v) => !extraSlotsUsable(v),
        warnKey: "prefs_extra_upload_slots_warning",
        warnWhen: (v) => !!v["connection.extra_upload_slots_enabled"] && extraSlotsUsable(v) },
    ] },
    { legendKey: "prefs_group_ports", fields: [
      // 65532, not 65535: the server UDP socket is TCP+3, and the core
      // substitutes the default port for anything higher.
      { key: "tcp_port", type: "int", min: 1, max: 65532 },
      // Not an API field: the desktop shows the server-request UDP port, which
      // the core derives as TCP+3. Computed, read-only, never sent.
      { key: "udp_server_port", type: "int", readonly: true,
        derived: (v, cat) => (parseInt(v[cat + ".tcp_port"], 10) || 0) + 3 },
      { key: "extended_udp_port_enabled", type: "bool" },
      { key: "udp_port", type: "int", min: 0, max: 65535, sub: true, gatedBy: "extended_udp_port_enabled" },
      // PCP comes with IPv6 support, so either capability can open ports.
      { key: "upnp_enabled", type: "bool", gatedByAny: ["upnp_supported", "ipv6_supported"] },
      { key: "upnp_control_point_port", type: "int", min: 0, max: 65535, sub: true, gatedBy: ["upnp_supported", "upnp_enabled"] },
      { key: "upnp_supported", type: "bool", hidden: true },
    ] },
    { legendKey: "prefs_group_binding", fields: [
      { key: "bind_address", type: "text", titleKey: "prefs_field_connection_bind_address_help" },
      { key: "bind_interface", type: "text" },
    ] },
    { legendKey: "prefs_group_conn_limits", fields: [
      { key: "max_sources_per_file_count", type: "int", min: 40, max: 5000 },
      { key: "max_connection_count", type: "int", min: 5, max: 7500 },
    ] },
    { legendKey: "prefs_group_networks", fields: [
      { key: "kad_enabled", type: "bool" },
      { key: "ed2k_enabled", type: "bool", labelKey: "prefs_ed2k_readonly" },
      { key: "autoconnect", type: "bool" },
      { key: "reconnect_on_connection_loss", type: "bool" },
    ] },
    // Hidden like the desktop's IPv6 box when the daemon does not report it.
    // A bind address keeps the daemon off IPv6, so the group is disabled and says why.
    { legendKey: "prefs_group_ipv6", noteKey: "prefs_ipv6_restart_hint",
      warnKey: "prefs_ipv6_bind_address_warning", warnWhen: (v) => !!v["connection.bind_address"],
      hideWhen: (v) => v["connection.ipv6_supported"] === false, fields: [
      { key: "ipv6_supported", type: "bool", hidden: true },
      { key: "ip_versions", type: "select", options: IP_VERSIONS, gatedBy: "ipv6_supported",
        gatedByFilled: "bind_address" },
      { key: "ipv6_advertising", type: "select", options: IPV6_ADVERTISING, gatedBy: "ipv6_supported",
        gatedByEq: { key: "ip_versions", value: "ipv4_and_ipv6" }, gatedByFilled: "bind_address" },
    ] },
    // Hidden like the desktop's NAT traversal box when the daemon has none.
    { legendKey: "prefs_group_natt", noteKey: "prefs_natt_hint",
      hideWhen: (v) => v["connection.natt_supported"] === false, fields: [
      { key: "natt_supported", type: "bool", hidden: true },
      { key: "natt_utp_supported", type: "bool", hidden: true },
      { key: "natt_quic_supported", type: "bool", hidden: true },
      { key: "natt_preferred_transport", type: "radio", options: NATT_TRANSPORTS, gatedBy: "natt_supported" },
    ] },
  ] },
  { id: "directories", labelKey: "prefs_directories", cat: "directories", groups: [
    { legendKey: "prefs_group_incoming", fields: [{ key: "incoming_path", type: "text" }] },
    { legendKey: "prefs_group_temp", fields: [{ key: "temp_path", type: "text" }] },
    // Share roots are edited through /share_directories, not PATCH /preferences
    // (which cannot carry the recursive flag each root needs): a fields-less group
    // whose panel the `after` hook renders.
    { legendKey: "prefs_group_shared", after: "shared_directories", fields: [] },
    // Read-only: the roots the daemon lets a remote client point a folder at. Daemon-local
    // config (allowed-remote-dirs.dat); empty means every remote folder change is refused.
    { legendKey: "prefs_group_remote_roots", noteKey: "prefs_allowed_roots_hint", fields: [
      { key: "allowed_remote_roots", type: "text", readonly: true,
        derived: (v, cat) => {
          const a = v[cat + ".allowed_remote_roots"];
          return Array.isArray(a) && a.length ? a.join(", ") : "";
        } },
    ] },
    { legendKey: "prefs_group_shared_options", fields: [
      { key: "share_hidden", type: "bool" },
      { key: "rescan_on_startup", type: "bool" },
      { key: "follow_symlinks", type: "bool", readonly: true, titleKey: "prefs_daemon_local_hint" },
      { key: "exclude_patterns", type: "text" },
      { key: "exclude_patterns_use_regex", type: "bool" },
    ] },
  ] },
  { id: "servers", labelKey: "prefs_servers", cat: "servers", groups: [
    { legendKey: "prefs_group_server_list", fields: [
      { key: "remove_dead_servers", type: "bool" },
      { key: "dead_server_retry_count", type: "int", min: 1, max: 10, sub: true, gatedBy: "remove_dead_servers" },
      { key: "update_list_at_startup", type: "bool" },
      { key: "update_list_from_server", type: "bool" },
      { key: "update_list_from_client", type: "bool" },
      { key: "update_urls", type: "server_sources", adminOnly: true,
        action: { path: "servers_update",
                  toastKey: "prefs_action_servers_update_toast" } },
    ] },
    { legendKey: "prefs_group_server_conn", fields: [
      { key: "server_priority_system_enabled", type: "bool" },
      { key: "smart_lowid_check_enabled", type: "bool" },
      { key: "safe_server_connect_enabled", type: "bool" },
      { key: "autoconnect_static_servers_only", type: "bool" },
      { key: "manual_servers_high_priority", type: "bool" },
      { key: "accelerated_publication_enabled", type: "bool", titleKey: "prefs_field_servers_accelerated_publication_enabled_help" },
    ] },
    { legendKey: "prefs_group_kad", fields: [
      { key: "update_url", type: "text", cat: "kad",
        action: { path: "kad/update", body: "url",
                  titleKey: "prefs_action_kad_update",
                  toastKey: "prefs_action_kad_update_toast" } },
    ] },
  ] },
  { id: "files", labelKey: "prefs_files", cat: "files", groups: [
    { legendKey: "prefs_group_downloads", fields: [
      { key: "add_new_downloads_paused", type: "bool" },
      { key: "new_downloads_auto_priority_enabled", type: "bool" },
      { key: "prioritize_first_last_chunks", type: "bool" },
      { key: "on_finished_start_next_paused", type: "bool" },
      { key: "on_finished_start_next_in_same_category", type: "bool", sub: true, gatedBy: "on_finished_start_next_paused" },
      { key: "on_finished_start_next_alphabetically", type: "bool", sub: true, gatedBy: "on_finished_start_next_paused" },
      { key: "endgame_mode_enabled", type: "bool" },
      { key: "preallocate_full_file_size", type: "bool" },
      { key: "create_sparse_files", type: "bool" },
      { key: "stop_on_low_disk_space", type: "bool" },
      { key: "min_free_space_mebibytes", type: "int", min: 1, max: 1000000, sub: true, gatedBy: "stop_on_low_disk_space" },
      { key: "save_sources_for_rare_files", type: "bool" },
    ] },
    { legendKey: "prefs_group_uploads", fields: [
      { key: "new_shared_files_auto_priority_enabled", type: "bool" },
      { key: "shared_file_reverify_days", type: "int", min: 0, max: 3650 },
    ] },
    { legendKey: "prefs_group_ich", fields: [
      { key: "ich_enabled", type: "bool" },
      { key: "trust_unverified_aich_hashes", type: "bool" },
    ] },
    // Without the capability the group is hidden and both fields are skipped on save.
    { legendKey: "prefs_group_kad_repair_hashes",
      hideWhen: (v) => v["kad.protocol10_supported"] === false, fields: [
      { key: "protocol10_supported", type: "bool", hidden: true, cat: "kad" },
      { key: "protocol10_enabled", type: "bool", cat: "kad", gatedBy: "protocol10_supported" },
      { key: "strict_aich_publishers", type: "bool", sub: true, cat: "kad", gatedBy: ["protocol10_supported", "protocol10_enabled"] },
    ] },
    { legendKey: "prefs_group_media", fields: [
      { key: "media_metadata_enabled", type: "bool", gatedBy: "media_metadata_available" },
      { key: "media_metadata_available", type: "bool", hidden: true },
    ] },
  ] },
  { id: "security", labelKey: "prefs_security", cat: "security", groups: [
    { legendKey: "prefs_group_privacy", fields: [
      { key: "secure_identification_enabled", type: "bool" },
      { key: "kad_node_protection_enabled", type: "bool" },
      { key: "shared_files_visibility", type: "select", int: true, options: SEE_SHARES },
    ] },
    { legendKey: "prefs_group_obfuscation", fields: [
      { key: "protocol_obfuscation_enabled", type: "bool" },
      // As in the desktop dialog, each box locks the other: the core ignores "required" while
      // outgoing obfuscation is off.
      { key: "obfuscation_requested", type: "bool", sub: true, gatedBy: "protocol_obfuscation_enabled",
        gatedByNot: "obfuscation_required" },
      { key: "obfuscation_required", type: "bool", sub: true,
        gatedBy: ["protocol_obfuscation_enabled", "obfuscation_requested"],
        confirmKey: "prefs_obfuscation_required_confirm" },
    ] },
    { legendKey: "prefs_group_ipfilter", fields: [
      { key: "ipfilter_clients_enabled", type: "bool" },
      { key: "ipfilter_servers_enabled", type: "bool" },
      { key: "ipfilter_reload", type: "button",
        action: { path: "ipfilter/reload",
                  titleKey: "prefs_action_ipfilter_reload",
                  toastKey: "prefs_action_ipfilter_reload_toast" } },
      { key: "ipfilter_update_url", type: "text",
        action: { path: "ipfilter/update", body: "url",
                  titleKey: "prefs_action_ipfilter_update",
                  toastKey: "prefs_action_ipfilter_update_toast" } },
      { key: "ipfilter_auto_update_enabled", type: "bool" },
      { key: "ipfilter_min_access_level", type: "int", min: 0, max: 255 },
      { key: "ipfilter_include_lan_ips", type: "bool" },
      { key: "reject_spoofed_source_ips", type: "bool" },
      { key: "system_ipfilter_enabled", type: "bool" },
    ] },
  ] },
  { id: "geoip", labelKey: "prefs_geoip", cat: "geoip",
    hideWhen: (v) => v["geoip.supported"] === false, groups: [
    { legendKey: "prefs_group_geoip_db", fields: [
      { key: "enabled", type: "bool", gatedBy: "supported" },
      { key: "supported", type: "bool", hidden: true },
      { key: "source", type: "select", options: GEOIP_SOURCES, sub: true, gatedBy: ["supported", "enabled"] },
      { key: "custom_update_url", type: "text", sub: 2, adminOnly: true, gatedBy: ["supported", "enabled"], gatedByEq: { key: "source", value: "custom" } },
      { key: "maxmind_license", type: "text", sub: 2, adminOnly: true, gatedBy: ["supported", "enabled"], gatedByEq: { key: "source", value: "maxmind" } },
      { key: "auto_update_enabled", type: "bool", sub: true, gatedBy: ["supported", "enabled"] },
    ] },
    { legendKey: "prefs_group_geoip_status", fields: [
      { key: "update_now", type: "button", gatedBy: ["supported", "enabled"],
        action: { path: "geoip/update",
                  titleKey: "prefs_action_geoip_update",
                  toastKey: "prefs_action_geoip_update_toast" } },
      { key: "download_in_progress", type: "bool", readonly: true },
      { key: "loaded_source", type: "text", readonly: true },
      { key: "db_path", type: "text", readonly: true },
      { key: "db_loaded", type: "bool", readonly: true },
      { key: "last_update_status", type: "text", readonly: true },
    ] },
  ] },
  { id: "proxy", labelKey: "prefs_proxy", cat: "connection", groups: [
    { legendKey: "prefs_group_proxy", fields: [
      { key: "proxy_enabled", type: "bool" },
      { key: "proxy_type", type: "select", int: true, options: PROXY_TYPES, sub: true, gatedBy: "proxy_enabled" },
      { key: "proxy_host", type: "text", sub: true, gatedBy: "proxy_enabled" },
      { key: "proxy_port", type: "int", min: 0, max: 65535, sub: true, gatedBy: "proxy_enabled" },
      { key: "proxy_auth_enabled", type: "bool", sub: true, gatedBy: "proxy_enabled" },
      { key: "proxy_user", type: "text", sub: 2, adminOnly: true, gatedBy: ["proxy_enabled", "proxy_auth_enabled"] },
      { key: "proxy_password", type: "password", sub: 2, gatedBy: ["proxy_enabled", "proxy_auth_enabled"] },
    ] },
  ] },
  { id: "message_filter", labelKey: "prefs_message_filter", cat: "message_filter", groups: [
    { legendKey: "prefs_group_messages", fields: [
      { key: "enabled", type: "bool" },
      { key: "filter_all_messages", type: "bool", sub: true, gatedBy: "enabled" },
      { key: "accept_from_friends_only", type: "bool", sub: true, gatedBy: "enabled", gatedByNot: "filter_all_messages" },
      { key: "accept_from_known_clients_only", type: "bool", sub: true, gatedBy: "enabled", gatedByNot: "filter_all_messages" },
      { key: "filter_by_keyword", type: "bool", sub: true, gatedBy: "enabled", gatedByNot: "filter_all_messages" },
      { key: "keywords", type: "text", sub: 2, gatedBy: ["enabled", "filter_by_keyword"], gatedByNot: "filter_all_messages" },
      { key: "advanced_spam_filter_supported", type: "bool", hidden: true },
      { key: "advanced_spam_filter", type: "bool", gatedBy: "advanced_spam_filter_supported" },
      { key: "use_captchas", type: "bool", titleKey: "prefs_field_message_filter_use_captchas_help", sub: true, gatedBy: ["advanced_spam_filter_supported", "advanced_spam_filter"] },
      { key: "log_filtered_messages", type: "bool" },
    ] },
    { legendKey: "prefs_group_comments", fields: [
      { key: "filter_comments", type: "bool" },
      { key: "comment_keywords", type: "text", sub: true, gatedBy: "filter_comments" },
    ] },
  ] },
  // The subsystems are nested categories in the payload
  // (remote_controls.external_connections / .amuleapi), so each field names
  // its own cat.
  { id: "remote_controls", labelKey: "prefs_remote_controls", cat: "remote_controls", groups: [
    // The EC listener: read-only, applied by the core only on restart. An older
    // daemon reports it all as null, so hide it rather than show it as "off".
    { legendKey: "prefs_group_external_connections",
      hideWhen: (v) => v["remote_controls.external_connections.port"] == null, fields: [
      { key: "enabled", type: "bool", readonly: true, cat: "remote_controls.external_connections" },
      { key: "bind_address", type: "text", readonly: true, sub: true, cat: "remote_controls.external_connections" },
      { key: "bind_interface", type: "text", readonly: true, sub: true, cat: "remote_controls.external_connections" },
      { key: "port", type: "int", readonly: true, sub: true, cat: "remote_controls.external_connections" },
      { key: "upnp_enabled", type: "bool", readonly: true, sub: true, cat: "remote_controls.external_connections" },
      { key: "password_set", type: "bool", readonly: true, sub: true, cat: "remote_controls.external_connections" },
      { key: "encryption_required", type: "bool", readonly: true, sub: true, cat: "remote_controls.external_connections" },
    ] },
    { legendKey: "prefs_group_amuleapi", after: "amuleapi_credentials", fields: [
      { key: "enabled", type: "bool", cat: "remote_controls.amuleapi" },
      { key: "port", type: "int", min: 0, max: 65535, sub: true, cat: "remote_controls.amuleapi", gatedBy: "enabled" },
      { key: "bind_address", type: "text", sub: true, cat: "remote_controls.amuleapi", gatedBy: "enabled" },
    ] },
  ] },
  { id: "online_signature", labelKey: "prefs_online_signature", cat: "online_signature", groups: [
    { legendKey: "prefs_group_onlinesig", fields: [
      { key: "enabled", type: "bool" },
      { key: "update_frequency_seconds", type: "int", min: 0, max: 600, sub: true, gatedBy: "enabled" },
      { key: "directory", type: "text", sub: true, gatedBy: "enabled",
        readonly: true, titleKey: "prefs_daemon_local_hint" },
    ] },
  ] },
  { id: "advanced", labelKey: "prefs_advanced", cat: "advanced", noteKey: "prefs_advanced_warning", groups: [
    { legendKey: "prefs_group_tweaks", fields: [
      { key: "max_new_connections_per_5_seconds", type: "int", min: 0, max: 65535 },
      { key: "kad_max_concurrent_source_search_count", type: "int", min: 5, max: 50 },
      { key: "kad_source_reask_minutes", type: "int", min: 30, max: 60 },
      { key: "kad_max_served_buddies_supported", type: "bool", hidden: true },
      { key: "kad_max_served_buddies", type: "int", min: 4, max: 16, titleKey: "prefs_field_advanced_kad_max_served_buddies_help", gatedBy: "kad_max_served_buddies_supported" },
      { key: "source_reask_minutes", type: "int", min: 15, max: 60 },
      { key: "write_buffer_limit_supported", type: "bool", hidden: true },
      { key: "write_buffer_limit_mebibytes", type: "int", min: 1, max: 1024, titleKey: "prefs_field_advanced_write_buffer_limit_mebibytes_help", gatedBy: "write_buffer_limit_supported" },
      { key: "file_buffer_bytes", type: "int", min: 0, max: 3825000, step: 15000 },
      { key: "mmap_enabled", type: "bool", cat: "files", gatedBy: "mmap_supported" },
      { key: "mmap_supported", type: "bool", cat: "files", hidden: true },
      { key: "max_upload_queue_client_count", type: "int", min: 0, max: 25500, step: 100 },
      // Stored in ms, shown in minutes like the desktop slider (0-30).
      { key: "server_keepalive_timeout_minutes", type: "int", min: 0, max: 30 },
    ] },
  ] },
  { id: "debugging", labelKey: "prefs_debugging", cat: "advanced", noteKey: "prefs_debugging_warning", groups: [
    { legendKey: "prefs_group_debug_logging", fields: [
      { key: "debug_categories_supported", type: "bool", hidden: true },
      { key: "log_level_supported", type: "bool", hidden: true },
      { key: "log_level", type: "select", options: LOG_LEVELS, changedOnly: true, gatedBy: "log_level_supported",
        hideWhen: (v) => v["advanced.log_level_supported"] === false },
      // An older daemon has only verbose on or off.
      { key: "verbose_logging", type: "bool", changedOnly: true,
        hideWhen: (v) => v["advanced.log_level_supported"] !== false },
      // Only debug lines can go to the logfile only, and they are written only at debug.
      { key: "verbose_logging_logfile_only", type: "bool", changedOnly: true, gatedBy: "debug_categories_supported",
        disableWhen: (v) => v["advanced.log_level_supported"] === false
          ? v["advanced.verbose_logging"] === false
          : v["advanced.log_level"] !== "debug" },
    ] },
    { legendKey: "prefs_group_debug_categories",
      hideWhen: (v) => v["advanced.debug_categories_supported"] === false, fields: [
      { key: "debug_categories", hidden: true },
      { key: "debug_categories_enabled", type: "checklist", optionsKey: "debug_categories", labelKey: "prefs_group_debug_categories", changedOnly: true, gatedBy: "debug_categories_supported" },
    ] },
  ] },
];

const catOf = (tab, f) => f.cat || tab.cat;
const asArr = (x) => (x == null ? [] : Array.isArray(x) ? x : [x]);
// The capability flags are the hidden bools. A field gated on one the daemon lacks
// is never sent; one gated on an ordinary parent still is, as the desktop dialog
// saves it.
const CAPS = new Set(TABS.flatMap((tab) => tab.groups.flatMap((g) =>
  g.fields.filter((f) => f.hidden && f.type === "bool").map((f) => catOf(tab, f) + "." + f.key))));
const CHANGED_ONLY = TABS.flatMap((tab) => tab.groups.flatMap((g) =>
  g.fields.filter((f) => f.changedOnly).map((f) => [catOf(tab, f), f.key])));
// Scalars compare as one-element lists; list order carries no meaning.
const sameValue = (a, b) => asArr(a).length === asArr(b).length && asArr(a).every((x) => asArr(b).includes(x));
// A category may be a dotted path into a nested payload object (e.g.
// "remote_controls.amuleapi"); walk/create it on read and write.
const catGet = (obj, cat) => cat.split(".").reduce((o, k) => (o == null ? o : o[k]), obj);
const catPut = (obj, cat, key, val) => {
  const o = cat.split(".").reduce((acc, k) => (acc[k] || (acc[k] = {})), obj);
  o[key] = val;
};
// i18n keys stay flat: remote_controls.amuleapi + "port" ->
// prefs_field_remote_controls_amuleapi_port.
const labelKeyFor = (cat, key) => "prefs_field_" + cat.replace(/\./g, "_") + "_" + key;
// Drop objects that ended up with no fields, innermost first, so an untouched
// nested category never reaches the PATCH body as an empty {}.
const pruneEmpty = (obj) => {
  for (const k of Object.keys(obj)) {
    if (obj[k] && typeof obj[k] === "object" && !Array.isArray(obj[k])) {
      pruneEmpty(obj[k]);
      if (!Object.keys(obj[k]).length) delete obj[k];
    }
  }
  return obj;
};
// Clamp to the field's [min, max] before sending; floor at 0 when no min is set.
const clamp = (n, lo, hi) => Math.min(hi == null ? Infinity : hi, Math.max(lo == null ? 0 : lo, n));

// amuleapi's own credentials. Not preferences -- they live in the
// amuleapi-passwords file, so PATCH /preferences rejects them and
// /auth/passwords owns them. It needs the current password and re-issues the
// session, hence its own button instead of riding the bulk Apply.
function AmuleApiCredentials({ isGuest }) {
  const [known, setKnown] = useState(null); // GET /auth/passwords; null until loaded
  const [current, setCurrent] = useState("");
  const [admin, setAdmin] = useState("");
  const [guestOn, setGuestOn] = useState(false);
  const [guestPw, setGuestPw] = useState("");
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (isGuest) return; // admin-only endpoint
    api.get("auth/passwords")
      .then((s) => { setKnown(s); setGuestOn(!!s.guest_access_enabled); })
      // Stay hidden rather than guess: sending guest_access_enabled without knowing
      // the stored state would clear a password nobody can read back.
      .catch(() => {});
  }, [isGuest]);

  if (isGuest || !known) return null;

  const wasGuestOn = !!known.guest_access_enabled;
  const settingGuestPw = guestOn && guestPw !== "";
  // Ticked guest, nothing typed, nothing stored: "keep the current" has
  // nothing to keep.
  const guestNeedsPw = guestOn && !wasGuestOn && guestPw === "";
  const changed = admin !== "" || settingGuestPw || guestOn !== wasGuestOn;
  const canSubmit = !busy && current !== "" && changed && !guestNeedsPw;

  const submit = async () => {
    // An omitted field means "leave alone": a stored password cannot be read
    // back to resend it.
    const body = { current_password: current };
    if (admin !== "") body.admin_password = admin;
    if (guestOn !== wasGuestOn) body.guest_access_enabled = guestOn;
    if (settingGuestPw) body.guest_password = guestPw;
    setBusy(true);
    try {
      const res = await api.patch("auth/passwords", body);
      setKnown(res);
      setGuestOn(!!res.guest_access_enabled);
      setCurrent(""); setAdmin(""); setGuestPw("");
      toast(t("prefs_creds_saved"), "success");
    } catch (err) {
      // terr has no wording for this endpoint's 403; login already owns it.
      toast(err.code === "invalid_credentials"
        ? t("login_err_invalid_credentials")
        : terr(err) || t("prefs_error"), "error");
    } finally { setBusy(false); }
  };

  // Not a <form>: it renders inside the preferences one, so Enter would
  // otherwise fire the bulk Apply.
  const onKeyDown = (e) => {
    if (e.key !== "Enter") return;
    e.preventDefault();
    if (canSubmit) submit();
  };

  return html`
    <div class="form-grid prefs-creds admin-only" onKeyDown=${onKeyDown}>
      <div class="field">
        <label for="creds_current">${t("prefs_creds_current")}</label>
        <input class="input" id="creds_current" type="password" autocomplete="current-password"
               value=${current} onInput=${(e) => setCurrent(e.target.value)} />
      </div>
      <div class="field">
        <label for="creds_admin">${t("prefs_creds_admin")}</label>
        <input class="input" id="creds_admin" type="password" autocomplete="new-password"
               title=${t("prefs_creds_hint")}
               value=${admin} onInput=${(e) => setAdmin(e.target.value)} />
      </div>
      <div class="field field-inline">
        <input type="checkbox" id="creds_guest_enabled" checked=${guestOn}
               onChange=${(e) => { setGuestOn(e.target.checked); if (!e.target.checked) setGuestPw(""); }} />
        <label for="creds_guest_enabled" title=${t("prefs_creds_guest_hint")}>${t("prefs_creds_guest_enabled")}</label>
      </div>
      <div class="field field-sub">
        <label for="creds_guest">${t("prefs_creds_guest")}</label>
        <input class="input" id="creds_guest" type="password" autocomplete="new-password"
               disabled=${!guestOn} title=${t("prefs_creds_hint")}
               value=${guestPw} onInput=${(e) => setGuestPw(e.target.value)} />
        ${guestNeedsPw ? html`<p class="hint">${t("prefs_creds_guest_needs_password")}</p>` : null}
      </div>
      <div class="toolbar">
        <button class="btn btn-primary" type="button" disabled=${!canSubmit}
                onClick=${submit}>${t("prefs_creds_apply")}</button>
      </div>
    </div>`;
}

// Client-only settings kept in the browser (localStorage), not /preferences.
// The selects only stage changes; the tab's Apply button commits them all at
// once. Rendered inside the prefs <form>, so buttons are type="button".
function WebUiSettings({ lang, theme, range, onLang, onTheme, onRange }) {
  const reset = async () => {
    if (!(await confirmDialog(t("prefs_webui_reset_confirm")))) return;
    clearPrefs();
    location.reload();
  };
  return html`
    <fieldset>
      <legend>${t("prefs_group_webui")}</legend>
      <div class="form-grid">
        <div class="field">
          <label for="webui_lang">${t("app_language")}</label>
          <select id="webui_lang" value=${lang} onChange=${(e) => onLang(e.target.value)}>
            ${LANGS.map((c) => html`<option value=${c}>${langName(c)}</option>`)}
          </select>
        </div>
        <div class="field">
          <label for="webui_theme">${t("app_theme")}</label>
          <select id="webui_theme" value=${theme} onChange=${(e) => onTheme(e.target.value)}>
            <option value="system">${t("app_theme_system")}</option>
            <option value="light">${t("app_theme_light")}</option>
            <option value="dark">${t("app_theme_dark")}</option>
          </select>
        </div>
        <div class="field">
          <label for="webui_graph_range">${t("prefs_graph_range")}</label>
          <select id="webui_graph_range" value=${String(range)} onChange=${(e) => onRange(Number(e.target.value))}>
            ${GRAPH_RANGES.map((r) => html`<option value=${String(r.interval)}>${t(r.labelKey)}</option>`)}
          </select>
        </div>
      </div>
    </fieldset>
    <fieldset>
      <legend>${t("prefs_group_webui_reset")}</legend>
      <p class="hint">${t("prefs_webui_reset_hint")}</p>
      <div class="toolbar webui-reset-actions">
        <button class="btn btn-primary" type="button" onClick=${reset}>${t("prefs_webui_reset")}</button>
      </div>
    </fieldset>`;
}

export default function Preferences({ isGuest }) {
  const [loaded, setLoaded] = useState(false);
  const [error, setError] = useState("");
  const [values, setValues] = useState({}); // "cat.key" -> value (display units)
  const [active, setActive] = useTabState("preferences", "webui");
  const [busy, setBusy] = useState(false);
  const [savedSources, setSavedSources] = useState("");
  const [savedChangedOnly, setSavedChangedOnly] = useState({}); // changedOnly "cat.key" -> daemon value
  const [oneOffUrl, setOneOffUrl] = useState("");
  // Staged WebUI (browser) settings; committed by applyWebui.
  const [webuiLang, setWebuiLang] = useState(getLang());
  const [webuiTheme, setWebuiTheme] = useState(getTheme());
  const [webuiRange, setWebuiRange] = useState(loadGraphInterval());

  // GET /preferences into the flat form state. Also re-run after a partial
  // save (a refused folder) to resync the form with what the daemon kept.
  const loadPrefs = () => api.get("preferences").then((p) => {
    const v = {};
    for (const tab of TABS)
      for (const grp of tab.groups)
        for (const f of grp.fields) {
          if (f.type === "button") continue;
          const cat = catOf(tab, f);
          let val = (catGet(p, cat) || {})[f.key];
          if (f.type === "server_sources" && Array.isArray(val)) val = val.join("\n");
          else if (f.scale && typeof val === "number") val = Math.round(val / f.scale);
          v[cat + "." + f.key] = val;
        }
    setValues(v);
    setSavedSources(v["servers.update_urls"] || "");
    setSavedChangedOnly(Object.fromEntries(CHANGED_ONLY.map(([cat, key]) => [cat + "." + key, v[cat + "." + key]])));
  });

  useEffect(() => {
    loadPrefs().then(() => setLoaded(true)).catch((e) => setError(terr(e) || t("prefs_error")));
  }, []);

  // Gecko leaves blank rows in the multicol .prefs-groups after its subtree is
  // re-rendered in place (#1330): force a repaint on every subtree change (tab
  // switch, async SharedDirectories load). column-count "4" never matches a
  // breakpoint so it always reflows; the offsetHeight read flushes it.
  useEffect(() => {
    if (!loaded) return;
    const g = document.querySelector(".prefs-groups");
    if (!g) return;
    const repaint = () => {
      g.style.columnCount = "4";
      void g.offsetHeight;
      g.style.columnCount = "";
    };
    repaint();
    const mo = new MutationObserver(repaint);
    mo.observe(g, { childList: true, subtree: true });
    return () => mo.disconnect();
  }, [loaded]);

  const setVal = (id, val) => setValues((vs) => ({ ...vs, [id]: val }));

  // gatedBy: disable when any listed flag is explicitly false (capability flags
  // or an "enable" parent); a missing flag (older daemon) leaves it editable.
  // gatedByNot: disable when any listed flag is true (an inverted parent shown
  // as an "Enable ..." checkbox, or an option that makes this one moot).
  // gatedByEq: enable only when a sibling equals a value (e.g. show the MaxMind
  // license only when source === "maxmind"); disabled otherwise.
  const isGated = (cat, f) =>
    asArr(f.gatedBy).some((k) => values[cat + "." + k] === false) ||
    (f.gatedByAny && asArr(f.gatedByAny).every((k) => values[cat + "." + k] === false)) ||
    asArr(f.gatedByNot).some((k) => values[cat + "." + k] === true) ||
    (f.gatedByEq && values[cat + "." + f.gatedByEq.key] !== f.gatedByEq.value) ||
    (f.gatedByFilled && !!values[cat + "." + f.gatedByFilled]) ||
    (f.disableWhen && f.disableWhen(values));

  const buildField = (cat, f) => {
    if (f.hidden || (f.adminOnly && isGuest) || (f.hideWhen && f.hideWhen(values))) return null;
    const id = cat + "." + f.key;
    const val = f.derived ? f.derived(values, cat) : values[id];
    const label = t(f.labelKey || labelKeyFor(cat, f.key));
    const disabled = isGuest || f.readonly || isGated(cat, f);
    const subCls = f.sub === 2 ? " field-sub2" : f.sub ? " field-sub" : "";

    // A pure action: no value, no state, never collected. The label is the
    // button's own text, so the row needs no separate <label>.
    if (f.type === "button") {
      // .admin-only on the row, not the button: a guest sees no empty grid
      // cell where the action would have been, which is how the text fields'
      // action buttons already behave (they are simply not rendered).
      return html`
        <div class=${"field field-inline admin-only" + subCls}>
          <button class="btn btn-primary" type="button" disabled=${disabled}
                  title=${t(f.action.titleKey)} onClick=${() => runAction(f.action)}>
            ${label}
          </button>
        </div>`;
    }
    if (f.type === "bool") {
      // invert: the API stores the opposite sense but we show an "Enable ..."
      // checkbox. State keeps the API value; only the checkbox's checked state
      // and its toggle are flipped.
      const checked = f.invert ? !val : !!val;
      return html`
        <div class=${"field field-inline" + subCls}>
          <input type="checkbox" id=${id} checked=${checked} disabled=${disabled}
                 title=${f.titleKey ? t(f.titleKey) : null}
                 onChange=${async (e) => {
                   const on = e.target.checked;
                   if (on && f.confirmKey && !(await confirmDialog(t(f.confirmKey)))) {
                     e.target.checked = false;
                     return;
                   }
                   setVal(id, f.invert ? !on : on);
                 }} />
          <label for=${id} title=${f.titleKey ? t(f.titleKey) : undefined}>${label}</label>
        </div>
        ${f.warnWhen && f.warnWhen(values) ? html`<p class="hint prefs-warning">${t(f.warnKey)}</p>` : null}`;
    }
    if (f.type === "checklist") {
      const selected = asArr(val);
      const options = [...asArr(values[cat + "." + f.optionsKey])]
        .sort((x, y) => x.localeCompare(y, undefined, { sensitivity: "base" }));
      return options.map((name, i) => {
        const optId = id + "." + i;
        const onChange = (e) => setVal(id, e.target.checked
          ? [...selected, name] : selected.filter((n) => n !== name));
        return html`
          <div class=${"field field-inline" + subCls}>
            <input type="checkbox" id=${optId} checked=${selected.includes(name)} disabled=${disabled}
                   onChange=${onChange} />
            <label for=${optId}>${name}</label>
          </div>`;
      });
    }
    if (f.type === "select") {
      return html`
        <div class=${"field" + subCls}>
          <label for=${id}>${label}</label>
          <select id=${id} disabled=${disabled}
                  value=${val == null ? "" : String(val)}
                  onChange=${(e) => setVal(id, e.target.value)}>
            ${f.options.map((o) => html`<option value=${String(o.value)}>${t(o.labelKey)}</option>`)}
          </select>
        </div>`;
    }
    if (f.type === "radio") {
      return html`
        <div class=${"field" + subCls} role="radiogroup" aria-label=${label}>
          <label>${label}</label>
          <div class="field-inline">
            ${f.options.map((o) => {
              const optId = id + "." + o.value;
              const off = disabled || (o.gatedBy != null && values[cat + "." + o.gatedBy] === false);
              return html`
                <input type="radio" id=${optId} name=${id} checked=${val === o.value} disabled=${off}
                       onChange=${() => setVal(id, o.value)} />
                <label for=${optId}>${o.label || t(o.labelKey)}</label>`;
            })}
          </div>
        </div>`;
    }
    if (f.type === "server_sources") {
      const unsaved = (val || "") !== savedSources;
      return html`
        <div class=${"field field-wide" + subCls}>
          <label for=${id}>${label}</label>
          <textarea id=${id} rows="4" disabled=${disabled}
                    value=${val == null ? "" : val} onInput=${(e) => setVal(id, e.target.value)}></textarea>
          <button class="btn btn-primary" type="button" disabled=${disabled || busy || unsaved}
                  title=${t(unsaved ? "prefs_sources_apply_first" : "prefs_field_servers_update_list")}
                  onClick=${() => runAction(f.action)}>${t("prefs_field_servers_update_list")}</button>
          <p class="hint">${t(unsaved ? "prefs_sources_apply_first" : "prefs_sources_saved_help")}</p>
          <label class="one-off-label" for="server-one-off">${t("prefs_sources_one_off")}</label>
          <div class="field-action">
            <input class="input" id="server-one-off" type="text" disabled=${disabled}
                   placeholder="https://…/server.met" value=${oneOffUrl}
                   onInput=${(e) => setOneOffUrl(e.target.value)} />
            <button class="btn btn-primary" type="button" disabled=${disabled || !oneOffUrl.trim()}
                    onClick=${() => runAction({ ...f.action, body: "url" }, oneOffUrl)}>
              ${t("prefs_sources_download_once")}
            </button>
          </div>
        </div>`;
    }
    const input = html`
      <input class="input" id=${id} disabled=${disabled}
             type=${f.type === "int" ? "number" : f.type === "password" ? "password" : "text"}
             autocomplete=${f.type === "password" ? "new-password" : null}
             title=${f.titleKey ? t(f.titleKey) : null}
             min=${f.min} max=${f.max} step=${f.step}
             value=${val === undefined || val === null ? "" : val} onInput=${(e) => setVal(id, e.target.value)} />`;
    return html`
      <div class=${"field" + subCls}>
        <label for=${id}>${label}</label>
        ${f.action && !disabled ? html`
          <div class="field-action">
            ${input}
            <button class="btn btn-icon btn-primary" type="button" title=${t(f.action.titleKey)}
                    onClick=${() => runAction(f.action, values[id])}>
              <${Icon} name="downloads" />
            </button>
          </div>` : input}
      </div>`;
  };

  // URL actions use the supplied value directly. Server one-off downloads
  // leave preferences unchanged; the configured-list action uses saved sources.
  // An action with no `body` carries no value at all (Reload): POST and done.
  const runAction = async (a, val) => {
    let body;
    if (a.body) {
      const url = String(val == null ? "" : val).trim();
      if (!url) { toast(t("prefs_action_enter_url"), "warn"); return; }
      body = { [a.body]: url };
    }
    try { await api.post(a.path, body); toast(t(a.toastKey), "success"); }
    catch (err) { toast(terr(err) || t("prefs_error"), "error"); }
  };

  const collect = () => {
    const body = {};
    for (const tab of TABS) {
      for (const grp of tab.groups) {
        for (const f of grp.fields) {
          const cat = catOf(tab, f);
          if (f.type === "button" || f.hidden || f.readonly || (f.hideWhen && f.hideWhen(values))) continue;
          if (asArr(f.gatedBy).some((k) => CAPS.has(cat + "." + k) && values[cat + "." + k] === false)) continue;
          if (f.gatedByAny && asArr(f.gatedByAny).every((k) => CAPS.has(cat + "." + k) && values[cat + "." + k] === false)) continue;
          const val = values[cat + "." + f.key];
          if (f.changedOnly && sameValue(val, savedChangedOnly[cat + "." + f.key])) continue;
          // Not sent to this session: sending "" would wipe the stored value.
          if (f.adminOnly && val === undefined) continue;
          let out;
          if (f.type === "password") {
            if (typeof val !== "string" || val === "") continue;
            out = val;
          } else if (f.type === "server_sources") {
            out = String(val || "").split("\n").map((s) => s.trim()).filter(Boolean);
          } else if (f.type === "select") {
            // proxy_type reads "" when the daemon has no type set. Skip it
            // while disabled; while enabled, send it so the 400 says why.
            if ((val == null || val === "") && isGated(cat, f)) continue;
            out = val == null ? "" : val;
          } else if (f.type === "radio") {
            if (val == null) continue;
            out = val;
          } else if (f.type === "bool") {
            out = !!val;
          } else if (f.type === "checklist") {
            out = asArr(val);
          } else if (f.type === "int") {
            let n = clamp(f.scale ? (parseFloat(val) || 0) : (parseInt(val, 10) || 0), f.min, f.max);
            // Snap to the granularity the core stores at. These fields are
            // backed by a uint8 the daemon multiplies back up, so the API
            // rejects a value between two steps rather than truncating it;
            // rounding here means the form cannot produce that 400.
            if (f.step) n = clamp(Math.round(n / f.step) * f.step, f.min, f.max);
            out = Math.round(n * (f.scale || 1));
          } else {
            out = val == null ? "" : val;
          }
          catPut(body, cat, f.key, out);
        }
      }
    }
    return pruneEmpty(body);
  };

  const save = async (e) => {
    e.preventDefault();
    setBusy(true);
    try {
      const body = collect();
      // PATCH returns the canonical list after daemon validation and deduplication.
      const saved = await api.patch("preferences", body);
      const sources = (saved.servers.update_urls || []).join("\n");
      setSavedSources(sources);
      setValues((vs) => ({ ...vs, ["servers.update_urls"]:
        vs["servers.update_urls"] === values["servers.update_urls"] ? sources : vs["servers.update_urls"] }));
      // Take the daemon's copy, unless the form was edited while the request ran.
      const daemon = Object.fromEntries(CHANGED_ONLY.map(([cat, key]) =>
        [cat + "." + key, (catGet(saved, cat) || {})[key]]));
      setSavedChangedOnly(daemon);
      setValues((vs) => {
        const next = { ...vs };
        for (const id of Object.keys(daemon)) if (sameValue(vs[id], values[id])) next[id] = daemon[id];
        return next;
      });
      toast(t("prefs_toast_saved"), "success");
    }
    catch (err) {
      toast(terr(err) || t("prefs_error"), "error");
      // A refused folder answers path_not_allowed but the daemon keeps the old
      // folder and applies the rest of the save. Re-read so the form drops the
      // refused value and matches the daemon, as amulegui does.
      if (err.code === "path_not_allowed") loadPrefs().catch(() => {});
    }
    finally { setBusy(false); }
  };

  // Commit staged WebUI settings: theme applies live; the graph range is read
  // by the Stats/Networks views when they next mount; a language change reloads
  // to re-resolve module-level t() (so the toast only shows when it doesn't).
  const applyWebui = () => {
    setTheme(webuiTheme);
    saveGraphInterval(webuiRange);
    if (webuiLang !== getLang()) { setLang(webuiLang); return; }
    toast(t("prefs_toast_saved"), "success");
  };

  if (error) return html`<p>${error}</p>`;
  if (!loaded) return html`<${Placeholder} kind="loading">${t("prefs_loading")}<//>`;

  const shownTabs = TABS.filter((s) => !s.hideWhen || !s.hideWhen(values));
  const tab = shownTabs.find((s) => s.id === active) || shownTabs[0];
  const tabList = shownTabs.map((s) => ({ key: s.id, label: t(s.labelKey) }));
  return html`
    <form onSubmit=${save} class="net-pane">
      <${Tabs} tabs=${tabList} active=${tab.id} onSelect=${setActive} />
      <div class="net-pane-body prefs-panel">
        ${tab.noteKey ? html`<p class="hint prefs-warning">${t(tab.noteKey)}</p>` : null}
        <div class="prefs-groups">
          ${tab.webui ? html`<${WebUiSettings} lang=${webuiLang} theme=${webuiTheme} range=${webuiRange}
                                               onLang=${setWebuiLang} onTheme=${setWebuiTheme} onRange=${setWebuiRange} />`
            : tab.groups.filter((g) => !g.hideWhen || !g.hideWhen(values)).map((grp) => html`
            <fieldset>
              <legend>${t(grp.legendKey)}</legend>
              ${grp.warnWhen && grp.warnWhen(values) ? html`<p class="hint prefs-warning">${t(grp.warnKey)}</p>` : null}
              ${grp.noteKey ? html`<p class="hint">${t(grp.noteKey)}</p>` : null}
              <div class="form-grid">${grp.fields.map((f) => buildField(catOf(tab, f), f))}</div>
              ${grp.after === "amuleapi_credentials"
                ? html`<${AmuleApiCredentials} isGuest=${isGuest} />` : null}
              ${grp.after === "shared_directories"
                ? html`<${SharedDirectories} isGuest=${isGuest} />` : null}
            </fieldset>`)}
        </div>
        ${tab.webui
          ? html`<div class="toolbar prefs-actions"><button class="btn btn-primary" type="button" onClick=${applyWebui}>${t("prefs_apply")}</button></div>`
          : isGuest
          ? html`<p class="hint">${t("prefs_guest_readonly")}</p>`
          : html`<div class="toolbar prefs-actions"><button class="btn btn-primary admin-only" type="submit" disabled=${busy}>${t("prefs_apply")}</button></div>`}
      </div>
    </form>`;
}
