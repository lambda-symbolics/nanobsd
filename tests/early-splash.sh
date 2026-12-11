#!/bin/sh
# Exercise the early framebuffer checks without a kernel or display.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/splash.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.c" <<'EOF'
#include <assert.h>
#include <stdbool.h>
#include <limits.h>
#include <stddef.h>
struct rasops_info {
	unsigned char *ri_origbits, *ri_hworigbits;
	int ri_depth, ri_rpos, ri_gpos, ri_bpos, ri_rnum, ri_gnum, ri_bnum;
	int ri_width, ri_height, ri_stride;
};
static struct { struct rasops_info scr_ri; } x86_genfb_console_screen;
struct splash_info {
	unsigned char *si_bits, *si_hwbits;
	int si_width, si_height, si_depth, si_stride;
};
#define SPLASH_F_CENTER 1
#define SPLASH_F_FILL 2
#define aprint_normal(...) ((void)0)
static unsigned char shadow, hardware;
static int calls, error;
static int
splash_render(struct splash_info *si, int flags)
{
	assert(si->si_bits == &shadow && si->si_hwbits == &hardware);
	assert(si->si_width == 2160 && si->si_height == 1350);
	assert(si->si_stride == 8640 && si->si_depth == 32);
	assert(flags == (SPLASH_F_CENTER | SPLASH_F_FILL));
	calls++;
	return error;
}
EOF
awk '/^\+bool$/ { copy=1 } copy { print substr($0,2) } /^\+}$/ && copy { exit }' \
    kernel/arch/x86/x86/early_splash.patch >> "$tmp/check.c"
cat >> "$tmp/check.c" <<'EOF'
int
main(void)
{
	struct rasops_info *ri = &x86_genfb_console_screen.scr_ri;
	const struct rasops_info normal = {
		&shadow, &hardware, 32, 16, 8, 0, 8, 8, 8, 2160, 1350, 8640
	};
	assert(!x86_genfb_splash());
	*ri = normal;
	ri->ri_hworigbits = NULL;
	assert(!x86_genfb_splash());
	*ri = normal;
	ri->ri_rpos = 0;
	assert(!x86_genfb_splash());
	*ri = normal;
	ri->ri_stride -= 4;
	assert(!x86_genfb_splash());
	*ri = normal;
	ri->ri_height = INT_MAX;
	assert(!x86_genfb_splash());
	assert(calls == 0);
	*ri = normal;
	error = 1;
	assert(!x86_genfb_splash());
	error = 0;
	assert(x86_genfb_splash());
	assert(calls == 2);
}
EOF
${CC:-cc} -std=c99 -Wall -Wextra -Werror "$tmp/check.c" -o "$tmp/check"
"$tmp/check"
