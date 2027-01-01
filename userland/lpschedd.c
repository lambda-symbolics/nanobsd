/*
 * lpschedd is the power governor for the X1 Nano. See decide() for
 * the profile rules and docs/epp-load.org for the measurements.
 *
 * The powerd adapter script writes 1 for AC or 0 for battery to AC_FILE.
 * At startup we can also read the adapter state from envstat(8).
 *
 * Window managers send "fgpid <pid>" to SOCK_PATH on focus changes.
 * Mahogany also sends "input <pid>" after a pause in input. With these
 * notifications we can check machdep.lpsched.idle_ms less often.
 *
 * On battery, -P and -Q specify the sustained and burst power limits
 * in mW. Zero disables management of the corresponding limit. Restore
 * the boot limits on AC and at exit. Check the hardware periodically
 * because firmware may reset the limits or EPP on resume.
 *
 * Build: cc -O2 -Wall -o lpschedd lpschedd.c -lutil
 */

#include <sys/types.h>
#include <sys/event.h>
#include <sys/sched.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/un.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include <util.h>

#define	AC_FILE		"/var/run/lpsched.ac"
#define	EPP_FILE	"/var/run/lpsched.epp0"	/* EPP found by the first instance */
#define	SOCK_PATH	"/var/run/lpsched.sock"
#define	INPUT_FILE	"/var/run/lpsched.input"

#define	DOWNSHIFT_MS		500	/* how long a lower profile must persist */
#define	PL_CHECK_MS		30000	/* Check both limits and EPP. */
#define	POLL_ACTIVE_MS		250
#define	POLL_IDLE_MS		500	/* poll period in powersave */
#define	POLL_SLOW_MS		5000	/* while a compositor reports input */

/* Ordered from most to least performance: a lower value is an upshift. */
enum profile { P_PERF = 0, P_BALANCED, P_LOAD, P_BATCH, P_POWERSAVE, P_COUNT };

static const struct {
	const char *name;
	int epp, pack, coalesce_ms;
} profiles[P_COUNT] = {
	[P_PERF]      = { "perf",       32, 0,  0 },
	/* Avoid SMT contention just after input. See docs/lpsched-design.org. */
	[P_BALANCED]  = { "balanced",  128, 0, 20 },
	[P_LOAD]      = { "load",      192, 0,  0 },
	[P_BATCH]     = { "batch",     224, 0,  0 },
	[P_POWERSAVE] = { "powersave", 240, 2, 50 },
};

static int	 interactive_ms = 10000;	/* -i: input within this = interactive */
static int	 boost_ms = 1000;		/* -b: EPP 128 this long after input */
static double	 load_hi = 0.25;		/* -H: CPU busy fraction = load/batch */
static double	 load_lo = 0.15;		/* -L: below this releases the latch */
static double	 one_hi = 0.85;			/* busiest CPU: one thread saturated */
static double	 one_lo = 0.60;			/* below this releases that latch */
static int	 ncpu = 1;
static int	 pl1_bat = 10000;		/* -P: battery PL1, mW (0: leave) */
static int	 pl1_boot = 0;			/* machdep.hwp.pl1_boot */
static int	 pl2_bat = 0;			/* -Q: battery PL2, mW (0: leave) */
static int	 pl2_boot = 0;			/* machdep.hwp.pl2_boot */
static bool	 debug = false;			/* -d: foreground, log to stderr */
static bool	 dryrun = false;		/* -n: don't write sysctls */
static int	 sockfd = -1;
static int	 compositor_pid = 0;		/* sends "input" datagrams */
static int	 orig_epp = 128;

static void
logmsg(int pri, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	if (debug) {
		vfprintf(stderr, fmt, ap);
		fputc('\n', stderr);
	} else
		vsyslog(pri, fmt, ap);
	va_end(ap);
}

static int
sysctl_get(const char *name, int *val)
{
	size_t len = sizeof(*val);

	if (sysctlbyname(name, val, &len, NULL, 0) == -1) {
		logmsg(LOG_WARNING, "sysctl %s: %s", name, strerror(errno));
		return -1;
	}
	return 0;
}

