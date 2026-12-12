#!/bin/sh
# Run as mag. Use a private socket for each playback test.
set -eu
export PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/pkg/bin
export XDG_RUNTIME_DIR=/var/run/user/1000 WAYLAND_DISPLAY=wayland-0
exec /usr/pkg/bin/mpv --no-config --vo=gpu-next --hwdec="$1" --ao=null \
    --really-quiet --fs --input-ipc-server="$2/sock" --loop=inf \
    /var/tmp/fftest/vp9-1440p60.webm
