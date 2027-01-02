/*	$NetBSD$	*/

/*
 * imt - I2C HID Windows Precision Touchpad, with two-finger scrolling.
 *
 * NetBSD 11 declares an "imt" device in dev/i2c/files.i2c but ships neither
 * dev/i2c/imt.c nor the dev/hid/hidmt.c layer it names, so the device could
 * never be configured.  OpenBSD's hidmt cannot be ported across directly: it
 * is written against OpenBSD's wsmouse multitouch framework
 * (wsmouse_mtstate/wsmouse_id_to_slot/wsmouse_configure/wsmouse_input_sync),
 * none of which exists here.  Replacing wscons' shared mouse layer to gain
 * that framework would be a far larger and riskier change than this driver.
 *
 * Instead this decodes the Precision Touchpad reports directly and drives
 * NetBSD's existing wsmouse interface:
 *
 *	one finger	-> relative pointer motion (wsmouse_input)
 *	two fingers	-> scrolling, either as wheel clicks on the z/w axes
 *			   or as WSCONS_EVENT_[HV]SCROLL events, or pinches
 *			   as WSCONS_EVENT_PINCH_* events
 *	button/clickpad	-> button state, chosen by the finger count
 *	taps		-> left, right and middle clicks, tap and drag
 *
 * The gestures are decided by the engine in imt_gesture.c, which also
 * rejects palms, resting thumbs and touches that start while typing.  This
 * file parses the reports, feeds assembled frames to the engine and turns
 * the actions of the engine into wsmouse calls.
 *
 * The pad must first be switched out of its mouse-emulation mode by writing
 * the Precision Touchpad value to the Input Mode feature report; until then
 * it reports as a plain two-button mouse and the multitouch reports stay
 * silent (which is what ims(4) binds to).
 *
 * Report parsing follows OpenBSD's hidmt(4) by joshua stein.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/device.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>
#include <sys/pmf.h>
#include <sys/mutex.h>
#include <sys/callout.h>
#include <sys/timevar.h>

#include <dev/i2c/i2cvar.h>
#include <dev/i2c/ihidev.h>
#include <dev/i2c/imt_gesture.h>

#include <dev/hid/hid.h>

#include <dev/wscons/wsconsio.h>
#include <dev/wscons/wsmousevar.h>
#include <dev/wscons/wskbdvar.h>

#define IMT_MAX_CONTACTS	10
#define IMT_INPUT_MODE_MOUSE	0x00
#define IMT_INPUT_MODE_PTP	0x03

/*
 * Windows Precision Touchpad configuration usages.  Digitizers page unless
 * noted; the certification blob lives on a vendor page and Linux reads it
 * purely for the side effect of unlocking reporting on some devices.
 */
#define IMT_USAGE_SURFACE_SW	HID_USAGE2(HUP_DIGITIZERS, 0x57)
#define IMT_USAGE_BUTTON_SW	HID_USAGE2(HUP_DIGITIZERS, 0x58)
#define IMT_USAGE_LATENCY	HID_USAGE2(HUP_DIGITIZERS, 0x60)
#define IMT_USAGE_CONTACTMAX	HID_USAGE2(HUP_DIGITIZERS, 0x55)
#define IMT_USAGE_SCANTIME	HID_USAGE2(HUP_DIGITIZERS, 0x56)
#define IMT_USAGE_CERT		0xff0000c5

/*
 * Touchpad coordinates are far finer than screen pixels (a few thousand
 * units across the pad), so raw deltas would send the pointer flying.
 * These divisors are the pointer and scroll sensitivity; they are sysctl
 * tunables because the right value is a matter of taste.
 */
#define IMT_MOTION_DIV_DEFAULT	3
/*
 * Pad units per wheel click.  Scroll mode 0 delivers scrolling as z/w axis
 * deltas through wsmouse_input().  pms(4) delivers the middle-button scroll
 * of the TrackPoint in the same way.  The X ws driver used these axes
 * ("ZAxisMapping 4 5 6 7") and ignored WSCONS_EVENT_[HV]SCROLL events.
 */
#define IMT_SCROLL_DIV_DEFAULT	100

/*
 * Scroll mode 1 sends WSCONS_EVENT_[HV]SCROLL events through
 * wsmouse_precision_scroll().  The value passed to that function counts
 * tenths of a libinput scroll unit.  With libinput, a finger travel of 1 mm
 * on a touchpad gives about 12 units of scrolling.  A smooth_speed of 100 %
 * therefore sends 120 tenths for each mm.
 */
#define IMT_SMOOTH_PER_MM	120
#define IMT_SMOOTH_MAX		100000

/* The defaults of the gestures.  The distances are given in mm. */
#define IMT_TAP_MS_DEFAULT	180
#define IMT_TAP_MOVE_MM		2
#define IMT_THUMB_ZONE_DEFAULT	15	/* percent of the pad height */
#define IMT_THUMB_MOVE_MM	5
#define IMT_DWT_MS_DEFAULT	300

/* The width of the pad that is assumed if the descriptor gives no size. */
#define IMT_DEFAULT_WIDTH_MM	100

/* Ignore absurd jumps, e.g. when a finger is lifted and set down elsewhere. */
#define IMT_JUMP_LIMIT		400

struct imt_contact {
	struct hid_location	loc_tip;
	struct hid_location	loc_id;
	struct hid_location	loc_x;
	struct hid_location	loc_y;
	struct hid_location	loc_conf;	/* Confidence */
	bool			have_conf;
	bool			valid;
};

struct imt_softc {
	struct ihidev		sc_hdev;
	device_t		sc_wsmousedev;
	bool			sc_enabled;

	struct imt_contact	sc_contacts[IMT_MAX_CONTACTS];
	int			sc_nslots;
	struct hid_location	sc_loc_count;
	struct hid_location	sc_loc_btn;
	bool			sc_have_btn;

	int			sc_cfg_rid;	/* Input Mode feature report */
	int			sc_cfg_size;	/* ...and its length in bytes */

	/* pad geometry from the descriptor */
	int			sc_xmin, sc_xmax;
	int			sc_ymin, sc_ymax;
	int			sc_upmm;	/* pad units per mm */
	bool			sc_have_conf;	/* Confidence is reported */

	/*
	 * The gesture engine.  sc_gs and the arming of sc_tap_ch are
	 * protected by sc_glock.  sc_glock is a spin mutex, so it is released
	 * before any wsmouse call.
	 */
	kmutex_t		sc_glock;
	struct imtg_state	sc_gs;
	callout_t		sc_tap_ch;

	uint32_t		sc_prev_btn;
	/* remainder of the division by motion_div */
	int			sc_macc_x, sc_macc_y;
	/* remainder of the division of pinch motion by motion_div */
	int			sc_pacc_x, sc_pacc_y;
	/* sub-click scroll remainder, so slow drags still scroll */
	int			sc_acc_x, sc_acc_y;
	/* remainder of the smooth scroll conversion */
	int			sc_sacc_x, sc_sacc_y;
	bool			sc_smooth_sent;	/* a smooth scroll needs a stop */
	int			sc_traced;

	/* descriptor, kept for the descriptor-driven PTP handshake */
	void			*sc_desc;
	int			sc_dlen;

	int			sc_cert_rid;	/* Win8 certification blob */
	int			sc_contactmax_rid;
	int			sc_surface_rid;
	struct hid_location	sc_loc_surface;
	int			sc_button_rid;
	struct hid_location	sc_loc_button;
	int			sc_latency_rid;
	struct hid_location	sc_loc_latency;

