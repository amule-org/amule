#!/usr/bin/env bash
#
# amuleapi 15-preferences-patch — PATCH /preferences.
#
# Endpoint:
#   PATCH /api/v1/preferences
#       body: { general?, connection?, directories?, files?, servers?,
#               security?, message_filter?, remote_controls?,
#               online_signature?, advanced?, kad? }  (issue #437)
#
# Wire shape mirrors the /preferences GET response. Both sub-objects
# optional; all fields within optional. Only fields present are
# applied. Returns 200 with the post-mutation /preferences body so
# consumers can confirm what landed without a follow-up GET.
# A failed live P2P port rebind returns 400 and restores the previous
# port values; other fields in the same PATCH remain applied.
#
# EC packet shape: `EC_OP_SET_PREFERENCES` at `EC_DETAIL_FULL`. FULL
# is required so amuled's CEC_Prefs_Packet::Apply() honors boolean
# tags (it gates ApplyBoolean on `use_tag = (detail == FULL)` per
# ECSpecialMuleTags.cpp:392).
#
# No-stale-cache invariant: PATCH returns the post-mutation state in
# its response body AND the immediate-following GET shows the same
# values. RefresherTick is called inline after every successful
# SET_PREFERENCES roundtrip.

set -u
set -o pipefail

. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

HELD_PORT_FILE=$(mktemp -t amuleapi_15_preferences_patch_port.XXXXXX)
PORT_HOLDER_PID=
# Set while the debug settings are changed, so an early exit restores them.
DEBUG_RESTORE=
IPV6_RESTORE=
NATT_RESTORE=
LOG_LEVEL_RESTORE=
_cleanup() {
	if [ -n "$PORT_HOLDER_PID" ]; then
		kill "$PORT_HOLDER_PID" 2>/dev/null || true
		wait "$PORT_HOLDER_PID" 2>/dev/null || true
	fi
	rm -f "$HELD_PORT_FILE"
	if [ -n "$DEBUG_RESTORE" ]; then
		curl -s -o /dev/null --max-time 10 -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
			-H "Content-Type: application/json" -d "$DEBUG_RESTORE" "$API/preferences"
	fi
	if [ -n "$IPV6_RESTORE" ]; then
		curl -s -o /dev/null --max-time 10 -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
			-H "Content-Type: application/json" -d "$IPV6_RESTORE" "$API/preferences"
	fi
	if [ -n "$NATT_RESTORE" ]; then
		curl -s -o /dev/null --max-time 10 -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
			-H "Content-Type: application/json" -d "$NATT_RESTORE" "$API/preferences"
	fi
	if [ -n "$LOG_LEVEL_RESTORE" ]; then
		curl -s -o /dev/null --max-time 10 -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
			-H "Content-Type: application/json" -d "$LOG_LEVEL_RESTORE" "$API/preferences"
	fi
}
_on_exit _cleanup

_preflight

echo "amuleapi 15-preferences-patch smoke @ $HOST"

ADMIN_TOKEN=$(_login "$ADMIN_PASS")
[ -n "$ADMIN_TOKEN" ] || _die "admin login failed"

GUEST_TOKEN=$(_login "$GUEST_PASS")
HAVE_GUEST=0
[ -n "$GUEST_TOKEN" ] && HAVE_GUEST=1

sleep 4

# Save the pre-mutation state so we can restore everything at the
# end. We only modify two fields (max_upload_kibibytes_per_second + autoconnect) so
# the operator's daemon doesn't end the smoke in an unexpected state.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_MAX_UPLOAD=$(printf '%s' "$CURL_BODY" | jq -r '.connection.max_upload_kibibytes_per_second')
SAVED_AUTOCONNECT=$(printf '%s' "$CURL_BODY" | jq -r '.connection.autoconnect')
echo "    info: saved state max_upload_kibibytes_per_second=$SAVED_MAX_UPLOAD autoconnect=$SAVED_AUTOCONNECT"

# --- 1. Auth + admin gate. -----------------------------------------
_curl -X PATCH -H "Content-Type: application/json" \
	-d '{"connection":{"max_upload_kibibytes_per_second":42}}' "$API/preferences"
_assert_status 401 "PATCH /preferences (no token) → 401"

if [ "$HAVE_GUEST" = "1" ]; then
	_curl -X PATCH -H "Authorization: Bearer $GUEST_TOKEN" \
		-H "Content-Type: application/json" \
		-d '{"connection":{"max_upload_kibibytes_per_second":42}}' "$API/preferences"
	_assert_status 403 "PATCH /preferences (guest) → 403"
else
	echo "    info: no guest pass; admin-gate skipped"
fi

# --- 2. PATCH numeric field — response + no-stale GET. -------------
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"max_upload_kibibytes_per_second":42}}' "$API/preferences"
_assert_status 200 "PATCH max_upload_kibibytes_per_second=42 → 200"
_assert_json_eq '.connection.max_upload_kibibytes_per_second' 42 \
	'PATCH response.connection.max_upload_kibibytes_per_second == 42'

# Immediate GET — no stale cache.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.max_upload_kibibytes_per_second' 42 \
	'IMMEDIATE GET after PATCH shows max_upload_kibibytes_per_second=42 (no stale cache)'

# --- 3. PATCH boolean field — bool tags need DETAIL_FULL on EC. ----
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"autoconnect":false}}' "$API/preferences"
_assert_status 200 "PATCH autoconnect=false → 200"
_assert_json_eq '.connection.autoconnect' false \
	'PATCH response.connection.autoconnect == false'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.autoconnect' false \
	'IMMEDIATE GET shows autoconnect=false (EC_DETAIL_FULL honored bool)'

# Flip it back to verify the symmetric direction.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"autoconnect":true}}' "$API/preferences"
_assert_json_eq '.connection.autoconnect' true \
	'PATCH autoconnect=true response shows autoconnect=true'

# --- 3b. Extra upload slots boolean round-trip --------------------
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"extra_upload_slots_enabled":true}}' "$API/preferences"
_assert_status 200 "PATCH extra_upload_slots_enabled=true → 200"
_assert_json_eq '.connection.extra_upload_slots_enabled' true \
	'PATCH response.connection.extra_upload_slots_enabled == true'

_curl -sS -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.extra_upload_slots_enabled' true \
	'IMMEDIATE GET shows extra_upload_slots_enabled=true'

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"extra_upload_slots_enabled":false}}' "$API/preferences"
_assert_status 200 "PATCH extra_upload_slots_enabled=false → 200"
_assert_json_eq '.connection.extra_upload_slots_enabled' false \
	'PATCH response.connection.extra_upload_slots_enabled == false'

_curl -sS -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.extra_upload_slots_enabled' false \
	'IMMEDIATE GET shows extra_upload_slots_enabled=false'

# --- 3c. Kad node protection boolean round-trip -------------------
for value in false true; do
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
		-H "Content-Type: application/json" \
		-d "{\"security\":{\"kad_node_protection_enabled\":$value}}" "$API/preferences"
	_assert_status 200 "PATCH kad_node_protection_enabled=$value → 200"
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq '.security.kad_node_protection_enabled' "$value" \
		"GET shows kad_node_protection_enabled=$value"
done

# --- 4. Combined PATCH — multiple fields in one body. -------------
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"max_upload_kibibytes_per_second":77,"autoconnect":false}}' \
	"$API/preferences"
_assert_status 200 "PATCH combined (max_upload + autoconnect) → 200"
_assert_json_eq '.connection.max_upload_kibibytes_per_second' 77    'combined PATCH response max_upload_kibibytes_per_second=77'
_assert_json_eq '.connection.autoconnect'     false 'combined PATCH response autoconnect=false'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.max_upload_kibibytes_per_second' 77    'IMMEDIATE GET max_upload_kibibytes_per_second=77'
_assert_json_eq '.connection.autoconnect'     false 'IMMEDIATE GET autoconnect=false'

# --- 5. Error paths. -----------------------------------------------
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{}' "$API/preferences"
_assert_status 400 "PATCH empty body → 400"

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"general":"not an object"}' "$API/preferences"
_assert_status 400 "PATCH general non-object → 400"

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"max_upload_kibibytes_per_second":"forty-two"}}' "$API/preferences"
_assert_status 400 "PATCH max_upload_kibibytes_per_second as string → 400"

# Saved because the 65532 probe below is a real write: leaving the daemon's
# ed2k port on the ceiling would outlive the script.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_TCPPORT=$(printf '%s' "$CURL_BODY" | jq -r '.connection.tcp_port')
SAVED_UDPPORT=$(printf '%s' "$CURL_BODY" | jq -r '.connection.udp_port')
SAVED_FILTER_COMMENTS=$(printf '%s' "$CURL_BODY" | jq -r '.message_filter.filter_comments')

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"tcp_port":99999}}' "$API/preferences"
_assert_status 400 "PATCH tcp_port out of range (>65532) → 400"

# 65533..65535 parse as a port but the core cannot use them: SetPort()
# substitutes DEFAULT_TCP_PORT when val + 3 exceeds 65535, because the server
# UDP socket is TCP+3. A 200 here meant the daemon listened on 4662 instead
# (#1174).
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"tcp_port":65534}}' "$API/preferences"
_assert_status 400 "PATCH tcp_port=65534 → 400 (TCP+3 would overflow)"

