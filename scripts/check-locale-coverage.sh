#! /bin/bash
#
# Checks the languages the GUI offers against how much of the UI they actually
# translate.
#
# A language in src/LanguageList.cpp reaches the picker, so a thin catalog
# shows a mostly English window and reads as a broken build rather than a
# partial translation. Coverage is counted over the committed catalogs: the
# project commits approved strings only, so Weblate's percentage runs ahead of
# what ships.
#
# Only an entry this change adds can fail. A language already offered falls
# below the floor without anyone touching it: every new source string lands in
# the catalogs untranslated, so Weblate's own "Update translation files" commit
# lowers every percentage at once. Failing there would block all translations
# over a language no one in that commit had anything to do with, and the only
# way out, dropping the entry, resets the language for the people using it.
# Those are reported instead, which is also why no entry needs an exception.
#
# With I18N_BASE set to a commit, entries are compared against that commit's
# list. CI sets it on pull requests except Weblate's own, the same base
# check-i18n.mjs uses for the Web UI dictionaries. Without it nothing fails,
# because every entry reads as already offered.
#
# Run: ./scripts/check-locale-coverage.sh

set -u

cd "$(dirname "$0")/.." || exit 1

FLOOR=60

if ! command -v msgfmt &>/dev/null; then
	echo "Error: msgfmt not found. Install gettext." >&2
	exit 20
fi

# The catalog column, which is the po/ basename. The display name is quoted
# too, so take only the string that follows the wx language id.
catalogs() {
	sed -n 's/^[[:space:]]*{[[:space:]]*wxLANGUAGE_[A-Z_]*,[[:space:]]*"\([^"]*\)".*/\1/p' \
		| grep -v '^$' | sort -u
}

# An empty list would pass the check without reading anything.
listed=$(catalogs < src/LanguageList.cpp)
if [ -z "$listed" ]; then
	echo "Error: cannot find any language entry in src/LanguageList.cpp." >&2
	exit 22
fi

base=${I18N_BASE:-}
was_listed=$listed
if [ -n "$base" ]; then
	if ! git cat-file -e "$base^{commit}" 2>/dev/null; then
		echo "Error: I18N_BASE $base is not a fetched commit." >&2
		exit 21
	fi
	# An empty list would make every offered language below the floor fail
	# as added.
	was_listed=$(git show "$base:src/LanguageList.cpp" 2>/dev/null | catalogs)
	if [ -z "$was_listed" ]; then
		echo "Error: cannot find any language entry in src/LanguageList.cpp at $base." >&2
		exit 23
	fi
fi

added=""
thin=""
ready=""

for po in po/*.po; do
	code=$(basename "$po" .po)
	stats=$(LC_ALL=C msgfmt --statistics -o /dev/null "$po" 2>&1)
	n_tr=$(printf '%s' "$stats" | grep -oE '[0-9]+ translated' | grep -oE '^[0-9]+')
	n_un=$(printf '%s' "$stats" | grep -oE '[0-9]+ untranslated' | grep -oE '^[0-9]+')
	n_fz=$(printf '%s' "$stats" | grep -oE '[0-9]+ fuzzy' | grep -oE '^[0-9]+')
	total=$(( ${n_tr:-0} + ${n_un:-0} + ${n_fz:-0} ))

	if [ "$total" -eq 0 ]; then
		echo "$po: no messages" >&2
		exit 1
	fi

	pct=$(( 100 * ${n_tr:-0} / total ))

	if printf '%s\n' "$listed" | grep -qx "$code"; then
		[ "$pct" -ge "$FLOOR" ] && continue
		if printf '%s\n' "$was_listed" | grep -qx "$code"; then
			thin="$thin $code ($pct%)"
		else
			added="$added $code ($pct%)"
		fi
	elif [ "$pct" -ge "$FLOOR" ]; then
		ready="$ready $code ($pct%)"
	fi
done

if [ -n "$ready" ]; then
	echo "note: at or above $FLOOR% and absent from src/LanguageList.cpp:$ready"
fi

if [ -n "$thin" ]; then
	echo "note: offered and below $FLOOR%, left alone:$thin"
fi

if [ -n "$added" ]; then
	echo
	echo "src/LanguageList.cpp adds languages below $FLOOR% translated:$added"
	echo "Finish the catalog before offering it."
	exit 1
fi

echo "LanguageList.cpp: OK ($(printf '%s\n' "$listed" | wc -l | tr -d ' ') catalogs offered, floor $FLOOR%)"
