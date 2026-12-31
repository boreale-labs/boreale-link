#!/usr/bin/env bash
# The host agent against a real Mosquitto: what it publishes for PlayGuard and
# for a homebrew that relays through it (PlayShelf), the orders it hands back,
# and its last will. Needs mosquitto and mosquitto-clients; the agent built
# (make -C agent/host). Exit 0 when every check passed.
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=${BIN:-$HERE/out/boreale-link-host}
PORT=${PORT:-18831}
ID=a1b2c3d4
BASE=boreale/$ID
WORK=$(mktemp -d)
chmod 755 "$WORK"   # the broker package may run as its own user
FAILED=0
PIDS=()

cleanup() {
    exec 3>&- 2>/dev/null || true
    for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done
    rm -rf "$WORK"
}
trap cleanup EXIT

# wait_for <file> <extended regex> [seconds]: the pattern shows up in the file.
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
say() { printf '%s\n' "$1" >&3; }

printf 'listener %s 127.0.0.1\nallow_anonymous true\npersistence false\n' "$PORT" > "$WORK/mosquitto.conf"
MOSQUITTO=$(command -v mosquitto || echo /usr/sbin/mosquitto)   # /usr/sbin is not always on a user's PATH
# A copy of the binary: the package's AppArmor profile only lets the original read /etc and a few folders.
cp "$MOSQUITTO" "$WORK/mosq"
"$WORK/mosq" -c "$WORK/mosquitto.conf" > "$WORK/mosquitto.log" 2>&1 &
BROKER=$!
PIDS+=($BROKER)
sleep 1
if ! kill -0 "$BROKER" 2>/dev/null; then
    echo "FAIL the broker did not start:"; cat "$WORK/mosquitto.log"
    exit 1
fi
mosquitto_sub -p "$PORT" -v -t "boreale/#" -F '%t %r %p' > "$WORK/topics" 2>&1 &
PIDS+=($!)
mosquitto_sub -p "$PORT" -v -t 'homeassistant/#' -F '%t %p' > "$WORK/discovery" 2>&1 &
PIDS+=($!)

# The console's SD card: the broker, and PlayGuard installed (its registry file and its .nro).
SD="$WORK/console/sdmc:"
mkdir -p "$SD/config/boreale/apps" "$SD/switch"
cat > "$SD/config/boreale/link.conf" <<CONF
schema=1
enabled=1
host=127.0.0.1
port=$PORT
tls=0
allow_anonymous=1
console_id=$ID
console_name=Salon
topic_prefix=boreale
discovery_prefix=homeassistant
CONF
printf 'schema=1\ncheck_versions=0\ncheck_clock=0\nlog_level=verbose\n' > "$SD/config/boreale/agent.conf"
printf 'schema=1\nname=PlayGuard\nversion=1.4.0\nnro=switch/PlayGuard.nro\npublish=1\n' > "$SD/config/boreale/apps/playguard.conf"
: > "$SD/switch/PlayGuard.nro"
# Pulka, installed with its switch on: ours, admitted without a question.
printf 'schema=1\nname=Pulka\nversion=1.3.0\nnro=switch/Pulka.nro\npublish=1\n' > "$SD/config/boreale/apps/pulka.conf"
: > "$SD/switch/Pulka.nro"
# A homebrew under its old name, allowed by the parent.
GRANTS="$SD/config/boreale/relay-grants.json"
ALLOWED='"playshelf":{"allowed":true,"publish":true,"orders":true,"programs":["unknown"]}'
printf '{"schema":1,"apps":{%s}}' "$ALLOWED" > "$GRANTS"
# PlayGuard last ran on this firmware and let the agent write; the policy is auto.
mkdir -p "$SD/config/boreale/playguard/nand/sysmmc/sync"
printf 'schema=1\nread_only=0\nfirmware=22.0.0\n' > "$SD/config/boreale/playguard/nand/sysmmc/sync/nro_state.txt"
printf 'schema=1\npolicy=auto\n' > "$SD/config/boreale/playguard/sync.conf"

# A homebrew given to an account in PlayGuard, in the file of a newer one: read as none, left as it is.
BREW=05000000000000AB
OWNER=00112233445566778899AABBCCDDEEFF
printf '{\n  "schema": 2,\n  "titles": {\n    "%s": {\n      "account": "%s"\n    }\n  }\n}\n' $BREW $OWNER \
    > "$SD/config/boreale/playguard/nand/sysmmc/homebrew_owners.json"
