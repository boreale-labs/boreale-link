#!/usr/bin/env bash
# Two host agents on a real Mosquitto, linked as a group: each publishes its
# card, a request shows on the other console, the link holds once both list
# each other, the play time of one is taken by the other (its history asked
# for and answered a day a message, a finished day read from the broker), and
# unlinking on one side cleans both. PlayGuard's part (it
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
# What the linked consoles ask and answer each other about their play time.
mosquitto_sub -p "$PORT" -v -t "boreale/+/playguard/+/want" -t "boreale/+/playguard/+/days" -F '%t %r %p' > "$WORK/asks" 2>&1 &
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

# A's dated history, as its PlayGuard keeps it; B's parent chose to take all of it.
mkdir -p "$NAND_A/activity"
cat > "$NAND_A/activity/2025.json" <<JSON
{
 "schema": 1,
 "source": "PlayGuard",
 "rows": [
  {"date":"2025-12-30","name":"Star Meadow","seconds":1200,"source":"console","title_id":"0100aaaabbbbcccc"},
  {"account":"Ana","date":"2025-12-30","name":"Star Meadow","seconds":900,"source":"console","title_id":"0100aaaabbbbcccc"},
  {"date":"2025-12-31","name":"Pebble Kart","seconds":600,"source":"console","title_id":"0100ddddeeeeffff"}
 ]
}
JSON
cat > "$NAND_A/activity/2026.json" <<JSON
{
 "schema": 1,
 "source": "PlayGuard",
 "rows": [
  {"date":"2026-01-02","name":"Star Meadow","seconds":300,"source":"console","title_id":"0100aaaabbbbcccc"},
  {"date":"2026-01-02","name":"Old Save","seconds":7200,"source":"import:old.csv:2026-01-05"},
  {"date":"2026-01-05","name":"Pebble Kart","seconds":60,"source":"console","title_id":"0100ddddeeeeffff"}
 ]
}
JSON
printf '{"schema":1,"consoles":[{"id":"%s","mode":"all"}]}\n' "$A" > "$NAND_B/group_history.json"
PEER_A="$NAND_B/sync/peers/$A"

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

# B takes A's play time: its whole history, asked for and answered a day a message.
check "B asks A for its whole history" "$WORK/asks" "^boreale/$B/playguard/$A/want 0 \{\"schema\":1,\"seq\":[0-9]+,\"from\":null,"
check "A answers a day a message, with the progress" "$WORK/asks" "^boreale/$A/playguard/$B/days 0 \{\"schema\":1,\"seq\":[0-9]+,\"date\":\"2025-12-30\",\"page\":0,\"n\":1,\"of\":4,"
check "A says when it has sent everything" "$WORK/asks" "^boreale/$A/playguard/$B/days 0 \{\"schema\":1,\"seq\":[0-9]+,\"done\":true,\"n\":4,\"of\":4,\"first\":\"2025-12-30\",\"through\":\"2026-01-05\"\}"
check "B puts A's history away, a file a year" "$PEER_A/2025.json" "\{\"date\":\"2025-12-30\",\"title_id\":\"0100aaaabbbbcccc\",\"name\":\"Star Meadow\",\"account\":\"Ana\",\"seconds\":900\}"
check "B has the next year too" "$PEER_A/2026.json" "\"date\":\"2026-01-05\",.*\"name\":\"Pebble Kart\""
if grep -q "Old Save" "$PEER_A/2026.json" 2>/dev/null; then echo "FAIL a row A had imported from a file was sent"; FAILED=1; else echo "ok   what A imported from a file stays on A"; fi
check "B's index: the days held and the answer over" "$PEER_A/index.json" "\"covered\":\[\[\"2025-12-30\",\"2026-01-05\"\]\],\"days\":7,.*\"floor\":\{\"done\":true,\"from\":null\},.*\"state\":\"done\""
check "B's request leaves the broker" "$WORK/asks" "^boreale/$B/playguard/$A/want 0 \$"
# A finished day A keeps on the broker (published by hand here) is taken as it comes.
mosquitto_pub -p "$PORT" -r -t "boreale/$A/playguard/activity/2026-01-06" -m '{"schema":1,"source":"agent","ts":1791000000,"local_date":"2026-01-06","final":true,"total_s":720,"homebrew_s":0,"per_app":[{"app_id":"0100AAAABBBBCCCC","s":720,"min":12}],"per_account":null}'
check "B takes a finished day from the broker" "$PEER_A/2026.json" "\{\"date\":\"2026-01-06\",\"title_id\":\"0100aaaabbbbcccc\",\"seconds\":720,\"via\":\"broker\"\}" 30
check "B's index counts it" "$PEER_A/index.json" "\"covered\":\[\[\"2025-12-30\",\"2026-01-06\"\]\],\"days\":8"
if [ -e "$NAND_A/sync/peers/$B/2026.json" ]; then echo "FAIL A kept days B never gave"; FAILED=1; else echo "ok   A keeps nothing B did not give"; fi

# The quota changed on B (a new revision) reaches A.
playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":2,\"quota_min\":90,\"members\":[{\"id\":\"$A\",\"state\":\"linked\"}]}"
check "A takes the group's new quota" "$NAND_A/group.json" "\"rev\":2,\"quota_min\":90"

# B goes away without a word (its process killed): A knows it is lost.
exec 4>&-
kill "${PIDS[4]}" 2>/dev/null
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
gone "B erases what A gave of its play time" "$PEER_A"
gone "A erases what it kept of B" "$NAND_A/sync/peers/$B"
if tac "$WORK/cards" | grep -m1 "^boreale/$A/" | grep -q '"id":null,.*"members":\[\]'; then echo "ok   A's last card: no group"; else echo "FAIL A's last card still has a group"; FAILED=1; fi
if tac "$WORK/cards" | grep -m1 "^boreale/$B/" | grep -q '"id":null,.*"members":\[\]'; then echo "ok   B's last card: no group"; else echo "FAIL B's last card still has a group"; FAILED=1; fi
check "A sees B as a console of the broker again" "$NAND_A/sync/group_view.json" "\"active\":false,.*\"id\":\"$B\",.*\"status\":\"seen\""

if grep -nE "$A|$B|127\.0\.0\.1|Ana|Star Meadow" "$WORK/a/sdmc:/config/boreale/agent.log" "$WORK/b/sdmc:/config/boreale/agent.log" | head -n 5 | grep .; then
    echo "FAIL a journal holds the broker's address, a console id, an account or a game"; FAILED=1
else
    echo "ok   the journals hold no address, no id, no account and no game"
fi

if [ "$FAILED" -ne 0 ]; then
    echo "--- A"; tail -n 5 "$WORK/a.out"; grep -a "group" "$WORK/a/sdmc:/config/boreale/agent.log" | tail -n 40
    echo "--- B"; tail -n 5 "$WORK/b.out"; grep -a "group" "$WORK/b/sdmc:/config/boreale/agent.log" | tail -n 40
    echo "--- cards"; cut -c1-260 "$WORK/cards" | tail -n 20
    echo "--- play time"; cut -c1-200 "$WORK/asks" | tail -n 12; grep -a "gact" "$WORK/a/sdmc:/config/boreale/agent.log" | tail -n 15; grep -a "gact" "$WORK/b/sdmc:/config/boreale/agent.log" | tail -n 25
    echo "--- views"; cat "$NAND_A/sync/group_view.json" "$NAND_B/sync/group_view.json" 2>/dev/null
fi
exit "$FAILED"
