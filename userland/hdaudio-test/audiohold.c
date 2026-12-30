/* audiohold play_ms open_s pause_s: play silence, stay open, pause, close */
#include <sys/ioctl.h>
#include <sys/audioio.h>
#include <err.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
	struct audio_info ai;
	static char buf[192000];
	int fd, play_ms, open_s, pause_s, n;

	if (argc != 4)
		errx(1, "usage");
	play_ms = atoi(argv[1]); open_s = atoi(argv[2]); pause_s = atoi(argv[3]);
	if ((fd = open("/dev/audio", O_WRONLY)) == -1)
		err(1, "open");
	AUDIO_INITINFO(&ai);
	ai.play.sample_rate = 48000; ai.play.channels = 2; ai.play.precision = 16;
	ai.play.encoding = AUDIO_ENCODING_SLINEAR_LE;
	if (ioctl(fd, AUDIO_SETINFO, &ai) == -1)
		err(1, "setinfo");
	n = 192 * play_ms;
	while (n > 0) {
		int k = n > (int)sizeof(buf) ? (int)sizeof(buf) : n;
		if (write(fd, buf, k) != k)
			err(1, "write");
		n -= k;
	}
	ioctl(fd, AUDIO_DRAIN);
	fprintf(stderr, "played; open idle\n");
	sleep(open_s);
	AUDIO_INITINFO(&ai);
	ai.play.pause = 1;
	ioctl(fd, AUDIO_SETINFO, &ai);
	fprintf(stderr, "paused\n");
	sleep(pause_s);
	close(fd);
	fprintf(stderr, "closed\n");
	return 0;
}
