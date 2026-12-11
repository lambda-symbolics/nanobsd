#!/bin/sh
# Run as root only in a disposable guest with the test policy.
set -eu
PATH=/bin:/sbin:/usr/bin:/usr/sbin
export PATH
test "$(sysctl -n machdep.booted_kernel)" = /netbsd.lispinit
status=/var/run/lispinit/status
field() { awk -v key="$1" -v n="$2" '$1 == key { print $n }' "$status" 2>/dev/null || :; }
await() {
	i=0
	until [ "$(field "$1" 2)" = "$2" ]; do
		i=$((i + 1)); [ "$i" -le 100 ] || { lispctl status; exit 1; }
		sleep .1
	done
}
await alpha up
await beta up
await on-demand down
lispctl start on-demand
await on-demand up
lispctl pause
await alpha down
await beta down
await on-demand up
lispctl resume
await beta up
lispctl stop on-demand
await on-demand down
lispctl start stubborn
await stubborn up
sleep 1
lispctl stop stubborn
await stubborn down
test "$(field stubborn 5)" = 137
old=$(field alpha 3)
kill -KILL "$old"
await alpha backoff
await beta down
await alpha up
await beta up
test "$(field alpha 3)" != "$old"
lispctl start bad
await bad failed
test "$(field bad 4)" = 3
lispctl status
old=$(field alpha 3)
manager=$(field manager 2)
kill -KILL "$manager"
sleep 3
await beta up
test "$(field manager 2)" != "$manager"
if kill -0 "$old" 2>/dev/null; then exit 1; fi
lispctl status
printf 'Lispinit lifecycle checks passed.\n'