static int
sysctl_set(const char *name, int val)
{

	if (debug)
		logmsg(LOG_DEBUG, "  %s=%d%s", name, val, dryrun ? " (dry)" : "");
	if (dryrun)
		return 0;
	if (sysctlbyname(name, NULL, NULL, &val, sizeof(val)) == -1) {
		logmsg(LOG_WARNING, "sysctl %s=%d: %s", name, val,
		    strerror(errno));
		return -1;
	}
	return 0;
}

/* Return 1 for AC, 0 for battery or -1 if the state is unknown. */
static int
read_ac_file(void)
{
	char buf[8];
	int fd, n;

	fd = open(AC_FILE, O_RDONLY);
	if (fd == -1)
		return -1;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if ((n != 1 && !(n == 2 && buf[1] == '\n')) ||
	    (buf[0] != '0' && buf[0] != '1'))
		return -1;
	return buf[0] == '1';
}

/* Read the adapter state before the first powerd event. */
static int
seed_ac_envstat(void)
{
	FILE *fp;
	char line[256], state[16];
	int ac = -1;

	fp = popen("/usr/sbin/envstat -d acpiacad0 2>/dev/null", "r");
	if (fp == NULL)
		return -1;
	while (fgets(line, sizeof(line), fp) != NULL) {
		if (sscanf(line, " connected: %15s", state) != 1)
			continue;
		if (strcmp(state, "TRUE") == 0 || strcmp(state, "ON") == 0)
			ac = 1;
		else if (strcmp(state, "FALSE") == 0 || strcmp(state, "OFF") == 0)
			ac = 0;
	}
	pclose(fp);
	return ac;
}

static void
write_state(const char *path, int val)
{
	FILE *fp;

	fp = fopen(path, "w");
	if (fp == NULL) {
		logmsg(LOG_WARNING, "%s: %s", path, strerror(errno));
		return;
	}
	fprintf(fp, "%d\n", val);
	if (fclose(fp) == EOF)
		logmsg(LOG_WARNING, "%s: %s", path, strerror(errno));
}
static int
read_epp_file(int *val)
{
	FILE *fp;
	int rv;

	fp = fopen(EPP_FILE, "r");
	if (fp == NULL)
		return -1;
	rv = (fscanf(fp, "%d", val) == 1) ? 0 : -1;
	fclose(fp);
	return rv;
}

static void
apply_profile(enum profile p)
{

	logmsg(LOG_INFO, "profile -> %s (epp %d, pack %d, coalesce %d ms)",
	    profiles[p].name, profiles[p].epp, profiles[p].pack,
	    profiles[p].coalesce_ms);
	/* Order matters on downshift: coalesce before pack, both before EPP. */
	sysctl_set("machdep.lpsched.coalesce_ms", profiles[p].coalesce_ms);
	sysctl_set("machdep.lpsched.pack", profiles[p].pack);
	sysctl_set("machdep.hwp.epp", profiles[p].epp);
}

static enum profile
decide(int ac, double busy, double busy_max, int idle_ms, bool *load_latched,
    bool *one_latched)
{

	if (ac != 0)			/* Use perf if the AC state is unknown. */
		return P_PERF;
	if (*load_latched && busy < load_lo)
		*load_latched = false;
	else if (!*load_latched && busy > load_hi)
		*load_latched = true;
	if (*one_latched && busy_max < one_lo)
		*one_latched = false;
	else if (!*one_latched && busy_max > one_hi)
		*one_latched = true;
	if (idle_ms < boost_ms)
		return P_BALANCED;
	if (*load_latched)
		return idle_ms < interactive_ms ? P_LOAD : P_BATCH;
	if (*one_latched && idle_ms < interactive_ms)
		return P_LOAD;
	return P_POWERSAVE;
}

static uint64_t
now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool
read_sample(const char *name, uint64_t *buf, size_t count)
{
	size_t len = count * sizeof(*buf);

	return sysctlbyname(name, buf, &len, NULL, 0) == 0 &&
	    len == count * sizeof(*buf);
}