	struct hid_location	sc_loc_scantime;
	bool			sc_have_scantime;

	/*
	 * A frame under construction.  This pad reports in hybrid mode: one
	 * contact per packet, with the contact count carried only in the
	 * first packet of a frame and zero in the continuations.
	 */
	struct imt_fcontact {
		int	id, x, y, tip, conf;
	}			sc_frame[IMT_MAX_CONTACTS];
	int			sc_frame_n;	/* records collected */
	int			sc_frame_expect;/* records the frame will have */
	uint32_t		sc_scantime;
};

static int	imt_match(device_t, cfdata_t, void *);
static void	imt_attach(device_t, device_t, void *);
static int	imt_detach(device_t, int);
static void	imt_childdet(device_t, device_t);
static void	imt_intr(struct ihidev *, void *, u_int);
static void	imt_frame(struct imt_softc *, uint32_t);
static void	imt_button(struct imt_softc *, uint32_t);
static void	imt_tap_timeout(void *);

static int	imt_set_mode(struct imt_softc *, uint8_t);
static void	imt_scan_features(struct imt_softc *, const void *, int);
static int	imt_ptp_init(struct imt_softc *);
static bool	imt_resume(device_t, const pmf_qual_t *);
static int	imt_enable(void *);
static void	imt_disable(void *);
static int	imt_ioctl(void *, u_long, void *, int, struct lwp *);

int imt_debug = 0;
/*
 * Switching the pad into Precision Touchpad mode makes it stop sending the
 * mouse report -- and on this Elan pad it then sends NOTHING AT ALL, not even
 * the multitouch report, so the pointer dies completely.  Until that is
 * understood the switch is opt-in: left off, the pad keeps working normally
 * through ims(4) and imt just sits idle.
 *	sysctl -w machdep.imt.ptp=1	(then replug/restart X to re-open)
 */
int imt_ptp = 1;	/* pushing on it: leave PTP mode enabled */
int imt_motion_div = IMT_MOTION_DIV_DEFAULT;
int imt_scroll_div = IMT_SCROLL_DIV_DEFAULT;
int imt_scroll_invert = 0;
int imt_scroll_mode = 1;		/* 0 wheel clicks, 1 smooth */
int imt_smooth_speed = 100;		/* percent */
int imt_scroll_lock = 1;
int imt_pinch = 1;
int imt_tap = 1;
int imt_drag = 1;
int imt_tap_ms = IMT_TAP_MS_DEFAULT;
int imt_tap_move = 0;			/* pad units, 0 = IMT_TAP_MOVE_MM */
int imt_palm = 1;
int imt_thumb = 1;
int imt_thumb_zone = IMT_THUMB_ZONE_DEFAULT;
int imt_thumb_move = 0;			/* pad units, 0 = IMT_THUMB_MOVE_MM */
int imt_dwt = 1;
int imt_dwt_ms = IMT_DWT_MS_DEFAULT;
int imt_clickfinger = 1;

/* Read-only copies of the pad geometry, for sysctl. */
static int imt_ro_xmax, imt_ro_ymax, imt_ro_upmm;

static struct sysctllog *imt_sysctllog;
static struct imt_softc *imt_instance;	/* for the live mode toggle */


static const struct wsmouse_accessops imt_accessops = {
	imt_enable,
	imt_ioctl,
	imt_disable,
};

CFATTACH_DECL2_NEW(imt, sizeof(struct imt_softc), imt_match, imt_attach,
    imt_detach, NULL, NULL, imt_childdet);

/*
 * Return the physical length of the axis described by H in micrometres, or
 * 0 if the descriptor does not give a length.
 */
static int
imt_axis_um(const struct hid_item *h)
{
	int64_t len;
	int e;

	len = (int64_t)h->physical_maximum - h->physical_minimum;
	if (len <= 0 || (h->unit & ~0xffU) != 0 || ((h->unit >> 4) & 0xf) != 1)
		return 0;
	switch (h->unit & 0xf) {
	case 1:				/* SI linear: centimetres */
		len *= 10000;
		break;
	case 3:				/* English linear: inches */
		len *= 25400;
		break;
	default:
		return 0;
	}
	/* The exponent is a signed four-bit value. */
	e = (int)(h->unit_exponent & 0xf);
	if (e > 7)
		e -= 16;
	for (; e < 0; e++)
		len /= 10;
	for (; e > 0; e--)
		len *= 10;
	if (len <= 0 || len > 1000000)
		return 0;
	return (int)len;
}

/*
 * Collect the per-contact item locations for one input report.  A Precision
 * Touchpad report is a repeating series of finger collections; each Tip
 * Switch starts a new one.
 *
 * Confidence comes before Tip Switch in the sample descriptor of Microsoft.
 * A Confidence item without a Tip Switch before it in the same collection is
 * therefore kept for the next contact.
 */
static int
imt_parse_input(struct imt_softc *sc, const void *desc, int dlen, uint8_t repid)
{
	struct imt_contact *c = NULL;
	struct hid_location pending_conf;
	struct hid_data *hd;
	struct hid_item h;
	bool have_pending = false, fresh = true;
	int nslots = 0, xum = 0, xrange, yrange;

	memset(&pending_conf, 0, sizeof(pending_conf));
	hd = hid_start_parse(desc, dlen, hid_input);
	if (hd == NULL)
		return 0;
	while (hid_get_item(hd, &h)) {
		if (h.kind == hid_collection || h.kind == hid_endcollection) {
			/* The next items do not belong to the current contact. */
			fresh = true;
			have_pending = false;
			continue;
		}
		if (h.kind != hid_input || h.report_ID != repid)
			continue;
		/* Padding carries stale usage labels; see imt_scan_features. */
		if ((h.flags & HIO_CONST) != 0)
			continue;
		switch (h.usage) {
		case HID_USAGE2(HUP_DIGITIZERS, HUD_TIP_SWITCH):
			if (nslots < IMT_MAX_CONTACTS) {
				c = &sc->sc_contacts[nslots++];
				c->loc_tip = h.loc;
				c->valid = true;
				if (have_pending) {
					c->loc_conf = pending_conf;
					c->have_conf = true;
					have_pending = false;
				}
				fresh = false;
			} else {
				c = NULL;
			}
			break;
		case HID_USAGE2(HUP_DIGITIZERS, HUD_CONFIDENCE):
			if (c != NULL && !fresh && !c->have_conf) {
				c->loc_conf = h.loc;
				c->have_conf = true;
			} else {
				pending_conf = h.loc;
				have_pending = true;
			}
			break;
		case HID_USAGE2(HUP_DIGITIZERS, HUD_CONTACTID):
			if (c != NULL)
				c->loc_id = h.loc;
			break;
		case HID_USAGE2(HUP_GENERIC_DESKTOP, HUG_X):
			if (c != NULL)
				c->loc_x = h.loc;
			if (c == &sc->sc_contacts[0]) {
				sc->sc_xmin = h.logical_minimum;
				sc->sc_xmax = h.logical_maximum;
				xum = imt_axis_um(&h);
			}
			break;
		case HID_USAGE2(HUP_GENERIC_DESKTOP, HUG_Y):
			if (c != NULL)
				c->loc_y = h.loc;
			if (c == &sc->sc_contacts[0]) {
				sc->sc_ymin = h.logical_minimum;
				sc->sc_ymax = h.logical_maximum;
			}
			break;
		case HID_USAGE2(HUP_DIGITIZERS, HUD_CONTACTCOUNT):
			sc->sc_loc_count = h.loc;
			break;
		case IMT_USAGE_SCANTIME:
			sc->sc_loc_scantime = h.loc;
			sc->sc_have_scantime = true;
			break;
		case HID_USAGE2(HUP_BUTTON, 1):
			sc->sc_loc_btn = h.loc;
			sc->sc_have_btn = true;
			break;
		default:
			break;
		}
	}
	hid_end_parse(hd);

	sc->sc_nslots = nslots;
	sc->sc_have_conf = nslots > 0 && sc->sc_contacts[0].have_conf;

	/*
	 * The gesture distances in mm are converted to pad units with this
	 * resolution.  A pad without a physical size is assumed to be
	 * IMT_DEFAULT_WIDTH_MM wide.
	 */
	xrange = sc->sc_xmax - sc->sc_xmin;
	yrange = sc->sc_ymax - sc->sc_ymin;
	if (xum > 0 && xrange > 0)
		sc->sc_upmm = (int)((int64_t)xrange * 1000 / xum);
	else
		sc->sc_upmm = xrange / IMT_DEFAULT_WIDTH_MM;
	if (sc->sc_upmm < 1)
		sc->sc_upmm = 1;
	if (yrange <= 0)
		sc->sc_ymin = sc->sc_ymax = 0;

	return nslots > 0 && sc->sc_loc_count.size > 0;
}

