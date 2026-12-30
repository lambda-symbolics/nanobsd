/* $NetBSD: hdaudio_pci.c,v 1.13 2022/09/13 11:47:54 msaitoh Exp $ */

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

/*
 * Intel High Definition Audio (Revision 1.0a) device driver.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: hdaudio_pci.c,v 1.13 2022/09/13 11:47:54 msaitoh Exp $");

#include <sys/types.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/conf.h>
#include <sys/bus.h>
#include <sys/intr.h>
#include <sys/module.h>
#include <sys/proc.h>

#include <dev/pci/pcidevs.h>
#include <dev/pci/pcivar.h>

#include <dev/hdaudio/hdaudioreg.h>
#include <dev/hdaudio/hdaudiovar.h>
#include <dev/pci/hdaudio_pci.h>

struct hdaudio_pci_softc {
	struct hdaudio_softc	sc_hdaudio;	/* must be first */
	pcitag_t		sc_tag;
	pci_chipset_tag_t	sc_pc;
	void			*sc_ih;
	pcireg_t		sc_id;
	pci_intr_handle_t	*sc_pihp;
	struct pci_conf_state	sc_pciconf;	/* LispBSD: across runtime D3hot */
};

#define	HDAUDIO_PCI_IS_INTEL(sc)	\
	(PCI_VENDOR(sc->sc_id) == PCI_VENDOR_INTEL)
#define	HDAUDIO_PCI_IS_NVIDIA(sc)	\
	(PCI_VENDOR(sc->sc_id) == PCI_VENDOR_NVIDIA)

static int	hdaudio_pci_match(device_t, cfdata_t, void *);
static void	hdaudio_pci_attach(device_t, device_t, void *);
static int	hdaudio_pci_detach(device_t, int);
static int	hdaudio_pci_rescan(device_t, const char *, const int *);
static void	hdaudio_pci_childdet(device_t, device_t);

static int	hdaudio_pci_intr(void *);
static void	hdaudio_pci_init(struct hdaudio_pci_softc *);
static void	hdaudio_pci_enable_clock_gating(struct hdaudio_pci_softc *);

/* power management */
static bool	hdaudio_pci_suspend(device_t, const pmf_qual_t *);
static bool	hdaudio_pci_resume(device_t, const pmf_qual_t *);
static bool	hdaudio_pci_rt_suspend(struct hdaudio_softc *);
static bool	hdaudio_pci_rt_resume(struct hdaudio_softc *);
static bool	hdaudio_pci_resume_cycle(struct hdaudio_pci_softc *);

CFATTACH_DECL2_NEW(
    hdaudio_pci,
    sizeof(struct hdaudio_pci_softc),
    hdaudio_pci_match,
    hdaudio_pci_attach,
    hdaudio_pci_detach,
    NULL,
    hdaudio_pci_rescan,
    hdaudio_pci_childdet
);

/* Some devices' sublcass is not PCI_SUBCLASS_MULTIMEDIA_HDAUDIO. */
static const struct device_compatible_entry compat_data[] = {
	{ .id = PCI_ID_CODE(PCI_VENDOR_INTEL, PCI_PRODUCT_INTEL_2HS_U_HDA) },
	{ .id = PCI_ID_CODE(PCI_VENDOR_INTEL, PCI_PRODUCT_INTEL_3HS_U_HDA) },
	{ .id = PCI_ID_CODE(PCI_VENDOR_INTEL, PCI_PRODUCT_INTEL_4HS_H_CAVS) },
	{ .id = PCI_ID_CODE(PCI_VENDOR_INTEL, PCI_PRODUCT_INTEL_5HS_LP_HDA) },
	{ .id = PCI_ID_CODE(PCI_VENDOR_INTEL, PCI_PRODUCT_INTEL_6HS_LP_HDA) },
	{ .id = PCI_ID_CODE(PCI_VENDOR_INTEL, PCI_PRODUCT_INTEL_JSL_CAVS) },

	PCI_COMPAT_EOL
};

/*
 * NetBSD autoconfiguration
 */

static int
hdaudio_pci_match(device_t parent, cfdata_t match, void *opaque)
{
	struct pci_attach_args *pa = opaque;

	if ((PCI_CLASS(pa->pa_class) == PCI_CLASS_MULTIMEDIA) &&
	    (PCI_SUBCLASS(pa->pa_class) == PCI_SUBCLASS_MULTIMEDIA_HDAUDIO))
		return 10;
	if (pci_compatible_match(pa, compat_data) != 0)
		return 10;

	return 0;
}

