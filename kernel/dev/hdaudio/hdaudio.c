/* $NetBSD: hdaudio.c,v 1.18 2022/04/07 19:33:37 andvar Exp $ */

/*
 * Copyright (c) 2009 Precedence Technologies Ltd <support@precedence.co.uk>
 * Copyright (c) 2009 Jared D. McNeill <jmcneill@invisible.ca>
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Precedence Technologies Ltd
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 * AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: hdaudio.c,v 1.18 2022/04/07 19:33:37 andvar Exp $");

#include <sys/types.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/conf.h>
#include <sys/bus.h>
#include <sys/kmem.h>
#include <sys/callout.h>
#include <sys/workqueue.h>
#include <sys/sysctl.h>
#include <sys/atomic.h>
#include <sys/module.h>
#include <sys/intr.h>
#include <sys/time.h>

#include "hdaudiovar.h"
#include "hdaudioreg.h"
#include "hdaudioio.h"
#include "hdaudio_verbose.h"
#include "hdaudiodevs.h"

/* #define	HDAUDIO_DEBUG */

#define	HDAUDIO_RESET_TIMEOUT	5000
#define HDAUDIO_CORB_TIMEOUT	1000
#define	HDAUDIO_RIRB_TIMEOUT	5000
/*
 * LispBSD: how long a command waits for its reply, in 10 us steps.  The wait
 * spins with sc_corb_mtx held at IPL_AUDIO, so it bounds how long a missing
 * reply holds off the stream interrupt on that CPU; 50 ms (the RIRB timeout
 * above) was five 10 ms audio blocks.  Codecs answer within a few frames.
 */
#define	HDAUDIO_CMD_TIMEOUT	500
#define	HDAUDIO_CMD_SETTLE	100	/* after a timeout: let the late reply land */
/*
 * LispBSD: a codec that missed HDAUDIO_DEAD_MISSES replies in a row is only
 * asked again once per HDAUDIO_DEAD_RETRY_MS.  The other commands to it fail
 * at once.  The HDMI codec does not answer while the display is powered down,
 * and every resume sent it 23 commands that each waited out the timeout.
 */
#define	HDAUDIO_DEAD_MISSES	3
#define	HDAUDIO_DEAD_RETRY_MS	1000

/*
 * LispBSD: counters for hw.hdaudio.stats (all controllers together).
 */
static struct hdaudio_stats {
	volatile uint64_t	cmd_timeouts;	/* no reply in HDAUDIO_CMD_TIMEOUT */
	volatile uint64_t	cmd_skipped;	/* not sent, the codec does not answer */
	volatile uint64_t	stale_replies;	/* replies nobody was waiting for */
	volatile uint64_t	foreign_replies;/* reply from another codec */
	volatile uint64_t	unsol_events;
	volatile uint64_t	unsol_dropped;	/* queue full */
	volatile uint64_t	stream_irqs;	/* buffer completion interrupts */
	volatile uint64_t	stream_late;	/* periods found complete beyond one */
	volatile uint64_t	stream_early;	/* completion before LPIB crossed */
	volatile uint64_t	stream_laps;	/* whole rings lost (time based) */
	volatile uint64_t	stream_fifoe;	/* FIFO errors */
	volatile uint64_t	stream_dese;	/* descriptor errors */
	volatile uint64_t	stream_spurious;/* stream interrupt, no status */
} hdaudio_stats;

#define	HDAUDIO_STAT_INC(f)	atomic_inc_64(&hdaudio_stats.f)
#define	HDAUDIO_STAT_ADD(f, n)	atomic_add_64(&hdaudio_stats.f, (n))

#define	HDAUDIO_CODEC_DELAY	1000	/* spec calls for 250 */

dev_type_open(hdaudioopen);
dev_type_close(hdaudioclose);
dev_type_ioctl(hdaudioioctl);

const struct cdevsw hdaudio_cdevsw = {
	.d_open = hdaudioopen,
	.d_close = hdaudioclose,
	.d_read = noread,
	.d_write = nowrite,
	.d_ioctl = hdaudioioctl,
	.d_stop = nostop,
	.d_tty = notty,
	.d_poll = nopoll,
	.d_mmap = nommap,
	.d_kqfilter = nokqfilter,
	.d_discard = nodiscard,
	.d_flag = D_OTHER
};

extern struct cfdriver hdaudio_cd;

#define	HDAUDIOUNIT(x)	minor((x))

static void
hdaudio_stream_init(struct hdaudio_softc *sc, int nis, int nos, int nbidir)
{
	int i, cnt = 0;

	for (i = 0; i < nis && cnt < HDAUDIO_MAX_STREAMS; i++) {
		sc->sc_stream[cnt].st_host = sc;
		sc->sc_stream[cnt].st_enable = true;
		sc->sc_stream[cnt].st_shift = cnt;
		sc->sc_stream[cnt++].st_type = HDAUDIO_STREAM_ISS;
	}
	for (i = 0; i < nos && cnt < HDAUDIO_MAX_STREAMS; i++) {
		sc->sc_stream[cnt].st_host = sc;
		sc->sc_stream[cnt].st_enable = true;
		sc->sc_stream[cnt].st_shift = cnt;
		sc->sc_stream[cnt++].st_type = HDAUDIO_STREAM_OSS;
	}
	for (i = 0; i < nbidir && cnt < HDAUDIO_MAX_STREAMS; i++) {
		sc->sc_stream[cnt].st_host = sc;
		sc->sc_stream[cnt].st_enable = true;
		sc->sc_stream[cnt].st_shift = cnt;
		sc->sc_stream[cnt++].st_type = HDAUDIO_STREAM_BSS;
	}

	for (i = 0; i < cnt; i++)
		hdaudio_stream_stop(&sc->sc_stream[i]);

	sc->sc_stream_mask = 0;
}

static void
hdaudio_codec_init(struct hdaudio_softc *sc)
{
	int i;

	for (i = 0; i < HDAUDIO_MAX_CODECS; i++) {
		sc->sc_codec[i].co_addr = i;
		sc->sc_codec[i].co_host = sc;
	}
}

static void
hdaudio_init(struct hdaudio_softc *sc)
{
	const uint8_t vmaj = hda_read1(sc, HDAUDIO_MMIO_VMAJ);
	const uint8_t vmin = hda_read1(sc, HDAUDIO_MMIO_VMIN);
	const uint16_t gcap = hda_read2(sc, HDAUDIO_MMIO_GCAP);
	const int nis = HDAUDIO_GCAP_ISS(gcap);
	const int nos = HDAUDIO_GCAP_OSS(gcap);
	const int nbidir = HDAUDIO_GCAP_BSS(gcap);
	const int nsdo = HDAUDIO_GCAP_NSDO(gcap);
	const int addr64 = HDAUDIO_GCAP_64OK(gcap);

	hda_print(sc, "HDA ver. %d.%d, OSS %d, ISS %d, BSS %d, SDO %d%s\n",
	    vmaj, vmin, nos, nis, nbidir, nsdo, addr64 ? ", 64-bit" : "");

	/* Initialize codecs and streams */
	hdaudio_codec_init(sc);
	hdaudio_stream_init(sc, nis, nos, nbidir);
}

static int
hdaudio_codec_probe(struct hdaudio_softc *sc)
{
	uint16_t statests;
	int codecid;

	statests = hda_read2(sc, HDAUDIO_MMIO_STATESTS);
	for (codecid = 0; codecid < HDAUDIO_MAX_CODECS; codecid++)
		if (statests & (1 << codecid))
			sc->sc_codec[codecid].co_valid = true;
	hda_write2(sc, HDAUDIO_MMIO_STATESTS, statests);

	return statests;
}

int
hdaudio_dma_alloc(struct hdaudio_softc *sc, struct hdaudio_dma *dma,
    int flags)
{
	int err;

	KASSERT(dma->dma_size > 0);

	err = bus_dmamem_alloc(sc->sc_dmat, dma->dma_size, 128, 0,
	    dma->dma_segs, sizeof(dma->dma_segs) / sizeof(dma->dma_segs[0]),
	    &dma->dma_nsegs, BUS_DMA_WAITOK);
	if (err)
		return err;
	err = bus_dmamem_map(sc->sc_dmat, dma->dma_segs, dma->dma_nsegs,
	    dma->dma_size, &dma->dma_addr, BUS_DMA_WAITOK | flags);
	if (err)
		goto free;
	err = bus_dmamap_create(sc->sc_dmat, dma->dma_size, dma->dma_nsegs,
	    dma->dma_size, 0, BUS_DMA_WAITOK, &dma->dma_map);
	if (err)
		goto unmap;
	err = bus_dmamap_load(sc->sc_dmat, dma->dma_map, dma->dma_addr,
	    dma->dma_size, NULL, BUS_DMA_WAITOK | flags);
	if (err)
		goto destroy;

	memset(dma->dma_addr, 0, dma->dma_size);
	bus_dmamap_sync(sc->sc_dmat, dma->dma_map, 0, dma->dma_size,
	    BUS_DMASYNC_PREWRITE);

	dma->dma_valid = true;
	return 0;

destroy:
	bus_dmamap_destroy(sc->sc_dmat, dma->dma_map);
unmap:
	bus_dmamem_unmap(sc->sc_dmat, dma->dma_addr, dma->dma_size);
free:
	bus_dmamem_free(sc->sc_dmat, dma->dma_segs, dma->dma_nsegs);

	dma->dma_valid = false;
	return err;
}

void
hdaudio_dma_free(struct hdaudio_softc *sc, struct hdaudio_dma *dma)
{
	if (dma->dma_valid == false)
		return;
	bus_dmamap_unload(sc->sc_dmat, dma->dma_map);
	bus_dmamap_destroy(sc->sc_dmat, dma->dma_map);
	bus_dmamem_unmap(sc->sc_dmat, dma->dma_addr, dma->dma_size);
	bus_dmamem_free(sc->sc_dmat, dma->dma_segs, dma->dma_nsegs);
	dma->dma_valid = false;
}

static void
hdaudio_corb_enqueue(struct hdaudio_softc *sc, int addr, int nid,
    uint32_t control, uint32_t param)
{
	uint32_t *corb = DMA_KERNADDR(&sc->sc_corb);
	uint32_t verb;
	uint16_t corbrp;
	int wp;

	/* Build command */
	verb = (addr << 28) | (nid << 20) | (control << 8) | param;

	/* Fetch and update write pointer */
	corbrp = hda_read2(sc, HDAUDIO_MMIO_CORBWP);
	wp = (corbrp & 0xff) + 1;
	if (wp >= (sc->sc_corb.dma_size / sizeof(*corb)))
		wp = 0;

	/* Enqueue command */
	bus_dmamap_sync(sc->sc_dmat, sc->sc_corb.dma_map, 0,
	    sc->sc_corb.dma_size, BUS_DMASYNC_POSTWRITE);
	corb[wp] = verb;
	bus_dmamap_sync(sc->sc_dmat, sc->sc_corb.dma_map, 0,
	    sc->sc_corb.dma_size, BUS_DMASYNC_PREWRITE);

	/* Commit updated write pointer */
	hda_write2(sc, HDAUDIO_MMIO_CORBWP, wp);
}

