/*	$NetBSD$	*/

/*
 * The gesture engine of imt(4).  The interface is described in
 * imt_gesture.h.
 *
 * Every touch is classified on every frame:
 *
 *	ignored	A palm (confidence 0) or a touch that landed within dwt_ms
 *		of a key press.  The class lasts until the touch lifts.
 *	thumb	A touch that landed in the bottom zone and has not moved more
 *		than thumb_move.
 *	finger	Any other touch.
 *
 * The motion set contains the fingers and the thumbs.  A thumb is left out
 * of it if a finger is down that landed more than IMTG_THUMB_SETTLE ms
 * before or after the thumb.  Touches that land closer together are one
 * gesture.  Motion sets with one member move the pointer by the motion of
 * their centroid.  Motion sets with two members scroll or pinch.
 *
 * Two fingers start an undecided gesture.  The decision between a scroll and
 * a pinch is the one of tp_gesture_detect_motion_gestures() in libinput:
 *
 *	- Nothing is decided until one finger has moved 1 mm.
 *	- Fingers that are within 40 mm horizontally and 7 mm vertically of
 *	  each other scroll after 150 ms.
 *	- A finger that moves 4 mm while the other stays within 1.5 mm
 *	  scrolls.  libinput takes a still lower finger for a thumb here.
 *	  The engine has its own thumb detection and scrolls.
 *	- If both fingers have moved 1.5 mm, fingers that move in the same or
 *	  neighbouring directions scroll, and all others pinch.
 *
 * A scroll turns into a pinch if both fingers move 1.5 mm in directions
 * that are not the same or neighbouring within 300 ms after they came
 * down.  A pinch lasts until the fingers lift, so a pinch can also move the
 * centroid.  Clients such as Firefox pan by that motion.
 *
 * The travel before a scroll is decided is not sent, as in libinput.  The
 * axis lock is the one of tp_gesture_apply_scroll_constraints() in
 * libinput.  The engine keeps a decaying vector of the recent travel and
 * counts the time spent moving along each axis.  An axis is unlocked after
 * 100 ms of travel along it, and the other axis locks again if it had less
 * than 50 ms.  A diagonal vector longer than 5 mm unlocks both axes until
 * the fingers lift.  Before an axis is unlocked, the direction of the
 * vector decides.  The vector starts with the travel before the decision,
 * so that the direction of the first scroll action is known.  Clients such as
 * Firefox start a horizontal swipe if the first scroll action of a
 * gesture is mostly horizontal.
 *
 * The tap set is the motion set without the thumbs that have rested longer
 * than tap_ms.  A tap sequence starts if the tap set gains a member.  The
 * sequence ends if the tap set becomes empty.  The sequence is a tap if all
 * of these conditions are met:
 *
 *	- Every member lifted within tap_ms of joining.
 *	- No member moved more than tap_move.
 *	- No member left the tap set without lifting.
 *	- The physical button was not pressed.
 *
 * The number of fingers of the tap is the largest number of members that
 * were down at the same time.
 */

#include "imt_gesture.h"

/* The time that a timeout may come early, in ms. */
#define IMTG_TIMER_SLACK	15

/* Touches that land closer together than this many ms are one gesture. */
#define IMTG_THUMB_SETTLE	150

/*
 * The constants of the scroll axis lock in libinput.  The times are in ms.
 * The slopes |dy| / |dx| of 15, 30, 60 and 75 degrees are scaled by 100.
 */
#define IMTG_LOCK_ACTIVE	100	/* travel time that unlocks an axis */
#define IMTG_LOCK_INACTIVE	50	/* less travel time locks the axis */
#define IMTG_LOCK_TIMEOUT	100	/* longer pauses restart the vector */
#define IMTG_SLOPE_15		27
#define IMTG_SLOPE_30		57
#define IMTG_SLOPE_60		173
#define IMTG_SLOPE_75		373
#define IMTG_VEC_SCALE		16	/* the vector counts 1/16 pad units */

/*
 * The times of the decision between a scroll and a pinch in libinput, in
 * ms.  Close fingers scroll after IMTG_SWIPE_TIMEOUT.  A scroll can still
 * turn into a pinch until IMTG_PINCH_TIMEOUT.
 */
#define IMTG_SWIPE_TIMEOUT	150
#define IMTG_PINCH_TIMEOUT	300

/* The tangents of 4.5, 40.5, 49.5 and 85.5 degrees, scaled by 100000 */
#define IMTG_TAN_SCALE		100000LL
#define IMTG_TAN_4_5		7870LL
#define IMTG_TAN_40_5		85408LL
#define IMTG_TAN_49_5		117085LL
#define IMTG_TAN_85_5		1270620LL

static const struct imtg_state imtg_zero;

static int
imtg_abs(int v)
{

	return v < 0 ? -v : v;
}

/* Return the time from THEN to NOW in ms, negative if THEN is later. */
static int
imtg_since(unsigned int now, unsigned int then)
{

	return (int)(now - then);
}