cp "$SD/config/boreale/playguard/nand/sysmmc/homebrew_owners.json" "$WORK/owners.before"

printf 'game 0100aaaa00001000 1800\ngame '$BREW' 600\nspent 1800\nplaying 0100aaaa00001000\n' > "$WORK/console.init"
mkfifo "$WORK/in"
exec 3<>"$WORK/in"
"$BIN" "$WORK/console" "$WORK/console.init" < "$WORK/in" > "$WORK/agent.out" 2>&1 &
AGENT=$!
PIDS+=($AGENT)

check "the agent starts" "$WORK/agent.out" '^READY$'
say "relay open playshelf 1.2.0"
check "PlayShelf's session is accepted" "$WORK/agent.out" '^OK open playshelf'

check "availability online" "$WORK/topics" "^$BASE/availability 0 online"
check "capabilities name both homebrews" "$WORK/topics" "^$BASE/capabilities [01] .*\"playguard\".*\"playshelf\""
check "PlayGuard's state: the week's limits" "$WORK/topics" "^$BASE/playguard/state [01] .*\"limits_min\":\[120,120,120,120,120,120,120\]"
check "PlayGuard's state: what is played" "$WORK/topics" "^$BASE/playguard/state [01] .*\"now_playing\":\{\"app_id\":\"0100AAAA00001000\""
check "PlayGuard's activity: today's game" "$WORK/topics" "^$BASE/playguard/activity [01] .*\"per_app\":\[\{\"app_id\":\"0100AAAA00001000\",\"s\":1800"
check "owners of a newer schema: the console's own figures" "$WORK/topics" "^$BASE/playguard/activity [01] .*\"total_s\":2400,.*\"homebrew_s\":600,.*\"per_account\":\[\]"
cmp -s "$WORK/owners.before" "$SD/config/boreale/playguard/nand/sysmmc/homebrew_owners.json" && echo "ok   the owners' file is left as it was" || { echo "FAIL the owners' file was rewritten"; FAILED=1; }
check "the system document names the agent" "$WORK/topics" "^$BASE/system [01] .*\"agent\":\"0.0.0"
check "it says whose numbers its version follows, and its channel" "$WORK/topics" "^$BASE/system [01] .*\"agent_source\":\"boreale-link\",\"agent_channel\":\"commit\""
check "the notices document" "$WORK/topics" "^$BASE/notices [01] \{\"schema\":1"
check "Home Assistant's discovery" "$WORK/discovery" '^homeassistant/device/boreale_a1b2c3d4/config '

mosquitto_pub -p "$PORT" -t "$BASE/playguard/limit_mon/set" -m 90
check "an order for PlayGuard is carried out" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"command_applied\",\"entity\":\"limit_mon\",\"payload\":\"90\""
check "its next state tells the new limit" "$WORK/topics" "^$BASE/playguard/state 0 .*\"mon\":90"

# The child asks for more time (sync_ask.h): refused until the parent turns
# "Time requests" on, then published, answered once and granted without
# anything to confirm, under "ask" too.
say "pg open 1.4.0"
say "pg foreground 0"
say "pg ask 30"
sleep 1
say "pg request"
check "Time requests off: nothing is made" "$WORK/agent.out" '^OK request status=0 minutes=0 granted=0 refused=1 '
printf 'schema=1\npolicy=ask\ntime_requests=1\n' > "$SD/config/boreale/playguard/sync.conf"
say "pg reload"
sleep 2
say "pg ask 30"
check "the request is published, retained" "$WORK/topics" "^$BASE/playguard/time_request [01] \{\"schema\":1,.*\"minutes\":30,\"status\":\"pending\""
check "and told with the order that grants it" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"time_requested\".*\"payload\":\"[0-9a-f]{8}:30\""
ASK_ID=$(grep -Eo "^$BASE/playguard/time_request [01] .*" "$WORK/topics" | grep -Eo '"id":"[0-9a-f]{8}"' | tail -n 1 | cut -d'"' -f4)
say "pg close"
mosquitto_pub -p "$PORT" -r -q 1 -t "$BASE/playguard/time_request_answer/set" -m "$ASK_ID:20"
check "the parent's answer is applied, no confirmation" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"command_applied\",\"entity\":\"time_request_answer\""
check "the request is granted" "$WORK/topics" "^$BASE/playguard/time_request [01] .*\"status\":\"granted\",\"granted_min\":20"
check "it is kept on the SD card" "$SD/config/boreale/playguard/nand/sysmmc/sync/time_request.txt" '^status=granted$'
mosquitto_pub -p "$PORT" -r -q 1 -t "$BASE/playguard/time_request_answer/set" -m "$ASK_ID:20"
check "only once" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"command_rejected\",\"entity\":\"time_request_answer\".*\"reason\":\"no_request\""
printf 'schema=1\npolicy=auto\ntime_requests=1\n' > "$SD/config/boreale/playguard/sync.conf"
say "pg open 1.4.0"
say "pg reload"
say "pg close"
sleep 2