static void
hdaudio_pci_attach(device_t parent, device_t self, void *opaque)
{
	struct hdaudio_pci_softc *sc = device_private(self);
	struct pci_attach_args *pa = opaque;
	const char *intrstr;
	pcireg_t csr, maptype;
	int err, reg;
	char intrbuf[PCI_INTRSTR_LEN];

	aprint_naive("\n");
	aprint_normal(": HD Audio Controller\n");

	sc->sc_pc = pa->pa_pc;
	sc->sc_tag = pa->pa_tag;
	sc->sc_id = pa->pa_id;

	sc->sc_hdaudio.sc_subsystem = pci_conf_read(sc->sc_pc, sc->sc_tag,
	    PCI_SUBSYS_ID_REG);

	/* Enable busmastering and MMIO access */
	csr = pci_conf_read(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG);
	csr |= PCI_COMMAND_MASTER_ENABLE | PCI_COMMAND_BACKTOBACK_ENABLE;
	pci_conf_write(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG, csr);

	/* Map MMIO registers */
	reg = PCI_BAR0;
	maptype = pci_mapreg_type(sc->sc_pc, sc->sc_tag, reg);
	err = pci_mapreg_map(pa, reg, maptype, 0,
			     &sc->sc_hdaudio.sc_memt,
			     &sc->sc_hdaudio.sc_memh,
			     &sc->sc_hdaudio.sc_membase,
			     &sc->sc_hdaudio.sc_memsize);
	if (err) {
		aprint_error_dev(self, "couldn't map mmio space\n");
		return;
	}
	sc->sc_hdaudio.sc_memvalid = true;
	if (pci_dma64_available(pa))
		sc->sc_hdaudio.sc_dmat = pa->pa_dmat64;
	else
		sc->sc_hdaudio.sc_dmat = pa->pa_dmat;

	/* Map interrupt and establish handler */
	if (pci_intr_alloc(pa, &sc->sc_pihp, NULL, 0)) {
		aprint_error_dev(self, "couldn't map interrupt\n");
		return;
	}
	intrstr = pci_intr_string(pa->pa_pc, sc->sc_pihp[0], intrbuf,
	    sizeof(intrbuf));
	sc->sc_ih = pci_intr_establish_xname(pa->pa_pc, sc->sc_pihp[0],
	    IPL_AUDIO, hdaudio_pci_intr, sc, device_xname(self));
	if (sc->sc_ih == NULL) {
		aprint_error_dev(self, "couldn't establish interrupt");
		if (intrstr)
			aprint_error(" at %s", intrstr);
		aprint_error("\n");
		return;
	}
	aprint_normal_dev(self, "interrupting at %s\n", intrstr);

	hdaudio_pci_init(sc);

	/* Attach bus-independent HD audio layer */
	sc->sc_hdaudio.sc_rt_suspend = hdaudio_pci_rt_suspend;
	sc->sc_hdaudio.sc_rt_resume = hdaudio_pci_rt_resume;
	if (hdaudio_attach(self, &sc->sc_hdaudio)) {
		pci_intr_disestablish(sc->sc_pc, sc->sc_ih);
		pci_intr_release(sc->sc_pc, sc->sc_pihp, 1);
		sc->sc_ih = NULL;
		bus_space_unmap(sc->sc_hdaudio.sc_memt,
				sc->sc_hdaudio.sc_memh,
				sc->sc_hdaudio.sc_memsize);
		sc->sc_hdaudio.sc_memvalid = false;
		csr = pci_conf_read(sc->sc_pc, sc->sc_tag,
		    PCI_COMMAND_STATUS_REG);
		csr &= ~(PCI_COMMAND_MASTER_ENABLE |
			 PCI_COMMAND_BACKTOBACK_ENABLE);
		pci_conf_write(sc->sc_pc, sc->sc_tag,
		    PCI_COMMAND_STATUS_REG, csr);

		if (!pmf_device_register(self, NULL, NULL)) {
			aprint_error_dev(self,
			    "couldn't establish power handler\n");
		}
	} else {
		if (!pmf_device_register(self, hdaudio_pci_suspend,
		    hdaudio_pci_resume))
			aprint_error_dev(self,
			    "couldn't establish power handler\n");
	}
}

static int
hdaudio_pci_rescan(device_t self, const char *ifattr, const int *locs)
{
	struct hdaudio_pci_softc *sc = device_private(self);

	return hdaudio_rescan(&sc->sc_hdaudio, ifattr, locs);
}

void
hdaudio_pci_childdet(device_t self, device_t child)
{
	struct hdaudio_pci_softc *sc = device_private(self);

	hdaudio_childdet(&sc->sc_hdaudio, child);
}

