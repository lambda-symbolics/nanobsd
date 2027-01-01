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
	return 0;
}
