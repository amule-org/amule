#!/usr/bin/env bash
#
# amuleapi 52-category-folder-shares -- what a category's folder change does to the shared files.
#
# Creating a category, moving its folder (PATCH /categories/{index}) and deleting it all change
# which folders amuled shares. amuled applies that to the two folders concerned instead of
# reading every shared folder again, so these checks look at two things:
#
#   - the files of the new folder are shared, and those of the old folder stop being shared
#     unless something else still shares that folder (another category, the incoming folder, a
#     shared root);
#   - no full reload ran: the "Reloading shared files..." line of /logs/amule is not logged
#     again. That line is what tells the two routes apart: a full reload keeps the previous list
#     shared while it walks, so the files nothing touched stay shared either way.
#
# Needs a daemon on this host that allows /tmp as a remote folder (allowed-remote-dirs.dat), like
# 18 and 31; without it the first category create is refused and the phase skips itself.

set -u
set -o pipefail

CURL_MAX_TIME=30
. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

SCRATCH_DIR=$(_canon "$(mktemp -d -t amuleapi_52_cat_shares.XXXXXX)")
CAT_PREFIX="52-cat-$$-"
PROBE=""
SHARE_ROOT_ADDED=0
SHARE_K_ADDED=0

_auth() { printf 'Authorization: Bearer %s' "$ADMIN_TOKEN"; }

# Every category this phase made, gone again whatever happened in between. Indexes shift when
# one is deleted, so each is looked up by name at the moment it goes.
_cleanup() {
	local name idx
	if [ -n "${ADMIN_TOKEN:-}" ]; then
		for name in A B C D E2 G H J; do
			idx=$(curl -s --max-time 10 -H "$(_auth)" "$API/categories" 2>/dev/null |
				jq -r --arg n "$CAT_PREFIX$name" '[.categories[] | select(.name == $n)][0].index // empty' 2>/dev/null)
			[ -n "$idx" ] && curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" "$API/categories/$idx"
		done
		if [ "$SHARE_ROOT_ADDED" = 1 ]; then
			curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" \
				"$API/share_directories?path=$(jq -rn --arg p "$SCRATCH_DIR/root" '$p|@uri')"
		fi
		if [ "$SHARE_K_ADDED" = 1 ]; then
			curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" \
				"$API/share_directories?path=$(jq -rn --arg p "$SCRATCH_DIR/k" '$p|@uri')"
		fi
	fi
	[ -n "$PROBE" ] && rm -f "$PROBE"
	rm -rf "$SCRATCH_DIR"
}
_on_exit _cleanup

# _mkfiles DIR TAG COUNT: COUNT small files with names and contents no other run has used, so
# none of them is known to amuled already.
_mkfiles() {
	local dir=$1 tag=$2 n=$3 i
	mkdir -p "$dir"
	for ((i = 1; i <= n; i++)); do
		printf 'amuleapi 52 %s %s %s %s\n' "$tag" "$i" "$$" "$RANDOM$RANDOM" >"$dir/52-$tag-$$-$i.bin"
	done
}

_shared_names() {
	curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" | jq -r '.shared[].name'
}

_shared_count() { _shared_names | grep -c "^52-$1-$$-"; }

# _wait_shared TAG WANT: true once exactly WANT files of the tag are shared, within 60 s. Hashing
# is what takes the time on a new file.
_wait_shared() {
	local i
	for ((i = 0; i < 120; i++)); do
		[ "$(_shared_count "$1")" = "$2" ] && return 0
		sleep 0.5
	done
	return 1
}

_expect_shared() {
	local tag=$1 want=$2 label=$3
	if _wait_shared "$tag" "$want"; then
		_pass "$label"
	else
		_fail "$label" "expected $want shared file(s) of $tag, found $(_shared_count "$tag")"
	fi
}

# The files nothing touched are checked without waiting: they never stopped being shared.
_expect_still() {
	local tag=$1 want=$2 label=$3 have
	have=$(_shared_count "$tag")
	if [ "$have" = "$want" ]; then
		_pass "$label"
	else
		_fail "$label" "expected $want shared file(s) of $tag, found $have"
	fi
}

_reloads() {
	curl -s --max-time 30 -H "$(_auth)" "$API/logs/amule?tail=0" |
		jq '[.lines[] | tostring | select(test("Reloading shared files"))] | length'
}