/* The first value is the timestamp in us. The rest are idle times in us. */
static double
measured_busy(const uint64_t *last, const uint64_t *cur, double *busy_max)
{
	uint64_t dt, didle, sum = 0;
	double b;
	int c;

	if (cur[0] <= last[0])
		return 0.0;
	dt = cur[0] - last[0];
	for (c = 1; c <= ncpu; c++) {
		didle = cur[c] > last[c] ? cur[c] - last[c] : 0;
		if (didle > dt)
			didle = dt;
		sum += didle;
		b = 1.0 - (double)didle / dt;
		if (b > *busy_max)
			*busy_max = b;
	}
	return 1.0 - (double)sum / ((double)dt * ncpu);
}

/* kern.cp_time includes CPUSTATES counters per CPU. */
static double
sampled_busy(const uint64_t *last, const uint64_t *cur, double *busy_max)
{
	uint64_t total = 0, idle = 0, t, d;
	double b;
	int c, i;

	for (c = 0; c < ncpu; c++) {
		for (t = 0, i = 0; i < CPUSTATES; i++)
			t += cur[c * CPUSTATES + i] - last[c * CPUSTATES + i];
		d = cur[c * CPUSTATES + CP_IDLE] - last[c * CPUSTATES + CP_IDLE];
		total += t;
		idle += d;
		if (t > 0) {
			b = 1.0 - (double)d / t;
			if (b > *busy_max)
				*busy_max = b;
		}
	}
	return total ? 1.0 - (double)idle / total : 0.0;
}

/*
 * Return the busy fraction across all CPUs and put the largest per-CPU
 * fraction in *busy_max. Prefer measured idle time because the kernel
 * accounts for skipped ticks at wakeup.
 */
static double
cpu_busy(double *busy_max)
{
	static enum { NONE, IDLE_TIME, TICKS } source;
	static uint64_t *last, *cur;
	size_t nticks = (size_t)ncpu * CPUSTATES;
	uint64_t *tmp;
	double busy = 0.0;

	*busy_max = 0.0;
	if (cur == NULL) {
		/* Both samples must fit the larger kern.cp_time array. */
		cur = calloc(nticks, 2 * sizeof(*cur));
		if (cur == NULL)
			return 0.0;
		last = cur + nticks;
	}

	/* Take a new baseline if the units change or we miss a sample. */
	if (read_sample("machdep.lpsched.cpu_idle", cur, (size_t)ncpu + 1)) {
		if (source == IDLE_TIME)
			busy = measured_busy(last, cur, busy_max);
		else
			logmsg(LOG_INFO, "CPU load source: measured idle time");
		source = IDLE_TIME;
	} else if (read_sample("kern.cp_time", cur, nticks)) {
		if (source == TICKS)
			busy = sampled_busy(last, cur, busy_max);
		else
			logmsg(LOG_INFO, "CPU load source: kern.cp_time");
		source = TICKS;
	} else {
		source = NONE;
		return 0.0;
	}
	tmp = last;
	last = cur;
	cur = tmp;
	return busy;
}

/*
 * Keep PL2 at or above both the requested PL1 and the active PL1.
 * They can differ after a failed write or if PL1 is unmanaged (-P 0).
 * Check the enable bit even if the limit matches.
 */
static void
apply_pl2(int ac, int want1)
{
	int want, cur, en, pl1, pl1en;

	if (pl2_bat <= 0 || pl2_boot <= 0)
		return;
	want = ac == 0 ? (pl2_bat < pl2_boot ? pl2_bat : pl2_boot) : pl2_boot;
	if (want < want1)
		want = want1;
	if (sysctl_get("machdep.hwp.pl1", &pl1) == 0) {
		if (sysctl_get("machdep.hwp.pl1_enabled", &pl1en) == -1)
			pl1en = 1;
		if (pl1en && want < pl1)
			want = pl1;
	}
	if (sysctl_get("machdep.hwp.pl2", &cur) == -1)
		return;
	/* Older hwp has no pl2_enabled: assume enforced. */
	if (sysctl_get("machdep.hwp.pl2_enabled", &en) == -1)
		en = 1;
	if (en && cur > want - 125 && cur < want + 125)
		return;
	logmsg(LOG_INFO, "package PL2 %d%s -> %d mW (%s)", cur,
	    en ? "" : " (not enabled)", want, ac == 0 ? "battery" : "AC");
	sysctl_set("machdep.hwp.pl2", want);	/* sets PL2_ENABLE too */
}

