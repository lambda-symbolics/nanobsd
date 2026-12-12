# Install the benchmarks and shell libraries in /var/tmp/rps as root.
# Run the desktop scripts in /var/tmp/fftest as mag.
export PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/pkg/bin:/usr/local/bin LC_ALL=C
T=/var/tmp/fftest
R=/var/tmp/rps

governor() { /etc/rc.d/lpschedd "$1"; }
mh() { su mag -c "sh $T/mhctl.sh '$1'"; }
panel() { su mag -c "sh $T/mhform.sh $T/mh-$1.lisp" >/dev/null; }
group() { su mag -c "sh $T/mhgrp.sh $1" >/dev/null; }
rate() { mh "(hrt:output-set-refresh (first (mahogany::idle-outputs)) $1)" >/dev/null; }
frames() { mh '(hrt:output-frames-rendered (first (mahogany::idle-outputs)))'; }

# Read the Nano GT RC6 counter only if the protected copy of memread exists.
rc6() {
	if [ ! -x "$R/memread" ]; then
		echo N/A
		return
	fi
	reading=$("$R/memread" 0x603c138000 0x108)
	value=$(printf '%s\n' "$reading" | awk '{print $NF}')
	printf '%d\n' "$value"
}

sample_start() {
	f0=$(frames)
	s0=$(sysctl -n machdep.cidle.residency)
	g0=$(rc6)
	t0=$(date +%s)
}

sample_end() {
	f1=$(frames)
	s1=$(sysctl -n machdep.cidle.residency)
	g1=$(rc6)
	elapsed=$(( $(date +%s) - t0 ))
	display_stats=$(printf '%s\n%s\n' "$s0" "$s1" | awk -v secs="$elapsed" \
	    -v f0="$f0" -v f1="$f1" -v g0="$g0" -v g1="$g1" '
	{
		for (i = 1; i <= NF; i++) {
			split($i, a, "=")
			v[NR,a[1]] = a[2]
		}
	}
	END {
		ticks = v[2,"tsc"] - v[1,"tsc"]
		if (ticks <= 0 || secs <= 0 || f0 !~ /^[0-9]+$/ || f1 !~ /^[0-9]+$/) exit 1
		printf "fps=%.1f", (f1 - f0) / secs
		n = split("pc2 pc3 pc8 pc10", states)
		for (i = 1; i <= n; i++) {
			k = states[i]
			printf " %s=%.0f", k, 100 * (v[2,k] - v[1,k]) / ticks
		}
		if (g0 == "N/A" || g1 == "N/A") print " rc6=N/A"
		else {
			d = g1 - g0
			if (d < 0) d += 4294967296
			printf " rc6=%.0f%%\n", 100 * d * 1.28e-6 / secs
		}
	}')
}

check_firefox() {
	[ "$(su mag -c "cat $T/ff.pid")" = "$ffpid" ] || return 1
	case $(su mag -c "readlink $T/prof/lock") in
	*+"$ffpid") return 0 ;;
	*) echo 'Check the test profile lock and Firefox log.' >&2; return 1 ;;
	esac
}

start_firefox() {
	su mag -c "sh $T/launch.sh wayland 'file://$T/anim.html${1-}'"
	pid=$(su mag -c "cat $T/ff.pid")
	case $pid in ''|0*|1|*[!0-9]*) echo 'Invalid Firefox PID.' >&2; return 1 ;; esac
	ffpid=$pid
	sleep 25
	check_firefox
}

stop_firefox() {
	check_firefox || return 1
	ffpid=
	su mag -c "sh $T/ffkill.sh"
}

restore() {
	status=$?
	trap - EXIT
	trap '' HUP INT TERM
	if [ -n "$ffpid" ]; then stop_firefox || status=1; fi
	if [ -n "$mpv_dir" ]; then mpvstop || status=1; fi
	if [ -n "$rps_settings" ]; then
		# The stock test may have stopped with the minimum at 1100 MHz.
		sysctl -qw hw.i915rps.min_mhz=100 || status=1
		for setting in $rps_settings; do
			sysctl -qw "$setting" || status=1
		done
	fi
	if [ "$display_changed" = yes ]; then
		restore_display refresh || status=1
	fi
	if [ -n "$epp" ]; then sysctl -qw "machdep.hwp.epp=$epp" || status=1; fi
	if [ "$restart" = yes ] && ! governor status >/dev/null; then
		governor start || status=1
	fi
	rm -f "$R/ff-ab.lock/act" || status=1
	rmdir "$R/ff-ab.lock" || status=1
	exit "$status"
}

prepare() {
	for count in "$@"; do
		case $count in ''|0*|*[!0-9]*) echo 'Use positive integers.' >&2; exit 2 ;; esac
	done
	[ "$(id -u)" = 0 ] || { echo 'Run the installed benchmark as root.' >&2; exit 1; }
	cd /
	if [ "${mpv_test:-no}" = yes ]; then
		su mag -c "test -s $T/vp9-1440p60.webm"
		test -x /usr/pkg/bin/mpv
	else
		su mag -c "sh -c 'cd $T && test -s anim.html && test -w . && test -w prof && test ! -L prof/lock'" || {
			echo 'Check anim.html and the writable, unlocked test profile.' >&2
			exit 1
		}
	fi
	save_display || { echo 'Cannot read the Mahogany display settings.' >&2; exit 1; }
	: >>"$OUT"
	ffpid= mpv_dir= epp= restart=no display_changed=no rps_settings=
	mkdir "$R/ff-ab.lock"
	trap restore EXIT
	trap 'exit 1' HUP INT TERM
	if governor status >/dev/null; then
		restart=yes
		governor stop
	fi
	# Save the EPP after lpschedd has restored the original value.
	epp=$(sysctl -n machdep.hwp.epp)
	sysctl -qw machdep.hwp.epp=240
	display_changed=yes
	panel on
	mh '(mahogany::refresh-stop)' >/dev/null
	rate 60000
	group 6
	sleep 2
}
