#!/bin/sh
# Run with sh. Exercise the daemon's real wait and traps without a WM.
if [ "$1" = daemon ]; then
	date() { echo 13:07:08; }
	sleep() { echo "$1" >> timers; exec /bin/sleep "$1"; }
	envstat() { echo probe >> probes; }
	ifconfig() { echo 'ssid Test'; }
	statusbar() {
		case $STATUSBAR_SLOW in *'ssid Test') ;; *) return 1 ;; esac
		echo sample >> samples
		read -r level < level
		echo "ram=? cpu=? temp=? vol=$level clk=$STATUSBAR_CLOCK"
	}
	trap 'kill "$sp" 2>/dev/null; exit 0' TERM
	STATUSBAR_OUTPUT=$PWD/bar XDG_RUNTIME_DIR=$PWD
	. "$2/statusbard"
fi

set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/bar.XXXXXXXX")
trap 'if [ -n "${pid:-}" ]; then kill "$pid"; wait "$pid"; fi; rm -rf "$work"' EXIT
cd "$work"
echo 1 > level
sh "$here/statusbard-test.sh" daemon "$here/.." & pid=$!

expect() {
	n=0
	until grep -qx "ram=? cpu=? temp=? vol=$1 clk=13:07" bar 2>/dev/null &&
	    [ "$(wc -l < timers)" -eq "$2" ] && [ "$(wc -l < probes)" -eq "$2" ] &&
	    [ "$(wc -l < samples)" -eq "$3" ]; do
		n=$((n + 1))
		[ "$n" -lt 100 ] || { echo "Timed out expecting $*" >&2; exit 1; }
		sleep 0.02
	done
}
expect 1 1 1
grep -qx 52 timers
echo 2 > level; kill -USR1 "$pid"; expect 2 1 2
kill -USR1 "$pid"; expect 2 1 3
echo 3 > level; kill -USR2 "$pid"; expect 3 2 4
echo 'Status daemon signal checks passed.'
