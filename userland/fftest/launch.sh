#!/bin/sh
# Usage: launch.sh x|wayland [url]
set -eu
cd "$(dirname "$0")"
case ${1-} in x|wayland) ;; *) exit 2 ;; esac
if [ -L prof/lock ]; then
	echo 'The test profile is locked.' >&2
	exit 1
fi
if [ "$1" = wayland ]; then
	export XDG_RUNTIME_DIR=/var/run/user/1000 WAYLAND_DISPLAY=wayland-0 MOZ_ENABLE_WAYLAND=1
	unset DISPLAY
else
	export DISPLAY=:0 XAUTHORITY=/home/mag/.Xauthority MOZ_ENABLE_WAYLAND=0
fi
nohup /usr/pkg/bin/firefox --no-remote --profile "$PWD/prof" \
    "${2:-file://$PWD/play.html}" </dev/null >"ff-$1.log" 2>&1 &
echo "$!" > ff.pid
