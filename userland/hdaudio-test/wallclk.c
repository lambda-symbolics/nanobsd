#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
/* rate of the HDA 24 MHz wall clock (MMIO 0x30) over N x 0.5 s, plus LPIB movement of stream 7 */
int main(int argc, char **argv) {
  int n = argc > 1 ? atoi(argv[1]) : 6;
  int fd = open("/dev/mem", O_RDONLY);
  volatile uint8_t *m = mmap(NULL, 0x4000, PROT_READ, MAP_SHARED, fd, 0x603d1d8000ULL);
  if (m == MAP_FAILED) { perror("mmap"); return 1; }
  volatile uint32_t *wc = (volatile uint32_t *)(m + 0x30);
  for (int i = 0; i < n; i++) {
    struct timespec a, b; uint32_t w0 = *wc; clock_gettime(CLOCK_MONOTONIC, &a);
    usleep(500000);
    uint32_t w1 = *wc; clock_gettime(CLOCK_MONOTONIC, &b);
    double dt = (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
    printf("wallclk %.4f MHz over %.3f s\n", (double)(uint32_t)(w1 - w0) / dt / 1e6, dt);
  }
  return 0; }
