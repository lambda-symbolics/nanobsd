/* NetBSD process owner. Lisp supplies the policy over a private socket. */
#include <sys/types.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SLOTS 32
#define RUNDIR "/var/run/lispinit"
static pid_t children[SLOTS], manager;
static int queue, channel;
static volatile sig_atomic_t stopping;

static void
terminate(int sig)
{
	(void)sig;
	stopping = 1;
}

static int
watch(int filter, int id, int flags, int value)
{
	struct kevent ev;
	EV_SET(&ev, id, filter, EV_ADD | flags, 0, value, NULL);
	return kevent(queue, &ev, 1, NULL, 0, NULL);
}

static void
child_setup(void)
{
	signal(SIGPIPE, SIG_DFL);
	signal(SIGCHLD, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
	signal(SIGINT, SIG_DFL);
	if (setpgid(0, 0) < 0)
		_exit(126);
	umask(022);
}

static int
launch(int slot, char *line)
{
	char *args[32];
	int n = 0;
	pid_t pid;

	while (line && n < 31)
		args[n++] = strsep(&line, "\t");
	if (!n || line || args[0][0] != '/' || children[slot])
		return -1;
	args[n] = NULL;
	pid = fork();
	if (pid < 0)
		return dprintf(channel, "exit %d 126\n", slot);
	if (pid == 0) {
		child_setup();
		closefrom(3);
		execv(args[0], args);
		warn("exec %s", args[0]);
		_exit(127);
	}
	(void)setpgid(pid, pid);
	children[slot] = pid;
	return dprintf(channel, "pid %d %d\n", slot, pid);
}

static int
request(char *line)
{
	char *verb = strsep(&line, "\t");
	char *number = strsep(&line, "\t"), *end;
	long slot;

	if (!number || !*number)
		return -1;
	slot = strtol(number, &end, 10);
	if (*end || slot < 0 || slot >= SLOTS)
		return -1;
	if (!strcmp(verb, "start"))
		return launch(slot, line);
	if (!strcmp(verb, "stop")) {
		if (children[slot]) {
			kill(-children[slot], SIGTERM);
			return watch(EVFILT_TIMER, SLOTS + slot, EV_ONESHOT, 3000);
		}
		return 0;
	}
	if (!strcmp(verb, "retry"))
		return watch(EVFILT_TIMER, slot, EV_ONESHOT, 2000);
	return -1;
}

static int
collect(void)
{
	int status;
	pid_t pid;

	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		if (pid == manager) {
			manager = 0;
			return -1;
		}
		for (int i = 0; i < SLOTS; i++) {
			if (children[i] != pid)
				continue;
			children[i] = 0;
			kill(-pid, SIGKILL);
			struct kevent ev;
			EV_SET(&ev, i + SLOTS, EVFILT_TIMER, EV_DELETE, 0, 0, NULL);
			(void)kevent(queue, &ev, 1, NULL, 0, NULL);
			int code = WIFEXITED(status) ? WEXITSTATUS(status) :
			    128 + WTERMSIG(status);
			if (dprintf(channel, "exit %d %d\n", i, code) < 0)
				return -1;
		}
	}
	return 0;
}

