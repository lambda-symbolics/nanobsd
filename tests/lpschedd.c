/* On NetBSD: cc -Wall -O2 -o test-load tests/lpschedd.c -lutil */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int fail_alloc = 1;
static uint64_t idle[3];
static size_t idle_bytes = sizeof(idle);
static const void *ticks;

static void *
test_calloc(size_t count, size_t size)
{
	return fail_alloc ? NULL : calloc(count, size);
}

static int
test_sysctl(const char *name, void *buf, size_t *len, const void *val, size_t n)
{
	assert(val == NULL && n == 0);
	if (strcmp(name, "machdep.lpsched.cpu_idle") == 0) {
		assert(*len == sizeof(idle));
		*len = idle_bytes;
		memcpy(buf, idle, *len);
	} else {
		assert(strcmp(name, "kern.cp_time") == 0);
		if (ticks == NULL)
			return -1;
		memcpy(buf, ticks, *len);
	}
	return 0;
}

#define main daemon_main
#define sysctlbyname test_sysctl
#define calloc test_calloc
#include "../userland/lpschedd.c"
#undef calloc
#undef sysctlbyname
#undef main

static void
check(double mean, double peak)
{
	double max;

	assert(cpu_busy(&max) == mean);
	assert(max == peak);
}

int
main(void)
{
	uint64_t states[2][CPUSTATES] = { { 0 } };

	debug = true;
	ncpu = 2;
	check(0, 0);
	fail_alloc = 0;
	check(0, 0);
	idle[0] = 100;
	idle[1] = 25;
	idle[2] = 75;
	check(0.5, 0.75);
	check(0, 0);

	/* Fall back to ticks after a short read. Weight CPUs by tick count. */
	idle_bytes -= sizeof(idle[0]);
	ticks = states;
	check(0, 0);
	states[0][CP_USER] = 16;
	states[1][CP_IDLE] = 48;
	check(0.25, 1);
	ticks = NULL;
	check(0, 0);
	states[0][CP_USER] += 16;
	ticks = states;
	check(0, 0);

	idle_bytes = sizeof(idle);
	idle[0] += 100;
	check(0, 0);
	idle[0] += 100;
	idle[1] += 101;
	check(0.5, 1);
	return 0;
}
