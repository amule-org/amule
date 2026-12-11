#!/usr/bin/env bash
#
# amuleapi 11-downloads-default-filter — /downloads default-filter completed + status
# decode fix.
#
# Three related changes:
#   1. DownloadStatusName at PS_COMPLETE / PS_COMPLETING short-circuits
#      BEFORE the `stopped` check. amuled holds finished downloads in
#      `m_completedDownloads` with EC_TAG_PARTFILE_STOPPED set true;
#      the old decoder reported "paused" for them, masking the
#      completion state. Fix exposes the "completed" wire string the
#      schema documented.
#   2. /downloads list filters status=="completed" entries by default.
#      `m_completedDownloads` is amuled's own awaiting-clear list;
#      surfacing those alongside the active queue confuses consumers.
#      Select a different slice with `?status=active|all|completed`.
#      `include_completed` is not accepted (a boolean cannot express
#      completed-only); sending it is a 400 naming `status=`.
#      The detail endpoint (`GET /downloads/{hash}`) is UNCHANGED —
#      a consumer asking for a specific file by hash gets it
#      regardless of its status.
#   3. `?category_index=` narrows the list to one category (section 6).
#      The category needs a folder in allowed-remote-dirs.dat; without
#      one, section 6 skips itself.
#   4. `last_received_at` is on the list and `sort=last_received_at` orders
#      by it (section 7).
#
# The clear-completed mutations:
#   `POST /downloads_clear_completed`              (bulk-clear, no body)
#   `POST /downloads_clear_completed {"hash":...}` (single-entry clear)
# Both wire to EC_OP_CLEAR_COMPLETED. `DELETE /downloads/{hash}` deletes
# bytes for active and completed entries. See 13-downloads-delete-clear for
# per-entry clear assertions and CompletedFileDeleteIntegrationTest.py for deletion.

set -u
set -o pipefail

. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

_preflight

echo "amuleapi 11-downloads-default-filter smoke @ $HOST"

TOKEN=$(_login "$ADMIN_PASS")
[ -n "$TOKEN" ] || _die "login failed"
sleep 4

# --- 1. Default /downloads — completed entries filtered out. ------
_curl -H "Authorization: Bearer $TOKEN" "$API/downloads"
_assert_status 200 "GET /downloads → 200"
_assert_json_eq '.downloads | type' array '/downloads .downloads is array'

# By definition: no entry in the default response should carry
# status == "completed". This is the contract; smoke pins it
# regardless of the daemon's current download mix.
BOGUS=$(printf '%s' "$CURL_BODY" | jq '[.downloads[].status | select(. == "completed")] | length')
if [ "$BOGUS" = "0" ]; then
	_pass "/downloads default has zero status==\"completed\" entries (filter active)"
else
	_fail "/downloads default filter" \
		"$BOGUS entries with status==completed leaked through the default filter"
fi

DEFAULT_COUNT=$(printf '%s' "$CURL_BODY" | jq '.downloads | length')
echo "    info: /downloads default returned $DEFAULT_COUNT entries (completed filtered)"

# --- 2. ?status=all opt-in. ---------------------------------------
_curl -H "Authorization: Bearer $TOKEN" "$API/downloads?status=all"
_assert_status 200 "GET /downloads?status=all → 200"
_assert_json_eq '.downloads | type' array '/downloads?status=all .downloads is array'

ALL_COUNT=$(printf '%s' "$CURL_BODY" | jq '.downloads | length')
echo "    info: /downloads?status=all returned $ALL_COUNT entries"

# `all` is strictly a superset of the default slice.
if [ "$ALL_COUNT" -ge "$DEFAULT_COUNT" ]; then
	_pass "?status=all returns >= default count ($ALL_COUNT >= $DEFAULT_COUNT)"
else
	_fail "?status=all cardinality" \
		"all count $ALL_COUNT < default count $DEFAULT_COUNT - filter regression"
fi

