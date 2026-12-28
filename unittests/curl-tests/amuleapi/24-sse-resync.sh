#!/usr/bin/env bash
#
# amuleapi 24-sse-resync — typed `resync` event + log_appended.
#
# Wire contract:
#   * the `resync` event is a typed event, not a `: replay-gap` SSE
#     comment. It's a synthetic per-subscriber event (never on the
#     shared bus) with payload:
#       {"reason":"gap"|"restart","since_id":N,"newest_id":M}
#     - reason=gap     — Last-Event-ID < OldestId; events evicted
#                        before this subscriber could read them
#     - reason=restart — Last-Event-ID > NewestId; client's id is
#                        from a prior daemon process (per-process
#                        ids reset on restart)
#     id: <newest_id> so the client's EventSource resumes from the
#     current high water on the next reconnect.
#   * `log_appended` event: published from the refresher when
#     amuled's amule log grows. Payload:
#       {"lines":["...","..."]}
#     Batches all new lines from one tick into one event.
#     log_appended is best-effort to trigger in a smoke (amuled
#     logs sparsely during normal operation); the unit test
#     `EventDiffTest` covers the cold-start gate, batching, JSON
#     escaping, truncation, and idle ticks deterministically.

set -u
set -o pipefail

. "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

BIN=${AMULEAPI_BIN:?orchestrator must export AMULEAPI_BIN}
CONFIG_DIR=${AMULEAPI_CONFIG_DIR:?orchestrator must export AMULEAPI_CONFIG_DIR}
LOG=${AMULEAPI_LOG:-/tmp/amuleapi.log}
# The daemon this smoke drives. Defaults are the orchestrator's, but every
# value is overridable so the suite can be pointed at a daemon that is not
# on the stock EC port; hardcoding them here made that impossible.
EC_HOST=${EC_HOST:-127.0.0.1}
EC_PORT=${EC_PORT:-4712}
EC_PASSWORD=${EC_PASSWORD:-amule}
# The HTTP port the rewritten config must bind is the one $HOST names.
HTTP_PORT=${HOST##*:}

SSE=$(mktemp -t amuleapi_24-sse-resync.XXXXXX)
_on_exit 'rm -f "$SSE"'

_preflight

echo "amuleapi 24-sse-resync smoke @ $HOST"

# Bounce the daemon with a tiny [Streaming]/EventBusRingCapacity so
# the gap case (Last-Event-ID < OldestId) is reachable in a smoke
# window. The production default is 16384, well past anything the
# refresher emits in a 20 s wait against an idle daemon. Other
# defaults are preserved from the orchestrator's first-run write.
pkill -f "amuleapi --config-dir=$CONFIG_DIR" 2>/dev/null
sleep 1
cat > "$CONFIG_DIR/amuleapi.conf" <<EOF
[Server]
BindAddress=127.0.0.1
Port=$HTTP_PORT

[EC]
Host=$EC_HOST
Port=$EC_PORT

[Auth]
LoginFailureWindowSeconds=60
LoginFailureThreshold=5
LoginLockoutSeconds=300

[Streaming]
EventBusRingCapacity=4
EOF
_seed_amuleapi "$BIN" "$CONFIG_DIR"
"$BIN" --config-dir="$CONFIG_DIR" \
	--host="$EC_HOST" --port="$EC_PORT" \
	> "$LOG" 2>&1 &
_wait_health "$API" 15 || _die "daemon did not come back up after the bus restart"
# Re-login: the bus restart minted a new daemon process, so the
# token from before the bounce is unrelated (its rate-limit bucket
# is empty too).
ADMIN_TOKEN=$(_login "$ADMIN_PASS")
[ -n "$ADMIN_TOKEN" ] || _die "admin login failed after bounce"

# Deterministically rotate the ring past id 1 instead of hoping the
# ambient refresher emits >capacity events in a fixed sleep (flaky on
# a quiet daemon). With the bus at 4 slots, a few add/delete cycles —
# each a download_added + download_removed the refresher observes on
# its next tick — guarantee OldestId climbs above 1. Each op is spaced
# past one tick so the refresher can't coalesce an add+delete pair
# into a no-op. End on a delete so the queue is clean for test 4.
#
# A subscriber has to be attached for all of it. The refresher stops diffing
# once nothing has been subscribed for a few ticks, and this loop runs for
# ~17 s, so without one the ring would never rotate and the gap case below
# would be unreachable -- Last-Event-ID: 1 would land above an empty bus's
# newest and report `restart` instead.
FILL_SUB=$(mktemp -t amuleapi_24_fillsub.XXXXXX)
(curl -s -m 30 -N -H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/events" > "$FILL_SUB" 2>&1) &
FILL_PID=$!
sleep 1
for _ in 1 2 3 4; do
	curl -s -o /dev/null -X POST -H "Authorization: Bearer $ADMIN_TOKEN" \
		-H "Content-Type: application/json" \
		-d "{\"links\":[\"$TEST_LINK\"]}" "$API/downloads"
	sleep 2
	curl -s -o /dev/null -X DELETE -H "Authorization: Bearer $ADMIN_TOKEN" \
		"$API/downloads/$TEST_HASH"
	sleep 2
done
# Final settle so the last download_removed is in the ring, then drop the
# subscriber that kept the refresher diffing.
sleep 1
kill $FILL_PID 2>/dev/null
wait $FILL_PID 2>/dev/null
rm -f "$FILL_SUB"

# --- 1. resync(reason=gap) — Last-Event-ID below OldestId. -------
#
# After 8 s of refresher ticks the 32-slot ring has rotated past
# id 1, so `Last-Event-ID: 1` is in the gap range. Expect the
# synthetic `resync` event first.
: > "$SSE"
(curl -s -m 3 -N \
	-H "Last-Event-ID: 1" \
	-H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/events" >> "$SSE" 2>&1) &
PID=$!
sleep 2.5
kill $PID 2>/dev/null
wait $PID 2>/dev/null

if grep -q "^event: resync$" "$SSE"; then
	_pass "resync event fires when Last-Event-ID is below OldestId"
else
	_fail "resync(gap) event" \
		"no 'event: resync' line in stream; sample: $(head -20 "$SSE")"
fi

# Payload should be JSON with reason=gap, since_id=1, newest_id>0.
RESYNC_DATA=$(grep -A2 "^event: resync$" "$SSE" \
	| grep "^data: " | head -1 | sed 's/^data: //')
if [ -n "$RESYNC_DATA" ]; then
	REASON=$(echo "$RESYNC_DATA" | jq -r .reason 2>/dev/null)
	SINCE=$(echo "$RESYNC_DATA" | jq -r .since_id 2>/dev/null)
	NEWEST=$(echo "$RESYNC_DATA" | jq -r .newest_id 2>/dev/null)
	if [ "$REASON" = "gap" ]; then
		_pass "resync.reason == 'gap'"
	else
		_fail "resync.reason for gap case" "expected 'gap', got '$REASON' from $RESYNC_DATA"
	fi
	if [ "$SINCE" = "1" ]; then
		_pass "resync.since_id echoes the client-sent Last-Event-ID"
	else
		_fail "resync.since_id" "expected 1, got '$SINCE'"
	fi
	if [ -n "$NEWEST" ] && [ "$NEWEST" != "null" ] && [ "$NEWEST" -gt 0 ] 2>/dev/null; then
		_pass "resync.newest_id is a positive integer ($NEWEST)"
	else
		_fail "resync.newest_id" "expected positive int, got '$NEWEST'"
	fi
else
	_fail "resync data line" "no 'data:' line under resync event in $SSE"
fi

# A `: replay-gap` SSE comment must NOT appear —
# the resync is a typed event.
if grep -q "^: replay-gap$" "$SSE"; then
	_fail "no ': replay-gap' comment" \
		"': replay-gap' comment appears alongside resync event — should not"
else
	_pass "no ': replay-gap' comment is emitted alongside the resync event"
fi

# --- 2. resync(reason=restart) — Last-Event-ID above NewestId. ---
: > "$SSE"
(curl -s -m 3 -N \
	-H "Last-Event-ID: 999999999999" \
	-H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/events" >> "$SSE" 2>&1) &
PID=$!
sleep 2.5
kill $PID 2>/dev/null
wait $PID 2>/dev/null

if grep -q "^event: resync$" "$SSE"; then
	_pass "resync event fires when Last-Event-ID is above NewestId"
else
	_fail "resync(restart) event" \
		"no 'event: resync' line; sample: $(head -10 "$SSE")"
fi
RESYNC_DATA=$(grep -A2 "^event: resync$" "$SSE" \
	| grep "^data: " | head -1 | sed 's/^data: //')
REASON=$(echo "$RESYNC_DATA" | jq -r .reason 2>/dev/null)
if [ "$REASON" = "restart" ]; then
	_pass "resync.reason == 'restart' for above-NewestId case"
else
	_fail "resync.reason for restart case" \
		"expected 'restart', got '$REASON' from $RESYNC_DATA"
fi

# --- 3. resync.id == newest_id so the client's next reconnect ----
#     resumes from the high water (no resync loop).
RESYNC_ID=$(grep -B1 "^data: {.reason" "$SSE" | grep "^id: " | head -1 | sed 's/^id: //')
NEWEST_FROM_PAYLOAD=$(echo "$RESYNC_DATA" | jq -r .newest_id 2>/dev/null)
if [ -n "$RESYNC_ID" ] && [ "$RESYNC_ID" = "$NEWEST_FROM_PAYLOAD" ]; then
	_pass "resync event id == newest_id ($RESYNC_ID) — no resync loop on next reconnect"
else
	_fail "resync event id matches newest_id" \
		"frame id='$RESYNC_ID' payload newest_id='$NEWEST_FROM_PAYLOAD' — must match"
fi

# --- 4. log_appended — best-effort: trigger via POST /downloads. -
#
# amuled logs sparsely during normal operation, so this test is
# best-effort. If no log_appended fires within the window we SKIP
# rather than fail (EventDiffTest covers the wiring deterministically).
# When the event DOES fire, validate the payload shape.

# First clear any prior in-queue test artifact so the POST
# below actually does work (and potentially logs).
curl -s -X DELETE -H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/downloads/$TEST_HASH" > /dev/null 2>&1 || true
sleep 3

: > "$SSE"
(curl -s -m 14 -N \
	-H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/events" >> "$SSE" 2>&1) &
PID=$!
sleep 2
curl -s -X POST -H "Authorization: Bearer $ADMIN_TOKEN" \
	-H "Content-Type: application/json" \
	-d "{\"links\":[\"$TEST_LINK\"]}" \
	"$API/downloads" > /dev/null
sleep 11
kill $PID 2>/dev/null
wait $PID 2>/dev/null

LOG_EVENT_COUNT=$(grep -c "^event: log_appended$" "$SSE" || true)
if [ "$LOG_EVENT_COUNT" -ge 1 ]; then
	_pass "log_appended event observed ($LOG_EVENT_COUNT events) — wire path confirmed"
	# Validate payload shape: must have a .lines array of strings.
	LOG_DATA=$(grep -A2 "^event: log_appended$" "$SSE" \
		| grep "^data: " | head -1 | sed 's/^data: //')
	if echo "$LOG_DATA" | jq -e '.lines | type == "array"' >/dev/null 2>&1; then
		_pass "log_appended.data.lines is an array"
	else
		_fail "log_appended payload shape" \
			"expected {lines:[...]}, got: $LOG_DATA"
	fi
	if echo "$LOG_DATA" | jq -e '.lines | length > 0' >/dev/null 2>&1; then
		_pass "log_appended.data.lines is non-empty"
	else
		_fail "log_appended.data.lines length" \
			"empty lines array — refresher fired the event with no new lines"
	fi
else
	_skip "log_appended observable in smoke window (amuled logs are sparse; EventDiffTest covers the wiring)"
fi

# --- 5. resync(reason=idle) — the diff was skipped while nobody -----
# was subscribed, so no cursor from before that period is meaningful even
# when it is still in range. Published on the bus by the tick that resumes,
# after it re-establishes its baseline, rather than synthesised at connect:
# announcing first would put the client's re-GET before the baseline was
# rebuilt and lose whatever changed in between.
#
# Also asserts the filter bypass. `resync` carries no channel prefix, so a
# subscriber that asked for one unrelated channel must still receive it --
# a cache invalidation is not something a client can opt out of.
#
# The cursor starts in range, because `idle` is precisely the case where a
# client's id is valid and still cannot be trusted -- but it may not stay that
# way. The ring is 16 slots (EventBusRingCapacity=4 is clamped up to
# CEventBus::kMinCapacity), test 4 leaves the ISO in the queue so every tick
# publishes, and the grace ticks below keep publishing while nobody is
# subscribed. On a daemon with a source or two that is enough to evict the
# cursor, in which case connecting also synthesises a `resync(gap)` first. So
# scan every resync frame for the one this section is about rather than taking
# the first.
: > "$SSE"
(curl -s -m 4 -N -H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/events" >> "$SSE" 2>&1) &
PID=$!
sleep 3
kill $PID 2>/dev/null
wait $PID 2>/dev/null
IDLE_CURSOR=$(grep "^id: " "$SSE" | tail -1 | sed 's/^id: //')
[ -n "$IDLE_CURSOR" ] || IDLE_CURSOR=1

# The daemon notices that the subscriber above is gone when a write to it fails, so this needs a
# daemon with events. Five ticks without a subscriber then suspend the diff.
echo "    info: idling past the suspend threshold (cursor $IDLE_CURSOR)..."
sleep 15

: > "$SSE"
(curl -s -m 6 -N \
	-H "Last-Event-ID: $IDLE_CURSOR" \
	-H "Authorization: Bearer $ADMIN_TOKEN" \
	"$API/events?channels=servers" >> "$SSE" 2>&1) &
PID=$!
sleep 4
kill $PID 2>/dev/null
wait $PID 2>/dev/null

RESYNCS=$(awk '/^event: resync$/{f=1;next} f&&/^data: /{sub(/^data: /,"");print;f=0}' "$SSE")
IDLE_DATA=$(printf '%s\n' "$RESYNCS" | jq -c 'select(.reason == "idle")' 2>/dev/null | head -1)
if [ -n "$IDLE_DATA" ]; then
	_pass "resync(idle) fires on reconnect after the diff was suspended"
	_pass "resync(idle) reached a subscriber filtered to ?channels=servers (bypass holds)"
else
	_fail "resync(idle) event" \
		"no resync frame with reason=idle after idling past the threshold" \
		"cursor was $IDLE_CURSOR; resync frames seen: $(printf '%s' "$RESYNCS" | tr '\n' ' ')"
fi

# --- Summary. -----------------------------------------------------
_summary
