#!/usr/bin/env bash
# Two real GStreamer captures on an isolated Pulse server, never production.
set -Eeuo pipefail
docker run --rm -i --network none --entrypoint /bin/bash "${1:-wolf:nvcodec-hdr}" -s <<'TEST'
set -Eeuo pipefail
export PULSE_SERVER=unix:/tmp/wolf-pulse-pin.sock
pulseaudio --system -n --daemonize=false --exit-idle-time=-1 \
  --load="module-native-protocol-unix auth-anonymous=1 socket=/tmp/wolf-pulse-pin.sock" >/tmp/pulse.log 2>&1 &
pa_pid=$!
trap 'kill ${capture_a:-} ${capture_b:-} "$pa_pid" 2>/dev/null || true' EXIT
trap 'cat /tmp/a.log /tmp/b.log /tmp/pulse.log >&2' ERR
for n in {1..100}; do pactl info >/dev/null 2>&1 && break; sleep 0.1; done
pactl info >/dev/null
pactl load-module module-null-sink sink_name=client_a >/dev/null
pactl set-default-source client_a.monitor
gst-launch-1.0 -q pulsesrc device=client_a.monitor client-name=wolf-pin-A ! fakesink sync=false >/tmp/a.log 2>&1 &
capture_a=$!
sleep 1
pactl load-module module-null-sink sink_name=client_b >/dev/null
pactl set-default-source client_b.monitor
gst-launch-1.0 -q pulsesrc device=client_b.monitor client-name=wolf-pin-B ! fakesink sync=false >/tmp/b.log 2>&1 &
capture_b=$!
for n in {1..100}; do
  capture_count=$(pactl -f json list source-outputs | python3 -c 'import json,sys; print(len(json.load(sys.stdin)))')
  [ "$capture_count" = 2 ] && break
  sleep 0.1
done
test "$capture_count" = 2
check_routes() {
  pactl -f json list sources >/tmp/sources.json
  pactl -f json list source-outputs >/tmp/captures.json
  python3 - <<'PY'
import json
sources = {s['index']: s['name'] for s in json.load(open('/tmp/sources.json'))}
captures = json.load(open('/tmp/captures.json'))
for client, expected in [('wolf-pin-A', 'client_a.monitor'), ('wolf-pin-B', 'client_b.monitor')]:
    matching = [s for s in captures if s['properties'].get('application.name') == client]
    assert len(matching) == 1, (client, captures)
    assert sources[matching[0]['source']] == expected, (client, matching)
    assert not matching[0]['corked'], matching
PY
}
check_routes
capture_index=$(python3 -c 'import json; print(next(s["index"] for s in json.load(open("/tmp/captures.json")) if s["properties"].get("application.name") == "wolf-pin-A"))')
if pactl move-source-output "$capture_index" client_b.monitor 2>/tmp/move.log; then
  echo 'FAIL: desktop policy can move an explicitly pinned capture' >&2
  exit 1
fi
pactl set-default-source client_a.monitor
sleep 0.2
check_routes
kill -0 "$capture_a" "$capture_b"
echo 'PASS: two captures stay on their own monitors after default changes; policy move rejected'
TEST