# If `all` carries at least one entry, its status enum must be from the
# known set (paranoid: the status decoder didn't go off the rails for
# some PS_* code).
if [ "$ALL_COUNT" -gt 0 ]; then
	BOGUS=$(printf '%s' "$CURL_BODY" | jq \
		'[.downloads[].status | select(. != "downloading" and . != "paused" and . != "stopped" and . != "completed" and . != "completing" and . != "hashing" and . != "erroneous" and . != "allocating" and . != "waiting" and . != "insufficient_disk" and . != "unknown")] | length')
	if [ "$BOGUS" = "0" ]; then
		_pass "/downloads?status=all all status values from known enum"
	else
		_fail "/downloads status enum allowlist" \
			"$BOGUS entries have out-of-enum status"
	fi
fi

# --- 3. ?status=active is what the default already does. ----------
_curl -H "Authorization: Bearer $TOKEN" "$API/downloads?status=active"
_assert_status 200 "GET /downloads?status=active → 200"
ACTIVE_COUNT=$(printf '%s' "$CURL_BODY" | jq '.downloads | length')
if [ "$ACTIVE_COUNT" = "$DEFAULT_COUNT" ]; then
	_pass "?status=active matches the default slice ($ACTIVE_COUNT entries)"
else
	_fail "?status=active cardinality" \
		"got $ACTIVE_COUNT entries, expected $DEFAULT_COUNT (default)"
fi
_assert_json_eq '[.downloads[].status | select(. == "completed")] | length' 0 \
	'?status=active has zero status=="completed" entries'

# --- 4. ?status=completed - the slice a boolean could not express. --
#
# This is the third state the collection has, and a boolean could not
# express completed-only on its own.
_curl -H "Authorization: Bearer $TOKEN" "$API/downloads?status=completed"
_assert_status 200 "GET /downloads?status=completed → 200"
_assert_json_eq '.downloads | type' array '/downloads?status=completed .downloads is array'
COMPLETED_COUNT=$(printf '%s' "$CURL_BODY" | jq '.downloads | length')
echo "    info: /downloads?status=completed returned $COMPLETED_COUNT entries"

# Every row in the completed slice must actually be completed.
_assert_json_eq '[.downloads[].status | select(. != "completed")] | length' 0 \
	'?status=completed carries only status=="completed" entries'

# The three slices partition the queue: active + completed == all.
if [ "$((ACTIVE_COUNT + COMPLETED_COUNT))" = "$ALL_COUNT" ]; then
	_pass "active + completed == all ($ACTIVE_COUNT + $COMPLETED_COUNT == $ALL_COUNT)"
else
	_fail "status slices partition the queue" \
		"active $ACTIVE_COUNT + completed $COMPLETED_COUNT != all $ALL_COUNT"
fi

# --- 4b. Rejections. ----------------------------------------------
#
# A value outside the enum is a 400, not a silent fallthrough to the
# default: a typo must not quietly change what the caller gets.
_curl -H "Authorization: Bearer $TOKEN" "$API/downloads?status=bogus"
_assert_status 400 "GET /downloads?status=bogus → 400"
_assert_json_eq '.error.code' bad_request 'status=bogus 400 carries error.code=bad_request'

# include_completed is refused rather than ignored, and the message names
# `status=` so a caller sending it is told where to go.
for v in 1 0 true false; do
	_curl -H "Authorization: Bearer $TOKEN" "$API/downloads?include_completed=$v"
	_assert_status 400 "GET /downloads?include_completed=$v → 400"
done
_assert_json_eq '.error.code' bad_request \
	'include_completed 400 carries error.code=bad_request'
if printf '%s' "$CURL_BODY" | grep -q 'status=active|all|completed'; then
	_pass 'include_completed 400 names status=active|all|completed as the replacement'
else
	_fail 'include_completed 400 message' \
		"message does not name the replacement: $(printf '%s' "$CURL_BODY" | head -c 200)"
fi

# --- 5. Detail endpoint UNCHANGED — serves completed files too. ---
#
# Pick a hash from the completed slice. If at least one entry is
# completed, hitting its detail must still return 200 (consumers
# asking for a specific file shouldn't be filtered).
_curl -H "Authorization: Bearer $TOKEN" "$API/downloads?status=completed"
COMPLETED_HASH=$(printf '%s' "$CURL_BODY" | jq -r \
	'.downloads | first | .hash // empty')
