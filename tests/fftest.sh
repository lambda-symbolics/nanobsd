#!/bin/sh
# Run from the repository root. Simulate the desktop and process table.
set -eu
root=$PWD/userland/fftest
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/fftest/prof"
cd "$d/fftest"
for f in ../pmeas play.html play-vp9-1440p60.html test.webm vp9-1440p60.webm; do
	echo fixture > "$f"
done

id() { case $1 in -un) echo mag ;; -u) echo 1000 ;; esac; }
sleep() { :; }
ps() { echo "${process:-firefox}"; }
kill() {
	echo "$*" >> signals
	[ "$1" = -TERM ] || [ "${hung:-no}" = yes ]
}
stop() ( . "$root/ffkill.sh"; )
dirname() { echo "$d/fftest"; }
ln -s 'host:+123' prof/lock
for pid in -1 0 1 124 '123 456'; do
	echo "$pid" > ff.pid
	if stop 2>/dev/null; then exit 1; fi
done
echo 123 > ff.pid
if process=sh stop 2>/dev/null; then exit 1; fi
[ ! -e signals ]
if hung=yes stop 2>/dev/null; then exit 1; fi
[ "$(tail -1 signals)" = '-0 123' ]
: > signals
stop
[ "$(cat signals)" = '-TERM 123
-0 123' ]
rm prof/lock

sh() {
	echo "$*" >> actions
	case $1 in
	launch.sh) ln -s 'host:+123' prof/lock ;;
	ffkill.sh) rm prof/lock ;;
	../pmeas) [ "$2" != "${fail_at-}" ] ;;
	esac
}
matrix() ( . "$root/run-matrix.sh"; )
matrix x
[ "$(grep -c '^../pmeas ' actions)" -eq 7 ]
[ "$(tail -1 actions)" = 'xset.sh restore' ]
: > actions
# Run outside a conditional so that set -e applies inside the matrix.
set +e
fail_at=MH-1080p30-visible-off matrix wayland
status=$?
set -e
[ "$status" -ne 0 ]
[ "$(tail -3 actions)" = 'mhform.sh mh-on.lisp
mhform.sh mh-restore.lisp
ffkill.sh' ]
