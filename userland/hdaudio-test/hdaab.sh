#!/bin/sh
# Usage: hdaab.sh ROUNDS SECONDS
# Compare awake idle power with hw.hdaudio.link_reset 1 (HD Audio power
# gated in D3) and 0 (link kept), ROUNDS rounds of SECONDS each, panel off.
# Results go to /var/tmp/hdaab.txt.  link_reset is 1 at the end.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/bin:/usr/pkg/bin
out=/var/tmp/hdaab.txt
rounds=${1:-2}
secs=${2:-600}
[ -f /var/tmp/silence.raw ] ||
	dd if=/dev/zero bs=192000 count=1 2>/dev/null > /var/tmp/silence.raw
state() {
	sysctl -w hw.hdaudio.link_reset=$1 >/dev/null
	audioplay -f -e slinear_le -P 16 -s 48000 -c 2 /var/tmp/silence.raw
	sleep 20
}
until /usr/local/sbin/blprobe 1 2000 | grep -q 'panel=off'; do sleep 10; done
echo "=== hdaab $(date) rounds=$rounds secs=$secs" >> $out
i=0
while [ $i -lt $rounds ]; do
	for s in 1 0; do
		state $s
		hda=$(/usr/local/sbin/ppfear.sh | tail -1 | grep -o 'HDA_PGD[0-9]' | tr '\n' ' ')
		echo "link_reset=$s on:[$hda] $(powermeas $secs hda-$s)" >> $out
	done
	i=$((i + 1))
done
state 1
echo "=== done $(date) link_reset=$(sysctl -n hw.hdaudio.link_reset)" >> $out