/* Find the feature report carrying Input Mode, which selects PTP mode. */
static int
imt_find_config(const void *desc, int dlen, int *ridp)
{
	struct hid_data *hd;
	struct hid_item h;
	int found = 0;

	hd = hid_start_parse(desc, dlen, hid_feature);
	if (hd == NULL)
		return 0;
	while (hid_get_item(hd, &h)) {
		if (h.kind == hid_feature &&
		    h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_INPUT_MODE)) {
			*ridp = h.report_ID;
			found = 1;
			break;
		}
	}
	hid_end_parse(hd);
	return found;
}

/*
 * Writing machdep.imt.ptp switches the pad NOW rather than at the next open.
 * The pad keeps its mode across a warm reboot, so without this a pad left in
 * Precision Touchpad mode stays silent no matter what the driver does next,
 * and the only way back is a full power cycle.
 */
static int
imt_sysctl_ptp(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int error, val;

	val = imt_ptp;
	node.sysctl_data = &val;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error != 0 || newp == NULL)
		return error;
	if (val != 0 && val != 1)
		return EINVAL;
	imt_ptp = val;
	/*
	 * Re-run the whole handshake, not just the mode write: the point of
	 * the toggle is to compare the two bring-ups.
	 */
	if (imt_instance != NULL)
		(void)imt_ptp_init(imt_instance);
	return 0;
}

static int
imt_sysctl_kick(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int val = 0, error;

	node.sysctl_data = &val;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (imt_instance == NULL)
		return ENXIO;

	(void)ihidev_kick((device_t)imt_instance->sc_hdev.sc_parent);
	(void)imt_ptp_init(imt_instance);
	return 0;
}

/*
 * Pointer and scroll sensitivity are a matter of taste, and the useful
 * values depend on the pad's resolution, so expose them rather than baking
 * them in: machdep.imt.motion_div, machdep.imt.scroll_div.
 */
static void
imt_sysctl_setup(void)
{
	const struct sysctlnode *node = NULL;

	if (imt_sysctllog != NULL)
		return;
	sysctl_createv(&imt_sysctllog, 0, NULL, &node, CTLFLAG_PERMANENT,
	    CTLTYPE_NODE, "imt", SYSCTL_DESCR("I2C precision touchpad"),
	    NULL, 0, NULL, 0, CTL_MACHDEP, CTL_CREATE, CTL_EOL);
	if (node == NULL)
		return;
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "motion_div",
	    SYSCTL_DESCR("pad units per pointer unit (higher = slower)"),
	    NULL, 0, &imt_motion_div, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "scroll_div",
	    SYSCTL_DESCR("pad units per scroll unit (higher = slower)"),
	    NULL, 0, &imt_scroll_div, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "ptp",
	    SYSCTL_DESCR("1 = Precision Touchpad mode, 0 = mouse mode; applied at once"),
	    imt_sysctl_ptp, 0, &imt_ptp, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "scroll_invert",
	    SYSCTL_DESCR("reverse the two-finger scroll direction"),
	    NULL, 0, &imt_scroll_invert, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "kick",
	    SYSCTL_DESCR("power on, reset and re-run the PTP handshake"),
	    imt_sysctl_kick, 0, NULL, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "debug",
	    SYSCTL_DESCR("1 = log scrolls and buttons, 2 = log every report"),
	    NULL, 0, &imt_debug, 0, CTL_CREATE, CTL_EOL);

	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "scroll_mode",
	    SYSCTL_DESCR("0 = wheel clicks, 1 = smooth scroll events"),
	    NULL, 0, &imt_scroll_mode, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "smooth_speed",
	    SYSCTL_DESCR("speed of smooth scrolling in percent"),
	    NULL, 0, &imt_smooth_speed, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "scroll_lock",
	    SYSCTL_DESCR("1 = lock a scroll to one axis, as libinput does"),
	    NULL, 0, &imt_scroll_lock, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "pinch",
	    SYSCTL_DESCR("1 = two fingers that move apart or together pinch"),
	    NULL, 0, &imt_pinch, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "tap",
	    SYSCTL_DESCR("1 = tap to click"),
	    NULL, 0, &imt_tap, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "drag",
	    SYSCTL_DESCR("1 = tap and drag, which delays single taps by tap_ms"),
	    NULL, 0, &imt_drag, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "tap_ms",
	    SYSCTL_DESCR("longest tap and tap and drag window in ms"),
	    NULL, 0, &imt_tap_ms, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "tap_move",
	    SYSCTL_DESCR("largest movement of a tap in pad units, 0 = 2 mm"),
	    NULL, 0, &imt_tap_move, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "palm",
	    SYSCTL_DESCR("1 = ignore contacts that the pad marks as palms"),
	    NULL, 0, &imt_palm, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "thumb",
	    SYSCTL_DESCR("1 = ignore thumbs resting in the bottom zone"),
	    NULL, 0, &imt_thumb, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "thumb_zone",
	    SYSCTL_DESCR("height of the bottom zone in percent, 1 to 99"),
	    NULL, 0, &imt_thumb_zone, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "thumb_move",
	    SYSCTL_DESCR("movement that makes a thumb a finger, 0 = 5 mm"),
	    NULL, 0, &imt_thumb_move, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "dwt",
	    SYSCTL_DESCR("1 = ignore touches that start while typing"),
	    NULL, 0, &imt_dwt, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "dwt_ms",
	    SYSCTL_DESCR("typing window after a key press in ms"),
	    NULL, 0, &imt_dwt_ms, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "clickfinger",
	    SYSCTL_DESCR("1 = 1, 2, 3 fingers click left, right, middle"),
	    NULL, 0, &imt_clickfinger, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_INT, "xmax",
	    SYSCTL_DESCR("logical maximum of X"),
	    NULL, 0, &imt_ro_xmax, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_INT, "ymax",
	    SYSCTL_DESCR("logical maximum of Y"),
	    NULL, 0, &imt_ro_ymax, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&imt_sysctllog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_INT, "upmm",
	    SYSCTL_DESCR("pad units per mm"),
	    NULL, 0, &imt_ro_upmm, 0, CTL_CREATE, CTL_EOL);
}

