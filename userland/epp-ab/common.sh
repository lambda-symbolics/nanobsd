# Source this file from epp-ab.sh and epp-build.sh.
export PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/pkg/bin:/usr/local/bin LC_ALL=C
OUT=/var/tmp/epp-ab.txt
WPA=/var/tmp/wpa211/wpa_supplicant-2.11/wpa_supplicant

governor() {
	/etc/rc.d/lpschedd "$1"
}

restore() {
	status=$?
	trap - EXIT HUP INT TERM
	if [ -n "$original" ]; then
		sysctl -qw "machdep.hwp.epp=$original" || status=1
	fi
	if [ "$restart" = yes ]; then
		governor start || status=1
	fi
	exit "$status"
}

prepare() {
	case $reps in
	''|0*|*[!0-9]*) echo 'Expected a positive repetition count.' >&2; exit 2 ;;
	esac
	[ -d "$WPA" ] || { echo "Missing directory: $WPA" >&2; exit 1; }
	: >>"$OUT"
	original=
	restart=no
	trap restore EXIT
	trap 'exit 1' HUP INT TERM
	if governor status >/dev/null; then
		governor stop
		restart=yes
	fi
	# On exit lpschedd restores the EPP that was in use before startup.
	original=$(sysctl -n machdep.hwp.epp)
}

temp() {
	envstat -d coretemp0 | awk '/temperature:/ { print $3; exit }'
}

rapl() {
	sysctl -n machdep.cidle.rapl
}

# Sum raw ticks across builds. Convert to joules after the last build.
add_energy() {
	case $1 in raw=*' esu='*) ;; *) exit 1 ;; esac
	case $2 in raw=*' esu='*) ;; *) exit 1 ;; esac
	start=${1#raw=}
	end=${2#raw=}
	unit=${start#* esu=}
	other=${end#* esu=}
	start=${start%% *}
	end=${end%% *}
	unit=${unit%% *}
	other=${other%% *}
	for value in "$start" "$end" "$unit"; do
		case $value in
		''|*[!0-9]*) echo 'Invalid RAPL reading.' >&2; exit 1 ;;
		esac
	done
	if [ "$unit" != "$other" ] || [ "${esu:-$unit}" != "$unit" ]; then
		echo 'RAPL units changed during the test.' >&2
		exit 1
	fi
	esu=$unit
	ticks=$((ticks + ((end - start + 4294967296) % 4294967296)))
}

joules() {
	awk -v ticks="$ticks" -v esu="$esu" 'BEGIN { printf "%.1f", ticks / (2 ^ esu) }'
}
