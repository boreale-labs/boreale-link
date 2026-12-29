#!/usr/bin/env bash
# Two host agents on a real Mosquitto, linked as a group: each publishes its
# card, a request shows on the other console, the link holds once both list
# each other, and unlinking on one side cleans both. PlayGuard's part (it
# writes group.json behind the PIN, then closes) is played by hand here.
# Needs mosquitto and mosquitto-clients; the agent built (make -C agent/host).
# Exit 0 when every check passed.
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=${BIN:-$HERE/out/boreale-link-host}
# Its own port: smoke.sh takes 18831 and the one after for its second broker.
PORT=${PORT:-18851}
A=aaaa0001
B=bbbb0002
WORK=$(mktemp -d)
chmod 755 "$WORK"
FAILED=0
PIDS=()

cleanup() {
    exec 3>&- 4>&- 2>/dev/null || true
    for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done
    rm -rf "$WORK"
}
trap cleanup EXIT

wait_for() {
    local i
    for ((i = 0; i < ${3:-15} * 10; i++)); do
        grep -Eq -- "$2" "$1" 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}
check() {   # check <name> <file> <regex> [seconds]
    if wait_for "$2" "$3" "${4:-15}"; then echo "ok   $1"; else echo "FAIL $1 (no match for: $3)"; FAILED=1; fi
}
gone() {    # gone <name> <file> [seconds]
    local i
    for ((i = 0; i < ${3:-15} * 10; i++)); do
        [ ! -e "$2" ] && { echo "ok   $1"; return 0; }
        sleep 0.1
    done
    echo "FAIL $1 ($2 is still there)"; FAILED=1
}

printf 'listener %s 127.0.0.1\nallow_anonymous true\npersistence false\n' "$PORT" > "$WORK/mosquitto.conf"
MOSQUITTO=$(command -v mosquitto || echo /usr/sbin/mosquitto)
cp "$MOSQUITTO" "$WORK/mosq"
"$WORK/mosq" -c "$WORK/mosquitto.conf" > "$WORK/mosquitto.log" 2>&1 &
PIDS+=($!)
sleep 1
if ! kill -0 "${PIDS[0]}" 2>/dev/null; then
    echo "FAIL the broker did not start:"; cat "$WORK/mosquitto.log"
    exit 1
fi
mosquitto_sub -p "$PORT" -v -t "boreale/+/playguard/group" -F '%t %r %p' > "$WORK/cards" 2>&1 &
PIDS+=($!)

# console <dir> <id> <name>: an SD card with the broker and PlayGuard installed.
console() {
    local sd="$WORK/$1/sdmc:"
    mkdir -p "$sd/config/boreale/apps" "$sd/switch" "$sd/config/playguard/nand/sysmmc/sync"
    cat > "$sd/config/boreale/link.conf" <<CONF
schema=1
enabled=1
host=127.0.0.1
port=$PORT
tls=0
allow_anonymous=1
console_id=$2
console_name=$3
topic_prefix=boreale
discovery_prefix=homeassistant
CONF
    printf 'schema=1\ncheck_versions=0\ncheck_clock=0\nlog_level=verbose\n' > "$sd/config/boreale/agent.conf"
    printf 'schema=1\nname=PlayGuard\nversion=1.5.0\nnro=switch/PlayGuard.nro\npublish=1\n' > "$sd/config/boreale/apps/playguard.conf"
    : > "$sd/switch/PlayGuard.nro"
    printf 'schema=1\nread_only=0\nfirmware=22.0.0\n' > "$sd/config/playguard/nand/sysmmc/sync/nro_state.txt"
    printf 'schema=1\npolicy=auto\n' > "$sd/config/playguard/sync.conf"
    printf 'spent 2100\n' > "$WORK/$1.init"
}
console a "$A" "Living room"
console b "$B" "Bedroom"
NAND_A="$WORK/a/sdmc:/config/playguard/nand/sysmmc"
NAND_B="$WORK/b/sdmc:/config/playguard/nand/sysmmc"

mkfifo "$WORK/in_a" "$WORK/in_b"
exec 3<>"$WORK/in_a" 4<>"$WORK/in_b"
"$BIN" "$WORK/a" "$WORK/a.init" < "$WORK/in_a" > "$WORK/a.out" 2>&1 &
PIDS+=($!)
"$BIN" "$WORK/b" "$WORK/b.init" < "$WORK/in_b" > "$WORK/b.out" 2>&1 &
PIDS+=($!)
check "console A starts" "$WORK/a.out" '^READY$'
check "console B starts" "$WORK/b.out" '^READY$'

# playguard <fd> <file> <json>: PlayGuard opens, writes group.json (the parent, behind the PIN), and closes.
playguard() {
    printf 'pg open 1.5.0\npg foreground 1\n' >&"$1"
    sleep 1.5
    printf '%s\n' "$3" > "$2"
    printf 'pg foreground 0\npg close\n' >&"$1"
}