if [ -n "$COMPLETED_HASH" ]; then
	_curl -H "Authorization: Bearer $TOKEN" "$API/downloads/$COMPLETED_HASH"
	_assert_status 200 "GET /downloads/{completed-hash} → 200 (detail not filtered)"
	_assert_json_eq '.status' completed \
		'/downloads/{completed-hash} carries status=completed (decoder fix observable)'
	_assert_json_eq '.hash' "$COMPLETED_HASH" \
		'/downloads/{completed-hash} echoes the requested hash'
else
	echo "    info: no completed downloads in this daemon's queue; detail-not-filtered check skipped"
fi

# --- 6. ?category_index= narrows the list to one category. --------
#
# One download in a new category and one in the default category. The
# category needs a folder the daemon allows (allowed-remote-dirs.dat),
# like 18 and 52; without one this section is skipped.
CAT_DIR=$(_canon "$(mktemp -d -t amuleapi_11_dl_cat.XXXXXX)")
CAT_NAME="11-cat-$$"
HASH_IN=""
HASH_OUT=""
HASH_OLD=""
HASH_NEW=""

_auth() { printf 'Authorization: Bearer %s' "$TOKEN"; }

_cat_cleanup() {
	local h idx
	for h in "$HASH_IN" "$HASH_OUT" "$HASH_OLD" "$HASH_NEW"; do
		[ -n "$h" ] && curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" "$API/downloads/$h"
	done
	idx=$(curl -s --max-time 10 -H "$(_auth)" "$API/categories" 2>/dev/null |
		jq -r --arg n "$CAT_NAME" '[.categories[] | select(.name == $n)][0].index // empty' 2>/dev/null)
	[ -n "$idx" ] && curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" "$API/categories/$idx"
	rm -rf "$CAT_DIR"
}
_on_exit _cat_cleanup

# _add TAG [CATEGORY]: queue an ed2k link nothing else has used; its hash goes in $ADDED.
_add() {
	local link body
	ADDED=$(printf '11 %s %s %s' "$1" "$$" "$RANDOM$RANDOM" | md5sum | cut -d' ' -f1)
	link="ed2k://|file|11-$1-$$.bin|1048576|$ADDED|/"
	body=$(jq -nc --arg l "$link" --arg c "${2:-0}" '{links: [$l], category_index: ($c | tonumber)}')
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" -d "$body" "$API/downloads"
	_assert_status 202 "POST /downloads ($1) -> 202"
}

# _hashes QUERY: the hashes of this section's downloads that /downloads?QUERY lists, sorted.
_hashes() {
	curl -s --max-time 30 -H "$(_auth)" "$API/downloads?$1&limit=1000000000" |
		jq -r '.downloads[] | select(.name | startswith("11-")) | .hash' | sort | tr '\n' ' '
}

_expect_hashes() {
	local want
	want=$(printf '%s\n' $2 | sed '/^$/d' | sort | tr '\n' ' ')
	if [ "$(_hashes "$1")" = "$want" ]; then
		_pass "$3"
	else
		_fail "$3" "expected [$want], found [$(_hashes "$1")]"
	fi
}

_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg n "$CAT_NAME" --arg p "$CAT_DIR" '{name: $n, save_path: $p}')" "$API/categories"
CAT=""
if [ "$CURL_STATUS" = "403" ]; then
	_skip "category_index filter: the daemon does not allow $CAT_DIR as a remote folder"
else
	_assert_status 202 "POST /categories -> 202"
	for _ in $(seq 1 25); do
		CAT=$(curl -s --max-time 10 -H "$(_auth)" "$API/categories" |
			jq -r --arg n "$CAT_NAME" '[.categories[] | select(.name == $n)][0].index // empty')
		[ -n "$CAT" ] && break
		sleep 0.2
	done
	[ -n "$CAT" ] || _die "the category is not in /categories"
fi