_expect_no_reload() {
	local now
	# A full reload starts on a tick after the request, so give it time to show in the log.
	sleep 3
	now=$(_reloads)
	if [ "$now" = "$RELOADS" ]; then
		_pass "$1: no full reload"
	else
		_fail "$1: no full reload" "\"Reloading shared files\" was logged $((now - RELOADS)) more time(s)"
		RELOADS=$now
	fi
}

_cat_create() {
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
		-d "$(jq -nc --arg n "$CAT_PREFIX$1" --arg p "$2" '{name: $n, save_path: $p}')" "$API/categories"
}

_cat_index() {
	curl -s --max-time 10 -H "$(_auth)" "$API/categories" |
		jq -r --arg n "$CAT_PREFIX$1" '[.categories[] | select(.name == $n)][0].index // empty'
}

_cat_move() {
	_curl -X PATCH -H "$(_auth)" -H "Content-Type: application/json" \
		-d "$(jq -nc --arg p "$3" '{save_path: $p}')" "$API/categories/$2"
	_assert_status 200 "PATCH category $1 to $(basename "$3")"
}

_cat_delete() {
	_curl -X DELETE -H "$(_auth)" "$API/categories/$2"
	_assert_status 204 "DELETE category $1"
}

_preflight

echo "amuleapi 52-category-folder-shares smoke @ $HOST"

ADMIN_TOKEN=$(_login "$ADMIN_PASS")
[ -n "$ADMIN_TOKEN" ] || _die "admin login failed"

sleep 4

# Folders and files. A to B is the move; C stays out of every change; E is shared by two
# categories; F is the second category's destination.
DIR_A="$SCRATCH_DIR/a"
DIR_B="$SCRATCH_DIR/b"
DIR_C="$SCRATCH_DIR/c"
DIR_E="$SCRATCH_DIR/e"
DIR_F="$SCRATCH_DIR/f"
DIR_I="$SCRATCH_DIR/i"
_mkfiles "$DIR_A" A 3
_mkfiles "$DIR_B" B 2
_mkfiles "$DIR_C" C 2
_mkfiles "$DIR_E" E 2
_mkfiles "$DIR_F" F 1
_mkfiles "$DIR_I" I 1

# --- 0. Is this daemon able to take the folders at all? -----------------------------------
_cat_create C "$DIR_C"
if [ "$CURL_STATUS" = "403" ]; then
	_skip "the daemon does not allow $SCRATCH_DIR as a remote folder (allowed-remote-dirs.dat)"
	_summary
fi
_assert_status 202 "POST /categories (C, a folder of its own) -> 202"

# A file in the incoming folder: it stays shared when a category that started there moves.
INCOMING=$(curl -s -H "$(_auth)" "$API/preferences" | jq -r '.directories.incoming_path')
PROBE="$INCOMING/52-PROBE-$$-1.bin"
printf 'amuleapi 52 probe %s %s\n' "$$" "$RANDOM$RANDOM" >"$PROBE"
# One full reload, on purpose, so the probe and C's files are in the list before the checks
# start; the reloads counted below are the ones after it.
_curl -X POST -H "$(_auth)" "$API/shared_reload"
_assert_status 202 "POST /shared_reload (puts the starting files in the list) -> 202"
_expect_shared C 2 "category C's files are shared"
_expect_shared PROBE 1 "the file in the incoming folder is shared"
RELOADS=$(_reloads)

# --- 1. A new category: its folder is shared, nothing else changes. ------------------------
_cat_create A "$DIR_A"
_assert_status 202 "POST /categories (A) -> 202"
_expect_shared A 3 "a new category's folder is shared"
_expect_still PROBE 1 "the incoming folder the category started in is still shared"
_expect_still C 2 "an unrelated category's files stay shared"
_expect_no_reload "creating a category"

# --- 2. Moving a category's folder. ---------------------------------------------------------
A_IDX=$(_cat_index A)
[ -n "$A_IDX" ] || _die "category A is not in /categories"
_cat_move A "$A_IDX" "$DIR_B"
_expect_still C 2 "an unrelated category's files stay shared right after the move"
_expect_shared B 2 "the new folder's files are shared"
_expect_shared A 0 "the old folder's files stop being shared"
_expect_still C 2 "an unrelated category's files are still shared"
_expect_still PROBE 1 "the incoming folder's file is still shared"
_expect_no_reload "moving a category"