# PlayGuard left open behind the HOME menu keeps its session and takes no order:
# the agent carries out the new ones, and those it had handed out.
say "pg open 1.4.0"
say "pg foreground 0"
mosquitto_pub -p "$PORT" -t "$BASE/playguard/limit_tue/set" -m 75
check "PlayGuard in the background: the agent carries the order out" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"command_applied\",\"entity\":\"limit_tue\",\"payload\":\"75\""
say "pg foreground 1"
mosquitto_pub -p "$PORT" -t "$BASE/playguard/limit_wed/set" -m 80
sleep 2
grep -q '"entity":"limit_wed"' "$WORK/topics" && { echo "FAIL an order for PlayGuard in front was answered by the agent"; FAILED=1; } || echo "ok   PlayGuard in front: the order is its own"
say "pg foreground 0"
check "PlayGuard leaves with an order not taken: the agent carries it out" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"command_applied\",\"entity\":\"limit_wed\",\"payload\":\"80\""
say "pg close"

say 'relay publish playshelf state retained {"schema":1,"paused":false}'
check "PlayShelf's state, relayed and retained" "$WORK/topics" "^$BASE/playshelf/state 1 \{\"schema\":1,\"paused\":false\}|^$BASE/playshelf/state 0 \{\"schema\":1,\"paused\":false\}"

mosquitto_pub -p "$PORT" -t "$BASE/playshelf/pause/set" -m '{"minutes":5}'
check "an order for PlayShelf reaches it" "$WORK/agent.out" '^ORDER playshelf pause/set \{"minutes":5\}'

say "relay shutdown"
check "asked to leave: offline said" "$WORK/topics" "^$BASE/availability [01] offline"
say "relay resume"
sleep 1
say "relay publish playshelf state retained {\"schema\":1,\"paused\":true}"
check "back online after Resume" "$WORK/topics" "^$BASE/playshelf/state [01] \{\"schema\":1,\"paused\":true\}"

# PlayShelf becomes Pulka: the agent needs no change to carry its new module, and a
# console being updated can show both for a moment.
say "relay open pulka 1.3.0"
check "the renamed module is accepted" "$WORK/agent.out" '^OK open pulka'
say 'relay publish pulka state retained {"schema":1,"paused":false}'
check "its state is relayed under its own name" "$WORK/topics" "^$BASE/pulka/state [01] \{\"schema\":1,\"paused\":false\}"
mosquitto_pub -p "$PORT" -t "$BASE/pulka/pause/set" -m '{"minutes":5}'
check "an order for it reaches it" "$WORK/agent.out" '^ORDER pulka pause/set \{"minutes":5\}'

