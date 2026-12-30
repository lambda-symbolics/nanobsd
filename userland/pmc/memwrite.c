/*
 * memwrite: write a 32-bit value to physical address PHYS + OFF through
 * /dev/mem and print the value read back.  Needs a securelevel of 0 or
 * lower.  Writes to device registers have side effects.
 *
 * Usage: memwrite PHYS OFF VALUE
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
	uint32_t off, val;
	volatile uint32_t *p;
	volatile uint8_t *m;
	int fd;

	if (argc != 4) {
		fprintf(stderr, "usage: memwrite PHYS OFF VALUE\n");
		return 1;
	}
	pa = strtoull(argv[1], NULL, 0);
	off = strtoul(argv[2], NULL, 0);
	val = strtoul(argv[3], NULL, 0);
	fd = open("/dev/mem", O_RDWR);
	if (fd < 0) {
		perror("open /dev/mem");
		return 2;
	}
	base = (pa + off) & ~0xfffULL;
	m = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
	    (off_t)base);
	if (m == MAP_FAILED) {
		perror("mmap");
		return 3;
	}
	p = (volatile uint32_t *)(m + ((pa + off) - base));
	*p = val;
	printf("0x%llx+0x%x = 0x%08x\n", (unsigned long long)pa, off, *p);
	return 0;
}