/*
 * hid(9) can read a field out of a report but not write one, and the
 * configuration reports pack several unrelated switches into shared bytes, so
 * they have to be modified in place rather than rebuilt from zeroes.  Bit
 * order matches hid_get_udata(): little-endian from loc->pos.
 */
static void
imt_put_udata(uint8_t *buf, const struct hid_location *loc, u_long val)
{
	u_int i, bit;

	if (loc->size == 0 || loc->size > 32)
		return;
	for (i = 0; i < loc->size; i++) {
		bit = loc->pos + i;
		if (val & (1UL << i))
			buf[bit / 8] |= 1 << (bit % 8);
		else
			buf[bit / 8] &= ~(1 << (bit % 8));
	}
}

/*
 * Read-modify-write fields of a feature report, verifying the result.
 *
 * Reading first matters: zeroing the bytes we do not own would clear whatever
 * else shares the report, and Surface and Button Switch share one.  A failed
 * read is therefore fatal rather than an excuse to write zeroes - doing that
 * would clear the field written by the previous call.  Both fields are set in
 * one read-modify-write for the same reason.
 */
static int
imt_set_fields(struct imt_softc *sc, int rid,
    const struct hid_location *loc1, u_long val1,
    const struct hid_location *loc2, u_long val2, bool complete,
    const char *what)
{
	device_t parent = (device_t)sc->sc_hdev.sc_parent;
	uint8_t rep[32];
	int len, err = 0;

	len = hid_report_size(sc->sc_desc, sc->sc_dlen, hid_feature, rid);
	if (len <= 0 || len > (int)sizeof(rep)) {
		printf("imt: %s: rid %d has implausible length %d\n", what,
		    rid, len);
		return EINVAL;
	}

	memset(rep, 0, sizeof(rep));
	if (ihidev_get_report(parent, hid_feature, rid, rep, len) != 0) {
		/*
		 * This pad refuses GET_REPORT on its configuration reports.
		 * Starting from zeroes is only safe when this one write
		 * covers every writable field of the report, which is why
		 * both switches are set together; otherwise skip the write
		 * rather than clear a field belonging to someone else.
		 */
		if (!complete) {
			if (imt_debug)
				printf("imt: %s: rid %d unreadable, "
				    "skipping\n", what, rid);
			return 0;
		}
		if (imt_debug)
			printf("imt: %s: rid %d unreadable, writing from "
			    "zeroes\n", what, rid);
		memset(rep, 0, sizeof(rep));
	}
	if (loc1 != NULL)
		imt_put_udata(rep, loc1, val1);
	if (loc2 != NULL)
		imt_put_udata(rep, loc2, val2);
	err = ihidev_set_report(parent, hid_feature, rid, rep, len);

	/*
	 * Report what the field actually became where the device allows it to
	 * be read, and say so plainly when it does not, rather than echoing
	 * the value we asked for and calling that confirmation.
	 */
	{
		uint8_t back[32];

		if (err != 0)
			printf("imt: %s: writing rid %d failed (%d)\n", what,
			    rid, err);
		if (!imt_debug)
			return err;

		memset(back, 0, sizeof(back));
		if (ihidev_get_report(parent, hid_feature, rid, back, len) == 0)
			printf("imt: %s rid %d -> err %d, now %lu/%lu "
			    "(raw %02x %02x)\n", what, rid, err,
			    loc1 != NULL ? hid_get_udata(back, loc1) : 0,
			    loc2 != NULL ? hid_get_udata(back, loc2) : 0,
			    back[0], back[1]);
		else
			printf("imt: %s rid %d -> err %d, wrote %02x %02x "
			    "(unverifiable, not readable)\n", what, rid, err,
			    rep[0], rep[1]);
	}
	return err;
}

/*
 * Log every feature field the pad advertises and remember the ones the
 * Precision Touchpad handshake needs.  The logging is the point as much as
 * the lookup: which of these reports the device actually implements is the
 * open question, and guessing report IDs is what went wrong before.
 */
static void
imt_scan_features(struct imt_softc *sc, const void *desc, int dlen)
{
	struct hid_data *hd;
	struct hid_item h;
	int last_rid = -1;
	uint32_t last_usage = 0xffffffff;

	sc->sc_cert_rid = -1;
	sc->sc_contactmax_rid = -1;
	sc->sc_surface_rid = -1;
	sc->sc_button_rid = -1;
	sc->sc_latency_rid = -1;

	hd = hid_start_parse(desc, dlen, hid_feature);
	if (hd == NULL)
		return;
	while (hid_get_item(hd, &h)) {
		/*
		 * Skip constant (padding) items.  NetBSD's parser keeps the
		 * usage array after an item ends, so constant padding that
		 * declares no usage of its own comes back labelled with the
		 * *previous* field's usage.  Report 5 on this pad really does
		 * look like
		 *
		 *   usage 0x000d0057 pos 0   <- Surface Switch
		 *   usage 0x000d0058 pos 1   <- Button Switch
		 *   usage 0x000d0057 pos 2   <- padding, stale label
		 *   usage 0x000d0058 pos 3   <- padding, stale label
		 *
		 * so a scanner that takes the last match writes bits 2 and 3
		 * and leaves the two real enable bits clear.  Those switches
		 * gate which inputs raise an interrupt, which is exactly why
		 * the pad worked in mouse mode and went silent in Precision
		 * Touchpad mode.
		 */
		if (h.kind != hid_feature || (h.flags & HIO_CONST) != 0)
			continue;
		/*
		 * The certification blob is hundreds of single-byte fields;
		 * log one line per (report, usage) run instead of per byte.
		 */
		if (h.report_ID != last_rid || h.usage != last_usage) {
				if (imt_debug > 1)
				printf("imt: feature rid %d usage 0x%08x "
				    "pos %u size %u flags 0x%x\n",
				    h.report_ID, h.usage, h.loc.pos,
				    h.loc.size, h.flags);
			last_rid = h.report_ID;
			last_usage = h.usage;
		}
		switch (h.usage) {
		case IMT_USAGE_CERT:
			/*
			 * Only the report that *opens* with the blob usage is
			 * the certification report; the usage also appears
			 * mid-report elsewhere.  This is the same test Linux
			 * makes with usage_index == 0, and taking the first
			 * match in parse order instead picked a four-byte
			 * report that returned different garbage on each read.
			 */
			if (h.loc.pos == 0)
				sc->sc_cert_rid = h.report_ID;
			break;
		case IMT_USAGE_CONTACTMAX:
			sc->sc_contactmax_rid = h.report_ID;
			break;
		case IMT_USAGE_SURFACE_SW:
			if (sc->sc_surface_rid < 0) {
				sc->sc_surface_rid = h.report_ID;
				sc->sc_loc_surface = h.loc;
			}
			break;
		case IMT_USAGE_BUTTON_SW:
			if (sc->sc_button_rid < 0) {
				sc->sc_button_rid = h.report_ID;
				sc->sc_loc_button = h.loc;
			}
			break;
		case IMT_USAGE_LATENCY:
			if (sc->sc_latency_rid < 0) {
				sc->sc_latency_rid = h.report_ID;
				sc->sc_loc_latency = h.loc;
			}
			break;
		default:
			break;
		}
	}
	hid_end_parse(hd);
}

