# Use the mh, group and panel functions for the current desktop session.
save_display() {
	state=$(mh "(list \
(mahogany::mahogany-group-number (mahogany::state-current-group mahogany::*compositor-state*)) \
(hrt:output-refresh (first (mahogany::idle-outputs))) \
mahogany::*idle-dim-seconds* mahogany::*idle-blank-seconds* \
(if mahogany::*idle-blanked* 1 0) (if mahogany::*refresh-enabled* 1 0))") || return 1
	case $state in
	'('*')') state=${state#\(}; state=${state%\)} ;;
	*) return 1 ;;
	esac
	case $state in *[!0-9NIL\ ]*) return 1 ;; esac
	set -- $state
	[ "$#" -eq 6 ] || return 1
	case $1$2$5$6 in *[!0-9]*) return 1 ;; esac
	for delay in "$3" "$4"; do
		case $delay in NIL) ;; *[!0-9]*) return 1 ;; esac
	done
	old_group=$1 old_rate=$2 old_dim=$3 old_blank=$4 blanked=$5 refresh=$6
}

restore_display() {
	failed=0
	panel on || failed=1
	group "$old_group" || failed=1
	if [ "$1" = refresh ]; then
		rate "$old_rate" || failed=1
		if [ "$refresh" = 1 ]; then mh '(mahogany::refresh-start)' >/dev/null || failed=1; fi
	fi
	mh "(progn (setf mahogany::*idle-dim-seconds* $old_dim \
mahogany::*idle-blank-seconds* $old_blank) (mahogany::idle-schedule) :restored)" >/dev/null || failed=1
	if [ "$blanked" = 1 ]; then panel off || failed=1; fi
	return "$failed"
}
