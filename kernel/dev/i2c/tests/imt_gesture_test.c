/*
 * A userland test of the imt(4) gesture engine.
 *
 * Build and run it with the Makefile in this directory, or by hand:
 *
 *	cc -Wall -Wextra -Werror -I.. -o imt_gesture_test \
 *	    imt_gesture_test.c ../imt_gesture.c -lm && ./imt_gesture_test
 *
 * Every step feeds the engine one frame, one button change or one timeout
 * and compares the actions with an expected log.  The log contains one word
 * per action:
 *
 *	M<dx>,<dy>	pointer motion
 *	B<mask>		button state in hex (1 left, 2 middle, 4 right)
 *	S<dx>,<dy>	scroll motion
 *	X		scroll stop
 *	PB<sx>,<sy>	pinch begin with the span
 *	P<dx>,<dy>/<sx>,<sy>	pinch motion and span
 *	PE		pinch end
 *	T<ms>		timer request
 *	C		timer cancel
 */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "imt_gesture.h"

static struct imtg_config cfg;
static struct imtg_state g;
static unsigned int last_key;
static int failures, checks;

/* Fill CFG with the defaults that the driver uses for a 30 units/mm pad. */
static void
default_config(void)
{

	memset(&cfg, 0, sizeof(cfg));
	cfg.tap = 1;
	cfg.drag = 1;
	cfg.tap_ms = 180;
	cfg.tap_move = 60;
	cfg.palm = 1;
	cfg.thumb = 1;
	cfg.thumb_y = 1700;
	cfg.thumb_move = 150;
	cfg.dwt = 1;
	cfg.dwt_ms = 300;
	cfg.clickfinger = 1;
	cfg.jump_limit = 400;
	cfg.scroll_lock = 1;
	cfg.pinch = 1;
	cfg.upmm = 30;
}

/* Start a test with a fresh engine and no recent key press. */
static void
reset(void)
{

	default_config();
	imtg_init(&g);
	last_key = 0;
}

/* Format the actions of OUT as a log in BUF. */
static const char *
format(const struct imtg_out *out)
{
	static char buf[512];
	const struct imtg_action *a;
	size_t len = 0;
	int i;

	buf[0] = '\0';
	for (i = 0; i < out->n; i++) {
		a = &out->act[i];
		if (len > 0)
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, " ");
		switch (a->type) {
		case IMTG_ACT_MOTION:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "M%d,%d", a->dx, a->dy);
			break;
		case IMTG_ACT_BUTTONS:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "B%x", a->buttons);
			break;
		case IMTG_ACT_SCROLL:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "S%d,%d", a->dx, a->dy);
			break;
		case IMTG_ACT_SCROLL_STOP:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "X");
			break;
		case IMTG_ACT_PINCH_BEGIN:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "PB%d,%d", a->sx, a->sy);
			break;
		case IMTG_ACT_PINCH:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "P%d,%d/%d,%d", a->dx, a->dy, a->sx, a->sy);
			break;
		case IMTG_ACT_PINCH_END:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "PE");
			break;
		case IMTG_ACT_TIMER:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "T%d", a->ms);
			break;
		case IMTG_ACT_TIMER_CANCEL:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "C");
			break;
		default:
			len += (size_t)snprintf(buf + len, sizeof(buf) - len,
			    "?%d", a->type);
			break;
		}
	}
	if (out->dropped)
		snprintf(buf + len, sizeof(buf) - len, " DROPPED%d",
		    out->dropped);
	return buf;
}

static void
expect(const char *what, const char *got, const char *want)
{

	checks++;
	if (strcmp(got, want) == 0)
		return;
	failures++;
	printf("FAIL %s: got \"%s\", want \"%s\"\n", what, got, want);
}

/*
 * Feed a frame at time NOW with the physical button state BUTTON.  The
 * variable arguments are N contacts, each given as id, confidence, x and y.
 * Contacts that are missing from the frame have lifted.
 */
static const char *
frame(unsigned int now, int button, int n, ...)
{
	struct imtg_contact c[IMTG_MAX_TOUCHES];
	struct imtg_out out;
	va_list ap;
	int i;

	va_start(ap, n);
	for (i = 0; i < n; i++) {
		c[i].id = va_arg(ap, int);
		c[i].confidence = va_arg(ap, int);
		c[i].x = va_arg(ap, int);
		c[i].y = va_arg(ap, int);
		c[i].tip = 1;
	}
	va_end(ap);
	imtg_frame(&g, &cfg, c, n, button, now, last_key, &out);
	return format(&out);
}

/* Feed a frame at time NOW that reports the lift of contact ID. */
static const char *
lift(unsigned int now, int id)
{
	struct imtg_contact c;
	struct imtg_out out;

	c.id = id;
	c.tip = 0;
	c.confidence = 1;
	c.x = c.y = 0;
	imtg_frame(&g, &cfg, &c, 1, 0, now, last_key, &out);
	return format(&out);
}

static const char *
timeout(unsigned int now)
{
	struct imtg_out out;

	imtg_timeout(&g, &cfg, now, &out);
	return format(&out);
}

