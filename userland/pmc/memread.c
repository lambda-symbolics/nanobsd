/*
 * memread: print the 32-bit value at physical address PHYS + OFF, read
 * through /dev/mem.  OFF defaults to 0xfc.
 *
 * Usage: memread PHYS [OFF]
 */
#include <sys/mman.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
	uint64_t pa, base;
	uint32_t off;
	volatile uint8_t *m;
	int fd;

	if (argc < 2) {
		fprintf(stderr, "usage: memread PHYS [OFF]\n");
		return 1;
	}
	pa = strtoull(argv[1], NULL, 0);
	off = argc > 2 ? strtoul(argv[2], NULL, 0) : 0xfc;
	fd = open("/dev/mem", O_RDONLY);
	if (fd < 0) {
		perror("open /dev/mem");
		return 2;
	}
	/* Map the page that contains the target, which OFF may move past PHYS. */
	base = (pa + off) & ~0xfffULL;
	m = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, (off_t)base);
	if (m == MAP_FAILED) {
		perror("mmap");
		return 3;
	}
	printf("0x%llx+0x%x = 0x%08x\n", (unsigned long long)pa, off,
	    *(volatile uint32_t *)(m + ((pa + off) - base)));
	return 0;
}
