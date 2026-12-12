#!/bin/sh
# Feed synthetic reports to the clickpad driver and check wscons button events.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cat >"$d/test.c" <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>
#include <sys/types.h>
typedef void *device_t;
struct ihidev { int sc_isize; };
struct hid_location { int size, pos; };
#define hid_get_udata(buf, loc) ((unsigned long)(buf)[(loc)->pos])
#define spltty() 0
#define splx(s) ((void)(s))
#define WSMOUSE_INPUT_DELTA 0
static int imt_debug, imt_motion_div, imt_scroll_div, imt_scroll_invert;
static unsigned buttons[8], n;
#define wsmouse_input(dev, b, x, y, z, w, flags) (buttons[n++] = (b))
C
awk '/^#define IMT_(MAX_CONTACTS|JUMP_LIMIT)/ {print}
     /^struct imt_contact \{/,/^};$/ {print}
     /^struct imt_softc \{/,/^};$/ {print}
     /^imt_(intr|emit)\(/ {print "static void"; emit=1}
     emit {print; if ($0 == "}") emit=0}' kernel/dev/i2c/imt.c >>"$d/test.c"
cat >>"$d/test.c" <<'C'
#define KASSERT assert
#define callout_stop(c) ((void)0)
#define callout_schedule(c, t) ((void)0)
#define aprint_error_dev(...) assert(0)
#ifndef __arraycount
#define __arraycount(a) (sizeof(a) / sizeof((a)[0]))
#endif
enum { WSCONS_EVENT_MOUSE_UP, WSCONS_EVENT_MOUSE_DOWN };
static void check(unsigned ub, unsigned mb)
{
	struct { int type, value; } events[3];
	struct {
		int sc_repeat_button, sc_repeat_delay;
		struct { int wr_buttons, wr_delay_first; } sc_repeat;
	} mouse = { .sc_repeat_button = -1 }, *sc = &mouse;
	unsigned d, nevents = 0, state = ub;
C
awk '/while \(\(d = mb \^ ub\)/,/^\t}$/' kernel/dev/wscons/wsmouse.c >>"$d/test.c"
cat >>"$d/test.c" <<'C'
	for (unsigned i = 0; i < nevents; i++) {
		unsigned bit = 1U << events[i].value;
		assert(events[i].type == !!(mb & bit));
		state ^= bit;
	}
	assert(state == mb);
}
int main(void)
{
	struct imt_softc pad = { .sc_enabled = true, .sc_wsmousedev = &pad,
	    .sc_have_btn = true, .sc_loc_count = {1, 1}, .sc_nslots = 1 };
	pad.sc_contacts[0].valid = true;
	uint8_t reports[][2] = {{1,0}, {1,0}, {0,0}, {1,1}, {0,0}, {1,2}, {1,0}, {0,0}};
	for (unsigned i = 0; i < __arraycount(reports); i++)
		imt_intr(&pad.sc_hdev, reports[i], 2);
	assert(n == 6);
	for (unsigned i = 0; i < n; i++)
		assert(buttons[i] == 1 - i % 2);
	for (unsigned i = 0; i < 8; i++)
		for (unsigned j = 0; j < 8; j++)
			check(i, j);
}
C
"${CC:-cc}" -Wall -Werror -O2 "$d/test.c" -o "$d/test"
"$d/test"
