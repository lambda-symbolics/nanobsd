#!/bin/sh
# Usage: ishab.sh ROUNDS SECONDS
# Compare awake idle power with the sensor hub started by ish0 (A) and with
# ish0 detached and the sensor hub in D3cold (B), in ROUNDS rounds of A and
# B of SECONDS each.  Waits for the panel to be off first.  Results go to
# /var/tmp/ishab.txt.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/bin
out=/var/tmp/ishab.txt
rounds=${1:-2}
secs=${2:-600}
attached() { drvctl -l pci0 | grep -q '^pci0 ish0$'; }
state_a() {
	attached && return 0
	sysctl -w hw.acpi.sleep.idle_d3=0 >/dev/null
	drvctl -r pci0
	sleep 5
	sysctl -w hw.acpi.sleep.idle_d3=1 >/dev/null
}
state_b() {
	attached && drvctl -d ish0
	sysctl -w hw.acpi.sleep.idle_d3=1 >/dev/null
}
until /usr/local/sbin/blprobe 1 2000 | grep -q 'panel=off'; do sleep 10; done
echo "=== ishab $(date) rounds=$rounds secs=$secs" >> $out
i=0
while [ $i -lt $rounds ]; do
	for s in a b; do
		state_$s
		sleep 30
		echo "$s $(/usr/local/sbin/ppfear.sh | tail -1 | grep -o 'ISH' || echo ISH-gated) $(powermeas $secs ish-$s)" >> $out
	done
	i=$((i + 1))
done
state_a
echo "=== done $(date) $(sysctl -n hw.ish0.up 2>&1)" >> $out
