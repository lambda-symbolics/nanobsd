#!/bin/sh
# Run pinch-test.lisp under a headless Mahogany. Run as root on the laptop.
# Marionette runs the script that makes the pinch in the Firefox window.
export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
R=/var/tmp/ngtest
export XDG_RUNTIME_DIR=$R/run XDG_CONFIG_HOME=$R/cfg HOME=$R/home
export MAHOGANY_SOCKET=$R/run/mahogany.sock WAYLAND_DISPLAY=wayland-0
export NASDF_USE_LOGICAL_PATHS=true
export XDG_SESSION_TYPE=wayland
export MOZ_MARIONETTE=1 MOZ_REMOTE_ALLOW_SYSTEM_ACCESS=1
# NYXT is the Nyxt tree under test.
export NYXT=${NYXT:-/root/common-lisp/nyxt}
export NYXT_GECKO_BRIDGE=$NYXT/source/renderer/gecko/bridge
export LD_LIBRARY_PATH=/usr/pkg/lib:/usr/local/lib
export CL_SOURCE_REGISTRY="(:source-registry :ignore-inherited-configuration)"
export XDG_CACHE_HOME=/root/.cache
export MAKE=/var/tmp/nyxt-bin/clipmake
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME $HOME $R/theme*.png
mkdir -p $XDG_RUNTIME_DIR $XDG_CONFIG_HOME/mahogany $HOME
chmod 700 $XDG_RUNTIME_DIR
# The prefix key of Mahogany is s-z, as on the laptop, so C-t reaches Nyxt.
printf '(in-package #:mahogany)\n(setf (state-prefix-key *compositor-state*) (kbd "s-z"))\n' > $XDG_CONFIG_HOME/mahogany/init.lisp
mkdir -p $XDG_CONFIG_HOME/nyxt; cp /var/tmp/nyxt-config.lisp $XDG_CONFIG_HOME/nyxt/config.lisp
( export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
  exec mahogany -l INFO ) > $R/mahogany.log 2>&1 &
P=$!
i=0; while [ ! -S $MAHOGANY_SOCKET ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
sleep 1
cd $NYXT
timeout 400 /usr/local/bin/sbcl --dynamic-space-size 4096 --no-userinit --non-interactive \
  --load $R/pinch-test.lisp > $R/pinch-test.log 2>&1
echo "test rc=$?"
cp $HOME/.local/share/nyxt/gecko.log $R/gecko.log 2>/dev/null
kill $P; wait $P 2>/dev/null
grep '^TEST:' $R/pinch-test.log
