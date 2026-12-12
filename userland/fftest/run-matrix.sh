#!/bin/sh
# Run as mag in the desktop session under test.
set -eu
export PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/pkg/bin
cd "$(dirname "$0")"
case ${1-} in
x) tag=X ;;
wayland) tag=MH ;;
*) echo 'usage: run-matrix.sh x|wayland' >&2; exit 2 ;;
esac
session=$1
if [ "$(id -un)" != mag ]; then
	echo 'Run the video tests as mag.' >&2
	exit 1
fi
export PMEAS_LOG="$PWD/pmeas.txt"
for file in play.html test.webm play-vp9-1440p60.html vp9-1440p60.webm ../pmeas; do
	if [ ! -s "$file" ]; then
		echo "Missing or empty file: $file" >&2
		exit 1
	fi
done
if [ ! -d prof ] || [ ! -w prof ] || [ -L prof/lock ]; then
	echo 'Use a writable, unlocked Firefox profile in prof/.' >&2
	exit 1
fi

group() {
	if [ "$session" = x ]; then
		case $1 in
		6) sh xkey.sh super+t ;;
		5) sh xkey.sh super+h ;;
		esac
	else
		sh mhgrp.sh "$1" >/dev/null
	fi
}

panel() {
	if [ "$session" = x ]; then
		sh xset.sh "$1"
	else
		sh mhform.sh "mh-$1.lisp" >/dev/null
	fi
}

cleanup() {
	status=$?
	trap - EXIT
	trap '' HUP INT TERM
	if [ "$started" = yes ]; then
		sh ffkill.sh || status=1
	fi
	if [ "$session" = x ]; then
		panel restore || status=1
	else
		restore_display matrix || status=1
	fi
	exit "$status"
}

if [ "$session" = wayland ]; then
	. ./mh-state.sh
	mh() { sh mhctl.sh "$1"; }
	save_display || { echo 'Cannot read the Mahogany display settings.' >&2; exit 1; }
fi
started=no
echo "=== matrix $tag $(date)" >>"$PMEAS_LOG"
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
panel on
sleep 5
sh ../pmeas "$tag-idle-on" 60
for clip in 1080p30 1440p60; do
	case $clip in
	1080p30) page=play.html ;;
	1440p60) page=play-vp9-1440p60.html ;;
	esac
	group 6
	sleep 2
	sh launch.sh "$session" "file://$PWD/$page"
	started=yes
	sleep 25
	read -r pid < ff.pid
	case $(readlink prof/lock) in
	*+"$pid") ;;
	*) echo "Check ff-$session.log for startup errors." >&2; exit 1 ;;
	esac
	sh gl.sh >>"$PMEAS_LOG"
	sh ../pmeas "$tag-$clip-visible-on" 60
	group 5
	sleep 10
	sh ../pmeas "$tag-$clip-hidden-on" 60
	group 6
	sleep 5
	panel off
	sleep 10
	sh ../pmeas "$tag-$clip-visible-off" 60
	panel on
	sleep 3
	started=no
	sh ffkill.sh
	sleep 5
done
echo "=== matrix $tag done" >>"$PMEAS_LOG"