/*
 * Append an action of kind TYPE to OUT.  The current button state of G is
 * stored in the action.
 */
static void
imtg_emit(const struct imtg_state *g, struct imtg_out *out, int type,
    int dx, int dy, int ms)
{
	struct imtg_action *a;

	if (out->n >= IMTG_MAX_ACTIONS) {
		out->dropped++;
		return;
	}
	a = &out->act[out->n++];
	a->type = type;
	a->dx = dx;
	a->dy = dy;
	a->sx = a->sy = 0;
	a->buttons = g->out_btn;
	a->ms = ms;
}

/* Emit a button action if the combined button state has changed. */
static void
imtg_sync_buttons(struct imtg_state *g, struct imtg_out *out)
{
	unsigned int b;

	b = g->tap_btn | g->phys_btn;
	if (b == g->out_btn)
		return;
	g->out_btn = b;
	imtg_emit(g, out, IMTG_ACT_BUTTONS, 0, 0, 0);
}

/* Emit a press and a release of the buttons in MASK. */
static void
imtg_click(struct imtg_state *g, struct imtg_out *out, unsigned int mask)
{

	g->tap_btn |= mask;
	imtg_sync_buttons(g, out);
	g->tap_btn &= ~mask;
	imtg_sync_buttons(g, out);
}

/* Request a timeout MS milliseconds after NOW. */
static void
imtg_arm(struct imtg_state *g, struct imtg_out *out, unsigned int now, int ms)
{

	if (ms < 1)
		ms = 1;
	g->timer_armed = 1;
	g->deadline = now + (unsigned int)ms;
	imtg_emit(g, out, IMTG_ACT_TIMER, 0, 0, ms);
}

/* Cancel the timeout if one is armed. */
static void
imtg_disarm(struct imtg_state *g, struct imtg_out *out)
{

	if (!g->timer_armed)
		return;
	g->timer_armed = 0;
	imtg_emit(g, out, IMTG_ACT_TIMER_CANCEL, 0, 0, 0);
}

/* Leave the tap states and release the tap buttons if tapping is off. */
static void
imtg_tap_config(struct imtg_state *g, const struct imtg_config *cfg,
    struct imtg_out *out)
{

	if (cfg->tap || g->tap_state == IMTG_TAP_IDLE)
		return;
	g->tap_state = IMTG_TAP_IDLE;
	g->tap_btn = 0;
	imtg_sync_buttons(g, out);
	imtg_disarm(g, out);
}

static struct imtg_touch *
imtg_find(struct imtg_state *g, int id)
{
	int i;

	for (i = 0; i < IMTG_MAX_TOUCHES; i++)
		if (g->t[i].used && g->t[i].id == id)
			return &g->t[i];
	return (struct imtg_touch *)0;
}

/* Return nonzero if T counts as a thumb under CFG. */
static int
imtg_is_thumb(const struct imtg_config *cfg, const struct imtg_touch *t)
{

	return cfg->thumb && t->thumb;
}

/*
 * Return nonzero if the touch T is a thumb that is left out of the motion
 * set.  This is the case if a finger is down that landed more than
 * IMTG_THUMB_SETTLE ms before or after T.
 */
static int
imtg_thumb_excluded(const struct imtg_state *g, const struct imtg_config *cfg,
    const struct imtg_touch *t)
{
	const struct imtg_touch *f;
	int i;

	if (!imtg_is_thumb(cfg, t))
		return 0;
	for (i = 0; i < IMTG_MAX_TOUCHES; i++) {
		f = &g->t[i];
		if (!f->used || f->gone || f->ignored || imtg_is_thumb(cfg, f))
			continue;
		if (imtg_abs(imtg_since(f->t0, t->t0)) > IMTG_THUMB_SETTLE)
			return 1;
	}
	return 0;
}

/* Return nonzero if the touch T belongs to the motion set. */
static int
imtg_in_motion(const struct imtg_state *g, const struct imtg_config *cfg,
    const struct imtg_touch *t)
{

	if (!t->used || t->gone || t->ignored)
		return 0;
	return !imtg_thumb_excluded(g, cfg, t);
}

/* Return nonzero if the touch T belongs to the tap set at time NOW. */
static int
imtg_in_tap(const struct imtg_state *g, const struct imtg_config *cfg,
    const struct imtg_touch *t, unsigned int now)
{

	if (!imtg_in_motion(g, cfg, t))
		return 0;
	/* Thumbs that rest in the bottom zone do not tap. */
	if (imtg_is_thumb(cfg, t) && imtg_since(now, t->t0) > cfg->tap_ms)
		return 0;
	return 1;
}

/* Return the number of fingers used to choose the clickfinger button. */
static int
imtg_finger_count(const struct imtg_state *g, const struct imtg_config *cfg)
{
	int i, n = 0;

	for (i = 0; i < IMTG_MAX_TOUCHES; i++)
		if (imtg_in_motion(g, cfg, &g->t[i]))
			n++;
	return n;
}

