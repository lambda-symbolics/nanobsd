#!/bin/sh
# Run as root on NetBSD. Pin the test processes to one first-class CPU.
set -eu
export PATH=/sbin:/bin:/usr/sbin:/usr/bin
ulimit -c 0
original=$(sysctl -n kern.sched_solo)
d=$(mktemp -d)
pid=
cleanup() {
	if [ -n "$pid" ]; then wait "$pid" || :; fi
	rm -rf "$d"
	sysctl -w kern.sched_solo="$original"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cat >"$d/burn.c" <<'C'
#include <sys/resource.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
static volatile sig_atomic_t done;
static void stop(int sig) { done = sig; }
int main(int argc, char **argv)
{
	struct rusage ru;
	unsigned long n = 0;
	signal(SIGALRM, stop);
	alarm(argc > 1 ? 9 : 3);
	while (!done)
		n++;
	getrusage(RUSAGE_SELF, &ru);
	printf("pid=%d iterations=%lu user=%ld.%06ld nivcsw=%ld\n",
	    getpid(), n, (long)ru.ru_utime.tv_sec, (long)ru.ru_utime.tv_usec,
	    ru.ru_nivcsw);
	return ru.ru_utime.tv_sec < 1;
}
C
cc -O2 -o "$d/burn" "$d/burn.c"
for mode in 0 1; do
	sysctl -w kern.sched_solo=$mode
	before=$(sysctl -n kern.sched_solo_skips)
	schedctl -A 0 "$d/burn"
	delta=$(($(sysctl -n kern.sched_solo_skips) - before))
	echo "skips=$delta"
	if [ "$mode" = 0 ]; then test "$delta" = 0; else test "$delta" -gt 0; fi
done
schedctl -A 0 "$d/burn" &
pid=$!
schedctl -A 0 "$d/burn"
wait "$pid"
pid=
rc=0
(ulimit -t 2; exec schedctl -A 0 "$d/burn" limit) || rc=$?
echo "CPU limit: exit $rc"
[ "$rc" = 137 ] || [ "$rc" = 152 ]