static void
hdaudio_rirb_unsol(struct hdaudio_softc *sc, uint32_t resp, uint32_t resp_ex)
{
	struct hdaudio_codec *co;
	struct hdaudio_function_group *fg;
	uint8_t codecid = resp_ex & 0xf;	/* RIRB_CODEC_ID */
	unsigned int i;

	if (codecid >= HDAUDIO_MAX_CODECS) {
		hda_error(sc, "unsol: codec id 0x%02x out of range\n", codecid);
		return;
	}
	co = &sc->sc_codec[codecid];
	if (sc->sc_codec[codecid].co_valid == false) {
		hda_error(sc, "unsol: codec id 0x%02x not valid\n", codecid);
		return;
	}

	for (i = 0; i < co->co_nfg; i++) {
		fg = &co->co_fg[i];
		if (fg->fg_device && fg->fg_unsol)
			fg->fg_unsol(fg->fg_device, resp);
	}
}

/*
 * LispBSD: take the next entry the controller has written to the RIRB, if
 * any.  Never waits.  Caller holds sc_corb_mtx.
 */
static bool
hdaudio_rirb_next(struct hdaudio_softc *sc, struct rirb_entry *entry)
{
	uint64_t *rirb = DMA_KERNADDR(&sc->sc_rirb);
	uint16_t rirbwp;

	KASSERT(mutex_owned(&sc->sc_corb_mtx));

	rirbwp = hda_read2(sc, HDAUDIO_MMIO_RIRBWP);
	if ((rirbwp & 0xff) == sc->sc_rirbrp)
		return false;

	sc->sc_rirbrp++;
	if (sc->sc_rirbrp >= (sc->sc_rirb.dma_size / sizeof(*rirb)))
		sc->sc_rirbrp = 0;

	bus_dmamap_sync(sc->sc_dmat, sc->sc_rirb.dma_map, 0,
	    sc->sc_rirb.dma_size, BUS_DMASYNC_POSTREAD);
	*entry = *(struct rirb_entry *)&rirb[sc->sc_rirbrp];
	bus_dmamap_sync(sc->sc_dmat, sc->sc_rirb.dma_map, 0,
	    sc->sc_rirb.dma_size, BUS_DMASYNC_PREREAD);

	hda_trace(sc, "%s: response %08X %08X\n",
	    RIRB_UNSOL(entry) ? "unsol" : "cmd  ", entry->resp, entry->resp_ex);
	return true;
}

/* Queue an unsolicited response for the soft interrupt.  Holds sc_corb_mtx. */
static void
hdaudio_unsol_queue(struct hdaudio_softc *sc, const struct rirb_entry *entry)
{
	u_int next = (sc->sc_unsolq_tail + 1) % HDAUDIO_UNSOLQ_LEN;

	KASSERT(mutex_owned(&sc->sc_corb_mtx));

	HDAUDIO_STAT_INC(unsol_events);
	if (next == sc->sc_unsolq_head) {
		HDAUDIO_STAT_INC(unsol_dropped);
		return;
	}
	sc->sc_unsolq[sc->sc_unsolq_tail].resp = entry->resp;
	sc->sc_unsolq[sc->sc_unsolq_tail].resp_ex = entry->resp_ex;
	sc->sc_unsolq_tail = next;
}

/*
 * LispBSD: empty the RIRB without waiting.  Unsolicited responses go to the
 * queue; solicited ones have nobody waiting for them (the late reply to a
 * command that timed out) and are dropped, so a later command can never take
 * one for its own.  Returns whether unsolicited work is pending.
 */
static bool
hdaudio_rirb_drain(struct hdaudio_softc *sc)
{
	struct rirb_entry entry;

	KASSERT(mutex_owned(&sc->sc_corb_mtx));

	while (hdaudio_rirb_next(sc, &entry)) {
		if (RIRB_UNSOL(&entry))
			hdaudio_unsol_queue(sc, &entry);
		else
			HDAUDIO_STAT_INC(stale_replies);
	}
	return sc->sc_unsolq_head != sc->sc_unsolq_tail;
}

/* Soft interrupt: run the queued unsolicited responses, lock not held. */
static void
hdaudio_unsol_softint(void *arg)
{
	struct hdaudio_softc *sc = arg;
	uint32_t resp, resp_ex;

	for (;;) {
		mutex_enter(&sc->sc_corb_mtx);
		if (sc->sc_unsolq_head == sc->sc_unsolq_tail) {
			mutex_exit(&sc->sc_corb_mtx);
			return;
		}
		resp = sc->sc_unsolq[sc->sc_unsolq_head].resp;
		resp_ex = sc->sc_unsolq[sc->sc_unsolq_head].resp_ex;
		sc->sc_unsolq_head = (sc->sc_unsolq_head + 1) %
		    HDAUDIO_UNSOLQ_LEN;
		mutex_exit(&sc->sc_corb_mtx);

		/* Events may arrive just before a runtime suspend; drop them. */
		if (!sc->sc_rt_suspended)
			hdaudio_rirb_unsol(sc, resp, resp_ex);
	}
}

/*
 * Send one verb and wait for its reply.  Caller holds sc_corb_mtx.  Returns 0
 * with the reply in *respp, or ETIMEDOUT (and 0xffffffff in *respp).
 */
static int
hdaudio_command_locked(struct hdaudio_codec *co, int nid, uint32_t control,
    uint32_t param, uint32_t *respp)
{
	struct hdaudio_softc *sc = co->co_host;
	struct rirb_entry entry;
	bool pending;
	int retry, error;

	KASSERT(mutex_owned(&sc->sc_corb_mtx));

	/* LispBSD: see HDAUDIO_DEAD_MISSES. */
	if (co->co_misses >= HDAUDIO_DEAD_MISSES &&
	    getticks() - co->co_last_try <
	    mstohz(HDAUDIO_DEAD_RETRY_MS)) {
		HDAUDIO_STAT_INC(cmd_skipped);
		*respp = 0xffffffff;
		return ETIMEDOUT;
	}
	co->co_last_try = getticks();

	/*
	 * LispBSD: the previous command timed out; its reply may still come.
	 * Give it a moment and drop whatever lands, so it cannot be returned
	 * as the reply to this command.
	 */
	if (sc->sc_rirb_desync) {
		for (retry = HDAUDIO_CMD_SETTLE; retry > 0; retry--) {
			(void)hdaudio_rirb_drain(sc);
			hda_delay(10);
		}
		sc->sc_rirb_desync = false;
	}
	(void)hdaudio_rirb_drain(sc);

	hda_trace(sc, "cmd  : request %08X %08X (%02X)\n",
	    control, param, nid);
	hdaudio_corb_enqueue(sc, co->co_addr, nid, control, param);

	error = ETIMEDOUT;
	*respp = 0xffffffff;
	for (retry = HDAUDIO_CMD_TIMEOUT; retry > 0; ) {
		if (!hdaudio_rirb_next(sc, &entry)) {
			hda_delay(10);
			retry--;
			continue;
		}
		if (RIRB_UNSOL(&entry)) {
			hdaudio_unsol_queue(sc, &entry);
			continue;
		}
		if (RIRB_CODEC_ID(&entry) != co->co_addr) {
			/* A late reply from another codec's command. */
			HDAUDIO_STAT_INC(foreign_replies);
			continue;
		}
		*respp = entry.resp;
		error = 0;
		break;
	}
	if (error) {
		HDAUDIO_STAT_INC(cmd_timeouts);
		sc->sc_rirb_desync = true;
		if (co->co_misses < HDAUDIO_DEAD_MISSES) {
			hda_error(sc, "no response codec=%u nid=%d verb=0x%x param=0x%x corb=%x/%x rirb=%x/%x\n",
			    co->co_addr, nid, control, param,
			    hda_read2(sc, HDAUDIO_MMIO_CORBRP),
			    hda_read2(sc, HDAUDIO_MMIO_CORBWP),
			    hda_read2(sc, HDAUDIO_MMIO_RIRBWP), sc->sc_rirbrp);
			if (co->co_misses + 1 == HDAUDIO_DEAD_MISSES)
				hda_print(sc, "codec %u does not answer, "
				    "trying it once a second\n", co->co_addr);
		}
		co->co_misses++;
	} else {
		if (co->co_misses >= HDAUDIO_DEAD_MISSES)
			hda_print(sc, "codec %u answers again\n",
			    co->co_addr);
		co->co_misses = 0;
	}

	/* Clear response interrupt status */
	hda_write1(sc, HDAUDIO_MMIO_RIRBSTS, hda_read1(sc, HDAUDIO_MMIO_RIRBSTS));

	pending = sc->sc_unsolq_head != sc->sc_unsolq_tail;
	if (pending && sc->sc_unsol_sih != NULL)
		softint_schedule(sc->sc_unsol_sih);
	return error;
}

uint32_t
hdaudio_command(struct hdaudio_codec *co, int nid, uint32_t control,
    uint32_t param)
{
	uint32_t result;
	struct hdaudio_softc *sc = co->co_host;
	mutex_enter(&sc->sc_corb_mtx);
	(void)hdaudio_command_locked(co, nid, control, param, &result);
	mutex_exit(&sc->sc_corb_mtx);
	return result;
}

/*
 * LispBSD: as hdaudio_command, but tells a missing reply apart from a reply
 * of 0xffffffff (a pin sense with every bit set looked like "plugged in").
 */
int
hdaudio_command_checked(struct hdaudio_codec *co, int nid, uint32_t control,
    uint32_t param, uint32_t *respp)
{
	struct hdaudio_softc *sc = co->co_host;
	int error;

	mutex_enter(&sc->sc_corb_mtx);
	error = hdaudio_command_locked(co, nid, control, param, respp);
	mutex_exit(&sc->sc_corb_mtx);
	return error;
}

uint32_t
hdaudio_command_unlocked(struct hdaudio_codec *co, int nid, uint32_t control,
    uint32_t param)
{
	uint32_t result;

	(void)hdaudio_command_locked(co, nid, control, param, &result);
	return result;
}

static int
hdaudio_corb_setsize(struct hdaudio_softc *sc)
{
	uint8_t corbsize;
	bus_size_t bufsize = 0;

	/*
	 * The size of the CORB is programmable to 2, 16, or 256 entries
	 * by using the CORBSIZE register. Choose a size based on the
	 * controller capabilities, preferring a larger size when possible.
	 */
	corbsize = hda_read1(sc, HDAUDIO_MMIO_CORBSIZE);
	corbsize &= ~0x3;
	if ((corbsize >> 4) & 0x4) {
		corbsize |= 0x2;
		bufsize = 1024;
	} else if ((corbsize >> 4) & 0x2) {
		corbsize |= 0x1;
		bufsize = 64;
	} else if ((corbsize >> 4) & 0x1) {
		corbsize |= 0x0;
		bufsize = 8;
	} else {
		hda_error(sc, "couldn't configure CORB size\n");
		return ENXIO;
	}

#if defined(HDAUDIO_DEBUG)
	hda_print(sc, "using %d byte CORB (cap %X)\n",
	    (int)bufsize, corbsize >> 4);
#endif

	sc->sc_corb.dma_size = bufsize;
	sc->sc_corb.dma_sizereg = corbsize;

	return 0;
}

static int
hdaudio_corb_config(struct hdaudio_softc *sc)
{
	uint32_t corbubase, corblbase;
	uint16_t corbrp;
	int retry = HDAUDIO_CORB_TIMEOUT;

	/* Program command buffer base address and size */
	corblbase = (uint32_t)DMA_DMAADDR(&sc->sc_corb);
	corbubase = (uint32_t)(((uint64_t)DMA_DMAADDR(&sc->sc_corb)) >> 32);
	hda_write4(sc, HDAUDIO_MMIO_CORBLBASE, corblbase);
	hda_write4(sc, HDAUDIO_MMIO_CORBUBASE, corbubase);
	hda_write1(sc, HDAUDIO_MMIO_CORBSIZE, sc->sc_corb.dma_sizereg);

	/* Clear the read and write pointers */
	hda_write2(sc, HDAUDIO_MMIO_CORBRP, HDAUDIO_CORBRP_RP_RESET);
	hda_write2(sc, HDAUDIO_MMIO_CORBRP, 0);
	do {
		hda_delay(10);
		corbrp = hda_read2(sc, HDAUDIO_MMIO_CORBRP);
	} while (--retry > 0 && (corbrp & HDAUDIO_CORBRP_RP_RESET) != 0);
	if (retry == 0) {
		hda_error(sc, "timeout resetting CORB\n");
		return ETIME;
	}
	hda_write2(sc, HDAUDIO_MMIO_CORBWP, 0);

	return 0;
}

