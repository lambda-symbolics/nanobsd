/*
 * consplash on|off [tty]: Switch the console between the kernel splash and
 * the console text.
 *
 * "on" draws the kernel splash (the lambda from boot.cfg "splash") on the
 * console and keeps the console text off the screen.  The text is still
 * kept in the buffer of the console.  "off" shows the console text again.
 * The default TTY is /dev/ttyE0.  The kernel needs options SPLASHSCREEN.
 *
 * Build: cc -O2 -o consplash consplash.c.  LispBSD, 2027-01-01.
 */
#include <sys/types.h>
#include <sys/ioctl.h>
#include <dev/wscons/wsconsio.h>
#include <err.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
	const char *tty = "/dev/ttyE0";
	int fd, on;

	if (argc < 2 || argc > 3 ||
	    (strcmp(argv[1], "on") != 0 && strcmp(argv[1], "off") != 0)) {
		fprintf(stderr, "usage: consplash on|off [tty]\n");
		return 2;
	}
	on = strcmp(argv[1], "on") == 0;
	if (argc == 3)
		tty = argv[2];
	fd = open(tty, O_WRONLY | O_NOCTTY | O_NONBLOCK);
	if (fd < 0)
		err(1, "%s", tty);
	if (ioctl(fd, WSDISPLAYIO_SSPLASH, &on) < 0)
		err(1, "WSDISPLAYIO_SSPLASH");
	close(fd);
	return 0;
}
