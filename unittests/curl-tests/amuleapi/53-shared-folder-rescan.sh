#!/usr/bin/env bash
#
# amuleapi 53-shared-folder-rescan -- POST /shared_reload with a folder.
#
# `POST /shared_reload {"path": "<folder>"}` looks again at that shared folder and the shared
# folders below it, instead of reading every share root. Three things are checked:
#
#   - what it does to the folders it is given: a file that is new is shared, a file that is gone
#     stops being shared, a file whose content changed is read again;
#   - what it leaves alone: the folders beside it (including one whose name only starts like the
#     folder's), and the folders above a subfolder that was named;
#   - that it is not a full reload: the "Reloading shared files..." line of /logs/amule is not
#     logged again.
#
# The daemon's own folder watcher would find most of these changes by itself, which would make
# the checks meaningless, so the phase turns it off (directories.rescan_on_startup) and puts the
# setting back when it ends.
#
# Needs a daemon on this host that allows /tmp as a remote folder (allowed-remote-dirs.dat), like
# 18, 31 and 52; without it the first share root is refused and the phase skips itself.

set -u
set -o pipefail

CURL_MAX_TIME=30
. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

SCRATCH_DIR=$(_canon "$(mktemp -d -t amuleapi_53_rescan.XXXXXX)")
ADDED_ROOTS=()
WATCHER_WAS=""

_auth() { printf 'Authorization: Bearer %s' "$ADMIN_TOKEN"; }

_cleanup() {
	local root
	if [ -n "${ADMIN_TOKEN:-}" ]; then
		for root in ${ADDED_ROOTS[@]+"${ADDED_ROOTS[@]}"}; do
			curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" \
				"$API/share_directories?path=$(jq -rn --arg p "$root" '$p|@uri')"
		done
		if [ -n "$WATCHER_WAS" ]; then
			curl -s -o /dev/null --max-time 10 -X PATCH -H "$(_auth)" -H "Content-Type: application/json" \
				-d "{\"directories\": {\"rescan_on_startup\": $WATCHER_WAS}}" "$API/preferences"
		fi
	fi
	rm -rf "$SCRATCH_DIR"
}
_on_exit _cleanup

# _mkfile DIR TAG N: one small file with a name and contents no other run has used, so none is
# known to amuled already.
_mkfile() {
	mkdir -p "$1"
	printf 'amuleapi 53 %s %s %s %s\n' "$2" "$3" "$$" "$RANDOM$RANDOM" >"$1/53-$2-$$-$3.bin"
}

_shared_names() {
	curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" | jq -r '.shared[].name'
}

# _has TAG N: whether the file made by `_mkfile DIR TAG N` is in the shared list.
_has() { _shared_names | grep -qx "53-$1-$$-$2.bin"; }

# _wait_has TAG N WANT: true once the file is shared (WANT 1) or is not (WANT 0), within 60 s.
# Hashing is what takes the time on a new file.
_wait_has() {
	local i want=$3
	for ((i = 0; i < 120; i++)); do
		if _has "$1" "$2"; then [ "$want" = 1 ] && return 0; else [ "$want" = 0 ] && return 0; fi
		sleep 0.5
	done
	return 1
}

_expect_has() {
	if _wait_has "$1" "$2" "$3"; then
		_pass "$4"
	else
		_fail "$4" "file $2 of $1 is $([ "$3" = 1 ] && echo 'not shared' || echo 'still shared')"
	fi
}

# _expect_left_alone TAG N WANT LABEL: what a rescan was not asked to look at stays as it was.
# Checked after the rescans that were, so one that wrongly reached it has had its chance.
_expect_left_alone() {
	if _has "$1" "$2"; then
		[ "$3" = 1 ] && _pass "$4" || _fail "$4" "file $2 of $1 is shared"
	else
		[ "$3" = 0 ] && _pass "$4" || _fail "$4" "file $2 of $1 is no longer shared"
	fi
}

_reloads() {
	curl -s --max-time 30 -H "$(_auth)" "$API/logs/amule?tail=0" |
		jq '[.lines[] | tostring | select(test("Reloading shared files"))] | length'
}

_expect_no_reload() {
	local now
	sleep 3
	now=$(_reloads)
	if [ "$now" = "$RELOADS" ]; then
		_pass "$1: no full reload"
	else
		_fail "$1: no full reload" "\"Reloading shared files\" was logged $((now - RELOADS)) more time(s)"
		RELOADS=$now
	fi
}

# _rescan PATH: POST /shared_reload for one folder.
_rescan() {
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
		-d "$(jq -nc --arg p "$1" '{path: $p}')" "$API/shared_reload"
}

_share() {
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
		-d "$(jq -nc --arg p "$1" --argjson r "$2" '{path: $p, recursive: $r}')" "$API/share_directories"
}

_preflight

echo "amuleapi 53-shared-folder-rescan smoke @ $HOST"

ADMIN_TOKEN=$(_login "$ADMIN_PASS")
[ -n "$ADMIN_TOKEN" ] || _die "admin login failed"

sleep 4

# --- 1. The request itself. ----------------------------------------------------------------
_curl -X POST -H "Content-Type: application/json" -d '{"path": "/"}' "$API/shared_reload"
_assert_status 401 "POST /shared_reload with a folder (no creds) -> 401"
for bad in '[]' '"/tmp"' '{"path": 5}' '{"path": ""}' '{"path": null}'; do
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" -d "$bad" "$API/shared_reload"
	_assert_status 400 "POST /shared_reload with $bad -> 400"
done
_assert_json_eq '.error.code' bad_request "a bad body is a bad_request"

