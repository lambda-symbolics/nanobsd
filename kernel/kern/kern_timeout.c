/*	$NetBSD: kern_timeout.c,v 1.79 2023/10/08 13:23:05 ad Exp $	*/

/*-
 * Copyright (c) 2003, 2006, 2007, 2008, 2009, 2019, 2023
 *     The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Jason R. Thorpe, and by Andrew Doran.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Copyright (c) 2001 Thomas Nordin <nordin@openbsd.org>
 * Copyright (c) 2000-2001 Artur Grabowski <art@openbsd.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY
 * AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
 * THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL  DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 * OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
 * ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: kern_timeout.c,v 1.79 2023/10/08 13:23:05 ad Exp $");

/*
 * Timeouts are kept in a hierarchical timing wheel.  The c_time is the
 * value of c_cpu->cc_ticks when the timeout should be called.  There are
 * four levels with 256 buckets each. See 'Scheme 7' in "Hashed and
 * Hierarchical Timing Wheels: Efficient Data Structures for Implementing
 * a Timer Facility" by George Varghese and Tony Lauck.
 *
 * Some of the "math" in here is a bit tricky.  We have to beware of
 * wrapping ints.
 *
 * We use the fact that any element added to the queue must be added with
 * a positive time.  That means that any element `to' on the queue cannot
 * be scheduled to timeout further in time than INT_MAX, but c->c_time can
 * be positive or negative so comparing it with anything is dangerous.
 * The only way we can use the c->c_time value in any predictable way is
 * when we calculate how far in the future `to' will timeout - "c->c_time
 * - c->c_cpu->cc_ticks".  The result will always be positive for future
 * timeouts and 0 or negative for due timeouts.
 */

#define	_CALLOUT_PRIVATE

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/time.h>
#include <sys/callout.h>
#include <sys/lwp.h>
#include <sys/sysctl.h>
#include <sys/atomic.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/sleepq.h>
#include <sys/syncobj.h>
#include <sys/evcnt.h>
#include <sys/intr.h>
#include <sys/cpu.h>
#include <sys/kmem.h>
#include <sys/sdt.h>
#include <sys/lpsched.h>

#ifdef DDB
#include <machine/db_machdep.h>
#include <ddb/db_interface.h>
#include <ddb/db_access.h>
#include <ddb/db_cpu.h>
#include <ddb/db_sym.h>
#include <ddb/db_output.h>
#endif

#define BUCKETS		1024
#define WHEELSIZE	256
#define WHEELMASK	255
#define WHEELBITS	8

#define MASKWHEEL(wheel, time) (((time) >> ((wheel)*WHEELBITS)) & WHEELMASK)

#define BUCKET(cc, rel, abs)						\
    (((rel) <= (1 << (2*WHEELBITS)))					\
    	? ((rel) <= (1 << WHEELBITS))					\
            ? &(cc)->cc_wheel[MASKWHEEL(0, (abs))]			\
            : &(cc)->cc_wheel[MASKWHEEL(1, (abs)) + WHEELSIZE]		\
        : ((rel) <= (1 << (3*WHEELBITS)))				\
            ? &(cc)->cc_wheel[MASKWHEEL(2, (abs)) + 2*WHEELSIZE]	\
            : &(cc)->cc_wheel[MASKWHEEL(3, (abs)) + 3*WHEELSIZE])

#define MOVEBUCKET(cc, wheel, time)					\
    CIRCQ_APPEND(&(cc)->cc_todo,					\
        &(cc)->cc_wheel[MASKWHEEL((wheel), (time)) + (wheel)*WHEELSIZE])

/*
 * Circular queue definitions.
 */

#define CIRCQ_INIT(list)						\
do {									\
        (list)->cq_next_l = (list);					\
        (list)->cq_prev_l = (list);					\
} while (/*CONSTCOND*/0)

#define CIRCQ_INSERT(elem, list)					\
do {									\
        (elem)->cq_prev_e = (list)->cq_prev_e;				\
        (elem)->cq_next_l = (list);					\
        (list)->cq_prev_l->cq_next_l = (elem);				\
        (list)->cq_prev_l = (elem);					\
} while (/*CONSTCOND*/0)

#define CIRCQ_APPEND(fst, snd)						\
do {									\
        if (!CIRCQ_EMPTY(snd)) {					\
                (fst)->cq_prev_l->cq_next_l = (snd)->cq_next_l;		\
                (snd)->cq_next_l->cq_prev_l = (fst)->cq_prev_l;		\
                (snd)->cq_prev_l->cq_next_l = (fst);			\
                (fst)->cq_prev_l = (snd)->cq_prev_l;			\
                CIRCQ_INIT(snd);					\
        }								\
} while (/*CONSTCOND*/0)

#define CIRCQ_REMOVE(elem)						\
do {									\
        (elem)->cq_next_l->cq_prev_e = (elem)->cq_prev_e;		\
        (elem)->cq_prev_l->cq_next_e = (elem)->cq_next_e;		\
} while (/*CONSTCOND*/0)

#define CIRCQ_FIRST(list)	((list)->cq_next_e)
#define CIRCQ_NEXT(elem)	((elem)->cq_next_e)
#define CIRCQ_LAST(elem,list)	((elem)->cq_next_l == (list))
#define CIRCQ_EMPTY(list)	((list)->cq_next_l == (list))

