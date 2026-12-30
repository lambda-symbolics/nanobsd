#!/bin/sh
# Usage: s0ix-lpm.sh LABEL SECONDS [KEEPNET]
# Run one timed hold with s0ix-ac and append the residency counters of the
# S0i2.0 (mode 0) and S0i3.0 (mode 3) states of the PMC, read before and
# after the hold, to /var/tmp/s0ix-ac-LABEL.txt.  One count is 30.5 us.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/bin
lpm() {
	for o in 0xc80 0xc8c; do
		/usr/local/sbin/memread 0xfe001000 $o | awk '{ print $3 }'
	done | tr '\n' ' '
}
a=$(lpm)
/usr/local/bin/s0ix-ac "$1" "$2" "${3:-1}"
b=$(lpm)
echo "LPM residency mode0 mode3: before $a, after $b" >> /var/tmp/s0ix-ac-$1.txt
