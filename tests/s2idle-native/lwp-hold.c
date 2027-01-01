/* Run across a timed freeze. The new LWP may run only after _lwp_continue. */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/lwp.h>

#include <err.h>
#include <lwp.h>
#include <stdatomic.h>
#include <stdio.h>
#include <ucontext.h>
#include <unistd.h>

static char stack[65536];
static atomic_int ran;

static void
worker(void *arg)
{
	(void)arg;
	atomic_store(&ran, 1);
	_lwp_exit();
}

static int
resumes(void)
{
	int n;
	size_t size = sizeof(n);

	if (sysctlbyname("hw.acpi.sleep.freeze_resumes", &n, &size, NULL, 0))
		err(1, "freeze_resumes");
	return n;
}

int
main(void)
{
	ucontext_t uc;
	lwpid_t id;
	int before = resumes();

	if (getcontext(&uc))
		err(1, "getcontext");
	_lwp_makecontext(&uc, worker, NULL, NULL, stack, sizeof(stack));
	if (_lwp_create(&uc, LWP_SUSPENDED, &id))
		err(1, "_lwp_create");
	puts("Ready for a timed freeze");
	fflush(stdout);
	while (resumes() == before)
		sleep(1);
	sleep(1);
	if (atomic_load(&ran))
		errx(1, "thaw resumed a user-suspended LWP");
	if (_lwp_continue(id) || _lwp_wait(id, NULL))
		err(1, "continue or wait");
	if (!atomic_load(&ran))
		errx(1, "worker did not run");
	puts("Worker ran after explicit continue");
	return 0;
}
