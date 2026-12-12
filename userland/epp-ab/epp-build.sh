#!/bin/sh
# Build wpa_supplicant six times at each EPP setting.
set -eu
. "$(dirname "$0")/common.sh"
reps=${1:-2}

ms() {
	perl -MTime::HiRes=clock_gettime,CLOCK_MONOTONIC -e 'printf "%d\n", clock_gettime(CLOCK_MONOTONIC) * 1000'
}

run() {
	sysctl -qw "machdep.hwp.epp=$1"
	sleep 30
	ticks=0
	elapsed=0
	for build in 1 2 3 4 5 6; do
		(cd "$WPA" && gmake clean >/dev/null)
		sync
		r0=$(rapl)
		t0=$(ms)
		(cd "$WPA" && gmake -j8 wpa_supplicant >/dev/null)
		r1=$(rapl)
		t1=$(ms)
		add_energy "$r0" "$r1"
		elapsed=$((elapsed + t1 - t0))
	done
	seconds=$(awk -v ms="$elapsed" 'BEGIN { printf "%.2f", ms / 1000 }')
	energy=$(joules)
	echo "$(date +%T) build6 epp=$1 secs=$seconds pkgJ=$energy temp=$(temp)" >>"$OUT"
	sysctl -qw machdep.hwp.epp=240
}

ms >/dev/null
prepare
echo "=== epp-build $(date) reps=$reps" >>"$OUT"
i=0
while [ "$i" -lt "$reps" ]; do
	case $((i % 2)) in
	0) order='128 160 192 224 240' ;;
	1) order='240 224 192 160 128' ;;
	esac
	for epp in $order; do
		run "$epp"
	done
	i=$((i + 1))
done
echo "=== done $(date)" >>"$OUT"