struct callout_cpu {
	kmutex_t	*cc_lock;
	sleepq_t	cc_sleepq;
	u_int		cc_nwait;
	u_int		cc_ticks;
	lwp_t		*cc_lwp;
	callout_impl_t	*cc_active;
	struct evcnt	cc_ev_late;
	struct evcnt	cc_ev_block;
	struct callout_circq cc_todo;		/* Worklist */
	struct callout_circq cc_wheel[BUCKETS];	/* Queues of timeouts */
	char		cc_name1[12];
	char		cc_name2[12];
	struct cpu_info	*cc_cpu;
	/*
	 * LISPBSD: the earliest wheel expiry the tickless idle must honour
	 * (non-deferrable callouts), cached so callout_next_ticks() does not
	 * walk all BUCKETS on every idle entry.  Under cc_lock, update
	 * the cache on insertion if the new deadline is earlier. Rescan
	 * after expiry, cancellation or postponement of the cached time,
	 * or if the deferrable policy changes.
	 */
	u_int		cc_next_gen;	/* callout_next_gen when computed; 0 = never */
	bool		cc_next_none;	/* no honoured callout in the wheel */
	int		cc_next_time;	/* absolute ticks of the earliest */
	uint64_t	cc_next_hits;	/* idle entries answered from the cache */
	uint64_t	cc_next_scans;	/* full wheel walks */
	uint64_t	cc_deferred_skips; /* deferrable callouts passed over */
	int		cc_idle_ticks;	/* sleep proposed at this tick, or 0 */
	bool		cc_idle_kicked;	/* IPI sent for this proposal */
	struct bintime	cc_idle_start;	/* wheel stopped at idle entry */
	uint64_t	cc_idle_back;	/* ticks << 32 credited before it */
	int		cc_replay;	/* whole idle ticks still owed */
};

#ifdef DDB
static struct callout_cpu ccb;
#endif

#ifndef CRASH /* _KERNEL */
static void	callout_softclock(void *);
static void	callout_wait(callout_impl_t *, void *, kmutex_t *);

static struct callout_cpu callout_cpu0 __cacheline_aligned;
static void *callout_sih __read_mostly;

SDT_PROBE_DEFINE2(sdt, kernel, callout, init,
    "struct callout *"/*ch*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE1(sdt, kernel, callout, destroy,
    "struct callout *"/*ch*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, setfunc,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE5(sdt, kernel, callout, schedule,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "int"/*ticks*/);
SDT_PROBE_DEFINE6(sdt, kernel, callout, migrate,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "struct cpu_info *"/*ocpu*/,
    "struct cpu_info *"/*ncpu*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, entry,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, return,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE5(sdt, kernel, callout, stop,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "bool"/*expired*/);
SDT_PROBE_DEFINE4(sdt, kernel, callout, halt,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/);
SDT_PROBE_DEFINE5(sdt, kernel, callout, halt__done,
    "struct callout *"/*ch*/,
    "void (*)(void *)"/*func*/,
    "void *"/*arg*/,
    "unsigned"/*flags*/,
    "bool"/*expired*/);

syncobj_t callout_syncobj = {
	.sobj_name	= "callout",
	.sobj_flag	= SOBJ_SLEEPQ_SORTED,
	.sobj_boostpri  = PRI_KERNEL,
	.sobj_unsleep	= sleepq_unsleep,
	.sobj_changepri	= sleepq_changepri,
	.sobj_lendpri	= sleepq_lendpri,
	.sobj_owner	= syncobj_noowner,
};

static inline kmutex_t *
callout_lock(callout_impl_t *c)
{
	struct callout_cpu *cc;
	kmutex_t *lock;

	for (;;) {
		cc = c->c_cpu;
		lock = cc->cc_lock;
		mutex_spin_enter(lock);
		if (__predict_true(cc == c->c_cpu))
			return lock;
		mutex_spin_exit(lock);
	}
}

/*
 * Check if the callout is currently running on an LWP that isn't curlwp.
 */
static inline bool
callout_running_somewhere_else(callout_impl_t *c, struct callout_cpu *cc)
{
	KASSERT(c->c_cpu == cc);

	return cc->cc_active == c && cc->cc_lwp != curlwp;
}

/*
 * callout_startup:
 *
 *	Initialize the callout facility, called at system startup time.
 *	Do just enough to allow callouts to be safely registered.
 */
void
callout_startup(void)
{
	struct callout_cpu *cc;
	int b;

	KASSERT(curcpu()->ci_data.cpu_callout == NULL);

	cc = &callout_cpu0;
	cc->cc_lock = mutex_obj_alloc(MUTEX_DEFAULT, IPL_SCHED);
	CIRCQ_INIT(&cc->cc_todo);
	for (b = 0; b < BUCKETS; b++)
		CIRCQ_INIT(&cc->cc_wheel[b]);
	curcpu()->ci_data.cpu_callout = cc;
}

/*
 * callout_init_cpu:
 *
 *	Per-CPU initialization.
 */
CTASSERT(sizeof(callout_impl_t) <= sizeof(callout_t));

void
callout_init_cpu(struct cpu_info *ci)
{
	struct callout_cpu *cc;
	int b;

	if ((cc = ci->ci_data.cpu_callout) == NULL) {
		cc = kmem_zalloc(sizeof(*cc), KM_SLEEP);
		cc->cc_lock = mutex_obj_alloc(MUTEX_DEFAULT, IPL_SCHED);
		CIRCQ_INIT(&cc->cc_todo);
		for (b = 0; b < BUCKETS; b++)
			CIRCQ_INIT(&cc->cc_wheel[b]);
	} else {
		/* Boot CPU, one time only. */
		callout_sih = softint_establish(SOFTINT_CLOCK | SOFTINT_MPSAFE,
		    callout_softclock, NULL);
		if (callout_sih == NULL)
			panic("callout_init_cpu (2)");
	}

	sleepq_init(&cc->cc_sleepq);

	snprintf(cc->cc_name1, sizeof(cc->cc_name1), "late/%u",
	    cpu_index(ci));
	evcnt_attach_dynamic(&cc->cc_ev_late, EVCNT_TYPE_MISC,
	    NULL, "callout", cc->cc_name1);

	snprintf(cc->cc_name2, sizeof(cc->cc_name2), "wait/%u",
	    cpu_index(ci));
	evcnt_attach_dynamic(&cc->cc_ev_block, EVCNT_TYPE_MISC,
	    NULL, "callout", cc->cc_name2);

	cc->cc_cpu = ci;
	ci->ci_data.cpu_callout = cc;
}