static int
hdaudio_pci_detach(device_t self, int flags)
{
	struct hdaudio_pci_softc *sc = device_private(self);
	pcireg_t csr;

	hdaudio_detach(&sc->sc_hdaudio, flags);

	if (sc->sc_ih != NULL) {
		pci_intr_disestablish(sc->sc_pc, sc->sc_ih);
		pci_intr_release(sc->sc_pc, sc->sc_pihp, 1);
		sc->sc_ih = NULL;
	}
	if (sc->sc_hdaudio.sc_memvalid == true) {
		bus_space_unmap(sc->sc_hdaudio.sc_memt,
				sc->sc_hdaudio.sc_memh,
				sc->sc_hdaudio.sc_memsize);
		sc->sc_hdaudio.sc_memvalid = false;
	}

	/* Disable busmastering and MMIO access */
	csr = pci_conf_read(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG);
	csr &= ~(PCI_COMMAND_MASTER_ENABLE | PCI_COMMAND_BACKTOBACK_ENABLE);
	pci_conf_write(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG, csr);

	pmf_device_deregister(self);

	return 0;
}

static int
hdaudio_pci_intr(void *opaque)
{
	struct hdaudio_pci_softc *sc = opaque;

	return hdaudio_intr(&sc->sc_hdaudio);
}

static void
hdaudio_pci_init(struct hdaudio_pci_softc *sc)
{
	pcireg_t val;

	if (HDAUDIO_PCI_IS_INTEL(sc)) {
		/*
		 * ICH: Set traffic class for input/output/buf descriptors
		 * to TC0. For PCH without a TCSEL register, PGCTL is in
		 * the same location and clearing these bits is harmless.
		 */
		val = pci_conf_read(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_INTEL_REG_ICH_TCSEL);
		val &= ~HDAUDIO_INTEL_ICH_TCSEL_MASK;
		val |= HDAUDIO_INTEL_ICH_TCSEL_TC0;
		pci_conf_write(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_INTEL_REG_ICH_TCSEL, val);

		/*
		 * PCH: Disable dynamic clock gating logic. Implementations
		 * without a CGCTL register do not appear to have anything
		 * else in its place.
		 */
		val = pci_conf_read(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_INTEL_REG_PCH_CGCTL);
		val &= ~HDAUDIO_INTEL_PCH_CGCTL_MISCBDCGE;
		pci_conf_write(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_INTEL_REG_PCH_CGCTL, val);

		/* ICH/PCH: Enable snooping. */
		val = pci_conf_read(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_INTEL_REG_PCH_DEVC);
		val &= ~HDAUDIO_INTEL_PCH_DEVC_NSNPEN;
		pci_conf_write(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_INTEL_REG_PCH_DEVC, val);
	}

	if (HDAUDIO_PCI_IS_NVIDIA(sc)) {
		/* Enable snooping. */
		val = pci_conf_read(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_NV_REG_SNOOP);
		val &= ~HDAUDIO_NV_SNOOP_MASK;
		val |= HDAUDIO_NV_SNOOP_ENABLE;
		pci_conf_write(sc->sc_pc, sc->sc_tag,
		    HDAUDIO_NV_REG_SNOOP, val);
	}
}

/*
 * Tiger Lake needs MISCBDCGE cleared during controller initialization, not
 * throughout its lifetime.  Leaving it clear prevents platform SLP_S0 even
 * after the HDA function has entered D3.
 */
static void
hdaudio_pci_enable_clock_gating(struct hdaudio_pci_softc *sc)
{
	pcireg_t val;

	if (!HDAUDIO_PCI_IS_INTEL(sc) ||
	    PCI_PRODUCT(sc->sc_id) != PCI_PRODUCT_INTEL_5HS_LP_HDA)
		return;

	val = pci_conf_read(sc->sc_pc, sc->sc_tag,
	    HDAUDIO_INTEL_REG_PCH_CGCTL);
	val |= HDAUDIO_INTEL_PCH_CGCTL_MISCBDCGE;
	pci_conf_write(sc->sc_pc, sc->sc_tag,
	    HDAUDIO_INTEL_REG_PCH_CGCTL, val);
}

static bool
hdaudio_pci_suspend(device_t self, const pmf_qual_t *qual)
{
	struct hdaudio_pci_softc *sc = device_private(self);

	/* LispBSD: already down for idleness; the bus will set D3 again. */
	if (sc->sc_hdaudio.sc_rt_suspended)
		return true;
	/* Children are quiescent; allow clock removal before PCI enters D3. */
	if (hdaudio_link_reset)
		(void)hdaudio_link_down(&sc->sc_hdaudio);
	hdaudio_pci_enable_clock_gating(sc);
	return true;
}