# The bind address holds IPv4 only (an IPv4 address or a host name): an IPv6
# address is refused rather than stored and ignored at the next start.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"bind_address":"2001:db8::10"}}' "$API/preferences"
_assert_status 400 "PATCH bind_address=2001:db8::10 → 400 (IPv4 only)"

# A live socket failure rejects the port update but does not undo other fields
# in the same preferences PATCH. Use a locally held TCP port; the UDP probe
# also ensures its TCP+3 server port is available so the request reaches the
# TCP-listener bind step. This test requires a local amuled and skips remote
# HOST values, where a local process cannot reserve a daemon-side port.
case "$HOST" in
	localhost*|127.*|::1*|\[::1\]*)
		if ! command -v python3 >/dev/null 2>&1; then
			_die "python3 is required for the live port-rebind failure test."
		fi
		python3 - "$HELD_PORT_FILE" "$SAVED_TCPPORT" "$SAVED_UDPPORT" <<'PY' >/dev/null 2>&1 &
import signal
import socket
import sys

port_file, saved_tcp, saved_udp = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
for port in range(20000, 65000):
    if port in (saved_tcp, saved_udp) or port + 3 in (saved_tcp, saved_udp):
        continue
    tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        tcp.bind(("0.0.0.0", port))
        tcp.listen(1)
    except OSError:
        tcp.close()
        continue
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        udp.bind(("0.0.0.0", port + 3))
    except OSError:
        tcp.close()
        udp.close()
        continue
    udp.close()
    with open(port_file, "w", encoding="ascii") as output:
        output.write(str(port))
    signal.pause()
    break
PY
		PORT_HOLDER_PID=$!
		for _attempt in $(seq 1 50); do
			[ -s "$HELD_PORT_FILE" ] && break
			sleep 0.1
		done
		if [ -s "$HELD_PORT_FILE" ]; then
			HELD_PORT=$(cat "$HELD_PORT_FILE")
			FAILED_PATCH_FILTER=$([ "$SAVED_FILTER_COMMENTS" = "true" ] && echo false || echo true)
			_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
				-H "Content-Type: application/json" \
				-d "{\"connection\":{\"tcp_port\":$HELD_PORT},\"message_filter\":{\"filter_comments\":$FAILED_PATCH_FILTER}}" \
				"$API/preferences"
			_assert_status 400 "PATCH held tcp_port with another field → 400"
			_assert_json_eq '.error.code' amuled_rejected \
				'held tcp_port failure is reported as amuled_rejected'
			_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
			_assert_json_eq '.connection.tcp_port' "$SAVED_TCPPORT" \
				'failed live rebind restores the previous TCP port'
			_assert_json_eq '.connection.udp_port' "$SAVED_UDPPORT" \
				'failed live rebind leaves the previous client UDP port'
			_assert_json_eq '.message_filter.filter_comments' "$FAILED_PATCH_FILTER" \
				'other fields in the rejected PATCH remain applied'
			# Restore immediately, including the port in case a broken implementation
			# accepted the occupied port.
			_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
				-H "Content-Type: application/json" \
				-d "{\"connection\":{\"tcp_port\":$SAVED_TCPPORT},\"message_filter\":{\"filter_comments\":$SAVED_FILTER_COMMENTS}}" \
				"$API/preferences"
			_assert_status 200 "PATCH (restore ports and filter after rebind failure test) → 200"
		else
			_fail "reserve a local TCP port for the rebind failure test" \
				"could not find a free TCP port with an available TCP+3 UDP port"
		fi
		kill "$PORT_HOLDER_PID" 2>/dev/null || true
		wait "$PORT_HOLDER_PID" 2>/dev/null || true
		PORT_HOLDER_PID=
		;;
	*)
		echo "    info: live port-rebind failure test skipped for non-local HOST=$HOST"
		;;
esac

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"tcp_port":65532}}' "$API/preferences"
_assert_status 200 "PATCH tcp_port=65532 → 200 (the real ceiling)"
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.tcp_port' 65532 "tcp_port=65532 reads back unchanged"

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"autoconnect":"yes"}}' "$API/preferences"
_assert_status 400 "PATCH autoconnect as string → 400"

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"extra_upload_slots_enabled":"not-a-bool"}}' "$API/preferences"
_assert_status 400 "PATCH extra_upload_slots_enabled as string → 400"

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"security":{"kad_node_protection_enabled":"not-a-bool"}}' "$API/preferences"
_assert_status 400 "PATCH kad_node_protection_enabled as string → 400"

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d 'not json' "$API/preferences"
_assert_status 400 "PATCH malformed JSON → 400"

# --- 5b. Extended EC categories: presence + round-trip (issue #437). -
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.directories|type)' object '/preferences has directories object'
_assert_json_eq '(.files|type)' object '/preferences has files object'
_assert_json_eq '(.servers|type)' object '/preferences has servers object'
_assert_json_eq '(.security|type)' object '/preferences has security object'
_assert_json_eq '(.message_filter|type)' object '/preferences has message_filter object'
_assert_json_eq '(.remote_controls|type)' object '/preferences has remote_controls object'
_assert_json_eq '(.online_signature|type)' object '/preferences has online_signature object'
_assert_json_eq '(.advanced|type)' object '/preferences has advanced object'
_assert_json_eq '(.kad|type)' object '/preferences has kad object'
_assert_json_eq '(.directories.shared_paths|type)' array 'directories.shared_paths is an array'
_assert_json_eq '(.files.min_free_space_mebibytes|type)' number 'files.min_free_space_mebibytes is numeric'
# Passwords are write-only — no password value ever appears on GET
# (user_hash is the identity hash, deliberately not matched here). A boolean such as
# external_connections.password_set only says whether one exists, so it is exempt.
_assert_json_eq '[paths(scalars) as $p | select(($p[-1]|tostring|test("password";"i")) and (getpath($p)|type) != "boolean")] | length' \
	0 'no password value present in GET /preferences'
SAVED_NEW_PAUSED=$(printf '%s' "$CURL_BODY" | jq -r '.files.add_new_downloads_paused')
SAVED_RETRIES=$(printf '%s' "$CURL_BODY" | jq -r '.servers.dead_server_retry_count')

