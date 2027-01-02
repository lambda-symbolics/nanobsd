#!/bin/sh
# Start a headless Mahogany, open alacritty with lfetch in it, take the screenshot.
D=/var/tmp/lfetch-shot
export XDG_RUNTIME_DIR=$D/run XDG_CONFIG_HOME=$D/cfg FONTCONFIG_FILE=$D/fonts.conf
export WLR_BACKENDS=headless WLR_RENDERER=gles2 WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
mkdir -p $XDG_RUNTIME_DIR $D/fc-cache; chmod 700 $XDG_RUNTIME_DIR
rm -f $XDG_RUNTIME_DIR/wayland-* $D/shot.png
fc-cache $D/fonts > /dev/null 2>&1
/usr/local/bin/mahogany -l INFO > $D/mahogany.log 2>&1 &
MH=$!
i=0; while [ ! -S $XDG_RUNTIME_DIR/wayland-0 ] && [ $i -lt 100 ]; do sleep 0.2; i=$((i+1)); done
export WAYLAND_DISPLAY=$XDG_RUNTIME_DIR/wayland-0
env USER=mag LOGNAME=mag SHELL=/usr/local/bin/cclsh HOME=/home/mag \
    /usr/pkg/bin/alacritty --config-file $D/cfg/alacritty/alacritty.toml \
    -e /bin/sh -c 'printf "\033[?25l"; XDG_RUNTIME_DIR=/var/run/user/1000 /usr/local/bin/lfetch --init /var/tmp/lfetch-shot/lfetch-shot.lisp; sleep 30' > $D/alacritty.log 2>&1 &
AL=$!
sleep ${SHOT_WAIT:-6}
/usr/pkg/bin/grim $D/shot.png
echo grim $?
kill $AL $MH 2>/dev/null; sleep 1; kill -9 $AL $MH 2>/dev/null
