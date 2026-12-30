#!/bin/sh
PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin:/usr/local/bin; export PATH
cd /root/common-lisp/wifi || exit 1
echo "== test"; make test 2>&1 | grep -E '^ok$|FAIL|failed'
echo "== build"; rm -f wifi; make 2>&1 | grep -E 'error|undefined'; ls -la wifi
echo "== install"; make install >/dev/null 2>&1; wifi -v
echo "== live scan (detached; drops ssh)"; sbcl --noinform --non-interactive --load /var/tmp/scantest.lisp 2>&1 | grep -v -E '^;|^$|WARNING|redefining' | head -14
echo "== done"
