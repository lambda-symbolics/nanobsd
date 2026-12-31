/*
 * The LispBSD boot menu.
 *
 * The pixel lambda of the kernel splash and of the rc boot screen (nanobsd
 * userland/bootsplash) is drawn on the graphics output.  The entries of
 * boot.cfg are shown under the lambda, three at a time, with a countdown
 * line under them.  The layout and the colors are those of bootsplash.c.
 *
 * All drawing is done with rectangle fills of the graphics output protocol.
 * These fills work for every pixel format.  The keys are read with
 * ReadKeyStroke, because getchar() of eficons.c does not return the arrow
 * keys.
 */

#include "efiboot.h"

#include <sys/bootblock.h>
#include <lib/libsa/bootcfg.h>

#include "lispbsd_font.h"
#include "lispbsd_logo.h"

#define MENU_LINES	3	/* the number of entries shown at a time */

extern struct x86_boot_params boot_params;

/* The six greens of lfetch, top to bottom (xterm 157 121 85 84 78 72). */
static const uint8_t shades[6][3] = {
	{175, 255, 175}, {135, 255, 175}, {95, 255, 175},
	{95, 255, 135},  {95, 215, 135},  {95, 175, 135},
};
static const uint8_t black[3] = { 0, 0, 0 };

static EFI_GRAPHICS_OUTPUT_PROTOCOL *gop;
static u_int scr_w, scr_h;	/* the size of the screen in pixels */
static u_int dot;		/* the size of a dot of the lambda */
static u_int tdot;		/* the size of a dot of the text */
static u_int line_h;		/* the height of a line of text */
static u_int menu_x, menu_y;	/* the top left corner of the menu */
static u_int menu_cols;		/* the width of the menu in characters */
static int menu_lines;		/* the number of entries shown */
static int nentries;		/* the number of entries */
static int def;			/* the default entry */
static int sel;			/* the selected entry */
static int top;			/* the first entry shown */

/* The output of the loader while an entry boots.  It is printed if the entry does not boot. */
static char captured[4096];
static size_t ncaptured;
static int capturing;

/* Fill the rectangle of W by H pixels at X, Y with RGB.  The rectangle is clipped to the screen. */
static void
fill(u_int x, u_int y, u_int w, u_int h, const uint8_t *rgb)
{
	EFI_GRAPHICS_OUTPUT_BLT_PIXEL px;

	if (x >= scr_w || y >= scr_h)
		return;
	if (w > scr_w - x)
		w = scr_w - x;
	if (h > scr_h - y)
		h = scr_h - y;
	if (w == 0 || h == 0)
		return;
	px.Blue = rgb[2];
	px.Green = rgb[1];
	px.Red = rgb[0];
	px.Reserved = 0;
	uefi_call_wrapper(gop->Blt, 10, gop, &px, EfiBltVideoFill, 0, 0,
	    x, y, w, h, 0);
}

/* Draw at most N characters of S at X, Y in RGB, with dots of TDOT pixels. */
static void
text(u_int x, u_int y, const char *s, u_int n, const uint8_t *rgb)
{
	u_int row, col, run;
	unsigned short bits;
	unsigned char c;

	for (; n > 0 && *s != '\0'; s++, n--, x += FONT_W * tdot) {
		c = (unsigned char)*s;
		if (c < 32 || c > 126)
			c = '?';
		for (row = 0; row < FONT_H; row++) {
			bits = font_bits[c - 32][row];
			col = 0;
			while (col < FONT_W) {
				if ((bits & (1u << col)) == 0) {
					col++;
					continue;
				}
				for (run = 1; col + run < FONT_W &&
				    (bits & (1u << (col + run))) != 0; run++)
					continue;
				fill(x + col * tdot, y + row * tdot,
				    run * tdot, tdot, rgb);
				col += run;
			}
		}
	}
}

/* Draw the lambda in the middle of the screen. */
static void
draw_lambda(void)
{
	u_int x0, y0, x, y, run, band;

	x0 = scr_w > LOGO_W * dot ? (scr_w - LOGO_W * dot) / 2 : 0;
	y0 = scr_h > LOGO_H * dot ? (scr_h - LOGO_H * dot) / 2 : 0;
	for (y = 0; y < LOGO_H; y++) {
		band = y * 6 / LOGO_H;
		x = 0;
		while (x < LOGO_W) {
			if (!logo_bits[y][x]) {
				x++;
				continue;
			}
			for (run = 1; x + run < LOGO_W && logo_bits[y][x + run];
			    run++)
				continue;
			fill(x0 + x * dot, y0 + y * dot, run * dot, dot,
			    shades[band]);
			x += run;
		}
	}
}

/* Draw a triangle of 5 by 3 text dots with the middle at CX and the top at Y.  It points up if UP. */
static void
draw_triangle(u_int cx, u_int y, int up, const uint8_t *rgb)
{
	u_int row, half;

	for (row = 0; row < 3; row++) {
		half = up ? row : 2 - row;
		fill(cx - half * tdot - tdot / 2, y + row * tdot,
		    (2 * half + 1) * tdot, tdot, rgb);
	}
}

