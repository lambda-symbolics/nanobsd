#!/bin/sh
# Run from the repository root. Supply NetBSD sensor and counter samples locally.
set -eu
now=0
sleep() { now=$((now + $1)); }
date() { echo $((100 + now)); }
tee() { cat; }

# At 2^-10 joules per tick, six seconds at 1 W cross the 32-bit boundary.
sysctl() {
	if [ "$now" -eq 0 ]; then raw=4294966272; else raw=$((1024 * (now - 1))); fi
	echo "raw=$raw esu=10 uj_per_unit=976 pp1=0"
}
ps() {
	if [ "$now" -eq 0 ]; then
		echo '10 23:59:59.00 firefox'
		echo '11 1:00.00 firefox'
	else
		echo '10 1-00:00:02.00 firefox'
	fi
}
vmstat() {
	[ "$1" = -ev ] || exit 1
	echo "cpu0 timer $((123 + now * 2)) 0 intr"
	echo "cpu1 timer $((45 + now * 3)) 0 misc"
	echo "msix0 vec 1 $((20 + now * 21)) 0 intr"
}
envstat() {
	case $1 in
	-s)
		echo 'cpu0 temperature: 41.000 degC'
		if [ "$now" -eq 5 ]; then echo 'cpu1 temperature: 44.000 degC'; fi
		echo 'cpu3 temperature: 38.000 degC' ;;
	-d)
		if [ "$now" -eq 5 ]; then echo 'discharge rate: 1.500 W'
		else echo 'discharge rate: N/A'; fi ;;
	esac
}

run() ( script=$1; shift; . "./userland/$script"; )
check() {
	case $result in
	*"$1"*) ;;
	*) echo "Missing $1 in $result" >&2; exit 1 ;;
	esac
}
result=$(run pmeas test 6)
check '6s pkg=1.00W'
check 'avg=42.5 max=44.0'
check 'ff-main=50%'
check 'timer:5.0/s'
check 'msix0 vec 1:21.0/s'
result=$(run powermeas 6 test)
check '1.500 W (avg of 1)'
check 'package 1.000 W over 6 s'
result=$(run powermeas 1 test)
check 'battery N/A'
