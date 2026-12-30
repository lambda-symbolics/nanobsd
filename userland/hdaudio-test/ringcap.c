#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
/* Copy each ring block just after the link finishes playing it: poll LPIB, when the block index
   changes, pread the block that was just completed. Read-only on registers and RAM. */
int main(int argc, char **argv) {
  int secs = argc > 1 ? atoi(argv[1]) : 5;
  off_t bar = 0x603d1d8000ULL;
  int fd = open("/dev/mem", O_RDONLY);
  volatile uint8_t *m = mmap(NULL, 0x4000, PROT_READ, MAP_SHARED, fd, bar);
  if (m == MAP_FAILED) { perror("mmap"); return 1; }
  volatile uint8_t *s = m + 0x80 + 7 * 0x20;
  uint64_t bdl = ((uint64_t)*(volatile uint32_t *)(s + 0x1c) << 32) | (*(volatile uint32_t *)(s + 0x18) & ~0x7fULL);
  uint16_t lvi = *(volatile uint16_t *)(s + 12); int nb = lvi + 1;
  uint8_t ent[16 * 8]; pread(fd, ent, 16 * nb, bdl);
  uint64_t addr[8]; uint32_t len = *(uint32_t *)(ent + 8);
  for (int i = 0; i < nb; i++) addr[i] = *(uint64_t *)(ent + 16 * i);
  FILE *out = fopen("/var/tmp/ring.raw", "wb"); FILE *log = fopen("/var/tmp/ring.log", "w");
  uint8_t *buf = malloc(len);
  struct timespec t0, t; clock_gettime(CLOCK_MONOTONIC, &t0);
  int last = -1; long blocks = 0, misses = 0;
  for (;;) {
    clock_gettime(CLOCK_MONOTONIC, &t);
    double el = (t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9;
    if (el > secs) break;
    uint32_t lpib = *(volatile uint32_t *)(s + 4);
    int cur = lpib / len; if (cur >= nb) cur = nb - 1;
    if (cur != last) {
      if (last >= 0) {
        int done = (cur + nb - 1) % nb;   /* block just completed */
        if (done != last) misses++;
        pread(fd, buf, len, addr[done]); fwrite(buf, 1, len, out); blocks++;
        fprintf(log, "%.4f blk=%d\n", el, done);
      }
      last = cur;
    }
    __asm__ volatile("pause");
  }
  fclose(out); fclose(log);
  printf("blocks=%ld misses=%ld len=%u nb=%d secs=%d\n", blocks, misses, len, nb, secs);
  return 0;
}
