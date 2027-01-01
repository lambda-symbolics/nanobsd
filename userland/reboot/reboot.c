/*	$NetBSD: reboot.c,v 1.41 2019/08/08 21:14:12 roy Exp $	*/

/*
 * Copyright (c) 1980, 1986, 1993
 *	The Regents of the University of California.  All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. Neither the name of the University nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <sys/cdefs.h>

#ifndef lint
__COPYRIGHT("@(#) Copyright (c) 1980, 1986, 1993\
 The Regents of the University of California.  All rights reserved.");
#endif /* not lint */

#ifndef lint
#if 0
static char sccsid[] = "@(#)reboot.c	8.1 (Berkeley) 6/5/93";
#else
__RCSID("$NetBSD: reboot.c,v 1.41 2019/08/08 21:14:12 roy Exp $");
#endif
#endif /* not lint */

#include <sys/reboot.h>
#include <sys/ioctl.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <dev/wscons/wsconsio.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <time.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include <util.h>
#ifdef SUPPORT_UTMPX
#include <utmpx.h>
#endif

__dead static void usage(void);
static void lispbsd_splash(void);
static bool lispbsd_wait_gone(int);
static void lispbsd_log_line(const char *, bool);

/* LispBSD: The log of the last shutdown. */
#define	LISPBSD_SHUTDOWN_LOG	"/var/log/shutdown.log"

/* LispBSD: The open log of the shutdown, or NULL. */
static FILE *lispbsd_log;
/* LispBSD: The time at which SIGTERM was sent, CLOCK_MONOTONIC. */
static struct timespec lispbsd_term_time;
/* LispBSD: The time at which SIGTERM was sent, CLOCK_REALTIME. */
static struct timespec lispbsd_term_wall;

static int dohalt;
static int dopoweroff;

