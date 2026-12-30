#!/bin/sh
# Put the HD Audio link (0:31:3) in reset while hdaudio0 is runtime
# suspended: D0, stop CORB/RIRB, interrupts off, CRST=0, back to D3.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin
rd() { pcictl pci0 read -d 31 -f 3 $1; }
wr() { pcictl pci0 write -d 31 -f 3 $1 $2; }
pm=$(rd 0x54); lo=$(rd 0x10); hi=$(rd 0x14)
echo "PMCSR=$pm BAR lo=$lo hi=$hi"
case $((0x$pm & 3)) in 3) ;; *) echo "not in D3, the driver is using it: stop"; exit 1;; esac
base=$(printf '0x%x' $(( (0x$hi << 32) | (0x$lo & 0xfffffff0) )))
echo "base=$base"
wr 0x54 $(printf '0x%x' $((0x$pm & ~3)))
sleep 1
echo "PMCSR now $(rd 0x54)"
g=$(/usr/local/sbin/memread $base 0x8 | awk '{print $3}')
c=$(/usr/local/sbin/memread $base 0x4c | awk '{print $3}')
r=$(/usr/local/sbin/memread $base 0x5c | awk '{print $3}')
i=$(/usr/local/sbin/memread $base 0x20 | awk '{print $3}')
echo "GCTL=$g CORBword=$c RIRBword=$r INTCTL=$i"
case $g in 0xffffffff) echo "MMIO not readable: restore D3"; wr 0x54 0x$pm; exit 1;; esac
/usr/local/sbin/memwrite $base 0x20 0
/usr/local/sbin/memwrite $base 0x4c $(printf '0x%x' $(( c & ~0x2 )))
/usr/local/sbin/memwrite $base 0x5c $(printf '0x%x' $(( r & ~0x7 )))
sleep 1
/usr/local/sbin/memwrite $base 0x8 $(printf '0x%x' $(( g & ~0x1 )))
sleep 1
echo "GCTL after: $(/usr/local/sbin/memread $base 0x8 | awk '{print $3}')"
wr 0x54 0x$pm
sleep 1
echo "PMCSR restored $(rd 0x54)"
