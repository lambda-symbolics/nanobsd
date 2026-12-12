/* Host test for the 4BSD quantum check. Run sh tests/sched-solo.sh. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { SCHED_OTHER, SCHED_RR, SCHED_FIFO };
enum { SPCF_SEENRR = 1, SPCF_SHOULDYIELD = 2, SPCF_OFFLINE = 4, SPCF_IDLE = 8 };
enum { LP_TELEPORT = 1, sched_rrticks = 10 };
struct bintime { int sec; uint64_t frac; };
struct lwp {
	int l_class, l_pflag, l_dopreempt;
	void *l_target_cpu;
	struct bintime l_stime, l_rtime;
};
struct clockframe { bool user; };
struct schedstate_percpu {
	int spc_ticks, spc_count, spc_flags;
	void *spc_migrating;
};
struct cpu_info {
	bool first;
	int ci_want_resched;
	struct { int cpu_softints; } ci_data;
	struct schedstate_percpu ci_schedstate;
};
static int sched_solo, sched_solo_skips, locked;
#define CLKF_USERMODE(f) ((f)->user)
#define cpu_is_1stclass(c) ((c)->first)
#define atomic_inc_uint(p) (++*(p))
#define lwp_lock(l) assert(locked++ == 0)
#define lwp_unlock(l) assert(--locked == 0)
#define spc_lock(c) assert(locked++ == 0)
#define spc_unlock(c) assert(--locked == 0)
static struct bintime now;
static void binuptime(struct bintime *t) { *t = now; }
static void bintime_sub(struct bintime *t, const struct bintime *v)
{
	t->sec -= v->sec + (t->frac < v->frac);
	t->frac -= v->frac;
}
static void bintime_add(struct bintime *t, const struct bintime *v)
{
	t->frac += v->frac;
	t->sec += v->sec + (t->frac < v->frac);
}
#include "solo.h"

int main(void)
{
	const uint64_t quarter = UINT64_C(1) << 62;
	struct lwp l = { .l_stime = { 10, 3 * quarter }, .l_rtime = { 2, quarter } };
	struct cpu_info ci = { .first = true };
	struct clockframe f = { .user = true };
	struct schedstate_percpu *s = &ci.ci_schedstate;

	now.sec = 11;
	s->spc_flags = SPCF_SEENRR;
	assert(!hardclock_solo(&ci, &l, &f));
	sched_solo = 1;
	assert(hardclock_solo(&ci, &l, &f));
	assert(s->spc_ticks == sched_rrticks && s->spc_flags == SPCF_SEENRR);
	s->spc_ticks = 0;
#define CHECK_BUSY(field, value) do { \
	struct cpu_info c = ci; struct lwp t = l; struct clockframe frame = f; \
	field = (value); \
	assert(!hardclock_solo(&c, &t, &frame)); \
	assert(c.ci_schedstate.spc_ticks == 0 && !locked); \
} while (0)
	CHECK_BUSY(c.ci_schedstate.spc_count, 1);
	CHECK_BUSY(c.ci_schedstate.spc_flags, 0);
	CHECK_BUSY(c.ci_schedstate.spc_flags, SPCF_SEENRR | SPCF_SHOULDYIELD);
	CHECK_BUSY(c.ci_schedstate.spc_flags, SPCF_SEENRR | SPCF_OFFLINE);
	CHECK_BUSY(c.ci_schedstate.spc_migrating, &t);
	CHECK_BUSY(c.ci_want_resched, 1);
	CHECK_BUSY(c.ci_data.cpu_softints, 1);
	CHECK_BUSY(c.first, false);
	CHECK_BUSY(t.l_class, SCHED_RR);
	CHECK_BUSY(t.l_class, SCHED_FIFO);
	CHECK_BUSY(t.l_target_cpu, &ci);
	CHECK_BUSY(t.l_pflag, LP_TELEPORT);
	CHECK_BUSY(t.l_dopreempt, 1);
	CHECK_BUSY(frame.user, false);
	/* The running slice and the previous runtime now add up to 3 s. */
	now.frac = 2 * quarter;
	assert(!hardclock_solo(&ci, &l, &f));
	assert(!locked && sched_solo_skips == 1);
	return 0;
}
