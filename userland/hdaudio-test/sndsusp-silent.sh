#!/bin/sh
# Play 60 s of silence across a 20 s s2idle and log the stream interrupts
# before and after, the audioplay exit status and the hdaudio messages.
# Output: /var/tmp/sndsusp-silent.log
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin
L=/var/tmp/sndsusp-silent.log
dd if=/dev/zero bs=192000 count=60 2>/dev/null > /var/tmp/silence60.raw
irqs() { sysctl -n hw.hdaudio.stats.stream_irqs; }
{
echo "== start $(date +%T) irqs=$(irqs) link_reset=$(sysctl -n hw.hdaudio.link_reset)"
audioplay -d /dev/audio0 -f -e slinear_le -P 16 -s 48000 -c 2 /var/tmp/silence60.raw > /var/tmp/sndsusp-ap.out 2>&1 &
AP=$!
sleep 5
echo "== playing $(date +%T) irqs=$(irqs) pmcsr=$(pcictl pci0 read -d 31 -f 3 0x54)"
sysctl -w hw.acpi.sleep.freeze_timeout=20 >/dev/null
sysctl -w hw.acpi.sleep.freeze=1
sysctl -w hw.acpi.sleep.freeze_timeout=0 >/dev/null
sleep 3
echo "== after3s $(date +%T) irqs=$(irqs) pmcsr=$(pcictl pci0 read -d 31 -f 3 0x54)"
sleep 5
echo "== after8s $(date +%T) irqs=$(irqs)"
wait $AP; echo "audioplay exit $? $(date +%T)"
cat /var/tmp/sndsusp-ap.out
sysctl hw.hdaudio.stats.cmd_timeouts hw.hdaudio.stats.cmd_skipped hw.acpi.sleep.freeze_timeout
dmesg | grep -i -e hdaudio0 -e hdafg0 -e audio0 | tail -5
echo done
} > $L 2>&1