# Round-trip a bool (files) + int (servers) and confirm no stale GET.
NEW_PAUSED_TOGGLE=$([ "$SAVED_NEW_PAUSED" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"add_new_downloads_paused\":$NEW_PAUSED_TOGGLE},\"servers\":{\"dead_server_retry_count\":9}}" \
	"$API/preferences"
_assert_status 200 "PATCH files+servers categories → 200"
_assert_json_eq '.files.add_new_downloads_paused' "$NEW_PAUSED_TOGGLE" 'files.add_new_downloads_paused toggled in response'
_assert_json_eq '.servers.dead_server_retry_count' 9 'servers.dead_server_retry_count=9 in response'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.files.add_new_downloads_paused' "$NEW_PAUSED_TOGGLE" 'files.add_new_downloads_paused persisted (no stale GET)'
_assert_json_eq '.servers.dead_server_retry_count' 9 'servers.dead_server_retry_count persisted'

# Wrong type on a new-category field → 400.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"files":{"min_free_space_mebibytes":"lots"}}' "$API/preferences"
_assert_status 400 "PATCH files.min_free_space_mebibytes as string → 400"

# Restore the #437 fields we touched.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"add_new_downloads_paused\":$SAVED_NEW_PAUSED},\"servers\":{\"dead_server_retry_count\":$SAVED_RETRIES}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore #437 fields) → 200"

# --- 5c. Newly EC-wired prefs: media-probe + hidden-pref promotions. ---
# These eight keys were previously amulegui-local (hidden in the remote GUI
# because they were never packed into CEC_Prefs_Packet). They now round-trip
# over EC, so the REST surface must read + write them too.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.files.media_metadata_enabled|type)' boolean 'files.media_metadata_enabled is bool'
_assert_json_eq '(.files.ffprobe_path|type)' string 'files.ffprobe_path is string'
_assert_json_eq '(.files.on_finished_start_next_alphabetically|type)' boolean 'files.on_finished_start_next_alphabetically is bool'
_assert_json_eq '(.connection.bind_address|type)' string 'connection.bind_address is string'
_assert_json_eq '(.connection.bind_interface|type)' string 'connection.bind_interface is string'
_assert_json_eq '(.security.reject_spoofed_source_ips|type)' boolean 'security.reject_spoofed_source_ips is bool'
_assert_json_eq '(.security.system_ipfilter_enabled|type)' boolean 'security.system_ipfilter_enabled is bool'
_assert_json_eq '(.online_signature.directory|type)' string 'online_signature.directory is string'
_assert_json_eq '(.online_signature.update_frequency_seconds|type)' number 'online_signature.update_frequency_seconds is numeric'

SAVED_MM=$(printf '%s' "$CURL_BODY" | jq -r '.files.media_metadata_enabled')
SAVED_FFPROBE=$(printf '%s' "$CURL_BODY" | jq -r '.files.ffprobe_path')
SAVED_PARANOID=$(printf '%s' "$CURL_BODY" | jq -r '.security.reject_spoofed_source_ips')
SAVED_OSFREQ=$(printf '%s' "$CURL_BODY" | jq -r '.online_signature.update_frequency_seconds')
SAVED_IFACE=$(printf '%s' "$CURL_BODY" | jq -r '.connection.bind_interface')
SAVED_KADREASK=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.kad_source_reask_minutes')
SAVED_SRCREASK=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.source_reask_minutes')

# Round-trip a bool (files) + bool (security) + int (onlinesig) + string
# (connection.bind_interface). ffprobe_path is exercised on its own below: it is daemon-local
# and cannot be changed through the API.
MM_TOGGLE=$([ "$SAVED_MM" = "true" ] && echo false || echo true)
PARANOID_TOGGLE=$([ "$SAVED_PARANOID" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"media_metadata_enabled\":$MM_TOGGLE},\"security\":{\"reject_spoofed_source_ips\":$PARANOID_TOGGLE},\"online_signature\":{\"update_frequency_seconds\":123},\"connection\":{\"bind_interface\":\"tun0\"}}" \
	"$API/preferences"
_assert_status 200 "PATCH media-probe + security + onlinesig + iface → 200"
_assert_json_eq '.files.media_metadata_enabled' "$MM_TOGGLE" 'files.media_metadata_enabled toggled in response'
_assert_json_eq '.files.ffprobe_path' '' 'reserved files.ffprobe_path is a no-op in response'
_assert_json_eq '.security.reject_spoofed_source_ips' "$PARANOID_TOGGLE" 'security.reject_spoofed_source_ips toggled in response'
_assert_json_eq '.online_signature.update_frequency_seconds' 123 'online_signature.update_frequency_seconds=123 in response'
_assert_json_eq '.connection.bind_interface' tun0 'connection.bind_interface set in response'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.files.ffprobe_path' '' 'reserved files.ffprobe_path remains empty on GET'
_assert_json_eq '.online_signature.update_frequency_seconds' 123 'online_signature.update_frequency_seconds persisted'
_assert_json_eq '.connection.bind_interface' tun0 'connection.bind_interface persisted'

# files.ffprobe_path is reserved and always empty. Like a daemon-local field, it cannot be
# changed through the API. A PATCH that would change it is a
# 400 read_only_field and nothing is applied; echoing the current value back (as a read-modify-
# write of the whole object does) is an accepted no-op → 200.
CHANGED_FFPROBE="${SAVED_FFPROBE}-changed"
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"ffprobe_path\":\"$CHANGED_FFPROBE\"}}" "$API/preferences"
_assert_status 400 "PATCH changing files.ffprobe_path → 400 (daemon-local)"
_assert_json_eq '.error.code' read_only_field 'ffprobe_path change rejected with read_only_field'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.files.ffprobe_path' "$SAVED_FFPROBE" 'rejected ffprobe_path change left the stored value unchanged'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"ffprobe_path\":\"$SAVED_FFPROBE\"}}" "$API/preferences"
_assert_status 200 'PATCH files.ffprobe_path = current value → 200 (no-op)'
_assert_json_eq '.files.ffprobe_path' "$SAVED_FFPROBE" 'unchanged ffprobe_path still reads as before'

# directories.follow_symlinks is daemon-local like ffprobe: following symlinks widens what a share
# exposes on the daemon's own disk, a daemon-side policy a remote client must not flip. A change is
# 400 read_only_field and is not applied; echoing the current value back is an accepted no-op.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_FOLLOW=$(printf '%s' "$CURL_BODY" | jq -r '.directories.follow_symlinks')
OTHER_FOLLOW=$([ "$SAVED_FOLLOW" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"directories\":{\"follow_symlinks\":$OTHER_FOLLOW}}" "$API/preferences"
_assert_status 400 'PATCH changing directories.follow_symlinks → 400 (daemon-local)'
_assert_json_eq '.error.code' read_only_field 'follow_symlinks change rejected with read_only_field'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.directories.follow_symlinks' "$SAVED_FOLLOW" 'rejected follow_symlinks change left the stored value unchanged'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"directories\":{\"follow_symlinks\":$SAVED_FOLLOW}}" "$API/preferences"
_assert_status 200 'PATCH directories.follow_symlinks = current value → 200 (no-op)'

# --- 5c-ter. Folder confinement (EC path hardening). -----------------------
# online_signature.directory is daemon-local like ffprobe (the daemon writes its signature
# files there); the folders a remote client CAN still set -- incoming/temp/shared and a
# category's save_path -- are confined to the daemon's allowed roots, reported read-only as
# directories.allowed_remote_roots (empty = the daemon refuses every remote folder change,
# which is the out-of-the-box default).
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_OSDIR=$(printf '%s' "$CURL_BODY" | jq -r '.online_signature.directory')
SAVED_INCOMING=$(printf '%s' "$CURL_BODY" | jq -r '.directories.incoming_path')
CUR_OSFREQ=$(printf '%s' "$CURL_BODY" | jq -r '.online_signature.update_frequency_seconds')
ALLOWED_ROOTS=$(printf '%s' "$CURL_BODY" | jq -c '.directories.allowed_remote_roots')

# Read-only: present as an array whatever the daemon's config, and ignored on PATCH.
_assert_json_eq '(.directories.allowed_remote_roots|type)' array \
	'directories.allowed_remote_roots is a (read-only) array'

# online_signature.directory: a change is 400 read_only_field and leaves the stored value
# untouched; echoing the current value back is an accepted no-op (read-modify-write safe).
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"online_signature\":{\"directory\":\"${SAVED_OSDIR}/amuleapi-regtest-changed\"}}" "$API/preferences"
_assert_status 400 'PATCH changing online_signature.directory → 400 (daemon-local)'
_assert_json_eq '.error.code' read_only_field 'online_signature.directory change rejected with read_only_field'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.online_signature.directory' "$SAVED_OSDIR" 'rejected online_signature.directory change left the stored value unchanged'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"online_signature\":{\"directory\":\"$SAVED_OSDIR\"}}" "$API/preferences"
_assert_status 200 'PATCH online_signature.directory = current value → 200 (no-op)'

# Only a *change* of a folder is checked, so re-sending the current incoming_path always passes.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"directories\":{\"incoming_path\":\"$SAVED_INCOMING\"}}" "$API/preferences"
_assert_status 200 'PATCH directories.incoming_path = current value → 200 (only changes are checked)'

# A change pointed OUTSIDE the allowed roots is 403 path_not_allowed; the folder keeps its value
# while the rest of the same request still applies. Pick a target guaranteed outside the roots:
# with the empty default every change is refused, so a sibling subdir of the current incoming
# does it; otherwise a name at the filesystem root is outside any normal share root.
if [ "$ALLOWED_ROOTS" = "[]" ]; then
	OUTSIDE_INCOMING="${SAVED_INCOMING%/}/amuleapi-regtest-outside"
else
	OUTSIDE_INCOMING="/amuleapi-regtest-outside-$$"
fi
ROOT_IS_SLASH=$(printf '%s' "$ALLOWED_ROOTS" | jq -r 'any(.[]; . == "/")' 2>/dev/null)
if [ "$ROOT_IS_SLASH" = "true" ]; then
	echo "  SKIP  allowed_remote_roots contains \"/\", so no path is outside it"
else
	SIBLING_OSFREQ=$([ "$CUR_OSFREQ" = "321" ] && echo 322 || echo 321)
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "{\"directories\":{\"incoming_path\":\"$OUTSIDE_INCOMING\"},\"online_signature\":{\"update_frequency_seconds\":$SIBLING_OSFREQ}}" \
		"$API/preferences"
	_assert_status 403 'PATCH incoming_path outside allowed roots → 403'
	_assert_json_eq '.error.code' path_not_allowed 'out-of-root incoming_path rejected with path_not_allowed'
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq '.directories.incoming_path' "$SAVED_INCOMING" 'refused incoming_path left unchanged'
	_assert_json_eq '.online_signature.update_frequency_seconds' "$SIBLING_OSFREQ" \
		'a sibling field in the same request still applied despite the refusal'
	# Put the sibling back where this section found it.
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "{\"online_signature\":{\"update_frequency_seconds\":$CUR_OSFREQ}}" "$API/preferences" >/dev/null 2>&1
fi

# --- 5c-bis. message_filter show-in-log + comment filter (#596). ----------
# Newly EC-wired: previously amulegui-local / unreachable over EC.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.message_filter.log_filtered_messages|type)' boolean 'message_filter.log_filtered_messages is bool'
_assert_json_eq '(.message_filter.filter_comments|type)' boolean 'message_filter.filter_comments is bool'
_assert_json_eq '(.message_filter.comment_keywords|type)' string 'message_filter.comment_keywords is string'
SAVED_SHOW_IN_LOG=$(printf '%s' "$CURL_BODY" | jq -r '.message_filter.log_filtered_messages')
SAVED_FILTER_COMMENTS=$(printf '%s' "$CURL_BODY" | jq -r '.message_filter.filter_comments')
SAVED_COMMENT_KW=$(printf '%s' "$CURL_BODY" | jq -r '.message_filter.comment_keywords')
SHOW_TOGGLE=$([ "$SAVED_SHOW_IN_LOG" = "true" ] && echo false || echo true)
FC_TOGGLE=$([ "$SAVED_FILTER_COMMENTS" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"message_filter\":{\"log_filtered_messages\":$SHOW_TOGGLE,\"filter_comments\":$FC_TOGGLE,\"comment_keywords\":\"spam,ads\"}}" \
	"$API/preferences"
_assert_status 200 "PATCH message_filter (log_filtered_messages+filter_comments+comment_keywords) → 200"
_assert_json_eq '.message_filter.log_filtered_messages' "$SHOW_TOGGLE" 'message_filter.log_filtered_messages toggled in response'
_assert_json_eq '.message_filter.filter_comments' "$FC_TOGGLE" 'message_filter.filter_comments toggled in response'
_assert_json_eq '.message_filter.comment_keywords' 'spam,ads' 'message_filter.comment_keywords set in response'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.message_filter.comment_keywords' 'spam,ads' 'message_filter.comment_keywords persisted (no stale GET)'
# Restore.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"message_filter\":{\"log_filtered_messages\":$SAVED_SHOW_IN_LOG,\"filter_comments\":$SAVED_FILTER_COMMENTS,\"comment_keywords\":\"$SAVED_COMMENT_KW\"}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore message_filter fields) → 200"

# --- 5d. mmap (#565): capability flag + capability-gated round-trip. ------
# files.mmap_supported is a read-only daemon capability; files.mmap_enabled is
# only settable when it is true. This branch adapts to whichever daemon runs
# the smoke: a mmap-capable core exercises the round-trip, a non-mmap core
# (e.g. Windows, -DENABLE_MMAP=OFF) exercises the 409 capability gate.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.files.mmap_supported|type)' boolean 'files.mmap_supported is bool (read-only capability)'
_assert_json_eq '(.files.mmap_enabled|type)' boolean 'files.mmap_enabled is bool'
MMAP_SUPPORTED=$(printf '%s' "$CURL_BODY" | jq -r '.files.mmap_supported')
SAVED_MMAP=$(printf '%s' "$CURL_BODY" | jq -r '.files.mmap_enabled')
if [ "$MMAP_SUPPORTED" = "true" ]; then
	MMAP_TOGGLE=$([ "$SAVED_MMAP" = "true" ] && echo false || echo true)
	# Send the read-only mmap_supported alongside a real toggle: it must be
	# ignored (not rejected), and GET must still report support = true.
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "{\"files\":{\"mmap_enabled\":$MMAP_TOGGLE,\"mmap_supported\":false}}" \
		"$API/preferences"
	_assert_status 200 "PATCH files.mmap_enabled (daemon supports mmap) → 200"
	_assert_json_eq '.files.mmap_enabled' "$MMAP_TOGGLE" 'files.mmap_enabled toggled in response'
	_assert_json_eq '.files.mmap_supported' true 'files.mmap_supported read-only (ignored on PATCH)'
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq '.files.mmap_enabled' "$MMAP_TOGGLE" 'files.mmap_enabled persisted (no stale GET)'
	# Restore.
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "{\"files\":{\"mmap_enabled\":$SAVED_MMAP}}" "$API/preferences" >/dev/null 2>&1
else
	echo "    info: daemon built without mmap — exercising the 409 capability gate"
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"files":{"mmap_enabled":true}}' "$API/preferences"
	_assert_status 409 "PATCH files.mmap_enabled on non-mmap daemon → 409"
	_assert_json_eq '.error.code' option_not_supported \
		'the 409 names option_not_supported, not a bare conflict'
fi

# --- Proxy: readable fields present, round-trip, write-only password. -----
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.connection.proxy_enabled|type)' boolean 'connection.proxy_enabled is bool'
_assert_json_eq '(.connection.proxy_type|type)'    string  'connection.proxy_type is an enum string (#655)'
_assert_json_eq '(.connection.proxy_host|type)'    string  'connection.proxy_host is string'
_assert_json_eq '(.connection.proxy_port|type)'    number  'connection.proxy_port is numeric'
_assert_json_eq '(.connection.proxy_auth_enabled|type)'    boolean 'connection.proxy_auth_enabled is bool'
_assert_json_eq '(.connection.proxy_user|type)'    string  'connection.proxy_user is string'
# proxy_password must NOT be present on GET (write-only).
_assert_json_eq '(.connection|has("proxy_password"))' false 'connection.proxy_password absent on GET (write-only)'

SAVED_PXEN=$(printf '%s' "$CURL_BODY" | jq -r '.connection.proxy_enabled')
SAVED_PXTYPE=$(printf '%s' "$CURL_BODY" | jq -r '.connection.proxy_type')
SAVED_PXHOST=$(printf '%s' "$CURL_BODY" | jq -r '.connection.proxy_host')
SAVED_PXPORT=$(printf '%s' "$CURL_BODY" | jq -r '.connection.proxy_port')

# Round-trip the readable fields + PATCH the write-only password in one go.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"proxy_enabled":true,"proxy_type":"http","proxy_host":"proxy.example","proxy_port":8080,"proxy_auth_enabled":true,"proxy_user":"alice","proxy_password":"s3cret"}}' \
	"$API/preferences"
_assert_status 200 "PATCH proxy (incl. write-only password) → 200"
_assert_json_eq '.connection.proxy_enabled' true 'proxy_enabled=true in response'
_assert_json_eq '.connection.proxy_type' http 'proxy_type="http" in response'
_assert_json_eq '.connection.proxy_host' proxy.example 'proxy_host set in response'
_assert_json_eq '.connection.proxy_port' 8080 'proxy_port=8080 in response'
_assert_json_eq '.connection.proxy_user' alice 'proxy_user set in response'
_assert_json_eq '(.connection|has("proxy_password"))' false 'proxy_password still absent after PATCH (write-only)'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.proxy_host' proxy.example 'proxy_host persisted (no stale GET)'
_assert_json_eq '.connection.proxy_port' 8080 'proxy_port persisted'

# proxy_type outside the enum → 400, and the pre-#655 wire int is no
# longer accepted either.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"proxy_type":"telepathy"}}' "$API/preferences"
_assert_status 400 "PATCH proxy_type unknown enum value → 400"
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"proxy_type":2}}' "$API/preferences"
_assert_status 400 "PATCH proxy_type as a raw wire int → 400 (#655)"

# Restore proxy readable fields (password left as-is — write-only).
# proxy_type is omitted when it came back empty: that is CProxyType
# PROXY_NONE (-1), which has no enum string and is not settable (#655).
if [ -n "$SAVED_PXTYPE" ]; then
	RESTORE_PXTYPE="\"proxy_type\":\"$SAVED_PXTYPE\","
else
	RESTORE_PXTYPE=""
fi
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"connection\":{\"proxy_enabled\":$SAVED_PXEN,$RESTORE_PXTYPE\"proxy_host\":\"$SAVED_PXHOST\",\"proxy_port\":$SAVED_PXPORT}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore proxy fields) → 200"

# --- Nested remote_controls (#655): round-trip through the sub-objects. ---
# The retired webserver sub-object is accepted beside a writable one and
# ignored, without blocking the writable change.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_API_BIND=$(printf '%s' "$CURL_BODY" | jq -r '.remote_controls.amuleapi.bind_address')

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"remote_controls":{"webserver":{"port":4712,"refresh_seconds":123},"amuleapi":{"bind_address":"127.0.0.1"}}}' \
	"$API/preferences"
_assert_status 200 "PATCH nested remote_controls (webserver + amuleapi) → 200"
_assert_json_eq '.remote_controls.webserver.port' 4711 'retired webserver.port ignored in response'
_assert_json_eq '.remote_controls.webserver.refresh_seconds' 120 'retired webserver.refresh_seconds ignored in response'
_assert_json_eq '.remote_controls.amuleapi.bind_address' 127.0.0.1 'amuleapi.bind_address set in response'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.remote_controls.webserver.port' 4711 'retired webserver.port still fixed on GET'
_assert_json_eq '.remote_controls.amuleapi.bind_address' 127.0.0.1 'amuleapi.bind_address persisted'

# A body naming only retired fields, passwords included, is an accepted no-op.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"remote_controls":{"webserver":{"enabled":true,"password":"x","guest_password":"y"}}}' \
	"$API/preferences"
_assert_status 200 "PATCH only retired remote_controls.webserver fields → 200"
_assert_json_eq '.remote_controls.webserver.enabled' false 'retired webserver.enabled ignored'
_assert_json_eq '.remote_controls.webserver.password | type' null 'retired webserver.password not emitted'

# The flat remote_controls keys are not a write path — they are simply
# unknown fields, so a body carrying only those changes nothing.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"remote_controls":{"webserver_port":9999}}' "$API/preferences"
_assert_status 400 "PATCH flat remote_controls.webserver_port → 400 (no known fields, #655)"

# A sub-object that is not an object is rejected, like the categories are.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"remote_controls":{"webserver":"nope"}}' "$API/preferences"
_assert_status 400 "PATCH remote_controls.webserver non-object → 400"

# amuleapi's own passwords stay owned by PATCH /auth/passwords, now under
# the nested key.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"remote_controls":{"amuleapi":{"password":"nope"}}}' "$API/preferences"
_assert_status 400 "PATCH remote_controls.amuleapi.password → 400 (managed via /auth/passwords)"

# Restore.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"remote_controls\":{\"amuleapi\":{\"bind_address\":\"$SAVED_API_BIND\"}}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore remote_controls fields) → 200"

# --- P2P-router UPnP: readable, round-trip, read-only capability. --------
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.connection.upnp_supported|type)' boolean 'connection.upnp_supported is bool'
_assert_json_eq '(.connection.upnp_enabled|type)'   boolean 'connection.upnp_enabled is bool'
_assert_json_eq '(.connection.upnp_control_point_port|type)'  number  'connection.upnp_control_point_port is numeric'
SAVED_UPNPEN=$(printf '%s' "$CURL_BODY" | jq -r '.connection.upnp_enabled')
SAVED_UPNPPORT=$(printf '%s' "$CURL_BODY" | jq -r '.connection.upnp_control_point_port')
SAVED_UPNPAVAIL=$(printf '%s' "$CURL_BODY" | jq -r '.connection.upnp_supported')
UPNP_TOGGLE=$([ "$SAVED_UPNPEN" = "true" ] && echo false || echo true)
AVAIL_FLIP=$([ "$SAVED_UPNPAVAIL" = "true" ] && echo false || echo true)
# Round-trip the two settable fields, and include the read-only capability in
# the same body to prove it is ignored (response reflects the daemon, not us).
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"connection\":{\"upnp_enabled\":$UPNP_TOGGLE,\"upnp_control_point_port\":51234,\"upnp_supported\":$AVAIL_FLIP}}" \
	"$API/preferences"
_assert_status 200 "PATCH upnp_enabled + upnp_control_point_port (+ ignored upnp_supported) → 200"
_assert_json_eq '.connection.upnp_enabled' "$UPNP_TOGGLE" 'upnp_enabled toggled in response'
_assert_json_eq '.connection.upnp_control_point_port' 51234 'upnp_control_point_port=51234 in response'
_assert_json_eq '.connection.upnp_supported' "$SAVED_UPNPAVAIL" 'upnp_supported unchanged (read-only, reflects daemon)'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.upnp_enabled' "$UPNP_TOGGLE" 'upnp_enabled persisted (no stale GET)'
_assert_json_eq '.connection.upnp_control_point_port' 51234 'upnp_control_point_port persisted'
# Restore.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"connection\":{\"upnp_enabled\":$SAVED_UPNPEN,\"upnp_control_point_port\":$SAVED_UPNPPORT}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore UPnP fields) → 200"

# Wrong type: a string field given a number, and a bool field given a string → 400.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"files":{"ffprobe_path":42}}' "$API/preferences"
_assert_status 400 "PATCH files.ffprobe_path as number → 400"
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"security":{"reject_spoofed_source_ips":"maybe"}}' "$API/preferences"
_assert_status 400 "PATCH security.reject_spoofed_source_ips as string → 400"

# Restore the newly-wired fields we touched.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"media_metadata_enabled\":$SAVED_MM,\"ffprobe_path\":\"$SAVED_FFPROBE\"},\"security\":{\"reject_spoofed_source_ips\":$SAVED_PARANOID},\"online_signature\":{\"update_frequency_seconds\":$SAVED_OSFREQ},\"connection\":{\"bind_interface\":\"$SAVED_IFACE\"}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore newly-wired fields) → 200"

# --- 6. Restore pre-mutation state. --------------------------------
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d "{\"connection\":{\"max_upload_kibibytes_per_second\":$SAVED_MAX_UPLOAD,\"autoconnect\":$SAVED_AUTOCONNECT}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore pre-mutation state) → 200"
_assert_json_eq '.connection.max_upload_kibibytes_per_second' "$SAVED_MAX_UPLOAD" \
	'restored max_upload_kibibytes_per_second to saved value'
_assert_json_eq '.connection.autoconnect' "$SAVED_AUTOCONNECT" \
	'restored autoconnect to saved value'

# --- advanced intervals round-trip exactly (#1159 section 5). ---------
#
# The core stores whole minutes and its accessors multiply by 60000, so EC
# carries milliseconds that are always a multiple of 60000. The API fields
# speak whole minutes, so what goes in comes back rather than being snapped to
# a multiple of 60000 underneath.
# The probe values sit INSIDE each field's supported range and are not the
# range's own endpoints, so they prove the value is carried rather than snapped
# to a bound: LoadAllItems() clamps kad_reask to 30..60 and source_reask to
# 15..60 at the next daemon start, and 7 -- what this loop used to send -- is
# below both (#1174).
for FIELD_PROBE in "kad_source_reask_minutes 31" "source_reask_minutes 16"; do
	set -- $FIELD_PROBE
	FIELD=$1
	VALUE=$2
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
		-H "Content-Type: application/json" \
		-d "{\"advanced\":{\"$FIELD\":$VALUE}}" "$API/preferences"
	_assert_status 200 "PATCH advanced.$FIELD=$VALUE -> 200"
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq ".advanced.$FIELD" "$VALUE" "advanced.$FIELD reads back what was written"
done

# One minute used to be a 200 that the daemon threw away at the next start --
# LoadAllItems() clamps this field up to 30. The old assertion here checked the
# right property (a small value is not truncated to 0 by the ms->minutes
# conversion) with a probe outside the core's range, so it passed on a value
# the daemon would not keep. Below the floor is a 400 now (#1174).
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"advanced":{"kad_source_reask_minutes":1}}' "$API/preferences"
_assert_status 400 "PATCH advanced.kad_source_reask_minutes=1 -> 400 (below the 30 floor)"
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.advanced.kad_source_reask_minutes' 31 "the rejected write left the previous value alone"

