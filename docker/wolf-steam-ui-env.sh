#!/usr/bin/env bash
set -Eeuo pipefail
export __GLX_VENDOR_LIBRARY_NAME=mesa GALLIUM_DRIVER=zink MESA_LOADER_DRIVER_OVERRIDE=zink LIBGL_KOPPER_DISABLE=true
unset LIBGL_ALWAYS_SOFTWARE LP_NUM_THREADS VK_INSTANCE_LAYERS GAMESCOPE_WSI_OVERLAY_BOOTSTRAP
export ENABLE_GAMESCOPE_WSI=0 ENABLE_HDR_WSI=0
export LD_PRELOAD="/run/host/usr/local/lib/wolf-steam-ui-glx.so:/run/host/usr/local/lib/wolf-steam-ui-xcomposite.so${LD_PRELOAD:+:$LD_PRELOAD}"
exec "$@"
