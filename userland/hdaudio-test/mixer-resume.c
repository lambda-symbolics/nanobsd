/* Host test: run the production PM callbacks, mixer start/halt and completion
 * handler. One marker stands for a block's first frame. Test the ordering in
 * which cyclic DMA fetches that frame before the CPU serves the preceding IOC.
 * This is a scheduling test, not a model of the codec or PCI power state. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum { NSLOTS = 3, PERIODS = 120 };
struct ring { int head, used; uint64_t marker[NSLOTS]; };
typedef struct {
	struct ring hwbuf;
	int frames_per_block, idle_blocks;
	uint64_t mixseq, hwseq, hw_complete_counter;
} audio_trackmixer_t;
struct ops { int (*halt_output)(void *); void (*trigger_output)(void); };
struct audio_softc {
	audio_trackmixer_t *sc_pmixer;
	const struct ops *hw_if;
	void *hw_hdl;
	bool sc_pbusy, sc_rbusy, sc_exlock, sc_suspending, sc_dying;
	int sc_popens;
	bool sc_idle_stopped;
	int (*sc_idle_wake)(void *);
	void *sc_idle_arg;
};
typedef struct audio_softc *device_t;
typedef int pmf_qual_t;
struct audio_info { int unused; };
#define device_private(dev) (dev)
#define KASSERT(expr) assert(expr)
#define TRACE(...) ((void)0)
#define mutex_owned(lock) true
static void audio_pintr(void *);
static struct audio_softc *last_irq;
#define mutex_enter(lock) do { \
	if (last_irq) { audio_pintr(last_irq); last_irq = NULL; } \
} while (0)
#define mutex_exit(lock) ((void)0)
#define callout_stop(ch) ((void)0)
#define audio_idle_arm(sc) ((void)0)
static int audio_idle_wake(struct audio_softc *);
static int wake(void *arg) { return *(int *)arg; }
#define audio_exlock_mutex_enter(sc) ((sc)->sc_exlock = true, 0)
#define audio_exlock_mutex_exit(sc) ((sc)->sc_exlock = false)
#define audio_mixer_capture(sc) ((void)0)
#define audio_mixer_restore(sc) ((void)0)
#define AUDIO_INITINFO(ai) ((void)(ai))
#define audio_hw_setinfo(sc, ai, old) ((void)(ai))
#define audio_rmixer_start(sc) assert(0)
#define audio_rmixer_halt(sc) assert(0)
#define kpreempt_disable() ((void)0)
#define softint_schedule(sih) ((void)0)
#define kpreempt_enable() ((void)0)

static bool running;
static void trigger(void) { assert(!running); running = true; }
static int halt(void *arg) { assert(running); running = false; return 0; }
static const struct ops cyclic = { halt, trigger };

static void
audio_pmixer_process(struct audio_softc *sc)
{
	audio_trackmixer_t *m = sc->sc_pmixer;
	struct ring *r = &m->hwbuf;
	assert(r->used < NSLOTS);
	r->marker[(r->head + r->used) % NSLOTS] = ++m->mixseq;
	r->used++;
}

static void
audio_pmixer_output(struct audio_softc *sc)
{
	assert(sc->sc_pmixer->hwbuf.used >= 1);
	if (!sc->sc_pbusy)
		sc->hw_if->trigger_output();
}

static void
auring_take(struct ring *r, int count)
{
	assert(count == 1 && r->used >= count);
	r->head = (r->head + count) % NSLOTS;
	r->used -= count;
}

#include "mixer.inc"

static int
exercise(bool active)
{
	audio_trackmixer_t m = { .frames_per_block = 1 };
	struct audio_softc sc = { .sc_pmixer = &m, .hw_if = &cyclic };
	sc.sc_popens = 1;
	int stale = 0;
	if (active) {
		sc.sc_exlock = true;
		audio_pmixer_start(&sc, false);
		for (int i = 0; i < 31; ++i)
			audio_pintr(&sc);
		sc.sc_exlock = false;
	}
	uint64_t before = m.mixseq;
	if (active) { /* One last completion before halt takes the lock. */
		last_irq = &sc;
		before++;
	}
	assert(audio_suspend(&sc, NULL));
	assert(!running && m.hwbuf.used == 0 && m.hwseq == before);
	assert(audio_resume(&sc, NULL));
	assert(running == active);
	if (!active) { /* First ordinary write after an idle resume. */
		sc.sc_exlock = true;
		int result = 1;
		sc.sc_idle_stopped = true;
		sc.sc_idle_arg = &result;
		sc.sc_idle_wake = wake;
		assert(audio_pmixer_start(&sc, false) == result);
		assert(!running && sc.sc_idle_stopped && !sc.sc_pbusy);
		assert(m.hwbuf.used == 0 && m.mixseq == before);
		result = 0;
		assert(audio_pmixer_start(&sc, false) == 0);
		assert(!sc.sc_idle_stopped && running);
	}
	int prime = m.hwbuf.used;
	assert(m.hwbuf.marker[0] == before + 1);
	for (int n = 1; n <= PERIODS; ++n) {
		int slot = n % NSLOTS;
		uint64_t want = before + 1 + n;
		/* DMA advances from slot n-1; CPU services one IOC, no loss. */
		if (m.hwbuf.marker[slot] != want)
			++stale;
		audio_pintr(&sc);
		/* A later CPU-side dump can see the correct marker either way. */
		assert(m.hwbuf.marker[slot] == want);
		assert(m.hwseq == before + n);
	}
	sc.sc_exlock = true;
	sc.sc_popens = 0;
	assert(audio_pmixer_halt(&sc) == 0);
	assert(m.mixseq == 0 && m.hwseq == 0);
	printf("%s: primed %d blocks, stale at fetch %d/%d\n",
	    active ? "active resume" : "idle resume + write", prime, stale, PERIODS);
	return stale;
}

int
main(void)
{
	int idle = exercise(false);
	int active = exercise(true);
	return idle != 0 || active != 0;
}