# A folder nothing shares is refused, not taken for a reload that happened.
_rescan "$SCRATCH_DIR/not-shared"
_assert_status 400 "a folder nothing shares -> 400"
_assert_json_eq '.error.code' amuled_rejected "and the daemon says why"

# --- 2. Folders. ---------------------------------------------------------------------------
# root is a recursive share with a subfolder; root2 is a sibling whose name starts like root's;
# other is a share of its own.
ROOT="$SCRATCH_DIR/root"
ROOT2="$SCRATCH_DIR/root2"
OTHER="$SCRATCH_DIR/other"
_mkfile "$ROOT" ROOT 1
_mkfile "$ROOT" ROOT 2
_mkfile "$ROOT/sub" SUB 1
_mkfile "$ROOT/sub" SUB 2
_mkfile "$ROOT2" SIB 1
_mkfile "$OTHER" OTH 1

_share "$ROOT" true
if [ "$CURL_STATUS" = "403" ]; then
	_skip "the daemon does not allow $SCRATCH_DIR as a remote folder (allowed-remote-dirs.dat)"
	_summary
fi
_assert_status 200 "POST /share_directories (root, recursive) -> 200"
ADDED_ROOTS+=("$ROOT")
_share "$ROOT2" false
_assert_status 200 "POST /share_directories (root2) -> 200"
ADDED_ROOTS+=("$ROOT2")
_share "$OTHER" false
_assert_status 200 "POST /share_directories (other) -> 200"
ADDED_ROOTS+=("$OTHER")

_curl -H "$(_auth)" "$API/preferences"
WATCHER_WAS=$(printf '%s' "$CURL_BODY" | jq '.directories.rescan_on_startup')
_curl -X PATCH -H "$(_auth)" -H "Content-Type: application/json" \
	-d '{"directories": {"rescan_on_startup": false}}' "$API/preferences"
_assert_status 200 "PATCH /preferences (folder watcher off) -> 200"

_expect_has ROOT 2 1 "root's files are shared"
_expect_has SUB 2 1 "its subfolder's files are shared"
_expect_has SIB 1 1 "root2's file is shared"
_expect_has OTH 1 1 "the other folder's file is shared"
RELOADS=$(_reloads)

# --- 3. A folder and what is below it. -----------------------------------------------------
_mkfile "$ROOT" ROOT 3
_mkfile "$ROOT/sub" SUB 3
_mkfile "$ROOT2" SIB 2
_mkfile "$OTHER" OTH 2
rm -f "$ROOT/53-ROOT-$$-1.bin" "$ROOT/sub/53-SUB-$$-1.bin"
_rescan "$ROOT/"
_assert_status 202 "POST /shared_reload for root (trailing separator) -> 202"
_expect_has ROOT 3 1 "root: a new file is shared"
_expect_has ROOT 1 0 "root: a deleted file stops being shared"
_expect_has SUB 3 1 "the subfolder is looked at too: a new file is shared"
_expect_has SUB 1 0 "and a deleted one stops being shared"
_expect_left_alone SIB 2 0 "root2, which only starts like root, is not looked at"
_expect_left_alone OTH 2 0 "the other share is not looked at"
_expect_no_reload "a rescan of root"

# --- 4. A subfolder only. ------------------------------------------------------------------
_mkfile "$ROOT" ROOT 4
_mkfile "$ROOT/sub" SUB 4
_rescan "$ROOT/sub"
_assert_status 202 "POST /shared_reload for the subfolder -> 202"
_expect_has SUB 4 1 "the subfolder's new file is shared"
_expect_left_alone ROOT 4 0 "the folder above it is not looked at"
_expect_no_reload "a rescan of a subfolder"

# --- 5. A file whose content changed. ------------------------------------------------------
SIZE_BEFORE=$(curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" |
	jq -r --arg n "53-OTH-$$-1.bin" '.shared[] | select(.name == $n) | .size_bytes')
printf 'amuleapi 53 grown %s %s\n' "$$" "$RANDOM$RANDOM$RANDOM" >>"$OTHER/53-OTH-$$-1.bin"
_rescan "$OTHER"
_assert_status 202 "POST /shared_reload for the other share -> 202"
SIZE_AFTER=$SIZE_BEFORE
for _ in $(seq 1 120); do
	SIZE_AFTER=$(curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" |
		jq -r --arg n "53-OTH-$$-1.bin" '.shared[] | select(.name == $n) | .size_bytes')
	[ -n "$SIZE_AFTER" ] && [ "$SIZE_AFTER" != "$SIZE_BEFORE" ] && break
	sleep 0.5
done
if [ -n "$SIZE_AFTER" ] && [ "$SIZE_AFTER" != "$SIZE_BEFORE" ]; then
	_pass "a file that grew is hashed again and listed with its new size ($SIZE_BEFORE -> $SIZE_AFTER)"
else
	_fail "a changed file is read again" "size stayed $SIZE_BEFORE"
fi
_expect_has OTH 2 1 "and the file added to that share is shared"

# --- 6. A folder that went away keeps its files. -------------------------------------------
# Not the same as a deleted file: an unmounted disk looks like this, and a rescan is not what
# should unshare it.
mv "$ROOT2" "$SCRATCH_DIR/root2-away"
_rescan "$ROOT2"
_assert_status 202 "POST /shared_reload for a shared folder that is gone -> 202"
sleep 3
_expect_left_alone SIB 1 1 "its files stay shared"
mv "$SCRATCH_DIR/root2-away" "$ROOT2"
_expect_no_reload "rescans of a folder that is gone and one that grew"

_summary
