#!/bin/sh
# 30 min soak: alternating spin values, logs any stale read.
end=$(( $(date +%s) + 1800 )); n=0; bad=0
while [ $(date +%s) -lt $end ]; do
	for sp in 0 5000 50000; do
		out=$(TLBTEST_SPIN=$sp /var/tmp/tlbtest 20000 2>&1); rc=$?
		n=$((n+1)); [ $rc -ne 0 ] && { bad=$((bad+1)); echo "$(date) spin $sp FAILED: $out" >> /var/tmp/tlbsoak.log; }
	done
done
echo "$(date) soak done: runs $n failed $bad" >> /var/tmp/tlbsoak.log