/*
 * callout_init:
 *
 *	Initialize a callout structure.  This must be quick, so we fill
 *	only the minimum number of fields.
 */
void
callout_init(callout_t *cs, u_int flags)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	struct callout_cpu *cc;

	KASSERT((flags & ~CALLOUT_FLAGMASK) == 0);

	SDT_PROBE2(sdt, kernel, callout, init,  cs, flags);

	cc = curcpu()->ci_data.cpu_callout;
	c->c_func = NULL;
	c->c_magic = CALLOUT_MAGIC;
	if (__predict_true((flags & CALLOUT_MPSAFE) != 0 && cc != NULL)) {
		c->c_flags = flags;
		c->c_cpu = cc;
		return;
	}
	c->c_flags = flags | CALLOUT_BOUND;
	c->c_cpu = &callout_cpu0;
}

/*
 * callout_destroy:
 *
 *	Destroy a callout structure.  The callout must be stopped.
 */
void
callout_destroy(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;

	SDT_PROBE1(sdt, kernel, callout, destroy,  cs);

	KASSERTMSG(c->c_magic == CALLOUT_MAGIC,
	    "callout %p: c_magic (%#x) != CALLOUT_MAGIC (%#x)",
	    c, c->c_magic, CALLOUT_MAGIC);
	/*
	 * It's not necessary to lock in order to see the correct value
	 * of c->c_flags.  If the callout could potentially have been
	 * running, the current thread should have stopped it.
	 */
	KASSERTMSG((c->c_flags & CALLOUT_PENDING) == 0,
	    "pending callout %p: c_func (%p) c_flags (%#x) destroyed from %p",
	    c, c->c_func, c->c_flags, __builtin_return_address(0));
	KASSERTMSG(!callout_running_somewhere_else(c, c->c_cpu),
	    "running callout %p: c_func (%p) c_flags (%#x) destroyed from %p",
	    c, c->c_func, c->c_flags, __builtin_return_address(0));
	c->c_magic = 0;
}

/*
 * lpsched_coalesce:
 *
 *	Round opted-in deadlines up to the next grid boundary. The extra
 *	delay must fit in the signed range of relative callout times.
 */
static inline int
lpsched_coalesce(const callout_impl_t *c, int to_ticks, int now)
{
	int grid, delta;
	u_int abs, rem;

	abs = (u_int)now + to_ticks;
	if (__predict_true(lpsched_enabled == 0 || lpsched_coalesce_ms == 0) ||
	    to_ticks == 0)
		return abs;
	if ((c->c_flags & CALLOUT_PRECISE) != 0) {
		lpsched_stat(LPSCHED_ST_COAL_PRECISE);
		return abs;
	}
	if ((c->c_flags & CALLOUT_SLACK) == 0) {
		lpsched_stat(LPSCHED_ST_COAL_NOSLACK);
		return abs;
	}
	grid = mstohz(lpsched_coalesce_ms);
	if (grid <= 1)
		return abs;

	/* Add less than half the requested delay. */
	if (to_ticks < 2 * grid) {
		lpsched_stat(LPSCHED_ST_COAL_SHORT);
		return abs;
	}

	/* Use the same epoch on all CPUs even if cc_ticks differs. */
	rem = ((u_int)getticks() + to_ticks) % (u_int)grid;
	delta = (rem != 0) ? grid - (int)rem : 0;
	if (delta > INT_MAX - to_ticks)
		return abs;
	if (delta != 0)
		lpsched_stat(LPSCHED_ST_COAL_APPLIED);
	return abs + delta;
}

static inline bool callout_next_honoured(const callout_impl_t *);

/* Don't wake at a cancelled deadline. Equal deadlines may share a slot. */
static inline void
callout_next_forget(const callout_impl_t *c)
{
	struct callout_cpu *cc = c->c_cpu;

	if (!cc->cc_next_none && cc->cc_next_time == c->c_time)
		cc->cc_next_gen = 0;
}
/*
 * A remote CPU can shorten the deadline after the idle CPU has checked
 * the wheel.  Publish the proposed sleep and check it under cc_lock.
 * cidle masks interrupts and uses MWAIT with interrupt break, so even
 * an IPI sent before MWAIT wakes the CPU.  One kick suffices until the
 * next idle check.  The first hardclock clears any stale proposal.
 */
static inline void
callout_wake_earlier(struct callout_cpu *cc, const callout_impl_t *c)
{
#if defined(__amd64__) && defined(MULTIPROCESSOR)
	if (cc->cc_idle_ticks > 1 && !cc->cc_idle_kicked &&
	    cc->cc_cpu != curcpu() &&
	    (int)((unsigned)c->c_time - cc->cc_ticks) < cc->cc_idle_ticks &&
	    callout_next_honoured(c)) {
		cc->cc_idle_kicked = true;
		cpu_kick(cc->cc_cpu);
	}
#endif
}

/*
 * A remote CPU can schedule on a wheel stopped in idle. Do not charge
 * the new timeout for whole ticks that elapsed before it was scheduled.
 * Measure from the proposal under cc_lock, including after an IPI. The
 * first hardclock freezes this estimate for the rest of the replay.
 *
 * The replay of the clock also credits cc_idle_back, the time before
 * the idle entry.  The estimate can exceed the proposed sleep by the
 * wake latency.
 */
static int
callout_idle_age(const struct callout_cpu *cc)
{
	struct bintime age;
	uint64_t ticks;

	binuptime(&age);
	bintime_sub(&age, &cc->cc_idle_start);
	if (age.sec < 0)
		return (int)(cc->cc_idle_back >> 32);
	if ((uint64_t)age.sec >= (uint64_t)(INT_MAX / 2) / hz)
		return INT_MAX / 2;
	ticks = ((uint64_t)age.sec * hz << 32) + (age.frac >> 32) * hz +
	    cc->cc_idle_back;
	return (int)(ticks >> 32);
}