static void
apply_pl(int ac)
{
	int want, cur, en;

	if (pl1_bat <= 0 || pl1_boot <= 0) {
		apply_pl2(ac, 0);
		return;
	}
	want = ac == 0 ? (pl1_bat < pl1_boot ? pl1_bat : pl1_boot) : pl1_boot;
	/* Lower PL1 first on battery. Raise PL2 first on AC. */
	if (ac != 0)
		apply_pl2(ac, want);
	if (sysctl_get("machdep.hwp.pl1", &cur) == -1)
		return;
	/* Assume that PL1 is active on older kernels without pl1_enabled. */
	if (sysctl_get("machdep.hwp.pl1_enabled", &en) == -1)
		en = 1;
	/* Allow for rounding to the nearest 125 mW step. */
	if (!en || cur <= want - 125 || cur >= want + 125) {
		logmsg(LOG_INFO, "package PL1 %d%s -> %d mW (%s)", cur,
		    en ? "" : " (not enabled)", want, ac == 0 ? "battery" : "AC");
		sysctl_set("machdep.hwp.pl1", want);	/* sets PL1_ENABLE too */
	}
	if (ac == 0)
		apply_pl2(ac, want);
}

/* Check the hardware because machdep.hwp.epp is the last value written. */
static void
verify_epp(int p)
{
	int hw;

	if (p < 0 || p >= P_COUNT ||
	    sysctl_get("machdep.hwp.epp_hw", &hw) == -1)
		return;
	if (hw == profiles[p].epp)
		return;
	logmsg(LOG_INFO, "EPP: hardware %d, profile %s %d",
	    hw, profiles[p].name, profiles[p].epp);
	sysctl_set("machdep.hwp.epp", profiles[p].epp);
}

static int
open_socket(void)
{
	struct sockaddr_un sun;
	int fd;

	fd = socket(AF_LOCAL, SOCK_DGRAM, 0);
	if (fd == -1) {
		logmsg(LOG_ERR, "socket: %s", strerror(errno));
		return -1;
	}
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_LOCAL;
	strlcpy(sun.sun_path, SOCK_PATH, sizeof(sun.sun_path));
	unlink(SOCK_PATH);
	if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) == -1) {
		logmsg(LOG_ERR, "bind %s: %s", SOCK_PATH, strerror(errno));
		close(fd);
		return -1;
	}
	chmod(SOCK_PATH, 0666);		/* the WM runs unprivileged */
	return fd;
}

/* Check the start time as well as the PID after a daemon restart. */
static bool
compositor_info(int pid, struct kinfo_proc2 *proc)
{
	int mib[] = { CTL_KERN, KERN_PROC2, KERN_PROC_PID, pid, sizeof(*proc), 1 };
	size_t len = sizeof(*proc);

	return pid > 0 && sysctl(mib, 6, proc, &len, NULL, 0) == 0 &&
	    len == sizeof(*proc) && proc->p_pid == pid;
}

static void
save_compositor(int pid)
{
	struct kinfo_proc2 proc;
	FILE *fp;

	if (!compositor_info(pid, &proc))
		return;
	fp = fopen(INPUT_FILE, "w");
	if (fp == NULL)
		return;
	fprintf(fp, "%d %u %u\n", pid, proc.p_ustart_sec, proc.p_ustart_usec);
	fclose(fp);
}

static int
read_compositor(void)
{
	struct kinfo_proc2 proc;
	FILE *fp;
	unsigned int sec, usec;
	int pid, n;

	fp = fopen(INPUT_FILE, "r");
	if (fp == NULL)
		return 0;
	n = fscanf(fp, "%d %u %u", &pid, &sec, &usec);
	fclose(fp);
	if (n == 3 && compositor_info(pid, &proc) &&
	    sec == proc.p_ustart_sec && usec == proc.p_ustart_usec)
		return pid;
	unlink(INPUT_FILE);
	return 0;
}

