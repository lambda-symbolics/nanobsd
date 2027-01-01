#!/bin/sh
# Build the LispBSD reboot(8) and shutdown(8) on the Nano.
# Usage: build.sh [install]
# With "install", the stock binaries are kept as /sbin/reboot.stock and
# /sbin/shutdown.stock, and halt and poweroff stay links to reboot.
set -e
cd "$(dirname "$0")"
cc -O2 -Wall -DSUPPORT_UTMP -DSUPPORT_UTMPX -o reboot reboot.c -lutil
cc -O2 -Wall -I. -o shutdown shutdown.c
[ "$1" = install ] || exit 0
[ -f /sbin/reboot.stock ] || cp -p /sbin/reboot /sbin/reboot.stock
[ -f /sbin/shutdown.stock ] || cp -p /sbin/shutdown /sbin/shutdown.stock
install -o root -g wheel -m 555 reboot /sbin/reboot.new
mv -f /sbin/reboot.new /sbin/reboot
ln -f /sbin/reboot /sbin/halt
ln -f /sbin/reboot /sbin/poweroff
install -o root -g operator -m 4554 shutdown /sbin/shutdown.new
mv -f /sbin/shutdown.new /sbin/shutdown
ls -li /sbin/reboot /sbin/halt /sbin/poweroff /sbin/shutdown