/*
 * Update the tracked touches from the N contacts in C.  Touches that are
 * missing from the frame, or that have the tip up, are marked gone.
 */
static void
imtg_update_touches(struct imtg_state *g, const struct imtg_config *cfg,
    const struct imtg_contact *c, int n, unsigned int now,
    unsigned int last_key)
{
	struct imtg_touch *t;
	int i, j, d, age;

	for (i = 0; i < IMTG_MAX_TOUCHES; i++)
		g->t[i].gone = g->t[i].used;

	for (i = 0; i < n; i++) {
		if (!c[i].tip)
			continue;
		t = imtg_find(g, c[i].id);
		if (t == (struct imtg_touch *)0) {
			for (j = 0; j < IMTG_MAX_TOUCHES; j++)
				if (!g->t[j].used)
					break;
			if (j == IMTG_MAX_TOUCHES)
				continue;
			t = &g->t[j];
			*t = imtg_zero.t[0];
			t->used = 1;
			t->id = c[i].id;
			t->x0 = c[i].x;
			t->y0 = c[i].y;
			t->t0 = now;
			age = imtg_since(now, last_key);
			if (cfg->dwt && age >= 0 && age < cfg->dwt_ms)
				t->ignored = 1;
			if (cfg->thumb_y > 0 && c[i].y >= cfg->thumb_y)
				t->thumb = 1;
		}
		t->gone = 0;
		t->x = c[i].x;
		t->y = c[i].y;
		if (cfg->palm && !c[i].confidence)
			t->ignored = 1;
		d = imtg_abs(t->x - t->x0);
		if (imtg_abs(t->y - t->y0) > d)
			d = imtg_abs(t->y - t->y0);
		if (d > t->moved)
			t->moved = d;
		if (t->thumb && t->moved > cfg->thumb_move)
			t->thumb = 0;
	}
}

/* Handle the physical button state BUTTON. */
static void
imtg_physical(struct imtg_state *g, const struct imtg_config *cfg, int button,
    struct imtg_out *out)
{
	int k;

	if (button && !g->phys) {
		g->phys = 1;
		if (g->tap_state == IMTG_TAP_WAIT) {
			/* The pending tap click comes first. */
			imtg_disarm(g, out);
			imtg_click(g, out, IMTG_BTN_LEFT);
			g->tap_state = IMTG_TAP_IDLE;
		} else if (g->tap_state == IMTG_TAP_DRAG_OR_DOUBLE) {
			imtg_disarm(g, out);
			g->tap_state = IMTG_TAP_DRAG;
		}
		g->seq_valid = 0;
		k = cfg->clickfinger ? imtg_finger_count(g, cfg) : 1;
		if (k <= 1)
			g->phys_btn = IMTG_BTN_LEFT;
		else if (k == 2)
			g->phys_btn = IMTG_BTN_RIGHT;
		else
			g->phys_btn = IMTG_BTN_MIDDLE;
		imtg_sync_buttons(g, out);
	} else if (!button && g->phys) {
		g->phys = 0;
		g->phys_btn = 0;
		imtg_sync_buttons(g, out);
	}
}

/* Emit the click of a finished tap sequence. */
static void
imtg_tap(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int now, struct imtg_out *out)
{

	switch (g->seq_fingers) {
	case 1:
		if (cfg->drag) {
			/* The click is sent if no drag follows. */
			g->tap_state = IMTG_TAP_WAIT;
			imtg_arm(g, out, now, cfg->tap_ms);
		} else
			imtg_click(g, out, IMTG_BTN_LEFT);
		break;
	case 2:
		imtg_click(g, out, IMTG_BTN_RIGHT);
		break;
	case 3:
		imtg_click(g, out, IMTG_BTN_MIDDLE);
		break;
	default:
		break;
	}
}

/*
 * Advance the drag states.  MEMBERS is the number of touches that are
 * still members of the tap sequence.
 */
static void
imtg_drag_update(struct imtg_state *g, int members, struct imtg_out *out)
{
	struct imtg_touch *d;

	switch (g->tap_state) {
	case IMTG_TAP_DRAG_OR_DOUBLE:
		d = imtg_find(g, g->drag_id);
		if (d == (struct imtg_touch *)0 || d->gone || !d->intap) {
			imtg_disarm(g, out);
			g->tap_btn &= ~IMTG_BTN_LEFT;
			imtg_sync_buttons(g, out);
			/* A quick second tap is the second click. */
			if (d != (struct imtg_touch *)0 && d->gone &&
			    g->seq_valid && members == 0)
				imtg_click(g, out, IMTG_BTN_LEFT);
			g->tap_state = IMTG_TAP_IDLE;
			g->seq_valid = 0;
		} else if (!g->seq_valid || members > 1) {
			imtg_disarm(g, out);
			g->tap_state = IMTG_TAP_DRAG;
		}
		break;
	case IMTG_TAP_DRAG:
		d = imtg_find(g, g->drag_id);
		if (d == (struct imtg_touch *)0 || d->gone || d->ignored) {
			g->tap_btn &= ~IMTG_BTN_LEFT;
			imtg_sync_buttons(g, out);
			g->tap_state = IMTG_TAP_IDLE;
			g->seq_valid = 0;
		}
		break;
	default:
		break;
	}
}