/*
 * The full Precision Touchpad bring-up, in the order Windows performs it.
 * Setting Input Mode alone left this pad in a state where it acknowledged
 * the mode and then reported nothing at all, so the steps around it are the
 * candidates for whatever it is waiting on.
 */
static int
imt_ptp_init(struct imt_softc *sc)
{
	device_t parent = (device_t)sc->sc_hdev.sc_parent;
	uint8_t blob[512];
	int len, err = 0;

	/*
	 * Read the vendor certification blob.  Linux does this with the
	 * comment "retrieve the Win8 blob once to enable some devices" and
	 * discards the contents; the read itself is the operation.
	 */
	if (sc->sc_cert_rid >= 0) {
		len = hid_report_size(sc->sc_desc, sc->sc_dlen, hid_feature,
		    sc->sc_cert_rid);
		if (len > (int)sizeof(blob))
			len = (int)sizeof(blob);
		if (len > 0) {
			memset(blob, 0, sizeof(blob));
			err = ihidev_get_report(parent, hid_feature,
			    sc->sc_cert_rid, blob, len);
			if (imt_debug)
			printf("imt: cert blob rid %d len %d -> err %d, "
			    "%02x %02x %02x %02x\n", sc->sc_cert_rid, len,
			    err, blob[0], blob[1], blob[2], blob[3]);
		}
	} else
		printf("imt: no certification report in descriptor\n");

	/*
	 * Linux reads Contact Max as a feature too.  Its value is not used
	 * here (the slot count comes from the input report), but the read is
	 * part of the sequence a Windows host performs.
	 */
	if (sc->sc_contactmax_rid >= 0) {
		len = hid_report_size(sc->sc_desc, sc->sc_dlen, hid_feature,
		    sc->sc_contactmax_rid);
		if (len > 0 && len <= (int)sizeof(blob)) {
			memset(blob, 0, sizeof(blob));
			err = ihidev_get_report(parent, hid_feature,
			    sc->sc_contactmax_rid, blob, len);
			if (imt_debug)
				printf("imt: contact max rid %d -> err %d, %02x %02x\n",
			    sc->sc_contactmax_rid, err, blob[0], blob[1]);
		}
	}

	/*
	 * Surface and button reporting.  These gate which inputs raise an
	 * interrupt, so getting them wrong looks exactly like a dead pad.
	 */
	if (sc->sc_surface_rid >= 0 &&
	    sc->sc_surface_rid == sc->sc_button_rid)
		(void)imt_set_fields(sc, sc->sc_surface_rid,
		    &sc->sc_loc_surface, 1, &sc->sc_loc_button, 1, true,
		    "surface+button switch");
	else {
		if (sc->sc_surface_rid >= 0)
			(void)imt_set_fields(sc, sc->sc_surface_rid,
			    &sc->sc_loc_surface, 1, NULL, 0, false,
			    "surface switch");
		if (sc->sc_button_rid >= 0)
			(void)imt_set_fields(sc, sc->sc_button_rid,
			    &sc->sc_loc_button, 1, NULL, 0, false,
			    "button switch");
	}
	/*
	 * Setting Input Mode is the step that matters most, so press on even
	 * if the switches could not be written.
	 */

	err = imt_set_mode(sc, imt_ptp ? IMT_INPUT_MODE_PTP :
	    IMT_INPUT_MODE_MOUSE);

	/* Normal latency, not the high-latency power saving mode. */
	/*
	 * Normal latency is the power-on default, and report 7 also carries
	 * Button Type, which is not ours to overwrite, so this is skipped
	 * rather than forced when the report cannot be read back.
	 */
	if (sc->sc_latency_rid >= 0)
		(void)imt_set_fields(sc, sc->sc_latency_rid,
		    &sc->sc_loc_latency, 0, NULL, 0, false, "latency mode");

	return err;
}

/*
 * ihidev resets the device on resume, and a host-initiated reset discards
 * the selected input mode, so the handshake has to be redone.
 */
static bool
imt_resume(device_t self, const pmf_qual_t *qual)
{
	struct imt_softc *sc = device_private(self);

	/* The next suspend and resume tries again, as the device stays in use. */
	if (sc->sc_enabled && imt_ptp_init(sc) != 0)
		aprint_error_dev(self,
		    "failed to restore the Precision Touchpad mode\n");
	return true;
}

/*
 * Put the pad into Precision Touchpad mode.  This must be redone every time
 * the device is opened, not only at attach: the pad is reset when ihidev
 * brings it up, and a mode set before that is forgotten, leaving it in
 * mouse-emulation mode where the multitouch report is never sent at all.
 */
static int
imt_set_mode(struct imt_softc *sc, uint8_t want)
{
	uint8_t rep[8];
	int len, err = 0;

	/*
	 * Send the whole feature report, not a single byte.  The report is
	 * "input mode" plus a device index, and a short write is accepted
	 * without complaint while leaving the pad in mouse-emulation mode,
	 * so the multitouch report never arrives.
	 */
	len = sc->sc_cfg_size;
	if (len <= 0 || len > (int)sizeof(rep))
		len = 2;
	memset(rep, 0, sizeof(rep));
	rep[0] = want;

	err = ihidev_set_report((device_t)sc->sc_hdev.sc_parent, hid_feature,
	    sc->sc_cfg_rid, rep, len);
	if (imt_debug)
		printf("imt: set input mode rid %d len %d -> %d (err %d)\n",
	    sc->sc_cfg_rid, len, rep[0], err);

	/*
	 * Read the mode back.  A SET_REPORT that the pad NAKs internally
	 * still returns success here, so the write returning 0 is not
	 * evidence that the pad actually changed mode.
	 */
	if (imt_debug) {
		memset(rep, 0, sizeof(rep));
		if (ihidev_get_report((device_t)sc->sc_hdev.sc_parent,
		    hid_feature, sc->sc_cfg_rid, rep, len) == 0)
			printf("imt: input mode reads back %d %d\n", rep[0],
			    rep[1]);
		else
			printf("imt: input mode readback failed\n");
	}

	return err;
}

static int
imt_match(device_t parent, cfdata_t match, void *aux)
{
	struct ihidev_attach_arg *iha = aux;
	struct hid_data *hd;
	struct hid_item h;
	void *desc;
	int size, rid, cfg;
	bool tip = false, cid = false, x = false, y = false;

	ihidev_get_report_desc(iha->parent, &desc, &size);
	rid = iha->reportid;

	/*
	 * Claim only a real Precision Touchpad input report: contact id and
	 * tip switch together are what distinguish it from the plain mouse
	 * report that ims(4) takes.  Also require the Input Mode feature
	 * report, without which the pad cannot be switched into this mode.
	 */
	hd = hid_start_parse(desc, size, hid_input);
	if (hd == NULL)
		return IMATCH_NONE;
	while (hid_get_item(hd, &h)) {
		if (h.kind != hid_input || h.report_ID != rid)
			continue;
		if (h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_TIP_SWITCH))
			tip = true;
		else if (h.usage == HID_USAGE2(HUP_DIGITIZERS, HUD_CONTACTID))
			cid = true;
		else if (h.usage == HID_USAGE2(HUP_GENERIC_DESKTOP, HUG_X))
			x = true;
		else if (h.usage == HID_USAGE2(HUP_GENERIC_DESKTOP, HUG_Y))
			y = true;
	}
	hid_end_parse(hd);

	cfg = -1;
	(void)imt_find_config(desc, size, &cfg);
	if (imt_debug)
		if (imt_debug > 1)
		printf("imt: rid %d: tip=%d cid=%d x=%d y=%d cfg_rid=%d\n",
		    rid, tip, cid, x, y, cfg);

	if (!(tip && cid && x && y))
		return IMATCH_NONE;
	if (cfg < 0)
		return IMATCH_NONE;

	/* Outrank ims(4), which reports IMATCH_IFACECLASS. */
	return IMATCH_IFACECLASS_IFACESUBCLASS;
}

