/*	$NetBSD$	*/

/*
 * A gesture engine for Windows Precision Touchpads.
 *
 * The engine turns assembled contact frames into pointer actions: motion,
 * button changes, scrolling and requests for a timer.  It implements palm
 * rejection, thumb rejection, disable while typing, tap to click, tap and
 * drag, clickfinger and two-finger scrolling with the axis lock of
 * libinput.
 *
 * The engine is plain C without kernel or libc headers, so the same file is
 * compiled into the kernel and into a userland test program.  All times are
 * unsigned milliseconds that wrap.  All positions and distances are pad
 * units, and the Y axis of the pad grows downward.
 */

#ifndef _DEV_I2C_IMT_GESTURE_H_
#define _DEV_I2C_IMT_GESTURE_H_

#define IMTG_MAX_TOUCHES	10
#define IMTG_MAX_ACTIONS	24

/* Button masks in the bit order of wsmouse_input(). */
#define IMTG_BTN_LEFT		0x1U
#define IMTG_BTN_MIDDLE		0x2U
#define IMTG_BTN_RIGHT		0x4U

/* The kinds of actions in an imtg_out list. */
#define IMTG_ACT_MOTION		1	/* dx, dy: pointer motion */
#define IMTG_ACT_BUTTONS	2	/* buttons: the new button state */
#define IMTG_ACT_SCROLL		3	/* dx, dy: two-finger scroll motion */
#define IMTG_ACT_SCROLL_STOP	4	/* the end of a scroll sequence */
#define IMTG_ACT_TIMER		5	/* ms: arm the timer, replacing any */
#define IMTG_ACT_TIMER_CANCEL	6	/* stop the timer */

/* The states of the tap machine. */
#define IMTG_TAP_IDLE		0	/* no click is pending */
#define IMTG_TAP_WAIT		1	/* the click of a single tap is pending */
#define IMTG_TAP_DRAG_OR_DOUBLE	2	/* left is down for a touch after a tap */
#define IMTG_TAP_DRAG		3	/* left is down for a drag */

/* One contact of an assembled frame. */
struct imtg_contact {
	int	id;		/* contact identifier */
	int	tip;		/* nonzero if the finger touches the pad */
	int	confidence;	/* zero if the pad reports a palm */
	int	x, y;		/* position */
};

/*
 * The tunables of the engine.  Flags are zero or nonzero.  The
 * configuration is an argument of every call, so changes apply at once.
 */
struct imtg_config {
	int	tap;		/* tap to click */
	int	drag;		/* tap and drag, which delays single taps */
	int	tap_ms;		/* longest tap, and the tap and drag window */
	int	tap_move;	/* largest finger movement of a tap */
	int	palm;		/* contacts with confidence 0 are palms */
	int	thumb;		/* ignore thumbs resting in the bottom zone */
	int	thumb_y;	/* the top edge of the bottom zone */
	int	thumb_move;	/* movement that turns a thumb into a finger */
	int	dwt;		/* ignore touches that start while typing */
	int	dwt_ms;		/* the typing window after a key press */
	int	clickfinger;	/* the finger count sets the click button */
	int	jump_limit;	/* larger deltas in one frame are dropped */
	int	scroll_start;	/* travel of two fingers that starts a scroll */
	int	scroll_lock;	/* lock a scroll to one axis, as libinput does */
	int	upmm;		/* pad units per mm */
};

/* One action of an imtg_out list. */
struct imtg_action {
	int		type;		/* one of IMTG_ACT_* */
	int		dx, dy;		/* motion or scroll, in pad units */
	unsigned int	buttons;	/* the button state after the action */
	int		ms;		/* timer delay */
};

/* A list of actions produced by one call of the engine. */
struct imtg_out {
	int			n;		/* the number of actions */
	int			dropped;	/* actions lost to a full list */
	struct imtg_action	act[IMTG_MAX_ACTIONS];
};

/* A touch tracked from the moment it lands until it lifts. */
struct imtg_touch {
	int		used;		/* the slot is in use */
	int		id;		/* contact identifier */
	int		x, y;		/* the last position */
	int		x0, y0;		/* the landing position */
	unsigned int	t0;		/* the landing time */
	unsigned int	tjoin;		/* the time it joined the tap sequence */
	int		moved;		/* the largest distance from landing */
	int		ignored;	/* palm or typing, until it lifts */
	int		thumb;		/* landed in the bottom zone, unmoved */
	int		intap;		/* member of the tap sequence */
	int		gone;		/* lifted in the current frame */
};

/* The state of the engine.  It is prepared by imtg_init(). */
struct imtg_state {
	struct imtg_touch	t[IMTG_MAX_TOUCHES];

	/* motion and scrolling */
	int		prev_n;		/* size of the previous motion set */
	unsigned int	prev_ids;	/* contact ids of that set */
	int		prev_x, prev_y;	/* centroid of that set */
	int		in_scroll;	/* two fingers are scrolling */
	int		scrolled;	/* a scroll action was emitted */

	/* the start and the axis lock of a scroll */
	int		sc_started;	/* the fingers moved scroll_start */
	int		sc_holdx, sc_holdy; /* the travel before the start */
	int		sc_vx, sc_vy;	/* decayed travel, in 1/16 pad units */
	unsigned int	sc_tprev;	/* the time of the previous travel */
	int		sc_dur_h, sc_dur_v; /* ms of travel along each axis */
	int		sc_act_h, sc_act_v; /* the axes that are unlocked */

	/* buttons */
	int		phys;		/* physical button state */
	unsigned int	phys_btn;	/* button chosen at the physical press */
	unsigned int	tap_btn;	/* buttons held by the tap machine */
	unsigned int	out_btn;	/* the last emitted button state */

	/* taps */
	int		tap_state;	/* one of IMTG_TAP_* */
	int		seq_active;	/* a tap sequence is in progress */
	int		seq_valid;	/* the sequence can still be a tap */
	int		seq_fingers;	/* most members down at once */
	int		drag_id;	/* contact id of the drag finger */
	int		timer_armed;	/* a timeout is due */
	unsigned int	deadline;	/* the time the timeout is due */
};

void	imtg_init(struct imtg_state *);
void	imtg_frame(struct imtg_state *, const struct imtg_config *,
	    const struct imtg_contact *, int, int, unsigned int, unsigned int,
	    struct imtg_out *);
void	imtg_button(struct imtg_state *, const struct imtg_config *, int,
	    struct imtg_out *);
void	imtg_timeout(struct imtg_state *, const struct imtg_config *,
	    unsigned int, struct imtg_out *);

#endif	/* _DEV_I2C_IMT_GESTURE_H_ */
