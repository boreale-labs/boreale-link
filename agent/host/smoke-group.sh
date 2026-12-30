#!/usr/bin/env bash
# Two host agents on a real Mosquitto, linked as a group: each publishes its
# card, a request shows on the other console, the link holds once both list
# each other, the group's quota is shared between the two (what one played is
# taken off the other's day, a console lost has its offline buffer set aside,
# a console alone keeps to its own), the play time of one is taken by the
# other (its history asked for and answered a day a message, a finished day
# read from the broker), and unlinking on one side cleans both. PlayGuard's part (it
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
subscribers() {
    mosquitto_sub -p "$PORT" -v -t "boreale/+/playguard/group" -F '%t %r %p' >> "$WORK/cards" 2>&1 &
    PIDS+=($!)
    mosquitto_sub -p "$PORT" -v -t "boreale/+/playguard/common" -t "boreale/+/playguard/state" -F '%t %r %p' >> "$WORK/topics" 2>&1 &
    PIDS+=($!)
    mosquitto_sub -p "$PORT" -v -t "boreale/+/playguard/people" -F '%t %r %p' >> "$WORK/people" 2>&1 &
    PIDS+=($!)
    # What the linked consoles ask and answer each other about their play time.
    mosquitto_sub -p "$PORT" -v -t "boreale/+/playguard/+/want" -t "boreale/+/playguard/+/days" -F '%t %r %p' >> "$WORK/asks" 2>&1 &
    PIDS+=($!)
}
subscribers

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

