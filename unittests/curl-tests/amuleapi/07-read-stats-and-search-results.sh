#!/usr/bin/env bash
#
# amuleapi 07-read-stats-and-search-results — /stats/tree, /stats/graphs/{graph}, /search/{id}/results.
# /stats/tree is a recursive structure; /stats/graphs is a time-series with
# per-graph path-param + ?width=N tailing; /search/{id}/results is read-only
# (POST /search is covered in 19-search).

set -u
set -o pipefail

. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

_preflight

echo "amuleapi 07-read-stats-and-search-results smoke @ $HOST"

TOKEN=$(_login "$ADMIN_PASS")
[ -n "$TOKEN" ] || _die "login failed"

# Wait for the refresher to populate the cache (3 new EC roundtrips
# plus the existing tick, so the first full snapshot lands by tick 2).
sleep 4

# A search to address. Every search-scoped path names its id, so this
# script starts one explicitly; these paths have no implicit default.
_curl -X POST -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' \
	-d '{"query":"amuleapi-phase07","type":"local"}' "$API/search"
SID=$(printf '%s' "$CURL_BODY" | jq -r '.search_id // empty')
[ -n "$SID" ] || _die "POST /search returned no search_id"

# --- 1. Auth gate. -------------------------------------------------
for ep in stats/tree stats/graphs/download_speed "search/$SID/results"; do
	_curl "$API/$ep"
	_assert_status 401 "GET /$ep (no creds) → 401"
done

# --- 2. /stats/tree shape. -----------------------------------------
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/tree"
_assert_status 200 "GET /stats/tree → 200"
_assert_json_eq '.nodes | type'            array  '/stats/tree .nodes is array'
# amuled's stats tree always has at least Uptime + Transfer + Connection
# at the top level — assert a non-empty `nodes` and a labeled first
# entry rather than pinning specific text (locale-dependent).
_assert_json_eq '.nodes | length > 0'      true   '/stats/tree has at least one top-level node'
_assert_json_eq '.nodes[0].label | type'   string '/stats/tree first node has a label'
_assert_json_eq '.nodes[0].values | type'  array  '/stats/tree first node has a values array'
_assert_json_eq '.nodes[0].children | type' array '/stats/tree first node has a children array'
# Typed values: labels are English "%s" templates, values carry the raw typed
# data (integer/bytes/time/…), so the payload is locale-independent. Assert at
# least one typed value exists and every value type is from the known set.
_assert_json_eq '[.. | .values? // empty | .[]?] | length > 0' true \
	'/stats/tree carries at least one typed value'
_assert_json_eq '([.. | .values? // empty | .[]? | .type] | unique)
	- ["integer","bytes","time","speed","string","double"]
	| length == 0' true '/stats/tree value types are all from the known set'
# Stable machine keys: locale-independent identifiers on the fixed skeleton
# nodes, safe to pin (unlike labels). Uptime is always the first node.
_assert_json_eq '.nodes[0].key' uptime '/stats/tree first node key is "uptime"'
_assert_json_eq '[.. | objects | select(has("key")) | .key] as $k
	| (["ul_dl_ratio","download_data","servers_working"] | all(($k | index(.)) != null))' \
	true '/stats/tree carries the expected stable keys'
_assert_json_eq '[.nodes[] | select(.key == "kad_buddies" or .key == "kad_receiver_keys" or .key == "nat_traversal")] | length' \
	0 '/stats/tree keeps the developer counters off the top level'
_assert_json_eq '[.nodes[] | select(.key == "diagnostics") | .children[].key] | .[0:2] | join(" ")' \
	'kad_buddies kad_receiver_keys' '/stats/tree puts the developer counters under diagnostics'
_assert_json_eq '[.nodes[] | select(.key == "diagnostics") | .children[] | select(.key == "kad_buddies") | .children[].key] | join(" ")' \
	'kad_buddies_serving kad_buddies_own' '/stats/tree groups the Kad buddy rows by role'
# The IPv6 data rows and the IPv6 diagnostics both exist only in ENABLE_IPV6 builds.
if [ "$(printf '%s' "$CURL_BODY" | jq '[.. | objects | select(.key? == "upload_ipv6_data")] | length')" != 0 ]; then
	_assert_json_eq '[.nodes[] | select(.key == "diagnostics") | .children[] | select(.key == "ipv6") | .children[].key] | join(" ")' \
		'ipv6_dials ipv6_dials_answered ipv6_dials_unanswered ipv6_inbound_hellos ipv6_hellos_with_address ipv6_server_sources_accepted ipv6_server_sources_ignored' \
		'/stats/tree lists the IPv6 diagnostics in an IPv6 build'