# Open: the same session with a range of protocols, and why when it is refused.
say "relay close pulka"
# Another author's app waits for the parent, is allowed, publishes, then is revoked.
say "relay app asktime 0.5.0 hbl"
check "an app nobody allowed is refused, waiting" "$WORK/agent.out" '^ERR open asktime refused \(rc 0x0, reason 6\)'
check "its request is written for the parent" "$SD/config/boreale/relay-requests.json" '"module":"asktime".*"identity":"hbl"'
ASK='"asktime":{"allowed":true,"publish":true,"orders":true,"programs":["hbl"]}'
printf '{"schema":1,"apps":{%s,%s}}' "$ALLOWED" "$ASK" > "$GRANTS"
say "relay app asktime 0.5.0 4200000000000001"
check "allowed to the loader: a sysmodule under that name is refused" "$WORK/agent.out" '^ERR open asktime refused \(rc 0x0, reason 8\)'
say "relay app asktime 0.5.0 hbl"
check "a session opened with Open" "$WORK/agent.out" '^OK open asktime console [0-9a-f]{8} protocol 1'
say "relay app lantern 1.0.0"
check "a name kept for Boréale is refused, with its reason" "$WORK/agent.out" '^ERR open lantern refused \(rc 0x0, reason 5\)'
say 'relay publish asktime state retained {"schema":1}'
check "its document is relayed" "$WORK/topics" "^$BASE/asktime/state [01] \{\"schema\":1\}"
check "its retained document is kept track of" "$SD/config/boreale/relay-topics.txt" '^topic=asktime/state$'
check "its activity is dated" "$SD/config/boreale/relay-activity.json" '"module":"asktime","last":[0-9]+'
check "its opening is in the journal" "$SD/config/boreale/agent.log" 'relay app=asktime opened: version 0\.5\.0, identity hbl, protocol 1'
check "a refusal too" "$SD/config/boreale/agent.log" 'relay app=asktime refused: pending'
check "what it publishes, with its content" "$SD/config/boreale/agent.log" 'relay app=asktime publish state, retained, 12 B: \{"schema":1\}'
mosquitto_pub -p "$PORT" -t "$BASE/asktime/answer/set" -m '{"minutes":15}'
check "an order it gets, with its content" "$SD/config/boreale/agent.log" 'relay app=asktime order answer/set received, waiting for the app, 14 B: \{"minutes":15\}'
check "and that the app took it" "$SD/config/boreale/agent.log" 'relay app=asktime order answer/set taken by the app'
mosquitto_pub -p "$PORT" -t "$BASE/asktime/settings/set" -m '{"vapid_private":"zz-not-a-real-one"}'
mosquitto_pub -p "$PORT" -t "$BASE/playguard/panel_settings/set" -m '{"vapid_private":"zz-not-a-real-one"}'
check "an order's texts are not written, whatever their field" "$SD/config/boreale/agent.log" 'relay app=asktime order settings/set received, waiting for the app, 37 B: \{"vapid_private":"…"\}'
check "an unknown order is refused without telling its text" "$WORK/topics" "^$BASE/playguard/event 0 .*\"entity\":\"panel_settings\",\"payload\":null"
if grep -rq zz-not-a-real-one "$SD/config/boreale" || grep -q '/event .*zz-not-a-real-one' "$WORK/topics"; then
    echo "FAIL a sent secret was written or told back"; FAILED=1
else
    echo "ok   a sent secret is neither written nor told back"
fi
# An answer given while the app is closed waits at the broker: handed at the
# next opening, once, then emptied there.
say "relay close asktime"
check "it closes" "$WORK/agent.out" '^OK close asktime'
KEPT="{\"ts\":$(date +%s),\"minutes\":30}"
mosquitto_pub -p "$PORT" -r -q 1 -t "$BASE/asktime/later/set" -m "$KEPT"
sleep 1
say "relay app asktime 0.5.0 hbl"
check "an answer kept while it was closed reaches it" "$WORK/agent.out" '^ORDER asktime later/set \{"ts":[0-9]+,"minutes":30\}' 30
check "and is remembered as done, without what it said" "$SD/config/boreale/relay-topics.txt" '^done=[0-9a-f]{8},0,asktime/later/set$'
left=$(mosquitto_sub -p "$PORT" -t "$BASE/asktime/later/set" -W 2 -v 2>/dev/null || true)
[ -z "$left" ] && echo "ok   the broker no longer keeps it" || { echo "FAIL still kept: $left"; FAILED=1; }
printf '{"schema":1,"apps":{%s,"asktime":{"allowed":false}}}' "$ALLOWED" > "$GRANTS"
for _ in $(seq 1 30); do grep -q 'topic=asktime' "$SD/config/boreale/relay-topics.txt" || break; sleep 0.5; done
left=$(mosquitto_sub -p "$PORT" -t "$BASE/asktime/#" -W 2 -v 2>/dev/null || true)
[ -z "$left" ] && echo "ok   nothing of it is left on the broker" || { echo "FAIL still on the broker: $left"; FAILED=1; }
say 'relay publish asktime state retained {"schema":1}'
check "its session is over" "$WORK/agent.out" '^ERR publish refused'
say "relay close asktime"
say "relay app asktime 0.5.0 hbl"
check "and it is told why" "$WORK/agent.out" '^ERR open asktime refused \(rc 0x0, reason 7\)'
check "the refusal is on record" "$SD/config/boreale/relay-activity.json" '"module":"asktime","last":[0-9]+,"refused":[0-9]+'

