#!/bin/sh
# Run from the repository root. Compile the kernel functions against fixtures.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cat >"$d/test.c" <<'C'
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/queue.h>
#define KASSERT assert
#ifndef __predict_true
#define __predict_true(x) (x)
#define __predict_false(x) (x)
#endif
#define lpsched_stat(x) ((void)0)
#define mstohz(ms) ((ms) / 10)
#define getticks() ticks
static int ticks, lpsched_enabled = 1, lpsched_coalesce_ms = 50;
typedef struct { int c_flags; } callout_impl_t;
enum { CALLOUT_SLACK = 1, CALLOUT_PRECISE = 2, SPCF_IDLE = 1,
    SPCF_OFFLINE = 2, LP_INTR = 4, LSSLEEP = 5, CPUREL_CORE = 0 };
struct lwp { int l_stat, l_pflag, l_psid, l_affinity; };
struct schedstate_percpu { int spc_flags, spc_count, spc_psid; };
struct cpu_info { struct schedstate_percpu ci_schedstate; struct cpu_info *ci_sibling[1]; };
#define lwp_locked(l, p) true
#define kcpuset_isset(set, cpu) ((set) & 1)
struct rtentry { LIST_HEAD(, rttimer) rt_timer; };
struct rttimer_queue {
	LIST_ENTRY(rttimer_queue) rtq_link;
	TAILQ_HEAD(, rttimer) rtq_head;
	int rtq_timeout, rtq_count;
};
struct rttimer {
	LIST_ENTRY(rttimer) rtt_link;
	TAILQ_ENTRY(rttimer) rtt_next;
	int rtt_time;
	struct rtentry *rtt_rt;
	struct rttimer_queue *rtt_queue;
	void (*rtt_func)(struct rtentry *, struct rttimer *);
};
struct work;
static LIST_HEAD(, rttimer_queue) rttimer_queue_head;
static struct rttimer_queue a, b;
static bool rt_timer_active;
static int locked, klocked, pending, time_uptime, fired;
static time_t rt_timer_due;
static int delay, expired;
#define hz 100
#define RT_ASSERT_WLOCK() assert(locked)
#define RT_WLOCK() assert(!locked++)
#define RT_UNLOCK() assert(!--locked)
#define RT_KLOCK() ((void)klocked++)
#define RT_KUNLOCK() assert(klocked-- > 0)
#define pool_get(p, f) malloc(sizeof(struct rttimer))
#define pool_put(p, r) free(r)
#define rt_ref(p) ((void)0)
#define RT_REFCNT_TRACE(p) ((void)0)
#define callout_reset(c, t, fn, arg) do { assert(locked && !pending++); delay = (t); } while (0)
#define callout_stop(c) (assert(locked && pending--), expired)
C
awk '/^(lpsched_coalesce|sched_migratable|lpsched_is_packed|lpsched_wake_local|rt_timer_rearm|rt_timer_queue_change|rt_timer_remove_all|rt_timer_add|rt_timer_work)\(/ {print prev; emit=1}
     emit {print; if ($0 == "}") emit=0} {prev=$0}' kernel/kern/kern_timeout.c \
    kernel/kern/kern_runq.c kernel/net/route.c >>"$d/test.c"
cat >>"$d/test.c" <<'C'
static void expire(struct rtentry *rt, struct rttimer *r)
{
	assert(!locked);
	fired++;
	if (r->rtt_queue == &b)
		assert(rt_timer_add(rt, expire, &a) == 0);
}
static void scan(int now)
{
	assert(pending == 1);
	pending = 0;
	time_uptime = now;
	rt_timer_work(NULL, NULL);
	assert(!locked && pending == rt_timer_active);
}
int main(void)
{
	callout_impl_t c = { CALLOUT_SLACK };
	ticks = 1;
	assert(lpsched_coalesce(&c, 9, 0) == 9);
	assert(lpsched_coalesce(&c, 10, 0) == 14);
	assert(lpsched_coalesce(&c, 10, INT_MAX) == INT_MIN + 13);
	assert(lpsched_coalesce(&c, INT_MAX, 0) == INT_MAX);
	ticks = INT_MAX;
	assert(lpsched_coalesce(&c, 10, 0) == 13);
	c.c_flags |= CALLOUT_PRECISE;
	assert(lpsched_coalesce(&c, 10, 0) == 10);
	c.c_flags = 0;
	assert(lpsched_coalesce(&c, 10, 0) == 10);

	struct cpu_info cpu = { { SPCF_IDLE, 0, 0 }, { &cpu } }, busy = {0};
	struct lwp l = { .l_stat = LSSLEEP };
	assert(lpsched_wake_local(&l, &cpu));
	l.l_affinity = 2;
	assert(!lpsched_wake_local(&l, &cpu));
	l.l_affinity = 0;
	cpu.ci_schedstate.spc_count = 1;
	assert(!lpsched_wake_local(&l, &cpu));
	cpu.ci_schedstate.spc_count = 0;
	cpu.ci_sibling[0] = &busy;
	assert(!lpsched_wake_local(&l, &cpu));

	struct rtentry rt = {0};
	TAILQ_INIT(&a.rtq_head);
	TAILQ_INIT(&b.rtq_head);
	LIST_INSERT_HEAD(&rttimer_queue_head, &b, rtq_link);
	LIST_INSERT_HEAD(&rttimer_queue_head, &a, rtq_link);
	assert(rt_timer_add(&rt, expire, &b) == 0);
	assert(rt_timer_add(&rt, expire, &b) == 0);
	scan(0);
	assert(!fired && b.rtq_count == 1);
	scan(1);
	assert(fired == 1 && a.rtq_count == 1);
	scan(2);
	assert(fired == 2 && !pending);
	assert(rt_timer_add(&rt, expire, &a) == 0);
	rt_timer_remove_all(&rt);
	assert(fired == 2 && !pending);
	rt_timer_queue_change(&a, 600);
	assert(rt_timer_add(&rt, expire, &a) == 0 && delay == 601 * hz);
	time_uptime = 12;
	rt_timer_queue_change(&a, 30);
	assert(delay == 21 * hz);
	/* A callback fired just as we tried to reschedule it. */
	expired = 1;
	rt_timer_queue_change(&a, 120);
	assert(!pending && rt_timer_active);
	rt_timer_queue_change(&a, 40);
	assert(!pending);
	expired = 0;
	rt_timer_work(NULL, NULL);
	assert(pending && delay == 31 * hz);
	scan(43);
	assert(fired == 3 && !pending);
}
C
"${CC:-cc}" -Wall -Werror -O2 "$d/test.c" -o "$d/test"
"$d/test"
