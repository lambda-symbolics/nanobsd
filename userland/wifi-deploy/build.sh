#!/bin/sh
# Build, test and install wifi with the futex SBCL.  No live scans.
PATH=/usr/local/bin:/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin:/usr/pkg/sbin; export PATH
LISP=/usr/local/bin/sbcl; export LISP
cd /root/common-lisp/wifi || exit 1
echo "== test ($(date +%T))"; make test 2>&1 | grep -E '^ok$|^FAIL|failed|caught (ERROR|WARNING)'
echo "== build"; rm -f wifi; find . -name '*.fasl' -delete; make 2>&1 | grep -E ' error|undefined|caught (ERROR|WARNING)'; ls -la wifi
echo "== install"; make install >/dev/null 2>&1; ls -la /usr/local/bin/wifi; /usr/local/bin/wifi -v
grep -c -a "2.6.9.4-508fd6cc9-netbsd-futex" /usr/local/bin/wifi
echo "== done ($(date +%T))"