: > "$WORK/topics.mark"
say "crash"
wait "$AGENT" 2>/dev/null || true
sleep 1
tail -n 3 "$WORK/topics" | grep -q "^$BASE/availability [01] offline" && echo "ok   the last will: offline after a crash" || { echo "FAIL the last will"; FAILED=1; }

# The console id made from the NAND: the same SD card, but set:sys answers. The
# agent leaves the stored id behind and publishes it as the former one.
NEWID=1b9c9103
# The versions check on, with a reading taken just now: published, and nothing is asked of the network.
printf 'schema=1\ncheck_versions=1\ncheck_clock=0\nlog_level=verbose\n' > "$SD/config/boreale/agent.conf"
printf 'schema=1\nchecked=%s\nagent=0.4.0\n' "$(date +%s)" > "$SD/config/boreale/latest.conf"
# The same owners, in a schema this agent reads.
sed -i 's/"schema": 2/"schema": 1/' "$SD/config/boreale/playguard/nand/sysmmc/homebrew_owners.json"
mkfifo "$WORK/in2"
exec 4<>"$WORK/in2"
BL_FAKE_MII_AUTHOR=000102030405060708090a0b0c0d0e0f "$BIN" "$WORK/console" "$WORK/console.init" < "$WORK/in2" > "$WORK/agent2.out" 2>&1 &
AGENT2=$!
PIDS+=($AGENT2)
check "the agent starts again, set:sys readable" "$WORK/agent2.out" '^READY$'
check "the console is now under its NAND id" "$WORK/topics" "^boreale/$NEWID/availability [01] online"
check "the homebrew's time is its account's, the console's total unchanged" "$WORK/topics" "^boreale/$NEWID/playguard/activity [01] .*\"total_s\":2400,.*\"homebrew_s\":600,.*\"per_account\":\[\{\"uid\":\"$OWNER\",\"s\":600,\"min\":10\}\]"
check "the system document names the NAND as the id's source" "$WORK/topics" "^boreale/$NEWID/system [01] .*\"identity\":\{\"id_source\":\"nand\",\"former_id\":\"$ID\"\}"
check "the system document tells the agent's newest release" "$WORK/topics" "^boreale/$NEWID/system [01] .*\"latest\":\{[^}]*\"agent\":\"0\.4\.0\"\}" 90
# PlayGuard opening and closing reloads the settings: the former id is told once in Info, then in Debug.
printf 'pg open 1.4.0\n' >&4
printf 'pg close\n' >&4
LOG="$SD/config/boreale/agent.log"
check "a reload tells the former id in Debug" "$LOG" ' D id .*published as the former id'
[ "$(grep -c ' I id .*published as the former id' "$LOG")" = 1 ] && echo "ok   and in Info once per start" || { echo "FAIL the former id in Info, once per start"; FAILED=1; }
grep -q "^console_id=$ID\$" "$SD/config/boreale/link.conf" && echo "ok   link.conf is left as it was" || { echo "FAIL link.conf was rewritten"; FAILED=1; }
printf 'crash\n' >&4
wait "$AGENT2" 2>/dev/null || true
exec 4>&-

