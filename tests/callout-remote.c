/* Host harness for sh tests/callout-remote.sh. */
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdbool.h>

typedef unsigned u_int;
struct bintime { int sec; uint64_t frac; };
struct callout_cpu {
	u_int cc_ticks, cc_next_gen;
	int cc_next_time, cc_idle_ticks, cc_replay;
	bool cc_idle_kicked, cc_next_none;
	struct bintime cc_idle_start;
	uint64_t cc_idle_back;
	struct cpu_info *cc_cpu;
};
struct cpu_info { struct { struct callout_cpu *cpu_callout; } ci_data; };
typedef struct { int c_time; } callout_impl_t;
static struct cpu_info local, target, *current;
static struct bintime now;
static int kicks;
enum { hz = 100 };
#define MULTIPROCESSOR 1
#ifndef __amd64__
#define __amd64__ 1
#endif
#define curcpu() current
#define cpu_kick(cpu) (++kicks)
#define callout_next_honoured(c) true
#define lpsched_coalesce(c,t,n) ((void)(c), (n) + (t))
#define __predict_false(x) (x)
#define MIN(x,y) ((x) < (y) ? (x) : (y))
#define mutex_spin_enter(x) ((void)0)
#define mutex_spin_exit(x) ((void)0)
#define MOVEBUCKET(c,w,t) ((void)0)
#define MASKWHEEL(w,t) 1
#define CIRCQ_EMPTY(q) true
#define softint_schedule(s) ((void)0)
static void binuptime(struct bintime *t) { *t = now; }
static void bintime_sub(struct bintime *t, const struct bintime *v)
{
	t->sec -= v->sec + (t->frac < v->frac);
	t->frac -= v->frac;
}
#include "remote.h"

/* The uptime NS nanoseconds after 100 s, rounded up. */
static struct bintime at(uint64_t ns)
{
	return (struct bintime){ 100 + ns / 1000000000,
	    (ns % 1000000000) * UINT64_C(18446744073) + 1 };
}

/*
 * Test that a remote timeout never expires before the periodic tick would
 * expire it.  The clock credits CARRIED (tenths of a tick) of time before
 * the idle entry at 0 ns.  The credit is floor(CARRIED + time since entry)
 * ticks, as in lapic_tl_credit().  A timeout of K ticks scheduled at S needs
 * the credit at S plus K.  A boundary counts only one nanosecond after it,
 * as a bintime is not exact.
 */
static void
check_backdate(int carried)
{
	enum { tick = 1000000000 / hz, sleep = 50 };
	struct callout_cpu cc = { .cc_cpu = &target, .cc_ticks = 1000,
	    .cc_idle_ticks = sleep };
	callout_impl_t c;

	target.ci_data.cpu_callout = &cc;
	current = &target;
	now = at(0);
	callout_idle_mark(&cc);
	current = &local;
	/* Before the clock reports the credit. */
	for (int s = 0; s < tick; s += tick / 20) {
		int need = (carried * tick / 10 + s - 1) / tick + 3;

		now = at(s);
		c.c_time = callout_deadline(&c, 3, &cc);
		assert((int)(c.c_time - cc.cc_ticks) >= need);
	}
	current = &target;
	callout_idle_backdate(carried * 7, 70);
	current = &local;
	for (int s = 0; s < sleep * tick; s += tick / 20 + 1) {
		int need = (carried * tick / 10 + s - 1) / tick + 3;

		now = at(s);
		c.c_time = callout_deadline(&c, 3, &cc);
		assert((int)(c.c_time - cc.cc_ticks) >= need);
		assert((int)(c.c_time - cc.cc_ticks) <= need + 1);
	}
}

int main(void)
{
	struct callout_cpu cc = { .cc_cpu = &target, .cc_ticks = UINT_MAX - 20,
	    .cc_idle_ticks = 100, .cc_idle_start = { 2, UINT64_C(3) << 62 } };
	callout_impl_t c;
	target.ci_data.cpu_callout = &cc;
	current = &local;
	now = (struct bintime){ 3, UINT64_C(1) << 63 }; /* 75 ticks in */
	assert(callout_deadline(&c, 0, &cc) - cc.cc_ticks == 0);
	assert(callout_deadline(&c, INT_MAX, &cc) - cc.cc_ticks == INT_MAX);
	c.c_time = callout_deadline(&c, 25, &cc);
	callout_wake_earlier(&cc, &c);
	assert(kicks == 0 && c.c_time - cc.cc_ticks == 100);
	c.c_time = callout_deadline(&c, 10, &cc);
	callout_wake_earlier(&cc, &c);
	callout_wake_earlier(&cc, &c);
	assert(kicks == 1 && c.c_time - cc.cc_ticks == 85);
	for (int i = 0; i < 75; i++) {
		current = &target;
		callout_hardclock();
		current = &local;
		assert(callout_deadline(&c, 10, &cc) == c.c_time);
	}
	assert(c.c_time - cc.cc_ticks == 10);
	for (int carried = 0; carried < 20; carried++)
		check_backdate(carried);
	return 0;
}