static const char *
button(int b)
{
	struct imtg_out out;

	imtg_button(&g, &cfg, b, &out);
	return format(&out);
}

/* Test that one moving finger moves the pointer and does not tap. */
static void
test_one_finger_move(void)
{

	reset();
	expect("move land", frame(1000, 0, 1, 0, 1, 1000, 1000), "");
	expect("move 1", frame(1010, 0, 1, 0, 1, 1010, 1005), "M10,5");
	expect("move 2", frame(1020, 0, 1, 0, 1, 1030, 1015), "M20,10");
	expect("move 3", frame(1030, 0, 1, 0, 1, 1100, 1015), "M70,0");
	expect("move jump", frame(1040, 0, 1, 0, 1, 1600, 1015), "");
	expect("move lift", lift(1050, 0), "");
	expect("move no timer", timeout(1300), "");
}

/* Test that a single tap clicks after the timeout. */
static void
test_single_tap(void)
{

	reset();
	expect("tap land", frame(2000, 0, 1, 1, 1, 1000, 1000), "");
	expect("tap jitter", frame(2010, 0, 1, 1, 1, 1002, 1001), "M2,1");
	expect("tap lift", lift(2080, 1), "T180");
	expect("tap early timeout", timeout(2200), "T60");
	expect("tap timeout", timeout(2255), "B1 B0");
	expect("tap no second click", timeout(2500), "");
}

/* Test that a single tap clicks at once if tap and drag is off. */
static void
test_single_tap_no_drag(void)
{

	reset();
	cfg.drag = 0;
	expect("nodrag land", frame(2600, 0, 1, 1, 1, 1000, 1000), "");
	expect("nodrag lift", lift(2650, 1), "B1 B0");
}

/* Test that two quick taps give two clicks at the second lift. */
static void
test_double_tap(void)
{

	reset();
	expect("dbl land 1", frame(3000, 0, 1, 0, 1, 1000, 1000), "");
	expect("dbl lift 1", lift(3060, 0), "T180");
	expect("dbl land 2", frame(3150, 0, 1, 2, 1, 1005, 1000), "B1 T180");
	expect("dbl lift 2", lift(3210, 2), "C B0 B1 B0");
	expect("dbl no timeout", timeout(3400), "");
}

/* Test that a moving touch after a tap drags with the left button. */
static void
test_tap_and_drag(void)
{

	reset();
	expect("drag tap", frame(4000, 0, 1, 0, 1, 1000, 1000), "");
	expect("drag tap lift", lift(4060, 0), "T180");
	expect("drag land", frame(4150, 0, 1, 3, 1, 1000, 1000), "B1 T180");
	expect("drag move 1", frame(4160, 0, 1, 3, 1, 1100, 1000), "C M100,0");
	expect("drag move 2", frame(4170, 0, 1, 3, 1, 1200, 1050), "M100,50");
	expect("drag lift", lift(4500, 3), "B0");

	/* A touch held past the timeout also drags. */
	expect("hold tap", frame(5000, 0, 1, 0, 1, 1000, 1000), "");
	expect("hold tap lift", lift(5060, 0), "T180");
	expect("hold land", frame(5150, 0, 1, 0, 1, 1000, 1000), "B1 T180");
	expect("hold timeout", timeout(5330), "");
	expect("hold still", frame(5400, 0, 1, 0, 1, 1001, 1000), "M1,0");
	expect("hold lift", lift(5600, 0), "B0");
}

/* Test that two- and three-finger taps click right and middle. */
static void
test_multi_finger_taps(void)
{

	reset();
	expect("2fg land", frame(6000, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300, 1000),
	    "");
	expect("2fg lift", frame(6080, 0, 0), "B4 B0");

	expect("3fg land", frame(7000, 0, 3, 0, 1, 1000, 1000, 1, 1, 1300, 1000,
	    2, 1, 1600, 1000), "");
	expect("3fg lift", frame(7090, 0, 0), "B2 B0");

	/* Fingers that land and lift one after another. */
	expect("stag 1", frame(7500, 0, 1, 0, 1, 1000, 1000), "");
	expect("stag 2", frame(7530, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300, 1000),
	    "");
	expect("stag 3", frame(7600, 0, 1, 1, 1, 1300, 1000), "");
	expect("stag 4", frame(7620, 0, 0), "B4 B0");
}

/*
 * Test that two fingers scroll after both moved 1.5 mm in the same
 * direction, and that the scroll ends with a stop.  The travel up to the
 * decision is not sent.
 */