# Without the broker (its own one, on the next port), while the rest goes on:
# extra time given yesterday is put back and PlayGuard's sessions are seen with
# the link off; a day that ends while the broker is away is published after.
offline_checks() {
    local id=d4e5f6a7 port=$((PORT + 1)) noon=1781092800 broker agent   # 2026-06-10 12:00 UTC, a Wednesday
    local sd="$WORK/console4/sdmc:" out="$WORK/agent4.out"
    mkdir -p "$sd/config/boreale/apps" "$sd/switch" "$sd/config/boreale/playguard/nand/sysmmc/sync"
    cp "$SD/config/boreale/apps/playguard.conf" "$sd/config/boreale/apps/"
    : > "$sd/switch/PlayGuard.nro"
    sed "s/^console_id=.*/console_id=$id/; s/^port=.*/port=$port/; s/^enabled=.*/enabled=0/" "$SD/config/boreale/link.conf" > "$sd/config/boreale/link.conf"
    cp "$SD/config/boreale/agent.conf" "$sd/config/boreale/"
    cp "$SD/config/boreale/playguard/sync.conf" "$sd/config/boreale/playguard/"
    printf 'schema=1\nread_only=0\nfirmware=22.0.0\nextra_weekday=2\nextra_date=2026-06-09\nextra_base=60\nextra_value=90\n' \
        > "$sd/config/boreale/playguard/nand/sysmmc/sync/nro_state.txt"
    printf 'clock %s\nlimits 60 60 90 60 60 60 60\nspent 600\n' "$noon" > "$WORK/console4.init"
    sed "s/^listener .*/listener $port 127.0.0.1/" "$WORK/mosquitto.conf" > "$WORK/mosquitto4.conf"
    "$WORK/mosq" -c "$WORK/mosquitto4.conf" > "$WORK/mosquitto4.log" 2>&1 & broker=$!
    mkfifo "$WORK/in4"
    exec 6<>"$WORK/in4"
    "$BIN" "$WORK/console4" "$WORK/console4.init" < "$WORK/in4" > "$out" 2>&1 & agent=$!
    trap 'kill "$broker" "$agent" 2>/dev/null' EXIT
    check "with the link off, an agent starts" "$out" '^READY$'
    printf 'pg open 1.4.0\n' >&6
    check "PlayGuard's session is seen" "$sd/config/boreale/agent.log" 'PlayGuard opened' 30
    sed -i 's/^enabled=.*/enabled=1/' "$sd/config/boreale/link.conf"
    printf 'pg close\n' >&6
    sleep 3
    printf 'console\n' >&6
    check "the day after extra time, the usual limit is back" "$out" '^OK limits 60 60 60 60 60 60 60 '
    mosquitto_sub -p "$port" -t "boreale/$id/#" -F '%t %r %p' -W 40 > "$WORK/topics4" 2>&1 &
    check "the link turned on is taken when PlayGuard closes" "$WORK/topics4" "^boreale/$id/availability [01] online"
    kill "$broker"
    wait "$broker" 2>/dev/null
    printf 'console clock %s\n' $((noon + 86400)) >&6
    sleep 3
    "$WORK/mosq" -c "$WORK/mosquitto4.conf" > "$WORK/mosquitto4.log" 2>&1 & broker=$!
    sleep 0.5
    mosquitto_sub -p "$port" -t "boreale/$id/#" -F '%t %r %p' -W 40 > "$WORK/topics4b" 2>&1 &
    check "a day that ended without the broker is published after" "$WORK/topics4b" \
        "^boreale/$id/playguard/activity/2026-06-10 [01] .*\"final\":true" 30
}
( FAILED=0; offline_checks; exit "$FAILED" ) > "$WORK/offline.out" 2>&1 &
OFFLINE=$!