/*
 * Start a tap sequence with MEMBERS touches.  FIRST is one of the members.
 * A sequence that starts after a single tap is a drag or a double tap if it
 * has one member.  Otherwise the pending click is sent first.
 */
static void
imtg_tap_start(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int now, int members, const struct imtg_touch *first,
    struct imtg_out *out)
{

	if (g->tap_state != IMTG_TAP_WAIT)
		return;
	if (members == 1 && cfg->drag && g->seq_valid) {
		g->tap_btn |= IMTG_BTN_LEFT;
		imtg_sync_buttons(g, out);
		g->tap_state = IMTG_TAP_DRAG_OR_DOUBLE;
		g->drag_id = first->id;
		imtg_arm(g, out, now, cfg->tap_ms);
	} else {
		imtg_disarm(g, out);
		imtg_click(g, out, IMTG_BTN_LEFT);
		g->tap_state = IMTG_TAP_IDLE;
	}
}

/*
 * Run the tap machine for one frame.  The first pass removes the members
 * that lifted or left the tap set.  The sequence ends if no members are
 * left.  The second pass adds the touches that joined the tap set.  A new
 * sequence can start in the same frame.
 */
static void
imtg_tap_frame(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int now, struct imtg_out *out)
{
	const struct imtg_touch *first = (const struct imtg_touch *)0;
	struct imtg_touch *t;
	int i, members = 0, started = 0;

	for (i = 0; i < IMTG_MAX_TOUCHES; i++) {
		t = &g->t[i];
		if (!t->used || !t->intap)
			continue;
		if (imtg_since(now, t->tjoin) > cfg->tap_ms ||
		    t->moved > cfg->tap_move)
			g->seq_valid = 0;
		if (t->gone)
			t->intap = 0;
		else if (!imtg_in_tap(g, cfg, t, now)) {
			/* The touch left the sequence without lifting. */
			g->seq_valid = 0;
			t->intap = 0;
		} else
			members++;
	}

	imtg_drag_update(g, members, out);

	if (g->seq_active && members == 0) {
		g->seq_active = 0;
		if (g->seq_valid && cfg->tap && g->tap_state == IMTG_TAP_IDLE)
			imtg_tap(g, cfg, now, out);
	}

	for (i = 0; i < IMTG_MAX_TOUCHES; i++) {
		t = &g->t[i];
		if (!t->used || t->intap || !imtg_in_tap(g, cfg, t, now))
			continue;
		t->intap = 1;
		t->tjoin = now;
		members++;
		first = t;
		if (!g->seq_active) {
			started = 1;
			g->seq_active = 1;
			g->seq_valid = !g->phys;
			g->seq_fingers = 0;
		}
	}
	if (members > g->seq_fingers)
		g->seq_fingers = members;
	if (started)
		imtg_tap_start(g, cfg, now, members, first, out);
}

/*
 * Compute the motion set.  Returns the number of members and stores the
 * set of contact ids in IDSP and the centroid in XP and YP.
 */
static int
imtg_motion_set(const struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int *idsp, int *xp, int *yp)
{
	const struct imtg_touch *t;
	int i, n = 0, sx = 0, sy = 0;

	*idsp = 0;
	*xp = *yp = 0;
	for (i = 0; i < IMTG_MAX_TOUCHES; i++) {
		t = &g->t[i];
		if (!imtg_in_motion(g, cfg, t))
			continue;
		sx += t->x;
		sy += t->y;
		*idsp |= 1U << (t->id & 31);
		n++;
	}
	if (n > 0) {
		*xp = sx / n;
		*yp = sy / n;
	}
	return n;
}

/* Return nonzero if the tap machine is in one of the drag states. */
static int
imtg_dragging(const struct imtg_state *g)
{

	return g->tap_state == IMTG_TAP_DRAG ||
	    g->tap_state == IMTG_TAP_DRAG_OR_DOUBLE;
}

/*
 * End the gesture of two fingers if the motion set no longer consists of
 * the same two fingers or a drag is in progress.  A scroll ends with a stop
 * action if the scroll moved.  A pinch ends with an end action.
 */
static void
imtg_two_end(struct imtg_state *g, const struct imtg_config *cfg,
    struct imtg_out *out)
{
	unsigned int ids;
	int n, x, y;

	if (g->two == IMTG_TWO_NONE)
		return;
	n = imtg_motion_set(g, cfg, &ids, &x, &y);
	if (n == 2 && ids == g->two_ids && !imtg_dragging(g))
		return;
	if (g->scrolled)
		imtg_emit(g, out, IMTG_ACT_SCROLL_STOP, 0, 0, 0);
	if (g->two == IMTG_TWO_PINCH)
		imtg_emit(g, out, IMTG_ACT_PINCH_END, 0, 0, 0);
	g->two = IMTG_TWO_NONE;
	g->scrolled = 0;
}

