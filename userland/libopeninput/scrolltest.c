/*
 * scrolltest: feed scripted precision scroll events through libopeninput
 * and check the scroll events that come out.  The touchpad of imt(4)
 * reports WSMOUSE_TYPE_TPANEL, and its events must become finger
 * scrolling with both axes of a movement in one event.  The TrackPoint of
 * pms(4) reports WSMOUSE_TYPE_PS2, and its events must become continuous
 * scrolling of one unit per count, also with both axes in one event.
 *
 * Build and run against a library in DIR:
 *	cc -o scrolltest scrolltest.c -I/usr/pkg/include -LDIR -linput
 *	LD_LIBRARY_PATH=DIR ./scrolltest
 */
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <dev/wscons/wsconsio.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <libinput.h>

/* One libinput scroll unit in WSCONS_EVENT_[HV]SCROLL values of imt(4). */
#define UNIT	(10.0 * 4096.0 / 12.0)

/* One libinput scroll unit in WSCONS_EVENT_[HV]SCROLL values of pms(4). */
#define COUNT	(4096.0 / 12.0)

static int pipefd[2];
static u_int mouse_type;
static int failures;

/* Interpose ioctl: report the fake mouse as MOUSE_TYPE. */
int
ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	void *arg;

	va_start(ap, request);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (fd == pipefd[0] && request == WSMOUSEIO_GTYPE) {
		*(u_int *)arg = mouse_type;
		return 0;
	}
	if (fd == pipefd[0]) {
		errno = ENOTTY;
		return -1;
	}
	return (int)__syscall(SYS_ioctl, fd, request, arg);
}

static int
open_restricted(const char *path, int flags, void *data)
{
	(void)flags; (void)data;
	return strncmp(path, "/dev/wsmouse", 12) == 0 ? pipefd[0] : -ENOENT;
}

static void
close_restricted(int fd, void *data)
{
	(void)fd; (void)data;
}

static const struct libinput_interface iface = {
	.open_restricted = open_restricted,
	.close_restricted = close_restricted,
};

/* A scroll event read back from libinput. */
struct result {
	enum libinput_event_type type;
	int has_h, has_v;
	double h, v;		/* scroll values, or v120 for wheels */
};

static void
check(int ok, const char *what)
{
	printf("%s: %s\n", ok ? "ok" : "FAIL", what);
	if (!ok)
		failures++;
}

static int
near(double a, double b)
{
	return fabs(a - b) < 1e-6;
}

/* Queue the N events of TYPES and VALUES with the timestamps in SEC. */
static void
put(int n, const u_int *types, const int *values, const int *sec)
{
	struct wscons_event ev[8];
	int i;

	memset(ev, 0, sizeof(ev));
	for (i = 0; i < n; i++) {
		ev[i].type = types[i];
		ev[i].value = values[i];
		ev[i].time.tv_sec = 100 + sec[i];
	}
	if (write(pipefd[1], ev, n * sizeof(ev[0])) != (ssize_t)(n * sizeof(ev[0])))
		perror("write");
}

/* Read the scroll events of LI into R.  Returns the number of them. */
static int
drain(struct libinput *li, struct result *r, int max)
{
	struct libinput_event *ev;
	struct libinput_event_pointer *p;
	enum libinput_pointer_axis h = LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL;
	enum libinput_pointer_axis v = LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL;
	enum libinput_event_type type;
	int n = 0;

	libinput_dispatch(li);
	while ((ev = libinput_get_event(li)) != NULL) {
		type = libinput_event_get_type(ev);
		if ((type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER ||
		    type == LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS ||
		    type == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL) && n < max) {
			p = libinput_event_get_pointer_event(ev);
			r[n].type = type;
			r[n].has_h = libinput_event_pointer_has_axis(p, h);
			r[n].has_v = libinput_event_pointer_has_axis(p, v);
			r[n].h = r[n].v = 0;
			if (type != LIBINPUT_EVENT_POINTER_SCROLL_WHEEL) {
				if (r[n].has_h)
					r[n].h = libinput_event_pointer_get_scroll_value(p, h);
				if (r[n].has_v)
					r[n].v = libinput_event_pointer_get_scroll_value(p, v);
			} else {
				if (r[n].has_h)
					r[n].h = libinput_event_pointer_get_scroll_value_v120(p, h);
				if (r[n].has_v)
					r[n].v = libinput_event_pointer_get_scroll_value_v120(p, v);
			}
			n++;
		}
		libinput_event_destroy(ev);
	}
	return n;
}