/* Write the menu line of entry I into BUF of LEN bytes: the number, two spaces and the title. */
static void
entry_line(int i, char *buf, size_t len)
{
	if (nentries >= 10 && i + 1 < 10 && len > 1) {
		*buf++ = ' ';
		len--;
	}
	snprintf(buf, len, "%d  %s", i + 1, bootcfg_info.desc[i]);
}

/* Compute the sizes and the positions of the lambda and the menu for the screen. */
static void
layout(void)
{
	char buf[128];
	u_int len, maxcols;
	int i;

	dot = scr_h / 3 / LOGO_H;
	if (dot < 1)
		dot = 1;
	tdot = dot / 3;
	if (tdot < 1)
		tdot = 1;
	line_h = FONT_H * tdot;
	menu_lines = nentries < MENU_LINES ? nentries : MENU_LINES;

	/* One column of space on the left, two columns on the right and the column of the triangles. */
	menu_cols = 0;
	for (i = 0; i < nentries; i++) {
		entry_line(i, buf, sizeof(buf));
		len = strlen(buf);
		if (len > menu_cols)
			menu_cols = len;
	}
	menu_cols += 4;
	maxcols = scr_w / (FONT_W * tdot);
	if (menu_cols > maxcols)
		menu_cols = maxcols;
	menu_x = (scr_w - menu_cols * FONT_W * tdot) / 2;
	menu_y = (scr_h + LOGO_H * dot) / 2 + line_h;
}

/* Draw the entries from TOP on, with a bar under the selected entry. */
static void
draw_menu(void)
{
	char buf[128];
	u_int cw, w, y, cx;
	const uint8_t *fg, *mark;
	int i, e;

	cw = FONT_W * tdot;
	w = menu_cols * cw;
	cx = menu_x + (menu_cols - 1) * cw + cw / 2;
	fill(menu_x, menu_y, w, menu_lines * line_h, black);
	for (i = 0; i < menu_lines; i++) {
		e = top + i;
		y = menu_y + i * line_h;
		if (e == sel) {
			fill(menu_x, y, w, line_h, shades[4]);
			fg = black;
			mark = black;
		} else {
			fg = shades[4];
			mark = shades[5];
		}
		entry_line(e, buf, sizeof(buf));
		text(menu_x + cw, y, buf, menu_cols - 4, fg);
		if (i == 0 && top > 0)
			draw_triangle(cx, y + 4 * tdot, 1, mark);
		if (i == menu_lines - 1 && top + menu_lines < nentries)
			draw_triangle(cx, y + 4 * tdot, 0, mark);
	}
}

/* Draw the countdown line for SECONDS.  A negative SECONDS only erases the line. */
static void
draw_countdown(int seconds)
{
	char buf[128];
	u_int y, len, maxcols;

	y = menu_y + (menu_lines + 1) * line_h;
	fill(0, y, scr_w, line_h, black);
	if (seconds < 0)
		return;
	snprintf(buf, sizeof(buf), "%s boots in %d second%s.",
	    bootcfg_info.desc[def], seconds, seconds == 1 ? "" : "s");
	len = strlen(buf);
	maxcols = scr_w / (FONT_W * tdot);
	if (len > maxcols)
		len = maxcols;
	text((scr_w - len * FONT_W * tdot) / 2, y, buf, len, shades[5]);
}

/* Draw the whole screen.  The menu is left out if SECONDS is 0. */
static void
draw_screen(int seconds)
{
	fill(0, 0, scr_w, scr_h, black);
	draw_lambda();
	if (seconds != 0) {
		draw_menu();
		draw_countdown(seconds);
	}
}

/* Set the screen mode of the "gop" command of the default entry, if the entry has one. */
static void
set_mode(void)
{
	const char *c;
	char arg[32];
	size_t n;

	c = bootcfg_info.command[def];
	while (*c != '\0') {
		while (*c == ' ' || *c == ';')
			c++;
		if (strncmp(c, "gop ", 4) == 0) {
			c += 4;
			while (*c == ' ')
				c++;
			for (n = 0; n < sizeof(arg) - 1 && c[n] != '\0' &&
			    c[n] != ';' && c[n] != ' '; n++)
				arg[n] = c[n];
			arg[n] = '\0';
			if (n > 0)
				command_gop(arg);
			return;
		}
		while (*c != '\0' && *c != ';')
			c++;
	}
}

/* Read a waiting key into KEY.  Returns 1 if a key was waiting. */
static int
read_key(EFI_INPUT_KEY *key)
{
	EFI_STATUS status;

	status = uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn,
	    key);
	return !EFI_ERROR(status);
}

/*
 * Wait for a key until the second of the clock changes.  Returns 1 and the
 * key in KEY if a key came.  The clock is read because the timers of some
 * firmware run too fast.  Without a clock, ten waits of 0.1 s are a second.
 */