/*
 * Start an undecided gesture of the two fingers IDS at time NOW.  The
 * positions of the fingers are the start of the travel that decides
 * between a scroll and a pinch.
 */
static void
imtg_two_begin(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int ids, unsigned int now)
{
	int i, k = 0;

	for (i = 0; i < IMTG_MAX_TOUCHES && k < 2; i++) {
		if (!imtg_in_motion(g, cfg, &g->t[i]))
			continue;
		g->two_i[k] = i;
		g->two_x0[k] = g->t[i].x;
		g->two_y0[k] = g->t[i].y;
		k++;
	}
	g->two = IMTG_TWO_UNKNOWN;
	g->two_ids = ids;
	g->two_t0 = now;
	g->scrolled = 0;
	g->sc_holdx = g->sc_holdy = 0;
	g->sc_vx = g->sc_vy = 0;
	g->sc_tprev = 0;
	g->sc_dur_h = g->sc_dur_v = 0;
	g->sc_act_h = g->sc_act_v = 0;
}

/*
 * Return the factor in 1/1024 that the vector keeps after TDELTA ms.  This
 * is the two-part linear decay of libinput.
 */
static int
imtg_decay(int tdelta)
{

	if (tdelta <= 0)
		return 0;
	if (tdelta * 100 <= 33 * IMTG_LOCK_TIMEOUT)
		return (IMTG_LOCK_TIMEOUT / 2 - tdelta) * 1024 /
		    (IMTG_LOCK_TIMEOUT / 2);
	return (IMTG_LOCK_TIMEOUT - tdelta) * 1024 / (IMTG_LOCK_TIMEOUT * 2);
}

/* Add TDELTA ms to the travel time *DUR, up to IMTG_LOCK_ACTIVE. */
static void
imtg_dur_add(int *dur, int tdelta)
{

	*dur += tdelta;
	if (*dur > IMTG_LOCK_ACTIVE)
		*dur = IMTG_LOCK_ACTIVE;
}

/* Subtract TDELTA ms from the travel time *DUR, down to 0. */
static void
imtg_dur_sub(int *dur, int tdelta)
{

	*dur = *dur > tdelta ? *dur - tdelta : 0;
}

/*
 * Apply the axis lock to the scroll travel *DXP, *DYP at time NOW.  This
 * is tp_gesture_apply_scroll_constraints() of libinput in integers.
 */
static void
imtg_scroll_lock(struct imtg_state *g, const struct imtg_config *cfg,
    int *dxp, int *dyp, unsigned int now)
{
	long long ax, ay, len2, minv, freev;
	int tdelta, decay;

	/* Both axes unlocked means free scrolling until the fingers lift. */
	if (g->sc_act_h && g->sc_act_v)
		return;

	tdelta = imtg_since(now, g->sc_tprev);
	if (tdelta < 0 || tdelta > IMTG_LOCK_TIMEOUT)
		tdelta = 0;
	g->sc_tprev = now;

	decay = imtg_decay(tdelta);
	g->sc_vx = (int)((long long)g->sc_vx * decay / 1024) +
	    *dxp * IMTG_VEC_SCALE;
	g->sc_vy = (int)((long long)g->sc_vy * decay / 1024) +
	    *dyp * IMTG_VEC_SCALE;

	ax = imtg_abs(g->sc_vx);
	ay = imtg_abs(g->sc_vy);
	len2 = ax * ax + ay * ay;
	/* 0.15 mm and 5 mm in vector units */
	minv = (long long)cfg->upmm * IMTG_VEC_SCALE * 15 / 100;
	freev = (long long)cfg->upmm * IMTG_VEC_SCALE * 5;

	if (ay * 100 >= IMTG_SLOPE_30 * ax && len2 > minv * minv) {
		imtg_dur_add(&g->sc_dur_v, tdelta);
		if (ay * 100 >= IMTG_SLOPE_75 * ax)
			imtg_dur_sub(&g->sc_dur_h, tdelta);
	}
	if (ay * 100 < IMTG_SLOPE_60 * ax && len2 > minv * minv) {
		imtg_dur_add(&g->sc_dur_h, tdelta);
		if (ay * 100 < IMTG_SLOPE_15 * ax)
			imtg_dur_sub(&g->sc_dur_v, tdelta);
	}

	if (g->sc_dur_h == IMTG_LOCK_ACTIVE) {
		g->sc_act_h = 1;
		if (g->sc_dur_v < IMTG_LOCK_INACTIVE)
			g->sc_act_v = 0;
	}
	if (g->sc_dur_v == IMTG_LOCK_ACTIVE) {
		g->sc_act_v = 1;
		if (g->sc_dur_h < IMTG_LOCK_INACTIVE)
			g->sc_act_h = 0;
	}

	/* A long diagonal vector unlocks both axes. */
	if (len2 > freev * freev && ay * 100 < IMTG_SLOPE_60 * ax &&
	    ay * 100 >= IMTG_SLOPE_30 * ax) {
		g->sc_act_h = 1;
		g->sc_act_v = 1;
	}

	if (!g->sc_act_h && g->sc_act_v)
		*dxp = 0;
	if (g->sc_act_h && !g->sc_act_v)
		*dyp = 0;

	/* Until an axis is unlocked, the direction of the vector decides. */
	if (!g->sc_act_h && !g->sc_act_v) {
		if (ay * 100 >= IMTG_SLOPE_60 * ax)
			*dxp = 0;
		if (ay * 100 < IMTG_SLOPE_30 * ax)
			*dyp = 0;
	}
}

