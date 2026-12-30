#!/bin/sh
PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/pkg/bin:/usr/pkg/sbin:/usr/local/bin; export PATH
t() { s=$(python3.13 -c 'import time; print(time.time())'); "$@" > /tmp/tc.out 2>&1; e=$(python3.13 -c 'import time; print(time.time())'); printf '%6.3f s  %5d lines  %s\n' $(echo "$e - $s" | bc) $(wc -l < /tmp/tc.out) "$*"; }
t wpa_cli -i iwx0 scan_results
t wpa_cli -i iwx0 bss RANGE=ALL MASK=0x202
t wpa_cli -i iwx0 status
t wpa_cli -i iwx0 list_networks
t ifconfig iwx0 list scan
t ifconfig iwx0
