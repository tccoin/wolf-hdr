#!/usr/bin/env bash
# Simulate Docker recreating a root-owned runtime directory after host reboot.
# No host mounts or host networking: this cannot touch live Wolf sessions.
set -Eeuo pipefail
docker run --rm --tmpfs /tmp/sockets:mode=0755 \
  --entrypoint /bin/bash "${1:-wolf:nvcodec-hdr}" -ec '
    test "$(stat -c %a /tmp/sockets)" = 755
    /opt/gow/startup-app.sh >/tmp/boot-test.log 2>&1 &
    supervisor_pid=$!
    trap "kill $supervisor_pid 2>/dev/null || true" EXIT
    for attempt in {1..100}; do
      [ -S /tmp/sockets/pulse-socket ] && break
      sleep 0.1
    done
    test "$(stat -c %a /tmp/sockets)" = 1777
    test -S /tmp/sockets/pulse-socket || { cat /tmp/boot-test.log; exit 1; }
    pactl -s /tmp/sockets/pulse-socket info >/dev/null
    # The previous faulty wrapper restarted approximately every six seconds.
    sleep 8
    pactl -s /tmp/sockets/pulse-socket info >/dev/null
    ! grep -q "exited: pulseaudio" /tmp/boot-test.log
    echo "PASS fresh root-owned runtime directory: Pulse socket accessible and stable"
  '
