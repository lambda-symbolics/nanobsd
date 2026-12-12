#!/bin/sh
# Run from the repository root. Compile the scheduler check from kern_clock.c.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
awk '/^hardclock_solo\(/ { print "static bool"; emit=1 }
     emit { print; if ($0 == "}") exit }' kernel/kern/kern_clock.c >"$d/solo.h"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -I"$d" tests/sched-solo.c -o "$d/test"
"$d/test"
