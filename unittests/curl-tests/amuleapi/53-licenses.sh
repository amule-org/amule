#!/usr/bin/env bash
#
# amuleapi 53-licenses -- GET /licenses.txt, the license texts that the About page links to.
#
# The text is compiled in: LICENSE.md, an empty line, docs/THIRDPARTY.md. It must match the files of
# this checkout, need no login, and answer a conditional request with a 304.
#
# Usage:
#   amuleapi --config-dir=/tmp/amuleapi-regtest &
#   ./53-licenses.sh
#
# Exits 0 on success, 1 on any failed assertion, 2 on bring-up error.

set -u
set -o pipefail

. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)

_preflight

echo "amuleapi 53-licenses @ $HOST"

_curl -H "Authorization: Bearer not-a-real-token" "$HOST/licenses.txt"
_assert_status 200 "GET /licenses.txt without a valid token"
case "$(_header content-type)" in
	"text/plain; charset=utf-8"*) _pass "Content-Type is UTF-8 text" ;;
	*) _fail "/licenses.txt Content-Type" "got: $(_header content-type)" ;;
esac
if { cat "$ROOT/LICENSE.md"; printf '\n\n'; cat "$ROOT/docs/THIRDPARTY.md"; } | cmp -s - "$CURL_BODY_FILE"; then
	_pass "the body is LICENSE.md and docs/THIRDPARTY.md in full"
else
	_fail "/licenses.txt body" "$CURL_SIZE bytes that differ from the files"
fi

ETAG=$(_header etag)
_curl -H "If-None-Match: $ETAG" "$HOST/licenses.txt"
_assert_status 304 "If-None-Match with the ETag"

_curl -I "$HOST/licenses.txt"
_assert_status 200 "HEAD /licenses.txt"

_curl -X POST "$HOST/licenses.txt"
_assert_status 405 "POST /licenses.txt"

_summary