/*
 * Start a scroll at time NOW.  The travel before the decision is not sent.
 * It seeds the vector of the axis lock instead.
 */
static void
imtg_scroll_start(struct imtg_state *g, unsigned int now)
{

	g->two = IMTG_TWO_SCROLL;
	g->sc_vx = g->sc_holdx * IMTG_VEC_SCALE;
	g->sc_vy = g->sc_holdy * IMTG_VEC_SCALE;
	g->sc_tprev = now;
}

/* Handle the scroll travel DX, DY of a frame at time NOW. */
static void
imtg_scroll(struct imtg_state *g, const struct imtg_config *cfg,
    int dx, int dy, unsigned int now, struct imtg_out *out)
{

	if (cfg->scroll_lock)
		imtg_scroll_lock(g, cfg, &dx, &dy, now);
	if (dx != 0 || dy != 0) {
		imtg_emit(g, out, IMTG_ACT_SCROLL, dx, dy, 0);
		g->scrolled = 1;
	}
}

/*
 * Return the directions of the travel DX, DY as a mask of IMTG_DIR_* bits.
 * This is xy_get_direction() of libinput in integers.  A travel shorter
 * than 2 mm on both axes gets three neighbouring directions.  A longer
 * travel gets one direction if it lies within 4.5 degrees of it, and two
 * neighbouring directions otherwise.
 */
int
imtg_direction(int dx, int dy, int upmm)
{
	long long ax, ay;
	int h, v, d;

	ax = imtg_abs(dx);
	ay = imtg_abs(dy);
	h = dx > 0 ? IMTG_DIR_E : IMTG_DIR_W;
	v = dy > 0 ? IMTG_DIR_S : IMTG_DIR_N;
	if (dx > 0)
		d = dy > 0 ? IMTG_DIR_SE : IMTG_DIR_NE;
	else
		d = dy > 0 ? IMTG_DIR_SW : IMTG_DIR_NW;

	if (ax < 2LL * upmm && ay < 2LL * upmm) {
		if (dx != 0 && dy != 0)
			return h | d | v;
		if (dx > 0)
			return IMTG_DIR_NE | IMTG_DIR_E | IMTG_DIR_SE;
		if (dx < 0)
			return IMTG_DIR_NW | IMTG_DIR_W | IMTG_DIR_SW;
		if (dy > 0)
			return IMTG_DIR_SE | IMTG_DIR_S | IMTG_DIR_SW;
		if (dy < 0)
			return IMTG_DIR_NE | IMTG_DIR_N | IMTG_DIR_NW;
		return IMTG_DIR_UNDEFINED;
	}

	/* The angle from the horizontal axis against 4.5, 40.5, 49.5, 85.5 */
	if (ay * IMTG_TAN_SCALE < ax * IMTG_TAN_4_5)
		return h;
	if (ay * IMTG_TAN_SCALE < ax * IMTG_TAN_40_5)
		return h | d;
	if (ay * IMTG_TAN_SCALE < ax * IMTG_TAN_49_5)
		return d;
	if (ay * IMTG_TAN_SCALE < ax * IMTG_TAN_85_5)
		return d | v;
	return v;
}

/*
 * Return nonzero if the direction masks D1 and D2 share a direction or
 * contain neighbouring directions.  This is tp_gesture_same_directions()
 * of libinput.
 */
int
imtg_same_directions(int d1, int d2)
{

	return ((d1 | (d1 >> 1)) & d2) || ((d2 | (d2 >> 1)) & d1) ||
	    ((d1 & IMTG_DIR_NW) && (d2 & IMTG_DIR_N)) ||
	    ((d2 & IMTG_DIR_NW) && (d1 & IMTG_DIR_N));
}

/*
 * Store the travel of finger K of the gesture of two fingers since the
 * gesture began in *DXP and *DYP.  Returns the square of the length of the
 * travel.
 */
static long long
imtg_two_travel(const struct imtg_state *g, int k, int *dxp, int *dyp)
{
	const struct imtg_touch *t = &g->t[g->two_i[k]];

	*dxp = t->x - g->two_x0[k];
	*dyp = t->y - g->two_y0[k];
	return (long long)*dxp * *dxp + (long long)*dyp * *dyp;
}

/*
 * Return nonzero if both fingers travelled at least 1.5 mm in directions
 * that are not the same or neighbouring.  This is tp_gesture_is_pinch() of
 * libinput.
 */