static int
hdaudio_corb_stop(struct hdaudio_softc *sc)
{
	uint8_t corbctl;
	int retry = HDAUDIO_CORB_TIMEOUT;

	/* Stop the CORB if necessary */
	corbctl = hda_read1(sc, HDAUDIO_MMIO_CORBCTL);
	if (corbctl & HDAUDIO_CORBCTL_RUN) {
		corbctl &= ~HDAUDIO_CORBCTL_RUN;
		hda_write1(sc, HDAUDIO_MMIO_CORBCTL, corbctl);
		do {
			hda_delay(10);
			corbctl = hda_read1(sc, HDAUDIO_MMIO_CORBCTL);
		} while (--retry > 0 && (corbctl & HDAUDIO_CORBCTL_RUN) != 0);
		if (retry == 0) {
			hda_error(sc, "timeout stopping CORB\n");
			return ETIME;
		}
	}

	return 0;
}

static int
hdaudio_corb_start(struct hdaudio_softc *sc)
{
	uint8_t corbctl;
	int retry = HDAUDIO_CORB_TIMEOUT;

	/* Start the CORB if necessary */
	corbctl = hda_read1(sc, HDAUDIO_MMIO_CORBCTL);
	if ((corbctl & HDAUDIO_CORBCTL_RUN) == 0) {
		corbctl |= HDAUDIO_CORBCTL_RUN;
		hda_write1(sc, HDAUDIO_MMIO_CORBCTL, corbctl);
		do {
			hda_delay(10);
			corbctl = hda_read1(sc, HDAUDIO_MMIO_CORBCTL);
		} while (--retry > 0 && (corbctl & HDAUDIO_CORBCTL_RUN) == 0);
		if (retry == 0) {
			hda_error(sc, "timeout starting CORB\n");
			return ETIME;
		}
	}

	return 0;
}

static int
hdaudio_rirb_stop(struct hdaudio_softc *sc)
{
	uint8_t rirbctl;
	int retry = HDAUDIO_RIRB_TIMEOUT;

	/* Stop the RIRB if necessary */
	rirbctl = hda_read1(sc, HDAUDIO_MMIO_RIRBCTL);
	if (rirbctl & (HDAUDIO_RIRBCTL_RUN|HDAUDIO_RIRBCTL_ROI_EN)) {
		rirbctl &= ~HDAUDIO_RIRBCTL_RUN;
		rirbctl &= ~HDAUDIO_RIRBCTL_ROI_EN;
		hda_write1(sc, HDAUDIO_MMIO_RIRBCTL, rirbctl);
		do {
			hda_delay(10);
			rirbctl = hda_read1(sc, HDAUDIO_MMIO_RIRBCTL);
		} while (--retry > 0 && (rirbctl & HDAUDIO_RIRBCTL_RUN) != 0);
		if (retry == 0) {
			hda_error(sc, "timeout stopping RIRB\n");
			return ETIME;
		}
	}

	return 0;
}

static int
hdaudio_rirb_start(struct hdaudio_softc *sc)
{
	uint8_t rirbctl;
	int retry = HDAUDIO_RIRB_TIMEOUT;

	/* Set the RIRB interrupt count */
	hda_write2(sc, HDAUDIO_MMIO_RINTCNT, 1);

	/* Start the RIRB */
	rirbctl = hda_read1(sc, HDAUDIO_MMIO_RIRBCTL);
	rirbctl |= HDAUDIO_RIRBCTL_RUN;
	rirbctl |= HDAUDIO_RIRBCTL_INT_EN;
	hda_write1(sc, HDAUDIO_MMIO_RIRBCTL, rirbctl);
	do {
		hda_delay(10);
		rirbctl = hda_read1(sc, HDAUDIO_MMIO_RIRBCTL);
	} while (--retry > 0 && (rirbctl & HDAUDIO_RIRBCTL_RUN) == 0);
	if (retry == 0) {
		hda_error(sc, "timeout starting RIRB\n");
		return ETIME;
	}

	return 0;
}

static int
hdaudio_rirb_setsize(struct hdaudio_softc *sc)
{
	uint8_t rirbsize;
	bus_size_t bufsize = 0;

	/*
	 * The size of the RIRB is programmable to 2, 16, or 256 entries
	 * by using the RIRBSIZE register. Choose a size based on the
	 * controller capabilities, preferring a larger size when possible.
	 */
	rirbsize = hda_read1(sc, HDAUDIO_MMIO_RIRBSIZE);
	rirbsize &= ~0x3;
	if ((rirbsize >> 4) & 0x4) {
		rirbsize |= 0x2;
		bufsize = 2048;
	} else if ((rirbsize >> 4) & 0x2) {
		rirbsize |= 0x1;
		bufsize = 128;
	} else if ((rirbsize >> 4) & 0x1) {
		rirbsize |= 0x0;
		bufsize = 16;
	} else {
		hda_error(sc, "couldn't configure RIRB size\n");
		return ENXIO;
	}

#if defined(HDAUDIO_DEBUG)
	hda_print(sc, "using %d byte RIRB (cap %X)\n",
	    (int)bufsize, rirbsize >> 4);
#endif

	sc->sc_rirb.dma_size = bufsize;
	sc->sc_rirb.dma_sizereg = rirbsize;

	return 0;
}

static int
hdaudio_rirb_config(struct hdaudio_softc *sc)
{
	uint32_t rirbubase, rirblbase;

	/* Program command buffer base address and size */
	rirblbase = (uint32_t)DMA_DMAADDR(&sc->sc_rirb);
	rirbubase = (uint32_t)(((uint64_t)DMA_DMAADDR(&sc->sc_rirb)) >> 32);
	hda_write4(sc, HDAUDIO_MMIO_RIRBLBASE, rirblbase);
	hda_write4(sc, HDAUDIO_MMIO_RIRBUBASE, rirbubase);
	hda_write1(sc, HDAUDIO_MMIO_RIRBSIZE, sc->sc_rirb.dma_sizereg);

	/* Clear the write pointer */
	hda_write2(sc, HDAUDIO_MMIO_RIRBWP, HDAUDIO_RIRBWP_WP_RESET);
	sc->sc_rirbrp = 0;
	sc->sc_rirb_desync = false;	/* LispBSD: a fresh ring owes nothing */

	return 0;
}

static int
hdaudio_reset(struct hdaudio_softc *sc)
{
	int retry = HDAUDIO_RESET_TIMEOUT;
	uint32_t gctl;
	int err;

	if ((err = hdaudio_rirb_stop(sc)) != 0) {
		hda_error(sc, "couldn't reset because RIRB is busy\n");
		return err;
	}
	if ((err = hdaudio_corb_stop(sc)) != 0) {
		hda_error(sc, "couldn't reset because CORB is busy\n");
		return err;
	}

	/* Disable wake events */
	hda_write2(sc, HDAUDIO_MMIO_WAKEEN, 0);

	/* Disable interrupts */
	hdaudio_intctl_update(sc, ~0U, 0);

	/* Clear state change status register */
	hda_write2(sc, HDAUDIO_MMIO_STATESTS,
	    hda_read2(sc, HDAUDIO_MMIO_STATESTS));
	hda_write1(sc, HDAUDIO_MMIO_RIRBSTS,
	    hda_read1(sc, HDAUDIO_MMIO_RIRBSTS));

	/* Put the controller into reset state */
	gctl = hda_read4(sc, HDAUDIO_MMIO_GCTL);
	gctl &= ~HDAUDIO_GCTL_CRST;
	hda_write4(sc, HDAUDIO_MMIO_GCTL, gctl);
	do {
		hda_delay(10);
		gctl = hda_read4(sc, HDAUDIO_MMIO_GCTL);
	} while (--retry > 0 && (gctl & HDAUDIO_GCTL_CRST) != 0);
	if (retry == 0) {
		hda_error(sc, "timeout entering reset state\n");
		return ETIME;
	}

	hda_delay(1000);

	/* Now the controller is in reset state, so bring it out */
	retry = HDAUDIO_RESET_TIMEOUT;
	hda_write4(sc, HDAUDIO_MMIO_GCTL, gctl | HDAUDIO_GCTL_CRST);
	do {
		hda_delay(10);
		gctl = hda_read4(sc, HDAUDIO_MMIO_GCTL);
	} while (--retry > 0 && (gctl & HDAUDIO_GCTL_CRST) == 0);
	if (retry == 0) {
		hda_error(sc, "timeout leaving reset state\n");
		return ETIME;
	}

	hda_delay(2000);

	/* Accept unsolicited responses */
	hda_write4(sc, HDAUDIO_MMIO_GCTL, gctl | HDAUDIO_GCTL_UNSOL_EN);

	return 0;
}

/*
 * LISPBSD: stop the command rings, wake events and interrupts, and put the
 * link in reset (CRST clear).  The codecs are reset with the link.  Returns
 * 0, or ETIME if CRST did not clear.
 */
int
hdaudio_link_down(struct hdaudio_softc *sc)
{
	int retry = HDAUDIO_RESET_TIMEOUT;
	uint32_t gctl;

	(void)hdaudio_rirb_stop(sc);
	(void)hdaudio_corb_stop(sc);
	hda_write2(sc, HDAUDIO_MMIO_WAKEEN, 0);
	hdaudio_intctl_update(sc, ~0U, 0);
	hda_write2(sc, HDAUDIO_MMIO_STATESTS,
	    hda_read2(sc, HDAUDIO_MMIO_STATESTS));

	gctl = hda_read4(sc, HDAUDIO_MMIO_GCTL);
	hda_write4(sc, HDAUDIO_MMIO_GCTL, gctl & ~HDAUDIO_GCTL_CRST);
	do {
		hda_delay(10);
		gctl = hda_read4(sc, HDAUDIO_MMIO_GCTL);
	} while (--retry > 0 && (gctl & HDAUDIO_GCTL_CRST) != 0);
	if (retry == 0) {
		hda_error(sc, "timeout entering reset state\n");
		return ETIME;
	}
	sc->sc_link_down = true;
	return 0;
}

/*
 * LISPBSD: INTCTL holds the global, controller and per-stream interrupt
 * enables, and more than one owner changes it (the audio streams here, the
 * DSP's host streams in sofdsp): every update is a read-modify-write under
 * this leaf spin lock, so none of them loses another's bit.
 */
void
hdaudio_intctl_update(struct hdaudio_softc *sc, uint32_t mask, uint32_t val)
{
	uint32_t v;

	mutex_spin_enter(&sc->sc_intctl_mtx);
	v = hda_read4(sc, HDAUDIO_MMIO_INTCTL);
	hda_write4(sc, HDAUDIO_MMIO_INTCTL, (v & ~mask) | (val & mask));
	mutex_spin_exit(&sc->sc_intctl_mtx);
}