int
main(int argc, char *argv[])
{
	const char *progname;
	int i;
	struct passwd *pw;
	int ch, howto, lflag, nflag, qflag, sverrno, len;
	const char *user;
	char *bootstr, **av;

	progname = getprogname();
	if (progname[0] == '-')
		progname++;
	if (strcmp(progname, "halt") == 0) {
		dohalt = 1;
		howto = RB_HALT;
	} else if (strcmp(progname, "poweroff") == 0) {
		dopoweroff = 1;
		howto = RB_HALT | RB_POWERDOWN;
	} else
		howto = 0;
	lflag = nflag = qflag = 0;
	while ((ch = getopt(argc, argv, "dlnpqvxz")) != -1)
		switch(ch) {
		case 'd':
			howto |= RB_DUMP;
			break;
		case 'l':
			lflag = 1;
			break;
		case 'n':
			nflag = 1;
			howto |= RB_NOSYNC;
			break;
		case 'p':
			if (dohalt == 0)
				usage();
			howto |= RB_POWERDOWN;
			break;
		case 'q':
			qflag = 1;
			break;
		case 'v':
			howto |= AB_VERBOSE;
			break;
		case 'x':
			howto |= AB_DEBUG;
			break;
		case 'z':
			howto |= AB_SILENT;
			break;
		case '?':
		default:
			usage();
		}
	argc -= optind;
	argv += optind;

	if (argc) {
		for (av = argv, len = 0; *av; av++)
			len += strlen(*av) + 1;
		bootstr = malloc(len + 1);
		*bootstr = '\0';		/* for first strcat */
		for (av = argv; *av; av++) {
			strcat(bootstr, *av);
			strcat(bootstr, " ");
		}
		bootstr[len - 1] = '\0';	/* to kill last space */
		howto |= RB_STRING;
	} else
		bootstr = NULL;

	if (geteuid())
		errx(1, "%s", strerror(EPERM));

	lispbsd_splash();

	if (qflag) {
		reboot(howto, bootstr);
		err(1, "reboot");
	}

	/* Log the reboot. */
	if (!lflag)  {
		if ((user = getlogin()) == NULL)
			user = (pw = getpwuid(getuid())) ?
			    pw->pw_name : "???";
		if (dohalt) {
			openlog("halt", LOG_CONS, LOG_AUTH);
			syslog(LOG_CRIT, "halted by %s", user);
		} else if (dopoweroff) {
			openlog("poweroff", LOG_CONS, LOG_AUTH);
			syslog(LOG_CRIT, "powered off by %s", user);
		} else {
			openlog("reboot", LOG_CONS, LOG_AUTH);
			if (bootstr)
				syslog(LOG_CRIT, "rebooted by %s: %s", user,
				    bootstr);
			else
				syslog(LOG_CRIT, "rebooted by %s", user);
		}
	}
#ifdef SUPPORT_UTMP
	logwtmp("~", "shutdown", "");
#endif
#ifdef SUPPORT_UTMPX
	logwtmpx("~", "shutdown", "", 0, INIT_PROCESS);
#endif

	/*
	 * Do a sync early on, so disks start transfers while we're off
	 * killing processes.  Don't worry about writes done before the
	 * processes die, the reboot system call syncs the disks.
	 */
	if (!nflag)
		sync();

	/* 
	 * Ignore signals that we can get as a result of killing
	 * parents, group leaders, etc.
	 */
	(void)signal(SIGHUP,  SIG_IGN);
	(void)signal(SIGINT,  SIG_IGN);
	(void)signal(SIGQUIT, SIG_IGN);
	(void)signal(SIGTERM, SIG_IGN);
	(void)signal(SIGTSTP, SIG_IGN);

	/*
	 * If we're running in a pipeline, we don't want to die
	 * after killing whatever we're writing to.
	 */
	(void)signal(SIGPIPE, SIG_IGN);

	/* Just stop init -- if we fail, we'll restart it. */
	if (kill(1, SIGTSTP) == -1)
		err(1, "SIGTSTP init");

	/*
	 * LispBSD: Log the time of each step and the processes that are left
	 * after SIGTERM, so that a slow shutdown shows which program holds it.
	 */
	lispbsd_log = fopen(LISPBSD_SHUTDOWN_LOG, "w");
	(void)clock_gettime(CLOCK_MONOTONIC, &lispbsd_term_time);
	(void)clock_gettime(CLOCK_REALTIME, &lispbsd_term_wall);
	lispbsd_log_line("SIGTERM to all processes", false);

	/* Send a SIGTERM first, a chance to save the buffers. */
	if (kill(-1, SIGTERM) == -1) {
		/*
		 * If ESRCH, everything's OK: we're the only non-system
		 * process!  That can happen e.g. via 'exec reboot' in
		 * single-user mode.
		 */
		if (errno != ESRCH) {
			warn("SIGTERM all processes");
			goto restart;
		}
	}

	/*
	 * LispBSD: A stopped process keeps SIGTERM pending and does not exit
	 * until SIGKILL.  SIGCONT lets stopped processes run, so that they act
	 * on the pending SIGTERM.
	 */
	(void)kill(-1, SIGCONT);

	/*
	 * After the processes receive the signal, start the rest of the
	 * buffers on their way.  Wait 5 seconds between the SIGTERM and
	 * the SIGKILL to pretend to give everybody a chance.
	 *
	 * LispBSD: The wait ends as soon as no other process is left.
	 */
	if (lispbsd_wait_gone(2000))
		lispbsd_log_line("all processes gone", false);
	else
		lispbsd_log_line("still running:", true);
	if (!nflag)
		sync();
	if (lispbsd_wait_gone(3000))
		lispbsd_log_line("all processes gone", false);
	else
		lispbsd_log_line("SIGKILL to:", true);

	for (i = 1;; ++i) {
		if (kill(-1, SIGKILL) == -1) {
			if (errno == ESRCH)
				break;
			warn("SIGKILL all processes");
			goto restart;
		}
		if (i > 5) {
			warnx("WARNING: some process(es) wouldn't die");
			lispbsd_log_line("still running after SIGKILL:", true);
			break;
		}
		(void)lispbsd_wait_gone(2000 * i);
	}

	lispbsd_log_line("reboot system call", false);
	if (lispbsd_log != NULL)
		(void)fclose(lispbsd_log);
	reboot(howto, bootstr);
	warn("reboot()");
	/* FALLTHROUGH */

restart:
	sverrno = errno;
	errx(1, "%s%s", kill(1, SIGHUP) == -1 ? "(can't restart init): " : "",
	    strerror(sverrno));
	/* NOTREACHED */
}

/*
 * LispBSD: On a silent or quiet boot, draw the kernel splash on the console
 * and keep the console text off the screen until the machine goes down.
 */
static void
lispbsd_splash(void)
{
	int howto, fd, on = 1;
	size_t len = sizeof(howto);

	if (sysctlbyname("kern.boothowto", &howto, &len, NULL, 0) == -1 ||
	    (howto & (AB_SILENT | AB_QUIET)) == 0)
		return;
	if ((fd = open("/dev/ttyE0", O_WRONLY | O_NOCTTY | O_NONBLOCK)) == -1)
		return;
	(void)ioctl(fd, WSDISPLAYIO_SSPLASH, &on);
	(void)close(fd);
}

/*
 * LispBSD: Wait until no process other than init, the system processes and
 * this one is left, for MS milliseconds at most.  Returns true if none is
 * left.
 */