static void
serve(int control)
{
	struct kevent ev;
	char line[4096], cmd[128];
	size_t used = 0, count = 0;
	int fd[2];

	queue = kqueue();
	if (queue < 0 || socketpair(AF_UNIX, SOCK_STREAM, 0, fd) < 0)
		err(1, "setup");
	channel = fd[0];
	if (watch(EVFILT_SIGNAL, SIGCHLD, 0, 0) ||
	    watch(EVFILT_SIGNAL, SIGTERM, 0, 0) ||
	    watch(EVFILT_SIGNAL, SIGHUP, 0, 0) ||
	    watch(EVFILT_READ, control, 0, 0) ||
	    watch(EVFILT_READ, channel, 0, 0))
		err(1, "kevent");
	manager = fork();
	if (manager == 0) {
		child_setup();
		if (dup2(fd[1], 0) < 0 || dup2(fd[1], 1) < 0)
			_exit(126);
		closefrom(3);
		execl("/usr/pkg/bin/sbcl", "sbcl", "--noinform", "--no-userinit",
		    "--no-sysinit", "--disable-debugger", "--script",
		    "/usr/libexec/lispinit/manager.lisp", (char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	if (manager < 0)
		return;
	(void)setpgid(manager, manager);
	if (fcntl(channel, F_SETFL, O_NONBLOCK) < 0 ||
	    dprintf(channel, "manager %d\n", manager) < 0)
		return;
	while (!stopping) {
		if (kevent(queue, NULL, 0, &ev, 1, NULL) < 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		if (ev.filter == EVFILT_SIGNAL) {
			if (ev.ident != SIGCHLD || collect() < 0)
				return;
		} else if (ev.filter == EVFILT_TIMER) {
			if (ev.ident >= SLOTS) {
				pid_t p = children[ev.ident - SLOTS];
				if (p > 0)
					kill(-p, SIGKILL);
			} else if (dprintf(channel, "timer %d\n", (int)ev.ident) < 0)
				return;
		} else {
			char buf[4096];
			ssize_t n = read(ev.ident, buf, sizeof(buf));
			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n <= 0)
				return;
			for (ssize_t i = 0; i < n; i++) {
				if ((int)ev.ident == control) {
					if (buf[i] == '\n') {
						cmd[count] = 0;
						if (dprintf(channel, "ctl %s\n", cmd) < 0)
							return;
						count = 0;
					} else if (count < sizeof(cmd) - 1)
						cmd[count++] = buf[i];
				} else if (buf[i] == '\n') {
					line[used] = 0;
					if (request(line) < 0)
						return;
					used = 0;
				} else if (used < sizeof(line) - 1)
					line[used++] = buf[i];
				else
					return;
			}
		}
	}
}

static void
cleanup(void)
{
	close(queue);
	close(channel);
	unlink(RUNDIR "/status");
	for (int t = 0; ; t++) {
		int sig = t < 30 ? SIGTERM : SIGKILL;
		if (t == 0 || t == 30) {
			if (manager > 0)
				kill(manager, sig);
			for (int i = 0; i < SLOTS; i++)
				if (children[i])
					kill(-children[i], sig);
		}
		int status;
		pid_t pid;
		while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
			if (pid == manager)
				manager = 0;
			for (int i = 0; i < SLOTS; i++)
				if (children[i] == pid) {
					kill(-pid, SIGKILL);
					children[i] = 0;
				}
		}
		if (pid < 0 && errno == ECHILD)
			break;
		usleep(100000);
	}
}

int
main(int argc, char **argv)
{
	struct stat st;
	int control, lock, failures = 0;
	struct timespec before, after;

	if (geteuid() != 0)
		errx(1, "root required");
	if (argc == 3 && !strcmp(argv[1], "-c")) {
		char msg[128];
		int len = snprintf(msg, sizeof(msg), "%s\n", argv[2]);
		if (len < 1 || (size_t)len >= sizeof(msg) || strchr(argv[2], '\n'))
			errx(1, "invalid command");
		control = open(RUNDIR "/control", O_WRONLY | O_NONBLOCK | O_NOFOLLOW);
		if (control < 0 || write(control, msg, len) != len)
			err(1, "control");
		return 0;
	}
	if (argc != 1)
		errx(1, "unexpected argument");
	umask(077);
	if (mkdir(RUNDIR, 0700) && errno != EEXIST)
		err(1, "mkdir");
	if (lstat(RUNDIR, &st) || !S_ISDIR(st.st_mode) || st.st_uid ||
	    (st.st_mode & 077))
		errx(1, "unsafe runtime directory");
	lock = open(RUNDIR "/lock", O_CREAT | O_WRONLY | O_NONBLOCK | O_EXLOCK, 0600);
	if (lock < 0)
		err(1, "lock");
	unlink(RUNDIR "/control");
	if (mkfifo(RUNDIR "/control", 0600))
		err(1, "mkfifo");
	control = open(RUNDIR "/control", O_RDWR | O_NONBLOCK);
	if (control < 0)
		err(1, "control");
	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_DFL);
	signal(SIGTERM, terminate);
	signal(SIGHUP, terminate);
	while (!stopping && failures < 3) {
		clock_gettime(CLOCK_MONOTONIC, &before);
		serve(control);
		clock_gettime(CLOCK_MONOTONIC, &after);
		cleanup();
		if (after.tv_sec - before.tv_sec >= 60)
			failures = 0;
		if (!stopping) {
			warnx("policy exited, attempt %d of 3", ++failures);
			sleep(2);
		}
	}
	unlink(RUNDIR "/control");
	return stopping ? 0 : 1;
}
