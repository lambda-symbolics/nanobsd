#!/bin/sh
# Compile the remote scheduling and replay paths against a fake clock.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
awk '/^#define\tCALLOUT_IDLE_BACKMAX/ { print }
     /^callout_(idle_age|idle_mark|idle_backdate|deadline|wake_earlier|hardclock)\(/ { print prev; emit=1 }
     emit { print; if ($0 == "}") emit=0 }
     { prev=$0 }' kernel/kern/kern_timeout.c >"$d/remote.h"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -I"$d" tests/callout-remote.c -o "$d/test"
"$d/test"
