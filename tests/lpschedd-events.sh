#!/bin/sh
# Run on NetBSD as an ordinary user. Use private state and real kqueue events.
set -eu
[ "$(id -u)" != 0 ] || exit 1
d=$(mktemp -d)
pid=
trap 'if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || :; fi; rm -rf "$d"' EXIT
sed -e 's|/var/run/lpsched|./lpsched|g' \
    -e 's|pidfile("lpschedd")|pidfile("./daemon.pid")|' \
    -e 's|if (dryrun)$|if (true)|' userland/lpschedd.c >"$d/test.c"
cd "$d"
cc -Wall -Werror -O2 -o test test.c -lutil
cc -O2 -Wall -Werror -o notify -x c - <<'EOF'
#include <sys/socket.h>
#include <sys/un.h>
#include <stdio.h>
#include <unistd.h>
int main(int argc, char **argv) {
	struct sockaddr_un addr = { .sun_family = AF_LOCAL, .sun_path = "./lpsched.sock" };
	int fd = socket(AF_LOCAL, SOCK_DGRAM, 0);
	char buf[32];
	int len = argc > 1 ? snprintf(buf, sizeof(buf), "fgpid %s", argv[1]) :
	    snprintf(buf, sizeof(buf), "input %d", getppid());
	if (len < 0 || (size_t)len >= sizeof(buf)) return 1;
	return sendto(fd, buf, len, 0, (struct sockaddr *)&addr, sizeof(addr)) != len;
}
EOF
start() {
	./test -d -P 5000 -Q 15000 2>log &
	pid=$!
	await 'profile -> perf'
}
await() {
	for i in 1 2 3 4 5 6 7 8 9 10; do
		if [ "$(grep -Ec "$1" log)" -ge "${2:-1}" ]; then return; fi
		sleep 0.1
	done
	cat log >&2
	exit 1
}
stop() {
	kill -TERM "$pid"
	wait "$pid"
	pid=
	[ ! -e daemon.pid ] && [ ! -e lpsched.sock ] && [ ! -e lpsched.epp0 ]
}

echo 1 > lpsched.ac
start
if timeout 2 ./test -d 2>duplicate; then exit 1; fi
[ "$(cat daemon.pid)" = "$pid" ]
./notify
await 'input from compositor'
sleep 5 &
fg=$!
./notify "$fg"
await "machdep.lpsched.fgpid=$fg"
./notify "$$"
await "machdep.lpsched.fgpid=$$"
./notify "$fg"
await "machdep.lpsched.fgpid=$fg" 2
kill "$fg"
wait "$fg" 2>/dev/null || :
await 'machdep.lpsched.fgpid=0' 2
stop
[ "$(awk '{print $1}' lpsched.input)" = "$$" ]
start
[ -f lpsched.input ]
echo 0 > lpsched.ac
await 'profile -> (powersave|batch|balanced|load)'
echo 1 > next
mv next lpsched.ac
await 'profile -> perf' 2
stop
echo "$$ 0 0" > lpsched.input
start
[ ! -e lpsched.input ]
stop