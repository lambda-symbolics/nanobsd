#!/bin/sh
PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin:/usr/pkg/sbin:/usr/local/bin; export PATH
cd /root/common-lisp/wifi || exit 1
echo "== test ($(date +%T))"; make test 2>&1 | grep -E '^ok$|FAIL|failed'
echo "== build"; rm -f wifi; find . -name '*.fasl' -delete; make 2>&1 | grep -E ' error|undefined|caught (ERROR|WARNING)'; ls -la wifi
echo "== install"; make install >/dev/null 2>&1; ls -la /usr/local/bin/wifi; wifi -v
echo "== fake backend in a pty ($(date +%T))"
cd /var/tmp/wifitest && WIFI_SRC=/root/common-lisp/wifi WIFI_LOG=/var/tmp/wifitest/keys.log python3.13 ptyrun.py sbcl --script ptydrive.lisp > screen.out 2> pty.err; tail -1 pty.err; cat keys.log
echo "== incremental scan, real backend ($(date +%T)); drops ssh"
sbcl --noinform --non-interactive --load /var/tmp/wifitest/scantest-incr.lisp 2>&1 | grep -v -E '^;|^$|WARNING|redefining'
sleep 3
echo "== real TUI in a pty, navigation keys only ($(date +%T))"
python3.13 /var/tmp/wifitest/ptyreal.py 2>&1 | tail -8
echo "== done ($(date +%T))"
