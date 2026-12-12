#!/bin/sh
# Compare GPU frequency policies during fullscreen VP9 playback at 60 Hz.
set -eu
case $0 in
/var/tmp/rps/rps-ab.sh) ;;
*) echo 'Run the installed copy at /var/tmp/rps/rps-ab.sh.' >&2; exit 1 ;;
esac
. /var/tmp/rps/rps-lib.sh
. /var/tmp/rps/ff-ab.sh
. /var/tmp/rps/mh-state.sh
OUT=$R/rps-ab.txt
reps=${1:-3}
secs=${2:-60}
prepare_rps mpv "$reps" "$secs"
echo "=== rps-ab $(date) $(uname -v | cut -d: -f1) ac=$(envstat -d acpiacad0 | awk '/connected/ {print $2}') reps=$reps secs=$secs" | tee -a "$OUT"
sysctl hw.i915rps.rp0_mhz hw.i915rps.rp1_mhz hw.i915rps.rpe_mhz hw.i915rps.rpn_mhz >>"$OUT"
policy stock; sleep 5
meas desktop-stock
policy timer; sleep 5
meas desktop-timer
policy stock
mpvstart vaapi
i=0
while [ "$i" -lt "$reps" ]; do
	for p in stock timer timer-nopd rpe cap400; do
		policy "$p"
		sleep 10
		meas "mpv-vaapi-$p"
	done
	i=$((i + 1))
done
policy timer
mpvstop
mpvstart vaapi-copy
i=0
while [ "$i" -lt "$reps" ]; do
	sleep 10
	meas mpv-vaapi-copy-timer
	i=$((i + 1))
done
mpvstop
echo "=== rps-ab done $(date)" | tee -a "$OUT"
