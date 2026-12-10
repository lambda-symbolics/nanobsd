#!/bin/sh
# Headless test that Remmina opens the main window under Mahogany and loads
# the plugins.  Run as root on the laptop: sh remmina-smoke-test.sh
export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
export XDG_RUNTIME_DIR=/var/tmp/rmrun XDG_CONFIG_HOME=/var/tmp/rmcfg HOME=/var/tmp/rmhome
export MAHOGANY_SOCKET=/var/tmp/rmrun/mahogany.sock WAYLAND_DISPLAY=wayland-0
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME $HOME
mkdir -p $XDG_RUNTIME_DIR $XDG_CONFIG_HOME/mahogany $HOME
chmod 700 $XDG_RUNTIME_DIR
echo '(in-package #:mahogany)' > $XDG_CONFIG_HOME/mahogany/init.lisp
( export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
  exec mahogany -l INFO ) > /var/tmp/rm-mahogany.log 2>&1 &
P=$!
i=0; while [ ! -S $MAHOGANY_SOCKET ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
sleep 1
( export GDK_BACKEND=wayland G_MESSAGES_DEBUG=remmina NO_AT_BRIDGE=1
  exec remmina ) > /var/tmp/rm-remmina.log 2>&1 &
R=$!
sleep 5
if kill -0 $R 2>/dev/null; then echo "remmina: running"; else echo "remmina: exited"; fi
grim /var/tmp/remmina-smoke.png
kill $R; wait $R 2>/dev/null
kill $P; wait $P 2>/dev/null
grep -iE 'plugin|critical|error' /var/tmp/rm-remmina.log | head -20
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME $HOME