/*
 * The most time before the idle entry that the clock credits to a sleep,
 * in ticks.  The x86 LAPIC credits less than one tick of remainder from
 * earlier sleeps and less than one tick of the interval that was running
 * at the entry.
 */
#define	CALLOUT_IDLE_BACKMAX	2

/*
 * Set the idle start of the current CPU to the present time.  Assume the
 * largest credit of time before the entry until the clock reports the
 * real one.
 */
static void
callout_idle_mark(struct callout_cpu *cc)
{

	binuptime(&cc->cc_idle_start);
	cc->cc_idle_back = (uint64_t)CALLOUT_IDLE_BACKMAX << 32;
}

/*
 * Set the time before the idle entry that the clock of the current CPU
 * credits to the sleep to NUM/DEN ticks.  NUM/DEN is at most
 * CALLOUT_IDLE_BACKMAX ticks.
 */
void callout_idle_backdate(uint32_t, uint32_t);

void
callout_idle_backdate(uint32_t num, uint32_t den)
{
	struct callout_cpu *cc = curcpu()->ci_data.cpu_callout;
	uint64_t back;

	if (den == 0)
		return;
	back = ((uint64_t)num << 32) / den;
	if (back > (uint64_t)CALLOUT_IDLE_BACKMAX << 32)
		back = (uint64_t)CALLOUT_IDLE_BACKMAX << 32;
	mutex_spin_enter(cc->cc_lock);
	if (cc->cc_idle_ticks > 1)
		cc->cc_idle_back = back;
	mutex_spin_exit(cc->cc_lock);
}

static inline int
callout_deadline(callout_impl_t *c, int to_ticks, struct callout_cpu *cc)
{
	u_int deadline = lpsched_coalesce(c, to_ticks, cc->cc_ticks);

	if (__predict_false((cc->cc_idle_ticks > 1 || cc->cc_replay > 0) &&
	    to_ticks != 0 && cc->cc_cpu != curcpu())) {
		int age = cc->cc_idle_ticks > 1 ? callout_idle_age(cc) :
		    cc->cc_replay;
		u_int room = INT_MAX - (deadline - cc->cc_ticks);

		deadline += MIN((u_int)age, room);
	}
	return deadline;
}

/*
 * callout_schedule_locked:
 *
 *	Schedule a callout to run.  The function and argument must
 *	already be set in the callout structure.  Must be called with
 *	callout_lock.
 */
static void
callout_schedule_locked(callout_impl_t *c, kmutex_t *lock, int to_ticks)
{
	struct callout_cpu *cc, *occ;
	int old_time;

	SDT_PROBE5(sdt, kernel, callout, schedule,
	    c, c->c_func, c->c_arg, c->c_flags, to_ticks);

	KASSERT(to_ticks >= 0);
	KASSERT(c->c_func != NULL);

	/* Initialize the time here, it won't change. */
	occ = c->c_cpu;
	c->c_flags &= ~(CALLOUT_FIRED | CALLOUT_INVOKING);

	/*
	 * If this timeout is already scheduled and now is moved
	 * earlier, reschedule it now.  Otherwise leave it in place
	 * and let it be rescheduled later.
	 */
	if ((c->c_flags & CALLOUT_PENDING) != 0) {
		/* Leave on existing CPU. */
		old_time = c->c_time;
		c->c_time = callout_deadline(c, to_ticks, occ);
		if ((int)((unsigned)c->c_time - (unsigned)old_time) < 0) {
			CIRCQ_REMOVE(&c->c_list);
			CIRCQ_INSERT(&c->c_list, &occ->cc_todo);
			callout_wake_earlier(occ, c);
		} else if (old_time != c->c_time && !occ->cc_next_none &&
		    occ->cc_next_time == old_time) {
			occ->cc_next_gen = 0;
		}
		mutex_spin_exit(lock);
		return;
	}

	cc = curcpu()->ci_data.cpu_callout;
	if ((c->c_flags & CALLOUT_BOUND) != 0 || cc == occ ||
	    !mutex_tryenter(cc->cc_lock)) {
		/* Leave on existing CPU. */
		c->c_time = callout_deadline(c, to_ticks, occ);
		c->c_flags |= CALLOUT_PENDING;
		CIRCQ_INSERT(&c->c_list, &occ->cc_todo);
		callout_wake_earlier(occ, c);
	} else {
		/* Move to this CPU. */
		c->c_cpu = cc;
		c->c_time = lpsched_coalesce(c, to_ticks, cc->cc_ticks);
		c->c_flags |= CALLOUT_PENDING;
		CIRCQ_INSERT(&c->c_list, &cc->cc_todo);
		mutex_spin_exit(cc->cc_lock);
		SDT_PROBE6(sdt, kernel, callout, migrate,
		    c, c->c_func, c->c_arg, c->c_flags,
		    occ->cc_cpu, cc->cc_cpu);
	}
	mutex_spin_exit(lock);
}

/*
 * callout_reset:
 *
 *	Reset a callout structure with a new function and argument, and
 *	schedule it to run.
 */
void
callout_reset(callout_t *cs, int to_ticks, void (*func)(void *), void *arg)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT(func != NULL);

	lock = callout_lock(c);
	SDT_PROBE4(sdt, kernel, callout, setfunc,  cs, func, arg, c->c_flags);
	c->c_func = func;
	c->c_arg = arg;
	callout_schedule_locked(c, lock, to_ticks);
}

/*
 * callout_schedule:
 *
 *	Schedule a callout to run.  The function and argument must
 *	already be set in the callout structure.
 */
void
callout_schedule(callout_t *cs, int to_ticks)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	callout_schedule_locked(c, lock, to_ticks);
}

