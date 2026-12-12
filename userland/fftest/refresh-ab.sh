#!/bin/sh
# Run as root: sh /var/tmp/rps/refresh-ab.sh [REPS]
# Compare package power at 60 and 30 Hz during a Firefox animation.
set -eu
case $0 in
/var/tmp/rps/refresh-ab.sh) ;;
*) echo 'Run the installed copy at /var/tmp/rps/refresh-ab.sh.' >&2; exit 1 ;;
esac
. /var/tmp/rps/ff-ab.sh
. /var/tmp/rps/mh-state.sh
OUT=$R/refresh-ab.txt
reps=${1:-3}

meas() {
	if [ -n "$ffpid" ]; then check_firefox; fi
	sample_start
	su mag -c "env PMEAS_LOG=/dev/null /usr/local/bin/pmeas $1 60" >>"$OUT"
	sample_end
	if [ -n "$ffpid" ]; then check_firefox; fi
	echo "  $1 $display_stats" >>"$OUT"
}

blank_sample() {
	panel off
	sleep 10
	meas "$1"
	panel on
	sleep 3
}

prepare "$reps"
echo "=== refresh-ab $(date) ac=$(envstat -d acpiacad0 | awk '/connected/ {print $2}')" >>"$OUT"
meas desktop-60
start_firefox
su mag -c "sh $T/gl.sh" >>"$OUT"
i=0
while [ "$i" -lt "$reps" ]; do
	for r in 60000 30000; do
		rate "$r"
		sleep 10
		meas "anim-$((r / 1000))hz"
	done
	i=$((i + 1))
done
rate 60000
group 5
sleep 10
meas anim-other-group
group 6
sleep 5
blank_sample anim-panel-off
stop_firefox
sleep 5
start_firefox '?static'
meas still-page
blank_sample still-page-panel-off
stop_firefox
sleep 5
blank_sample no-firefox-panel-off
echo "=== refresh-ab done $(date)" >>"$OUT"