static int
imtg_is_pinch(const struct imtg_state *g, const struct imtg_config *cfg)
{
	long long t1, t2, min2;
	int x1, y1, x2, y2;

	t1 = imtg_two_travel(g, 0, &x1, &y1);
	t2 = imtg_two_travel(g, 1, &x2, &y2);
	/* 4 * travel^2 against 9 * upmm^2 compares the travel to 1.5 mm */
	min2 = 9LL * cfg->upmm * cfg->upmm;
	if (4 * t1 < min2 || 4 * t2 < min2)
		return 0;
	return !imtg_same_directions(imtg_direction(x1, y1, cfg->upmm),
	    imtg_direction(x2, y2, cfg->upmm));
}

/* Return the span of the two fingers in *SXP and *SYP. */
static void
imtg_span(const struct imtg_state *g, int *sxp, int *syp)
{
	const struct imtg_touch *a = &g->t[g->two_i[0]];
	const struct imtg_touch *b = &g->t[g->two_i[1]];

	*sxp = b->x - a->x;
	*syp = b->y - a->y;
}

/* Append a pinch action of kind TYPE with the motion DX, DY to OUT. */
static void
imtg_emit_pinch(struct imtg_state *g, struct imtg_out *out, int type,
    int dx, int dy)
{
	int sx, sy;

	imtg_span(g, &sx, &sy);
	imtg_emit(g, out, type, dx, dy, 0);
	if (out->dropped == 0) {
		out->act[out->n - 1].sx = sx;
		out->act[out->n - 1].sy = sy;
	}
	g->pinch_sx = sx;
	g->pinch_sy = sy;
}

/*
 * Start a pinch.  A scroll that ran before the pinch is stopped first.
 */
static void
imtg_pinch_start(struct imtg_state *g, struct imtg_out *out)
{

	if (g->scrolled)
		imtg_emit(g, out, IMTG_ACT_SCROLL_STOP, 0, 0, 0);
	g->scrolled = 0;
	g->two = IMTG_TWO_PINCH;
	imtg_emit_pinch(g, out, IMTG_ACT_PINCH_BEGIN, 0, 0);
}

/*
 * Decide between a scroll and a pinch at time NOW.  This is the part of
 * tp_gesture_detect_motion_gestures() of libinput for two fingers, without
 * the thumb suppression.  The engine has its own thumb detection.  The
 * gesture stays undecided if neither rule applies.
 */
static void
imtg_two_decide(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int now, struct imtg_out *out)
{
	const struct imtg_touch *a = &g->t[g->two_i[0]];
	const struct imtg_touch *b = &g->t[g->two_i[1]];
	long long t1, t2, mm2;
	int x1, y1, x2, y2, still1, still2;

	t1 = imtg_two_travel(g, 0, &x1, &y1);
	t2 = imtg_two_travel(g, 1, &x2, &y2);
	mm2 = (long long)cfg->upmm * cfg->upmm;

	/* Nothing is decided until a finger has moved 1 mm. */
	if (t1 < mm2 && t2 < mm2)
		return;

	/* Fingers within 40 mm by 7 mm of each other scroll after 150 ms. */
	if (imtg_abs(a->x - b->x) < 40 * cfg->upmm &&
	    imtg_abs(a->y - b->y) < 7 * cfg->upmm &&
	    imtg_since(now, g->two_t0) > IMTG_SWIPE_TIMEOUT) {
		imtg_scroll_start(g, now);
		return;
	}

	/* A finger that moves 4 mm next to one that stays within 1.5 mm */
	still1 = 4 * t1 < 9 * mm2;
	still2 = 4 * t2 < 9 * mm2;
	if ((t1 >= 16 * mm2 && still2) || (t2 >= 16 * mm2 && still1)) {
		imtg_scroll_start(g, now);
		return;
	}
	if (still1 || still2)
		return;

	/* Both fingers moved 1.5 mm.  The directions decide. */
	if (cfg->pinch &&
	    !imtg_same_directions(imtg_direction(x1, y1, cfg->upmm),
	    imtg_direction(x2, y2, cfg->upmm)))
		imtg_pinch_start(g, out);
	else
		imtg_scroll_start(g, now);
}

/*
 * Handle the centroid travel DX, DY of two fingers at time NOW.  The travel
 * of an undecided gesture is held back.  A scroll turns into a pinch if the
 * fingers pinch within IMTG_PINCH_TIMEOUT ms after they came down.  A pinch
 * action is emitted if the centroid or the span changed.
 */
