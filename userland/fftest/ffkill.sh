#!/bin/sh
# Stop the Firefox instance started by launch.sh.
set -eu
if [ "$(id -u)" = 0 ]; then
	echo 'Run ffkill.sh as the desktop user.' >&2
	exit 1
fi
cd "$(dirname "$0")"
[ -f ff.pid ] || exit 0
read -r pid < ff.pid
case $pid in
''|0*|1|*[!0-9]*) echo 'Invalid Firefox PID.' >&2; exit 1 ;;
esac

# Firefox changes argv. Check the profile lock and the executable name.
lock=$(readlink prof/lock) || exit 1
case $lock in
*+"$pid") ;;
*) echo 'The Firefox PID differs from the profile lock.' >&2; exit 1 ;;
esac
if ! ps -p "$pid" -o ucomm | awk '$1 ~ /^firefox(-bin)?$/ { found=1 } END { exit !found }'; then
	echo "PID $pid is not Firefox." >&2
	exit 1
fi
kill -TERM "$pid"
i=0
while kill -0 "$pid" 2>/dev/null; do
	if [ "$i" -ge 20 ]; then
		echo "Firefox PID $pid did not exit within 20 seconds." >&2
		exit 1
	fi
	sleep 1
	i=$((i + 1))
done
rm -f ff.pid
