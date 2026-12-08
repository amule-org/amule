#! /bin/bash

# Regenerates docs/man/po/manpages.pot from the English masters. Counterpart to
# scripts/update-po.sh for the application catalogs.
#
# Run after editing any English manpage master (docs/man/*.1.in or
# src/utils/*/docs/*.1.in) and commit docs/man/po/manpages.pot. Weblate merges
# it into the language catalogs.

die () {
	local ERR_CODE=$?
	[[ $ERR_CODE == 0 ]] && return

	local EXIT_CODE=$1
	shift
	local MESSAGE=( "$@" )

	[[ ${MESSAGE[*]} != "" ]] && echo "${MESSAGE[@]}" >&2
	exit "${EXIT_CODE}"
}

usage() {
	echo "Regenerates docs/man/po/manpages.pot from the English manpage masters"
	echo
	echo "Usage: $0 [-a | --all] [-h | --help]"
	echo "  -a"
	echo "  --all        Also merge docs/man/po/manpages.pot into all docs/man/po/manpages-*.po files"
	echo "  -h"
	echo "  --help       Display this help message"
}

# Parsed by hand: the BSD getopt on macOS knows no long options.
MERGE_CATALOGS=false

for ARG in "$@"; do
	case "${ARG}" in
	-a | --all )
		MERGE_CATALOGS=true
		;;
	-h | --help )
		usage
		exit 0
		;;
	* )
		usage
		echo "Unknown option: ${ARG}" >&2
		exit 10
		;;
	esac
done

GIT_ROOT=$(git rev-parse --show-toplevel)
[[ ${PWD} == "${GIT_ROOT}" ]]
die 12 \
	" The current path is: '${PWD}'" \
	$'\n' \
	"This script must be run in '${GIT_ROOT}'"

if ! command -v po4a &>/dev/null; then
	echo "Error: po4a not found. Install po4a (https://po4a.org)." >&2
	exit 20
fi

if ! command -v msgmerge &>/dev/null; then
	echo "Error: msgmerge not found. Install gettext." >&2
	exit 21
fi

if ! command -v msgcat &>/dev/null; then
	echo "Error: msgcat not found. Install gettext." >&2
	exit 22
fi

# Generate separately so a po4a failure leaves the committed template intact.
POT_WORK=$(mktemp -d "${GIT_ROOT}/docs/man/po/.update-manpages-po.XXXXXX")
die 23 "failed to create temporary catalog directory"
trap 'rm -rf "${POT_WORK}"' EXIT
NEW_POT="${POT_WORK}/manpages.pot"

# The build-time po4a.config.in uses absolute paths so po4a can land its
# rendered outputs in the build dir. For pot-only updates we want
# docs/man-relative paths instead -- otherwise po4a stamps every #: source
# reference in manpages.pot with the developer's absolute file path, and
# the commit becomes machine-specific.
#
# Materialise a temp config with the CMake variable refs collapsed back to
# what they used to be in the legacy hand-written po4a.config (docs/man as
# the working directory). The template and catalogs po4a writes go to the
# work directory, so the committed catalogs stay untouched.
sed \
	-e "s|@CMAKE_CURRENT_SOURCE_DIR@/||g" \
	-e "s|@CMAKE_CURRENT_BINARY_DIR@/||g" \
	-e "s|@CMAKE_SOURCE_DIR@|../..|g" \
	-e "s|@CMAKE_BINARY_DIR@|../..|g" \
	-e "/^\[po4a_paths\]/s|po/manpages|${POT_WORK#"${GIT_ROOT}/docs/man/"}/manpages|g" \
	"${GIT_ROOT}/docs/man/po4a.config.in" > "${POT_WORK}/po4a.config"
die 30 "failed to materialise temporary po4a.config"

