#!/bin/sh
# Usage: pmclive.sh [SAMPLES]
# Print, for the six live low-power status words of the PMC, the bits set in
# all samples (AND) and the bits set in any sample (OR).  One sample each
# 200 ms.
n=${1:-10}
i=0
and0=ffffffff; and1=ffffffff; and2=ffffffff; and3=ffffffff; and4=ffffffff; and5=ffffffff
or0=0; or1=0; or2=0; or3=0; or4=0; or5=0
while [ $i -lt $n ]; do
	k=0
	for o in 0xc5c 0xc60 0xc64 0xc68 0xc6c 0xc70; do
		v=$(/usr/local/sbin/memread 0xfe001000 $o | awk '{print substr($3,3)}')
		eval "a=\$and$k; r=\$or$k"
		a=$(printf '%x' $((0x$a & 0x$v))); r=$(printf '%x' $((0x$r | 0x$v)))
		eval "and$k=$a; or$k=$r"
		k=$((k + 1))
	done
	i=$((i + 1))
	sleep 0.2
done
printf 'AND %8s %8s %8s %8s %8s %8s\n' $and0 $and1 $and2 $and3 $and4 $and5
printf 'OR  %8s %8s %8s %8s %8s %8s\n' $or0 $or1 $or2 $or3 $or4 $or5
