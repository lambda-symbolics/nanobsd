#!/bin/sh
# Headless test of the bar height: plain status, then a status with an emoji
# and CJK.  Run as root on the laptop: sh bar-height-test.sh LIBDIR (old libheart: /usr/local/lib)
M=/root/common-lisp/mahogany
LIB=${1:-$M/build/heart}
export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
export XDG_RUNTIME_DIR=/var/tmp/bhrun XDG_CONFIG_HOME=/var/tmp/bhcfg
export MAHOGANY_SOCKET=/var/tmp/bhrun/mahogany.sock WAYLAND_DISPLAY=wayland-0
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME; mkdir -p $XDG_RUNTIME_DIR $XDG_CONFIG_HOME/mahogany
chmod 700 $XDG_RUNTIME_DIR
echo '(in-package #:mahogany) (setf *bar-font* "ProFontExtended 9") (bar-start)' > $XDG_CONFIG_HOME/mahogany/init.lisp
( export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
  export LD_LIBRARY_PATH=$LIB
  exec $M/build/mahogany -l INFO ) > /var/tmp/bh.log 2>&1 &
P=$!
i=0; while [ ! -S $MAHOGANY_SOCKET ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
sleep 1
H='(let (r) (maphash (lambda (k v) (when (consp k) (push v r))) mahogany::*bar-last*) r)'
echo "lib $LIB"
mahoganyctl '(progn (setf mahogany::*bar-status* "clk=23:35 ssid=plain") (mahogany::bar-refresh :force t))' >/dev/null
echo "plain: $(mahoganyctl "$H")"
mahoganyctl '(progn (setf mahogany::*bar-status* "clk=23:35 ssid=emoji 🙂 kanji 日本") (mahogany::bar-refresh :force t))' >/dev/null
echo "emoji: $(mahoganyctl "$H")"
grim -g '0,0 1280x24' /var/tmp/bh-$(basename $(dirname $LIB)).png
kill $P; wait $P 2>/dev/null
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME
