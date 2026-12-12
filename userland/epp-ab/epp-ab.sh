#!/bin/sh
# Measure idle power, one clean build and 60 CPU bursts per EPP setting.
set -eu
. "$(dirname "$0")/common.sh"
BURST=$(dirname "$0")/burst
reps=${1:-3}

charge() {
	envstat -d acpibat0 | awk '$1 == "charge:" { print $2 }'
}

ac() {
	envstat -d acpiacad0 | awk '/connected/ { print $2 }'
}

idle() {
	ticks=0
	r0=$(rapl)
	s0=$(sysctl -n machdep.cidle.residency)
	t0=$(date +%s)
	sleep 60
	r1=$(rapl)
	s1=$(sysctl -n machdep.cidle.residency)
	t1=$(date +%s)
	add_energy "$r0" "$r1"
	stats=$(printf '%s\n%s\n' "$s0" "$s1" | awk -v elapsed="$((t1 - t0))" \
	    -v ticks="$ticks" -v esu="$esu" '
	{
		for (i = 1; i <= NF; i++) {
			split($i, a, "=")
			v[NR, a[1]] = a[2]
		}
	}
	END {
		t = v[2,"tsc"] - v[1,"tsc"]
		if (t <= 0 || elapsed <= 0) exit 1
		printf "pkg=%.3fW", ticks / (2 ^ esu) / elapsed
		n = split("pc2 pc3 pc8 pc10", states)
		for (i = 1; i <= n; i++) {
			key = states[i]
			printf " %s=%.0f", key, 100 * (v[2,key] - v[1,key]) / t
		}
	}')
	echo "$(date +%T) idle $1 $stats temp=$(temp) ac=$(ac)" >>"$OUT"
}

run() {
	sysctl -qw "machdep.hwp.epp=$1"
	(cd "$WPA" && gmake clean >/dev/null)
	sync
	sleep 5
	c0=$(charge)
	ticks=0
	r0=$(rapl)
	t0=$(date +%s)
	(cd "$WPA" && gmake -j8 wpa_supplicant >/dev/null)
	r1=$(rapl)
	t1=$(date +%s)
	c1=$(charge)
	add_energy "$r0" "$r1"
	energy=$(joules)
	battery=$(awk -v a="$c0" -v b="$c1" 'BEGIN {
		if (a ~ /^[0-9]+([.][0-9]+)?$/ && b ~ /^[0-9]+([.][0-9]+)?$/)
			printf "%.3f", a - b
		else print "N/A"
	}')
	echo "$(date +%T) build epp=$1 secs=$((t1 - t0)) pkgJ=$energy batWh=$battery temp=$(temp)" >>"$OUT"
	sleep 5
	ticks=0
	r0=$(rapl)
	t0=$(date +%s)
	b=$("$BURST" 60 25000000 2000)
	r1=$(rapl)
	t1=$(date +%s)
	add_energy "$r0" "$r1"
	energy=$(joules)
	echo "$(date +%T) burst epp=$1 secs=$((t1 - t0)) pkgJ=$energy $b" >>"$OUT"
	sysctl -qw machdep.hwp.epp=240
}

[ -x "$BURST" ] || { echo "Build $BURST first." >&2; exit 1; }
prepare
echo "=== epp-ab $(date) reps=$reps $(uname -v | awk '{print $4}') ac=$(ac) charge=$(charge)Wh" >>"$OUT"
sysctl -qw machdep.hwp.epp=240
i=0
while [ $i -lt $reps ]; do
	case $((i % 3)) in
	0) order="32 128 192 240" ;;
	1) order="240 192 128 32" ;;
	2) order="128 240 32 192" ;;
	esac
	for e in $order; do
		idle "before-epp$e"
		run $e
	done
	i=$((i + 1))
done
idle final
echo "=== done $(date) charge=$(charge)Wh" >>"$OUT"
