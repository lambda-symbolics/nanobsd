/*
 * pinchtest: feed scripted pinch events of imt(4) through libopeninput and
 * check the gesture events that come out.  The touchpad of imt(4) reports
 * WSMOUSE_TYPE_TPANEL and must have the gesture capability.  The TrackPoint
 * of pms(4) reports WSMOUSE_TYPE_PS2 and must not have it.
 *
 * Build and run against a library in DIR:
 *	cc -o pinchtest pinchtest.c -I/usr/pkg/include -LDIR -linput -lm
 *	LD_LIBRARY_PATH=DIR ./pinchtest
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

/* A gesture event read back from libinput. */
struct result {
	enum libinput_event_type type;
	int fingers;
	double dx, dy;
	double scale;
	double angle;
	int cancelled;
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

/* Queue the N events of TYPES and VALUES, all with the same time. */
static void
put(int n, const u_int *types, const int *values)
{
	struct wscons_event ev[8];
	int i;

	memset(ev, 0, sizeof(ev));
	for (i = 0; i < n; i++) {
		ev[i].type = types[i];
		ev[i].value = values[i];
		ev[i].time.tv_sec = 100;
	}
	if (write(pipefd[1], ev, n * sizeof(ev[0])) !=
	    (ssize_t)(n * sizeof(ev[0])))
		perror("write");
}

/* Queue a pinch begin with the span SX, SY. */
static void
begin(int sx, int sy)
{
	const u_int t[3] = { WSCONS_EVENT_PINCH_SPAN_X,
	    WSCONS_EVENT_PINCH_SPAN_Y, WSCONS_EVENT_PINCH_BEGIN };
	const int v[3] = { sx, sy, 2 };

	put(3, t, v);
}

/* Queue a pinch update with the motion DX, DY and the span SX, SY. */
static void
update(int dx, int dy, int sx, int sy)
{
	const u_int t[5] = { WSCONS_EVENT_PINCH_DELTA_X,
	    WSCONS_EVENT_PINCH_DELTA_Y, WSCONS_EVENT_PINCH_SPAN_X,
	    WSCONS_EVENT_PINCH_SPAN_Y, WSCONS_EVENT_PINCH_UPDATE };
	const int v[5] = { dx, dy, sx, sy, 0 };

	put(5, t, v);
}

/* Queue a pinch end. */
static void
end(void)
{
	const u_int t[1] = { WSCONS_EVENT_PINCH_END };
	const int v[1] = { 0 };

	put(1, t, v);
}

/* Read the gesture events of LI into R.  Returns the number of them. */
static int
drain(struct libinput *li, struct result *r, int max)
{
	struct libinput_event *ev;
	struct libinput_event_gesture *g;
	enum libinput_event_type type;
	int n = 0;

	libinput_dispatch(li);
	while ((ev = libinput_get_event(li)) != NULL) {
		type = libinput_event_get_type(ev);
		if (type >= LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN &&
		    type <= LIBINPUT_EVENT_GESTURE_HOLD_END && n < max) {
			g = libinput_event_get_gesture_event(ev);
			r[n].type = type;
			r[n].fingers = libinput_event_gesture_get_finger_count(g);
			r[n].dx = r[n].dy = r[n].angle = 0;
			r[n].cancelled = 0;
			if (type == LIBINPUT_EVENT_GESTURE_PINCH_UPDATE) {
				r[n].dx = libinput_event_gesture_get_dx(g);
				r[n].dy = libinput_event_gesture_get_dy(g);
				r[n].angle =
				    libinput_event_gesture_get_angle_delta(g);
			}
			if (type == LIBINPUT_EVENT_GESTURE_PINCH_END)
				r[n].cancelled =
				    libinput_event_gesture_get_cancelled(g);
			r[n].scale = libinput_event_gesture_get_scale(g);
			n++;
		}
		libinput_event_destroy(ev);
	}
	return n;
}

/*
 * Create a context with one fake mouse of type TYPE.  The device is stored
 * in *DEVP.
 */
static struct libinput *
setup(u_int type, struct libinput_device **devp)
{
	struct libinput *li;

	if (pipe(pipefd) == -1) {
		perror("pipe");
		return NULL;
	}
	fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
	mouse_type = type;
	li = libinput_path_create_context(&iface, NULL);
	if (li == NULL)
		return NULL;
	*devp = libinput_path_add_device(li, "/dev/wsmouse0");
	if (*devp == NULL) {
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
	struct libinput_device *dev;
	struct libinput *li;
	struct result r[8];
	int n;

	li = setup(WSMOUSE_TYPE_TPANEL, &dev);
	if (li == NULL) {
		failures++;
		return;
	}
	drain(li, r, 8);
	check(libinput_device_has_capability(dev,
	    LIBINPUT_DEVICE_CAP_GESTURE) &&
	    libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_POINTER),
	    "the touchpad has the pointer and the gesture capability");

	begin(400, 0);
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_GESTURE_PINCH_BEGIN &&
	    r[0].fingers == 2 && near(r[0].scale, 1.0),
	    "a begin group is one pinch begin of two fingers at scale 1");

	update(0, 0, 600, 0);
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_GESTURE_PINCH_UPDATE &&
	    near(r[0].scale, 1.5) && r[0].dx == 0 && r[0].dy == 0 &&
	    near(r[0].angle, 0.0),
	    "spreading the fingers to 1.5 times the span scales by 1.5");

	/* The Y axis of wsmouse grows upward, the one of libinput downward. */
	update(10, -10, 600, 0);
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_GESTURE_PINCH_UPDATE &&
	    near(r[0].scale, 1.5) && r[0].dx > 0 && r[0].dy > 0,
	    "moving both fingers right and down pans right and down");

	update(0, 0, 0, -600);
	n = drain(li, r, 8);
	check(n == 1 && near(r[0].scale, 1.5) && near(r[0].angle, 90.0),
	    "turning the span by a quarter turn clockwise rotates by 90");

	update(0, 0, 0, -600);
	n = drain(li, r, 8);
	check(n == 0, "an update without a change is not posted");

	update(0, 0, 0, -200);
	n = drain(li, r, 8);
	check(n == 1 && near(r[0].scale, 0.5),
	    "closing the fingers to half the span scales by 0.5");

	end();
	n = drain(li, r, 8);
	check(n == 1 && r[0].type == LIBINPUT_EVENT_GESTURE_PINCH_END &&
	    r[0].fingers == 2 && near(r[0].scale, 0.5) && !r[0].cancelled,
	    "the end carries the last scale and is not cancelled");

	update(5, 5, 100, 100);
	end();
	n = drain(li, r, 8);
	check(n == 0, "updates and ends outside a pinch are dropped");

	teardown(li);
}

static void
test_trackpoint(void)
{
	struct libinput_device *dev;
	struct libinput *li;

	li = setup(WSMOUSE_TYPE_PS2, &dev);
	if (li == NULL) {
		failures++;
		return;
	}
	check(!libinput_device_has_capability(dev,
	    LIBINPUT_DEVICE_CAP_GESTURE) &&
	    libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_POINTER),
	    "the TrackPoint has the pointer but not the gesture capability");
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