# --- online_signature.update_frequency_seconds is bounded (#1159 section 4).
#
# The schema declared the full uint32 range while CPreferences::SetOSUpdate
# takes a uint16, so anything above 65535 wrapped on the way in: 86400 (daily)
# became 20864, the PATCH reported success, and the following GET showed the
# rewritten value. A rejected write is recoverable; a silently rewritten one is
# not, because the client has no way to know it happened.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"online_signature":{"update_frequency_seconds":86400}}' \
	"$API/preferences"
_assert_status 400 "PATCH online_signature.update_frequency_seconds=86400 -> 400 (would wrap to 20864)"

# The boundary itself is still accepted.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"online_signature":{"update_frequency_seconds":65535}}' \
	"$API/preferences"
_assert_status 200 "PATCH online_signature.update_frequency_seconds=65535 -> 200"

# Saved before the boundary sweep below, which leaves every field it touches on
# an endpoint. Restored with the rest at the end of the file.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_WRITEBUDGET=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.write_buffer_limit_mebibytes')
SAVED_FILEBUF=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.file_buffer_bytes')
SAVED_ULQUEUE=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.max_upload_queue_client_count')
SAVED_CONN5=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.max_new_connections_per_5_seconds')
SAVED_KADSEARCH=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.kad_max_concurrent_source_search_count')
SAVED_SERVEDBUDDIES=$(printf '%s' "$CURL_BODY" | jq -r '.advanced.kad_max_served_buddies')
_assert_json_eq '.advanced.kad_max_served_buddies_supported' true \
	'advanced.kad_max_served_buddies_supported is true on a current daemon'