static void
imt_attach(device_t parent, device_t self, void *aux)
{
	struct imt_softc *sc = device_private(self);
	struct ihidev_attach_arg *iha = aux;
	struct wsmousedev_attach_args a;
	void *desc;
	int size, repid;

	sc->sc_hdev.sc_idev = self;
	sc->sc_hdev.sc_intr = imt_intr;
	sc->sc_hdev.sc_parent = iha->parent;
	sc->sc_hdev.sc_report_id = iha->reportid;

	/* Set up first, so that detach can tear down after any early return. */
	mutex_init(&sc->sc_glock, MUTEX_DEFAULT, IPL_TTY);
	callout_init(&sc->sc_tap_ch, CALLOUT_MPSAFE);
	callout_setfunc(&sc->sc_tap_ch, imt_tap_timeout, sc);
	imtg_init(&sc->sc_gs);

	ihidev_get_report_desc(iha->parent, &desc, &size);
	sc->sc_desc = desc;
	sc->sc_dlen = size;
	repid = iha->reportid;
	sc->sc_hdev.sc_isize = hid_report_size(desc, size, hid_input, repid);
	sc->sc_hdev.sc_osize = hid_report_size(desc, size, hid_output, repid);
	sc->sc_hdev.sc_fsize = hid_report_size(desc, size, hid_feature, repid);

	if (!imt_parse_input(sc, desc, size, repid)) {
		aprint_error_dev(self, "could not parse touchpad report\n");
		return;
	}
	if (!imt_find_config(desc, size, &sc->sc_cfg_rid)) {
		aprint_error_dev(self, "no Input Mode report\n");
		return;
	}
	sc->sc_cfg_size = hid_report_size(desc, size, hid_feature,
	    sc->sc_cfg_rid);
	imt_scan_features(sc, desc, size);
	if (imt_debug)
		printf("imt: input report %d size %d, config report %d size %d\n",
		    repid, sc->sc_hdev.sc_isize, sc->sc_cfg_rid,
		    sc->sc_cfg_size);

	aprint_normal(": %d contacts%s%s, two-finger scrolling\n",
	    sc->sc_nslots, sc->sc_have_btn ? ", clickpad" : "",
	    sc->sc_have_conf ? ", palm detection" : "");
	aprint_verbose_dev(self, "x %d to %d, y %d to %d, %d units/mm\n",
	    sc->sc_xmin, sc->sc_xmax, sc->sc_ymin, sc->sc_ymax, sc->sc_upmm);

	if (!pmf_device_register(self, NULL, imt_resume))
		aprint_error_dev(self, "couldn't establish power handler\n");

	imt_instance = sc;
	imt_ro_xmax = sc->sc_xmax;
	imt_ro_ymax = sc->sc_ymax;
	imt_ro_upmm = sc->sc_upmm;
	imt_sysctl_setup();

	a.accessops = &imt_accessops;
	a.accesscookie = sc;
	sc->sc_wsmousedev = config_found(self, &a, wsmousedevprint, CFARGS_NONE);
}

static int
imt_detach(device_t self, int flags)
{
	struct imt_softc *sc = device_private(self);
	int error;

	error = config_detach_children(self, flags);
	if (error != 0)
		return error;

	pmf_device_deregister(self);
	callout_halt(&sc->sc_tap_ch, NULL);
	callout_destroy(&sc->sc_tap_ch);
	mutex_destroy(&sc->sc_glock);
	if (imt_instance == sc)
		imt_instance = NULL;
	return 0;
}

static void
imt_childdet(device_t self, device_t child)
{
	struct imt_softc *sc = device_private(self);

	KASSERT(sc->sc_wsmousedev == child);
	imt_disable(sc);
	sc->sc_wsmousedev = NULL;
}

/* Return the uptime in milliseconds.  The value wraps after 49 days. */
static unsigned int
imt_now_ms(void)
{
	struct timeval tv;

	microuptime(&tv);
	return (unsigned int)tv.tv_sec * 1000U +
	    (unsigned int)(tv.tv_usec / 1000);
}

/*
 * Return the time of the last key press on the clock of imt_now_ms().  NOW
 * is the current value of that clock.  A key press older than a minute is
 * reported as one minute old.
 */
static unsigned int
imt_last_key_ms(unsigned int now)
{
	u_int age;

	age = (u_int)getticks() - (u_int)wskbd_last_key_ticks;
	if (age > (u_int)(60 * hz))
		age = (u_int)(60 * hz);
	return now - age * 1000U / (u_int)hz;
}

/* Fill CFG from the sysctl values and the pad geometry of SC. */
static void
imt_config(const struct imt_softc *sc, struct imtg_config *cfg)
{
	int zone, yrange;

	cfg->tap = imt_tap != 0;
	cfg->drag = imt_drag != 0;
	cfg->tap_ms = imt_tap_ms;
	cfg->tap_move = imt_tap_move > 0 ? imt_tap_move :
	    IMT_TAP_MOVE_MM * sc->sc_upmm;
	cfg->palm = imt_palm != 0;
	cfg->thumb = imt_thumb != 0;
	cfg->thumb_move = imt_thumb_move > 0 ? imt_thumb_move :
	    IMT_THUMB_MOVE_MM * sc->sc_upmm;
	cfg->dwt = imt_dwt != 0;
	cfg->dwt_ms = imt_dwt_ms;
	cfg->clickfinger = imt_clickfinger != 0;
	cfg->jump_limit = IMT_JUMP_LIMIT;
	cfg->scroll_lock = imt_scroll_lock != 0;
	cfg->pinch = imt_pinch != 0;
	cfg->upmm = sc->sc_upmm;

	/* A thumb_y of 0 switches the bottom zone off. */
	zone = imt_thumb_zone;
	yrange = sc->sc_ymax - sc->sc_ymin;
	if (zone > 0 && zone < 100 && yrange > 0)
		cfg->thumb_y = sc->sc_ymin + yrange * (100 - zone) / 100;
	else
		cfg->thumb_y = 0;
}

/*
 * Arm or stop the tap callout for the timer actions in OUT.  sc_glock must
 * be held, so that the callout matches the state of the engine.
 */
static void
imt_apply_timers(struct imt_softc *sc, const struct imtg_out *out)
{
	const struct imtg_action *a;
	int i;

	KASSERT(mutex_owned(&sc->sc_glock));
	for (i = 0; i < out->n; i++) {
		a = &out->act[i];
		if (a->type == IMTG_ACT_TIMER)
			/* The callout gets one more tick, as mstohz() rounds down. */
			callout_schedule(&sc->sc_tap_ch, mstohz(a->ms) + 1);
		else if (a->type == IMTG_ACT_TIMER_CANCEL)
			callout_stop(&sc->sc_tap_ch);
	}
}

