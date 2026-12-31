#!/bin/sh
# Measure the idle system calls and the CPU time of every thread of a browser
# under a headless Mahogany. Run as root on the laptop.
# Usage: idle-probe.sh nyxt|firefox [URL] [SECONDS]
# WAIT is the time between the start and the trace, 45 seconds by default.
# NYXT_LAUNCHER is the program that starts Nyxt, /usr/local/bin/nyxt by default.
# If MOZ_LOG is set, it is passed to Firefox and the log goes to $P/moz.log.
export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
MODE=${1:-nyxt} URL=${2:-https://example.com/} SECONDS_=${3:-20}
R=/var/tmp/ngtest P=/var/tmp/ngtest/probe-$MODE
export XDG_RUNTIME_DIR=$R/run XDG_CONFIG_HOME=$R/cfg HOME=$R/home
export MAHOGANY_SOCKET=$R/run/mahogany.sock WAYLAND_DISPLAY=wayland-0 XDG_SESSION_TYPE=wayland
[ -n "$MOZ_LOG" ] && export MOZ_LOG MOZ_LOG_FILE=$P/moz.log
rm -rf $XDG_RUNTIME_DIR $XDG_CONFIG_HOME $HOME $P
mkdir -p $XDG_RUNTIME_DIR $XDG_CONFIG_HOME/mahogany $XDG_CONFIG_HOME/nyxt $P \
  $HOME/.config/mozilla/firefox/f0d23glq.default-default $HOME/ffprof
chmod 700 $XDG_RUNTIME_DIR
echo '(in-package #:mahogany)' > $XDG_CONFIG_HOME/mahogany/init.lisp
cp /var/tmp/nyxt-config.lisp $XDG_CONFIG_HOME/nyxt/config.lisp
U=/home/mag/.config/mozilla/firefox/f0d23glq.default-default/user.js
cp $U $HOME/.config/mozilla/firefox/f0d23glq.default-default/
cp $U $HOME/ffprof/
# EXTRA_PREFS holds more user.js lines for both test profiles.
if [ -n "$EXTRA_PREFS" ]; then
  printf '%s\n' "$EXTRA_PREFS" >> $HOME/.config/mozilla/firefox/f0d23glq.default-default/user.js
  printf '%s\n' "$EXTRA_PREFS" >> $HOME/ffprof/user.js
fi
( export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
  exec mahogany -l INFO ) > $P/mahogany.log 2>&1 &
M=$!
i=0; while [ ! -S $MAHOGANY_SOCKET ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
sleep 1
if [ $MODE = nyxt ]; then
  ${NYXT_LAUNCHER:-/usr/local/bin/nyxt} "$URL" > $P/browser.log 2>&1 &
else
  LD_LIBRARY_PATH=/usr/local/lib/nyxt-gecko /usr/local/lib/nyxt-gecko/firefox \
    --profile $HOME/ffprof --no-remote "$URL" > $P/browser.log 2>&1 &
fi
B=$!
sleep ${WAIT:-45}
# All descendants of B, including the children of the fork server.
PIDS=$B; NEW=$B
while [ -n "$NEW" ]; do
  NEXT=""; for p in $NEW; do NEXT="$NEXT $(pgrep -P $p | tr '\n' ' ')"; done
  NEW=$(echo $NEXT); PIDS="$PIDS $NEW"
done
echo $PIDS > $P/pids
ps -ax -o pid,ppid,command | awk -v s=" $PIDS " 'index(s, " "$1" ")' | cut -c1-120 > $P/tree.txt
snapshot() { ps -ax -s -o pid,lid,lname,cputime,wchan | awk -v s=" $PIDS " 'index(s, " "$1" ")' > $1; }
snapshot $P/before.txt
for p in $PIDS; do ktrace -f $P/kt.$p -t cn -p $p; done
sleep $SECONDS_
for p in $PIDS; do ktrace -c -p $p; done
snapshot $P/after.txt
for p in $PIDS; do
  kdump -f $P/kt.$p 2>/dev/null | awk -v s=$SECONDS_ '$4 == "CALL" { split($5, a, "("); n[$2" "a[1]]++; t[$2]++ }
    END { for (k in t) printf "LWP %s %.1f/s\n", k, t[k]/s; for (k in n) if (n[k]/s >= 1) printf "  %s %.1f/s\n", k, n[k]/s }' > $P/calls.$p
done
kill $B; sleep 4; kill -9 $PIDS 2>/dev/null
kill $M; wait $M 2>/dev/null
# Summary: system calls per second for each process, and busy threads.
for p in $PIDS; do
  awk -v p=$p '/^LWP/ { sub("/s", "", $3); t += $3 } END { printf "%s %.0f calls/s\n", p, t }' $P/calls.$p
done > $P/summary.txt
awk '{ print $1"."$2, $3, $4 }' $P/before.txt | sort > $P/b.tmp
awk '{ print $1"."$2, $4 }' $P/after.txt | sort > $P/a.tmp
join $P/b.tmp $P/a.tmp | awk '$3 != $4' > $P/cpu.txt
rm $P/a.tmp $P/b.tmp
cat $P/summary.txt