else
	_assert_json_eq '[.. | objects | select(.key? == "ipv6")] | length' 0 \
		'/stats/tree has no IPv6 diagnostics without IPv6'
fi
_assert_json_eq '[.nodes[] | select(.key == "diagnostics") | .children[] | select(.key == "source_routes") | .children[].key] | join(" ")' \
	'source_routes_next_route source_routes_fallback_server_route source_routes_fallback_ipv4 source_routes_fallback_ipv6 source_routes_chain_restored source_routes_reached_after_failure source_routes_merge_took_route source_routes_merge_kept_fallback source_routes_origin_gained source_routes_other_host_refused source_routes_other_host_kept_apart' \
	'/stats/tree lists the source route diagnostics'
_assert_json_eq '[.nodes[] | select(.key == "diagnostics") | .children[] | select(.key == "kad_pointer") | .children[].key] | join(" ")' \
	'kad_pointer_reachable kad_pointer_reachable_share kad_pointer_lookups kad_pointer_lookups_found kad_pointer_lookups_missed kad_pointer_lookups_busy kad_pointer_sources_reached' \
	'/stats/tree lists the Kad buddy pointer diagnostics'
_assert_json_eq '[.. | objects | select(.key? == "source_routes_next_route") | .values[0].type] | .[0]' \
	integer '/stats/tree source route counters are integers'
_assert_json_eq '[.. | objects | select(.key? == "publishing_kad") | .children[].key] | join(" ")' \
	'publishing_kad_published publishing_kad_published_share publishing_kad_published_5_nodes publishing_kad_lookups publishing_kad_stores_sent publishing_kad_stores_acknowledged' \
	'/stats/tree lists the Kad publishing diagnostics'
_assert_json_eq '[.. | objects | select(.key? == "publishing_ed2k") | .children[].key] | join(" ")' \
	'publishing_ed2k_offered publishing_ed2k_offered_share publishing_ed2k_offer_lists publishing_ed2k_files_offered' \
	'/stats/tree lists the eD2k publishing diagnostics'
_assert_json_eq '[.nodes[] | select(.key == "diagnostics") | .children[] | select(.key == "source_exchange") | .children[].key] | join(" ")' \
	'source_exchange_requests source_exchange_answered source_exchange_too_soon source_exchange_no_sources source_exchange_unknown_file source_exchange_unsupported source_exchange_sources_sent source_exchange_extended_answers source_exchange_extended_sources source_exchange_lowid_routed_sources' \
	'/stats/tree lists the source exchange diagnostics'
_assert_json_eq '[.. | objects | select(.key? == "publishing_kad_published") | .values[0].type] | .[0]' \
	integer '/stats/tree files published on Kad is an integer'
_assert_json_eq '[.. | objects | select(.key? == "publishing_kad_published_share") | .values[0].type] | .[0]' \
	double '/stats/tree share of files published on Kad is a double'
_assert_json_eq '[.. | objects | select(.key? == "kad_buddies_time_served") | .values[0].type] | .[0]' \
	time '/stats/tree Kad buddy time served is a time value'
_assert_json_eq '[.. | objects | select(.key? == "kad_buddies_relayed_data") | .values[0].type] | .[0]' \
	bytes '/stats/tree Kad buddy relayed data is a byte value'
# Skeleton keys are unique; the dynamic per-client-software rows deliberately
# share a key by kind, so exclude those. Both the leaves (client_version,
# client_os) and the containers that group them (client_versions,
# client_operating_system) repeat: the daemon emits one set per software
# family, so they collide as soon as two families report a breakdown. Only
# the leaves were excluded, which held on a node whose peers were all one
# software and failed the moment a second family appeared.
_assert_json_eq '[.. | objects | select(has("key")) | .key]
	| map(select(. != "client_version" and . != "client_os"
		and . != "client_versions" and . != "client_operating_system"))
	| (length > 0) and (length == (unique | length))' \
	true '/stats/tree skeleton keys are present and unique'
# The ratio node keeps its composite string value for legacy consumers...
_assert_json_eq '[.. | objects | select(.key? == "ul_dl_ratio") | .values[0].type] | .[0]' \
	string '/stats/tree ratio node still carries its composite string value'