/* Create a context with one fake mouse of type TYPE. */
static struct libinput *
setup(u_int type)
{
	struct libinput *li;

	if (pipe(pipefd) == -1) {
		perror("pipe");
		return NULL;
	}
	fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
	mouse_type = type;
	li = libinput_path_create_context(&iface, NULL);
	if (li == NULL || libinput_path_add_device(li, "/dev/wsmouse0") == NULL) {
		fprintf(stderr, "cannot add the fake mouse\n");
		return NULL;
	}
	return li;
}

static void
teardown(struct libinput *li)
{
	libinput_unref(li);
	close(pipefd[0]);
	close(pipefd[1]);
}

static void
test_touchpad(void)
{
	const u_int hv[2] = { WSCONS_EVENT_HSCROLL, WSCONS_EVENT_VSCROLL };
	const u_int vh[2] = { WSCONS_EVENT_VSCROLL, WSCONS_EVENT_HSCROLL };
	const int same[2] = { 0, 0 }, apart[2] = { 0, 1 };
	const int move[2] = { 3413, -6826 }, stop[2] = { 0, 0 };
	struct libinput *li;
	struct result r[8];
	int n;

	li = setup(WSMOUSE_TYPE_TPANEL);
	if (li == NULL) {
		failures++;
		return;
	}
	drain(li, r, 8);

	put(2, hv, move, same);
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER &&
	    r[0].has_h && r[0].has_v &&
	    near(r[0].h, 3413 / UNIT) && near(r[0].v, -6826 / UNIT),
	    "a touchpad movement on both axes is one finger event");

	put(2, vh, stop, same);
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER &&
	    r[0].has_h && r[0].has_v && r[0].h == 0 && r[0].v == 0,
	    "the touchpad stop is one finger event with both axes at zero");

	put(1, &hv[1], &move[1], same);
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_POINTER_SCROLL_FINGER &&
	    !r[0].has_h && r[0].has_v && near(r[0].v, -6826 / UNIT),
	    "a vertical touchpad movement is a vertical finger event");

	put(2, hv, move, apart);
	n = drain(li, r, 8);
	check(n == 2 && r[0].has_h && !r[0].has_v &&
	    !r[1].has_h && r[1].has_v,
	    "events with different times stay separate");

	teardown(li);
}

static void
test_trackpoint(void)
{
	const u_int hv[2] = { WSCONS_EVENT_HSCROLL, WSCONS_EVENT_VSCROLL };
	const int same[2] = { 0, 0 }, move[2] = { 682, -1365 };
	struct libinput *li;
	struct result r[8];
	int n;

	li = setup(WSMOUSE_TYPE_PS2);
	if (li == NULL) {
		failures++;
		return;
	}
	drain(li, r, 8);

	put(2, hv, move, same);
	n = drain(li, r, 8);
	check(n == 1 &&
	    r[0].type == LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS &&
	    r[0].has_h && r[0].has_v &&
	    near(r[0].h, 682 / COUNT) && near(r[0].v, -1365 / COUNT),
	    "a TrackPoint movement on both axes is one continuous event");

	put(1, &hv[1], &move[1], same);
	n = drain(li, r, 8);
	check(n == 1 &&
	    r[0].type == LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS &&
	    !r[0].has_h && r[0].has_v && near(r[0].v, -1365 / COUNT),
	    "a vertical TrackPoint movement is a vertical continuous event");

	teardown(li);
}

int
main(void)
{
	test_touchpad();
	test_trackpoint();
	printf("%s\n", failures ? "FAILED" : "all passed");
	return failures != 0;
}