# --- 3. A folder another category still uses keeps its files. -------------------------------
_cat_create D "$DIR_E"
_assert_status 202 "POST /categories (D, folder E) -> 202"
_expect_shared E 2 "folder E is shared"
_cat_create E2 "$DIR_E"
_assert_status 202 "POST /categories (E2, the same folder E) -> 202"
_expect_still E 2 "a second category on the same folder adds nothing"
D_IDX=$(_cat_index D)
[ -n "$D_IDX" ] || _die "category D is not in /categories"
_cat_move D "$D_IDX" "$DIR_F"
_expect_shared F 1 "the folder D moved to is shared"
_expect_still E 2 "the folder D left keeps its files, E2 still uses it"
E2_IDX=$(_cat_index E2)
[ -n "$E2_IDX" ] || _die "category E2 is not in /categories"
_cat_delete E2 "$E2_IDX"
_expect_shared E 0 "deleting the last category on a folder stops sharing its files"
_expect_still F 1 "the folder D uses stays shared"
_cat_create G "$DIR_F"
_assert_status 202 "POST /categories (G, folder F, already D's) -> 202"
G_IDX=$(_cat_index G)
[ -n "$G_IDX" ] || _die "category G is not in /categories"
_cat_delete G "$G_IDX"
_expect_still F 1 "deleting a category whose folder another one uses keeps the files"
_expect_no_reload "creating, moving and deleting categories on shared folders"

# --- 4. A folder under a shared root: nothing changes either way. --------------------------
ROOT="$SCRATCH_DIR/root"
_mkfiles "$ROOT" ROOT 1
_mkfiles "$ROOT/sub" SUB 2
_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg p "$ROOT" '{path: $p, recursive: true}')" "$API/share_directories"
_assert_status 200 "POST /share_directories (root, recursive) -> 200"
SHARE_ROOT_ADDED=1
_expect_shared ROOT 1 "the shared root's own file is shared"
_expect_shared SUB 2 "its subfolder's files are shared"
# Adding a root runs a full reload of its own; the count starts again after it.
RELOADS=$(_reloads)
_cat_create H "$ROOT/sub"
_assert_status 202 "POST /categories (H, a folder under the shared root) -> 202"
_expect_still SUB 2 "a category on a folder under a shared root shares each file once"
_expect_no_reload "a category on a folder under a shared root"
H_IDX=$(_cat_index H)
[ -n "$H_IDX" ] || _die "category H is not in /categories"
_cat_move H "$H_IDX" "$DIR_I"
_expect_shared I 1 "the folder H moved to is shared"
_expect_still SUB 2 "the folder H left is still under the shared root, so its files stay"
_cat_delete H "$H_IDX"
_expect_shared I 0 "deleting the category stops sharing its folder, which nothing else shares"
_expect_still SUB 2 "the files under the shared root are untouched"
_expect_no_reload "moving and deleting a category on a folder under a shared root"

# --- 5. The same content in another shared folder takes over. -------------------------------
# J's folder sorts before K's, so a full walk shares J's copy. When J moves away, only a full
# walk finds K's copy, so this is the one change here that runs one.
DIR_J="$SCRATCH_DIR/j"
DIR_K="$SCRATCH_DIR/k"
DIR_L="$SCRATCH_DIR/l"
mkdir -p "$DIR_J" "$DIR_K" "$DIR_L"
printf 'amuleapi 52 copy %s %s\n' "$$" "$RANDOM$RANDOM" >"$DIR_J/52-COPYJ-$$-1.bin"
cp "$DIR_J/52-COPYJ-$$-1.bin" "$DIR_K/52-COPYK-$$-1.bin"
_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg p "$DIR_K" '{path: $p, recursive: false}')" "$API/share_directories"
_assert_status 200 "POST /share_directories (K, a copy of J's file) -> 200"
SHARE_K_ADDED=1
_expect_shared COPYK 1 "K's copy is shared"
_cat_create J "$DIR_J"
_assert_status 202 "POST /categories (J) -> 202"
# Give J's copy time to be hashed, then let a full walk share it in place of K's.
sleep 3
_curl -X POST -H "$(_auth)" "$API/shared_reload"
_assert_status 202 "POST /shared_reload (shares J's copy) -> 202"
_expect_shared COPYJ 1 "the full walk shares the copy it finds first, J's"
_expect_shared COPYK 0 "and not K's"
J_IDX=$(_cat_index J)
[ -n "$J_IDX" ] || _die "category J is not in /categories"
_cat_move J "$J_IDX" "$DIR_L"
_expect_shared COPYK 1 "once J's copy leaves, K's copy is shared"
_expect_still COPYJ 0 "J's copy is not"

_summary
