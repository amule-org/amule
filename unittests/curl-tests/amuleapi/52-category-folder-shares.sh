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
# The last section is the same kind of check for `POST /shared_reload {"path": ...}`, which looks
# again at one shared folder, and at the tree below it under a recursive share, instead of
# reading every share root.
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
RESCAN_ROOTS=()
WATCHER_WAS=""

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
		local root
		for root in ${RESCAN_ROOTS[@]+"${RESCAN_ROOTS[@]}"}; do
			curl -s -o /dev/null --max-time 10 -X DELETE -H "$(_auth)" \
				"$API/share_directories?path=$(jq -rn --arg p "$root" '$p|@uri')"
		done
		if [ -n "$WATCHER_WAS" ]; then
			curl -s -o /dev/null --max-time 10 -X PATCH -H "$(_auth)" -H "Content-Type: application/json" \
				-d "{\"directories\": {\"rescan_on_startup\": $WATCHER_WAS}}" "$API/preferences"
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

# _mkfile DIR TAG N: the one file N of TAG, for the checks that name a file.
_mkfile() {
	mkdir -p "$1"
	printf 'amuleapi 52 %s %s %s %s\n' "$2" "$3" "$$" "$RANDOM$RANDOM" >"$1/52-$2-$$-$3.bin"
}

# _has TAG N: whether the file made by `_mkfile DIR TAG N` is in the shared list.
_has() { _shared_names | grep -qx "52-$1-$$-$2.bin"; }

# _wait_has TAG N WANT: true once the file is shared (WANT 1) or is not (WANT 0), within 60 s.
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

# _rescan PATH: POST /shared_reload for one folder.
_rescan() {
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
		-d "$(jq -nc --arg p "$1" '{path: $p}')" "$API/shared_reload"
}

# _dir_of TAG N: the folder GET /shared/{hash} reports for the file made by `_mkfile DIR TAG N`.
_dir_of() {
	local hash
	hash=$(curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" |
		jq -r --arg n "52-$1-$$-$2.bin" '[.shared[] | select(.name == $n)][0].hash // empty')
	[ -n "$hash" ] && curl -s --max-time 30 -H "$(_auth)" "$API/shared/$hash" | jq -r '.directory'
}