static inline void
callout_cancel_pending(callout_impl_t *c)
{

	if ((c->c_flags & CALLOUT_PENDING) != 0) {
		callout_next_forget(c);
		CIRCQ_REMOVE(&c->c_list);
	}
}
/*
 * callout_stop:
 *
 *	Try to cancel a pending callout.  It may be too late: the callout
 *	could be running on another CPU.  If called from interrupt context,
 *	the callout could already be in progress at a lower priority.
 */
bool
callout_stop(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool expired;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);

	callout_cancel_pending(c);
	expired = ((c->c_flags & CALLOUT_FIRED) != 0);
	c->c_flags &= ~(CALLOUT_PENDING|CALLOUT_FIRED);

	SDT_PROBE5(sdt, kernel, callout, stop,
	    c, c->c_func, c->c_arg, c->c_flags, expired);

	mutex_spin_exit(lock);

	return expired;
}

/*
 * callout_halt:
 *
 *	Cancel a pending callout.  If in-flight, block until it completes.
 *	May not be called from a hard interrupt handler.  If the callout
 * 	can take locks, the caller of callout_halt() must not hold any of
 *	those locks, otherwise the two could deadlock.  If 'interlock' is
 *	non-NULL and we must wait for the callout to complete, it will be
 *	released and re-acquired before returning.
 */
bool
callout_halt(callout_t *cs, void *interlock)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT(!cpu_intr_p());
	KASSERT(interlock == NULL || mutex_owned(interlock));

	/* Fast path. */
	lock = callout_lock(c);
	SDT_PROBE4(sdt, kernel, callout, halt,
	    c, c->c_func, c->c_arg, c->c_flags);
	callout_cancel_pending(c);
	c->c_flags &= ~(CALLOUT_PENDING|CALLOUT_FIRED);
	if (__predict_false(callout_running_somewhere_else(c, c->c_cpu))) {
		callout_wait(c, interlock, lock);
		return true;
	}
	SDT_PROBE5(sdt, kernel, callout, halt__done,
	    c, c->c_func, c->c_arg, c->c_flags, /*expired*/false);
	mutex_spin_exit(lock);
	return false;
}

/*
 * callout_wait:
 *
 *	Slow path for callout_halt().  Deliberately marked __noinline to
 *	prevent unneeded overhead in the caller.
 */
static void __noinline
callout_wait(callout_impl_t *c, void *interlock, kmutex_t *lock)
{
	struct callout_cpu *cc;
	struct lwp *l;
	kmutex_t *relock;
	int nlocks;

	l = curlwp;
	relock = NULL;
	for (;;) {
		/*
		 * At this point we know the callout is not pending, but it
		 * could be running on a CPU somewhere.  That can be curcpu
		 * in a few cases:
		 *
		 * - curlwp is a higher priority soft interrupt
		 * - the callout blocked on a lock and is currently asleep
		 * - the callout itself has called callout_halt() (nice!)
		 */
		cc = c->c_cpu;
		if (__predict_true(!callout_running_somewhere_else(c, cc)))
			break;

		/* It's running - need to wait for it to complete. */
		if (interlock != NULL) {
			/*
			 * Avoid potential scheduler lock order problems by
			 * dropping the interlock without the callout lock
			 * held; then retry.
			 */
			mutex_spin_exit(lock);
			mutex_exit(interlock);
			relock = interlock;
			interlock = NULL;
		} else {
			/* XXX Better to do priority inheritance. */
			KASSERT(l->l_wchan == NULL);
			cc->cc_nwait++;
			cc->cc_ev_block.ev_count++;
			nlocks = sleepq_enter(&cc->cc_sleepq, l, cc->cc_lock);
			sleepq_enqueue(&cc->cc_sleepq, cc, "callout",
			    &callout_syncobj, false);
			sleepq_block(0, false, &callout_syncobj, nlocks);
		}

		/*
		 * Re-lock the callout and check the state of play again.
		 * It's a common design pattern for callouts to re-schedule
		 * themselves so put a stop to it again if needed.
		 */
		lock = callout_lock(c);
		callout_cancel_pending(c);
		c->c_flags &= ~(CALLOUT_PENDING|CALLOUT_FIRED);
	}

	SDT_PROBE5(sdt, kernel, callout, halt__done,
	    c, c->c_func, c->c_arg, c->c_flags, /*expired*/true);

	mutex_spin_exit(lock);
	if (__predict_false(relock != NULL))
		mutex_enter(relock);
}

#ifdef notyet
/*
 * callout_bind:
 *
 *	Bind a callout so that it will only execute on one CPU.
 *	The callout must be stopped, and must be MPSAFE.
 *
 *	XXX Disabled for now until it is decided how to handle
 *	offlined CPUs.  We may want weak+strong binding.
 */
void
callout_bind(callout_t *cs, struct cpu_info *ci)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	struct callout_cpu *cc;
	kmutex_t *lock;

	KASSERT((c->c_flags & CALLOUT_PENDING) == 0);
	KASSERT(c->c_cpu->cc_active != c);
	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT((c->c_flags & CALLOUT_MPSAFE) != 0);

	lock = callout_lock(c);
	cc = ci->ci_data.cpu_callout;
	c->c_flags |= CALLOUT_BOUND;
	if (c->c_cpu != cc) {
		/*
		 * Assigning c_cpu effectively unlocks the callout
		 * structure, as we don't hold the new CPU's lock.
		 * Issue memory barrier to prevent accesses being
		 * reordered.
		 */
		membar_exit();
		c->c_cpu = cc;
	}
	mutex_spin_exit(lock);
}
#endif

void
callout_setfunc(callout_t *cs, void (*func)(void *), void *arg)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	KASSERT(func != NULL);

	lock = callout_lock(c);
	SDT_PROBE4(sdt, kernel, callout, setfunc,  cs, func, arg, c->c_flags);
	c->c_func = func;
	c->c_arg = arg;
	mutex_spin_exit(lock);
}

