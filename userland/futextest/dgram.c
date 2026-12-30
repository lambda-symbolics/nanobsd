#include <sys/socket.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    int sv[2]; char buf[6000]; memset(buf, 'x', sizeof buf);
    socketpair(AF_LOCAL, SOCK_DGRAM, 0, sv);
    int sz; socklen_t l = sizeof sz; getsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sz, &l);
    ssize_t n = send(sv[0], buf, 5000, 0);
    printf("default SO_SNDBUF %d: send 5000 bytes -> %zd (%s)\n", sz, n, n < 0 ? strerror(errno) : "ok");
    sz = 65536; setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
    n = send(sv[0], buf, 5000, 0);
    printf("SO_SNDBUF 65536: send 5000 bytes -> %zd (%s)\n", n, n < 0 ? strerror(errno) : "ok");
    return 0;
}
