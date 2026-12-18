#!/usr/bin/env bash
# Reconstruct the UI from an upstream release tree without a sibling checkout.
set -Eeuo pipefail
patches="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../third_party/wolf-ui" && pwd)"
ref=60908b949a601b092d1f1096809d7c7ff1c63e40
sha=bc87d973018f4ad175672b6d002e86bd9a66bd1467d770bd17613b67b9ec8515
base=ghcr.io/games-on-whales/base-app:edge@sha256:537a7f59293b6dd60a0626a4f2e59173699eeaa8d17175e917672cc0d46c8f33
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/src"
curl -fsSL --retry 3 "https://codeload.github.com/games-on-whales/wolf-ui/tar.gz/$ref" -o "$work/ui.tar.gz"
echo "$sha  $work/ui.tar.gz" | sha256sum -c -
tar -xzf "$work/ui.tar.gz" --strip-components=1 -C "$work/src"
(
  cd "$work/src"
  git apply --check "$patches/build.patch" "$patches/hdr.patch"
  git apply "$patches/build.patch" "$patches/hdr.patch"
  bash -n scripts/startup.sh
)
if [[ ${1:-} == --check ]]; then exit 0; fi
args=()
if [[ -n ${WOLF_BUILDER:-} ]]; then args+=(--builder "$WOLF_BUILDER"); fi
docker buildx build --load --pull --progress=plain "${args[@]}" "$@" \
  --build-arg "BASE_APP_IMAGE=$base" -t "${WOLF_UI_IMAGE:-local/wolf-ui-hdr}" "$work/src"
