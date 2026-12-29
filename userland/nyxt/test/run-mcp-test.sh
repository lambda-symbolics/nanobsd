#!/bin/sh
# Start the installed Nyxt under a headless Mahogany and test its MCP server.
# Run as root on the laptop.  Usage: run-mcp-test.sh [PORT]
#
# The first Nyxt is started by the launcher, which starts the MCP server on
# PORT (7451 by default).  The test sends initialize, tools/list and an eval
# of (+ 1 2) with curl.  A second Nyxt with its own profile is then started
# while the first one holds the port.  The second one must start without the
# server, and its log must contain the reason.
export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
port=${1:-7451}
R=/var/tmp/ngtest-mcp
rm -rf $R
mkdir -p $R/run $R/cfg/mahogany $R/home $R/run2 $R/home2
chmod 700 $R/run $R/run2
echo '(in-package #:mahogany)' > $R/cfg/mahogany/init.lisp

(export XDG_RUNTIME_DIR=$R/run XDG_CONFIG_HOME=$R/cfg HOME=$R/home
 export MAHOGANY_SOCKET=$R/run/mahogany.sock
 export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1
 export WLR_LIBINPUT_NO_DEVICES=1
 exec mahogany -l INFO) > $R/mahogany.log 2>&1 &
M=$!
i=0; while [ ! -S $R/run/wayland-0 ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done

# Start the launcher with HOME and XDG_RUNTIME_DIR from $1 and $2.
start_nyxt() {
	(export HOME=$1 XDG_RUNTIME_DIR=$2 XDG_CONFIG_HOME=$1/.config
	 export WAYLAND_DISPLAY=$R/run/wayland-0 XDG_SESSION_TYPE=wayland
	 export NYXT_MCP_PORT=$port
	 exec /usr/local/bin/nyxt) > $3 2>&1 &
}

# Wait up to 120 s until the file $1 contains the text $2.
wait_for() {
	i=0
	while ! grep -q "$2" "$1" 2>/dev/null && [ $i -lt 240 ]; do
		sleep 0.5; i=$((i+1))
	done
	grep -q "$2" "$1" 2>/dev/null
}

rpc() {
	curl -s -m 20 -H 'Content-Type: application/json' -d "$1" \
	    http://127.0.0.1:$port/mcp
	echo
}

start_nyxt $R/home $R/run $R/nyxt1.log
N1=$!
if wait_for $R/nyxt1.log 'MCP listening'; then
	echo "TEST: first Nyxt: $(grep -m1 'MCP listening at' $R/nyxt1.log)"
else
	echo "TEST: FAIL: the first Nyxt did not start the MCP server"
fi
echo "TEST: initialize: $(rpc '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"run-mcp-test","version":"1"}}}' | cut -c1-160)"
echo "TEST: tools: $(rpc '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' | tr ',' '\n' | grep -c '"name"')"
echo "TEST: eval (+ 1 2): $(rpc '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"eval","arguments":{"form":"(+ 1 2)"}}}' | cut -c1-200)"

start_nyxt $R/home2 $R/run2 $R/nyxt2.log
N2=$!
if wait_for $R/nyxt2.log 'MCP server did not start'; then
	echo "TEST: second Nyxt: $(grep -m1 'MCP server did not start' $R/nyxt2.log | cut -c1-160)"
else
	echo "TEST: FAIL: the second Nyxt logged no MCP failure"
fi
sleep 10
if kill -0 $N2 2>/dev/null; then
	echo "TEST: the second Nyxt still runs 10 s after the failure"
else
	echo "TEST: FAIL: the second Nyxt exited"
fi

rpc '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"eval","arguments":{"form":"(nyxt:quit)"}}}' > /dev/null
kill $N2 2>/dev/null
sleep 3
kill $N1 2>/dev/null
pkill -f "$R/home" 2>/dev/null
sleep 1
kill $M 2>/dev/null
wait 2>/dev/null
echo "TEST: left over: $(pgrep -f "$R" | wc -l | tr -d ' ') processes"
