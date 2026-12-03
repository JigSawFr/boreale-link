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
mosquitto_sub -p "$PORT" -v -t "$BASE/#" -F '%t %r %p' > "$WORK/topics" 2>&1 &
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
printf 'schema=1\ncheck_versions=0\ncheck_clock=0\nlog_level=debug\n' > "$SD/config/boreale/agent.conf"
printf 'schema=1\nname=PlayGuard\nversion=1.4.0\nnro=switch/PlayGuard.nro\npublish=1\n' > "$SD/config/boreale/apps/playguard.conf"
: > "$SD/switch/PlayGuard.nro"
# PlayGuard last ran on this firmware and let the agent write; the policy is auto.
mkdir -p "$SD/config/playguard/nand/sysmmc/sync"
printf 'schema=1\nread_only=0\nfirmware=22.0.0\n' > "$SD/config/playguard/nand/sysmmc/sync/nro_state.txt"
printf 'schema=1\npolicy=auto\n' > "$SD/config/playguard/sync.conf"

printf 'game 0100aaaa00001000 1800\nspent 1800\nplaying 0100aaaa00001000\n' > "$WORK/console.init"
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
check "the system document names the agent" "$WORK/topics" "^$BASE/system [01] .*\"agent\":\"0.0.0"
check "the notices document" "$WORK/topics" "^$BASE/notices [01] \{\"schema\":1"
check "Home Assistant's discovery" "$WORK/discovery" '^homeassistant/device/boreale_a1b2c3d4/config '

mosquitto_pub -p "$PORT" -t "$BASE/playguard/limit_mon/set" -m 90
check "an order for PlayGuard is carried out" "$WORK/topics" "^$BASE/playguard/event 0 .*\"event_type\":\"command_applied\",\"entity\":\"limit_mon\",\"payload\":\"90\""
check "its next state tells the new limit" "$WORK/topics" "^$BASE/playguard/state 0 .*\"mon\":90"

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

: > "$WORK/topics.mark"
say "crash"
wait "$AGENT" 2>/dev/null || true
sleep 1
tail -n 3 "$WORK/topics" | grep -q "^$BASE/availability [01] offline" && echo "ok   the last will: offline after a crash" || { echo "FAIL the last will"; FAILED=1; }

if [ "$FAILED" -ne 0 ]; then
    echo "--- agent output"; tail -n 20 "$WORK/agent.out"
    echo "--- journal"; tail -n 30 "$SD/config/boreale/agent.log" 2>/dev/null
    echo "--- topics"; cut -c1-200 "$WORK/topics" | tail -n 30
fi
exit "$FAILED"
