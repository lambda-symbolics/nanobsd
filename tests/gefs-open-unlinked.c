/* Run in a scratch GEFS directory on NetBSD. Keep the fd, not the name. */
#include <sys/mman.h>
#include <sys/stat.h>
#include <err.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
main(void)
{
	char name[] = "unlinked.XXXXXX";
	char *p, *want;
	size_t i, len = 4 * (size_t)getpagesize();
	int fd;

	if ((fd = mkstemp(name)) == -1 || unlink(name) == -1)
		err(1, "open/unlink");
	if ((want = malloc(len)) == NULL)
		err(1, "malloc");
	for (i = 0; i < len; i++)
		want[i] = 1 + i % 123;
	if (write(fd, want, len) != (ssize_t)len || fsync(fd) == -1)
		err(1, "write/fsync");
	p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED || msync(p, len, MS_SYNC | MS_INVALIDATE) == -1)
		err(1, "map/invalidate");
	if (memcmp(p, want, len) != 0)
		errx(1, "contents lost after unlink and page eviction");
	if (munmap(p, len) == -1 || close(fd) == -1)
		err(1, "release");
	free(want);
	return 0;
}