# On A the parent asks and leaves PlayGuard on screen: it saves, tells the agent
# (ReloadConfig) and stays open while the parent goes to accept on B.
printf 'pg open 1.5.0\npg foreground 1\n' >&3
sleep 1.5
printf '%s\n' "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":120,\"members\":[{\"id\":\"$B\",\"state\":\"asked\"}]}" > "$NAND_A/group.json"
printf 'pg reload\n' >&3
check "A asks: its card says so" "$WORK/cards" "^boreale/$A/playguard/group 0 .*\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":120,.*\{\"id\":\"$B\",\"state\":\"asked\"\}"
check "B is shown the request, with the quota it would join" "$NAND_B/sync/group_view.json" "\"id\":\"$A\",\"name\":\"[^\"]+\",.*\"status\":\"request\",.*\"group\":\"7f3a9c21\",\"quota_min\":120"
check "A waits" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"waiting\""
if [ -e "$NAND_B/group.json" ]; then echo "FAIL B joined without its parent"; FAILED=1; else echo "ok   B joins nothing on its own"; fi

playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":120,\"members\":[{\"id\":\"$A\",\"state\":\"linked\"}]}"
check "B accepts: its card lists A" "$WORK/cards" "^boreale/$B/playguard/group 0 .*\"id\":\"7f3a9c21\",.*\{\"id\":\"$A\",\"state\":\"linked\"\}"
check "A's agent confirms the link in group.json, PlayGuard still open on A" "$NAND_A/group.json" "\{\"id\":\"$B\",\"state\":\"linked\"\}"
check "A's view says linked while PlayGuard is open" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"linked\""
check "A's journal: the cards' change saved with PlayGuard open" "$WORK/a/sdmc:/config/boreale/agent.log" "change\(s\) from the cards, PlayGuard open: saved"
printf 'pg foreground 0\npg close\n' >&3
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

# The quota is shared: each console has played 35 min (the .init files), the
# parent's week is 120 min a day (rules.json, which PlayGuard writes). Without
# the rules the time is told, and nothing is lowered.
CA="^boreale/$A/playguard/common [01] "
CB="^boreale/$B/playguard/common [01] "
check "the common time is told before the rules are there, nothing lowered" "$WORK/topics" "$CA.*\"status\":\"ok\",.*\"quota_min\":90,.*\"applied\":false,.*\"others_min\":35" 90
RULES='{"schema":1,"active":true,"nominal":[120,120,120,120,120,120,120]}'
printf '%s\n' "$RULES" > "$NAND_A/rules.json"
printf '%s\n' "$RULES" > "$NAND_B/rules.json"
check "A: 90 shared, 35 played on B, 55 for this console" "$WORK/topics" "$CA.*\"group\":\"7f3a9c21\",\"active\":true,\"status\":\"ok\",.*\"quota_min\":90,\"offline_cap_min\":15,\"reserved_min\":0,\"conflict\":false,\"applied\":true,\"limit_min\":55,\"own_min\":35,\"others_min\":35,\"played_min\":70,\"left_min\":20,\"members\":\\[\\{\"id\":\"$B\",\"online\":true,\"how\":\"live\",\"used_min\":35,\"buffer_min\":0,\"counted_min\":35\\}\\]" 90
check "B: the same, seen from its side" "$WORK/topics" "$CB.*\"status\":\"ok\",.*\"limit_min\":55,\"own_min\":35,\"others_min\":35" 90
check "A's limit of today is lowered to it" "$WORK/topics" "^boreale/$A/playguard/state .*\"limit_today_min\":55," 30
check "PlayGuard is told the same on A" "$NAND_A/sync/common.json" "\"status\":\"ok\",.*\"limit_min\":55"
check "A keeps its record" "$NAND_A/sync/common_state.txt" "^others=35$"

# B plays ten minutes more: A's day shrinks as soon as B says so.
printf 'console spent 2700\n' >&4
check "A follows what B plays" "$WORK/topics" "$CA.*\"limit_min\":45,\"own_min\":35,\"others_min\":45,.*\"used_min\":45" 90
check "A's limit follows" "$WORK/topics" "^boreale/$A/playguard/state .*\"limit_today_min\":45," 30

# PlayGuard open on A: the common time still follows what B plays, for its
# screen and for Home Assistant; the console's limit waits for PlayGuard to leave.
printf 'pg open 1.5.0\npg foreground 1\n' >&3
sleep 1.5
printf 'console spent 3000\n' >&4
check "PlayGuard open on A: its document follows B" "$NAND_A/sync/common.json" "\"applied\":true,\"limit_min\":40,\"own_min\":35,\"others_min\":50" 90
check "PlayGuard open on A: the same is published" "$WORK/topics" "$CA.*\"limit_min\":40,\"own_min\":35,\"others_min\":50,.*\"used_min\":50" 30
check "A's journal: the limit waits for PlayGuard to leave" "$WORK/a/sdmc:/config/boreale/agent.log" "PlayGuard is open: 40 min told, the console's limit is written once it leaves"
if grep -a "/$A/playguard/state " "$WORK/topics" | grep -q '"limit_today_min":40,'; then echo "FAIL A's limit was written while PlayGuard was open"; FAILED=1; else echo "ok   A's limit is not written while PlayGuard is open"; fi
printf 'pg foreground 0\npg close\n' >&3
check "PlayGuard closed on A: its limit follows" "$WORK/topics" "^boreale/$A/playguard/state .*\"limit_today_min\":40," 30

# The offline buffer is a setting of the group: changed on B, it reaches A with the revision.
playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"quota_min\":90,\"offline_cap_min\":10,\"members\":[{\"id\":\"$A\",\"state\":\"linked\"}]}"
check "A takes the group's offline buffer" "$NAND_A/group.json" "\"rev\":3,.*\"offline_cap_min\":10"
check "A's card carries it" "$WORK/cards" "^boreale/$A/playguard/group 0 .*\"rev\":3,\"quota_min\":90,\"offline_cap_min\":10,\"reserved_min\":0"

# Who plays: the parent says on B that an account of each console is the same
# person; A takes the table, publishes it in turn, and it is kept as written.
UA=11111111111111111111111111111111
UB=22222222222222222222222222222222
playguard 4 "$NAND_B/people.json" "{\"schema\":1,\"group\":\"7f3a9c21\",\"rev\":1,\"by\":\"$B\",\"people\":[{\"id\":\"p1\",\"name\":\"Ana\",\"accounts\":[{\"console\":\"$A\",\"uid\":\"$UA\"},{\"console\":\"$B\",\"uid\":\"$UB\"}]}]}"
check "A takes who plays from B" "$NAND_A/people.json" "\"rev\":1,\"by\":\"$B\",\"people\":\[\{\"id\":\"p1\",\"name\":\"Ana\",.*\"uid\":\"$UA\".*\"uid\":\"$UB\"" 30
check "B publishes it" "$WORK/people" "^boreale/$B/playguard/people [01] \{\"schema\":1,\"group\":\"7f3a9c21\",\"rev\":1," 30
check "A publishes it in turn" "$WORK/people" "^boreale/$A/playguard/people [01] \{\"schema\":1,\"group\":\"7f3a9c21\",\"rev\":1," 30
playguard 3 "$NAND_A/people.json" "{\"schema\":1,\"group\":\"7f3a9c21\",\"rev\":2,\"by\":\"$A\",\"people\":[{\"id\":\"p1\",\"name\":\"Ana\",\"accounts\":[{\"console\":\"$A\",\"uid\":\"$UA\"}]}]}"
check "B takes A's newer table" "$NAND_B/people.json" "\"rev\":2,\"by\":\"$A\"" 30

# B goes away without a word (its process killed): A knows it is lost, and
# sets B's offline buffer aside on top of what B had played.
exec 4>&-
kill "${PIDS[6]}" 2>/dev/null
check "A sees B offline, still linked" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"linked\",\"online\":false" 90
check "A tells the group is degraded, B's buffer set aside" "$WORK/topics" "$CA.*\"status\":\"degraded\",.*\"limit_min\":30,\"own_min\":35,\"others_min\":60,.*\"online\":false,\"how\":\"away\",\"used_min\":50,\"buffer_min\":10,\"counted_min\":60" 90
check "A's journal says so" "$WORK/a/sdmc:/config/boreale/agent.log" "linked console .* is lost: 10 min set aside"
exec 4<>"$WORK/in_b"
: > "$WORK/b.out"
"$BIN" "$WORK/b" "$WORK/b.init" < "$WORK/in_b" > "$WORK/b.out" 2>&1 &
PIDS+=($!)
check "console B starts again" "$WORK/b.out" '^READY$'
check "B is back, linked" "$NAND_A/sync/group_view.json" "\"id\":\"$B\",.*\"status\":\"linked\",\"online\":true" 30

check "B's buffer returns to the group" "$WORK/a/sdmc:/config/boreale/agent.log" "is back: its buffer returns to the group" 90
if wait_for "$WORK/topics" "$CA.*\"status\":\"ok\",.*\"limit_min\":55,\"own_min\":35,\"others_min\":35" 30 && tac "$WORK/topics" | grep -m1 -E "$CA" | grep -q '"status":"ok"'; then
    echo "ok   A's common time is whole again (B says 35 min after its restart)"
else
    echo "FAIL A's common time did not come back"; FAILED=1
fi

# The broker goes: A is alone. It keeps what it knew, and may play its offline
# buffer at most beyond what it had played (35 + 10, below the 55 it had).
kill "${PIDS[0]}" 2>/dev/null
check "A alone: its buffer, no more" "$NAND_A/sync/common.json" "\"status\":\"isolated\",.*\"offline_cap_min\":10,.*\"applied\":true,\"limit_min\":45,\"own_min\":35,\"others_min\":35" 120
check "A's record notes what it had played when the link went" "$NAND_A/sync/common_state.txt" "^lost_at=35$"
check "A's journal says it is alone" "$WORK/a/sdmc:/config/boreale/agent.log" "common time: this console is alone"
"$WORK/mosq" -c "$WORK/mosquitto.conf" >> "$WORK/mosquitto.log" 2>&1 &
PIDS[0]=$!
sleep 1
subscribers
check "the broker is back: A's common time is whole again" "$NAND_A/sync/common.json" "\"status\":\"ok\",.*\"limit_min\":55,\"own_min\":35,\"others_min\":35" 120
check "A's record forgets the link lost" "$NAND_A/sync/common_state.txt" "^others=35$"
if grep -q '^lost_at=' "$NAND_A/sync/common_state.txt"; then echo "FAIL A's record still says the link is lost"; FAILED=1; else echo "ok   A's record: no link lost"; fi
check "A's limit is back to what the group leaves" "$WORK/topics" "^boreale/$A/playguard/state .*\"limit_today_min\":55," 60

# B unlinks: both sides are cleaned.
playguard 4 "$NAND_B/group.json" "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"quota_min\":90,\"offline_cap_min\":10,\"members\":[{\"id\":\"$A\",\"state\":\"left\"}]}"
gone "A drops the link: its group.json is removed" "$NAND_A/group.json"
gone "B's own entry goes once A has seen it: its group.json is removed" "$NAND_B/group.json"
gone "B erases what A gave of its play time" "$PEER_A"
gone "A forgets who plays with the group" "$NAND_A/people.json" 90
gone "B forgets who plays with the group" "$NAND_B/people.json" 90
check "A takes its table off the broker" "$WORK/people" "^boreale/$A/playguard/people 0 \$" 30
gone "A erases what it kept of B" "$NAND_A/sync/peers/$B"
if tac "$WORK/cards" | grep -m1 "^boreale/$A/" | grep -q '"id":null,.*"members":\[\]'; then echo "ok   A's last card: no group"; else echo "FAIL A's last card still has a group"; FAILED=1; fi
if tac "$WORK/cards" | grep -m1 "^boreale/$B/" | grep -q '"id":null,.*"members":\[\]'; then echo "ok   B's last card: no group"; else echo "FAIL B's last card still has a group"; FAILED=1; fi
gone "A's common time is over: its document for PlayGuard is removed" "$NAND_A/sync/common.json" 90
gone "A's record of it is removed" "$NAND_A/sync/common_state.txt" 30
check "A tells there is no common time" "$WORK/topics" "$CA\\{\"schema\":1,\"group\":null,\"active\":false,\"status\":\"off\"" 30
check "A's limit is the parent's again" "$WORK/topics" "^boreale/$A/playguard/state .*\"limit_today_min\":120," 90
check "A sees B as a console of the broker again" "$NAND_A/sync/group_view.json" "\"active\":false,.*\"id\":\"$B\",.*\"status\":\"seen\""

if grep -nE "$A|$B|127\.0\.0\.1|Ana|Star Meadow" "$WORK/a/sdmc:/config/boreale/agent.log" "$WORK/b/sdmc:/config/boreale/agent.log" | head -n 5 | grep .; then
    echo "FAIL a journal holds the broker's address, a console id, an account or a game"; FAILED=1
else
    echo "ok   the journals hold no address, no id, no account and no game"
fi

if [ "$FAILED" -ne 0 ]; then
    echo "--- A"; tail -n 5 "$WORK/a.out"; grep -aE "group|common|rules" "$WORK/a/sdmc:/config/boreale/agent.log" | tail -n 60
    echo "--- B"; tail -n 5 "$WORK/b.out"; grep -aE "group|common|rules" "$WORK/b/sdmc:/config/boreale/agent.log" | tail -n 40
    echo "--- common"; grep -a "/common " "$WORK/topics" | cut -c1-420 | tail -n 12; cat "$NAND_A/sync/common.json" "$NAND_A/sync/common_state.txt" 2>/dev/null
    echo "--- cards"; cut -c1-260 "$WORK/cards" | tail -n 20
    echo "--- play time"; cut -c1-200 "$WORK/asks" | tail -n 12; grep -a "gact" "$WORK/a/sdmc:/config/boreale/agent.log" | tail -n 15; grep -a "gact" "$WORK/b/sdmc:/config/boreale/agent.log" | tail -n 25
    echo "--- views"; cat "$NAND_A/sync/group_view.json" "$NAND_B/sync/group_view.json" 2>/dev/null
fi
exit "$FAILED"