check "A's card: its name and model, no group" "$WORK/cards" "^boreale/$A/playguard/group [01] \{\"schema\":1,\"name\":\"[^\"]+\",\"model\":\"[a-z0-9]+\",\"id\":null,.*\"members\":\[\]\}"
check "B's card: its name, no group" "$WORK/cards" "^boreale/$B/playguard/group [01] \{\"schema\":1,\"name\":\"[^\"]+\",.*\"id\":null"
check "A sees B on the broker" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",\"name\":\"[^\"]+\",.*\"status\":\"seen\""

playguard 3 "$NAND_A/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":120,\"members\":[{\"id\":\"$B\",\"state\":\"asked\"}]}"
check "A asks: its card says so" "$WORK/cards" "^boreale/$A/playguard/group 0 .*\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":120,.*\{\"id\":\"$B\",\"state\":\"asked\"\}"
check "B is shown the request, with the quota it would join" "$NAND_B/sync/group_view.json" "\"id\":\"$A\",\"name\":\"[^\"]+\",.*\"status\":\"request\",.*\"group\":\"7f3a9c21\",\"quota_min\":120"
check "A waits" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"waiting\""
if [ -e "$NAND_B/group.json" ]; then echo "FAIL B joined without its parent"; FAILED=1; else echo "ok   B joins nothing on its own"; fi

playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":120,\"members\":[{\"id\":\"$A\",\"state\":\"linked\"}]}"
check "B accepts: its card lists A" "$WORK/cards" "^boreale/$B/playguard/group 0 .*\"id\":\"7f3a9c21\",.*\{\"id\":\"$A\",\"state\":\"linked\"\}"
check "A's agent confirms the link in group.json" "$NAND_A/group.json" "\{\"id\":\"$B\",\"state\":\"linked\"\}"
check "A's card says linked" "$WORK/cards" "^boreale/$A/playguard/group 0 .*\{\"id\":\"$B\",\"state\":\"linked\"\}"
check "A's view: linked, online" "$NAND_A/sync/group_view.json" "\"active\":true,.*\"id\":\"$B\",.*\"status\":\"linked\",\"online\":true"
check "B's view: linked, online" "$NAND_B/sync/group_view.json" "\"active\":true,.*\"id\":\"$A\",.*\"status\":\"linked\",\"online\":true"
check "A reads B's play time" "$WORK/a/sdmc:/config/boreale/agent.log" "linked console .* min played"

# The quota changed on B (a new revision) reaches A.
playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":2,\"quota_min\":90,\"members\":[{\"id\":\"$A\",\"state\":\"linked\"}]}"
check "A takes the group's new quota" "$NAND_A/group.json" "\"rev\":2,\"quota_min\":90"

# B goes away without a word (its process killed): A knows it is lost.
exec 4>&-
kill "${PIDS[3]}" 2>/dev/null
check "A sees B offline, still linked" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"linked\",\"online\":false" 90
exec 4<>"$WORK/in_b"
: > "$WORK/b.out"
"$BIN" "$WORK/b" "$WORK/b.init" < "$WORK/in_b" > "$WORK/b.out" 2>&1 &
PIDS+=($!)
check "console B starts again" "$WORK/b.out" '^READY$'
check "B is back, linked" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"linked\",\"online\":true" 30

# B unlinks: both sides are cleaned.
playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":2,\"quota_min\":90,\"members\":[{\"id\":\"$A\",\"state\":\"left\"}]}"
gone "A drops the link: its group.json is removed" "$NAND_A/group.json"
gone "B's own entry goes once A has seen it: its group.json is removed" "$NAND_B/group.json"
if tac "$WORK/cards" | grep -m1 "^boreale/$A/" | grep -q '"id":null,.*"members":\[\]'; then echo "ok   A's last card: no group"; else echo "FAIL A's last card still has a group"; FAILED=1; fi
if tac "$WORK/cards" | grep -m1 "^boreale/$B/" | grep -q '"id":null,.*"members":\[\]'; then echo "ok   B's last card: no group"; else echo "FAIL B's last card still has a group"; FAILED=1; fi
check "A sees B as a console of the broker again" "$NAND_A/sync/group_view.json" "\"active\":false,.*\"id\":\"$B\",.*\"status\":\"seen\""

if grep -nE "$A|$B|127\.0\.0\.1" "$WORK/a/sdmc:/config/boreale/agent.log" | head -n 5 | grep .; then
    echo "FAIL the journal holds the broker's address or a console id"; FAILED=1
else
    echo "ok   the journal holds no address and no id"
fi

if [ "$FAILED" -ne 0 ]; then
    echo "--- A"; tail -n 5 "$WORK/a.out"; grep -a "group" "$WORK/a/sdmc:/config/boreale/agent.log" | tail -n 40
    echo "--- B"; tail -n 5 "$WORK/b.out"; grep -a "group" "$WORK/b/sdmc:/config/boreale/agent.log" | tail -n 40
    echo "--- cards"; cut -c1-260 "$WORK/cards" | tail -n 20
    echo "--- views"; cat "$NAND_A/sync/group_view.json" "$NAND_B/sync/group_view.json" 2>/dev/null
fi
exit "$FAILED"