if [ -n "$CAT" ]; then
	_add IN "$CAT"
	HASH_IN=$ADDED
	_add OUT
	HASH_OUT=$ADDED
	for _ in $(seq 1 50); do
		[ "$(_hashes "status=all")" = "$(printf '%s\n' "$HASH_IN" "$HASH_OUT" | sort | tr '\n' ' ')" ] && break
		sleep 0.2
	done

	_expect_hashes "status=all" "$HASH_IN $HASH_OUT" "without the filter both are listed"
	_expect_hashes "status=all&category_index=$CAT" "$HASH_IN" \
		"category_index=<index> lists only that category's download"
	_expect_hashes "status=all&category_index=0" "$HASH_OUT" \
		"category_index=0 lists the default category, not everything"
	_expect_hashes "category_index=$CAT" "$HASH_IN" "it combines with the default status"

	# limit=0 leaves only the total, which must count the filtered set.
	_curl -H "$(_auth)" "$API/downloads?status=all&category_index=$CAT&limit=0"
	_assert_json_eq '.total' 1 "total counts the filtered set"

	# An index no category has is a filter that matches nothing, not an error.
	_curl -H "$(_auth)" "$API/downloads?status=all&category_index=254"
	_assert_status 200 "category_index=254, which no category has -> 200"
	_assert_json_eq '.total' 0 "and nothing is listed"
fi

for bad in 256 -1 abc "" 1.5; do
	_curl -H "$(_auth)" "$API/downloads?category_index=$bad"
	_assert_status 400 "category_index=$bad -> 400"
done
_assert_json_eq '.error.code' bad_request "the error code is bad_request"

# --- 7. last_received_at is on the list, and sort=last_received_at orders by it. ---
#
# A download that has not received a block has no stamp, so a daemon with no
# peers reports null for every row. What holds either way: the key is on every
# row, a number or null, the detail says the same, and the sort follows the
# value in both directions (null counts as the oldest).
_add OLD
HASH_OLD=$ADDED
_add NEW
HASH_NEW=$ADDED
for _ in $(seq 1 50); do
	[ "$(curl -s --max-time 10 -H "$(_auth)" "$API/downloads?status=all&limit=1000000000" |
		jq "[.downloads[] | select(.hash == \"$HASH_OLD\" or .hash == \"$HASH_NEW\")] | length")" = 2 ] && break
	sleep 0.2
done

_curl -H "$(_auth)" "$API/downloads?status=all&limit=1000000000"
_assert_json_eq '[.downloads[] | select(has("last_received_at") | not)] | length' 0 \
	"every row carries last_received_at"
_assert_json_eq '[.downloads[] | .last_received_at | type | select(. != "number" and . != "null")] | length' 0 \
	"last_received_at is a number or null"
_assert_json_eq '[.downloads[] | select(.last_received_at == 0)] | length' 0 \
	"a missing stamp is null, not 0"

_curl -H "$(_auth)" "$API/downloads/$HASH_NEW"
_assert_json_eq 'has("last_received_at")' true "the detail endpoint carries it too"
LIST_AT=$(curl -s --max-time 10 -H "$(_auth)" "$API/downloads?status=all&limit=1000000000" |
	jq -c ".downloads[] | select(.hash == \"$HASH_NEW\") | .last_received_at")
_assert_json_eq '.last_received_at' "$LIST_AT" "and says what the list says"

_curl -H "$(_auth)" "$API/downloads?status=all&sort=last_received_at&order=asc&limit=1000000000"
_assert_status 200 "sort=last_received_at&order=asc -> 200"
_assert_json_eq '[.downloads[].last_received_at // 0] == ([.downloads[].last_received_at // 0] | sort)' true \
	"ascending lists the oldest stamp first"
_curl -H "$(_auth)" "$API/downloads?status=all&sort=last_received_at&order=desc&limit=1000000000"
_assert_status 200 "sort=last_received_at&order=desc -> 200"
_assert_json_eq '[.downloads[].last_received_at // 0] == ([.downloads[].last_received_at // 0] | sort | reverse)' true \
	"descending lists the newest stamp first"

# --- Summary. -----------------------------------------------------
_summary