# ...and when the daemon can compute it, exposes numeric ratio fields. Absent
# on a freshly-started daemon with no transfer, so assert shape, not presence.
_assert_json_eq '[.. | objects | (.ratio_session, .ratio_total)
	| select(. != null) | type] | all(. == "number")' \
	true '/stats/tree ratio fields, when present, are numbers'
# The window belongs in the key (R11), so there is no wrapping ratio object.
_assert_json_eq '[.. | objects | select(has("ratio"))] | length' 0 \
	'/stats/tree emits no wrapping ratio object'
# label_value: the untranslated version/OS value on per-client-software rows.
# `null` on every other node rather than absent, so the presence test is
# `!= null` -- the key is always there. Assert shape, not presence: it is only
# non-null once peers with version/OS info have connected.
_assert_json_eq '[.. | objects | select(has("label_value")) | .label_value] | all(. == null or type == "string")' \
	true '/stats/tree label_value is a string or null on every node'
# Every node carries the key, so a client can read it without a has() guard.
_assert_json_eq '[.. | objects | select(has("label") and has("values")) | has("label_value")] | all(.)' \
	true '/stats/tree label_value is present on every node, null where there is no datum'
# token: additive locale-independent marker on well-known sentinel string
# values ("never"/"not_available"), and `null` on every other value. Assert the
# non-null tokens are from the known set and always accompany a string value
# (the English value is kept alongside).
_assert_json_eq '([.. | objects | .values? // empty | .[]? | .token | select(. != null)]
	| unique) - ["never","not_available"] | length == 0' \
	true '/stats/tree value tokens are from the known set'
_assert_json_eq '[.. | objects | .values? // empty | .[]? | select(.token != null)
	| (.type == "string" and (.value | type) == "string")] | all(.)' \
	true '/stats/tree value tokens ride on a string value (kept for legacy clients)'
# Same for the two optional value keys: always present, null when there is
# nothing to report.
_assert_json_eq '[.. | objects | .values? // empty | .[]? | (has("token") and has("extra"))] | all(.)' \
	true '/stats/tree values always carry token and extra, null where absent'

# --- 3. /stats/graphs/{graph} — all four named graphs. -------------
for g in download_speed upload_speed connections kad_nodes; do
	_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/$g"
	_assert_status 200 "GET /stats/graphs/$g → 200"
	_assert_json_eq '.graph'                    "$g"  "/stats/graphs/$g reports graph=$g"
	_assert_json_eq '.interval_seconds | type'  number "/stats/graphs/$g interval_seconds is numeric"
	_assert_json_eq '.points | type'            array  "/stats/graphs/$g .points is array"
	_assert_json_eq '.session | type'           object "/stats/graphs/$g .session is object"
	_assert_json_eq '.max_points | type'        number "/stats/graphs/$g max_points is numeric"
	_assert_json_eq '(.points | length) <= .max_points' true \
		"/stats/graphs/$g never returns more points than max_points"
done
# Per-graph unit mapping.
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/download_speed"
_assert_json_eq '.unit' bytes_per_second '/stats/graphs/download_speed reports unit=bytes_per_second'
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/connections"
_assert_json_eq '.unit' count '/stats/graphs/connections reports unit=count'

# Session object: the two byte counters are scaled back from the KiB the
# daemon sends, kad is node-seconds rather than bytes, and duration is what
# turns any of them into an average.
_assert_json_eq '.session | has("downloaded_bytes") and has("uploaded_bytes")
	and has("kad_node_seconds") and has("duration_seconds")' true \
	'/stats/graphs session carries the four corrected fields'
# Past tense, like downloaded_bytes_session / uploaded_bytes_session on the
# client and shared rows: the `session` wrapper scopes the quantity, it does
# not license a second spelling of it.
_assert_json_eq '.session | has("download_bytes") or has("upload_bytes")' false \
	'/stats/graphs session does not report present-tense spellings'
_assert_json_eq '.session | has("kad_bytes")' false \
	'/stats/graphs session does not report a kad_bytes key'

# The connections graph carries the second data blob's two series when the
# daemon reports it; the other graphs never do.
if [ "$(printf '%s' "$CURL_BODY" | jq '.points | length')" -gt 0 ]; then
	_assert_json_eq '[.points[] | has("active_upload_count")] | (all(.) or (any(.) | not))' true \
		'/stats/graphs/connections active_uploads is present on all points or none'
else
	_skip "/stats/graphs/connections has no points yet; per-point shape"
