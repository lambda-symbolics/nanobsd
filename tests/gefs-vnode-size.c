/* Run in a private GEFS mount. 'failure' requires a test-only module
 * returning Efull at the start of the partial-block rewrite for len=12345. */
#include <sys/mman.h>
#include <sys/stat.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
	char name[] = "size.XXXXXX";
	int fd = mkstemp(name);
	struct stat st;
	char *p, c;
	const int block = 16384, n = 4 * block;
	if (fd < 0) err(1, "mkstemp");
	if (ftruncate(fd, n) || fstat(fd, &st)) err(1, "sparse extend");
	if (st.st_size != n || st.st_blocks != 0) errx(1, "hole counted as data");
	if (pwrite(fd, "X", 1, n-1) != 1 || fsync(fd) || fstat(fd, &st)) err(1, "write");
	if (st.st_blocks != block / 512) errx(1, "wrong allocation after write: %lld", (long long)st.st_blocks);
	if ((p = mmap(NULL, n, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) err(1, "map");
	p[12344] = 'a'; p[12345] = 'b'; p[n-1] = 'c';
	if (argc == 2 && !strcmp(argv[1], "failure")) {
		if (ftruncate(fd, 12345) != -1 || errno != ENOSPC) errx(1, "expected ENOSPC");
		if (fstat(fd, &st) || st.st_size != n || p[12345] != 'b' || p[n-1] != 'c')
			errx(1, "failed shrink changed EOF or dirty tail");
	} else {
		if (ftruncate(fd, 12345) || fstat(fd, &st)) err(1, "shrink");
		if (st.st_size != 12345 || st.st_blocks != block / 512 || p[12344] != 'a')
			errx(1, "wrong size, allocation or prefix after shrink");
		if (ftruncate(fd, n) || pread(fd, &c, 1, 12345) != 1 || c || p[n-1])
			errx(1, "old tail after regrow");
	}
	if (munmap(p, n) || close(fd) || unlink(name)) err(1, "cleanup");
	return 0;
}
