#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
/* read-only peek at the HDA controller registers: no register here has read side effects */
int main(int argc, char **argv) {
  off_t bar = 0x603d1d8000ULL;
  int fd = open("/dev/mem", O_RDONLY);
  if (fd < 0) { perror("open /dev/mem"); return 1; }
  volatile uint8_t *m = mmap(NULL, 0x4000, PROT_READ, MAP_SHARED, fd, bar);
  if (m == MAP_FAILED) { perror("mmap"); return 1; }
  uint16_t gcap = *(volatile uint16_t *)(m + 0);
  int iss = (gcap >> 8) & 0xf, oss = (gcap >> 12) & 0xf;
  if (argc == 1) {
    printf("GCAP=%04x ISS=%d OSS=%d GCTL=%08x INTCTL=%08x INTSTS=%08x\n", gcap, iss, oss,
           *(volatile uint32_t *)(m + 0x08), *(volatile uint32_t *)(m + 0x20), *(volatile uint32_t *)(m + 0x24));
    for (int i = 0; i < iss + oss; i++) {
      volatile uint8_t *s = m + 0x80 + i * 0x20;
      printf("stream %d CTL=%06x STS=%02x LPIB=%08x CBL=%08x LVI=%04x FIFOS=%04x FMT=%04x\n", i,
             *(volatile uint32_t *)s & 0xffffff, s[3], *(volatile uint32_t *)(s + 4), *(volatile uint32_t *)(s + 8),
             *(volatile uint16_t *)(s + 12), *(volatile uint16_t *)(s + 0x10), *(volatile uint16_t *)(s + 0x12));
    }
  } else {
    int st = atoi(argv[1]);
    volatile uint8_t *s = m + 0x80 + st * 0x20;
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    printf("%ld.%03ld %08x %02x %08x\n", (long)ts.tv_sec, ts.tv_nsec / 1000000,
           *(volatile uint32_t *)(s + 4), s[3], *(volatile uint32_t *)(m + 0x24));
  }
  return 0;
}
