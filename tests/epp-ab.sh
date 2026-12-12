#!/bin/sh
# Run from the repository root. Simulate the governor, counters and build.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cp userland/epp-ab/*.sh "$d/"
cd "$d"
ln -s /usr/bin/true burst
cat >>common.sh <<'SH'
WPA=$PWD
OUT=$PWD/log
now=0
governor() {
	echo "$1" >>actions
	[ "$1" != status ] || [ "${running-yes}" = yes ]
}
sysctl() {
	case $2 in
	machdep.hwp.epp) echo 192 ;;
	machdep.hwp.epp=*) echo "$2" >>actions ;;
	machdep.cidle.rapl) echo "raw=$(((4294966272 + now * 1024) % 4294967296)) esu=10" ;;
	machdep.cidle.residency) echo "tsc=$now pc10=$now pc8=0 pc3=0 pc2=0" ;;
	esac
}
date() { echo "$now"; }
sleep() { now=$((now + $1)); }
perl() { echo $((now * 1000)); }
sync() { :; }
envstat() { echo 'charge: N/A'; }
gmake() { [ "$1" = clean ] || [ "${fail-no}" = no ]; }
SH
sh epp-ab.sh 1
grep -q 'pkg=1.000W .*pc10=100' log
grep -q 'batWh=N/A' log
[ "$(tail -2 actions)" = 'machdep.hwp.epp=192
start' ]
: >actions
: >log
if fail=yes sh epp-build.sh 1; then exit 1; fi
[ "$(tail -2 actions)" = 'machdep.hwp.epp=192
start' ]
if grep -q build6 log; then exit 1; fi
: >actions
running=no sh epp-build.sh 1
[ "$(grep -c build6 log)" -eq 5 ]
[ "$(tail -1 actions)" = machdep.hwp.epp=192 ]
if grep -Eq '^(stop|start)$' actions; then exit 1; fi
