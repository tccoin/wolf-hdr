#!/usr/bin/env bash
set -Eeuo pipefail
if [ "${1:-}" = -- ]; then shift; fi
if [ "$#" -eq 0 ] || [ "${1##*/}" != steamwebhelper_sniper_wrap.sh ]; then
  echo "[wolf-steam-ui] Unexpected bootstrap command; refusing to change it" >&2
  exit 2
fi
client_dir="$(dirname "$1")"
runtime="$client_dir/../steamrt64/pv-runtime/steam-runtime-steamrt"
test -x "$runtime/_v2-entry-point"
export STEAM_RUNTIME_STEAMRT="$runtime"
enabled="${WOLF_STEAM_UI_ALPHA_WORKAROUND:-auto}"
if [ "$enabled" = auto ]; then
  if command -v nvidia-smi >/dev/null 2>&1 && nvidia-smi -L >/dev/null 2>&1; then enabled=1; else enabled=0; fi
fi
if [ "$enabled" = 1 ]; then
  exec "$runtime/_v2-entry-point" -- /run/host/usr/local/bin/wolf-steam-ui-env "$@"
fi
exec "$runtime/_v2-entry-point" -- "$@"
