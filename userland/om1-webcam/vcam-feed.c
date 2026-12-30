#include <sys/ioctl.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <stdint.h>
#include "vcamio.h"
int main(int argc, char **argv) {
	FILE *f = fopen(argv[1], "rb"); if (!f) return 1;
	fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
	unsigned char *b = malloc(n); fread(b, 1, n, f); fclose(f);
	int fd = open("/dev/vcam", O_WRONLY); if (fd < 0) { perror("vcam"); return 1; }
	struct vcam_format vf = { 640, 480, 2*1024*1024 };
	if (ioctl(fd, VCAMIOCSFORMAT, &vf) < 0) { perror("SFORMAT"); return 1; }
	int i; for (i = 0; i < 80; i++) { if (write(fd, b, n) < 0) perror("write"); usleep(100000); }
	struct vcam_state st; ioctl(fd, VCAMIOCGSTATE, &st);
	printf("feeder done: streaming=%u readers=%u frames=%llu dropped=%llu\n", st.streaming, st.readers, (unsigned long long)st.frames, (unsigned long long)st.dropped);
	return 0;
}