/* Send the two-finger scroll motion DX, DY in pad units. */
static void
imt_scroll(struct imt_softc *sc, u_int btn, int dx, int dy)
{
	int z = 0, w = 0, sx, sy, num, den, speed;

	if (imt_scroll_invert) {
		dx = -dx;
		dy = -dy;
	}

	if (imt_scroll_mode == 0) {
		/*
		 * Wheel clicks.  Accumulate the remainder so a slow drag
		 * still scrolls instead of being truncated away on every
		 * frame.
		 */
		sc->sc_acc_y += dy;
		sc->sc_acc_x += dx;
		if (imt_scroll_div > 0) {
			z = sc->sc_acc_y / imt_scroll_div;
			w = sc->sc_acc_x / imt_scroll_div;
			sc->sc_acc_y -= z * imt_scroll_div;
			sc->sc_acc_x -= w * imt_scroll_div;
		}
		if (z != 0 || w != 0) {
			if (imt_debug)
				printf("imt: scroll z=%d w=%d\n", z, w);
			wsmouse_input(sc->sc_wsmousedev, btn, 0, 0, z, w,
			    WSMOUSE_INPUT_DELTA);
		}
		return;
	}

	/* Smooth scrolling in tenths of a libinput scroll unit. */
	speed = imt_smooth_speed;
	if (speed < 1)
		speed = 1;
	if (speed > 1000)
		speed = 1000;
	num = IMT_SMOOTH_PER_MM * speed;
	den = sc->sc_upmm * 100;
	sc->sc_sacc_x += dx * num;
	sc->sc_sacc_y += dy * num;
	sx = sc->sc_sacc_x / den;
	sy = sc->sc_sacc_y / den;
	sc->sc_sacc_x -= sx * den;
	sc->sc_sacc_y -= sy * den;
	if (sx == 0 && sy == 0)
		return;
	if (sx > IMT_SMOOTH_MAX)
		sx = IMT_SMOOTH_MAX;
	if (sx < -IMT_SMOOTH_MAX)
		sx = -IMT_SMOOTH_MAX;
	if (sy > IMT_SMOOTH_MAX)
		sy = IMT_SMOOTH_MAX;
	if (sy < -IMT_SMOOTH_MAX)
		sy = -IMT_SMOOTH_MAX;
	if (imt_debug)
		printf("imt: smooth scroll x=%d y=%d\n", sx, sy);
	wsmouse_precision_scroll(sc->sc_wsmousedev, sx, sy);
	sc->sc_smooth_sent = true;
}

/* End a two-finger scroll. */
static void
imt_scroll_stop(struct imt_softc *sc)
{

	sc->sc_acc_x = sc->sc_acc_y = 0;
	sc->sc_sacc_x = sc->sc_sacc_y = 0;
	if (!sc->sc_smooth_sent)
		return;
	if (imt_debug)
		printf("imt: scroll stop\n");
	wsmouse_precision_scroll_stop(sc->sc_wsmousedev);
	sc->sc_smooth_sent = false;
}

/*
 * Divide the motion *DXP, *DYP in pad units by motion_div.  The remainders
 * are kept in *ACCXP and *ACCYP.  Without them, a slow finger that moves
 * less than motion_div units per frame does not move at all.
 */
static void
imt_motion_scale(int *accxp, int *accyp, int *dxp, int *dyp)
{
	int div = imt_motion_div;

	if (div <= 1)
		return;
	*accxp += *dxp;
	*accyp += *dyp;
	*dxp = *accxp / div;
	*dyp = *accyp / div;
	*accxp -= *dxp * div;
	*accyp -= *dyp * div;
}

/*
 * Turn the actions in OUT into wsmouse calls.  The caller must not hold
 * sc_glock.
 */
static void
imt_apply(struct imt_softc *sc, const struct imtg_out *out)
{
	const struct imtg_action *a;
	int i, s, dx, dy;

	s = spltty();
	for (i = 0; i < out->n; i++) {
		a = &out->act[i];
		switch (a->type) {
		case IMTG_ACT_MOTION:
			dx = a->dx;
			dy = a->dy;
			imt_motion_scale(&sc->sc_macc_x, &sc->sc_macc_y, &dx,
			    &dy);
			if (dx == 0 && dy == 0)
				break;
			/*
			 * The Y axis of wsmouse grows upward.  The Y axis of
			 * the pad grows downward.
			 */
			wsmouse_input(sc->sc_wsmousedev, a->buttons, dx, -dy,
			    0, 0, WSMOUSE_INPUT_DELTA);
			break;
		case IMTG_ACT_BUTTONS:
			if (imt_debug)
				printf("imt: buttons 0x%x\n", a->buttons);
			wsmouse_input(sc->sc_wsmousedev, a->buttons, 0, 0,
			    0, 0, WSMOUSE_INPUT_DELTA);
			break;
		case IMTG_ACT_SCROLL:
			imt_scroll(sc, a->buttons, a->dx, a->dy);
			break;
		case IMTG_ACT_SCROLL_STOP:
			imt_scroll_stop(sc);
			break;
		case IMTG_ACT_PINCH_BEGIN:
			if (imt_debug)
				printf("imt: pinch begin %d,%d\n", a->sx, a->sy);
			sc->sc_pacc_x = sc->sc_pacc_y = 0;
			wsmouse_pinch_begin(sc->sc_wsmousedev, 2, a->sx,
			    -a->sy);
			break;
		case IMTG_ACT_PINCH:
			/* The pinch motion has the units of pointer motion. */
			dx = a->dx;
			dy = a->dy;
			imt_motion_scale(&sc->sc_pacc_x, &sc->sc_pacc_y, &dx,
			    &dy);
			wsmouse_pinch_update(sc->sc_wsmousedev, dx, -dy, a->sx,
			    -a->sy);
			break;
		case IMTG_ACT_PINCH_END:
			if (imt_debug)
				printf("imt: pinch end\n");
			wsmouse_pinch_end(sc->sc_wsmousedev);
			break;
		default:
			break;
		}
	}
	splx(s);

	if (out->dropped != 0 && imt_debug)
		printf("imt: %d gesture actions dropped\n", out->dropped);
}

/* Feed the assembled frame and the button state BTN to the engine. */
static void
imt_frame(struct imt_softc *sc, uint32_t btn)
{
	struct imtg_contact c[IMT_MAX_CONTACTS];
	struct imtg_config cfg;
	struct imtg_out out;
	unsigned int now, key;
	int i;

	/*
	 * Contact Count covers the whole frame regardless of the tip state.
	 * A record with the tip up is part of the frame and marks a lift.
	 */
	for (i = 0; i < sc->sc_frame_n; i++) {
		c[i].id = sc->sc_frame[i].id;
		c[i].tip = sc->sc_frame[i].tip;
		c[i].confidence = sc->sc_frame[i].conf;
		c[i].x = sc->sc_frame[i].x;
		c[i].y = sc->sc_frame[i].y;
	}

	if (imt_debug > 1 && sc->sc_traced < 60) {
		sc->sc_traced++;
		printf("imt: frame n=%d btn=%u", sc->sc_frame_n, btn);
		for (i = 0; i < sc->sc_frame_n; i++)
			printf(" [id %d tip %d conf %d %d,%d]", c[i].id,
			    c[i].tip, c[i].confidence, c[i].x, c[i].y);
		printf("\n");
	}

	imt_config(sc, &cfg);
	now = imt_now_ms();
	key = imt_last_key_ms(now);

	mutex_enter(&sc->sc_glock);
	if (!sc->sc_enabled) {
		mutex_exit(&sc->sc_glock);
		return;
	}
	imtg_frame(&sc->sc_gs, &cfg, c, sc->sc_frame_n, btn != 0, now, key,
	    &out);
	imt_apply_timers(sc, &out);
	mutex_exit(&sc->sc_glock);

	imt_apply(sc, &out);
	sc->sc_prev_btn = btn;
}

