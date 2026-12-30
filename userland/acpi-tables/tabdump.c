/* tabdump: copy every ACPI table the XSDT points at out of /dev/mem */
#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int fd;
static void *map(uint64_t pa, size_t len, void **base) {
    uint64_t b = pa & ~0xfffULL; size_t l = (pa - b) + len; l = (l + 0xfff) & ~0xfffULL;
    void *m = mmap(0, l, PROT_READ, MAP_SHARED, fd, b);
    if (m == MAP_FAILED) { perror("mmap"); return NULL; }
    *base = m; return (char *)m + (pa - b);
}
static void dump(uint64_t pa, int idx) {
    void *b; uint8_t *h = map(pa, 36, &b); if (!h) return;
    char sig[5]; memcpy(sig, h, 4); sig[4] = 0; uint32_t len = *(uint32_t *)(h + 4);
    munmap(b, 0x2000);
    uint8_t *t = map(pa, len, &b); if (!t) return;
    char name[64]; snprintf(name, sizeof name, "%s-%02d.aml", sig, idx);
    FILE *o = fopen(name, "wb"); fwrite(t, 1, len, o); fclose(o);
    printf("%s %u @%llx\n", name, len, (unsigned long long)pa);
    munmap(b, len + 0x2000);
}
int main(int argc, char **argv) {
    fd = open("/dev/mem", O_RDONLY); if (fd < 0) { perror("/dev/mem"); return 2; }
    uint64_t xsdt = strtoull(argv[1], 0, 0);
    void *b; uint8_t *x = map(xsdt, 36, &b); uint32_t len = *(uint32_t *)(x + 4); munmap(b, 0x2000);
    x = map(xsdt, len, &b);
    int n = (len - 36) / 8;
    for (int i = 0; i < n; i++) {
        uint64_t pa = *(uint64_t *)(x + 36 + 8 * i);
        dump(pa, i);
        if (i == 0) { /* FADT: DSDT pointer */ void *fb; uint8_t *f = map(pa, 300, &fb); uint64_t d = *(uint64_t *)(f + 140); if (!d) d = *(uint32_t *)(f + 40); dump(d, 99); munmap(fb, 0x2000); }
    }
    return 0;
}
