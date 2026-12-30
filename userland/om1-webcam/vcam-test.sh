#!/bin/sh
# vcam-test.sh: feed test.jpg to /dev/vcam at 10 fps for 8 s while reading frames from the video(4) device.
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/bin
dmesg | grep -E "vcam|video[0-9] at vcam" | tail -3
V=$(dmesg | grep -oE "video[0-9]+ at vcam0" | tail -1 | cut -d' ' -f1); echo "video node: $V"
[ -c /dev/vcam ] || mknod /dev/vcam c 370 0
ls -l /dev/vcam /dev/$V
cat > /var/tmp/vcam-feed.c <<'EOS'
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
EOS
cc -O2 -I/var/tmp -o /var/tmp/vcam-feed /var/tmp/vcam-feed.c || exit 1
/var/tmp/vcam-feed /var/tmp/test.jpg &
sleep 2
echo "reading 3 frames with dd:"; dd if=/dev/$V of=/var/tmp/vcam-out.bin bs=2m count=3 2>&1 | tail -1
wait
ls -la /var/tmp/vcam-out.bin | awk '{print "bytes read:", $5}'; od -A x -t x1 /var/tmp/vcam-out.bin | head -1
