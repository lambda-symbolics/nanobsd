/* idle stop edge cases on /dev/audio: restart, blocked writer across pause, drain */
#include <sys/ioctl.h>
#include <sys/audioio.h>
#include <sys/sysctl.h>
#include <err.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int fd;
static char buf[192000];	/* 1 s at 48k/2ch/16 */
static int fails;

static double
now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static uint64_t
stops(void)
{
	uint64_t v = 0;
	size_t l = sizeof(v);
	sysctlbyname("hw.audio0.idle_stops", &v, &l, NULL, 0);
	return v;
}

static void
check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fflush(stdout);
	if (!ok)
		fails++;
}

static void
play(int secs)
{
	for (int i = 0; i < secs; i++)
		if (write(fd, buf, sizeof(buf)) != (ssize_t)sizeof(buf))
			err(1, "write");
}

static void
setpause(int p)
{
	struct audio_info ai;
	AUDIO_INITINFO(&ai);
	ai.play.pause = p;
	if (ioctl(fd, AUDIO_SETINFO, &ai) == -1)
		err(1, "pause");
}

static void *
writer(void *arg)
{
	double *t = arg;
	double t0 = now();
	play(8);
	*t = now() - t0;
	return NULL;
}

int
main(void)
{
	struct audio_info ai;
	double t0, t;
	uint64_t s0;
	pthread_t th;

	for (size_t i = 0; i < sizeof(buf) / 2; i++)	/* quiet 375 Hz square, not zeros */
		((int16_t *)buf)[i] = ((i / 2) / 64) & 1 ? 64 : -64;
	if ((fd = open("/dev/audio", O_WRONLY)) == -1)
		err(1, "open");
	AUDIO_INITINFO(&ai);
	ai.play.sample_rate = 48000; ai.play.channels = 2; ai.play.precision = 16;
	ai.play.encoding = AUDIO_ENCODING_SLINEAR_LE;
	if (ioctl(fd, AUDIO_SETINFO, &ai) == -1)
		err(1, "setinfo");

	/* 1: play, idle past the stop and the controller's power_save, play again */
	s0 = stops();
	play(2); ioctl(fd, AUDIO_DRAIN);
	sleep(20);
	check("1 idle stop happened while open", stops() == s0 + 1);
	t0 = now(); play(3); ioctl(fd, AUDIO_DRAIN); t = now() - t0;
	printf("     3 s after the stop took %.2f s\n", t);
	check("1 restart plays in real time", t > 2.8 && t < 3.6);

	/* 2: writer blocked on a full buffer while paused past the stop */
	s0 = stops();
	pthread_create(&th, NULL, writer, &t);
	sleep(2);
	setpause(1);
	sleep(12);
	check("2 paused writer: idle stop happened", stops() == s0 + 1);
	setpause(0);
	pthread_join(th, NULL);
	printf("     8 s writer with a 12 s pause took %.2f s\n", t);
	check("2 blocked writer resumes after unpause", t > 19.5 && t < 22);
	t0 = now(); ioctl(fd, AUDIO_DRAIN); t = now() - t0;
	check("2 drain after unpause returns", t < 3);

	/* 3: drain while stopped returns at once; odd-sized write then idle */
	sleep(8);
	t0 = now(); ioctl(fd, AUDIO_DRAIN); t = now() - t0;
	check("3 drain while stopped returns at once", t < 0.1);
	if (write(fd, buf, 1002) != 1002)
		err(1, "short write");
	t0 = now(); ioctl(fd, AUDIO_DRAIN); t = now() - t0;
	printf("     1002-byte write drained in %.3f s\n", t);
	check("3 short write after a stop drains", t < 1);

	/* 4: getinfo while stopped */
	if (ioctl(fd, AUDIO_GETINFO, &ai) == -1)
		err(1, "getinfo");
	check("4 getinfo works", 1);
	close(fd);
	printf("%d failures\n", fails);
	return fails != 0;
}
