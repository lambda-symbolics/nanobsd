#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
/* Read-only: BDL entries of stream 7 and a hash of each ring block's first 256 bytes (RAM via /dev/mem). */
int main(int argc, char **argv) {
  off_t bar = 0x603d1d8000ULL;
  int fd = open("/dev/mem", O_RDONLY);
  volatile uint8_t *m = mmap(NULL, 0x4000, PROT_READ, MAP_SHARED, fd, bar);
  if (m == MAP_FAILED) { perror("mmap"); return 1; }
  volatile uint8_t *s = m + 0x80 + 7 * 0x20;
  uint64_t bdl = ((uint64_t)*(volatile uint32_t *)(s + 0x1c) << 32) | (*(volatile uint32_t *)(s + 0x18) & ~0x7fULL);
  uint16_t lvi = *(volatile uint16_t *)(s + 12);
  uint8_t ent[16 * 4];
  if (pread(fd, ent, 16 * (lvi + 1), bdl) != 16 * (lvi + 1)) { perror("pread bdl"); return 1; }
  if (argc == 1) {
    printf("BDL at %#llx LVI=%u\n", (unsigned long long)bdl, lvi);
    for (int i = 0; i <= lvi; i++) {
      uint64_t a = *(uint64_t *)(ent + 16 * i); uint32_t len = *(uint32_t *)(ent + 16 * i + 8), fl = *(uint32_t *)(ent + 16 * i + 12);
      printf(" entry %d addr=%#llx len=%u ioc=%u\n", i, (unsigned long long)a, len, fl & 1);
    }
    return 0;
  }
  /* sample mode: time LPIB and a hash of 256 bytes at the start of each block */
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  printf("%ld.%03ld %08x", (long)ts.tv_sec, ts.tv_nsec / 1000000, *(volatile uint32_t *)(s + 4));
  for (int i = 0; i <= lvi; i++) {
    uint64_t a = *(uint64_t *)(ent + 16 * i); uint8_t buf[256]; uint32_t h = 2166136261u;
    if (pread(fd, buf, 256, a) != 256) { printf(" ERR"); continue; }
    for (int k = 0; k < 256; k++) h = (h ^ buf[k]) * 16777619u;
    printf(" %08x", h);
  }
  printf("\n");
  return 0;
}
