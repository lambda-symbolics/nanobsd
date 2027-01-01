/* Host test for sched_idle(). Run sh tests/sched-idle.sh. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

enum { CPUREL_CORE, CPUREL_PACKAGE, CPUREL_PACKAGE1ST };
enum { SPCF_OFFLINE = 1, SPCF_1STCLASS = 2, PS_NONE = 0, skim_interval = 10 };
struct lwp { int id; } job;
struct schedstate_percpu {
	struct lwp *spc_migrating;
	unsigned spc_flags, spc_count, spc_psid, spc_mcount, spc_nextskim;
};
static struct cpu_info {
	struct schedstate_percpu ci_schedstate;
	struct cpu_info *ci_package1st, *ci_sibling[3];
	int ci_nsibling[3];
} cpu[4], *caught;
static unsigned ticks;
#define curcpu() (&cpu[0])
#define getticks() ticks
#define mstohz(ms) (ms)
#define atomic_load_relaxed(p) (*(p))
#define spc_dlock(a, b) assert((a) != (b))
#define spc_unlock(c) assert((c) == curcpu())
#define sched_steal(a, b) (0)
#define lpsched_min_catch(a, b, have) (assert((have) != 0), 1U)
static struct cpu_info *sched_idle_migrate(void)
{
	cpu[0].ci_schedstate.spc_migrating = NULL;
	cpu[1].ci_schedstate.spc_mcount++;
	return &cpu[1];
}
static struct lwp *sched_catchlwp(struct cpu_info *ci)
{
	caught = ci;
	return &job;
}
#include "idle.h"

int main(void)
{
	cpu[0].ci_package1st = &cpu[0];
	cpu[0].ci_sibling[CPUREL_PACKAGE1ST] = &cpu[0];
	for (int i = 0; i < 4; i++)
		cpu[i].ci_sibling[CPUREL_PACKAGE] = &cpu[(i + 1) % 4];
	cpu[0].ci_schedstate.spc_migrating = &job;
	cpu[3].ci_schedstate.spc_mcount = 1;
	sched_idle();
	assert(caught == &cpu[3]); /* Skip migration destination this pass. */
	ticks += skim_interval;
	sched_idle();
	assert(caught == &cpu[1]);

	/* A deadline just after wrap must still throttle the next attempt. */
	ticks = cpu[0].ci_schedstate.spc_nextskim = UINT32_MAX - 4;
	sched_idle();
	caught = NULL;
	ticks++;
	sched_idle();
	assert(caught == NULL);
	ticks += skim_interval - 1;
	sched_idle();
	assert(caught == &cpu[1]);
	/* A missed deadline before wrap must not block a new search. */
	cpu[0].ci_schedstate.spc_nextskim = UINT32_MAX - 1;
	caught = NULL;
	sched_idle();
	assert(caught == &cpu[1]);
	return 0;
}
