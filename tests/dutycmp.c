/* busy/sleep duty on one CPU; compare machdep.lpsched.cpu_idle and kern.cp_time */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/sched.h>
#include <pthread.h>
#include <sched.h>
#include <err.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define NC 8
static int cpu, busy_us, sleep_us;
static volatile int stop;

static uint64_t
now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

static void *
load(void *arg)
{
	cpuset_t *cs = cpuset_create();
	cpuset_set(cpu, cs);
	if (pthread_setaffinity_np(pthread_self(), cpuset_size(cs), cs))
		warnx("affinity");
	while (!stop) {
		uint64_t t = now_us();
		while (now_us() - t < (uint64_t)busy_us)
			;
		if (sleep_us)
			usleep(sleep_us);
	}
	return NULL;
}

static void
rd(uint64_t *idle, uint64_t *cp)
{
	size_t l = (NC + 1) * 8;
	if (sysctlbyname("machdep.lpsched.cpu_idle", idle, &l, NULL, 0) == -1)
		err(1, "cpu_idle");
	l = NC * CPUSTATES * 8;
	if (sysctlbyname("kern.cp_time", cp, &l, NULL, 0) == -1)
		err(1, "cp_time");
}

int
main(int argc, char **argv)
{
	uint64_t i0[NC + 1], i1[NC + 1], c0[NC * CPUSTATES], c1[NC * CPUSTATES];
	pthread_t t;
	int secs, c;

	if (argc != 5)
		errx(1, "usage: dutycmp cpu busy_us sleep_us secs");
	cpu = atoi(argv[1]); busy_us = atoi(argv[2]); sleep_us = atoi(argv[3]);
	secs = atoi(argv[4]);
	if (busy_us)
		pthread_create(&t, NULL, load, NULL);
	usleep(200000);
	rd(i0, c0);
	sleep(secs);
	rd(i1, c1);
	stop = 1;
	printf("busy %d sleep %d:\n", busy_us, sleep_us);
	for (c = 0; c < NC; c++) {
		uint64_t tot = 0, id;
		int s;
		for (s = 0; s < CPUSTATES; s++)
			tot += c1[c * CPUSTATES + s] - c0[c * CPUSTATES + s];
		id = c1[c * CPUSTATES + CP_IDLE] - c0[c * CPUSTATES + CP_IDLE];
		printf("  cpu%d measured %.3f  cp_time %.3f (%llu ticks)\n", c,
		    1.0 - (double)(i1[c + 1] - i0[c + 1]) / (double)(i1[0] - i0[0]),
		    tot ? 1.0 - (double)id / (double)tot : -1.0,
		    (unsigned long long)tot);
	}
	return 0;
}