/* Fall back to polling if the kernel cannot report process exits. */
static bool
watch_foreground(int queue, int oldpid, int pid)
{
	struct kevent change;

	if (oldpid != 0) {
		EV_SET(&change, oldpid, EVFILT_PROC, EV_DELETE, 0, 0, NULL);
		(void)kevent(queue, &change, 1, NULL, 0, NULL);
	}
	if (pid == 0)
		return false;
	EV_SET(&change, pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, NULL);
	return kevent(queue, &change, 1, NULL, 0, NULL) == 0;
}

static void
handle_socket(int *fgpid)
{
	char buf[64];
	ssize_t n;
	int pid;

	n = recv(sockfd, buf, sizeof(buf) - 1, 0);
	if (n <= 0)
		return;
	buf[n] = '\0';
	if (sscanf(buf, "input %d", &pid) == 1 && pid > 0) {
		if (pid != compositor_pid) {
			logmsg(LOG_INFO, "input from compositor %d", pid);
			compositor_pid = pid;
			save_compositor(pid);
		}
		return;
	}
	if (sscanf(buf, "fgpid %d", &pid) != 1 || pid < 0)
		return;
	if (pid != *fgpid) {
		*fgpid = pid;
		sysctl_set("machdep.lpsched.fgpid", pid);
	}
}

/* powerd truncates AC_FILE and writes one line on each adapter event. */
static int
watch_adapter(int queue)
{
	struct kevent change;
	int fd;

	fd = open(AC_FILE, O_RDONLY);
	if (fd == -1)
		return -1;
	EV_SET(&change, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR,
	    NOTE_WRITE | NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE, 0, NULL);
	if (kevent(queue, &change, 1, NULL, 0, NULL) == -1) {
		close(fd);
		return -1;
	}
	return fd;
}
/* Poll for input more often if the compositor does not report it. */
static int
poll_timeout(enum profile cur, int pending, int idle_ms, bool watching_ac)
{
	int left;

	/* On AC, neither CPU load nor recent input affects the profile. */
	if (cur == P_PERF && watching_ac && !pending)
		return PL_CHECK_MS;
	if (compositor_pid == 0)
		return cur == P_POWERSAVE ? POLL_IDLE_MS : POLL_ACTIVE_MS;
	if (pending > 0)
		return POLL_IDLE_MS;
	/* Wake when the boost or the interactive window runs out. */
	if (cur == P_BALANCED) {
		left = boost_ms - idle_ms + 50;
		if (left < 50)
			left = 50;
		return left < POLL_SLOW_MS ? left : POLL_SLOW_MS;
	}
	if (cur == P_LOAD) {
		left = interactive_ms - idle_ms + 100;
		if (left < POLL_ACTIVE_MS)
			left = POLL_ACTIVE_MS;
		return left < POLL_SLOW_MS ? left : POLL_SLOW_MS;
	}
	/* While busy, measure often enough to see the work end. */
	if (cur == P_BATCH)
		return POLL_ACTIVE_MS * 4;
	return POLL_SLOW_MS;
}

static void
cleanup(void)
{

	logmsg(LOG_INFO, "exiting: restoring stock behaviour, epp %d", orig_epp);
	sysctl_set("machdep.lpsched.enabled", 0);
	sysctl_set("machdep.lpsched.pack", 0);
	sysctl_set("machdep.lpsched.coalesce_ms", 0);
	sysctl_set("machdep.lpsched.fgpid", 0);
	sysctl_set("machdep.hwp.epp", orig_epp);
	/* PL2 first: it may not drop below the PL1 being restored. */
	if (pl2_bat > 0 && pl2_boot > 0)
		sysctl_set("machdep.hwp.pl2", pl2_boot);
	if (pl1_bat > 0 && pl1_boot > 0)
		sysctl_set("machdep.hwp.pl1", pl1_boot);
	if (!dryrun)
		unlink(EPP_FILE);
	if (sockfd != -1) {
		close(sockfd);
		unlink(SOCK_PATH);
	}
}

