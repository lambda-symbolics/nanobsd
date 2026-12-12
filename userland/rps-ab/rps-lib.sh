# Source this file and ff-ab.sh from rps-ab.sh and rps-ff.sh.
prepare_rps() {
	mpv_test=no
	if [ "$1" = mpv ]; then mpv_test=yes; fi
	prepare "$2" "$3"
	saved=
	for key in max_mhz min_mhz boost_mhz unpark_start park_down timer; do
		value=$(sysctl -n "hw.i915rps.$key")
		saved="$saved hw.i915rps.$key=$value"
	done
	rps_settings=$saved
}

rapl() { sysctl -n machdep.cidle.rapl; }
watts() {
	printf '%s\n%s\n' "$1" "$2" | awk -v elapsed="$3" '
	function delta(k,    d) {
		d = v[2,k] - v[1,k]
		return d < 0 ? d + 4294967296 : d
	}
	{
		for (i = 1; i <= NF; i++) {
			split($i, a, "=")
			v[NR,a[1]] = a[2]
		}
		if (v[NR,"raw"] !~ /^[0-9]+$/ || v[NR,"pp1"] !~ /^[0-9]+$/ ||
		    v[NR,"esu"] !~ /^[0-9]+$/) bad = 1
	}
	END {
		if (bad || NR != 2 || elapsed <= 0 || v[1,"esu"] != v[2,"esu"]) exit 1
		units = elapsed * (2 ^ v[1,"esu"])
		printf "pkg=%.2fW gpu=%.2fW", delta("raw") / units, delta("pp1") / units
	}'
}

policy() {
	sysctl -qw hw.i915rps.unpark_start=0 hw.i915rps.max_mhz=1100 hw.i915rps.boost_mhz=1100 hw.i915rps.park_down=0
	case $1 in
	stock)	# Start at 1100 MHz before releasing the minimum.
		sysctl -qw hw.i915rps.timer=0 hw.i915rps.min_mhz=1100 hw.i915rps.min_mhz=100 ;;
	rpe)	sysctl -qw hw.i915rps.timer=0 hw.i915rps.unpark_start=1 ;;
	timer)	sysctl -qw hw.i915rps.timer=1 hw.i915rps.park_down=1 ;;
	timer-nopd) sysctl -qw hw.i915rps.timer=1 hw.i915rps.park_down=0 ;;
	cap*)	sysctl -qw hw.i915rps.timer=1 hw.i915rps.park_down=1 hw.i915rps.max_mhz=${1#cap} ;;
	esac
}

meas() {
	case $1 in mpv-*) d0=$(drops_read) ;; esac
	sample_start
	st0=$(sysctl -n hw.i915rps.stats)
	e0=$(rapl)
	left=$secs
	while [ "$left" -gt 0 ]; do
		sysctl -n hw.i915rps.act_mhz
		step=2
		if [ "$left" -lt 2 ]; then step=1; fi
		sleep "$step"
		left=$((left - step))
	done >"$R/ff-ab.lock/act"
	e1=$(rapl)
	st1=$(sysctl -n hw.i915rps.stats)
	sample_end
	drops=N/A
	case $1 in mpv-*) d1=$(drops_read); drops=$((d1 - d0)) ;; esac
	w=$(watts "$e0" "$e1" "$elapsed")
	act=$(awk '
	    $1 > 0 {n++; sum += $1; if ($1 > peak) peak = $1}
	    END {
		if (n) printf "act=%.0fMHz(n=%d max=%d)", sum/n, n, peak
		else print "act=parked"
	    }' "$R/ff-ab.lock/act")
	ev=$(printf '%s\n%s\n' "$st0" "$st1" | awk '
	{
		for (i = 1; i <= NF; i++) {
			split($i, a, "=")
			v[NR,a[1]] = a[2]
		}
	}
	END {
		n = split("irq up down timeout boost park tick", names)
		for (i = 1; i <= n; i++) {
			k = names[i]
			printf " %s=%d", k, v[2,k] - v[1,k]
		}
	}')
	cur=$(sysctl -n hw.i915rps.cur_mhz)
	echo "  $(date +%T) [$1] ${elapsed}s $w $display_stats $act$ev drops=$drops cur=$cur" | tee -a "$OUT"
}

mpv_command() {
	printf '{"command": [%s]}\n' "$1" | su mag -c "nc -U -w 2 $mpv_dir/sock"
}

drops_read() {
	reply=$(mpv_command '"get_property", "frame-drop-count"')
	printf '%s\n' "$reply" | awk -F '"data":[[:space:]]*' '
	    /"success"/ && $2 ~ /^[0-9]+[,}]/ {print $2 + 0; ok = 1; exit}
	    END {if (!ok) exit 1}'
}

mpvstart() {
	dir=$(su mag -c 'mktemp -d /var/tmp/mpv.XXXXXXXX')
	case $dir in /var/tmp/mpv.????????) ;; *) return 1 ;; esac
	case ${dir#/var/tmp/mpv.} in *[!A-Za-z0-9]*) return 1 ;; esac
	su mag -c "sh $R/mpvrun.sh $1 $dir" </dev/null >>"$OUT" 2>&1 &
	player=$!
	mpv_dir=$dir
	sleep 8
	drops_read >/dev/null
}

mpvstop() {
	# Other mpv processes may belong to the desktop session.
	mpv_command '"quit"' >/dev/null || :
	for delay in 1 2 3 4 5; do
		if ! kill -0 "$player" 2>/dev/null; then
			wait "$player" || :
			su mag -c "rm -f $mpv_dir/sock" || return 1
			su mag -c "rmdir $mpv_dir" || return 1
			mpv_dir=
			return 0
		fi
		sleep 1
	done
	echo "Could not stop the test player at $mpv_dir/sock." >&2
	return 1
}