bool
callout_expired(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & CALLOUT_FIRED) != 0);
	mutex_spin_exit(lock);

	return rv;
}

bool
callout_active(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & (CALLOUT_PENDING|CALLOUT_FIRED)) != 0);
	mutex_spin_exit(lock);

	return rv;
}

bool
callout_pending(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & CALLOUT_PENDING) != 0);
	mutex_spin_exit(lock);

	return rv;
}

bool
callout_invoking(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;
	bool rv;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	rv = ((c->c_flags & CALLOUT_INVOKING) != 0);
	mutex_spin_exit(lock);

	return rv;
}

void
callout_ack(callout_t *cs)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);

	lock = callout_lock(c);
	c->c_flags &= ~CALLOUT_INVOKING;
	mutex_spin_exit(lock);
}

/*
 * callout_hardclock:
 *
 *	Called from hardclock() once every tick.  We schedule a soft
 *	interrupt if there is work to be done.
 */
void
callout_hardclock(void)
{
	struct callout_cpu *cc;
	int needsoftclock, ticks;

	cc = curcpu()->ci_data.cpu_callout;
	mutex_spin_enter(cc->cc_lock);

	if (cc->cc_idle_ticks > 1)
		cc->cc_replay = callout_idle_age(cc);
	if (cc->cc_replay > 0)
		cc->cc_replay--;
	cc->cc_idle_ticks = 0;
	ticks = ++cc->cc_ticks;
	/* A busy CPU may not recheck the cache for half a tick wrap. */
	if (!cc->cc_next_none && ticks == cc->cc_next_time)
		cc->cc_next_gen = 0;

	MOVEBUCKET(cc, 0, ticks);
	if (MASKWHEEL(0, ticks) == 0) {
		MOVEBUCKET(cc, 1, ticks);
		if (MASKWHEEL(1, ticks) == 0) {
			MOVEBUCKET(cc, 2, ticks);
			if (MASKWHEEL(2, ticks) == 0)
				MOVEBUCKET(cc, 3, ticks);
		}
	}

	needsoftclock = !CIRCQ_EMPTY(&cc->cc_todo);
	mutex_spin_exit(cc->cc_lock);

	if (needsoftclock)
		softint_schedule(callout_sih);
}

/*
 * callout_next_ticks:
 *
 *	Return the number of hardclock ticks until the next callout is due on
 *	the current CPU, or a large value (>= CALLOUT_NO_NEXT) if there are
 *	none.  Used by the tickless idle path to bound how long it may stop
 *	the periodic tick.  O(BUCKETS + ncallouts); called only on idle entry.
 */
#define CALLOUT_NO_NEXT	0x3fffffff

int callout_next_ticks(void);
int callout_next_ticks_limit(int, int);

static int callout_idle_file = 1;

/*
 * LispBSD: kern.callout_deferrable.  1 (default): callouts marked
 * CALLOUT_DEFERRABLE do not bound the tickless idle sleep; they run when
 * the CPU wakes for something else, at most machdep.cidle.maxskip ticks
 * late.  0: every callout counts, for A/B measurement.
 */
int callout_deferrable_enabled = 1;
/* Bumped when the deferrable policy changes: every CPU's cache is stale. */
static volatile u_int callout_next_gen = 1;

static int
sysctl_kern_callout_deferrable(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int t = callout_deferrable_enabled, error;

	node.sysctl_data = &t;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	callout_deferrable_enabled = (t != 0);
	/* The policy is visible before the generation that names it. */
	membar_release();
	/* Skip 0, the "never computed" value. */
	if (atomic_inc_uint_nv(&callout_next_gen) == 0)
		atomic_inc_uint(&callout_next_gen);
	return 0;
}

/* Sum a per-CPU uint64_t counter of struct callout_cpu (field offset). */
static uint64_t
callout_cpu_sum(size_t off)
{
	CPU_INFO_ITERATOR cii;
	struct cpu_info *ci;
	uint64_t sum = 0;

	for (CPU_INFO_FOREACH(cii, ci)) {
		struct callout_cpu *cc = ci->ci_data.cpu_callout;
		if (cc != NULL)
			sum += *(volatile uint64_t *)((char *)cc + off);
	}
	return sum;
}