fi
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/download_speed"
_assert_json_eq '[.points[]? | has("active_upload_count")] | any(.) | not' true \
	'/stats/graphs/download_speed never carries the connections-only series'

# --- 3b. ?interval_seconds=N and its validation. ---------------------------
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/download_speed?interval_seconds=10"
_assert_status 200 "GET /stats/graphs/download_speed?interval_seconds=10 → 200"
_assert_json_eq '.interval_seconds' 10 \
	'/stats/graphs?interval_seconds=10 reports the interval it applied'
for bad in 0 3601 abc; do
	_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/download_speed?interval_seconds=$bad"
	_assert_status 400 "GET /stats/graphs/download_speed?interval_seconds=$bad → 400"
	_assert_json_eq '.error.code' bad_request \
		"/stats/graphs?interval_seconds=$bad carries error.code=bad_request"
done

# --- 3c. /stats/tree ?max_client_versions=N and its validation. ----
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/tree?max_client_versions=3"
_assert_status 200 "GET /stats/tree?max_client_versions=3 → 200"
for bad in -1 256 abc; do
	_curl -H "Authorization: Bearer $TOKEN" "$API/stats/tree?max_client_versions=$bad"
	_assert_status 400 "GET /stats/tree?max_client_versions=$bad → 400"
	_assert_json_eq '.error.code' bad_request \
		"/stats/tree?max_client_versions=$bad carries error.code=bad_request"
done

# --- 4. /stats/graphs/{graph} ?width=N tailing. --------------------
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/download_speed?width=5"
_assert_status 200 "GET /stats/graphs/download_speed?width=5 → 200"
_assert_json_eq '.points | length <= 5' true \
	'/stats/graphs/download_speed?width=5 returns ≤5 points'
# One timestamp per point, unix seconds, named `at` (R3). There is no ISO-8601
# twin: formatting is a client concern, and it would cost a key plus its
# value on every point of an array that runs to max_points.
if [ "$(printf '%s' "$CURL_BODY" | jq '.points | length')" -gt 0 ]; then
	_assert_json_eq '.points[0].at | type' number \
		'/stats/graphs/download_speed point.at is numeric (unix seconds)'
	_assert_json_eq '.points[0] | has("t")' false \
		'/stats/graphs point carries no ISO-8601 twin'
	_assert_json_eq '.points[0].value | type' number \
		'/stats/graphs/download_speed point.value is numeric'
else
	_skip "/stats/graphs/download_speed has no points yet; per-point shape"
fi

# --- 5. Unknown graph name → 404. ----------------------------------
_curl -H "Authorization: Bearer $TOKEN" "$API/stats/graphs/bogus"
_assert_status 404 "GET /stats/graphs/bogus → 404"
_assert_json_eq '.error.code' not_found \
	'/stats/graphs/{unknown} carries error.code=not_found'

# --- 6. /search/{id}/results. --------------------------------------
for _ in $(seq 1 20); do
	_curl -H "Authorization: Bearer $TOKEN" "$API/search/$SID/results"
	[ "$(_jq '.results | length')" = "0" ] || break
	sleep 0.25
done
_assert_status 200 "GET /search/{id}/results → 200"
_assert_json_eq '.results | type'  array  '/search/{id}/results .results is array'
_assert_json_eq '.search_id'       "$SID" '/search/{id}/results echoes its search_id'
_assert_json_eq '.query'  amuleapi-phase07 '/search/{id}/results reports its query'
# Tolerant of empty results; a local search on a fresh daemon may find
# nothing. The per-item shape still checks when there is an item.
COUNT=$(printf '%s' "$CURL_BODY" | jq '.results | length')
if [ "$COUNT" -gt 0 ]; then
	_assert_json_eq '.results[0].hash | length' 32 \
		'/search/{id}/results[0].hash is 32-char hex'
	_assert_json_eq '.results[0].name | type'   string \
		'/search/{id}/results[0].name is string'
	_assert_json_eq '.results[0].sources | type' object \
		'/search/{id}/results[0].sources is object'
	_assert_json_eq '.results[0].directory | type' string \
		'/search/{id}/results[0].directory is string'
else
	_missing "/search/{id}/results is empty; per-item shape"
fi

# --- 7. Method gate. -----------------------------------------------
for ep in stats/tree stats/graphs/download_speed "search/$SID/results"; do
	_curl -X DELETE -H "Authorization: Bearer $TOKEN" "$API/$ep"
	_assert_status 405 "DELETE /api/v1/$ep → 405"
done

# --- Summary. -----------------------------------------------------
_summary
