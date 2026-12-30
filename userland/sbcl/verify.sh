#!/bin/sh
# Verify the futex SBCL from the build tree: idle wakeups of blocked threads,
# then SBCL's own thread tests.  Log: /var/tmp/sbcl-verify.log
PATH=/sbin:/usr/sbin:/usr/bin:/bin:/usr/pkg/bin:/usr/pkg/sbin; export PATH
cd /root/common-lisp/sbcl || exit 1
echo "== $(date '+%T') runtime PaX flags"; paxctl src/runtime/sbcl
echo "== $(date '+%T') features"
./run-sbcl.sh --noinform --non-interactive --eval '(progn (print (lisp-implementation-version)) (print (list :sb-futex (find :sb-futex sb-impl:+internal-features+) (find :sb-futex *features*))) (terpri))' 2>&1 | tail -2
echo "== $(date '+%T') blocked-thread test, futex SBCL"
/var/tmp/futex-idle-test.sh /root/common-lisp/sbcl/run-sbcl.sh
echo "== $(date '+%T') SBCL thread tests"
cd tests && sh run-tests.sh threads.pure.lisp threads.impure.lisp deadline.impure.lisp timer.impure.lisp 2>&1 | tail -40
echo "== $(date '+%T') done"
