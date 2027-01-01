#!/bin/sh
# Exercise the MP scheduler's idle scan with a synthetic CPU topology.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
awk '/^sched_idle\(/ { print "void"; emit=1 }
     emit { print; if ($0 == "}") exit }' kernel/kern/kern_runq.c >"$d/idle.h"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -I"$d" tests/sched-idle.c -o "$d/test"
"$d/test"
