/* gtreg: read/write 32-bit Intel GT MMIO registers via the genfb BAR0 mapping.
 * usage: gtreg r OFF [OFF...] | gtreg w OFF VAL [OFF VAL...] */
#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    uint64_t base = 0x603c000000ULL; size_t len = 0x200000;
    int fd = open("/dev/ttyE0", O_RDWR);
    if (fd < 0) { perror("open"); return 1; }
    volatile uint32_t *m = mmap(NULL, len, PROT_READ|PROT_WRITE, MAP_SHARED, fd, base);
    if (m == MAP_FAILED) { perror("mmap"); return 1; }
    if (argc < 3) return 2;
    if (argv[1][0] == 'r') for (int i = 2; i < argc; i++) { uint32_t off = strtoul(argv[i], NULL, 0); printf("%#08x = %#010x\n", off, m[off/4]); }
    else for (int i = 2; i + 1 < argc; i += 2) { uint32_t off = strtoul(argv[i], NULL, 0), v = strtoul(argv[i+1], NULL, 0); m[off/4] = v; printf("%#08x <- %#010x (now %#010x)\n", off, v, m[off/4]); }
    return 0;
}