static void
test_two_finger_scroll(void)
{

	reset();
	expect("scroll land", frame(8000, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "");
	expect("scroll 1", frame(8010, 0, 2, 0, 1, 1000, 1020, 1, 1, 1300,
	    1020), "");
	expect("scroll start", frame(8020, 0, 2, 0, 1, 1000, 1040, 1, 1, 1300,
	    1040), "");
	expect("scroll 3", frame(8030, 0, 2, 0, 1, 1010, 1080, 1, 1, 1310,
	    1080), "");
	/* The vertical travel locks out the horizontal part. */
	expect("scroll 4", frame(8040, 0, 2, 0, 1, 1020, 1120, 1, 1, 1320,
	    1120), "S0,40");
	expect("scroll lift", frame(8100, 0, 0), "X");

	/* A change of the finger count ends the scroll too. */
	expect("scroll2 land", frame(8200, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "");
	expect("scroll2 start", frame(8205, 0, 2, 0, 1, 1000, 1040, 1, 1, 1300,
	    1040), "");
	expect("scroll2 1", frame(8210, 0, 2, 0, 1, 1000, 1100, 1, 1, 1300,
	    1100), "");
	expect("scroll2 2", frame(8215, 0, 2, 0, 1, 1000, 1160, 1, 1, 1300,
	    1160), "S0,60");
	expect("scroll2 one up", frame(8220, 0, 1, 0, 1, 1000, 1160), "X");
	expect("scroll2 rest", frame(8225, 0, 1, 0, 1, 1000, 1160), "");
	expect("scroll2 move", frame(8230, 0, 1, 0, 1, 1000, 1170), "M0,10");
	expect("scroll2 lift", frame(8240, 0, 0), "");

	/* A finger that turns into a palm ends the scroll. */
	expect("scroll3 land", frame(8250, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "");
	expect("scroll3 start", frame(8255, 0, 2, 0, 1, 1000, 1040, 1, 1, 1300,
	    1040), "");
	expect("scroll3 1", frame(8260, 0, 2, 0, 1, 1000, 1100, 1, 1, 1300,
	    1100), "");
	expect("scroll3 2", frame(8265, 0, 2, 0, 1, 1000, 1150, 1, 1, 1300,
	    1150), "S0,50");
	expect("scroll3 palm", frame(8270, 0, 2, 0, 1, 1000, 1160, 1, 0, 1300,
	    1160), "X");
	expect("scroll3 move", frame(8280, 0, 2, 0, 1, 1000, 1170, 1, 1, 1300,
	    1170), "M0,10");
	expect("scroll3 lift", frame(8290, 0, 0), "");

	/* A two-finger tap without motion sends no stop. */
	expect("nostop land", frame(8300, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "");
	expect("nostop lift", frame(8350, 0, 0), "B4 B0");
}

/*
 * Feed a frame at time NOW with two fingers 300 units apart.  The left
 * finger is at X, Y.
 */
static const char *
pair(unsigned int now, int x, int y)
{

	return frame(now, 0, 2, 0, 1, x, y, 1, 1, x + 300, y);
}

/* Test that a travel shorter than 1 mm does not decide a gesture. */
static void
test_scroll_start(void)
{

	reset();
	cfg.tap = 0;
	expect("jitter land", pair(30000, 1000, 1000), "");
	expect("jitter 1", pair(30010, 1010, 1000), "");
	expect("jitter 2", pair(30020, 1000, 1010), "");
	expect("jitter 3", pair(30030, 1010, 1020), "");
	expect("jitter 4", pair(30040, 1000, 1000), "");
	expect("jitter lift", frame(30100, 0, 0), "");
}

/*
 * Test that a vertical scroll that drifts sideways scrolls only
 * vertically, including a sideways jerk after the vertical axis unlocks.
 */
static void
test_scroll_vertical_drift(void)
{
	char what[32];
	int i, x, y;

	reset();
	cfg.tap = 0;
	expect("drift land", pair(31000, 1000, 1000), "");
	expect("drift 1", pair(31010, 1005, 1020), "");
	expect("drift start", pair(31020, 1010, 1040), "");
	x = 1010;
	y = 1040;
	for (i = 0; i < 12; i++) {
		x += 8;
		y += 20;
		snprintf(what, sizeof(what), "drift %d", i);
		/* The first of these frames decides the scroll. */
		expect(what, pair(31030 + 10 * (unsigned int)i, x, y),
		    i == 0 ? "" : "S0,20");
	}
	expect("drift jerk", pair(31150, x + 30, y + 5), "S0,5");
	expect("drift lift", frame(31200, 0, 0), "X");
}

/* Test that a horizontal swipe scrolls only horizontally. */
static void
test_scroll_horizontal(void)
{

	reset();
	cfg.tap = 0;
	expect("hswipe land", pair(32000, 1000, 1000), "");
	expect("hswipe 1", pair(32010, 1020, 1003), "");
	expect("hswipe start", pair(32020, 1040, 1006), "");
	expect("hswipe 2", pair(32030, 1060, 1010), "");
	expect("hswipe 3", pair(32040, 1080, 1014), "S20,0");
	expect("hswipe 4", pair(32050, 1100, 1018), "S20,0");
	expect("hswipe lift", frame(32100, 0, 0), "X");
}

/*
 * Test that a diagonal movement scrolls both axes and that a long diagonal
 * vector unlocks both axes until the fingers lift.
 */
static void
test_scroll_diagonal(void)
{
	char what[32];
	int i, x, y;

	reset();
	cfg.tap = 0;
	expect("diag land", pair(33000, 1000, 1000), "");
	expect("diag start", pair(33010, 1040, 1040), "");
	x = y = 1040;
	for (i = 0; i < 4; i++) {
		x += 40;
		y += 40;
		snprintf(what, sizeof(what), "diag %d", i);
		expect(what, pair(33020 + 10 * (unsigned int)i, x, y),
		    "S40,40");
	}
	/* Free scrolling keeps the sideways part of a vertical movement. */
	expect("diag free", pair(33060, x + 10, y + 30), "S10,30");
	expect("diag lift", frame(33100, 0, 0), "X");
}

/*
 * Test that sideways travel after a vertical scroll is locked out at first
 * and scrolls after about 100 ms.  The vertical axis then still has 50 ms of
 * travel time, so libinput and the engine unlock both axes.
 */
static void
test_scroll_switch(void)
{
	unsigned int t = 34000;
	int i, x = 1000, y = 1000;

	reset();
	cfg.tap = 0;
	expect("switch land", pair(t, x, y), "");
	for (i = 0; i < 15; i++) {
		t += 10;
		y += 20;
		(void)pair(t, x, y);
	}
	t += 10;
	x += 20;
	expect("switch locked", pair(t, x, y), "");
	for (i = 0; i < 8; i++) {
		t += 10;
		x += 20;
		(void)pair(t, x, y);
	}
	t += 10;
	x += 20;
	expect("switch still locked", pair(t, x, y), "");
	t += 10;
	x += 20;
	expect("switch unlocked", pair(t, x, y), "S20,0");
	t += 10;
	x += 20;
	expect("switch free", pair(t, x, y + 2), "S20,2");
	expect("switch lift", frame(t + 50, 0, 0), "X");
}

/* Test that both axes pass if the axis lock is off. */
static void
test_scroll_lock_off(void)
{

	reset();
	cfg.tap = 0;
	cfg.scroll_lock = 0;
	expect("nolock land", pair(35000, 1000, 1000), "");
	expect("nolock start", pair(35010, 1010, 1040), "");
	expect("nolock 1", pair(35020, 1018, 1060), "");
	expect("nolock 2", pair(35030, 1026, 1080), "S8,20");
	expect("nolock lift", frame(35100, 0, 0), "X");
}

/* Feed a frame at time NOW with finger 0 at X1, Y1 and finger 1 at X2, Y2. */
static const char *
two(unsigned int now, int x1, int y1, int x2, int y2)
{

	return frame(now, 0, 2, 0, 1, x1, y1, 1, 1, x2, y2);
}

/*
 * Test that two fingers that spread apart pinch after both moved 1.5 mm,
 * and that the pinch ends when the fingers lift.
 */
static void
test_pinch_spread(void)
{

	reset();
	cfg.tap = 0;
	expect("spread land", two(40000, 1000, 1000, 1300, 1000), "");
	expect("spread 1", two(40010, 980, 1000, 1320, 1000), "");
	expect("spread 2", two(40020, 960, 1000, 1340, 1000), "");
	expect("spread begin", two(40030, 940, 1000, 1360, 1000), "PB420,0");
	expect("spread 3", two(40040, 920, 1000, 1380, 1000), "P0,0/460,0");
	expect("spread still", two(40050, 920, 1000, 1380, 1000), "");
	expect("spread lift", frame(40100, 0, 0), "PE");

	/* Fingers that come together pinch too. */
	expect("close land", two(40200, 1000, 1000, 1300, 1300), "");
	expect("close 1", two(40210, 1030, 1030, 1270, 1270), "");
	expect("close begin", two(40220, 1040, 1040, 1260, 1260),
	    "PB220,220");
	expect("close 2", two(40230, 1060, 1060, 1240, 1240),
	    "P0,0/180,180");
	expect("close lift", frame(40300, 0, 0), "PE");
}

/*
 * Test that a pinch stays a pinch if the fingers move together, so that
 * the motion of the centroid pans, and that a pinch can zoom again after
 * a pan.  No scroll is sent.
 */
static void
test_pinch_pan(void)
{

	reset();
	cfg.tap = 0;
	expect("pan land", two(41000, 1000, 1000, 1300, 1000), "");
	expect("pan 1", two(41010, 980, 1000, 1320, 1000), "");
	expect("pan 2", two(41020, 960, 1000, 1340, 1000), "");
	expect("pan begin", two(41030, 940, 1000, 1360, 1000), "PB420,0");
	expect("pan right", two(41040, 970, 1000, 1390, 1000), "P30,0/420,0");
	expect("pan down", two(41050, 970, 1040, 1390, 1040), "P0,40/420,0");
	expect("pan late", two(41500, 970, 1100, 1390, 1100), "P0,60/420,0");
	expect("pan zoom", two(41510, 1000, 1100, 1360, 1100), "P0,0/360,0");
	expect("pan lift", frame(41600, 0, 0), "PE");
}

/*
 * Test that a scroll turns into a pinch if the fingers pinch within 300 ms,
 * and that it stays a scroll after that.
 */
static void
test_pinch_after_scroll(void)
{

	reset();
	cfg.tap = 0;
	expect("sp land", two(42000, 1000, 1000, 1300, 1000), "");
	expect("sp 1", two(42010, 1000, 960, 1300, 960), "");
	expect("sp scroll", two(42020, 1000, 940, 1300, 940), "");
	expect("sp 2", two(42030, 1000, 920, 1300, 920), "S0,-20");
	expect("sp pinch", two(42040, 900, 920, 1400, 920), "X PB500,0");
	expect("sp lift", frame(42100, 0, 0), "PE");

	expect("late land", two(43000, 1000, 1000, 1300, 1000), "");
	expect("late 1", two(43010, 1000, 960, 1300, 960), "");
	expect("late scroll", two(43020, 1000, 940, 1300, 940), "");
	expect("late 2", two(43100, 1000, 920, 1300, 920), "S0,-20");
	expect("late spread", two(43400, 900, 920, 1400, 920), "");
	expect("late lift", frame(43500, 0, 0), "X");
}

/*
 * Test that a finger that moves 4 mm next to a still finger scrolls, and
 * that close fingers scroll after 150 ms.
 */
static void
test_pinch_not(void)
{

	reset();
	cfg.tap = 0;
	expect("still land", two(44000, 1000, 1000, 1300, 1000), "");
	expect("still 1", two(44010, 1000, 1000, 1340, 1000), "");
	expect("still 2", two(44020, 1000, 1000, 1380, 1000), "");
	expect("still scroll", two(44030, 1000, 1000, 1420, 1000), "");
	expect("still 3", two(44040, 1000, 1000, 1460, 1000), "S20,0");
	expect("still lift", frame(44100, 0, 0), "X");

	expect("slow land", two(45000, 1000, 1000, 1300, 1000), "");
	expect("slow 1", two(45100, 1000, 1035, 1300, 1000), "");
	expect("slow scroll", two(45200, 1000, 1040, 1300, 1000), "");
	expect("slow 2", two(45210, 1000, 1060, 1300, 1020), "S0,20");
	expect("slow lift", frame(45300, 0, 0), "X");
}

/* Test that two fingers scroll instead of pinching if pinch is off. */
static void
test_pinch_off(void)
{

	reset();
	cfg.tap = 0;
	cfg.pinch = 0;
	expect("off land", two(46000, 1000, 1000, 1300, 1000), "");
	expect("off 1", two(46010, 980, 1000, 1340, 1000), "");
	expect("off 2", two(46020, 960, 1000, 1380, 1000), "");
	expect("off scroll", two(46030, 940, 1000, 1420, 1000), "");
	expect("off 3", two(46040, 920, 1000, 1460, 1000), "S10,0");
	expect("off lift", frame(46100, 0, 0), "X");

	cfg.pinch = 1;
	expect("on land", two(46200, 1000, 1000, 1300, 1000), "");
	expect("on 1", two(46210, 980, 1000, 1340, 1000), "");
	expect("on 2", two(46220, 960, 1000, 1380, 1000), "");
	expect("on begin", two(46230, 940, 1000, 1420, 1000), "PB480,0");
	expect("on lift", frame(46300, 0, 0), "PE");
}

/*
 * Test that a pinch ends if one finger lifts or a third finger lands, and
 * that one remaining finger moves the pointer.
 */
static void
test_pinch_end(void)
{

	reset();
	cfg.tap = 0;
	expect("one land", two(47000, 1000, 1000, 1300, 1000), "");
	expect("one 1", two(47010, 980, 1000, 1320, 1000), "");
	expect("one 2", two(47020, 960, 1000, 1340, 1000), "");
	expect("one begin", two(47030, 940, 1000, 1360, 1000), "PB420,0");
	expect("one up", frame(47040, 0, 1, 0, 1, 940, 1000), "PE");
	expect("one move", frame(47050, 0, 1, 0, 1, 950, 1000), "M10,0");
	expect("one lift", frame(47100, 0, 0), "");

	expect("three land", two(47200, 1000, 1000, 1300, 1000), "");
	expect("three 1", two(47210, 980, 1000, 1320, 1000), "");
	expect("three 2", two(47220, 960, 1000, 1340, 1000), "");
	expect("three begin", two(47230, 940, 1000, 1360, 1000), "PB420,0");
	expect("three third", frame(47240, 0, 3, 0, 1, 940, 1000, 1, 1, 1360,
	    1000, 2, 1, 1150, 700), "PE");
	expect("three lift", frame(47300, 0, 0), "");
}

/*
 * Return the directions of the travel X, Y in mm as a mask.  This is the
 * float code of xy_get_direction() in libinput.
 */
static int
ref_direction(double x, double y)
{
	double r;
	int d1, d2;

	if (fabs(x) < 2.0 && fabs(y) < 2.0) {
		if (x > 0.0 && y > 0.0)
			return IMTG_DIR_S | IMTG_DIR_SE | IMTG_DIR_E;
		if (x > 0.0 && y < 0.0)
			return IMTG_DIR_N | IMTG_DIR_NE | IMTG_DIR_E;
		if (x < 0.0 && y > 0.0)
			return IMTG_DIR_S | IMTG_DIR_SW | IMTG_DIR_W;
		if (x < 0.0 && y < 0.0)
			return IMTG_DIR_N | IMTG_DIR_NW | IMTG_DIR_W;
		if (x > 0.0)
			return IMTG_DIR_NE | IMTG_DIR_E | IMTG_DIR_SE;
		if (x < 0.0)
			return IMTG_DIR_NW | IMTG_DIR_W | IMTG_DIR_SW;
		if (y > 0.0)
			return IMTG_DIR_SE | IMTG_DIR_S | IMTG_DIR_SW;
		if (y < 0.0)
			return IMTG_DIR_NE | IMTG_DIR_N | IMTG_DIR_NW;
		return IMTG_DIR_UNDEFINED;
	}
	r = atan2(y, x);
	r = fmod(r + 2.5 * M_PI, 2 * M_PI);
	r *= 4 * M_1_PI;
	d1 = (int)(r + 0.9) % 8;
	d2 = (int)(r + 0.1) % 8;
	return (1 << d1) | (1 << d2);
}

/*
 * Test that imtg_direction() agrees with the float code of libinput on all
 * travels up to 10 mm.  Travels within 0.01 degrees of a boundary between
 * one and two directions are counted, but not checked.
 */
static void
test_direction(void)
{
	double r, f;
	int x, y, upmm = 30, near = 0, bad = 0;
	char what[64];

	for (x = -300; x <= 300; x++) {
		for (y = -300; y <= 300; y++) {
			if (imtg_direction(x, y, upmm) ==
			    ref_direction((double)x / upmm, (double)y / upmm))
				continue;
			r = atan2(y, x) * 4 * M_1_PI;
			f = r - floor(r);
			if (fabs(f - 0.1) < 0.01 / 45 ||
			    fabs(f - 0.9) < 0.01 / 45) {
				near++;
				continue;
			}
			if (bad++ < 5) {
				snprintf(what, sizeof(what), "direction %d,%d",
				    x, y);
				expect(what, "differs", "agrees");
			}
		}
	}
	checks++;
	if (bad != 0) {
		failures++;
		printf("FAIL direction: %d travels differ\n", bad);
	}
	printf("direction: %d travels differ at a boundary\n", near);
}

/* Test that neighbouring directions count as the same direction. */
static void
test_same_directions(void)
{
	char what[64];
	int i, j, want;

	for (i = 0; i < 8; i++) {
		for (j = 0; j < 8; j++) {
			want = (i - j + 8) % 8 <= 1 || (j - i + 8) % 8 <= 1;
			snprintf(what, sizeof(what), "same %d %d", i, j);
			expect(what, imtg_same_directions(1 << i, 1 << j) ?
			    "same" : "other", want ? "same" : "other");
		}
	}
}

/* Test that palms are ignored until they lift. */
static void
test_palm(void)
{

	reset();
	expect("palm land", frame(9000, 0, 1, 0, 0, 1000, 1000), "");
	expect("palm move", frame(9010, 0, 1, 0, 0, 1100, 1000), "");
	expect("palm confident", frame(9020, 0, 1, 0, 1, 1200, 1000), "");
	expect("palm lift", frame(9050, 0, 0), "");
	expect("palm no tap", timeout(9300), "");

	/* A palm next to a moving finger: motion, not scrolling. */
	expect("palm+f land", frame(9100, 0, 2, 0, 0, 500, 500, 1, 1, 1500,
	    1000), "");
	expect("palm+f 1", frame(9110, 0, 2, 0, 0, 520, 500, 1, 1, 1530, 1000),
	    "M30,0");
	expect("palm+f 2", frame(9120, 0, 2, 0, 0, 540, 500, 1, 1, 1560, 1000),
	    "M30,0");
	expect("palm+f 3", frame(9130, 0, 2, 0, 0, 560, 500, 1, 1, 1590, 1000),
	    "M30,0");
	expect("palm+f lift", frame(9150, 0, 0), "");

	/* A quick palm touch is not a tap. */
	expect("palm tap land", frame(9200, 0, 1, 0, 0, 1000, 1000), "");
	expect("palm tap lift", frame(9250, 0, 0), "");

	/* Palm rejection can be switched off. */
	cfg.palm = 0;
	expect("nopalm land", frame(9400, 0, 1, 0, 0, 1000, 1000), "");
	expect("nopalm move", frame(9410, 0, 1, 0, 0, 1100, 1000), "M100,0");
	expect("nopalm lift", frame(9420, 0, 0), "");
}

/* Test that a thumb resting in the bottom zone does not turn motion into
 * scrolling and does not block taps. */
static void
test_thumb(void)
{

	reset();
	expect("thumb land", frame(10000, 0, 1, 0, 1, 1000, 1900), "");
	expect("thumb+f land", frame(10500, 0, 2, 0, 1, 1000, 1900, 1, 1, 1000,
	    1000), "");
	expect("thumb+f 1", frame(10510, 0, 2, 0, 1, 1000, 1900, 1, 1, 1020,
	    1000), "M20,0");
	expect("thumb+f 2", frame(10520, 0, 2, 0, 1, 1001, 1901, 1, 1, 1040,
	    1010), "M20,10");
	expect("thumb+f 3", frame(10530, 0, 2, 0, 1, 1001, 1901, 1, 1, 1080,
	    1010), "M40,0");
	expect("thumb+f lift f", frame(10600, 0, 1, 0, 1, 1001, 1901), "");
	expect("thumb lift", frame(10700, 0, 0), "");

	/* A tap next to a resting thumb is a one-finger tap. */
	expect("thumb2 land", frame(11000, 0, 1, 0, 1, 1000, 1900), "");
	expect("thumb2 rest", frame(11200, 0, 1, 0, 1, 1000, 1900), "");
	expect("thumb2 tap", frame(11300, 0, 2, 0, 1, 1000, 1900, 1, 1, 1000,
	    1000), "");
	expect("thumb2 tap lift", frame(11360, 0, 1, 0, 1, 1000, 1900), "T180");
	expect("thumb2 timeout", timeout(11540), "B1 B0");
	expect("thumb2 lift", frame(11700, 0, 0), "");

	/* Two fingers that land together near the bottom edge scroll. */
	expect("low scroll land", frame(11800, 0, 2, 0, 1, 1000, 1750, 1, 1,
	    1300, 1750), "");
	expect("low scroll start", frame(11805, 0, 2, 0, 1, 1000, 1710, 1, 1,
	    1300, 1710), "");
	expect("low scroll 1", frame(11810, 0, 2, 0, 1, 1000, 1690, 1, 1, 1300,
	    1690), "");
	expect("low scroll 2", frame(11815, 0, 2, 0, 1, 1000, 1670, 1, 1, 1300,
	    1670), "S0,-20");
	/* The fingers moved more than tap_move, so the lift does not tap. */
	expect("low scroll lift", frame(11850, 0, 0), "X");
}

/* Test that touches which start while typing are ignored until they lift. */
static void
test_typing(void)
{

	reset();
	last_key = 12000;
	expect("dwt land", frame(12100, 0, 1, 0, 1, 1000, 1000), "");
	expect("dwt move", frame(12110, 0, 1, 0, 1, 1050, 1000), "");
	expect("dwt late move", frame(12500, 0, 1, 0, 1, 1100, 1000), "");
	expect("dwt lift", frame(12510, 0, 0), "");
	last_key = 12450;
	expect("dwt quick tap", frame(12520, 0, 1, 0, 1, 1000, 1000), "");
	expect("dwt quick tap lift", frame(12560, 0, 0), "");
	expect("dwt after land", frame(12800, 0, 1, 1, 1, 1000, 1000), "");
	expect("dwt after move", frame(12810, 0, 1, 1, 1, 1030, 1000), "M30,0");
	expect("dwt after move 2", frame(12820, 0, 1, 1, 1, 1100, 1000),
	    "M70,0");
	expect("dwt after lift", frame(12830, 0, 0), "");

	/* Physical clicks pass during the typing window. */
	last_key = 13000;
	expect("dwt click land", frame(13100, 0, 1, 0, 1, 1000, 1000), "");
	expect("dwt click press", frame(13110, 1, 1, 0, 1, 1000, 1000), "B1");
	expect("dwt click release", frame(13150, 0, 1, 0, 1, 1000, 1000), "B0");
	expect("dwt click lift", frame(13160, 0, 0), "");

	/* Disable while typing can be switched off. */
	cfg.dwt = 0;
	last_key = 13500;
	expect("nodwt land", frame(13600, 0, 1, 0, 1, 1000, 1000), "");
	expect("nodwt move", frame(13610, 0, 1, 0, 1, 1100, 1000), "M100,0");
	expect("nodwt lift", frame(13620, 0, 0), "");
}

/* Test that the finger count chooses the button of a physical click. */
static void
test_clickfinger(void)
{

	reset();
	expect("cf1 land", frame(14000, 0, 1, 0, 1, 1000, 1000), "");
	expect("cf1 press", frame(14010, 1, 1, 0, 1, 1000, 1000), "B1");
	expect("cf1 release", frame(14100, 0, 1, 0, 1, 1000, 1000), "B0");
	expect("cf1 lift", frame(14110, 0, 0), "");

	expect("cf2 land", frame(15000, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "");
	expect("cf2 press", frame(15010, 1, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "B4");
	expect("cf2 one up", frame(15050, 1, 1, 0, 1, 1000, 1000), "");
	expect("cf2 release", frame(15100, 0, 1, 0, 1, 1000, 1000), "B0");
	expect("cf2 lift", frame(15110, 0, 0), "");

	expect("cf3 land", frame(16000, 0, 3, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000, 2, 1, 1600, 1000), "");
	expect("cf3 press", frame(16010, 1, 3, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000, 2, 1, 1600, 1000), "B2");
	expect("cf3 release", frame(16100, 0, 3, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000, 2, 1, 1600, 1000), "B0");
	expect("cf3 lift", frame(16110, 0, 0), "");

	/* A button change that arrives without contacts. */
	expect("btn land", frame(17000, 0, 1, 0, 1, 1000, 1000), "");
	expect("btn press", button(1), "B1");
	expect("btn release", button(0), "B0");
	expect("btn lift", frame(17100, 0, 0), "");

	/* A thumb that rests and presses beside a finger is not counted. */
	expect("cft land", frame(18000, 0, 1, 0, 1, 1000, 1900), "");
	expect("cft finger", frame(18500, 0, 2, 0, 1, 1000, 1900, 1, 1, 1000,
	    1000), "");
	expect("cft press", frame(18510, 1, 2, 0, 1, 1000, 1900, 1, 1, 1000,
	    1000), "B1");
	expect("cft release", frame(18600, 0, 2, 0, 1, 1000, 1900, 1, 1, 1000,
	    1000), "B0");
	expect("cft lift", frame(18700, 0, 0), "");

	/* Clickfinger can be switched off. */
	cfg.clickfinger = 0;
	expect("nocf land", frame(19000, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "");
	expect("nocf press", frame(19010, 1, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "B1");
	expect("nocf release", frame(19100, 0, 2, 0, 1, 1000, 1000, 1, 1, 1300,
	    1000), "B0");
	expect("nocf lift", frame(19110, 0, 0), "");
}

/* Test that a physical click sends a pending tap click first. */
static void
test_click_after_tap(void)
{

	reset();
	expect("cat land", frame(20000, 0, 1, 0, 1, 1000, 1000), "");
	expect("cat lift", lift(20050, 0), "T180");
	expect("cat press", button(1), "C B1 B0 B1");
	expect("cat release", button(0), "B0");
	expect("cat no timeout", timeout(20300), "");
}

/* Test that switching tapping off releases a held drag. */
static void
test_tap_off(void)
{

	reset();
	expect("off land", frame(21000, 0, 1, 0, 1, 1000, 1000), "");
	expect("off lift", lift(21050, 0), "T180");
	expect("off land 2", frame(21100, 0, 1, 0, 1, 1000, 1000), "B1 T180");
	cfg.tap = 0;
	expect("off frame", frame(21110, 0, 1, 0, 1, 1000, 1000), "B0 C");
	expect("off lift 2", frame(21150, 0, 0), "");
	expect("off tap land", frame(21200, 0, 1, 0, 1, 1000, 1000), "");
	expect("off tap lift", frame(21250, 0, 0), "");
}

/* Test that a held finger is not a tap. */
static void
test_hold(void)
{

	reset();
	expect("hold land", frame(22000, 0, 1, 0, 1, 1000, 1000), "");
	expect("hold still", frame(22100, 0, 1, 0, 1, 1000, 1000), "");
	expect("hold lift", frame(22300, 0, 0), "");
}

/* Test that a lift and a new touch in the same frame are both handled. */
static void
test_same_frame(void)
{

	reset();
	expect("same land", frame(23000, 0, 1, 0, 1, 1000, 1000), "");
	expect("same swap", frame(23060, 0, 1, 1, 1, 1500, 1000),
	    "T180 B1 T180");
	expect("same lift", frame(23100, 0, 0), "C B0 B1 B0");

	/* A thumb that rests without frames does not block the next tap. */
	expect("quiet thumb", frame(24000, 0, 1, 0, 1, 1000, 1900), "");
	expect("quiet tap", frame(24500, 0, 2, 0, 1, 1000, 1900, 1, 1, 1000,
	    1000), "");
	expect("quiet tap lift", frame(24550, 0, 1, 0, 1, 1000, 1900), "T180");
	expect("quiet timeout", timeout(24730), "B1 B0");
	expect("quiet lift", frame(24800, 0, 0), "");

	/* A palm does not count for clickfinger. */
	expect("cfp land", frame(25000, 0, 2, 0, 0, 500, 500, 1, 1, 1000, 1000),
	    "");
	expect("cfp press", frame(25010, 1, 2, 0, 0, 500, 500, 1, 1, 1000,
	    1000), "B1");
	expect("cfp release", frame(25100, 0, 2, 0, 0, 500, 500, 1, 1, 1000,
	    1000), "B0");
	expect("cfp lift", frame(25110, 0, 0), "");
}

/* Test that the times wrap around the end of the unsigned range. */
static void
test_wrap(void)
{

	reset();
	last_key = 0xffffff00u;
	expect("wrap land", frame(0xffffff80u, 0, 1, 0, 1, 1000, 1000), "");
	expect("wrap lift", frame(0xffffffc0u, 0, 0), "");
	expect("wrap land 2", frame(0x00000100u, 0, 1, 0, 1, 1000, 1000), "");
	expect("wrap lift 2", frame(0x00000140u, 0, 0), "T180");
	expect("wrap timeout", timeout(0x000001f8u), "B1 B0");
}

int
main(void)
{

	test_one_finger_move();
	test_single_tap();
	test_single_tap_no_drag();
	test_double_tap();
	test_tap_and_drag();
	test_multi_finger_taps();
	test_two_finger_scroll();
	test_scroll_start();
	test_scroll_vertical_drift();
	test_scroll_horizontal();
	test_scroll_diagonal();
	test_scroll_switch();
	test_scroll_lock_off();
	test_pinch_spread();
	test_pinch_pan();
	test_pinch_after_scroll();
	test_pinch_not();
	test_pinch_off();
	test_pinch_end();
	test_direction();
	test_same_directions();
	test_palm();
	test_thumb();
	test_typing();
	test_clickfinger();
	test_click_after_tap();
	test_tap_off();
	test_hold();
	test_same_frame();
	test_wrap();

	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