static bool
hdaudio_pci_resume(device_t self, const pmf_qual_t *qual)
{
	struct hdaudio_pci_softc *sc = device_private(self);
	bool ok;

	hdaudio_pci_init(sc);
	ok = hdaudio_resume(&sc->sc_hdaudio);
	if (ok)
		ok = hdaudio_pci_resume_cycle(sc);
	hdaudio_rt_pmf_resumed(&sc->sc_hdaudio);
	return ok;
}

/*
 * LISPBSD: after an s2idle resume the ALC287 sometimes buzzed on every
 * output, at any volume, until a cold boot.  Codec registers and the PCM
 * data were the same as after a clean boot, and one runtime power cycle
 * (codecs in D3, controller D3hot, then back) cured it every time.  The
 * system path is that same sequence with platform S0ix in the middle, so
 * repeat the controller half here without it: the function groups are
 * still in D3 from hdafg_suspend and are programmed by hdafg_resume next,
 * before audio(4) restarts any stream.
 */
static bool
hdaudio_pci_resume_cycle(struct hdaudio_pci_softc *sc)
{
	struct hdaudio_softc *hsc = &sc->sc_hdaudio;
	bool ok;

	callout_halt(&hsc->sc_rt_callout, NULL);
	mutex_enter(&hsc->sc_rt_lock);
	hsc->sc_rt_lastbusy = getticks();	/* a queued worker waits */
	if (hdaudio_pci_rt_suspend(hsc))
		kpause("hdacyc", false, MAX(1, mstohz(50)), &hsc->sc_rt_lock);
	ok = hdaudio_pci_rt_resume(hsc);
	mutex_exit(&hsc->sc_rt_lock);
	aprint_normal_dev(hsc->sc_dev, "resume: controller power cycled (%s)\n",
	    ok ? "ok" : "failed");
	return ok;
}

/*
 * LispBSD runtime power management for the controller: what the pmf
 * suspend/resume pair and the PCI bus do, without marking the device
 * inactive (the audio layer keeps serving it).
 */
static bool
hdaudio_pci_rt_suspend(struct hdaudio_softc *hsc)
{
	struct hdaudio_pci_softc *sc = (struct hdaudio_pci_softc *)hsc;

	if (hdaudio_link_reset)
		(void)hdaudio_link_down(hsc);
	hdaudio_pci_enable_clock_gating(sc);
	pci_conf_capture(sc->sc_pc, sc->sc_tag, &sc->sc_pciconf);
	return pci_set_powerstate(sc->sc_pc, sc->sc_tag,
	    PCI_PMCSR_STATE_D3) == 0;
}

static bool
hdaudio_pci_rt_resume(struct hdaudio_softc *hsc)
{
	struct hdaudio_pci_softc *sc = (struct hdaudio_pci_softc *)hsc;

	(void)pci_set_powerstate(sc->sc_pc, sc->sc_tag, PCI_PMCSR_STATE_D0);
	pci_conf_restore(sc->sc_pc, sc->sc_tag, &sc->sc_pciconf);
	hdaudio_pci_init(sc);
	return hdaudio_resume(hsc);
}

MODULE(MODULE_CLASS_DRIVER, hdaudio_pci, "pci,hdaudio,audio");

#ifdef _MODULE
/*
 * XXX Don't allow ioconf.c to redefine the "struct cfdriver hdaudio_cd"
 * XXX it will be defined in the common hdaudio module
 */

#undef CFDRIVER_DECL
#define CFDRIVER_DECL(name, class, attr) /* nothing */
#include "ioconf.c"
#endif

static int
hdaudio_pci_modcmd(modcmd_t cmd, void *opaque)
{
#ifdef _MODULE
	/*
	 * We ignore the cfdriver_vec[] that ioconf provides, since
	 * the cfdrivers are attached already.
	 */
	static struct cfdriver * const no_cfdriver_vec[] = { NULL };
#endif
	int error = 0;

	switch (cmd) {
	case MODULE_CMD_INIT:
#ifdef _MODULE
		error = config_init_component(no_cfdriver_vec,
		    cfattach_ioconf_hdaudio_pci, cfdata_ioconf_hdaudio_pci);
#endif
		return error;
	case MODULE_CMD_FINI:
#ifdef _MODULE
		error = config_fini_component(no_cfdriver_vec,
		    cfattach_ioconf_hdaudio_pci, cfdata_ioconf_hdaudio_pci);
#endif
		return error;
	default:
		return ENOTTY;
	}
}
