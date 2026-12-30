#!/bin/sh
# tlbab.sh: after the TLB soak, idle TLB IPI rate with lazyskip off/on/off/on.
export PATH=/usr/local/bin:/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin
LOG=/var/tmp/tlbab.log
until grep -q 'soak done' /var/tmp/tlbsoak.log 2>/dev/null; do sleep 20; done
tail -1 /var/tmp/tlbsoak.log > $LOG
MAHOGANY_SOCKET=/var/run/user/1000/mahogany.sock /usr/local/bin/mahoganyctl '(idle-blank)' >/dev/null
sleep 30
rapl() { sysctl -n machdep.cidle.rapl | sed 's/.*raw=\([0-9]*\).*/\1/'; }
ipis() { vmstat -e | awk '/TLB shootdown/ && /intr/ {s+=$(NF-2)} END {print s+0}'; }
rounds() { vmstat -i | awk '/TLB shootdown/ {print $(NF-1)}'; }
skipped() { vmstat -e | awk '/TLB lazy CPUs skipped/ {print $(NF-2)}'; }
for v in 0 1 0 1; do
	sysctl -w machdep.tlb_lazyskip=$v >/dev/null; sleep 10
	r0=$(rapl); a0=$(rounds); k0=$(skipped); k0=${k0:-0}; t0=$(date +%s)
	sleep 90
	r1=$(rapl); a1=$(rounds); k1=$(skipped); k1=${k1:-0}; t1=$(date +%s); dt=$((t1-t0))
	echo "lazyskip=$v: shootdown rounds/s $(echo "scale=1; ($a1-$a0)/$dt" | bc), lazy CPUs skipped/s $(echo "scale=1; ($k1-$k0)/$dt" | bc), package $(echo "scale=3; ($r1-$r0)*61.035/1000000/$dt" | bc) W" >> $LOG
done
sysctl -w machdep.tlb_lazyskip=1 >/dev/null
echo done >> $LOG
