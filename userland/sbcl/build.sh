#!/bin/sh
# Build the futex SBCL from /root/common-lisp/sbcl; log to /var/tmp/sbcl-build.log.
cd /root/common-lisp/sbcl || exit 1
PATH=/sbin:/usr/sbin:/usr/bin:/bin:/usr/pkg/bin:/usr/pkg/sbin; export PATH
SBCL_PAXCTL="paxctl +m"; export SBCL_PAXCTL
SBCL_CONTRIB_BLOCKLIST=sb-simd; export SBCL_CONTRIB_BLOCKLIST
date
sh make.sh --prefix=/usr/local --with-sb-thread \
    --xc-host="/usr/pkg/bin/sbcl --no-sysinit --no-userinit"
echo "EXIT $?"
date
