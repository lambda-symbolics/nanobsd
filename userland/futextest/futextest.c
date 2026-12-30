#include <sys/futex.h>
#include <sys/syscall.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static int sys_futex(int *w, int op, int val, const struct timespec *t)
{ return syscall(SYS___futex, w, op, val, t, NULL, 0, 0); }
static int word = 0;
static void *waker(void *arg) { (void)arg; usleep(300000); __atomic_store_n(&word, 1, __ATOMIC_SEQ_CST);
  int n = sys_futex(&word, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, NULL); printf("wake returned %d\n", n); return NULL; }
int main(void) {
  int x = 0, r; struct timespec ts = {0, 200000000}, a, b;
  r = sys_futex(&x, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 1, NULL);
  printf("mismatch: ret %d errno %d (%s) [expect EAGAIN]\n", r, errno, strerror(errno));
  clock_gettime(CLOCK_MONOTONIC, &a);
  r = sys_futex(&x, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, &ts);
  clock_gettime(CLOCK_MONOTONIC, &b);
  printf("timeout: ret %d errno %d (%s) after %.3f s [expect ETIMEDOUT ~0.2 s]\n", r, errno, strerror(errno),
         (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9);
  pthread_t t; pthread_create(&t, NULL, waker, NULL);
  clock_gettime(CLOCK_MONOTONIC, &a);
  while (__atomic_load_n(&word, __ATOMIC_SEQ_CST) == 0) {
    r = sys_futex(&word, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, NULL);
    if (r < 0 && errno != EAGAIN && errno != EINTR) { printf("wait error %s\n", strerror(errno)); break; }
  }
  clock_gettime(CLOCK_MONOTONIC, &b);
  printf("woken after %.3f s [expect ~0.3 s]\n", (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9);
  pthread_join(t, NULL);
  return 0;
}
