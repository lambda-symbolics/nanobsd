#!/bin/sh
# Run as root on a quiet NetBSD machine. Compile userland/poller.c as ./poller.
# Usage: sh tests/callout-idle.sh [seconds per run] [period in ms, 0 for idle]
set -eu
export PATH=/sbin:/usr/sbin:/bin:/usr/bin
seconds=${1:-10}
period=${2:-100}
[ "$seconds" -gt 0 ] && [ "$period" -ge 0 ] || exit 2
[ "$period" = 0 ] || [ -x ./poller ] || exit 2
[ "$(sysctl -n machdep.cidle.tickless)" = 1 ]
[ "$(sysctl -n machdep.cidle.forceskip)" = 0 ]
key=kern.callout_idle_file
original=$(sysctl -n "$key")
trap 'sysctl -w "$key=$original" >/dev/null' EXIT
trap 'exit 1' HUP INT TERM

# vmstat -i omits the secondary CPUs. Their timers count as misc events.
timers() {
	vmstat -ev | awk '/^cpu[0-9]+ timer / { n++; sum += $3 }
	    END { if (!n) exit 1; print sum }'
}

for mode in 0 1 1 0; do
	sysctl -w "$key=$mode" >/dev/null
	before=$(timers)
	if [ "$period" = 0 ]; then
		sleep "$seconds"
		work=idle
	else
		work=$(./poller -p "$period" -d "$seconds" -w 60000)
	fi
	after=$(timers)
	echo "idle_file=$mode seconds=$seconds timers=$((after - before)) $work"
done