SAVED_MAXUL=$(printf '%s' "$CURL_BODY" | jq -r '.connection.max_upload_kibibytes_per_second')
SAVED_MAXDL=$(printf '%s' "$CURL_BODY" | jq -r '.connection.max_download_kibibytes_per_second')

# --- #1174: every numeric domain that is narrower than its type. ---
#
# Each row was measured against a live daemon before the bounds landed: the
# write was a 200 and the value came back changed, by integer division, by a
# uint8/uint16 wrap, or by a clamp that does not run until the next start.
# Appended at the end of the file on purpose -- the sections here share one
# daemon, and these leave preferences at their boundary values.
#
# reject: the value, and what the daemon used to turn it into.
for CASE in \
	"files shared_file_reverify_days -1 invalid_unsigned" \
	"files shared_file_reverify_days 3651 exceeds_supported_interval" \
	"files shared_file_reverify_days 4294967296 uint32_overflow" \
	"files shared_file_reverify_days 1.5 fractional_days" \
	"advanced write_buffer_limit_mebibytes 0 below_minimum" \
	"advanced write_buffer_limit_mebibytes 1025 above_maximum" \
	"advanced file_buffer_bytes 4000000 150000_uint8_wrap" \
	"advanced file_buffer_bytes 14999 0_divided_away" \
	"advanced file_buffer_bytes 20000 15000_truncated_to_the_step" \
	"advanced max_upload_queue_client_count 30000 4400_uint8_wrap" \
	"advanced max_upload_queue_client_count 250 200_truncated_to_the_step" \
	"advanced max_new_connections_per_5_seconds 70000 4464_uint16_wrap" \
	"advanced kad_max_concurrent_source_search_count 100000 34464_uint16_wrap" \
	"advanced kad_max_concurrent_source_search_count 1 5_clamped_at_next_start" \
	"advanced source_reask_minutes 7 15_clamped_at_next_start" \
	"advanced kad_max_served_buddies 3 below_minimum" \
	"advanced kad_max_served_buddies 17 above_maximum" \
	; do
	set -- $CASE
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
		-H "Content-Type: application/json" \
		-d "{\"$1\":{\"$2\":$3}}" "$API/preferences"
	_assert_status 400 "PATCH $1.$2=$3 -> 400 (was silently $4)"
