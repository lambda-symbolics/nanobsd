#!/bin/sh
# Usage: brnstest.sh LABEL
# Wake the panel, run the brightness restore of the firmware (BRNS) with the
# brnsprobe module, and record the backlight PWM for 3 s around it with
# blprobe. Then set a level through acpivga and record the PWM again. The
# output goes to /var/tmp/brnstest-LABEL.log. Run as root on the laptop.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/bin
label=${1:?label}
log=/var/tmp/brnstest-$label.log
blprobe=/var/tmp/blprobe/blprobe
module=/var/tmp/brnsprobe/brnsprobe.kmod
mhcu() {
	MAHOGANY_SOCKET=/var/run/user/1000/mahogany.sock /usr/local/bin/mhcu "$@"
}
{
	echo "== $(date '+%F %T') $label, $(sysctl -n kern.version | head -1)"
	sysctl hw.drm2.i915_modparams.lispbsd_native_backlight 2>&1
	before=$(sysctl -n hw.acpi.acpiout15.brightness)
	echo "acpiout15 brightness before: $before"
	mhcu wake
	sleep 1
	echo "-- BRNS"
	$blprobe 3 2000 &
	probe=$!
	sleep 0.5
	modload $module && modunload brnsprobe
	wait $probe
	echo "acpiout15 brightness after BRNS: $(sysctl -n hw.acpi.acpiout15.brightness)"
	echo "-- set 60 through acpivga"
	$blprobe 2 2000 &
	probe=$!
	sleep 0.5
	sysctl -w hw.acpi.acpiout15.brightness=60 hw.acpi.acpiout16.brightness=60
	wait $probe
	echo "-- set $before through acpivga"
	$blprobe 2 2000 &
	probe=$!
	sleep 0.5
	sysctl -w hw.acpi.acpiout15.brightness=$before \
	    hw.acpi.acpiout16.brightness=$before
	wait $probe
	dmesg | grep brnsprobe | tail -2
} > "$log" 2>&1
cat "$log"
