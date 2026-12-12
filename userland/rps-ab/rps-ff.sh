#!/bin/sh
# Run as root: sh /var/tmp/rps/rps-ff.sh [REPS] [SECS]
# Compare GPU frequency policies during a Firefox animation at 60 Hz.
set -eu
case $0 in
/var/tmp/rps/rps-ff.sh) ;;
*) echo 'Run the installed copy at /var/tmp/rps/rps-ff.sh.' >&2; exit 1 ;;
esac
. /var/tmp/rps/rps-lib.sh
. /var/tmp/rps/ff-ab.sh
. /var/tmp/rps/mh-state.sh
OUT=$R/rps-ab.txt
reps=${1:-2}
secs=${2:-45}
prepare_rps firefox "$reps" "$secs"
echo "=== rps-ff $(date) $(uname -v | cut -d: -f1) ac=$(envstat -d acpiacad0 | awk '/connected/ {print $2}') reps=$reps secs=$secs" | tee -a "$OUT"
start_firefox
i=0
while [ "$i" -lt "$reps" ]; do
	for p in stock timer; do
		policy "$p"
		sleep 10
		check_firefox
		meas "ff-anim-$p"
		check_firefox
	done
	i=$((i + 1))
done
stop_firefox
echo "=== rps-ff done $(date)" | tee -a "$OUT"