/* Feed a button change that arrived without contacts to the engine. */
static void
imt_button(struct imt_softc *sc, uint32_t btn)
{
	struct imtg_config cfg;
	struct imtg_out out;

	imt_config(sc, &cfg);
	mutex_enter(&sc->sc_glock);
	if (!sc->sc_enabled) {
		mutex_exit(&sc->sc_glock);
		return;
	}
	imtg_button(&sc->sc_gs, &cfg, btn != 0, &out);
	imt_apply_timers(sc, &out);
	mutex_exit(&sc->sc_glock);

	imt_apply(sc, &out);
	sc->sc_prev_btn = btn;
}

/* The tap callout.  ARG is the softc. */
static void
imt_tap_timeout(void *arg)
{
	struct imt_softc *sc = arg;
	struct imtg_config cfg;
	struct imtg_out out;

	imt_config(sc, &cfg);
	mutex_enter(&sc->sc_glock);
	if (!sc->sc_enabled) {
		mutex_exit(&sc->sc_glock);
		return;
	}
	imtg_timeout(&sc->sc_gs, &cfg, imt_now_ms(), &out);
	imt_apply_timers(sc, &out);
	mutex_exit(&sc->sc_glock);

	imt_apply(sc, &out);
}

/*
 * Assemble a contact frame from one or more packets before acting on it.
 *
 * In hybrid reporting a packet carries as many contact records as fit in the
 * report - one, here - and the Contact Count appears only in the first packet
 * of a frame, with zero standing for "continuation".  Treating each packet as
 * a finished frame therefore sees two separate one-finger frames during a
 * two-finger gesture, and the scroll branch can never be reached no matter
 * how the sensitivity is tuned.
 */
static void
imt_intr(struct ihidev *addr, void *buf, u_int len)
{
	struct imt_softc *sc = (struct imt_softc *)addr;
	uint8_t *data = buf;
	struct imt_fcontact *f;
	uint32_t btn = 0;
	int i, cnt = 0;

	if (!sc->sc_enabled || sc->sc_wsmousedev == NULL)
		return;
	if (len < (u_int)sc->sc_hdev.sc_isize)
		return;

	if (sc->sc_have_btn && hid_get_udata(data, &sc->sc_loc_btn))
		btn = 1;
	if (sc->sc_loc_count.size > 0)
		cnt = (int)hid_get_udata(data, &sc->sc_loc_count);
	if (sc->sc_have_scantime)
		sc->sc_scantime = (uint32_t)hid_get_udata(data,
		    &sc->sc_loc_scantime);

	if (imt_debug > 1 && sc->sc_traced < 60) {
		sc->sc_traced++;
		printf("imt: pkt cnt=%d scan=%u btn=%u slot0 tip=%lu id=%lu "
		    "x=%lu y=%lu\n", cnt, sc->sc_scantime, btn,
		    sc->sc_nslots > 0 ?
		    hid_get_udata(data, &sc->sc_contacts[0].loc_tip) : 0,
		    sc->sc_nslots > 0 ?
		    hid_get_udata(data, &sc->sc_contacts[0].loc_id) : 0,
		    sc->sc_nslots > 0 ?
		    hid_get_udata(data, &sc->sc_contacts[0].loc_x) : 0,
		    sc->sc_nslots > 0 ?
		    hid_get_udata(data, &sc->sc_contacts[0].loc_y) : 0);
	}

	if (cnt > 0) {
		/* First packet of a frame. */
		sc->sc_frame_expect = cnt;
		if (sc->sc_frame_expect > IMT_MAX_CONTACTS)
			sc->sc_frame_expect = IMT_MAX_CONTACTS;
		sc->sc_frame_n = 0;
	} else if (sc->sc_frame_expect == 0) {
		/* Physical clicks and releases can arrive without contacts. */
		if (btn != sc->sc_prev_btn)
			imt_button(sc, btn);
		return;
	}

	for (i = 0; i < sc->sc_nslots; i++) {
		if (!sc->sc_contacts[i].valid)
			continue;
		if (sc->sc_frame_n >= sc->sc_frame_expect)
			break;
		f = &sc->sc_frame[sc->sc_frame_n++];
		f->tip = hid_get_udata(data, &sc->sc_contacts[i].loc_tip) ?
		    1 : 0;
		f->id = sc->sc_contacts[i].loc_id.size > 0 ?
		    (int)hid_get_udata(data, &sc->sc_contacts[i].loc_id) : 0;
		f->x = (int)hid_get_udata(data, &sc->sc_contacts[i].loc_x);
		f->y = (int)hid_get_udata(data, &sc->sc_contacts[i].loc_y);
		/* Pads without Confidence report every contact as a finger. */
		f->conf = sc->sc_contacts[i].have_conf ?
		    (hid_get_udata(data, &sc->sc_contacts[i].loc_conf) ? 1 : 0) :
		    1;
	}

	if (sc->sc_frame_n < sc->sc_frame_expect)
		return;		/* wait for the rest of the frame */

	imt_frame(sc, btn);
	sc->sc_frame_n = 0;
	sc->sc_frame_expect = 0;
}

static int
imt_enable(void *v)
{
	struct imt_softc *sc = v;
	int error;

	if (sc->sc_enabled)
		return EBUSY;
	if ((error = ihidev_open(&sc->sc_hdev)) != 0) {
		if (imt_debug)
			printf("imt: ihidev_open failed %d\n", error);
		return error;
	}
	/*
	 * A pad that cannot be put into Precision Touchpad mode is of no use
	 * to this driver, and ims(4) still provides mouse mode, so report the
	 * failure rather than pretending to have opened successfully.
	 */
	if ((error = imt_ptp_init(sc)) != 0) {
		printf("imt: PTP initialisation failed (%d)\n", error);
		ihidev_close(&sc->sc_hdev);
		return error;
	}
	sc->sc_prev_btn = 0;
	sc->sc_frame_n = 0;
	sc->sc_frame_expect = 0;
	sc->sc_macc_x = sc->sc_macc_y = 0;
	sc->sc_pacc_x = sc->sc_pacc_y = 0;
	sc->sc_acc_x = sc->sc_acc_y = 0;
	sc->sc_sacc_x = sc->sc_sacc_y = 0;
	sc->sc_smooth_sent = false;
	mutex_enter(&sc->sc_glock);
	imtg_init(&sc->sc_gs);
	sc->sc_enabled = true;
	mutex_exit(&sc->sc_glock);
	return 0;
}

static void
imt_disable(void *v)
{
	struct imt_softc *sc = v;

	if (!sc->sc_enabled)
		return;
	/*
	 * The engine only arms the callout while sc_enabled is set and
	 * sc_glock is held, so the callout is idle after the halt.
	 */
	mutex_enter(&sc->sc_glock);
	sc->sc_enabled = false;
	mutex_exit(&sc->sc_glock);
	callout_halt(&sc->sc_tap_ch, NULL);
	ihidev_close(&sc->sc_hdev);
}

static int
imt_ioctl(void *v, u_long cmd, void *data, int flag, struct lwp *l)
{

	switch (cmd) {
	case WSMOUSEIO_GTYPE:
		*(u_int *)data = WSMOUSE_TYPE_TPANEL;
		return 0;
	default:
		return EPASSTHROUGH;
	}
}