static int
sysctl_kern_callout_deferred(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	uint64_t v = callout_cpu_sum(offsetof(struct callout_cpu,
	    cc_deferred_skips));

	node.sysctl_data = &v;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static int
sysctl_kern_callout_nextcache(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	char buf[64];

	snprintf(buf, sizeof(buf), "hits=%" PRIu64 " scans=%" PRIu64,
	    callout_cpu_sum(offsetof(struct callout_cpu, cc_next_hits)),
	    callout_cpu_sum(offsetof(struct callout_cpu, cc_next_scans)));
	node.sysctl_data = buf;
	node.sysctl_size = strlen(buf) + 1;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

SYSCTL_SETUP(sysctl_kern_callout_setup, "kern.callout_deferrable")
{
	sysctl_createv(clog, 0, NULL, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "callout_idle_file",
	    SYSCTL_DESCR("File future callouts on entry to tickless idle"),
	    NULL, 0, &callout_idle_file, 0, CTL_KERN, CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, NULL, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "callout_deferrable",
	    SYSCTL_DESCR("Deferrable callouts do not wake an idle CPU (1) or do (0)"),
	    sysctl_kern_callout_deferrable, 0, NULL, 0,
	    CTL_KERN, CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, NULL, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_QUAD,
	    "callout_deferred",
	    SYSCTL_DESCR("Deferrable callouts passed over by the idle path"),
	    sysctl_kern_callout_deferred, 0, NULL, 0,
	    CTL_KERN, CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, NULL, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_STRING,
	    "callout_nextcache",
	    SYSCTL_DESCR("Idle next-deadline cache: answered from cache / full scans"),
	    sysctl_kern_callout_nextcache, 0, NULL, 0,
	    CTL_KERN, CTL_CREATE, CTL_EOL);
}

/*
 * callout_setdeferrable:
 *
 *	Mark (or unmark) a callout as deferrable.  For callouts owned by
 *	threads that sleep with a timeout (the LWP's l_timeout_ch) and for
 *	callouts initialised elsewhere.
 */
void
callout_setdeferrable(callout_t *cs, bool deferrable)
{
	callout_impl_t *c = (callout_impl_t *)cs;
	kmutex_t *lock;

	KASSERT(c->c_magic == CALLOUT_MAGIC);
	lock = callout_lock(c);
	if (deferrable != ((c->c_flags & CALLOUT_DEFERRABLE) != 0)) {
		if (deferrable)
			c->c_flags |= CALLOUT_DEFERRABLE;
		else
			c->c_flags &= ~CALLOUT_DEFERRABLE;
		if ((c->c_flags & CALLOUT_PENDING) != 0) {
			if (deferrable) {
				callout_next_forget(c);
			} else {
				c->c_cpu->cc_next_gen = 0;
				callout_wake_earlier(c->c_cpu, c);
			}
		}
	}
	mutex_spin_exit(lock);
}

/* Is callout C one the tickless idle must wake for? */
static inline bool
callout_next_honoured(const callout_impl_t *c)
{

	return !callout_deferrable_enabled ||
	    (c->c_flags & CALLOUT_DEFERRABLE) == 0;
}

/*
 * A callout went into CC's wheel: keep the cached earliest exact-or-early.
 * Called with cc_lock held.
 */
static inline void
callout_next_note(struct callout_cpu *cc, const callout_impl_t *c)
{

	if (cc->cc_next_gen != callout_next_gen || !callout_next_honoured(c))
		return;
	/* Compare delays so a new INT_MAX timeout cannot hide an expiry. */
	if (cc->cc_next_none ||
	    (int)((unsigned)c->c_time - cc->cc_ticks) <
	    (int)((unsigned)cc->cc_next_time - cc->cc_ticks)) {
		cc->cc_next_none = false;
		cc->cc_next_time = c->c_time;
	}
}

static inline void
callout_file(struct callout_cpu *cc, callout_impl_t *c, int delta)
{

	KASSERT(delta > 0);
	CIRCQ_INSERT(&c->c_list, BUCKET(cc, delta, c->c_time));
	callout_next_note(cc, c);
}

/*
 * New callouts wait on cc_todo until softclock runs.  Put future
 * callouts on the wheel here to avoid a tick just to run softclock.
 * Bound the work with interrupts masked.  Stop at the first callout
 * due by the next tick so softclock runs those callbacks in order.
 */
static void
callout_idle_drain(struct callout_cpu *cc)
{
	callout_impl_t *c;
	int delta, i;

	for (i = 0; i < 8 && !CIRCQ_EMPTY(&cc->cc_todo); i++) {
		c = CIRCQ_FIRST(&cc->cc_todo);
		delta = (int)((unsigned)c->c_time - cc->cc_ticks);
		if (delta <= 1)
			break;
		CIRCQ_REMOVE(&c->c_list);
		callout_file(cc, c, delta);
	}
}

int
callout_next_ticks(void)
{

	return callout_next_ticks_limit(1, INT_MAX);
}

/* Publish only the interval cidle might actually stop the tick for. */
int
callout_next_ticks_limit(int minskip, int maxskip)
{
	struct callout_cpu *cc = curcpu()->ci_data.cpu_callout;
	struct callout_circq *b, *p;
	callout_impl_t *c;
	int i, delta, best = CALLOUT_NO_NEXT;
	bool none = true;
	int earliest = 0;
	u_int gen;
	uint64_t skipped = 0;

	mutex_spin_enter(cc->cc_lock);
	if (!CIRCQ_EMPTY(&cc->cc_todo)) {
		if (callout_idle_file)
			callout_idle_drain(cc);
		if (!CIRCQ_EMPTY(&cc->cc_todo)) {
			best = 0;
			goto out;
		}
	}
	/*
	 * Read the generation after filing.  If the policy changed during
	 * insertion, callout_next_note() may have skipped a cache update.
	 * Read the policy after the generation so that a later change
	 * invalidates the result of the scan.
	 */
	gen = callout_next_gen;
	membar_acquire();
	if (cc->cc_next_gen == gen) {
		if (cc->cc_next_none) {
			cc->cc_next_hits++;
			goto out;
		}
		delta = (int)((unsigned)cc->cc_next_time -
		    (unsigned)cc->cc_ticks);
		if (delta > 0) {
			cc->cc_next_hits++;
			best = delta;
			goto out;
		}
		/* The cached one has run or was early: look again. */
	}
	cc->cc_next_scans++;
	for (i = 0; i < BUCKETS; i++) {
		b = &cc->cc_wheel[i];
		for (p = b->cq_next_l; p != b; p = p->cq_next_l) {
			c = (callout_impl_t *)p;
			if (!callout_next_honoured(c)) {
				skipped++;
				continue;
			}
			delta = (int)((unsigned)c->c_time -
			    (unsigned)cc->cc_ticks);
			if (none || delta < best) {
				best = delta;
				earliest = c->c_time;
				none = false;
			}
		}
	}
	cc->cc_deferred_skips += skipped;
	cc->cc_next_gen = gen;
	cc->cc_next_none = none;
	cc->cc_next_time = earliest;
out:
	if (best > maxskip)
		best = maxskip;
	cc->cc_idle_ticks = best < minskip ? 0 : best;
	cc->cc_idle_kicked = false;
	cc->cc_replay = 0;
	if (cc->cc_idle_ticks > 1)
		callout_idle_mark(cc);
	mutex_spin_exit(cc->cc_lock);
	if (best < 0)
		best = 0;
	return best;
}

/*
 * callout_softclock:
 *
 *	Soft interrupt handler, scheduled above if there is work to
 * 	be done.  Callouts are made in soft interrupt context.
 */
static void
callout_softclock(void *v)
{
	callout_impl_t *c;
	struct callout_cpu *cc;
	void (*func)(void *);
	void *arg;
	int mpsafe, count, ticks, delta;
	u_int flags __unused;
	lwp_t *l;

	l = curlwp;
	KASSERT(l->l_cpu == curcpu());
	cc = l->l_cpu->ci_data.cpu_callout;

	mutex_spin_enter(cc->cc_lock);
	cc->cc_lwp = l;
	while (!CIRCQ_EMPTY(&cc->cc_todo)) {
		c = CIRCQ_FIRST(&cc->cc_todo);
		KASSERT(c->c_magic == CALLOUT_MAGIC);
		KASSERT(c->c_func != NULL);
		KASSERT(c->c_cpu == cc);
		KASSERT((c->c_flags & CALLOUT_PENDING) != 0);
		KASSERT((c->c_flags & CALLOUT_FIRED) == 0);
		CIRCQ_REMOVE(&c->c_list);

		/* If due run it, otherwise insert it into the right bucket. */
		ticks = cc->cc_ticks;
		delta = (int)((unsigned)c->c_time - (unsigned)ticks);
		if (delta > 0) {
			callout_file(cc, c, delta);
			continue;
		}
		if (delta < 0)
			cc->cc_ev_late.ev_count++;

		c->c_flags = (c->c_flags & ~CALLOUT_PENDING) |
		    (CALLOUT_FIRED | CALLOUT_INVOKING);
		mpsafe = (c->c_flags & CALLOUT_MPSAFE);
		func = c->c_func;
		arg = c->c_arg;
		cc->cc_active = c;
		flags = c->c_flags;

		mutex_spin_exit(cc->cc_lock);
		KASSERT(func != NULL);
		SDT_PROBE4(sdt, kernel, callout, entry,  c, func, arg, flags);
		if (__predict_false(!mpsafe)) {
			KERNEL_LOCK(1, NULL);
			(*func)(arg);
			KERNEL_UNLOCK_ONE(NULL);
		} else
			(*func)(arg);
		SDT_PROBE4(sdt, kernel, callout, return,  c, func, arg, flags);
		KASSERTMSG(l->l_blcnt == 0,
		    "callout %p func %p leaked %d biglocks",
		    c, func, l->l_blcnt);
		mutex_spin_enter(cc->cc_lock);

		/*
		 * We can't touch 'c' here because it might be
		 * freed already.  If LWPs waiting for callout
		 * to complete, awaken them.
		 */
		cc->cc_active = NULL;
		if ((count = cc->cc_nwait) != 0) {
			cc->cc_nwait = 0;
			/* sleepq_wake() drops the lock. */
			sleepq_wake(&cc->cc_sleepq, cc, count, cc->cc_lock);
			mutex_spin_enter(cc->cc_lock);
		}
	}
	cc->cc_lwp = NULL;
	mutex_spin_exit(cc->cc_lock);
}
#endif /* !CRASH */

#ifdef DDB
static void
db_show_callout_bucket(struct callout_cpu *cc, struct callout_circq *kbucket,
    struct callout_circq *bucket)
{
	callout_impl_t *c, ci;
	db_expr_t offset;
	const char *name;
	static char question[] = "?";
	int b;

	if (CIRCQ_LAST(bucket, kbucket))
		return;

	for (c = CIRCQ_FIRST(bucket); /*nothing*/; c = CIRCQ_NEXT(&c->c_list)) {
		db_read_bytes((db_addr_t)c, sizeof(ci), (char *)&ci);
		c = &ci;
		db_find_sym_and_offset((db_addr_t)(intptr_t)c->c_func, &name,
		    &offset);
		name = name ? name : question;
		b = (bucket - cc->cc_wheel);
		if (b < 0)
			b = -WHEELSIZE;
		db_printf("%9d %2d/%-4d %16lx  %s\n",
		    c->c_time - cc->cc_ticks, b / WHEELSIZE, b,
		    (u_long)c->c_arg, name);
		if (CIRCQ_LAST(&c->c_list, kbucket))
			break;
	}
}

void
db_show_callout(db_expr_t addr, bool haddr, db_expr_t count, const char *modif)
{
	struct callout_cpu *cc;
	struct cpu_info *ci;
	int b;

#ifndef CRASH
	db_printf("hardclock_ticks now: %d\n", getticks());
#endif
	db_printf("    ticks  wheel               arg  func\n");

	/*
	 * Don't lock the callwheel; all the other CPUs are paused
	 * anyhow, and we might be called in a circumstance where
	 * some other CPU was paused while holding the lock.
	 */
	for (ci = db_cpu_first(); ci != NULL; ci = db_cpu_next(ci)) {
		db_read_bytes((db_addr_t)ci +
		    offsetof(struct cpu_info, ci_data.cpu_callout),
		    sizeof(cc), (char *)&cc);
		db_read_bytes((db_addr_t)cc, sizeof(ccb), (char *)&ccb);
		db_show_callout_bucket(&ccb, &cc->cc_todo, &ccb.cc_todo);
	}
	for (b = 0; b < BUCKETS; b++) {
		for (ci = db_cpu_first(); ci != NULL; ci = db_cpu_next(ci)) {
			db_read_bytes((db_addr_t)ci +
			    offsetof(struct cpu_info, ci_data.cpu_callout),
			    sizeof(cc), (char *)&cc);
			db_read_bytes((db_addr_t)cc, sizeof(ccb), (char *)&ccb);
			db_show_callout_bucket(&ccb, &cc->cc_wheel[b],
			    &ccb.cc_wheel[b]);
		}
	}
}
#endif /* DDB */
