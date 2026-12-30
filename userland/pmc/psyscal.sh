#!/bin/sh
# Usage: psyscal.sh SECONDS
# Compare the platform energy counter (PSYS) with the battery discharge rate
# while idle and while 4 busy loops run, SECONDS each.  Writes
# /var/tmp/psyscal.txt.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/bin
secs=${1:-120}
out=/var/tmp/psyscal.txt
field() { sysctl -n machdep.cidle.rapl | tr ' ' '\n' | sed -n "s/^$1=//p"; }
rate() { envstat -d acpibat0 2>/dev/null | awk '/discharge rate/ {print $3}'; }
window() {
	label=$1
	p0=$(field psys); k0=$(field raw); t0=$(date +%s)
	n=0; sum=0
	while [ $(($(date +%s) - t0)) -lt $secs ]; do
		r=$(rate); [ -n "$r" ] && { sum=$(echo "$sum + $r" | bc); n=$((n + 1)); }
		sleep 5
	done
	p1=$(field psys); k1=$(field raw); t1=$(date +%s)
	dt=$((t1 - t0))
	echo "$label dt=$dt psys_units=$(( (p1 - p0) & 0xffffffff )) pkg_units=$(( (k1 - k0) & 0xffffffff )) bat_W=$(echo "scale=3; $sum / $n" | bc) psys_W61=$(echo "scale=3; ((($p1 - $p0) % 4294967296) * 61) / ($dt * 1000000)" | bc) pkg_W=$(echo "scale=3; ((($k1 - $k0) % 4294967296) * 61) / ($dt * 1000000)" | bc)" >> $out
}
echo "=== psyscal $(date)" >> $out
window idle
for i in 1 2 3 4; do yes > /dev/null & done
sleep 20
window load4
pkill -x yes
sleep 20
window idle2