done

# The 400 body names which bound was hit and by what unit -- "out of range"
# alone leaves a caller guessing which end and, for a step, why an in-range
# value was refused. Assert the message for one range case and one step case.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"tcp_port":99999}}' "$API/preferences"
_assert_json_eq '.error.message | contains("(1-65532)")' true \
	"tcp_port 400 names the range in the message"
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"advanced":{"file_buffer_bytes":20000}}' "$API/preferences"
_assert_json_eq '.error.message | contains("multiple of 15000")' true \
	"file_buffer_bytes 400 names the step in the message"

# A fractional value is refused, not floored. Every numeric preference routes
# through the same uint setter, so this was open on all of them: the value was
# truncated at the cast and stored, under an error string that already said
# "non-negative integer". Two cases, because the step modulo is not a substitute
# for an integrality check -- it runs on the already-truncated value, so a
# stepped field whose floor lands on a valid step passed it, and an unstepped
# field never reaches it at all.
for CASE in \
	"advanced max_upload_queue_client_count 100.5 stepped-floor-is-a-valid-step" \
	"connection tcp_port 4662.5 unstepped-skips-the-modulo" \
	; do
	set -- $CASE
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
		-H "Content-Type: application/json" \
		-d "{\"$1\":{\"$2\":$3}}" "$API/preferences"
	_assert_status 400 "PATCH $1.$2=$3 -> 400 ($4)"
	_assert_json_eq '.error.message | contains("non-negative integer")' true \
		"$1.$2 fractional 400 says non-negative integer"
done

# accept: the domain's own endpoints, which must round-trip untouched. A bound
# that rejects its own boundary is the failure mode this half guards.
for CASE in \
	"files shared_file_reverify_days 7" \
	"files shared_file_reverify_days 3650" \
	"files shared_file_reverify_days 0" \
	"advanced write_buffer_limit_mebibytes 1" \
	"advanced write_buffer_limit_mebibytes 16" \
	"advanced write_buffer_limit_mebibytes 128" \
	"advanced write_buffer_limit_mebibytes 1024" \
	"advanced file_buffer_bytes 3825000" \
	"advanced file_buffer_bytes 15000" \
	"advanced file_buffer_bytes 0" \
	"advanced max_upload_queue_client_count 25500" \
	"advanced max_upload_queue_client_count 100" \
	"advanced max_new_connections_per_5_seconds 65535" \
	"advanced kad_max_concurrent_source_search_count 5" \
	"advanced kad_max_concurrent_source_search_count 50" \
	"advanced source_reask_minutes 15" \
	"advanced source_reask_minutes 60" \
	"advanced kad_source_reask_minutes 30" \
	"advanced kad_source_reask_minutes 60" \
	"advanced kad_max_served_buddies 4" \
	"advanced kad_max_served_buddies 16" \
	; do
	set -- $CASE
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
		-H "Content-Type: application/json" \
		-d "{\"$1\":{\"$2\":$3}}" "$API/preferences"
	_assert_status 200 "PATCH $1.$2=$3 -> 200 (domain boundary)"
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq ".$1.$2" "$3" "$1.$2=$3 reads back unchanged"
done

# The cross-field rewrite is documented rather than rejected: a low upload cap
# forces the download cap to 3x (below 4 kB/s) or 4x (below 10). Asserted so
# the documented behaviour has a test, and so a future change to CheckUlDlRatio
# cannot alter it silently.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"connection":{"max_upload_kibibytes_per_second":3,"max_download_kibibytes_per_second":100}}' \
	"$API/preferences"
_assert_status 200 "PATCH max_upload_kibibytes_per_second=3 -> 200"
_assert_json_eq '.connection.max_download_kibibytes_per_second' 9 \
	"a sub-4 kB/s upload cap forces max_download_kibibytes_per_second to 3x, echoed in the PATCH reply"
# --- Restore what the two #1159 probes above changed. --------------
#
# Section 6 restores before those probes run, so the last writes of the script
# used to be its own probe values -- 7 and 1 minutes and a 65535-second
# online-signature interval, left on whatever daemon the suite was pointed at.
# This has to stay the last mutation in the file.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d "{\"advanced\":{\"kad_source_reask_minutes\":$SAVED_KADREASK,\"source_reask_minutes\":$SAVED_SRCREASK,\"write_buffer_limit_mebibytes\":$SAVED_WRITEBUDGET,\"file_buffer_bytes\":$SAVED_FILEBUF,\"max_upload_queue_client_count\":$SAVED_ULQUEUE,\"max_new_connections_per_5_seconds\":$SAVED_CONN5,\"kad_max_concurrent_source_search_count\":$SAVED_KADSEARCH,\"kad_max_served_buddies\":$SAVED_SERVEDBUDDIES},\"connection\":{\"tcp_port\":$SAVED_TCPPORT,\"max_upload_kibibytes_per_second\":$SAVED_MAXUL,\"max_download_kibibytes_per_second\":$SAVED_MAXDL},\"online_signature\":{\"update_frequency_seconds\":$SAVED_OSFREQ}}" \
	"$API/preferences"
_assert_status 200 "PATCH (restore advanced + connection + onlinesig) -> 200"
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.tcp_port' "$SAVED_TCPPORT" \
	'restored connection.tcp_port to the saved value'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.advanced.kad_source_reask_minutes' "$SAVED_KADREASK" \
	'restored advanced.kad_source_reask_minutes to the saved value'
_assert_json_eq '.advanced.source_reask_minutes' "$SAVED_SRCREASK" \
	'restored advanced.source_reask_minutes to the saved value'
_assert_json_eq '.advanced.kad_max_served_buddies' "$SAVED_SERVEDBUDDIES" \
	'restored advanced.kad_max_served_buddies to the saved value'
_assert_json_eq '.online_signature.update_frequency_seconds' "$SAVED_OSFREQ" \
	'restored online_signature.update_frequency_seconds to the saved value'

# --- 7. `geoip.update_now` is POST /geoip/update, not a preferences key (#1189). --
#
# It is an action, so it is a route, not a write-only boolean in this payload.
# Both halves are contract, so both are asserted: the `geoip.update_now` key is
# refused with a message naming the endpoint, and the endpoint exists with the
# right method and auth.
#
# The 202 happy path is deliberately NOT exercised: it makes the daemon fetch
# a real database from db-ip.com, and a smoke suite should not hit a third
# party on every run. Everything up to the fetch is covered here.
#
# Placed after the restore block because none of it mutates anything -- the
# restore has to stay the last *mutation* in this file.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d '{"geoip":{"update_now":true}}' "$API/preferences"
_assert_status 400 "PATCH geoip.update_now -> 400 (it is POST /geoip/update)"
_assert_json_eq '.error.code' bad_request \
	'the refusal carries error.code=bad_request'
_assert_json_eq '(.error.message | test("POST /geoip/update"))' true \
	'the refusal names the endpoint for the action'

_curl "$API/geoip/update"
_assert_status 405 "GET /geoip/update -> 405 (POST only)"
_assert_json_eq '.error.code' method_not_allowed \
	'/geoip/update GET 405 carries error.code=method_not_allowed'

_curl -X POST "$API/geoip/update"
_assert_status 401 "POST /geoip/update without auth -> 401"

# GUEST is not ADMIN: the fetch writes daemon state, so it is admin-only like
# its three sibling update routes.
if [ "$HAVE_GUEST" = "1" ]; then
	_curl -X POST -H "Authorization: Bearer $GUEST_TOKEN" "$API/geoip/update"
	_assert_status 403 "POST /geoip/update as guest -> 403"
else
	echo "    info: no guest pass; /geoip/update admin-gate skipped"
fi

# --- upload_slot_min_kibibytes_per_second has a floor of 1. --------
# The core's setter clamps anything lower up to 1, so without a declared
# minimum a 0 answered 200 and read back as 1 -- exactly the silent
# daemon-side rewrite the schema bounds exist to turn into a 400.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"upload_slot_min_kibibytes_per_second":0}}' "$API/preferences"
_assert_status 400 "PATCH upload_slot_min_kibibytes_per_second=0 -> 400 (below the floor)"
_assert_json_eq '.error.code' bad_request \
	'the below-floor slot value carries error.code=bad_request'

# 1 is the floor itself, so it must still be accepted.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"upload_slot_min_kibibytes_per_second":1}}' "$API/preferences"
_assert_status 200 "PATCH upload_slot_min_kibibytes_per_second=1 -> 200 (the floor is inclusive)"
_assert_json_eq '.connection.upload_slot_min_kibibytes_per_second' 1 \
	'the floor value round-trips unchanged'

# --- remote_controls.external_connections: read-only, never applied. -------
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
EC_BEFORE=$(printf '%s' "$CURL_BODY" | jq -c '.remote_controls.external_connections')
API_PORT=$(printf '%s' "$CURL_BODY" | jq -r '.remote_controls.amuleapi.port')

_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"remote_controls":{"external_connections":{"port":1,"enabled":false}}}' "$API/preferences"
_assert_status 400 'PATCH naming only external_connections fields -> 400'
_assert_json_eq '.error.message | contains("remote_controls.external_connections.")' true \
	'the 400 names the read-only external_connections fields'