static bool
lispbsd_wait_gone(int ms)
{
	const struct timespec step = { 0, 20 * 1000 * 1000 };
	struct timespec now, end;

	if (clock_gettime(CLOCK_MONOTONIC, &end) == -1) {
		(void)sleep((ms + 999) / 1000);
		return false;
	}
	end.tv_sec += ms / 1000;
	end.tv_nsec += (long)(ms % 1000) * 1000 * 1000;
	if (end.tv_nsec >= 1000 * 1000 * 1000) {
		end.tv_sec++;
		end.tv_nsec -= 1000 * 1000 * 1000;
	}
	for (;;) {
		if (kill(-1, 0) == -1 && errno == ESRCH)
			return true;
		if (clock_gettime(CLOCK_MONOTONIC, &now) == -1 ||
		    timespeccmp(&now, &end, >=))
			return false;
		(void)nanosleep(&step, NULL);
	}
}

/*
 * LispBSD: Write the arguments of process PID into BUF of SIZE bytes, with a
 * space between two arguments.  BUF is empty if the arguments cannot be read.
 */
static void
lispbsd_proc_args(pid_t pid, char *buf, size_t size)
{
	int mib[4] = { CTL_KERN, KERN_PROC_ARGS, pid, KERN_PROC_ARGV };
	size_t len = size - 1, i;

	if (sysctl(mib, 4, buf, &len, NULL, 0) == -1 || len >= size)
		len = 0;
	buf[len] = '\0';
	for (i = 0; i + 1 < len; i++)
		if (buf[i] == '\0')
			buf[i] = ' ';
}

/*
 * LispBSD: Append the processes that kill(-1, ...) reaches to the log: all
 * processes except init, the system processes, zombies and this one.  Each
 * process gets a line with the process ID, the parent process ID, the start
 * time in milliseconds relative to SIGTERM and the arguments.  A stopped
 * process is marked as stopped.
 */
static void
lispbsd_log_procs(void)
{
	char args[256];
	long long ms;
	int mib[6] = { CTL_KERN, KERN_PROC2, KERN_PROC_ALL, 0,
	    sizeof(struct kinfo_proc2), 0 };
	struct kinfo_proc2 *kp;
	const pid_t self = getpid();
	size_t len, i, n;

	if (sysctl(mib, 6, NULL, &len, NULL, 0) == -1)
		return;
	len += len / 4;
	if ((kp = malloc(len)) == NULL)
		return;
	mib[5] = (int)(len / sizeof(*kp));
	if (sysctl(mib, 6, kp, &len, NULL, 0) == -1) {
		free(kp);
		return;
	}
	n = len / sizeof(*kp);
	for (i = 0; i < n; i++) {
		if (kp[i].p_pid <= 1 || kp[i].p_pid == self ||
		    (kp[i].p_flag & P_SYSTEM) != 0 || kp[i].p_stat == SZOMB)
			continue;
		ms = ((long long)kp[i].p_ustart_sec -
		    lispbsd_term_wall.tv_sec) * 1000 +
		    ((long long)kp[i].p_ustart_usec / 1000 -
		    lispbsd_term_wall.tv_nsec / 1000000);
		lispbsd_proc_args(kp[i].p_pid, args, sizeof(args));
		(void)fprintf(lispbsd_log,
		    "\n  pid %d parent %d started %+lld ms%s: %s",
		    kp[i].p_pid, kp[i].p_ppid, ms,
		    kp[i].p_stat == SSTOP ? " stopped" : "",
		    args[0] != '\0' ? args : kp[i].p_comm);
	}
	free(kp);
}

/*
 * LispBSD: Append a line to the log if the log is open.  The line contains
 * the uptime in seconds, the milliseconds since SIGTERM and WHAT.  If LIST is
 * true, the line also contains the processes that are still running.
 */
static void
lispbsd_log_line(const char *what, bool list)
{
	struct timespec now, d;

	if (lispbsd_log == NULL ||
	    clock_gettime(CLOCK_MONOTONIC, &now) == -1)
		return;
	timespecsub(&now, &lispbsd_term_time, &d);
	(void)fprintf(lispbsd_log, "%lld.%03ld +%lld ms %s",
	    (long long)now.tv_sec, now.tv_nsec / 1000000,
	    (long long)d.tv_sec * 1000 + d.tv_nsec / 1000000, what);
	if (list)
		lispbsd_log_procs();
	(void)fputc('\n', lispbsd_log);
	(void)fflush(lispbsd_log);
}

static void
usage(void)
{
	const char *pflag = dohalt ? "p" : "";

	(void)fprintf(stderr, "usage: %s [-dln%sqvxz] [-- <boot string>]\n",
	    getprogname(), pflag);
	exit(1);
}
