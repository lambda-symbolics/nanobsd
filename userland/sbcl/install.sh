#!/bin/sh
# Install the futex SBCL under /usr/local (pkgsrc's /usr/pkg/bin/sbcl stays).
PATH=/sbin:/usr/sbin:/usr/bin:/bin:/usr/pkg/bin:/usr/pkg/sbin; export PATH
cd /root/common-lisp/sbcl || exit 1
sh install.sh
paxctl /usr/local/bin/sbcl
/usr/local/bin/sbcl --noinform --non-interactive --eval '(progn (print (lisp-implementation-version)) (print (sb-int:sbcl-homedir-pathname)) (require :sb-posix) (print :contribs-ok) (terpri))'
