#include <sys/futex.h>
#include <sys/syscall.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static int word;
static int use_bitset;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void on_usr1(int s) { (void)s; }
static void *waiter(void *arg) {
    double t0 = now(); int r;
    if (use_bitset) {
        struct timespec abs; clock_gettime(CLOCK_MONOTONIC, &abs); abs.tv_sec += 1;
        r = syscall(SYS___futex, &word, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG, 0, &abs, NULL, 0, FUTEX_BITSET_MATCH_ANY);
    } else {
        struct timespec rel = {1, 0};
        r = syscall(SYS___futex, &word, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, &rel, NULL, 0, 0);
    }
    printf("  %s: ret %d errno %s after %.3f s\n", use_bitset ? "WAIT_BITSET absolute 1 s" : "WAIT relative 1 s",
           r, r < 0 ? strerror(errno) : "-", now() - t0);
    return arg;
}
static void run(int bitset) {
    pthread_t t; use_bitset = bitset;
    pthread_create(&t, NULL, waiter, NULL);
    usleep(300000); pthread_kill(t, SIGUSR1);   /* SA_RESTART handler, like SBCL's */
    pthread_join(t, NULL);
}
int main(void) {
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_usr1; sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR1, &sa, NULL);
    printf("interrupted at 0.3 s by an SA_RESTART signal:\n");
    run(0); run(1);
    /* a FUTEX_WAKE must still wake a bitset waiter */
    printf("wake of a bitset waiter:\n");
    word = 0; use_bitset = 1; pthread_t t; pthread_create(&t, NULL, waiter, NULL);
    usleep(200000); int n = syscall(SYS___futex, &word, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, NULL, NULL, 0, 0);
    pthread_join(t, NULL); printf("  wake returned %d\n", n);
    return 0;
}
