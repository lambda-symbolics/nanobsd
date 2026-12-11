/* Included in the NetBSD 11 multi-user state machine. */
static pid_t lisp_pid;
static bool lisp_started, lisp_stopping;

static void
lisp_start(void)
{
	sigset_t empty;
	pid_t pid;
	int fd;

	/* After supervisor loss, a tty reload could duplicate orphaned jobs. */
	if (lisp_started || lisp_pid || lisp_stopping || requested_transition)
		return;
#ifdef CHROOT
	if (did_multiuser_chroot)
		return;
#endif
	pid = fork();
	if (pid < 0) {
		warning("fork lispinit supervisor: %m");
		return;
	}
	if (pid > 0) {
		lisp_pid = pid;
		lisp_started = true;
		return;
	}
	(void)setsid();
	closefrom(0);
	if (open("/dev/null", O_RDONLY) != 0)
		_exit(126);
	fd = open("/var/log/lispinit.log", O_WRONLY | O_APPEND | O_CREAT |
	    O_NOFOLLOW, 0600);
	if (fd != 1 || dup2(fd, 2) < 0)
		_exit(126);
	sigemptyset(&empty);
	sigprocmask(SIG_SETMASK, &empty, NULL);
	execle("/usr/libexec/lispinit-supervisor", "lispinit-supervisor",
	    (char *)NULL, (char *const[]){ "HOME=/root",
	    "PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/bin:/usr/pkg/bin", NULL });
	_exit(127);
}

static void
lisp_stop(void)
{
	/* A shutdown request sends SIGTSTP to init before killing services. */
	lisp_stopping = true;
	if (lisp_pid > 0)
		(void)kill(lisp_pid, SIGTERM);
}