# _log_has TEXT: whether a line of /logs/amule has TEXT in it.
_log_has() {
	curl -s --max-time 30 -H "$(_auth)" "$API/logs/amule?tail=0" |
		jq -e --arg t "$1" '[.lines[] | tostring | select(contains($t))] | length > 0' >/dev/null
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

# --- 6. One folder: POST /shared_reload with a path. ----------------------------------------
# The daemon's own folder watcher would find most of these changes by itself, which would make
# the checks meaningless, so it is turned off here (directories.rescan_on_startup) and put back
# when the phase ends. R is a recursive share with a subfolder; R2 is a sibling whose name only
# starts like R's; O is a share of its own.
_curl -H "$(_auth)" "$API/preferences"
WATCHER_WAS=$(printf '%s' "$CURL_BODY" | jq '.directories.rescan_on_startup')
_curl -X PATCH -H "$(_auth)" -H "Content-Type: application/json" \
	-d '{"directories": {"rescan_on_startup": false}}' "$API/preferences"
_assert_status 200 "PATCH /preferences (folder watcher off) -> 200"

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

R="$SCRATCH_DIR/rescan/r"
R2="$SCRATCH_DIR/rescan/r2"
O="$SCRATCH_DIR/rescan/o"
_mkfile "$R" R 1
_mkfile "$R" R 2
_mkfile "$R/sub" RSUB 1
_mkfile "$R/sub" RSUB 2
_mkfile "$R2" SIB 1
_mkfile "$O" OTH 1
for share in "$R:true" "$R2:false" "$O:false"; do
	_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
		-d "$(jq -nc --arg p "${share%:*}" --argjson r "${share##*:}" '{path: $p, recursive: $r}')" "$API/share_directories"
	_assert_status 200 "POST /share_directories (${share%:*}) -> 200"
	RESCAN_ROOTS+=("${share%:*}")
done
_expect_has R 2 1 "R's files are shared"
_expect_has RSUB 2 1 "its subfolder's files are shared"
_expect_has SIB 1 1 "R2's file is shared"
_expect_has OTH 1 1 "the other share's file is shared"
# Adding a root runs a full reload of its own; the count starts again after it.
RELOADS=$(_reloads)

# A folder and what is below it.
_mkfile "$R" R 3
_mkfile "$R/sub" RSUB 3
_mkfile "$R2" SIB 2
_mkfile "$O" OTH 2
rm -f "$R/52-R-$$-1.bin" "$R/sub/52-RSUB-$$-1.bin"
_rescan "$R/"
_assert_status 202 "POST /shared_reload for R (trailing separator) -> 202"
_expect_has R 3 1 "R: a new file is shared"
_expect_has R 1 0 "R: a deleted file stops being shared"
_expect_has RSUB 3 1 "the subfolder is looked at too: a new file is shared"
_expect_has RSUB 1 0 "and a deleted one stops being shared"
_expect_left_alone SIB 2 0 "R2, which only starts like R, is not looked at"
_expect_left_alone OTH 2 0 "the other share is not looked at"
_expect_no_reload "a rescan of R"

# A subfolder only.
_mkfile "$R" R 4
_mkfile "$R/sub" RSUB 4
_rescan "$R/sub"
_assert_status 202 "POST /shared_reload for the subfolder -> 202"
_expect_has RSUB 4 1 "the subfolder's new file is shared"
_expect_left_alone R 4 0 "the folder above it is not looked at"
_expect_no_reload "a rescan of a subfolder"

# A file whose content changed.
SIZE_BEFORE=$(curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" |
	jq -r --arg n "52-OTH-$$-1.bin" '.shared[] | select(.name == $n) | .size_bytes')
printf 'amuleapi 52 grown %s %s\n' "$$" "$RANDOM$RANDOM$RANDOM" >>"$O/52-OTH-$$-1.bin"
_rescan "$O"
_assert_status 202 "POST /shared_reload for the other share -> 202"
SIZE_AFTER=$SIZE_BEFORE
for _ in $(seq 1 120); do
	SIZE_AFTER=$(curl -s --max-time 30 -H "$(_auth)" "$API/shared?limit=1000000000" |
		jq -r --arg n "52-OTH-$$-1.bin" '.shared[] | select(.name == $n) | .size_bytes')
	[ -n "$SIZE_AFTER" ] && [ "$SIZE_AFTER" != "$SIZE_BEFORE" ] && break
	sleep 0.5
done
if [ -n "$SIZE_AFTER" ] && [ "$SIZE_AFTER" != "$SIZE_BEFORE" ]; then
	_pass "a file that grew is hashed again and listed with its new size ($SIZE_BEFORE -> $SIZE_AFTER)"
else
	_fail "a changed file is read again" "size stayed $SIZE_BEFORE"
fi
_expect_has OTH 2 1 "and the file added to that share is shared"

# A share that went away keeps its files: an unmounted disk looks like this, and a rescan is not
# what should unshare it.
mv "$R2" "$SCRATCH_DIR/rescan/r2-away"
_rescan "$R2"
_assert_status 202 "POST /shared_reload for a shared folder that is gone -> 202"
sleep 3
_expect_left_alone SIB 1 1 "its files stay shared"
if _log_has "not found, skipping: $R2"; then
	_pass "and the log says the folder was skipped"
else
	_fail "the log says the folder was skipped" "no \"not found, skipping: $R2\" line in /logs/amule"
fi
mv "$SCRATCH_DIR/rescan/r2-away" "$R2"
_expect_no_reload "rescans of a folder that is gone and one that grew"

# --- 7. A recursive share: the folders below it. --------------------------------------------
# The rescan reads the tree again, as a full reload would, so a release that arrives as a new
# folder is found from the root and from its own path, a folder that left stops being shared,
# and a folder the exclude filter matches stays out. "Thumbs.db" is one of the default patterns.
_mkfile "$R/new1/deep" NEW1 1
_mkfile "$R/new2" NEW2 1
_mkfile "$R/Thumbs.db" EXC 1
_rescan "$R"
_assert_status 202 "POST /shared_reload for R -> 202"
_expect_has NEW1 1 1 "a new subfolder, and one below it, are shared from the root"
_expect_has NEW2 1 1 "and so is another"
_expect_left_alone EXC 1 0 "a folder the exclude filter matches stays out"
_expect_no_reload "a rescan of a recursive root that has new subfolders"

_mkfile "$R/new3" NEW3 1
_mkfile "$R/new3/deeper" NEW3 2
_rescan "$R/new3"
_assert_status 202 "POST /shared_reload for a new folder of its own -> 202"
_expect_has NEW3 1 1 "a folder no reload has seen is shared from its own path"
_expect_has NEW3 2 1 "with the folder below it"
# A "//" or a "./" in the path (a script that joins a root that ends with a slash to a name) is not
# kept: the files are shared, and listed, under the plain folder.
_mkfile "$R/new4" NEW4 1
_mkfile "$R/new5" NEW5 1
_rescan "$R//new4"
_assert_status 202 "POST /shared_reload for a folder spelled with // -> 202"
_rescan "$R/./new5"
_assert_status 202 "POST /shared_reload for a folder spelled with ./ -> 202"
_expect_has NEW4 1 1 "the folder spelled with // is shared"
_expect_has NEW5 1 1 "so is the one spelled with ./"
for n in 4 5; do
	if [ "$(_dir_of NEW$n 1)" = "$R/new$n" ]; then
		_pass "the file of new$n is listed under the plain folder"
	else
		_fail "the file of new$n is listed under the plain folder" "directory is \"$(_dir_of NEW$n 1)\", not \"$R/new$n\""
	fi
done
# Where the filesystem ignores case, a folder or a root spelled in another case is found, and its
# files are listed as the disk spells them: a full reload would otherwise share them again.
_mkfile "$R/new6" NEW6 1
_mkfile "$R/new7" NEW7 1
RU="$(dirname "$R")/R"
if [ -d "$R/NEW6" ] && [ -d "$RU" ]; then
	_rescan "$R/NEW6"
	_assert_status 202 "POST /shared_reload for a folder spelled in another case -> 202"
	_rescan "$RU/new7"
	_assert_status 202 "POST /shared_reload for a folder below a root spelled in another case -> 202"
	_expect_has NEW6 1 1 "the folder spelled in another case is shared"
	_expect_has NEW7 1 1 "so is the one below the root spelled in another case"
	for n in 6 7; do
		if [ "$(_dir_of NEW$n 1)" = "$R/new$n" ]; then
			_pass "the file of new$n is listed under the folder as the disk spells it"
		else
			_fail "the file of new$n is listed under the folder as the disk spells it" "directory is \"$(_dir_of NEW$n 1)\", not \"$R/new$n\""
		fi
	done
else
	_skip "folders spelled in another case: the filesystem tells case apart"
fi
_rescan "$R/Thumbs.db"
_assert_status 400 "an excluded folder is still refused: nothing shares it"
_expect_no_reload "a rescan of a new folder"

# A path that leaves the share through "..": the text of it starts inside R, the folder it lands
# on is not shared and nothing in it may become so.
_mkfile "$SCRATCH_DIR/rescan/out/inner" OUT 1
_rescan "$R/new1/../../out"
_assert_status 400 "a path that leaves the recursive share through .. -> 400"
_expect_left_alone OUT 1 0 "and nothing in the folder it lands on is shared"
_rescan "$R/../out"
_assert_status 400 "so does one that starts with .. -> 400"
sleep 3 # a small file is hashed within moments, were it read
_expect_left_alone OUT 1 0 "and nothing in it is shared either"
_expect_no_reload "rescans of a path that leaves the share"

# A subfolder that left: its own path is skipped and keeps its files, the root gives it up.
mv "$R/sub" "$SCRATCH_DIR/rescan/sub-away"
_rescan "$R/sub"
_assert_status 202 "POST /shared_reload for a subfolder that is gone -> 202"
sleep 3
_expect_left_alone RSUB 2 1 "the path of a subfolder that is gone keeps its files"
if _log_has "not found, skipping: $R/sub"; then
	_pass "and the log says the folder was skipped"
else
	_fail "the log says the subfolder was skipped" "no \"not found, skipping: $R/sub\" line in /logs/amule"
fi
_rescan "$R"
_assert_status 202 "POST /shared_reload for R again -> 202"
_expect_has RSUB 2 0 "a rescan of the root stops sharing the subfolder that left"
mv "$SCRATCH_DIR/rescan/sub-away" "$R/sub"
_expect_no_reload "rescans of a folder that left"

# A recursive root inside a folder the outer root's filter excludes: a full reload shares it, so
# a rescan of the outer root must not give it up.
RESCAN_ROOTS+=("$R/Thumbs.db")
_curl -X POST -H "$(_auth)" -H "Content-Type: application/json" \
	-d "$(jq -nc --arg p "$R/Thumbs.db" '{path: $p, recursive: true}')" "$API/share_directories"
_assert_status 200 "POST /share_directories (a recursive root inside an excluded folder) -> 200"
_expect_has EXC 1 1 "the file of that root is shared"
RELOADS=$(_reloads)
_rescan "$R"
_assert_status 202 "POST /shared_reload for the outer root -> 202"
sleep 3
_expect_left_alone EXC 1 1 "a rescan of the outer root keeps sharing the nested root"
_expect_no_reload "a rescan of a root with a nested root"

_summary
