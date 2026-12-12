/*
 * Run ITERS xorshift steps once per period. Include the last idle
 * interval in the power measurement. Report CPU burst times in ms.
 */
#include <err.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static long
positive(const char *arg, long max)
{
	char *end;
	long val;

	errno = 0;
	val = strtol(arg, &end, 10);
	if (errno || *end != '\0' || val <= 0 || val > max)
		errx(1, "Expected an integer from 1 to %ld: %s", max, arg);
	return val;
}

static struct timespec
now(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
		err(1, "clock_gettime");
	return ts;
}

static int
cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

int
main(int argc, char **argv)
{
	int count = argc > 1 ? positive(argv[1], INT_MAX) : 60;
	long iters = argc > 2 ? positive(argv[2], LONG_MAX) : 100000000L;
	int period = argc > 3 ? positive(argv[3], INT_MAX) : 2000;
	struct timespec deadline, start, end;
	double *d, sum = 0;
	int error;
	volatile uint64_t sink;
	uint64_t x = 88172645463325252ULL;

	if (argc > 4)
		errx(1, "usage: burst [count [iters [period_ms]]]");
	d = calloc(count, sizeof(*d));
	if (d == NULL)
		err(1, "calloc");
	deadline = now();
	for (int i = 0; i < count; i++) {
		start = now();
		for (long j = 0; j < iters; j++) {
			x ^= x << 13;
			x ^= x >> 7;
			x ^= x << 17;
		}
		sink = x;
		end = now();
		d[i] = (end.tv_sec - start.tv_sec) * 1e3 +
		    (end.tv_nsec - start.tv_nsec) / 1e6;
		sum += d[i];

		deadline.tv_sec += period / 1000;
		deadline.tv_nsec += (period % 1000) * 1000000L;
		if (deadline.tv_nsec >= 1000000000L) {
			deadline.tv_nsec -= 1000000000L;
			deadline.tv_sec++;
		}
		do {
			error = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME,
			    &deadline, NULL);
		} while (error == EINTR);
		if (error != 0)
			errx(1, "clock_nanosleep: %s", strerror(error));
	}
	(void)sink;
	qsort(d, count, sizeof *d, cmp);
	printf("bursts=%d mean_ms=%.1f p95_ms=%.1f max_ms=%.1f\n", count,
	    sum / count, d[count - count / 20 - 1], d[count - 1]);
	free(d);
	return 0;
}
