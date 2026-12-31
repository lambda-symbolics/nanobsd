#!/bin/sh
# Run session-test.lisp under a headless Mahogany. Run as root on the laptop.
export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
R=/var/tmp/ngtest
export XDG_RUNTIME_DIR=$R/run XDG_CONFIG_HOME=$R/cfg HOME=$R/home
export MAHOGANY_SOCKET=$R/run/mahogany.sock WAYLAND_DISPLAY=wayland-0
export NASDF_USE_LOGICAL_PATHS=true
export XDG_SESSION_TYPE=wayland
# NYXT is the Nyxt tree under test.
export NYXT=${NYXT:-/root/common-lisp/nyxt}
export NYXT_GECKO_BRIDGE=$NYXT/source/renderer/gecko/bridge
export LD_LIBRARY_PATH=/usr/pkg/lib:/usr/local/lib
export CL_SOURCE_REGISTRY="(:source-registry :ignore-inherited-configuration)"
export XDG_CACHE_HOME=/root/.cache
export MAKE=/var/tmp/nyxt-bin/clipmake
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME $HOME $R/theme*.png $R/pages
mkdir -p $XDG_RUNTIME_DIR $XDG_CONFIG_HOME/mahogany $HOME
chmod 700 $XDG_RUNTIME_DIR
echo '(in-package #:mahogany)' > $XDG_CONFIG_HOME/mahogany/init.lisp
mkdir -p $R/pages
for name in a b c private; do
  title=$(echo $name | tr a-z A-Z)
  printf '<!DOCTYPE html><title>Page %s</title><p>Page %s</p>\n' "$title" "$title" > $R/pages/$name.html
done
mkdir -p $XDG_CONFIG_HOME/nyxt; cp /var/tmp/nyxt-config.lisp $XDG_CONFIG_HOME/nyxt/config.lisp
( export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
  exec mahogany -l INFO ) > $R/mahogany.log 2>&1 &
P=$!
i=0; while [ ! -S $MAHOGANY_SOCKET ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
sleep 1
cd $NYXT
timeout 400 /usr/local/bin/sbcl --dynamic-space-size 4096 --no-userinit --non-interactive \
  --load $R/session-test.lisp > $R/session-test.log 2>&1
echo "test rc=$?"
cp $HOME/.local/share/nyxt/gecko.log $R/gecko.log 2>/dev/null
kill $P; wait $P 2>/dev/null
grep '^TEST:' $R/session-test.log