static void
hdaudio_intr_enable(struct hdaudio_softc *sc)
{
	hda_write4(sc, HDAUDIO_MMIO_INTSTS,
	    hda_read4(sc, HDAUDIO_MMIO_INTSTS));
	hdaudio_intctl_update(sc, ~0U,
	    HDAUDIO_INTCTL_GIE | HDAUDIO_INTCTL_CIE);
}

static void
hdaudio_intr_disable(struct hdaudio_softc *sc)
{
	hdaudio_intctl_update(sc, ~0U, 0);
}

static int
hdaudio_config_print(void *opaque, const char *pnp)
{
	prop_dictionary_t dict = opaque;
	uint8_t fgtype, nid;
	uint16_t vendor, product;
	const char *type = "unknown";

	prop_dictionary_get_uint8(dict, "function-group-type", &fgtype);
	prop_dictionary_get_uint8(dict, "node-id", &nid);
	prop_dictionary_get_uint16(dict, "vendor-id", &vendor);
	prop_dictionary_get_uint16(dict, "product-id", &product);
	if (pnp) {
		if (fgtype == HDAUDIO_GROUP_TYPE_AFG)
			type = "hdafg";
		else if (fgtype == HDAUDIO_GROUP_TYPE_VSM_FG)
			type = "hdvsmfg";

		aprint_normal("%s at %s", type, pnp);
	}
	aprint_debug(" vendor 0x%04X product 0x%04X nid 0x%02X",
	    vendor, product, nid);

	return UNCONF;
}

static void
hdaudio_attach_fg(struct hdaudio_function_group *fg, prop_array_t config)
{
	struct hdaudio_codec *co = fg->fg_codec;
	struct hdaudio_softc *sc = co->co_host;
	prop_dictionary_t args = prop_dictionary_create();
	uint64_t fgptr = (vaddr_t)fg;
	int locs[1];

	prop_dictionary_set_uint8(args, "function-group-type", fg->fg_type);
	prop_dictionary_set_uint64(args, "function-group", fgptr);
	prop_dictionary_set_uint8(args, "node-id", fg->fg_nid);
	prop_dictionary_set_uint16(args, "vendor-id", fg->fg_vendor);
	prop_dictionary_set_uint16(args, "product-id", fg->fg_product);
	if (config)
		prop_dictionary_set(args, "pin-config", config);

	locs[0] = fg->fg_nid;

	fg->fg_device = config_found(sc->sc_dev, args, hdaudio_config_print,
	    CFARGS(.submatch = config_stdsubmatch,
		   .locators = locs));

	prop_object_release(args);
}

static void
hdaudio_codec_attach(struct hdaudio_codec *co)
{
	struct hdaudio_softc *sc = co->co_host;
	struct hdaudio_function_group *fg;
	uint32_t vid, snc, fgrp;
	int starting_node, num_nodes, nid;

	if (co->co_valid == false)
		return;

	vid = hdaudio_command(co, 0, CORB_GET_PARAMETER, COP_VENDOR_ID);
	snc = hdaudio_command(co, 0, CORB_GET_PARAMETER,
	    COP_SUBORDINATE_NODE_COUNT);

	/* make sure the vendor and product IDs are valid */
	if (vid == 0xffffffff || vid == 0x00000000)
		return;

#ifdef HDAUDIO_DEBUG
	uint32_t rid = hdaudio_command(co, 0, CORB_GET_PARAMETER,
	    COP_REVISION_ID);
	hda_print(sc, "Codec%02X: %04X:%04X HDA %d.%d rev %d stepping %d\n",
	    co->co_addr, vid >> 16, vid & 0xffff,
	    (rid >> 20) & 0xf, (rid >> 16) & 0xf,
	    (rid >> 8) & 0xff, rid & 0xff);
#endif
	starting_node = (snc >> 16) & 0xff;
	num_nodes = snc & 0xff;

	/*
	 * If the total number of nodes is 0, there's nothing we can do.
	 * This shouldn't happen, so complain about it.
	 */
	if (num_nodes == 0) {
		hda_error(sc, "Codec%02X: No subordinate nodes found (%08x)\n",
		    co->co_addr, snc);
		return;
	}

	co->co_nfg = num_nodes;
	co->co_fg = kmem_zalloc(co->co_nfg * sizeof(*co->co_fg), KM_SLEEP);

	for (nid = starting_node; nid < starting_node + num_nodes; nid++) {
		fg = &co->co_fg[nid - starting_node];
		fg->fg_codec = co;
		fg->fg_nid = nid;
		fg->fg_vendor = vid >> 16;
		fg->fg_product = vid & 0xffff;

		fgrp = hdaudio_command(co, nid, CORB_GET_PARAMETER,
		    COP_FUNCTION_GROUP_TYPE);
		switch (fgrp & 0xff) {
		case 0x01:	/* Audio Function Group */
			fg->fg_type = HDAUDIO_GROUP_TYPE_AFG;
			break;
		case 0x02:	/* Vendor Specific Modem Function Group */
			fg->fg_type = HDAUDIO_GROUP_TYPE_VSM_FG;
			break;
		default:
			/* Function group type not supported */
			fg->fg_type = HDAUDIO_GROUP_TYPE_UNKNOWN;
			break;
		}
		hdaudio_attach_fg(fg, NULL);
	}
}

int
hdaudio_stream_tag(struct hdaudio_stream *st)
{
	int ret = 0;

	switch (st->st_type) {
	case HDAUDIO_STREAM_ISS:
		ret = 1;
		break;
	case HDAUDIO_STREAM_OSS:
		ret = 2;
		break;
	case HDAUDIO_STREAM_BSS:
		ret = 3;
		break;
	}

	return ret;
}

/*
 * LispBSD runtime power management.
 *
 * hw.hdaudio.power_save seconds after the last audio device closes (and
 * at boot), every codec function group is put in D3 and the controller
 * in D3hot (the bus driver's sc_rt_suspend).  The first open brings
 * everything back through the same path s2idle resume uses; a mixer write
 * holds a use reference around its hardware access.  The idle timer is a
 * deferrable callout: it does not wake an idle CPU (and so fires at most
 * machdep.cidle.maxskip late); the worker revalidates the deadline from
 * the last release, so a use in between restarts the interval instead of
 * being followed by an immediate suspend.  power_save 0: never suspend,
 * and writing 0 wakes a suspended controller; writing a delay re-arms
 * idle controllers.
 */
int hdaudio_power_save = 10;

/*
 * LISPBSD: hw.hdaudio.link_reset.  A controller in D3hot with the link out
 * of reset keeps the HD Audio power domains of the PCH on (PPFEAR HDA_PGD0
 * and HDA_PGD3).  With link_reset set, the bus driver clears CRST before
 * D3 and the next resume resets the link and the codecs.
 */
int hdaudio_link_reset = 1;

static kmutex_t hdaudio_rt_listlock;
static SLIST_HEAD(, hdaudio_softc) hdaudio_rt_list =
    SLIST_HEAD_INITIALIZER(hdaudio_rt_list);
static bool hdaudio_rt_listinit;

static void
hdaudio_rt_arm(struct hdaudio_softc *sc)
{
	KASSERT(mutex_owned(&sc->sc_rt_lock));
	if (hdaudio_power_save > 0 && !sc->sc_rt_suspended &&
	    sc->sc_rt_wq != NULL)
		callout_schedule(&sc->sc_rt_callout, hz * hdaudio_power_save);
}

/*
 * LISPBSD: the codec function groups back to D0 after a suspend that did
 * not complete, so the next attempt starts from the state it expects.
 */
static void
hdaudio_rt_resume_fgs(struct hdaudio_softc *sc)
{
	struct hdaudio_function_group *fg;
	int i, j;

	for (i = 0; i < HDAUDIO_MAX_CODECS; i++) {
		if (!sc->sc_codec[i].co_valid)
			continue;
		for (j = 0; j < sc->sc_codec[i].co_nfg; j++) {
			fg = &sc->sc_codec[i].co_fg[j];
			if (fg->fg_device != NULL && fg->fg_rt_resume != NULL)
				(*fg->fg_rt_resume)(fg->fg_device);
		}
	}
}

static void
hdaudio_rt_suspend_locked(struct hdaudio_softc *sc)
{
	struct hdaudio_function_group *fg;
	int i, j;

	KASSERT(mutex_owned(&sc->sc_rt_lock));
	KASSERT(!sc->sc_rt_suspended);
	for (i = 0; i < HDAUDIO_MAX_CODECS; i++) {
		if (!sc->sc_codec[i].co_valid)
			continue;
		for (j = 0; j < sc->sc_codec[i].co_nfg; j++) {
			fg = &sc->sc_codec[i].co_fg[j];
			if (fg->fg_device != NULL && fg->fg_rt_suspend != NULL)
				(*fg->fg_rt_suspend)(fg->fg_device);
		}
	}
	if (sc->sc_rt_suspend != NULL && !(*sc->sc_rt_suspend)(sc)) {
		/*
		 * LISPBSD: the controller is still powered.  Recording it as
		 * suspended made the worker treat it as done and never try
		 * again: put the codecs back and retry later, backing off
		 * (power_save, doubling, at most an hour).
		 */
		u_int shift = MIN(sc->sc_rt_backoff, 9);
		int delay = MIN(hz * hdaudio_power_save * (1 << shift),
		    hz * 3600);

		sc->sc_rt_suspend_fails++;
		sc->sc_rt_backoff++;
		aprint_error_dev(sc->sc_dev, "runtime suspend of the controller"
		    " failed (%" PRIu64 " so far); retrying in %d s\n",
		    sc->sc_rt_suspend_fails, delay / hz);
		hdaudio_rt_resume_fgs(sc);
		if (sc->sc_rt_wq != NULL)
			callout_schedule(&sc->sc_rt_callout, MAX(delay, 1));
		return;
	}
	sc->sc_rt_backoff = 0;
	sc->sc_rt_suspended = true;
	sc->sc_rt_suspends++;
	aprint_debug_dev(sc->sc_dev, "runtime suspended\n");
}

/* Returns true when the hardware is usable again. */
static bool
hdaudio_rt_resume_locked(struct hdaudio_softc *sc)
{

	KASSERT(mutex_owned(&sc->sc_rt_lock));
	KASSERT(sc->sc_rt_suspended);
	if (sc->sc_rt_resume != NULL && !(*sc->sc_rt_resume)(sc)) {
		aprint_error_dev(sc->sc_dev, "runtime resume of the controller failed\n");
		return false;	/* stays suspended; the next use retries */
	}
	sc->sc_rt_suspended = false;	/* the interrupt handler may run again */
	hdaudio_rt_resume_fgs(sc);
	sc->sc_rt_resumes++;
	aprint_debug_dev(sc->sc_dev, "runtime resumed\n");
	return true;
}

static void
hdaudio_rt_work(struct work *wk, void *arg)
{
	struct hdaudio_softc *sc = arg;
	int idle, want;

	mutex_enter(&sc->sc_rt_lock);
	sc->sc_rt_queued = 0;
	if (sc->sc_rt_users == 0 && !sc->sc_rt_suspended &&
	    hdaudio_power_save > 0) {
		/* A use since the timer was set restarts the interval. */
		want = hz * hdaudio_power_save;
		idle = getticks() - sc->sc_rt_lastbusy;
		if (idle < want) {
			sc->sc_rt_stale++;
			callout_schedule(&sc->sc_rt_callout, want - idle);
		} else
			hdaudio_rt_suspend_locked(sc);
	}
	mutex_exit(&sc->sc_rt_lock);
}

