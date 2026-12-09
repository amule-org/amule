#!/usr/bin/env bash
#
# amuleapi 53-downloads-category-filter -- GET /downloads?category=<index>.
#
# The filter narrows the list to one category by the `category_index` each download reports.
# 0 is the default category, not "all"; an index no category has gives an empty list; it
# combines with `status`; `total` counts the filtered set; anything that is not an integer from
# 0 to 255 is a 400.
#
# Needs a daemon on this host that allows /tmp as a remote folder (allowed-remote-dirs.dat), like
# 18 and 52, for the category the downloads are put in; without it the category create is
# refused and the phase skips itself.

set -u
set -o pipefail

CURL_MAX_TIME=30
. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

SCRATCH_DIR=$(_canon "$(mktemp -d -t amuleapi_53_dl_cat.XXXXXX)")
CAT_NAME="53-cat-$$"
HASH_IN=""
HASH_OUT=""

_auth() { printf 'Authorization: Bearer %s' "$ADMIN_TOKEN"; }

_cleanup() {
	local idx
	if [ -n "${ADMIN_TOKEN:-}" ]; then
		for h in "$HASH_IN" "$HASH_OUT"; do
			[ -n "$h" ] && curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" "$API/downloads/$h"
		done
		idx=$(curl -s --max-time 10 -H "$(_auth)" "$API/categories" 2>/dev/null |
			jq -r --arg n "$CAT_NAME" '[.categories[] | select(.name == $n)][0].index // empty' 2>/dev/null)
		[ -n "$idx" ] && curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" "$API/categories/$idx"
	fi
	rm -rf "$SCRATCH_DIR"
}
_on_exit _cleanup

# _link TAG: an ed2k link nothing else has used, and its hash in $LINK_HASH.
_link() {
	LINK_HASH=$(printf '53 %s %s %s' "$1" "$$" "$RANDOM$RANDOM" | md5sum | cut -d' ' -f1)
	LINK="ed2k://|file|53-$1-$$.bin|1048576|$LINK_HASH|/"
}

# _wait_listed HASH: true once /downloads?status=all lists it, within 10 s.
_wait_listed() {
	local i
	for ((i = 0; i < 50; i++)); do
		curl -s --max-time 10 -H "$(_auth)" "$API/downloads?status=all&limit=1000000000" |
			jq -e --arg h "$1" '.downloads[] | select(.hash == $h)' >/dev/null 2>&1 && return 0
		sleep 0.2
	done
	return 1
}

# _hashes QUERY: the 53-* downloads /downloads?QUERY lists, one hash per line, sorted.
_hashes() {
	curl -s --max-time 30 -H "$(_auth)" "$API/downloads?$1&limit=1000000000" |
		jq -r '.downloads[] | select(.name | startswith("53-")) | .hash' | sort
}

_expect_hashes() {
	local query=$1 want=$2 label=$3 have
	have=$(_hashes "$query" | tr '\n' ' ')
	want=$(printf '%s\n' $want | sed '/^$/d' | sort | tr '\n' ' ')
	if [ "$have" = "$want" ]; then
		_pass "$label"
	else
		_fail "$label" "expected [$want], found [$have]"
	fi
}

_preflight

echo "amuleapi 53-downloads-category-filter smoke @ $HOST"

ADMIN_TOKEN=$(_login "$ADMIN_PASS")
[ -n "$ADMIN_TOKEN" ] || _die "admin login failed"

sleep 4

# --- 0. A category to put a download in. -----------------------------------------------------
mkdir -p "$SCRATCH_DIR/cat"
_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg n "$CAT_NAME" --arg p "$SCRATCH_DIR/cat" '{name: $n, save_path: $p}')" "$API/categories"
if [ "$CURL_STATUS" = "403" ]; then
	_skip "the daemon does not allow $SCRATCH_DIR as a remote folder (allowed-remote-dirs.dat)"
	_summary
fi
_assert_status 202 "POST /categories -> 202"
CAT=""
for _ in $(seq 1 25); do
	CAT=$(curl -s --max-time 10 -H "$(_auth)" "$API/categories" |
		jq -r --arg n "$CAT_NAME" '[.categories[] | select(.name == $n)][0].index // empty')
	[ -n "$CAT" ] && break
	sleep 0.2
done
[ -n "$CAT" ] || _die "the category is not in /categories"

# --- 1. One download in the category, one in the default category. ---------------------------
_link IN
HASH_IN=$LINK_HASH
_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg l "$LINK" --argjson c "$CAT" '{links: [$l], category_index: $c}')" "$API/downloads"
_assert_status 202 "POST /downloads (in the category) -> 202"
_link OUT
HASH_OUT=$LINK_HASH
_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg l "$LINK" '{links: [$l]}')" "$API/downloads"
_assert_status 202 "POST /downloads (default category) -> 202"
_wait_listed "$HASH_IN" || _die "the download in the category never showed up"
_wait_listed "$HASH_OUT" || _die "the download in the default category never showed up"

_expect_hashes "status=all" "$HASH_IN $HASH_OUT" "without the filter both are listed"
_expect_hashes "status=all&category=$CAT" "$HASH_IN" "category=<index> lists only that category's download"
_expect_hashes "status=all&category=0" "$HASH_OUT" "category=0 lists the default category, not everything"
_expect_hashes "category=$CAT" "$HASH_IN" "it combines with the default status"
_expect_hashes "status=completed&category=$CAT" "" "it combines with status: nothing in the category is completed"

# The reported index is what the filter matches on.
_curl -H "$(_auth)" "$API/downloads?status=all&category=$CAT"
_assert_json_eq '[.downloads[] | select(.hash == "'"$HASH_IN"'") | .category_index] | .[0]' "$CAT" \
	"the filtered download reports the index it was asked for"
_assert_json_eq '.total == (.downloads | length)' true "total counts the filtered set"

# An index no category has is a filter that matches nothing, not an error.
_curl -H "$(_auth)" "$API/downloads?status=all&category=254"
_assert_status 200 "category=254, which no category has -> 200"
_assert_json_eq '.downloads | length' 0 "and the list is empty"
_assert_json_eq '.total' 0 "with a total of 0"

# --- 2. Values that are not a category index. ------------------------------------------------
for bad in 256 -1 abc "" 1.5; do
	_curl -H "$(_auth)" "$API/downloads?category=$bad"
	_assert_status 400 "category=$bad -> 400"
done
_assert_json_eq '.error.code' bad_request "the error code is bad_request"

_summary
