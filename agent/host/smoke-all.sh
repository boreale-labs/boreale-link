#!/usr/bin/env bash
# Every host smoke test at once, as CI runs them (the host-agent job). They
# spend their time waiting on the agent's own timers, so together they take
# what the longest one takes. Each has its broker on its own port; the three
# parts of smoke-group.sh run as three suites.
#   agent/host/smoke-all.sh [<folder for the logs>]
# Needs what the suites need (README.md). Exit 0 when every suite passed.
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
LOGS=${1:-$HERE/out/smoke}
mkdir -p "$LOGS"
rm -f "$LOGS"/*.log "$LOGS"/*.status

NAMES=()
PIDS=()
# suite <name> <command…>: in the background, its output, exit code and seconds kept.
suite() {
    local name=$1
    shift
    NAMES+=("$name")
    (
        start=$SECONDS
        "$@" > "$LOGS/$name.log" 2>&1
        echo "$? $((SECONDS - start))" > "$LOGS/$name.status"
    ) &
    PIDS+=($!)
}

suite smoke env PORT=18831 "$HERE/smoke.sh"
suite group-away env PART=away PORT=18851 "$HERE/smoke-group.sh"
suite group-bedtime env PART=bedtime PORT=18853 "$HERE/smoke-group.sh"
suite group-orders env PART=orders PORT=18855 "$HERE/smoke-group.sh"
suite outbox "$HERE/smoke-outbox.py"
suite link env PORT=18861 "$HERE/smoke-link.sh"
wait "${PIDS[@]}"

failed=0
for name in "${NAMES[@]}"; do
    read -r code seconds < "$LOGS/$name.status" || { code=1; seconds=0; }
    [ "$code" = 0 ] || failed=1
    [ -n "${GITHUB_ACTIONS:-}" ] && echo "::group::$name (exit $code, ${seconds} s)"
    [ -n "${GITHUB_ACTIONS:-}" ] || echo "== $name (exit $code, ${seconds} s)"
    cat "$LOGS/$name.log"
    [ -n "${GITHUB_ACTIONS:-}" ] && echo "::endgroup::"
done
# A group closed by default would hide them.
for name in "${NAMES[@]}"; do grep -H '^FAIL' "$LOGS/$name.log" | sed "s|^$LOGS/||"; done
exit "$failed"