# Limits ordered while PlayGuard's rules are on (rules.json: a week of 60 min
# a day, a weekly limit). `week_budget` makes the agent read its rules at once,
# in place of the minute it would wait.
SD3="$WORK/console3/sdmc:"
RULES="$SD3/config/boreale/playguard/nand/sysmmc/rules.json"
ID3=c3d4e5f6
S3="^boreale/$ID3/playguard/state [01] "
mkdir -p "$SD3/config/boreale/apps" "$SD3/switch" "$SD3/config/boreale/playguard/nand/sysmmc/sync"
cp "$SD/config/boreale/apps/playguard.conf" "$SD3/config/boreale/apps/"
: > "$SD3/switch/PlayGuard.nro"
sed "s/^console_id=.*/console_id=$ID3/" "$SD/config/boreale/link.conf" > "$SD3/config/boreale/link.conf.tmp"   # a power cut while it was replaced
printf 'schema=1\ncheck_versions=0\ncheck_clock=0\n' > "$SD3/config/boreale/agent.conf"
cp "$SD/config/boreale/playguard/sync.conf" "$SD3/config/boreale/playguard/"
cp "$SD/config/boreale/playguard/nand/sysmmc/sync/nro_state.txt" "$SD3/config/boreale/playguard/nand/sysmmc/sync/"
printf '{"schema":1,"active":true,"nominal":[60,60,60,60,60,60,60],"week_budget_min":1000,"later":7}' > "$RULES"
printf 'limits 60 60 60 60 60 60 60\nspent 600\n' > "$WORK/console3.init"
mkfifo "$WORK/in3"
exec 5<>"$WORK/in3"
"$BIN" "$WORK/console3" "$WORK/console3.init" < "$WORK/in3" > "$WORK/agent3.out" 2>&1 &
PIDS+=($!)
order3() { mosquitto_pub -p "$PORT" -t "boreale/$ID3/playguard/$1/set" -m "$2"; }
check "an agent with a weekly limit starts, its settings left in a .tmp" "$WORK/topics" "$S3.*\"budget_min\":1000,\"played_min\":10"
order3 limit_uniform 120
check "a limit ordered under a weekly limit is applied" "$WORK/topics" "$S3.*\"uniform_min\":120"
check "and kept as the parent's week, unknown keys with it" "$RULES" '"later":7.*"nominal":\[120,120,120,120,120,120,120\]'
order3 week_budget 1100
check "the next reading of the rules leaves it" "$WORK/topics" "$S3.*\"uniform_min\":120.*\"budget_min\":1100,\"played_min\":10"
order3 week_budget 10
check "a spent weekly limit still closes the week" "$WORK/topics" "$S3.*\"limit_today_min\":10,.*\"budget_min\":10,\"played_min\":10"
order3 console_lock ON
check "all games blocked" "$WORK/topics" "$S3.*\"uniform_min\":0,.*\"console_locked\":true"
order3 week_budget 1200
check "a bigger weekly limit does not lift the block" "$WORK/topics" "$S3.*\"uniform_min\":0,.*\"console_locked\":true.*\"budget_min\":1200,\"played_min\":10"
order3 console_lock OFF
check "unblocked, the ordered limit is back" "$WORK/topics" "$S3.*\"uniform_min\":120,.*\"console_locked\":false.*\"budget_min\":1200"
order3 week_budget 0
check "without a rule the file is off, the limit stays" "$RULES" '"active":false,"nominal":\[120,120,120,120,120,120,120\]'
order3 limit_uniform 90
check "a limit with the rules off" "$WORK/topics" "$S3.*\"uniform_min\":90,.*\"budget_min\":0"
order3 console_lock ON
check "all games blocked, the rules off" "$WORK/topics" "$S3.*\"uniform_min\":0,.*\"console_locked\":true,.*\"budget_min\":0"
order3 limit_uniform 0
check "a limit of 0 ordered while blocked replaces the block" "$WORK/topics" "$S3.*\"uniform_min\":0,.*\"console_locked\":false.*\"budget_min\":0"
order3 limit_uniform 90
sleep 1
order3 week_budget 1000
check "a weekly limit turned on again starts from that week" "$RULES" '"active":true,"nominal":\[90,90,90,90,90,90,90\]'
# Extra time while the pauses hold today below the parent's 90 min (blocks of
# 30 min, the first from the 10 min played: 40): counted from the parent's
# limit, not from the end of the block.
printf 'console alarm_only 1\n' >&5
order3 break_interval 30
check "the pauses hold today at the end of the block" "$WORK/topics" "$S3.*\"limit_today_min\":40,"
printf 'console spent 2520\n' >&5
order3 add_bonus_time 15
check "played past it, extra time: today follows the next block" "$WORK/topics" "$S3.*\"limit_today_min\":72,"
order3 add_bonus_time 20
check "extra time a second time" "$WORK/topics" "^boreale/$ID3/playguard/event 0 .*\"event_type\":\"command_applied\",\"entity\":\"add_bonus_time\",\"payload\":\"20\""
order3 break_interval 0
check "without the pauses, the parent's limit and both extra times" "$WORK/topics" "$S3.*\"limit_today_min\":125,"
printf 'crash\n' >&5
exec 5>&-