static void
hdaudio_rt_timeout(void *arg)
{
	struct hdaudio_softc *sc = arg;

	/* softint: hand the sleeping work to the thread */
	if (sc->sc_rt_wq != NULL && atomic_swap_uint(&sc->sc_rt_queued, 1) == 0)
		workqueue_enqueue(sc->sc_rt_wq, &sc->sc_rt_work, NULL);
}

static void
hdaudio_rt_init(struct hdaudio_softc *sc)
{
	mutex_init(&sc->sc_rt_lock, MUTEX_DEFAULT, IPL_NONE);
	callout_init(&sc->sc_rt_callout, CALLOUT_MPSAFE | CALLOUT_DEFERRABLE);
	callout_setfunc(&sc->sc_rt_callout, hdaudio_rt_timeout, sc);
	sc->sc_rt_lastbusy = getticks();
	if (workqueue_create(&sc->sc_rt_wq, "hdaudiopm", hdaudio_rt_work, sc,
	    PRI_NONE, IPL_NONE, WQ_MPSAFE) != 0) {
		aprint_error_dev(sc->sc_dev, "no workqueue, runtime power management off\n");
		sc->sc_rt_wq = NULL;
	}
	if (!hdaudio_rt_listinit) {
		mutex_init(&hdaudio_rt_listlock, MUTEX_DEFAULT, IPL_NONE);
		hdaudio_rt_listinit = true;
	}
	mutex_enter(&hdaudio_rt_listlock);
	SLIST_INSERT_HEAD(&hdaudio_rt_list, sc, sc_rt_link);
	mutex_exit(&hdaudio_rt_listlock);
}

static void
hdaudio_rt_fini(struct hdaudio_softc *sc)
{
	mutex_enter(&hdaudio_rt_listlock);
	SLIST_REMOVE(&hdaudio_rt_list, sc, hdaudio_softc, sc_rt_link);
	mutex_exit(&hdaudio_rt_listlock);
	callout_halt(&sc->sc_rt_callout, NULL);
	callout_destroy(&sc->sc_rt_callout);
	if (sc->sc_rt_wq != NULL)
		workqueue_destroy(sc->sc_rt_wq);
	mutex_destroy(&sc->sc_rt_lock);
}

/*
 * Take a use reference: the hardware is awake and stays so until the
 * matching release.  Returns EIO when it could not be woken.
 */
int
hdaudio_rt_use(struct hdaudio_softc *sc)
{
	int error = 0;

	mutex_enter(&sc->sc_rt_lock);
	if (sc->sc_rt_suspended && !hdaudio_rt_resume_locked(sc))
		error = EIO;
	else {
		sc->sc_rt_users++;
		callout_stop(&sc->sc_rt_callout);
	}
	mutex_exit(&sc->sc_rt_lock);
	return error;
}

/* Drop a use reference; the last one starts the idle clock. */
void
hdaudio_rt_release(struct hdaudio_softc *sc)
{
	mutex_enter(&sc->sc_rt_lock);
	if (sc->sc_rt_users > 0)
		sc->sc_rt_users--;
	sc->sc_rt_lastbusy = getticks();
	if (sc->sc_rt_users == 0)
		hdaudio_rt_arm(sc);
	mutex_exit(&sc->sc_rt_lock);
}

/* The system (pmf) resume path brought the hardware up regardless. */
void
hdaudio_rt_pmf_resumed(struct hdaudio_softc *sc)
{
	mutex_enter(&sc->sc_rt_lock);
	sc->sc_rt_suspended = false;
	sc->sc_rt_lastbusy = getticks();
	if (sc->sc_rt_users == 0)
		hdaudio_rt_arm(sc);
	mutex_exit(&sc->sc_rt_lock);
}

/* hw.hdaudio.power_save: apply a new policy to every controller at once. */
static int
hdaudio_sysctl_power_save(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct hdaudio_softc *sc;
	int error, v;

	v = hdaudio_power_save;
	node.sysctl_data = &v;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (v < 0 || v > 3600)
		return EINVAL;
	hdaudio_power_save = v;
	if (!hdaudio_rt_listinit)
		return 0;
	mutex_enter(&hdaudio_rt_listlock);
	SLIST_FOREACH(sc, &hdaudio_rt_list, sc_rt_link) {
		mutex_enter(&sc->sc_rt_lock);
		if (v == 0) {
			callout_stop(&sc->sc_rt_callout);
			if (sc->sc_rt_suspended)
				(void)hdaudio_rt_resume_locked(sc);
		} else if (sc->sc_rt_users == 0 && !sc->sc_rt_suspended) {
			sc->sc_rt_lastbusy = getticks();
			hdaudio_rt_arm(sc);
		}
		mutex_exit(&sc->sc_rt_lock);
	}
	mutex_exit(&hdaudio_rt_listlock);
	return 0;
}