# Alongside a writable field, set to its own value, they are ignored rather than rejected.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"remote_controls\":{\"amuleapi\":{\"port\":$API_PORT},\"external_connections\":{\"port\":1,\"enabled\":false,\"password_set\":false}}}" \
	"$API/preferences"
_assert_status 200 'PATCH with external_connections beside a writable field -> 200'
_assert_json_eq '.remote_controls.external_connections | tojson' "$EC_BEFORE" \
	'external_connections unchanged in the PATCH response'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.remote_controls.external_connections | tojson' "$EC_BEFORE" \
	'external_connections unchanged on the next GET'

# --- kad: the repair-hash options are capability-gated. -----------
# This daemon sends both options, so kad.protocol10_supported is true and they round-trip. A
# pre-3.2 daemon sends neither; RefresherTest covers that decode, and the gate is the same one
# 5d exercises for mmap.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.kad.protocol10_supported' true 'kad.protocol10_supported is true on a current daemon'
_assert_json_eq '(.kad.protocol10_enabled|type)' boolean 'kad.protocol10_enabled is bool'
SAVED_KAD10=$(printf '%s' "$CURL_BODY" | jq -r '.kad.protocol10_enabled')
KAD10_TOGGLE=$([ "$SAVED_KAD10" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"kad\":{\"protocol10_enabled\":$KAD10_TOGGLE,\"protocol10_supported\":false}}" \
	"$API/preferences"
_assert_status 200 'PATCH kad.protocol10_enabled on a current daemon -> 200'
_assert_json_eq '.kad.protocol10_enabled' "$KAD10_TOGGLE" 'kad.protocol10_enabled toggled in response'
_assert_json_eq '.kad.protocol10_supported' true 'kad.protocol10_supported read-only (ignored on PATCH)'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.kad.protocol10_enabled' "$KAD10_TOGGLE" 'kad.protocol10_enabled persisted (no stale GET)'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"kad\":{\"protocol10_enabled\":$SAVED_KAD10}}" "$API/preferences" >/dev/null 2>&1

# --- Credential fields are admin-only on GET. ---------------------
# A guest is read-only, not trusted with the operator's MaxMind key, a URL that may carry a token,
# or the proxy user name.
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
SAVED_LICENSE=$(printf '%s' "$CURL_BODY" | jq -c '.geoip.maxmind_license')
SAVED_CUSTOM_URL=$(printf '%s' "$CURL_BODY" | jq -c '.geoip.custom_update_url')
SAVED_PXUSER=$(printf '%s' "$CURL_BODY" | jq -c '.connection.proxy_user')
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"geoip":{"maxmind_license":"LICENSE-KEY-123","custom_update_url":"https://geo.example/db.mmdb?token=T0K3N"},"connection":{"proxy_user":"proxyuser"}}' \
	"$API/preferences"
_assert_status 200 'PATCH credential fields -> 200'
_assert_json_eq '.geoip.maxmind_license' LICENSE-KEY-123 'maxmind_license in the admin PATCH response'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.geoip.maxmind_license' LICENSE-KEY-123 'admin GET returns maxmind_license'
_assert_json_eq '.geoip.custom_update_url' 'https://geo.example/db.mmdb?token=T0K3N' 'admin GET returns custom_update_url'
_assert_json_eq '.connection.proxy_user' proxyuser 'admin GET returns proxy_user'
if [ "$HAVE_GUEST" = "1" ]; then
	_curl -H "Authorization: Bearer $GUEST_TOKEN" "$API/preferences"
	_assert_status 200 'guest GET /preferences -> 200'
	_assert_json_eq '(.geoip|has("maxmind_license"))' false 'guest GET omits geoip.maxmind_license'
	_assert_json_eq '(.geoip|has("custom_update_url"))' false 'guest GET omits geoip.custom_update_url'
	_assert_json_eq '(.connection|has("proxy_user"))' false 'guest GET omits connection.proxy_user'
	_assert_json_eq '(.geoip|has("source"))' true 'guest GET still returns the other geoip fields'
	if printf '%s' "$CURL_BODY" | grep -qE 'LICENSE-KEY-123|T0K3N|proxyuser'; then
		_fail 'guest GET /preferences leaks a credential value'
	else
		_pass 'guest GET /preferences carries no credential value'
	fi
else
	echo "    info: no guest pass; guest credential checks skipped"
fi
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"geoip\":{\"maxmind_license\":$SAVED_LICENSE,\"custom_update_url\":$SAVED_CUSTOM_URL},\"connection\":{\"proxy_user\":$SAVED_PXUSER}}" \
	"$API/preferences" >/dev/null 2>&1

# --- Accelerated eD2k publication: a by-value bool, on by default. ---
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.servers.accelerated_publication_enabled|type)' boolean 'servers.accelerated_publication_enabled is boolean'
SAVED_ACCEL=$(printf '%s' "$CURL_BODY" | jq -r '.servers.accelerated_publication_enabled')
ACCEL_TOGGLE=$([ "$SAVED_ACCEL" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"servers\":{\"accelerated_publication_enabled\":$ACCEL_TOGGLE}}" "$API/preferences"
_assert_status 200 'PATCH servers.accelerated_publication_enabled -> 200'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.servers.accelerated_publication_enabled' "$ACCEL_TOGGLE" 'servers.accelerated_publication_enabled persisted'
# A PATCH without the key leaves it alone.
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"servers":{"dead_server_retry_count":4}}' "$API/preferences"
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.servers.accelerated_publication_enabled' "$ACCEL_TOGGLE" 'unrelated servers PATCH keeps accelerated_publication_enabled'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"servers\":{\"accelerated_publication_enabled\":$SAVED_ACCEL,\"dead_server_retry_count\":$SAVED_RETRIES}}" \
	"$API/preferences" >/dev/null 2>&1

# --- files.media_metadata_available: a read-only daemon capability. ---
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.files.media_metadata_available|type)' boolean 'files.media_metadata_available is boolean'
SAVED_AVAILABLE=$(printf '%s' "$CURL_BODY" | jq -r '.files.media_metadata_available')
SAVED_MM2=$(printf '%s' "$CURL_BODY" | jq -r '.files.media_metadata_enabled')
FLIPPED_AVAILABLE=$([ "$SAVED_AVAILABLE" = "true" ] && echo false || echo true)
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"files\":{\"media_metadata_enabled\":$SAVED_MM2,\"media_metadata_available\":$FLIPPED_AVAILABLE}}" \
	"$API/preferences"
_assert_status 200 'PATCH with read-only files.media_metadata_available -> 200'
_assert_json_eq '.files.media_metadata_available' "$SAVED_AVAILABLE" 'files.media_metadata_available ignored on PATCH'

# --- advanced.debug_categories_enabled: replaced as a whole, no restart. ---
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.advanced.debug_categories_supported|type)' boolean 'advanced.debug_categories_supported is boolean'
_assert_json_eq '(.advanced.verbose_logging_logfile_only|type)' boolean 'advanced.verbose_logging_logfile_only is boolean'
SAVED_DEBUG=$(printf '%s' "$CURL_BODY" | jq -c '{debug_categories_enabled:.advanced.debug_categories_enabled,verbose_logging_logfile_only:.advanced.verbose_logging_logfile_only}')
if [ "$(printf '%s' "$CURL_BODY" | jq -r '.advanced.debug_categories_supported')" = "true" ]; then
	_assert_json_eq '(.advanced.debug_categories|type)' array 'advanced.debug_categories is an array'
	_assert_json_eq '(.advanced.debug_categories_enabled|type)' array 'advanced.debug_categories_enabled is an array'
	DEBUG_RESTORE="{\"advanced\":$SAVED_DEBUG}"
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"advanced":{"debug_categories_enabled":["Hasher","General"],"verbose_logging_logfile_only":true}}' \
		"$API/preferences"
	_assert_status 200 'PATCH advanced.debug_categories_enabled -> 200'
	_assert_json_eq '.advanced.debug_categories_enabled|sort|join(",")' 'General,Hasher' 'debug_categories_enabled reads back the new set'
	_assert_json_eq '.advanced.verbose_logging_logfile_only' true 'verbose_logging_logfile_only reads back true'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"advanced":{"debug_categories_enabled":["No Such Category"]}}' "$API/preferences"
	_assert_status 400 'PATCH with an unknown debug category -> 400'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"advanced":{"debug_categories_enabled":[]}}' "$API/preferences"
	_assert_status 200 'PATCH an empty debug_categories_enabled -> 200'
	_assert_json_eq '.advanced.debug_categories_enabled|length' 0 'an empty set disables every category'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "$DEBUG_RESTORE" "$API/preferences"
	_assert_status 200 'restored the debug settings'
	DEBUG_RESTORE=
else
	_assert_json_eq '.advanced.debug_categories' null 'advanced.debug_categories is null without support'
	_assert_json_eq '.advanced.debug_categories_enabled' null 'advanced.debug_categories_enabled is null without support'
fi