# PlayGuard's folder still under its earlier name (agent_home.h): the agent
# reads none of it and writes nothing until it is moved, then takes it up.
SD5="$WORK/console5/sdmc:"
ID5=e5f6a7b8
mkdir -p "$SD5/config/boreale/apps" "$SD5/switch" "$SD5/config/playguard/nand/sysmmc/sync"
cp "$SD/config/boreale/apps/playguard.conf" "$SD5/config/boreale/apps/"
: > "$SD5/switch/PlayGuard.nro"
sed "s/^console_id=.*/console_id=$ID5/" "$SD/config/boreale/link.conf" > "$SD5/config/boreale/link.conf"
cp "$SD/config/boreale/agent.conf" "$SD5/config/boreale/"
printf 'schema=1\npolicy=auto\n' > "$SD5/config/playguard/sync.conf"
printf 'schema=1\nread_only=0\nfirmware=22.0.0\n' > "$SD5/config/playguard/nand/sysmmc/sync/nro_state.txt"
mosquitto_sub -p "$PORT" -t "boreale/$ID5/#" -F '%t %r %p' -W 60 > "$WORK/topics5" 2>&1 &
PIDS+=($!)
mkfifo "$WORK/in5"
exec 7<>"$WORK/in5"
"$BIN" "$WORK/console5" "$WORK/console.init" < "$WORK/in5" > "$WORK/agent5.out" 2>&1 &
AGENT5=$!
PIDS+=($AGENT5)
check "with PlayGuard's folder not moved yet, the agent starts" "$WORK/agent5.out" '^READY$'
check "it says what it waits for" "$SD5/config/boreale/agent.log" ' W home config/playguard/sync.conf is still to be moved'
sleep 3
if [ -e "$SD5/config/boreale/playguard" ]; then echo "FAIL something was written in the new folder"; FAILED=1; else echo "ok   nothing is written in the new folder"; fi
if grep -q "availability [01] online" "$WORK/topics5"; then echo "FAIL the link started on an absent folder"; FAILED=1; else echo "ok   the link waits"; fi
mkdir -p "$SD5/config/boreale/playguard"
mv "$SD5/config/playguard/nand" "$SD5/config/boreale/playguard/nand"   # cut between two renames
sleep 2
check "half moved, it still waits" "$SD5/config/boreale/agent.log" ' W home config/playguard/sync.conf' 1
mv "$SD5/config/playguard/sync.conf" "$SD5/config/boreale/playguard/sync.conf"
check "moved, it is taken up" "$SD5/config/boreale/agent.log" ' I home config/boreale/playguard: moved, taken up'
check "and the link starts" "$WORK/topics5" "^boreale/$ID5/availability [01] online"
printf 'crash\n' >&7
wait "$AGENT5" 2>/dev/null || true
exec 7>&-

wait "$OFFLINE" || FAILED=1
cat "$WORK/offline.out"

# The journal at its most detailed, over both runs: neither the broker's address nor either id.
cat "$SD"/config/boreale/agent.log* > "$WORK/journal"
check "the journal says whose homebrews are counted" "$WORK/journal" " I owners 1 homebrew\(s\) counted for 1 account\(s\)" 1
if grep -q "$OWNER" "$WORK/journal"; then echo "FAIL the journal names an account"; FAILED=1; else echo "ok   the journal names no account"; fi
check "the journal says the link started, the broker hidden" "$WORK/journal" " I link started \(<broker>:$PORT, tcp\)" 1
check "the journal names topics, the id hidden" "$WORK/journal" " V mqtt publish boreale/<id>/" 1
if grep -nEi "127\.0\.0\.1|$ID|$NEWID" "$WORK/journal" | head -n 5 | grep .; then
    echo "FAIL the journal holds the broker's address or a console id"; FAILED=1
else
    echo "ok   the journal holds no address and no id"
fi

if [ "$FAILED" -ne 0 ]; then
    echo "--- agent output"; tail -n 20 "$WORK/agent.out"
    echo "--- journal"; tail -n 30 "$SD/config/boreale/agent.log" 2>/dev/null
    echo "--- topics"; cut -c1-200 "$WORK/topics" | tail -n 30
fi
exit "$FAILED"
