#!/bin/sh
# Run from the repository root. Simulate Firefox, Mahogany and the governor.
set -eu
. userland/rps-ab/rps-lib.sh
. userland/rps-ab/ff-ab.sh
. userland/fftest/mh-state.sh
R=$(mktemp -d)
trap 'rm -rf "$R"' EXIT
OUT=$R/log
id() { echo 0; }
sleep() { :; }
governor() {
	case $1 in
	status) [ "$running" = yes ]; return ;;
	stop) running=no ;;
	esac
	echo "$1" >>"$R/events"
}
sysctl() {
	echo "$*" >>"$R/events"
	if [ "$1" = -n ]; then echo 192; fi
}
su() {
	[ "$1" = mag ] || exit 1
	echo "$3" >>"$R/events"
	case $3 in
	*'(list '*) echo '(3 30000 NIL 250 1 1)' ;;
	*launch.sh*) [ "$scenario" != locked ] ;;
	cat*) echo 123 ;;
	readlink*) echo "host:+$owner" ;;
	esac
}

run() (
	set -eu
	prepare 1
	start_firefox
	case $scenario in
	failed) rps_settings=hw.i915rps.timer=0; exit 7 ;;
	replaced) owner=124 ;;
	esac
	stop_firefox
)
owner=123
running=yes
for scenario in locked replaced failed; do
	: >"$R/events"
	set +e
	run
	status=$?
	set -e
	[ "$status" -ne 0 ]
	[ ! -d "$R/ff-ab.lock" ]
	[ "$(tail -2 "$R/events")" = '-qw machdep.hwp.epp=192
start' ]
	if [ "$scenario" = failed ]; then
		[ "$status" -eq 7 ]
		grep -q 'ffkill.sh' "$R/events"
		grep -q 'timer=0' "$R/events"
	else
		if grep -q 'ffkill.sh' "$R/events"; then exit 1; fi
	fi
done
: >"$R/events"
running=no
scenario=success
run
grep -q 'mhgrp.sh 3' "$R/events"
grep -q 'mh-off.lisp' "$R/events"
if grep -Eq '^(stop|start)$' "$R/events"; then exit 1; fi

# Both 32-bit energy counters wrap. Discard readings if the units differ.
a='raw=4294967295 esu=14 pp1=4294967295'
b='raw=1638399 esu=14 pp1=327679'
[ "$(watts "$a" "$b" 5)" = 'pkg=20.00W gpu=4.00W' ]
if watts "$a" 'raw=0 esu=13 pp1=0' 1; then exit 1; fi
if watts "$a" 'raw=0 esu=14' 1; then exit 1; fi
if watts "$a" "$b" 0; then exit 1; fi

mpv_command() { echo "$reply_data"; }
reply_data='{"data":17,"request_id":0,"error":"success"}'
[ "$(drops_read)" = 17 ]
reply_data='{"request_id":0,"error":"property unavailable"}'
if drops_read; then exit 1; fi