static void
usage(void)
{

	fprintf(stderr, "usage: lpschedd [-dn] [-b boost_ms] [-i interactive_ms] "
	    "[-H busy_hi] [-L busy_lo] [-P pl1_bat_mw] [-Q pl2_bat_mw]\n");
	exit(1);
}

int
main(int argc, char **argv)
{
	struct kevent event, signals[2];
	struct timespec delay;
	int queue, acfd, status = 0;
	enum profile cur = P_COUNT, want;
	bool load_latched = false, one_latched = false;
	bool watching_fg = false;
	int ac, idle_ms = 0, fgpid = 0, pending = 0, c, timeout, last_ac = -2;
	uint64_t elapsed, pending_since = 0, pl_checked = 0;
	double load, load_max = 0.0;

	while ((c = getopt(argc, argv, "dnb:i:H:L:P:Q:")) != -1) {
		switch (c) {
		case 'd': debug = true; break;
		case 'n': dryrun = true; break;
		case 'b': boost_ms = atoi(optarg); break;
		case 'P': pl1_bat = atoi(optarg); break;
		case 'Q': pl2_bat = atoi(optarg); break;
		case 'i': interactive_ms = atoi(optarg); break;
		case 'H': load_hi = atof(optarg); break;
		case 'L': load_lo = atof(optarg); break;
		default: usage();
		}
	}

	if (!debug) {
		openlog("lpschedd", LOG_PID, LOG_DAEMON);
		if (daemon(0, 0) == -1) {
			perror("daemon");
			return 1;
		}
	}
	if (!dryrun && pidfile("lpschedd") == -1) {
		logmsg(LOG_ERR, "pidfile: %s", strerror(errno));
		return 1;
	}
	queue = kqueue();
	EV_SET(&signals[0], SIGTERM, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL);
	EV_SET(&signals[1], SIGINT, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL);
	if (queue == -1 || kevent(queue, signals, 2, NULL, 0, NULL) == -1) {
		logmsg(LOG_ERR, "kqueue: %s", strerror(errno));
		return 1;
	}
	signal(SIGTERM, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGHUP, SIG_IGN);

	/* Save the original EPP across restarts until a clean exit. */
	if (read_epp_file(&orig_epp) == -1) {
		if (sysctl_get("machdep.hwp.epp", &orig_epp) == -1)
			orig_epp = 128;
		if (!dryrun)
			write_state(EPP_FILE, orig_epp);
	}

	ac = read_ac_file();
	if (ac == -1) {
		ac = seed_ac_envstat();
		if (ac != -1 && !dryrun)
			write_state(AC_FILE, ac);
	}
	if (pl1_bat > 0 && sysctl_get("machdep.hwp.pl1_boot", &pl1_boot) == -1)
		pl1_boot = 0;		/* hwp without RAPL: leave PL1 alone */
	if (pl2_bat > 0 && sysctl_get("machdep.hwp.pl2_boot", &pl2_boot) == -1)
		pl2_boot = 0;
	logmsg(LOG_INFO, "started: ac=%d boost=%dms interactive=%dms "
	    "busy_hi=%.2f busy_lo=%.2f epp(orig)=%d pl1 boot=%d bat=%d mW "
	    "pl2 boot=%d bat=%d mW",
	    ac, boost_ms, interactive_ms, load_hi, load_lo, orig_epp,
	    pl1_boot, pl1_bat, pl2_boot, pl2_bat);
	{
		int n;
		size_t nlen = sizeof(n);

		if (sysctlbyname("hw.ncpu", &n, &nlen, NULL, 0) == 0 && n > 0)
			ncpu = n;
	}
	acfd = watch_adapter(queue);
	sockfd = dryrun ? -1 : open_socket();
	if (sockfd != -1) {
		EV_SET(&event, sockfd, EVFILT_READ, EV_ADD, 0, 0, NULL);
		if (kevent(queue, &event, 1, NULL, 0, NULL) == -1) {
			logmsg(LOG_ERR, "watch socket: %s", strerror(errno));
			close(sockfd);
			unlink(SOCK_PATH);
			sockfd = -1;
		} else
			compositor_pid = read_compositor();
	}
	sysctl_set("machdep.lpsched.fgpid", 0);
	sysctl_set("machdep.lpsched.enabled", 1);

	for (;;) {
		enum profile previous = cur;
		bool check_hw;
		if (fgpid != 0 && !watching_fg &&
		    kill(fgpid, 0) == -1 && errno == ESRCH) {
			fgpid = 0;
			sysctl_set("machdep.lpsched.fgpid", 0);
		}
		if (compositor_pid != 0 && kill(compositor_pid, 0) == -1 &&
		    errno == ESRCH) {
			logmsg(LOG_INFO, "compositor %d gone: polling input "
			    "again", compositor_pid);
			compositor_pid = 0;
			unlink(INPUT_FILE);
		}

		c = read_ac_file();
		if (c != -1)
			ac = c;
		/* On AC the profile is fixed. Start a new load interval at unplug. */
		load = load_max = 0.0;
		if (ac == 0) {
			load = cpu_busy(&load_max);
			if (last_ac != 0)
				load = load_max = 0.0;
			if (sysctl_get("machdep.lpsched.idle_ms", &idle_ms) == -1)
				idle_ms = 0;
		} else {
			load_latched = one_latched = false;
		}
		check_hw = ac != last_ac || now_ms() - pl_checked >= PL_CHECK_MS;
		if (check_hw) {
			apply_pl(ac);
			last_ac = ac;
			pl_checked = now_ms();
		}

		want = decide(ac, load, load_max, idle_ms, &load_latched,
		    &one_latched);
		if (cur == P_COUNT || want < cur) {
			/* First pass, or upshift: immediate. */
			cur = want;
			pending = 0;
			apply_profile(cur);
		} else if (want > cur) {
			if (pending == 0) {
				pending = 1;
				pending_since = now_ms();
			} else if (now_ms() - pending_since >= DOWNSHIFT_MS) {
				cur = want;
				pending = 0;
				apply_profile(cur);
			}
		} else
			pending = 0;
		/* A profile change already wrote EPP on every CPU. */
		if (check_hw && cur == previous)
			verify_epp(cur);

		timeout = poll_timeout(cur, pending, idle_ms,
		    acfd != -1 && c == 1 && (fgpid == 0 || watching_fg));
		/* Input may arrive just before the next hardware check. */
		elapsed = now_ms() - pl_checked;
		if (elapsed >= PL_CHECK_MS)
			timeout = 0;
		else if (timeout > PL_CHECK_MS - (int)elapsed)
			timeout = PL_CHECK_MS - (int)elapsed;
		delay.tv_sec = timeout / 1000;
		delay.tv_nsec = (timeout % 1000) * 1000000L;
		c = kevent(queue, NULL, 0, &event, 1, &delay);
		if (c == -1 && errno != EINTR) {
			logmsg(LOG_ERR, "kevent: %s", strerror(errno));
			status = 1;
			break;
		}
		if (c == 1 && event.filter == EVFILT_SIGNAL)
			break;
		if (c == 1 && event.filter == EVFILT_READ) {
			int oldpid = fgpid;

			handle_socket(&fgpid);
			if (fgpid != oldpid)
				watching_fg = watch_foreground(queue,
				    watching_fg ? oldpid : 0, fgpid);
		}
		if (c == 1 && event.filter == EVFILT_PROC &&
		    event.ident == (uintptr_t)fgpid) {
			watching_fg = false;
			fgpid = 0;
			sysctl_set("machdep.lpsched.fgpid", 0);
		}
		if (c == 1 && event.filter == EVFILT_VNODE &&
		    (event.fflags & (NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE))) {
			close(acfd);
			acfd = -1;
		}
		if (acfd == -1)
			acfd = watch_adapter(queue);
	}

	cleanup();
	return status;
}