static int
wait_second(EFI_INPUT_KEY *key)
{
	EFI_TIME t1, t2;
	EFI_STATUS s1, s2;
	int waits;

	s1 = uefi_call_wrapper(RT->GetTime, 2, &t1, NULL);
	for (waits = 1;; waits++) {
		if (read_key(key))
			return 1;
		WaitForSingleEvent(ST->ConIn->WaitForKey, 1000000);
		if (read_key(key))
			return 1;
		s2 = uefi_call_wrapper(RT->GetTime, 2, &t2, NULL);
		if (EFI_ERROR(s1) || EFI_ERROR(s2)) {
			if (waits >= 10)
				return 0;
			continue;
		}
		if (t1.Second != t2.Second || t1.Minute != t2.Minute ||
		    t1.Hour != t2.Hour || t1.Day != t2.Day)
			return 0;
	}
}

/* Run the commands of entry CHOICE, which are separated by semicolons. */
static void
run_commands(int choice)
{
	char input[80];
	const char *c;
	size_t n;

	c = bootcfg_info.command[choice];
	while (*c != '\0') {
		while (*c == ' ' || *c == ';')
			c++;
		for (n = 0; *c != '\0' && *c != ';'; c++)
			if (n < sizeof(input) - 1)
				input[n++] = *c;
		while (n > 0 && input[n - 1] == ' ')
			n--;
		input[n] = '\0';
		if (n > 0)
			docommand(input);
	}
}

/*
 * Keep the character C in the captured output if the output is being
 * captured.  Returns 1 if C was kept and 0 if C must be printed.
 */
int
lispbsd_capture(int c)
{
	if (!capturing)
		return 0;
	if (ncaptured < sizeof(captured) - 1)
		captured[ncaptured++] = c;
	return 1;
}

/* Stop capturing.  If the output was being captured, clear the screen and print the captured output. */
void
lispbsd_uncapture(void)
{
	if (!capturing)
		return;
	capturing = 0;
	captured[ncaptured] = '\0';
	clear_pc_screen();
	printf("%s", captured);
}

/* Start the boot prompt of NetBSD.  Does not return. */
static void
start_prompt(void)
{
	uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, TRUE);
	printf("type \"?\" or \"help\" for help.\n");
	bootmenu();
}

/*
 * Boot entry CHOICE.  The output of the loader is captured while the entry
 * boots, so that only the lambda is on the screen.  If the entry does not
 * boot, the screen is cleared, the captured output is printed and the boot
 * prompt is started.  Returns only if the entry is the boot prompt and the
 * password is wrong.
 */
static void
start_entry(int choice)
{
	if (strcmp(bootcfg_info.command[choice], "prompt") == 0) {
		clear_pc_screen();
		if ((boot_params.bp_flags & X86_BP_FLAGS_PASSWORD) != 0 &&
		    !check_password((char *)boot_params.bp_password))
			return;
		start_prompt();
	}
	/* Erase the menu and the countdown.  The lambda is kept. */
	fill(0, menu_y, scr_w, scr_h - menu_y, black);
	ncaptured = 0;
	capturing = 1;
	run_commands(choice);
	lispbsd_uncapture();
	start_prompt();
}

/*
 * Draw the lambda and the boot menu of boot.cfg on the graphics output and
 * run the menu.  Returns only if boot.cfg has no menu entries or the
 * firmware has no graphics output.
 */
void
lispbsd_bootmenu(void)
{
	EFI_STATUS status;
	EFI_INPUT_KEY key;
	int seconds;

	nentries = bootcfg_info.nummenu;
	if (nentries <= 0)
		return;
	status = LibLocateProtocol(&GraphicsOutputProtocol, (void **)&gop);
	if (EFI_ERROR(status) || gop == NULL)
		return;
	def = bootcfg_info.def;
	if (def < 0 || def >= nentries)
		def = 0;
	set_mode();
	scr_w = gop->Mode->Info->HorizontalResolution;
	scr_h = gop->Mode->Info->VerticalResolution;
	layout();
	sel = def;
	top = sel < menu_lines ? 0 : sel - menu_lines + 1;
	seconds = bootcfg_info.timeout;

	uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, FALSE);
	draw_screen(seconds);
	for (;;) {
		if (seconds == 0) {
			start_entry(def);
			seconds = -1;
			draw_screen(seconds);
			continue;
		}
		if (seconds > 0) {
			if (!wait_second(&key)) {
				seconds--;
				if (seconds > 0)
					draw_countdown(seconds);
				continue;
			}
			/* Any key stops the countdown. */
			seconds = -1;
			draw_countdown(seconds);
		} else {
			WaitForSingleEvent(ST->ConIn->WaitForKey, 0);
			if (!read_key(&key))
				continue;
		}

		if (key.ScanCode == SCAN_UP && sel > 0)
			sel--;
		else if (key.ScanCode == SCAN_DOWN && sel < nentries - 1)
			sel++;
		else if (key.UnicodeChar >= '1' && key.UnicodeChar <= '9' &&
		    key.UnicodeChar - '1' < nentries)
			sel = key.UnicodeChar - '1';
		else if (key.UnicodeChar == '\r' || key.UnicodeChar == '\n') {
			start_entry(sel);
			draw_screen(seconds);
			continue;
		}
		if (sel < top)
			top = sel;
		if (sel >= top + menu_lines)
			top = sel - menu_lines + 1;
		draw_menu();
	}
}
