/*
 * mahoganyctl FORM...: evaluate a Lisp form in the running Mahogany and print
 * the result. The socket is $MAHOGANY_SOCKET, else $XDG_RUNTIME_DIR/mahogany.sock,
 * else /var/run/user/<uid>/mahogany.sock.
 *   mahoganyctl '(lid-closed)'      mahoganyctl '(hrt:idle-inhibited-p)'
 */
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int
send_all(int fd, const char *s)
{
	size_t left = strlen(s);
	while (left != 0) {
		ssize_t n = write(fd, s, left);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		s += n;
		left -= (size_t)n;
	}
	return 0;
}
int main(int argc, char **argv) {
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	const char *path = getenv("MAHOGANY_SOCKET");
	char def[sizeof(sun.sun_path)], buf[4096];
	if (argc < 2) { fprintf(stderr, "usage: mahoganyctl FORM...\n"); return 2; }
	if (!path) {
		const char *rt = getenv("XDG_RUNTIME_DIR");
		if (rt) snprintf(def, sizeof def, "%s/mahogany.sock", rt);
		else snprintf(def, sizeof def, "/var/run/user/%u/mahogany.sock", (unsigned)getuid());
		path = def;
	}
	strncpy(sun.sun_path, path, sizeof(sun.sun_path) - 1);
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&sun, sizeof sun) < 0) {
		fprintf(stderr, "mahoganyctl: cannot connect to %s\n", path); return 1;
	}
	struct timeval tv = { .tv_sec = 15 };
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) < 0)
		return 1;
	for (int i = 1; i < argc; i++) {
		if ((i > 1 && send_all(fd, " ") < 0) || send_all(fd, argv[i]) < 0)
			return 1;
	}
	if (send_all(fd, "\n") < 0 || shutdown(fd, SHUT_WR) < 0)
		return 1;

	/* The error prefix can span reads. A timeout is not a reply. */
	char prefix[6];
	size_t used = 0;
	for (;;) {
		ssize_t n = read(fd, buf, sizeof buf);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return 1;
		if (!n)
			break;
		size_t take = sizeof prefix - used;
		if (take > (size_t)n)
			take = (size_t)n;
		memcpy(prefix + used, buf, take);
		used += take;
		fwrite(buf, 1, n, stdout);
	}
	close(fd);
	return !used || (used == sizeof prefix && !memcmp(prefix, "ERROR:", used));
}