SYSCTL_SETUP(sysctl_hw_hdaudio_setup, "hw.hdaudio")
{
	const struct sysctlnode *node = NULL;

	sysctl_createv(clog, 0, NULL, &node, CTLFLAG_PERMANENT, CTLTYPE_NODE,
	    "hdaudio", SYSCTL_DESCR("HD audio"), NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL);
	if (node == NULL)
		return;
	sysctl_createv(clog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "power_save",
	    SYSCTL_DESCR("Seconds without an open audio device before the codecs and controller power down (0: never, and wake now)"),
	    hdaudio_sysctl_power_save, 0, NULL, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(clog, 0, &node, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT, "link_reset",
	    SYSCTL_DESCR("Put the link in reset before the controller enters D3, so that the PCH can power gate HD Audio"),
	    NULL, 0, &hdaudio_link_reset, 0, CTL_CREATE, CTL_EOL);

	/* LispBSD: hw.hdaudio.stats, command transport and stream accounting */
	{
		const struct sysctlnode *stats = NULL;
		static const struct {
			const char *name, *descr;
			volatile uint64_t *ptr;
		} ctr[] = {
#define	HDAUDIO_CTR(f, d)	{ #f, d, &hdaudio_stats.f }
			HDAUDIO_CTR(cmd_timeouts, "Codec commands without a reply"),
			HDAUDIO_CTR(cmd_skipped, "Codec commands not sent because the codec does not answer"),
			HDAUDIO_CTR(stale_replies, "Replies dropped because no command waited for them"),
			HDAUDIO_CTR(foreign_replies, "Replies dropped because another codec sent them"),
			HDAUDIO_CTR(unsol_events, "Unsolicited responses"),
			HDAUDIO_CTR(unsol_dropped, "Unsolicited responses dropped, queue full"),
			HDAUDIO_CTR(stream_irqs, "Buffer completion interrupts"),
			HDAUDIO_CTR(stream_late, "Blocks found complete beyond one per interrupt"),
			HDAUDIO_CTR(stream_early, "Completions taken before the position crossed"),
			HDAUDIO_CTR(stream_laps, "Whole DMA rings lost to a late interrupt"),
			HDAUDIO_CTR(stream_fifoe, "Stream FIFO errors"),
			HDAUDIO_CTR(stream_dese, "Stream descriptor errors"),
			HDAUDIO_CTR(stream_spurious, "Stream interrupts without status"),
#undef	HDAUDIO_CTR
		};
		size_t i;

		sysctl_createv(clog, 0, &node, &stats, CTLFLAG_PERMANENT,
		    CTLTYPE_NODE, "stats",
		    SYSCTL_DESCR("Codec command and stream counters"),
		    NULL, 0, NULL, 0, CTL_CREATE, CTL_EOL);
		for (i = 0; stats != NULL && i < __arraycount(ctr); i++)
			sysctl_createv(clog, 0, &stats, NULL,
			    CTLFLAG_PERMANENT | CTLFLAG_READONLY,
			    CTLTYPE_QUAD, ctr[i].name,
			    SYSCTL_DESCR(ctr[i].descr), NULL, 0,
			    __UNVOLATILE(ctr[i].ptr), 0, CTL_CREATE, CTL_EOL);
	}
}

int
hdaudio_attach(device_t dev, struct hdaudio_softc *sc)
{
	int err, i;

	KASSERT(sc->sc_memvalid == true);

	sc->sc_dev = dev;
	mutex_init(&sc->sc_corb_mtx, MUTEX_DEFAULT, IPL_AUDIO);
	mutex_init(&sc->sc_stream_mtx, MUTEX_DEFAULT, IPL_AUDIO);
	mutex_init(&sc->sc_intctl_mtx, MUTEX_SPIN, IPL_HIGH);
	sc->sc_unsol_sih = softint_establish(SOFTINT_SERIAL | SOFTINT_MPSAFE,
	    hdaudio_unsol_softint, sc);
	if (sc->sc_unsol_sih == NULL)
		aprint_error_dev(dev, "no soft interrupt, unsolicited events dropped\n");
	hdaudio_rt_init(sc);

	/*
	 * Put the controller into a known state by entering and leaving
	 * CRST as necessary.
	 */
	if ((err = hdaudio_reset(sc)) != 0)
		goto fail;

	/*
	 * From the spec:
	 *
	 * Must wait 250us after reading CRST as a 1 before assuming that
	 * codecs have all made status change requests and have been
	 * registered by the controller.
	 *
	 * In reality, we need to wait longer than this.
	 */
	hda_delay(HDAUDIO_CODEC_DELAY);

	/*
	 * Read device capabilities
	 */
	hdaudio_init(sc);

	/*
	 * Detect codecs
	 */
	if (hdaudio_codec_probe(sc) == 0) {
		hda_error(sc, "no codecs found\n");
		err = ENODEV;
		goto fail;
	}

	/*
	 * Ensure that the device is in a known state
	 */
	hda_write2(sc, HDAUDIO_MMIO_STATESTS, HDAUDIO_STATESTS_SDIWAKE);
	hda_write1(sc, HDAUDIO_MMIO_RIRBSTS,
	    HDAUDIO_RIRBSTS_RIRBOIS | HDAUDIO_RIRBSTS_RINTFL);
	hda_write4(sc, HDAUDIO_MMIO_INTSTS,
	    hda_read4(sc, HDAUDIO_MMIO_INTSTS));
	hda_write4(sc, HDAUDIO_MMIO_DPLBASE, 0);
	hda_write4(sc, HDAUDIO_MMIO_DPUBASE, 0);

	/*
	 * Initialize the CORB. First negotiate a command buffer size,
	 * then allocate and configure it.
	 */
	if ((err = hdaudio_corb_setsize(sc)) != 0)
		goto fail;
	if ((err = hdaudio_dma_alloc(sc, &sc->sc_corb, BUS_DMA_WRITE)) != 0)
		goto fail;
	if ((err = hdaudio_corb_config(sc)) != 0)
		goto fail;

	/*
	 * Initialize the RIRB.
	 */
	if ((err = hdaudio_rirb_setsize(sc)) != 0)
		goto fail;
	if ((err = hdaudio_dma_alloc(sc, &sc->sc_rirb, BUS_DMA_READ)) != 0)
		goto fail;
	if ((err = hdaudio_rirb_config(sc)) != 0)
		goto fail;

	/*
	 * Start the CORB and RIRB
	 */
	if ((err = hdaudio_corb_start(sc)) != 0)
		goto fail;
	if ((err = hdaudio_rirb_start(sc)) != 0)
		goto fail;

	/*
	 * Identify and attach discovered codecs
	 */
	for (i = 0; i < HDAUDIO_MAX_CODECS; i++)
		hdaudio_codec_attach(&sc->sc_codec[i]);

	/*
	 * Enable interrupts
	 */
	hdaudio_intr_enable(sc);

	/* Nothing is open yet: start the idle clock. */
	mutex_enter(&sc->sc_rt_lock);
	sc->sc_rt_lastbusy = getticks();
	hdaudio_rt_arm(sc);
	mutex_exit(&sc->sc_rt_lock);

fail:
	if (err)
		hda_error(sc, "device driver failed to attach\n");
	return err;
}

int
hdaudio_detach(struct hdaudio_softc *sc, int flags)
{
	int error;

	/* Disable interrupts */
	hdaudio_intr_disable(sc);

	error = config_detach_children(sc->sc_dev, flags);
	if (error != 0) {
		hdaudio_intr_enable(sc);
		return error;
	}

	hdaudio_rt_fini(sc);
	if (sc->sc_unsol_sih != NULL)
		softint_disestablish(sc->sc_unsol_sih);
	mutex_destroy(&sc->sc_corb_mtx);
	mutex_destroy(&sc->sc_stream_mtx);
	mutex_destroy(&sc->sc_intctl_mtx);

	hdaudio_dma_free(sc, &sc->sc_corb);
	hdaudio_dma_free(sc, &sc->sc_rirb);

	return 0;
}

bool
hdaudio_resume(struct hdaudio_softc *sc)
{
	uint32_t gctl;

	/*
	 * LISPBSD: if the controller kept its state across the sleep (it is
	 * back from D3hot with CRST still set) do not pull the link reset.
	 * A reset also resets every codec, and hdafg(4) cannot redo the
	 * vendor-specific initialisation the firmware did at boot: after a
	 * reset the ALC287 buzzed on every output until a cold boot, and the
	 * HDMI codec in the still-dark GPU timed out on every verb.
	 */
	gctl = hda_read4(sc, HDAUDIO_MMIO_GCTL);
	if (hda_read2(sc, HDAUDIO_MMIO_GCAP) != 0xffff &&
	    (gctl & HDAUDIO_GCTL_CRST) != 0) {
		aprint_debug_dev(sc->sc_dev,
		    "resume: controller state kept (GCTL=0x%x), link not reset\n",
		    gctl);
		(void)hdaudio_rirb_stop(sc);
		(void)hdaudio_corb_stop(sc);
	} else {
		if (sc->sc_link_down)
			aprint_debug_dev(sc->sc_dev,
			    "resume: link was put in reset, resetting\n");
		else
			aprint_normal_dev(sc->sc_dev, "resume: controller "
			    "lost its state (GCTL=0x%x), resetting\n", gctl);
		sc->sc_link_down = false;
		if (hdaudio_reset(sc) != 0)
			return false;
		sc->sc_link_resets++;
	}

	hda_delay(HDAUDIO_CODEC_DELAY);
	aprint_debug_dev(sc->sc_dev, "resume codec presence=0x%x\n",
	    hda_read2(sc, HDAUDIO_MMIO_STATESTS));

	/*
	 * Ensure that the device is in a known state
	 */
	hda_write2(sc, HDAUDIO_MMIO_STATESTS, HDAUDIO_STATESTS_SDIWAKE);
	hda_write1(sc, HDAUDIO_MMIO_RIRBSTS,
	    HDAUDIO_RIRBSTS_RIRBOIS | HDAUDIO_RIRBSTS_RINTFL);
	hda_write4(sc, HDAUDIO_MMIO_INTSTS,
	    hda_read4(sc, HDAUDIO_MMIO_INTSTS));
	hda_write4(sc, HDAUDIO_MMIO_DPLBASE, 0);
	hda_write4(sc, HDAUDIO_MMIO_DPUBASE, 0);

	if (hdaudio_corb_config(sc) != 0)
		return false;
	if (hdaudio_rirb_config(sc) != 0)
		return false;
	if (hdaudio_corb_start(sc) != 0)
		return false;
	if (hdaudio_rirb_start(sc) != 0)
		return false;

	hdaudio_intr_enable(sc);

	return true;
}

int
hdaudio_rescan(struct hdaudio_softc *sc, const char *ifattr, const int *locs)
{
	struct hdaudio_codec *co;
	struct hdaudio_function_group *fg;
	unsigned int codec;

	for (codec = 0; codec < HDAUDIO_MAX_CODECS; codec++) {
		co = &sc->sc_codec[codec];
		fg = co->co_fg;
		if (!co->co_valid || fg == NULL)
			continue;
		if (fg->fg_device)
			continue;
		hdaudio_attach_fg(fg, NULL);
	}

	return 0;
}

void
hdaudio_childdet(struct hdaudio_softc *sc, device_t child)
{
	struct hdaudio_codec *co;
	struct hdaudio_function_group *fg;
	unsigned int codec;

	for (codec = 0; codec < HDAUDIO_MAX_CODECS; codec++) {
		co = &sc->sc_codec[codec];
		fg = co->co_fg;
		if (!co->co_valid || fg == NULL)
			continue;
		if (fg->fg_device == child)
			fg->fg_device = NULL;
	}
}

int
hdaudio_intr(struct hdaudio_softc *sc)
{
	struct hdaudio_stream *st;
	uint32_t intsts, stream_mask;
	int streamid = 0;
	uint8_t rirbsts;

	if (__predict_false(sc->sc_rt_suspended))
		return 0;	/* LispBSD: controller in D3hot, registers read 1s */
	intsts = hda_read4(sc, HDAUDIO_MMIO_INTSTS);
	if (!(intsts & HDAUDIO_INTSTS_GIS))
		return 0;

	if (intsts & HDAUDIO_INTSTS_CIS) {
		rirbsts = hda_read1(sc, HDAUDIO_MMIO_RIRBSTS);
		/*
		 * LispBSD: only queue unsolicited responses here, and never
		 * wait for a command in progress on another CPU: it drains
		 * the ring itself, and waiting would hold off the streams.
		 */
		if ((rirbsts & HDAUDIO_RIRBSTS_RINTFL) &&
		    mutex_tryenter(&sc->sc_corb_mtx)) {
			bool pending = hdaudio_rirb_drain(sc);
			mutex_exit(&sc->sc_corb_mtx);
			if (pending && sc->sc_unsol_sih != NULL)
				softint_schedule(sc->sc_unsol_sih);
		}
		if (rirbsts & (HDAUDIO_RIRBSTS_RIRBOIS|HDAUDIO_RIRBSTS_RINTFL))
			hda_write1(sc, HDAUDIO_MMIO_RIRBSTS, rirbsts);
		hda_write4(sc, HDAUDIO_MMIO_INTSTS, HDAUDIO_INTSTS_CIS);
	}
	if (intsts & HDAUDIO_INTSTS_SIS_MASK) {
		mutex_enter(&sc->sc_stream_mtx);
		stream_mask = intsts & sc->sc_stream_mask;
		while (streamid < HDAUDIO_MAX_STREAMS && stream_mask != 0) {
			st = &sc->sc_stream[streamid++];
			if ((stream_mask & 1) != 0 && st->st_intr) {
				st->st_intr(st);
			}
			stream_mask >>= 1;
		}
		mutex_exit(&sc->sc_stream_mtx);
		hda_write4(sc, HDAUDIO_MMIO_INTSTS, HDAUDIO_INTSTS_SIS_MASK);
	}

	return 1;
}

struct hdaudio_stream *
hdaudio_stream_establish(struct hdaudio_softc *sc,
    enum hdaudio_stream_type type, int (*intr)(struct hdaudio_stream *),
    void *cookie)
{
	struct hdaudio_stream *st;
	struct hdaudio_dma dma;
	int i, err;

	dma.dma_size = sizeof(struct hdaudio_bdl_entry) * HDAUDIO_BDL_MAX;
	dma.dma_sizereg = 0;
	err = hdaudio_dma_alloc(sc, &dma, BUS_DMA_COHERENT | BUS_DMA_NOCACHE);
	if (err)
		return NULL;

	mutex_enter(&sc->sc_stream_mtx);
	for (i = 0; i < HDAUDIO_MAX_STREAMS; i++) {
		st = &sc->sc_stream[i];
		if (st->st_enable == false)
			break;
		if (st->st_type != type)
			continue;
		if (sc->sc_stream_mask & (1 << i))
			continue;

		/* Allocate stream */
		st->st_bdl = dma;
		st->st_intr = intr;
		st->st_cookie = cookie;
		sc->sc_stream_mask |= (1 << i);
		mutex_exit(&sc->sc_stream_mtx);
		return st;
	}
	mutex_exit(&sc->sc_stream_mtx);

	/* No streams of requested type available */
	hdaudio_dma_free(sc, &dma);
	return NULL;
}

void
hdaudio_stream_disestablish(struct hdaudio_stream *st)
{
	struct hdaudio_softc *sc = st->st_host;
	struct hdaudio_dma dma;

	KASSERT(sc->sc_stream_mask & (1 << st->st_shift));

	mutex_enter(&sc->sc_stream_mtx);
	sc->sc_stream_mask &= ~(1 << st->st_shift);
	st->st_intr = NULL;
	st->st_cookie = NULL;
	dma = st->st_bdl;
	st->st_bdl.dma_valid = false;
	mutex_exit(&sc->sc_stream_mtx);

	/* Can't bus_dmamem_unmap while holding a mutex.  */
	hdaudio_dma_free(sc, &dma);
}

/*
 * Convert most of audio_params_t to stream fmt descriptor; noticeably missing
 * is the # channels bits, as this is encoded differently in codec and
 * stream descriptors.
 *
 * TODO: validate that the stream and selected codecs can handle the fmt
 */
uint16_t
hdaudio_stream_param(struct hdaudio_stream *st, const audio_params_t *param)
{
	uint16_t fmt = 0;

	switch (param->encoding) {
	case AUDIO_ENCODING_AC3:
		fmt |= HDAUDIO_FMT_TYPE_NONPCM;
		break;
	default:
		fmt |= HDAUDIO_FMT_TYPE_PCM;
		break;
	}

	switch (param->sample_rate) {
	case 8000:
		fmt |= HDAUDIO_FMT_BASE_48 | HDAUDIO_FMT_MULT(1) |
		    HDAUDIO_FMT_DIV(6);
		break;
	case 11025:
		fmt |= HDAUDIO_FMT_BASE_44 | HDAUDIO_FMT_MULT(1) |
		    HDAUDIO_FMT_DIV(4);
		break;
	case 16000:
		fmt |= HDAUDIO_FMT_BASE_48 | HDAUDIO_FMT_MULT(1) |
		    HDAUDIO_FMT_DIV(3);
		break;
	case 22050:
		fmt |= HDAUDIO_FMT_BASE_44 | HDAUDIO_FMT_MULT(1) |
		    HDAUDIO_FMT_DIV(2);
		break;
	case 32000:
		fmt |= HDAUDIO_FMT_BASE_48 | HDAUDIO_FMT_MULT(2) |
		    HDAUDIO_FMT_DIV(3);
		break;
	case 44100:
		fmt |= HDAUDIO_FMT_BASE_44 | HDAUDIO_FMT_MULT(1);
		break;
	case 48000:
		fmt |= HDAUDIO_FMT_BASE_48 | HDAUDIO_FMT_MULT(1);
		break;
	case 88200:
		fmt |= HDAUDIO_FMT_BASE_44 | HDAUDIO_FMT_MULT(2);
		break;
	case 96000:
		fmt |= HDAUDIO_FMT_BASE_48 | HDAUDIO_FMT_MULT(2);
		break;
	case 176400:
		fmt |= HDAUDIO_FMT_BASE_44 | HDAUDIO_FMT_MULT(4);
		break;
	case 192000:
		fmt |= HDAUDIO_FMT_BASE_48 | HDAUDIO_FMT_MULT(4);
		break;
	default:
		return 0;
	}

	if (param->precision == 16 && param->validbits == 8)
		fmt |= HDAUDIO_FMT_BITS_8_16;
	else if (param->precision == 16 && param->validbits == 16)
		fmt |= HDAUDIO_FMT_BITS_16_16;
	else if (param->precision == 32 && param->validbits == 20)
		fmt |= HDAUDIO_FMT_BITS_20_32;
	else if (param->precision == 32 && param->validbits == 24)
		fmt |= HDAUDIO_FMT_BITS_24_32;
	else if (param->precision == 32 && param->validbits == 32)
		fmt |= HDAUDIO_FMT_BITS_32_32;
	else
		return 0;

	return fmt;
}

void
hdaudio_stream_reset(struct hdaudio_stream *st)
{
	struct hdaudio_softc *sc = st->st_host;
	int snum = st->st_shift;
	int retry;
	uint8_t ctl0;

	ctl0 = hda_read1(sc, HDAUDIO_SD_CTL0(snum));
	ctl0 |= HDAUDIO_CTL_SRST;
	hda_write1(sc, HDAUDIO_SD_CTL0(snum), ctl0);

	retry = HDAUDIO_RESET_TIMEOUT;
	do {
		ctl0 = hda_read1(sc, HDAUDIO_SD_CTL0(snum));
		if (ctl0 & HDAUDIO_CTL_SRST)
			break;
		hda_delay(10);
	} while (--retry > 0);

	ctl0 &= ~HDAUDIO_CTL_SRST;
	hda_write1(sc, HDAUDIO_SD_CTL0(snum), ctl0);

	retry = HDAUDIO_RESET_TIMEOUT;
	do {
		ctl0 = hda_read1(sc, HDAUDIO_SD_CTL0(snum));
		if (!(ctl0 & HDAUDIO_CTL_SRST))
			break;
		hda_delay(10);
	} while (--retry > 0);
	if (retry == 0) {
		hda_error(sc, "timeout leaving stream reset state\n");
		return;
	}
}

void
hdaudio_stream_start(struct hdaudio_stream *st, int blksize,
    bus_size_t dmasize, const audio_params_t *params)
{
	struct hdaudio_softc *sc = st->st_host;
	struct hdaudio_bdl_entry *bdl;
	uint64_t dmaaddr;
	uint16_t fmt;
	uint8_t ctl0, ctl2;
	int cnt, snum = st->st_shift;

	KASSERT(sc->sc_stream_mask & (1 << st->st_shift));
	KASSERT(st->st_data.dma_valid == true);
	KASSERT(st->st_bdl.dma_valid == true);

	hdaudio_stream_stop(st);
	hdaudio_stream_reset(st);

	/*
	 * Configure buffer descriptor list
	 */
	dmaaddr = DMA_DMAADDR(&st->st_data);
	bdl = DMA_KERNADDR(&st->st_bdl);
	for (cnt = 0; cnt < HDAUDIO_BDL_MAX; cnt++) {
		bdl[cnt].address_lo = (uint32_t)dmaaddr;
		bdl[cnt].address_hi = dmaaddr >> 32;
		bdl[cnt].length = blksize;
		bdl[cnt].flags = HDAUDIO_BDL_ENTRY_IOC;
		dmaaddr += blksize;
		if (dmaaddr >= DMA_DMAADDR(&st->st_data) + dmasize) {
			cnt++;
			break;
		}
	}

	/*
	 * LispBSD: geometry for hdaudio_stream_elapsed, and the DMA starts in
	 * block 0 now.
	 */
	{
		struct timespec ts;
		u_int framebytes = params->channels * (params->precision / 8);

		st->st_blksize = blksize;
		st->st_nblk = cnt;
		st->st_curblk = 0;
		st->st_blkns = (framebytes && params->sample_rate) ?
		    (uint64_t)blksize * 1000000000ULL /
		    ((uint64_t)framebytes * params->sample_rate) : 0;
		nanouptime(&ts);
		st->st_lastns = (uint64_t)ts.tv_sec * 1000000000ULL +
		    ts.tv_nsec;
	}

	/*
	 * Program buffer descriptor list
	 */
	dmaaddr = DMA_DMAADDR(&st->st_bdl);
	hda_write4(sc, HDAUDIO_SD_BDPL(snum), (uint32_t)dmaaddr);
	hda_write4(sc, HDAUDIO_SD_BDPU(snum), (uint32_t)(dmaaddr >> 32));
	hda_write2(sc, HDAUDIO_SD_LVI(snum), (cnt - 1) & 0xff);

	/*
	 * Program cyclic buffer length
	 */
	hda_write4(sc, HDAUDIO_SD_CBL(snum), dmasize);

	/*
	 * Program stream number (tag). Although controller hardware is
	 * capable of transmitting any stream number (0-15), by convention
	 * stream 0 is reserved as unused by software, so that converters
	 * whose stream numbers have been reset to 0 do not unintentionally
	 * decode data not intended for them.
	 */
	ctl2 = hda_read1(sc, HDAUDIO_SD_CTL2(snum));
	ctl2 &= ~0xf0;
	ctl2 |= hdaudio_stream_tag(st) << 4;
	hda_write1(sc, HDAUDIO_SD_CTL2(snum), ctl2);

	/*
	 * Program stream format
	 */
	fmt = hdaudio_stream_param(st, params) |
	    HDAUDIO_FMT_CHAN(params->channels);
	hda_write2(sc, HDAUDIO_SD_FMT(snum), fmt);

	/*
	 * Switch on interrupts for this stream
	 */
	hdaudio_intctl_update(sc, 1U << st->st_shift, 1U << st->st_shift);

	/*
	 * LispBSD: the FIFO size is known once the format is programmed.
	 * The completion interrupt comes when the DMA engine fetches a
	 * block's last byte; LPIB counts bytes sent on the link and trails
	 * the fetch by this much (measured on the Tiger Lake PCH: LPIB is
	 * 172-192 bytes short of the boundary at every BCIS, FIFOS 192).
	 */
	st->st_fifos = hda_read2(sc, HDAUDIO_SD_FIFOS(snum));

	/*
	 * Start running the stream
	 */
	ctl0 = hda_read1(sc, HDAUDIO_SD_CTL0(snum));
	ctl0 |= HDAUDIO_CTL_DEIE | HDAUDIO_CTL_FEIE | HDAUDIO_CTL_IOCE |
	    HDAUDIO_CTL_RUN;
	hda_write1(sc, HDAUDIO_SD_CTL0(snum), ctl0);
}

void
hdaudio_stream_stop(struct hdaudio_stream *st)
{
	struct hdaudio_softc *sc = st->st_host;
	uint8_t ctl0;
	int snum = st->st_shift;

	/*
	 * Stop running the stream
	 */
	ctl0 = hda_read1(sc, HDAUDIO_SD_CTL0(snum));
	ctl0 &= ~(HDAUDIO_CTL_DEIE | HDAUDIO_CTL_FEIE | HDAUDIO_CTL_IOCE |
	    HDAUDIO_CTL_RUN);
	hda_write1(sc, HDAUDIO_SD_CTL0(snum), ctl0);

	/*
	 * Switch off interrupts for this stream
	 */
	hdaudio_intctl_update(sc, 1U << st->st_shift, 0);
}

/*
 * LispBSD: how many blocks of this stream completed since the last call, for
 * a stream interrupt with status STS (SD_STS as read, before it was cleared).
 *
 * Only a buffer completion (BCIS) reports blocks; a FIFO or descriptor error
 * alone is counted and logged, never taken for a completed block.  The count
 * comes from the link position (LPIB), not from the number of interrupts: an
 * interrupt serviced late covers every block that finished meanwhile, so the
 * audio layer's ring stays in step with the DMA engine.  The position only
 * gives the count modulo the ring, so whole laps are taken from the time since
 * the last call.  LPIB trails the DMA fetch, which the completion refers
 * to, by the stream FIFO, so the fetch position is LPIB + FIFOS; a
 * completion seen just before even that crosses the boundary still counts as
 * one.  Called from the interrupt handler.
 */
u_int
hdaudio_stream_elapsed(struct hdaudio_stream *st, uint8_t sts)
{
	struct hdaudio_softc *sc = st->st_host;
	static const struct timeval lograte = { 10, 0 };
	struct timespec ts;
	uint64_t now, elapsed, lapns;
	u_int nblk = st->st_nblk, hwblk, npos, n;
	uint32_t lpib;

	if (sts & HDAUDIO_STS_FIFOE)
		HDAUDIO_STAT_INC(stream_fifoe);
	if (sts & HDAUDIO_STS_DESE)
		HDAUDIO_STAT_INC(stream_dese);
	if ((sts & (HDAUDIO_STS_FIFOE | HDAUDIO_STS_DESE)) &&
	    ratecheck(&sc->sc_stream_lastlog, &lograte))
		hda_error(sc, "stream %d:%s%s\n", st->st_num,
		    (sts & HDAUDIO_STS_FIFOE) ? " FIFO error" : "",
		    (sts & HDAUDIO_STS_DESE) ? " descriptor error" : "");
	if (!(sts & HDAUDIO_STS_BCIS)) {
		if (!(sts & (HDAUDIO_STS_FIFOE | HDAUDIO_STS_DESE)))
			HDAUDIO_STAT_INC(stream_spurious);
		return 0;
	}
	HDAUDIO_STAT_INC(stream_irqs);
	if (nblk == 0 || st->st_blksize == 0)
		return 1;

	lpib = hda_read4(sc, HDAUDIO_SD_LPIB(st->st_shift));
	hwblk = ((lpib + st->st_fifos) / st->st_blksize) % nblk;
	npos = (hwblk + nblk - st->st_curblk) % nblk;

	nanouptime(&ts);
	now = (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
	elapsed = now - st->st_lastns;
	n = npos;
	lapns = (uint64_t)nblk * st->st_blkns;
	if (lapns != 0 && elapsed > npos * st->st_blkns + lapns / 2) {
		u_int laps = (elapsed - npos * st->st_blkns + lapns / 2) /
		    lapns;

		HDAUDIO_STAT_ADD(stream_laps, laps);
		n += laps * nblk;
	}
	if (n == 0) {
		HDAUDIO_STAT_INC(stream_early);
		n = 1;
	}
	if (n > 1) {
		HDAUDIO_STAT_ADD(stream_late, n - 1);
		if (ratecheck(&sc->sc_stream_lastlog, &lograte))
			hda_error(sc, "stream %d: interrupt %ju us late, "
			    "%u blocks completed (LPIB %u)\n", st->st_num,
			    (uintmax_t)(elapsed / 1000), n, lpib);
	}
	/* Beyond two laps the old data is gone anyway; don't flood. */
	if (n > 2 * nblk)
		n = 2 * nblk;

	st->st_curblk = (st->st_curblk + n) % nblk;
	st->st_lastns = now;
	return n;
}

/*
 * /dev/hdaudioN interface
 */

static const char *
hdaudioioctl_fgrp_to_cstr(enum function_group_type type)
{
	switch (type) {
	case HDAUDIO_GROUP_TYPE_AFG:
		return "afg";
	case HDAUDIO_GROUP_TYPE_VSM_FG:
		return "vsmfg";
	default:
		return "unknown";
	}
}

static struct hdaudio_function_group *
hdaudioioctl_fgrp_lookup(struct hdaudio_softc *sc, int codecid, int nid)
{
	struct hdaudio_codec *co;
	struct hdaudio_function_group *fg = NULL;
	int i;

	if (codecid < 0 || codecid >= HDAUDIO_MAX_CODECS)
		return NULL;
	co = &sc->sc_codec[codecid];
	if (co->co_valid == false)
		return NULL;

	for (i = 0; i < co->co_nfg; i++)
		if (co->co_fg[i].fg_nid == nid) {
			fg = &co->co_fg[i];
			break;
		}

	return fg;
}

static int
hdaudioioctl_fgrp_info(struct hdaudio_softc *sc, prop_dictionary_t request,
    prop_dictionary_t response)
{
	struct hdaudio_codec *co;
	struct hdaudio_function_group *fg;
	prop_array_t array;
	prop_dictionary_t dict;
	int codecid, fgid;

	array = prop_array_create();
	if (array == NULL)
		return ENOMEM;

	for (codecid = 0; codecid < HDAUDIO_MAX_CODECS; codecid++) {
		co = &sc->sc_codec[codecid];
		if (co->co_valid == false)
			continue;
		for (fgid = 0; fgid < co->co_nfg; fgid++) {
			fg = &co->co_fg[fgid];
			dict = prop_dictionary_create();
			if (dict == NULL)
				return ENOMEM;
			prop_dictionary_set_string_nocopy(dict,
			    "type", hdaudioioctl_fgrp_to_cstr(fg->fg_type));
			prop_dictionary_set_int16(dict, "nid", fg->fg_nid);
			prop_dictionary_set_int16(dict, "codecid", codecid);
			prop_dictionary_set_uint16(dict, "vendor-id",
			    fg->fg_vendor);
			prop_dictionary_set_uint16(dict, "product-id",
			    fg->fg_product);
			prop_dictionary_set_uint32(dict, "subsystem-id",
			    sc->sc_subsystem);
			if (fg->fg_device)
				prop_dictionary_set_string(dict, "device",
				    device_xname(fg->fg_device));
			else
				prop_dictionary_set_string_nocopy(dict,
				    "device", "<none>");
			prop_array_add(array, dict);
		}
	}

	prop_dictionary_set(response, "function-group-info", array);
	return 0;
}

/* LISPBSD: send one raw verb to a codec and return the response (diagnostics). */
static int
hdaudioioctl_fgrp_command(struct hdaudio_softc *sc,
    prop_dictionary_t request, prop_dictionary_t response)
{
	struct hdaudio_function_group *fg;
	uint32_t verb, param, result;
	int16_t codecid, fgnid, nid;

	if (!prop_dictionary_get_int16(request, "codecid", &codecid) ||
	    !prop_dictionary_get_int16(request, "nid", &nid) ||
	    !prop_dictionary_get_uint32(request, "verb", &verb) ||
	    !prop_dictionary_get_uint32(request, "param", &param))
		return EINVAL;
	if (!prop_dictionary_get_int16(request, "fgnid", &fgnid))
		fgnid = 1;

	fg = hdaudioioctl_fgrp_lookup(sc, codecid, fgnid);
	if (fg == NULL)
		return ENODEV;

	result = hdaudio_command(fg->fg_codec, nid, verb, param);
	prop_dictionary_set_uint32(response, "result", result);
	return 0;
}

static int
hdaudioioctl_fgrp_getconfig(struct hdaudio_softc *sc,
    prop_dictionary_t request, prop_dictionary_t response)
{
	struct hdaudio_function_group *fg;
	prop_dictionary_t dict;
	prop_array_t array;
	uint32_t nodecnt, wcap, config;
	int16_t codecid, nid, i;
	int startnode, endnode;

	if (!prop_dictionary_get_int16(request, "codecid", &codecid) ||
	    !prop_dictionary_get_int16(request, "nid", &nid))
		return EINVAL;

	fg = hdaudioioctl_fgrp_lookup(sc, codecid, nid);
	if (fg == NULL)
		return ENODEV;

	array = prop_array_create();
	if (array == NULL)
		return ENOMEM;

	nodecnt = hdaudio_command(fg->fg_codec, fg->fg_nid,
	    CORB_GET_PARAMETER, COP_SUBORDINATE_NODE_COUNT);
	startnode = COP_NODECNT_STARTNODE(nodecnt);
	endnode = startnode + COP_NODECNT_NUMNODES(nodecnt);

	for (i = startnode; i < endnode; i++) {
		wcap = hdaudio_command(fg->fg_codec, i,
		    CORB_GET_PARAMETER, COP_AUDIO_WIDGET_CAPABILITIES);
		if (COP_AWCAP_TYPE(wcap) != COP_AWCAP_TYPE_PIN_COMPLEX)
			continue;
		config = hdaudio_command(fg->fg_codec, i,
		    CORB_GET_CONFIGURATION_DEFAULT, 0);
		dict = prop_dictionary_create();
		if (dict == NULL)
			return ENOMEM;
		prop_dictionary_set_int16(dict, "nid", i);
		prop_dictionary_set_uint32(dict, "config", config);
		prop_array_add(array, dict);
	}

	prop_dictionary_set(response, "pin-config", array);

	return 0;
}

static int
hdaudioioctl_fgrp_setconfig(struct hdaudio_softc *sc,
    prop_dictionary_t request, prop_dictionary_t response)
{
	struct hdaudio_function_group *fg;
	prop_array_t config;
	int16_t codecid, nid;
	int err;

	if (!prop_dictionary_get_int16(request, "codecid", &codecid) ||
	    !prop_dictionary_get_int16(request, "nid", &nid))
		return EINVAL;

	fg = hdaudioioctl_fgrp_lookup(sc, codecid, nid);
	if (fg == NULL)
		return ENODEV;

	if (fg->fg_device) {
		err = config_detach(fg->fg_device, 0);
		if (err)
			return err;
		fg->fg_device = NULL;
	}

	/* "pin-config" may be NULL, this means "use BIOS configuration" */
	config = prop_dictionary_get(request, "pin-config");
	if (config && prop_object_type(config) != PROP_TYPE_ARRAY) {
		prop_object_release(config);
		return EINVAL;
	}
	hdaudio_attach_fg(fg, config);
	if (config)
		prop_object_release(config);

	return 0;
}

static int
hdaudio_dispatch_fgrp_ioctl(struct hdaudio_softc *sc, u_long cmd,
    prop_dictionary_t request, prop_dictionary_t response)
{
	struct hdaudio_function_group *fg;
	int (*infocb)(void *, prop_dictionary_t, prop_dictionary_t);
	prop_dictionary_t fgrp_dict;
	uint64_t info_fn;
	int16_t codecid, nid;
	void *fgrp_sc;
	bool rv;
	int err;

	if (!prop_dictionary_get_int16(request, "codecid", &codecid) ||
	    !prop_dictionary_get_int16(request, "nid", &nid))
		return EINVAL;

	fg = hdaudioioctl_fgrp_lookup(sc, codecid, nid);
	if (fg == NULL)
		return ENODEV;
	if (fg->fg_device == NULL)
		return ENXIO;
	fgrp_sc = device_private(fg->fg_device);
	fgrp_dict = device_properties(fg->fg_device);

	switch (fg->fg_type) {
	case HDAUDIO_GROUP_TYPE_AFG:
		switch (cmd) {
		case HDAUDIO_FGRP_CODEC_INFO:
			rv = prop_dictionary_get_uint64(fgrp_dict,
			    "codecinfo-callback", &info_fn);
			if (!rv)
				return ENXIO;
			infocb = (void *)(uintptr_t)info_fn;
			err = infocb(fgrp_sc, request, response);
			break;
		case HDAUDIO_FGRP_WIDGET_INFO:
			rv = prop_dictionary_get_uint64(fgrp_dict,
			    "widgetinfo-callback", &info_fn);
			if (!rv)
				return ENXIO;
			infocb = (void *)(uintptr_t)info_fn;
			err = infocb(fgrp_sc, request, response);
			break;
		default:
			err = EINVAL;
			break;
		}
		break;

	default:
		err = EINVAL;
		break;
	}
	return err;
}

int
hdaudioopen(dev_t dev, int flag, int mode, struct lwp *l)
{
	device_t self;

	self = device_lookup(&hdaudio_cd, HDAUDIOUNIT(dev));
	if (self == NULL)
		return ENXIO;

	return 0;
}

int
hdaudioclose(dev_t dev, int flag, int mode, struct lwp *l)
{
	return 0;
}

int
hdaudioioctl(dev_t dev, u_long cmd, void *addr, int flag, struct lwp *l)
{
	struct hdaudio_softc *sc;
	struct plistref *pref = addr;
	prop_dictionary_t request, response;
	int err;

	sc = device_lookup_private(&hdaudio_cd, HDAUDIOUNIT(dev));
	if (sc == NULL)
		return ENXIO;

	response = prop_dictionary_create();
	if (response == NULL)
		return ENOMEM;

	err = prop_dictionary_copyin_ioctl(pref, cmd, &request);
	if (err) {
		prop_object_release(response);
		return err;
	}

	/*
	 * LispBSD: every request below may talk to the codecs; keep the
	 * controller awake (or wake it) for the duration.
	 */
	if ((err = hdaudio_rt_use(sc)) != 0) {
		prop_object_release(response);
		prop_object_release(request);
		return err;
	}

	switch (cmd) {
	case HDAUDIO_FGRP_INFO:
		err = hdaudioioctl_fgrp_info(sc, request, response);
		break;
	case HDAUDIO_FGRP_GETCONFIG:
		err = hdaudioioctl_fgrp_getconfig(sc, request, response);
		break;
	case HDAUDIO_FGRP_COMMAND:
		err = hdaudioioctl_fgrp_command(sc, request, response);
		break;
	case HDAUDIO_FGRP_SETCONFIG:
		err = hdaudioioctl_fgrp_setconfig(sc, request, response);
		break;
	case HDAUDIO_FGRP_CODEC_INFO:
	case HDAUDIO_FGRP_WIDGET_INFO:
		err = hdaudio_dispatch_fgrp_ioctl(sc, cmd, request, response);
		break;
	default:
		err = EINVAL;
		break;
	}
	hdaudio_rt_release(sc);

	if (!err)
		err = prop_dictionary_copyout_ioctl(pref, cmd, response);

	if (response)
		prop_object_release(response);
	prop_object_release(request);
	return err;
}

MODULE(MODULE_CLASS_DRIVER, hdaudio, "audio");
#ifdef _MODULE
static const struct cfiattrdata hdaudiobuscf_iattrdata = {
        "hdaudiobus", 1, {
                { "nid", "-1", -1 },
        }
};
static const struct cfiattrdata * const hdaudio_attrs[] = {
	&hdaudiobuscf_iattrdata, NULL
};
CFDRIVER_DECL(hdaudio, DV_AUDIODEV, hdaudio_attrs);
#endif

static int
hdaudio_modcmd(modcmd_t cmd, void *opaque)
{
	int error = 0;
#ifdef _MODULE
	int bmaj = -1, cmaj = -1;
#endif

	switch (cmd) {
	case MODULE_CMD_INIT:
#ifdef _MODULE
		error = devsw_attach("hdaudio", NULL, &bmaj,
		    &hdaudio_cdevsw, &cmaj);
		if (error)
			break;
		error = config_cfdriver_attach(&hdaudio_cd);
		if (error)
			devsw_detach(NULL, &hdaudio_cdevsw);
#endif
		break;
	case MODULE_CMD_FINI:
#ifdef _MODULE
		error = config_cfdriver_detach(&hdaudio_cd);
		if (error)
			break;
		devsw_detach(NULL, &hdaudio_cdevsw);
#endif
		break;
	default:
		error = ENOTTY;
		break;
	}
	return error;
}

DEV_VERBOSE_DEFINE(hdaudio);
