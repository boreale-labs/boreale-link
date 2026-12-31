#!/usr/bin/env bash
# link.conf's password, plain or sealed (bl_link_conf), against a Mosquitto that
# asks for it: the agent gets in with either, and with a box it cannot open it
# says so and tries nothing. The box is sealed with the host agent's stand-in
# ciphers (fake_outbox.c). Needs mosquitto, mosquitto-clients and python3; the
# agent built (make -C agent/host). Exit 0 when every check passed.
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=${BIN:-$HERE/out/boreale-link-host}
PORT=${PORT:-18861}
PASS='s3cret-Passw0rd'
WORK=$(mktemp -d)
chmod 755 "$WORK"   # the broker package may run as its own user
FAILED=0
PIDS=()
trap 'for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done; rm -rf "$WORK"' EXIT

wait_for() {
    local i
    for ((i = 0; i < ${3:-15} * 10; i++)); do
        grep -Eq -- "$2" "$1" 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}
check() { if wait_for "$2" "$3" "${4:-15}"; then echo "ok   $1"; else echo "FAIL $1 (no match for: $3)"; FAILED=1; fi; }

seal() {
    python3 -I - "$1" <<'PY'
import base64, hashlib, os, sys
console = bytes(range(16))
derive = lambda what: hashlib.sha256(console + f"boreale secret box: {what}".encode()).digest()
enc, mac = derive("encrypt")[:16], derive("authenticate")
nonce = os.urandom(16)
data = bytes(b ^ enc[i % 16] ^ nonce[i % 16] for i, b in enumerate(sys.argv[1].encode()))
tag = hashlib.sha256(mac + b"v1" + nonce + data).digest()
print("v1:" + base64.b64encode(nonce + data + tag).decode())
PY
}

mosquitto_passwd -b -c "$WORK/passwd" console "$PASS" 2>/dev/null
chmod 644 "$WORK/passwd"
printf 'listener %s 127.0.0.1\nallow_anonymous false\npassword_file %s\npersistence false\n' "$PORT" "$WORK/passwd" > "$WORK/mosquitto.conf"
MOSQUITTO=$(command -v mosquitto || echo /usr/sbin/mosquitto)
cp "$MOSQUITTO" "$WORK/mosq"   # the package's AppArmor profile only lets the original read a few folders
"$WORK/mosq" -c "$WORK/mosquitto.conf" > "$WORK/mosquitto.log" 2>&1 &
PIDS+=($!)
sleep 1
mosquitto_sub -p "$PORT" -u console -P "$PASS" -v -t 'boreale/#' -F '%t %p' > "$WORK/topics" 2>&1 &
PIDS+=($!)

# start <console id> <password lines of link.conf>: an agent on a card of its own.
start() {
    local sd="$WORK/$1/sdmc:"
    mkdir -p "$sd/config/boreale/apps" "$sd/switch" "$WORK/$1"
    printf 'schema=2\nenabled=1\nhost=127.0.0.1\nport=%s\nusername=console\n%b\nconsole_id=%s\n' "$PORT" "$2" "$1" > "$sd/config/boreale/link.conf"
    cp "$sd/config/boreale/link.conf" "$WORK/$1/link.before"
    printf 'schema=1\ncheck_versions=0\ncheck_clock=0\nlog_level=verbose\n' > "$sd/config/boreale/agent.conf"
    printf 'schema=1\nname=PlayGuard\nversion=1.5.0\nnro=switch/PlayGuard.nro\npublish=1\n' > "$sd/config/boreale/apps/playguard.conf"
    : > "$sd/switch/PlayGuard.nro"
    mkfifo "$WORK/$1/in"
    "$BIN" "$WORK/$1" <> "$WORK/$1/in" > "$WORK/$1/out" 2>&1 &
    PIDS+=($!)
}
untouched() {
    cmp -s "$WORK/$1/link.before" "$WORK/$1/sdmc:/config/boreale/link.conf" && echo "ok   link.conf is left as it was" || { echo "FAIL link.conf was rewritten"; FAILED=1; }
}
no_secret() {
    if grep -rqF "$PASS" "$WORK/$1/sdmc:/config/boreale/agent.log" "$WORK/$1/out"; then echo "FAIL the password is in a journal"; FAILED=1; else echo "ok   no password in the journal"; fi
}

start 0a0a0a0a "password=$PASS"
check "a plain password gets in" "$WORK/topics" '^boreale/0a0a0a0a/availability online'
untouched 0a0a0a0a
no_secret 0a0a0a0a

start 0b0b0b0b "password=\npassword_box=$(seal "$PASS")"
check "a sealed password gets in" "$WORK/topics" '^boreale/0b0b0b0b/availability online'
check "the journal says it was sealed" "$WORK/0b0b0b0b/sdmc:/config/boreale/agent.log" 'broker secret: sealed$'
untouched 0b0b0b0b
no_secret 0b0b0b0b

BOX=$(seal "$PASS")
start 0c0c0c0c "password=\npassword_box=${BOX:0:-8}AAAAAAA="
LOG="$WORK/0c0c0c0c/sdmc:/config/boreale/agent.log"
check "a box it cannot open is said" "$LOG" ' W conf .*broker secret: sealed, not opened'
check "and the link stays off, with the reason" "$LOG" 'off: the broker password was sealed'
grep -q '0c0c0c0c/availability' "$WORK/topics" && { echo "FAIL it connected"; FAILED=1; } || echo "ok   nothing sent to the broker"
untouched 0c0c0c0c

exit "$FAILED"