cd "${GIT_ROOT}/docs/man"
echo "Updating docs/man/po/manpages.pot ..."
# --no-translations: skip rendering of *.{lang}.1.in -- those are built
# from CMake at build time, not from this script.
# --force: regenerate the .pot even when po4a thinks it's up to date.
# --porefs file: record "#: amule.1.in" rather than "#: amule.1.in:42", the
# po4a counterpart of update-po.sh's --add-location=file. Manpage sources
# reflow constantly, so line-numbered references made every edit rewrite the
# reference block of every manpage catalog; the file name is the part that
# carries context for translators.
po4a --no-translations --force --porefs file "${POT_WORK}/po4a.config"
die 31 "po4a failed"

[[ -s "${NEW_POT}" ]]
die 31 "po4a wrote no template"

# Sets in_header=1 while awk is inside the header entry's msgstr. A message
# can contain "POT-Creation-Date:" text of its own.
# shellcheck disable=SC2016 # awk program text, not shell
HEADER_AWK='
	/^msgid / { header = ($0 == "msgid \"\""); translation = 0 }
	/^msgstr / { translation = 1 }
	/^"/ && !translation { header = 0 }
	{ in_header = header && translation }
'

# Same content comparison as update-po.sh: ignore the extraction time,
# references and entry ordering, keep everything translators see.
#
# Writes PREFIX.canonical (unwrapped, sorted) and PREFIX.content (compared).
canonical_content() {
	local INPUT=$1
	local PREFIX=$2
	msgcat --no-wrap --no-location --sort-output "${INPUT}" \
		--output-file="${PREFIX}.canonical" || return
	awk "${HEADER_AWK}"'
		in_header && /^"POT-Creation-Date: / { next }
		{ print }
	' "${PREFIX}.canonical" > "${PREFIX}.content"
}

canonical_content "${NEW_POT}" "${POT_WORK}/new"
die 34 "failed to normalize regenerated template"

if [[ -f po/manpages.pot ]]; then
	# A malformed committed template, e.g. one with conflict markers, must not
	# prevent regeneration from repairing it.
	if ! canonical_content po/manpages.pot "${POT_WORK}/old" 2>/dev/null; then
		echo "docs/man/po/manpages.pot is not a valid catalog; regenerating it with a new creation date."
	# Without --all the date is kept even when strings change: two pull
	# requests that each bumped this one header line would always conflict.
	elif ! ${MERGE_CATALOGS} || cmp -s "${POT_WORK}/old.content" "${POT_WORK}/new.content"; then
		# po4a writes the whole header on one line, so replace only the value.
		awk "${HEADER_AWK}"'
			FNR == NR {
				if (in_header && /^"POT-Creation-Date: /) {
					previous_date = $0
					sub(/^"POT-Creation-Date: /, "", previous_date)
					sub(/\\n"$/, "", previous_date)
				}
				next
			}
			in_header && /^(msgstr )?"/ && previous_date != "" {
				sub(/POT-Creation-Date: [^\\"]*/, "POT-Creation-Date: " previous_date)
			}
			{ print }
		' "${POT_WORK}/old.canonical" "${NEW_POT}" > "${NEW_POT}.tmp"
		die 35 "failed to preserve template creation date"
		mv "${NEW_POT}.tmp" "${NEW_POT}"
		die 35 "failed to install preserved template creation date"
	fi
fi
mv "${NEW_POT}" po/manpages.pot
die 36 "failed to install regenerated template"

# Weblate merges the template into the language catalogs, so a pull request
# that changes a master commits only the template and cannot conflict on them.
if ! ${MERGE_CATALOGS}; then
	echo "Done. Commit docs/man/po/manpages.pot; Weblate merges it into the language catalogs."
	exit 0
fi

echo "Merging docs/man/po/manpages.pot into each docs/man/po/manpages-*.po ..."
# The flags po4a uses for the catalogs it merges itself.
for po in po/manpages-*.po; do
	echo "  docs/man/${po}"
	msgmerge --quiet --previous --add-location=file --no-wrap --backup=none --update "${po}" po/manpages.pot
	die 32 "msgmerge failed on ${po}"
done

echo "Done."
exit 0