# --- Line capacities round-trip and keep the GUI range. ----------
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.connection.download_capacity_kibibytes_per_second|type)' number 'download_capacity_kibibytes_per_second is a number'
_assert_json_eq '(.connection.upload_capacity_kibibytes_per_second|type)' number 'upload_capacity_kibibytes_per_second is a number'
SAVED_DLCAP=$(printf '%s' "$CURL_BODY" | jq -r '.connection.download_capacity_kibibytes_per_second')
SAVED_ULCAP=$(printf '%s' "$CURL_BODY" | jq -r '.connection.upload_capacity_kibibytes_per_second')
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"download_capacity_kibibytes_per_second":4321,"upload_capacity_kibibytes_per_second":1234}}' \
	"$API/preferences"
_assert_status 200 'PATCH both line capacities -> 200'
_assert_json_eq '.connection.download_capacity_kibibytes_per_second' 4321 'download capacity echoed in the PATCH reply'
_assert_json_eq '.connection.upload_capacity_kibibytes_per_second' 1234 'upload capacity echoed in the PATCH reply'
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '.connection.download_capacity_kibibytes_per_second' 4321 'download capacity persisted (no stale GET)'
_assert_json_eq '.connection.upload_capacity_kibibytes_per_second' 1234 'upload capacity persisted (no stale GET)'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"upload_capacity_kibibytes_per_second":2}}' "$API/preferences"
_assert_status 400 'PATCH upload_capacity_kibibytes_per_second=2 -> 400 (below the floor)'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d '{"connection":{"download_capacity_kibibytes_per_second":1000001}}' "$API/preferences"
_assert_status 400 'PATCH download_capacity_kibibytes_per_second=1000001 -> 400 (above the ceiling)'
_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
	-d "{\"connection\":{\"download_capacity_kibibytes_per_second\":$SAVED_DLCAP,\"upload_capacity_kibibytes_per_second\":$SAVED_ULCAP}}" \
	"$API/preferences"
_assert_status 200 'restored the line capacities'

# --- IPv6 settings: round trip with support, null and 409 without. ---
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.connection.ipv6_supported|type)' boolean 'connection.ipv6_supported is boolean'
if [ "$(printf '%s' "$CURL_BODY" | jq -r '.connection.ipv6_supported')" = "true" ]; then
	_assert_json_eq '.connection.ip_versions | . == "ipv4_only" or . == "ipv4_and_ipv6"' true 'connection.ip_versions is a known value'
	_assert_json_eq '.connection.ipv6_advertising | . == "when_verified" or . == "always" or . == "never"' true 'connection.ipv6_advertising is a known value'
	IPV6_RESTORE=$(printf '%s' "$CURL_BODY" | jq -c '{connection:{ip_versions:.connection.ip_versions,ipv6_advertising:.connection.ipv6_advertising}}')
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ip_versions":"ipv4_and_ipv6","ipv6_advertising":"never","ipv6_supported":false}}' \
		"$API/preferences"
	_assert_status 200 'PATCH ip_versions + ipv6_advertising (+ ignored ipv6_supported) -> 200'
	_assert_json_eq '.connection.ip_versions' ipv4_and_ipv6 'ip_versions echoed in the PATCH reply'
	_assert_json_eq '.connection.ipv6_advertising' never 'ipv6_advertising echoed in the PATCH reply'
	_assert_json_eq '.connection.ipv6_supported' true 'ipv6_supported read-only (ignored on PATCH)'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ip_versions":"ipv4_only","ipv6_advertising":"always"}}' "$API/preferences"
	_assert_status 200 'PATCH ip_versions=ipv4_only + ipv6_advertising=always -> 200'
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq '.connection.ip_versions' ipv4_only 'ip_versions persisted (no stale GET)'
	_assert_json_eq '.connection.ipv6_advertising' always 'ipv6_advertising persisted (no stale GET)'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ipv6_advertising":"sometimes"}}' "$API/preferences"
	_assert_status 400 'PATCH an unknown ipv6_advertising value -> 400'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ip_versions":null}}' "$API/preferences"
	_assert_status 400 'PATCH ip_versions=null with support -> 400'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "$IPV6_RESTORE" "$API/preferences"
	_assert_status 200 'restored the IPv6 settings'
	IPV6_RESTORE=
else
	_assert_json_eq '.connection.ip_versions' null 'connection.ip_versions is null without support'
	_assert_json_eq '.connection.ipv6_advertising' null 'connection.ipv6_advertising is null without support'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ipv6_advertising":"always"}}' "$API/preferences"
	_assert_status 409 'PATCH ipv6_advertising without support -> 409'
	_assert_json_eq '.error.code' option_not_supported 'the 409 says option_not_supported'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ip_versions":"ipv4_and_ipv6"}}' "$API/preferences"
	_assert_status 409 'PATCH ip_versions without support -> 409'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"ip_versions":null,"ipv6_advertising":null}}' "$API/preferences"
	_assert_status 200 'PATCH the nulls back unchanged -> 200 (read-modify-write)'
	_assert_json_eq '.connection.ip_versions' null 'ip_versions still null'
fi

# --- NAT traversal: transport round trip with support, null and 409 without. ---
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.connection.natt_supported|type)' boolean 'connection.natt_supported is boolean'
_assert_json_eq '(.connection.natt_utp_supported|type)' boolean 'connection.natt_utp_supported is boolean'
_assert_json_eq '(.connection.natt_quic_supported|type)' boolean 'connection.natt_quic_supported is boolean'
if [ "$(printf '%s' "$CURL_BODY" | jq -r '.connection.natt_supported')" = "true" ]; then
	_assert_json_eq '.connection.natt_preferred_transport | . == "quic" or . == "utp"' true 'connection.natt_preferred_transport is a known value'
	_assert_json_eq '.connection.natt_utp_supported or .connection.natt_quic_supported' true 'a NAT-T daemon has a transport'
	NATT_RESTORE=$(printf '%s' "$CURL_BODY" | jq -c '{connection:{natt_preferred_transport:.connection.natt_preferred_transport}}')
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"natt_preferred_transport":"utp","natt_supported":false}}' "$API/preferences"
	_assert_status 200 'PATCH natt_preferred_transport=utp (+ ignored natt_supported) -> 200'
	_assert_json_eq '.connection.natt_preferred_transport' utp 'natt_preferred_transport echoed in the PATCH reply'
	_assert_json_eq '.connection.natt_supported' true 'natt_supported read-only (ignored on PATCH)'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"natt_preferred_transport":"quic"}}' "$API/preferences"
	_assert_status 200 'PATCH natt_preferred_transport=quic -> 200'
	_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
	_assert_json_eq '.connection.natt_preferred_transport' quic 'natt_preferred_transport persisted (no stale GET)'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"natt_preferred_transport":"tcp"}}' "$API/preferences"
	_assert_status 400 'PATCH an unknown natt_preferred_transport value -> 400'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "$NATT_RESTORE" "$API/preferences"
	_assert_status 200 'restored the NAT-T transport'
	NATT_RESTORE=
else
	_assert_json_eq '.connection.natt_preferred_transport' null 'connection.natt_preferred_transport is null without support'
	_assert_json_eq '.connection.natt_utp_supported or .connection.natt_quic_supported' false 'no transport without NAT-T'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"natt_preferred_transport":"utp"}}' "$API/preferences"
	_assert_status 409 'PATCH natt_preferred_transport without support -> 409'
	_assert_json_eq '.error.code' option_not_supported 'the 409 says option_not_supported'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"connection":{"natt_preferred_transport":null}}' "$API/preferences"
	_assert_status 200 'PATCH the null back unchanged -> 200 (read-modify-write)'
fi

# --- Log level: round trip, verbose_logging derived, 400 on an unknown level. ---
_curl -H "Authorization: Bearer $ADMIN_TOKEN" "$API/preferences"
_assert_json_eq '(.advanced.log_level_supported|type)' boolean 'advanced.log_level_supported is boolean'
if [ "$(printf '%s' "$CURL_BODY" | jq -r '.advanced.log_level_supported')" = "true" ]; then
	_assert_json_eq '.advanced.verbose_logging == (.advanced.log_level == "debug")' true 'verbose_logging matches log_level'
	LOG_LEVEL_RESTORE=$(printf '%s' "$CURL_BODY" | jq -c '{advanced:{log_level:.advanced.log_level}}')
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"advanced":{"log_level":"warn"}}' "$API/preferences"
	_assert_status 200 'PATCH log_level=warn -> 200'
	_assert_json_eq '.advanced.log_level' warn 'log_level reads back warn'
	_assert_json_eq '.advanced.verbose_logging' false 'verbose_logging is false at warn'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"advanced":{"verbose_logging":true}}' "$API/preferences"
	_assert_status 200 'PATCH verbose_logging=true -> 200'
	_assert_json_eq '.advanced.log_level' debug 'verbose_logging=true sets debug'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d '{"advanced":{"log_level":"trace"}}' "$API/preferences"
	_assert_status 400 'PATCH an unknown log_level -> 400'
	_curl -X PATCH -H "Authorization: Bearer $ADMIN_TOKEN" -H "Content-Type: application/json" \
		-d "$LOG_LEVEL_RESTORE" "$API/preferences"
	_assert_status 200 'restored the log level'
	LOG_LEVEL_RESTORE=
else
	_assert_json_eq '.advanced.log_level' null 'advanced.log_level is null without support'
fi

# --- Summary. -----------------------------------------------------
_summary
