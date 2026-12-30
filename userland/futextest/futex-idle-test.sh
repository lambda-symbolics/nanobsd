#!/bin/sh
# futex-idle-test.sh SBCL: count wakeups of SBCL threads blocked for 20 s.
sbcl=${1:-sbcl}
$sbcl --noinform --non-interactive --no-userinit --no-sysinit --load /var/tmp/futex-idle-test.lisp > /tmp/futex-test.out 2>&1 &
p=$!
sleep 3
a=$(ps -o nvcsw= -p $p); sleep 20; b=$(ps -o nvcsw= -p $p)
wait $p
head -1 /tmp/futex-test.out
echo "  wakeups in 20 s while blocked: $((b - a))"
tail -3 /tmp/futex-test.out