static void
imtg_two(struct imtg_state *g, const struct imtg_config *cfg, int dx,
    int dy, unsigned int now, struct imtg_out *out)
{
	int sx, sy;

	switch (g->two) {
	case IMTG_TWO_UNKNOWN:
		g->sc_holdx += dx;
		g->sc_holdy += dy;
		imtg_two_decide(g, cfg, now, out);
		break;
	case IMTG_TWO_SCROLL:
		if (cfg->pinch &&
		    imtg_since(now, g->two_t0) < IMTG_PINCH_TIMEOUT &&
		    imtg_is_pinch(g, cfg)) {
			imtg_pinch_start(g, out);
			break;
		}
		if (dx != 0 || dy != 0)
			imtg_scroll(g, cfg, dx, dy, now, out);
		break;
	case IMTG_TWO_PINCH:
		imtg_span(g, &sx, &sy);
		if (dx != 0 || dy != 0 || sx != g->pinch_sx ||
		    sy != g->pinch_sy)
			imtg_emit_pinch(g, out, IMTG_ACT_PINCH, dx, dy);
		break;
	default:
		break;
	}
}

/*
 * Emit pointer motion, scrolling or pinches from the motion set at time
 * NOW.  A delta is only computed between frames with the same members.
 */
static void
imtg_motion(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int now, struct imtg_out *out)
{
	unsigned int ids;
	int n, x, y, dx = 0, dy = 0, drag;

	n = imtg_motion_set(g, cfg, &ids, &x, &y);
	if (n > 0 && n == g->prev_n && ids == g->prev_ids) {
		dx = x - g->prev_x;
		dy = y - g->prev_y;
		if (imtg_abs(dx) > cfg->jump_limit ||
		    imtg_abs(dy) > cfg->jump_limit)
			dx = dy = 0;
	}

	/* A drag moves the pointer with any number of fingers. */
	drag = imtg_dragging(g);
	imtg_two_end(g, cfg, out);
	if (n == 2 && !drag) {
		if (g->two == IMTG_TWO_NONE)
			imtg_two_begin(g, cfg, ids, now);
		imtg_two(g, cfg, dx, dy, now, out);
	} else if ((n == 1 || drag) && (dx != 0 || dy != 0))
		imtg_emit(g, out, IMTG_ACT_MOTION, dx, dy, 0);

	g->prev_n = n;
	g->prev_ids = ids;
	g->prev_x = x;
	g->prev_y = y;
}

/* Free the touches that lifted in the current frame. */
static void
imtg_reap(struct imtg_state *g)
{
	int i;

	for (i = 0; i < IMTG_MAX_TOUCHES; i++)
		if (g->t[i].gone)
			g->t[i] = imtg_zero.t[0];
}

/* Reset G to the state of a pad without touches or held buttons. */
void
imtg_init(struct imtg_state *g)
{

	*g = imtg_zero;
	g->tap_state = IMTG_TAP_IDLE;
	g->drag_id = -1;
}

/*
 * Process an assembled frame.  C contains the N contacts of the frame.  BUTTON
 * is the physical button state, NOW is the current time and LAST_KEY is the
 * time of the last key press.  The actions are stored in OUT.
 */
void
imtg_frame(struct imtg_state *g, const struct imtg_config *cfg,
    const struct imtg_contact *c, int n, int button, unsigned int now,
    unsigned int last_key, struct imtg_out *out)
{

	out->n = 0;
	out->dropped = 0;
	imtg_tap_config(g, cfg, out);
	imtg_update_touches(g, cfg, c, n, now, last_key);
	/* A scroll or pinch that ends in this frame stops before any click. */
	imtg_two_end(g, cfg, out);
	imtg_physical(g, cfg, button, out);
	imtg_tap_frame(g, cfg, now, out);
	imtg_motion(g, cfg, now, out);
	imtg_reap(g);
}

/*
 * Process a change of the physical button state BUTTON that arrived
 * without contacts.  The tracked touches are kept.  The actions are stored
 * in OUT.
 */
void
imtg_button(struct imtg_state *g, const struct imtg_config *cfg, int button,
    struct imtg_out *out)
{

	out->n = 0;
	out->dropped = 0;
	imtg_tap_config(g, cfg, out);
	imtg_physical(g, cfg, button, out);
}

/*
 * Process the timeout requested by an IMTG_ACT_TIMER action.  NOW is the
 * current time.  A timeout that comes more than IMTG_TIMER_SLACK ms early
 * produces a new timer request.  The actions are stored in OUT.
 */
void
imtg_timeout(struct imtg_state *g, const struct imtg_config *cfg,
    unsigned int now, struct imtg_out *out)
{
	int left;

	out->n = 0;
	out->dropped = 0;
	imtg_tap_config(g, cfg, out);
	if (!g->timer_armed)
		return;
	left = imtg_since(g->deadline, now);
	if (left > IMTG_TIMER_SLACK) {
		imtg_emit(g, out, IMTG_ACT_TIMER, 0, 0, left);
		return;
	}
	g->timer_armed = 0;
	if (g->tap_state == IMTG_TAP_WAIT) {
		imtg_click(g, out, IMTG_BTN_LEFT);
		g->tap_state = IMTG_TAP_IDLE;
	} else if (g->tap_state == IMTG_TAP_DRAG_OR_DOUBLE)
		g->tap_state = IMTG_TAP_DRAG;
}
