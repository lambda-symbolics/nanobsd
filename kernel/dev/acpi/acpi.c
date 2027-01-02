/*	$NetBSD: acpi.c,v 1.303.2.1 2026/06/27 10:46:19 martin Exp $	*/

/*-
 * Copyright (c) 2003, 2007 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Charles M. Hannum of By Noon Software, Inc.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Copyright (c) 2003 Wasabi Systems, Inc.
 * All rights reserved.
 *
 * Written by Frank van der Linden for Wasabi Systems, Inc.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. All advertising materials mentioning features or use of this software
 *    must display the following acknowledgement:
 *      This product includes software developed for the NetBSD Project by
 *      Wasabi Systems, Inc.
 * 4. The name of Wasabi Systems, Inc. may not be used to endorse
 *    or promote products derived from this software without specific prior
 *    written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY WASABI SYSTEMS, INC. ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL WASABI SYSTEMS, INC
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Copyright 2001, 2003 Wasabi Systems, Inc.
 * All rights reserved.
 *
 * Written by Jason R. Thorpe for Wasabi Systems, Inc.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. All advertising materials mentioning features or use of this software
 *    must display the following acknowledgement:
 *	This product includes software developed for the NetBSD Project by
 *	Wasabi Systems, Inc.
 * 4. The name of Wasabi Systems, Inc. may not be used to endorse
 *    or promote products derived from this software without specific prior
 *    written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY WASABI SYSTEMS, INC. ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL WASABI SYSTEMS, INC
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD: acpi.c,v 1.303.2.1 2026/06/27 10:46:19 martin Exp $");

#include "pci.h"
#include "opt_acpi.h"
#include "opt_pcifixup.h"

#include <sys/param.h>
#include <sys/atomic.h>
#include <sys/device.h>
#include <sys/kernel.h>
#include <sys/kmem.h>
#include <sys/malloc.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/kthread.h>
#include <sys/proc.h>
#include <sys/reboot.h>
#include <sys/lwp.h>
#include <sys/cpu.h>
#include <sys/condvar.h>
#include <sys/rndsource.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/timetc.h>
#include <sys/vfs_s2idle.h>

#include <dev/acpi/acpireg.h>
#include <dev/acpi/acpivar.h>
#include <dev/acpi/acpi_mcfg.h>
#include <dev/acpi/acpi_osd.h>
#include <dev/acpi/acpi_pci.h>
#include <dev/acpi/acpi_power.h>
#include <dev/acpi/acpi_timer.h>
#include <dev/acpi/acpi_wakedev.h>
#include <dev/pci/pcidevs.h>

#include <machine/acpi_machdep.h>

#include "ioconf.h"

#include "wsdisplay.h"
#if NWSDISPLAY > 0
#include <dev/wscons/wsdisplayvar.h>
#endif

#ifdef ACPI_FORCE_S3
/*
 * LISPBSD: minimal SSDT injected at boot to re-enable S3 (suspend-to-RAM)
 * on Modern Standby / Low Power S0 firmware that gates the \_S3 package
 * behind "If (S0ID == 0)".  Body: Name (\_S3, Package (0x04){0x05,0x05,0,0})
 * using the firmware's own SLP_TYP value.  Compiled with iasl 20241212.
 */
static uint8_t acpi_force_s3_ssdt[] = {
	0x53,0x53,0x44,0x54,0x33,0x00,0x00,0x00,0x02,0x56,0x4c,0x49,0x53,0x50,0x42,0x44,
	0x53,0x33,0x46,0x4f,0x52,0x43,0x45,0x00,0x01,0x00,0x00,0x00,0x49,0x4e,0x54,0x4c,
	0x12,0x12,0x24,0x20,0x08,0x5c,0x5f,0x53,0x33,0x5f,0x12,0x08,0x04,0x0a,0x05,0x0a,
	0x05,0x00,0x00
};
#endif

#define _COMPONENT	ACPI_BUS_COMPONENT
ACPI_MODULE_NAME	("acpi")

/*
 * The acpi_active variable is set when the ACPI subsystem is active.
 * Machine-dependent code may wish to skip other steps (such as attaching
 * subsystems that ACPI supercedes) when ACPI is active.
 */
int		acpi_active = 0;
int		acpi_suspended = 0;
int		acpi_force_load = 0;
int		acpi_verbose_loaded = 0;

struct acpi_softc	*acpi_softc = NULL;
static uint64_t		 acpi_root_pointer;
static struct acpi_devnode *acpi_tgl_root;
extern kmutex_t		 acpi_interrupt_list_mtx;
static ACPI_HANDLE	 acpi_scopes[4];
ACPI_TABLE_HEADER	*madt_header;
ACPI_TABLE_HEADER	*gtdt_header;

/*
 * This structure provides a context for the ACPI
 * namespace walk performed in acpi_build_tree().
 */
struct acpi_walkcontext {
	struct acpi_softc	*aw_sc;
	struct acpi_devnode	*aw_parent;
};

/*
 * Ignored HIDs.
 */
static const char * const acpi_ignored_ids[] = {
#if defined(i386) || defined(x86_64)
	"ACPI0007",	/* ACPI CPUs do not attach to acpi(4) */
	"PNP0000",	/* AT interrupt controller is handled internally */
	"PNP0001",	/* EISA interrupt controller is handled internally */
	"PNP0200",	/* AT DMA controller is handled internally */
	"PNP0A??",	/* PCI Busses are handled internally */
	"PNP0B00",	/* AT RTC is handled internally */
	"PNP0C02",	/* PnP motherboard resources */
	"PNP0C0F",	/* ACPI PCI link devices are handled internally */
#endif
#if defined(x86_64)
	"PNP0C04",	/* FPU is handled internally */
#endif
#if defined(__aarch64__)
	"ACPI0004",	/* ACPI module devices are handled internally */
	"PNP0C0F",	/* ACPI PCI link devices are handled internally */
#endif
	NULL
};

/*
 * Devices that should be attached early.
 */
static const char * const acpi_early_ids[] = {
	"PNP0C09",	/* acpiec(4) */
	NULL
};

static int		acpi_match(device_t, cfdata_t, void *);
static int		acpi_submatch(device_t, cfdata_t, const int *, void *);
static void		acpi_attach(device_t, device_t, void *);
static int		acpi_detach(device_t, int);
static void		acpi_childdet(device_t, device_t);
static bool		acpi_suspend(device_t, const pmf_qual_t *);
static bool		acpi_resume(device_t, const pmf_qual_t *);

static void		acpi_build_tree(struct acpi_softc *);
static void		acpi_find_deps(struct acpi_softc *);
static void		acpi_config_tree(struct acpi_softc *);
static void		acpi_config_dma(struct acpi_softc *);
static ACPI_STATUS	acpi_make_devnode(ACPI_HANDLE, uint32_t,
					  void *, void **);
static ACPI_STATUS	acpi_make_devnode_post(ACPI_HANDLE, uint32_t,
					       void *, void **);
static void		acpi_make_name(struct acpi_devnode *, uint32_t);

static int		acpi_rescan(device_t, const char *, const int *);
static void		acpi_rescan_early(struct acpi_softc *);
static void		acpi_rescan_nodes(struct acpi_softc *);
static void		acpi_rescan_capabilities(device_t);
static int		acpi_print(void *aux, const char *);

static void		acpi_notify_handler(ACPI_HANDLE, uint32_t, void *);

static void		acpi_register_fixed_button(struct acpi_softc *, int);
static void		acpi_deregister_fixed_button(struct acpi_softc *, int);
static uint32_t		acpi_fixed_button_handler(void *);
static void		acpi_fixed_button_pressed(void *);

static void		acpi_sleep_init(struct acpi_softc *);

static int		sysctl_hw_acpi_fixedstats(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_sleepstate(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_sleepstates(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_freeze(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_s0freeze(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_wake(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_lps0(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_slp_s0(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_pmcreqs(SYSCTLFN_PROTO);
/* One worker waits for either a request or a wake under acpi_freeze_mtx. */
static bool		acpi_freeze_wake;
static kmutex_t		acpi_freeze_mtx;
static kcondvar_t	acpi_freeze_cv;
static int		acpi_freeze_req;
static volatile int	acpi_freeze_busy;
static int		acpi_freeze_timeout = 120;
/*
 * LISPBSD: times userland was frozen and thawed again (hw.acpi.sleep.
 * freeze_resumes).  A program that sees it move knows it was frozen,
 * which a timer firing late alone does not prove (Mahogany's idle timer).
 */
static int acpi_freeze_resumes;
static int		acpi_freeze_ltr_ignore;
/*
 * hw.acpi.sleep.freeze_latch: 0 latches the PMC status words at the first
 * C10 entry of the hold, N (1-8) at the first entry of low-power mode N - 1.
 */
static int		acpi_freeze_latch;
/*
 * hw.acpi.sleep.trace: if it is 1, the kernel prints the per-device lines of
 * a suspend and of the idle D3 policy, the CST_CFG readback, the LTR mask
 * and the LPS0 constraints.  The default is 1 on a verbose boot and 0
 * otherwise.  Errors and the summary of a hold are printed in both cases.
 */
static int		acpi_sleep_trace;
static int		acpi_freeze_storage;
static int		acpi_freeze_keep_net;
/*
 * hw.acpi.sleep.freeze_fsbarrier: 0 = skip, 1 = best effort, 2 = required.
 * Optional NVMe suspension requires an established barrier.
 */
static int		acpi_freeze_fsbarrier = 1;
static int		acpi_idle_d3;
static int		acpi_idle_d3_exp;	/* see acpi_adr_power */
static int		sysctl_hw_acpi_adr_group(SYSCTLFN_PROTO);
static int		sysctl_hw_acpi_adr_group_pending(SYSCTLFN_PROTO);
/* hw.acpi.sleep.idle_d3 / tcss_d3 power groups, see acpi_adr_group_pending */
struct acpi_adr_pwr;
struct acpi_adr_group {
	const char		*ag_what;
	struct acpi_adr_pwr	*ag_table;
	unsigned		ag_n;
	int			*ag_requested;
};
static struct acpi_adr_group acpi_idle_group, acpi_tcss_group;
static int		acpi_freeze_thread_started;
static void		acpi_freeze_thread(void *);

static bool		  acpi_is_scope(struct acpi_devnode *);
static ACPI_TABLE_HEADER *acpi_map_rsdt(void);
static void		  acpi_unmap_rsdt(ACPI_TABLE_HEADER *);

void			acpi_print_verbose_stub(struct acpi_softc *);
void			acpi_print_dev_stub(const char *);

static void		acpi_activate_device(ACPI_HANDLE, ACPI_DEVICE_INFO **);
ACPI_STATUS		acpi_allocate_resources(ACPI_HANDLE);

void (*acpi_print_verbose)(struct acpi_softc *) = acpi_print_verbose_stub;
void (*acpi_print_dev)(const char *) = acpi_print_dev_stub;

bus_dma_tag_t		acpi_default_dma_tag(struct acpi_softc *, struct acpi_devnode *);
bus_dma_tag_t		acpi_default_dma64_tag(struct acpi_softc *, struct acpi_devnode *);
pci_chipset_tag_t	acpi_default_pci_chipset_tag(struct acpi_softc *, int, int);

CFATTACH_DECL2_NEW(acpi, sizeof(struct acpi_softc),
    acpi_match, acpi_attach, acpi_detach, NULL, acpi_rescan, acpi_childdet);

/*
 * Probe for ACPI support.
 *
 * This is called by the machine-dependent ACPI front-end.
 * Note: this is not an autoconfiguration interface function.
 */
int
acpi_probe(void)
{
	ACPI_TABLE_HEADER *rsdt;
	ACPI_STATUS rv;
	int quirks;

	if (acpi_softc != NULL)
		panic("%s: already probed", __func__);

	mutex_init(&acpi_interrupt_list_mtx, MUTEX_DEFAULT, IPL_NONE);

	/*
	 * Start up ACPICA.
	 */
	AcpiGbl_EnableInterpreterSlack = true;

	rv = AcpiInitializeSubsystem();

	if (ACPI_FAILURE(rv)) {
		aprint_error("%s: failed to initialize subsystem\n", __func__);
		return 0;
	}

	/*
	 * Allocate space for RSDT/XSDT and DSDT,
	 * but allow resizing if more tables exist.
	 */
	rv = AcpiInitializeTables(NULL, 2, true);

	if (ACPI_FAILURE(rv)) {
		aprint_error("%s: failed to initialize tables\n", __func__);
		goto fail;
	}

#ifdef ACPI_FORCE_S3
	{
		ACPI_STATUS s3rv;
		s3rv = AcpiInstallTable((ACPI_TABLE_HEADER *)acpi_force_s3_ssdt);
		if (ACPI_FAILURE(s3rv))
			aprint_error("%s: ACPI_FORCE_S3: install failed: %s\n",
			    __func__, AcpiFormatException(s3rv));
		else
			aprint_normal("%s: ACPI_FORCE_S3: injected \\_S3 SSDT\n",
			    __func__);
	}
#endif

	rv = AcpiLoadTables();

	if (ACPI_FAILURE(rv)) {
		aprint_error("%s: failed to load tables\n", __func__);
		goto fail;
	}

	rsdt = acpi_map_rsdt();

	if (rsdt == NULL) {
		aprint_error("%s: failed to map RSDT\n", __func__);
		goto fail;
	}

	quirks = acpi_find_quirks();

	if (acpi_force_load == 0 && (quirks & ACPI_QUIRK_BROKEN) != 0) {

		aprint_normal("ACPI: BIOS is listed as broken:\n");
		aprint_normal("ACPI: X/RSDT: OemId <%6.6s,%8.8s,%08x>, "
		       "AslId <%4.4s,%08x>\n", rsdt->OemId, rsdt->OemTableId,
		        rsdt->OemRevision, rsdt->AslCompilerId,
		        rsdt->AslCompilerRevision);
		aprint_normal("ACPI: Not used. Set acpi_force_load to use.\n");

		acpi_unmap_rsdt(rsdt);
		goto fail;
	}

	if (acpi_force_load == 0 && (quirks & ACPI_QUIRK_OLDBIOS) != 0) {

		aprint_normal("ACPI: BIOS is too old (%s). "
		    "Set acpi_force_load to use.\n",
		    pmf_get_platform("bios-date"));

		acpi_unmap_rsdt(rsdt);
		goto fail;
	}

	acpi_unmap_rsdt(rsdt);

	rv = AcpiEnableSubsystem(~(ACPI_NO_HARDWARE_INIT|ACPI_NO_ACPI_ENABLE));

	if (ACPI_FAILURE(rv)) {
		aprint_error("%s: failed to enable subsystem\n", __func__);
		goto fail;
	}

	return 1;

fail:
	(void)AcpiTerminate();

	return 0;
}

void
acpi_disable(void)
{

	if (acpi_softc == NULL)
		return;

	KASSERT(acpi_active != 0);

	if (AcpiGbl_FADT.SmiCommand != 0)
		AcpiDisable();
}

int
acpi_check(device_t parent, const char *ifattr)
{
	return config_search(parent, NULL,
			     CFARGS(.submatch = acpi_submatch,
				    .iattr = ifattr)) != NULL;
}

int
acpi_reset(void)
{
	struct acpi_softc *sc = acpi_softc;
	ACPI_GENERIC_ADDRESS *ResetReg;
	ACPI_PCI_ID PciId;
	ACPI_STATUS status;

	if (sc == NULL)
		return ENXIO;

	ResetReg = &AcpiGbl_FADT.ResetRegister;

	/* Check if the reset register is supported */
	if (!(AcpiGbl_FADT.Flags & ACPI_FADT_RESET_REGISTER) ||
	    !ResetReg->Address) {
		return ENOENT;
	}

	switch (ResetReg->SpaceId) {
	case ACPI_ADR_SPACE_PCI_CONFIG:
		PciId.Segment = PciId.Bus = 0;
		PciId.Device = ACPI_GAS_PCI_DEV(ResetReg->Address);
		PciId.Function = ACPI_GAS_PCI_FUNC(ResetReg->Address);
		status = AcpiOsWritePciConfiguration(&PciId,
		    ACPI_GAS_PCI_REGOFF(ResetReg->Address),
		    AcpiGbl_FADT.ResetValue, ResetReg->BitWidth);
		break;
	case ACPI_ADR_SPACE_SYSTEM_IO:
	case ACPI_ADR_SPACE_SYSTEM_MEMORY:
		status = AcpiReset();
		break;
	default:
		status = AE_TYPE;
		break;
	}

	return ACPI_FAILURE(status) ? EIO : 0;
}

/*
 * Autoconfiguration.
 */
static int
acpi_match(device_t parent, cfdata_t match, void *aux)
{
	/*
	 * XXX: Nada; MD code has called acpi_probe().
	 */
	return 1;
}

static int
acpi_submatch(device_t parent, cfdata_t cf, const int *locs, void *aux)
{
	struct cfattach *ca;

	ca = config_cfattach_lookup(cf->cf_name, cf->cf_atname);

	return (ca == &acpi_ca);
}

static void
acpi_attach(device_t parent, device_t self, void *aux)
{
	struct acpi_softc *sc = device_private(self);
	struct acpibus_attach_args *aa = aux;
	ACPI_TABLE_HEADER *rsdt, *hdr, *oem0;
	ACPI_STATUS rv;
	int i;

	aprint_naive("\n");
	aprint_normal(": Intel ACPICA %08x\n", ACPI_CA_VERSION);

	if (acpi_softc != NULL)
		panic("%s: already attached", __func__);

	rsdt = acpi_map_rsdt();

	if (rsdt == NULL)
		aprint_error_dev(self, "X/RSDT: Not found\n");
	else {
		aprint_verbose_dev(self,
		    "X/RSDT: OemId <%6.6s,%8.8s,%08x>, AslId <%4.4s,%08x>\n",
		    rsdt->OemId, rsdt->OemTableId,
		    rsdt->OemRevision,
		    rsdt->AslCompilerId, rsdt->AslCompilerRevision);
	}

	acpi_unmap_rsdt(rsdt);

	sc->sc_dev = self;
	sc->sc_root = NULL;

	sc->sc_sleepstate = ACPI_STATE_S0;
	sc->sc_quirks = acpi_find_quirks();

	sysmon_power_settype("acpi");

	sc->sc_iot = aa->aa_iot;
	sc->sc_memt = aa->aa_memt;
	sc->sc_pciflags = aa->aa_pciflags;
	sc->sc_ic = aa->aa_ic;
	sc->sc_dmat = aa->aa_dmat;
	sc->sc_dmat64 = aa->aa_dmat64;

	SIMPLEQ_INIT(&sc->sc_head);

	mutex_init(&acpi_freeze_mtx, MUTEX_DEFAULT, IPL_NONE);
	cv_init(&acpi_freeze_cv, "s2idlrq");
	acpi_softc = sc;

	if (pmf_device_register(self, acpi_suspend, acpi_resume) != true)
		aprint_error_dev(self, "couldn't establish power handler\n");

	/*
	 * Bring ACPICA on-line.
	 */

	rv = AcpiEnableSubsystem(ACPI_FULL_INITIALIZATION);

	if (ACPI_FAILURE(rv))
		goto fail;

	/*
	 * Early initialization of acpiec(4) via ECDT.
	 */
	config_found(self, aa, NULL,
	    CFARGS(.iattr = "acpiecdtbus"));

	rv = AcpiInitializeObjects(ACPI_FULL_INITIALIZATION);

	if (ACPI_FAILURE(rv))
		goto fail;

	/*
	 * Scan the namespace and build our device tree.
	 */
	acpi_build_tree(sc);

#if NPCI > 0
	/*
	 * Probe MCFG table
	 */
	acpimcfg_probe(sc);
#endif

	acpi_md_callback(sc);

	/*
	 * Early initialization of the _PDC control method
	 * that may load additional SSDT tables dynamically.
	 */
	(void)acpi_md_pdc();

	/*
	 * Install global notify handlers.
	 */
	rv = AcpiInstallNotifyHandler(ACPI_ROOT_OBJECT,
	    ACPI_SYSTEM_NOTIFY, acpi_notify_handler, NULL);

	if (ACPI_FAILURE(rv))
		goto fail;

	rv = AcpiInstallNotifyHandler(ACPI_ROOT_OBJECT,
	    ACPI_DEVICE_NOTIFY, acpi_notify_handler, NULL);

	if (ACPI_FAILURE(rv))
		goto fail;

	acpi_active = 1;

	if (!AcpiGbl_ReducedHardware) {
		/* Show SCI interrupt. */
		aprint_verbose_dev(self, "SCI interrupting at int %u\n",
		    AcpiGbl_FADT.SciInterrupt);

		/*
		 * Install fixed-event handlers.
		 */
		acpi_register_fixed_button(sc, ACPI_EVENT_POWER_BUTTON);
		acpi_register_fixed_button(sc, ACPI_EVENT_SLEEP_BUTTON);
	}

	/*
	 * Load drivers that operate on System Description Tables.
	 */
	for (i = 0; i < AcpiGbl_RootTableList.CurrentTableCount; ++i) {
		rv = AcpiGetTableByIndex(i, &hdr);
		if (ACPI_FAILURE(rv)) {
			continue;
		}
		config_found(sc->sc_dev, hdr, NULL,
		    CFARGS(.iattr = "acpisdtbus"));
		AcpiPutTable(hdr);
	}

	acpitimer_init(sc);
	acpi_config_tree(sc);
	acpi_sleep_init(sc);

#ifdef ACPI_DEBUG
	acpi_debug_init();
#endif

	/*
	 * Microsoft Hyper-V drops off entropy from the Windows system RNG
	 * in the OEM0 table of its guests.  Consume and clear it as early
	 * as possible.
	 */
	rv = AcpiGetTable("OEM0", 1, &oem0);
	if (ACPI_SUCCESS(rv) && oem0 != NULL) {
		if (memcmp(oem0->OemId, "VRTUAL", 6) == 0 &&
		    memcmp(oem0->OemTableId, "MICROSFT", 8) == 0) {
			static struct krndsource hvrs;
			uint8_t *hostrnd;
			size_t hrlen;

			memset(&hvrs, 0, sizeof(hvrs));
			rnd_attach_source(&hvrs, "Hyper-V OEM0",
			    RND_TYPE_UNKNOWN, RND_FLAG_DEFAULT);
			hostrnd = (uint8_t *)oem0 + sizeof(ACPI_TABLE_HEADER);
			hrlen = oem0->Length - sizeof(ACPI_TABLE_HEADER);
			rnd_add_data(&hvrs, hostrnd, hrlen, hrlen * NBBY);
			/* Now wipe it out - hide from /dev/acpi access */
			explicit_memset(hostrnd, 0, hrlen);
			aprint_normal_dev(self,
			    "Hyper-V OEM0 entropy consumed and wiped\n");
		}
	}
	/*
	 * Print debug information.
	 */
	acpi_print_verbose(sc);

	return;

fail:
	aprint_error("%s: failed to initialize ACPI: %s\n",
	    __func__, AcpiFormatException(rv));
}

/*
 * XXX: This is incomplete.
 */
static int
acpi_detach(device_t self, int flags)
{
	struct acpi_softc *sc = device_private(self);
	ACPI_STATUS rv;
	int rc;

	rv = AcpiRemoveNotifyHandler(ACPI_ROOT_OBJECT,
	    ACPI_SYSTEM_NOTIFY, acpi_notify_handler);

	if (ACPI_FAILURE(rv))
		return EBUSY;

	rv = AcpiRemoveNotifyHandler(ACPI_ROOT_OBJECT,
	    ACPI_DEVICE_NOTIFY, acpi_notify_handler);

	if (ACPI_FAILURE(rv))
		return EBUSY;

	if ((rc = config_detach_children(self, flags)) != 0)
		return rc;

	if ((rc = acpitimer_detach()) != 0)
		return rc;

	if (!AcpiGbl_ReducedHardware) {
		acpi_deregister_fixed_button(sc, ACPI_EVENT_POWER_BUTTON);
		acpi_deregister_fixed_button(sc, ACPI_EVENT_SLEEP_BUTTON);
	}

	pmf_device_deregister(self);

	acpi_softc = NULL;
	acpi_tgl_root = NULL;

	return 0;
}

static void
acpi_childdet(device_t self, device_t child)
{
	struct acpi_softc *sc = device_private(self);
	struct acpi_devnode *ad;

	if (sc->sc_apmbus == child)
		sc->sc_apmbus = NULL;

	if (sc->sc_hpet == child)
		sc->sc_hpet = NULL;

	if (sc->sc_wdrt == child)
		sc->sc_wdrt = NULL;

	if (sc->sc_apei == child)
		sc->sc_apei = NULL;

	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {

		if (ad->ad_device == child)
			ad->ad_device = NULL;
	}
}

static bool
acpi_suspend(device_t dv, const pmf_qual_t *qual)
{

	acpi_suspended = 1;

	return true;
}

static bool
acpi_resume(device_t dv, const pmf_qual_t *qual)
{

	acpi_suspended = 0;

	return true;
}

#if NPCI > 0 && (defined(__x86_64__) || defined(__i386__))
/*
 * The power tables describe integrated devices on Tiger Lake UP3/UP4.
 * _ADR is local to a bus. On QEMU the IPU address can be the root disk.
 */
static struct acpi_devnode *
acpi_tgl_find_root(void)
{
	struct acpi_devnode *root = acpi_pciroot_find(0, 0);
	pci_chipset_tag_t pc;
	pcireg_t id;

	if (root == NULL || !(root->ad_devinfo->Flags & ACPI_PCI_ROOT_BRIDGE) ||
	    root->ad_pciinfo->ap_downbus != 0)
		return NULL;
	pc = root->ad_pciinfo->ap_pc;
	id = pci_conf_read(pc, pci_make_tag(pc, 0, 0, 0), PCI_ID_REG);
	if (PCI_VENDOR(id) != PCI_VENDOR_INTEL)
		return NULL;
	switch (PCI_PRODUCT(id)) {
	case PCI_PRODUCT_INTEL_TGL_UP3_2C_HOST:
	case PCI_PRODUCT_INTEL_TGL_UP3_4C_HOST:
	case PCI_PRODUCT_INTEL_TGL_UP4_2C_HOST:
	case PCI_PRODUCT_INTEL_TGL_UP4_4C_HOST:
		return root;
	default:
		return NULL;
	}
}
#endif
/*
 * Namespace scan.
 */
static void
acpi_build_tree(struct acpi_softc *sc)
{
	struct acpi_walkcontext awc;

	/*
	 * Get the root scope handles.
	 */
	KASSERT(__arraycount(acpi_scopes) == 4);

	(void)AcpiGetHandle(ACPI_ROOT_OBJECT, "\\_PR_", &acpi_scopes[0]);
	(void)AcpiGetHandle(ACPI_ROOT_OBJECT, "\\_SB_", &acpi_scopes[1]);
	(void)AcpiGetHandle(ACPI_ROOT_OBJECT, "\\_SI_", &acpi_scopes[2]);
	(void)AcpiGetHandle(ACPI_ROOT_OBJECT, "\\_TZ_", &acpi_scopes[3]);

	/*
	 * Make the root node.
	 */
	awc.aw_sc = sc;
	awc.aw_parent = NULL;

	(void)acpi_make_devnode(ACPI_ROOT_OBJECT, 0, &awc, NULL);

	KASSERT(sc->sc_root == NULL);
	KASSERT(awc.aw_parent != NULL);

	sc->sc_root = awc.aw_parent;

	/*
	 * Build the internal namespace.
	 */
	(void)AcpiWalkNamespace(ACPI_TYPE_ANY, ACPI_ROOT_OBJECT, UINT32_MAX,
	    acpi_make_devnode, acpi_make_devnode_post, &awc, NULL);

	/*
	 * Find device dependencies.
	 */
	acpi_find_deps(sc);

#if NPCI > 0
	/*
	 * Scan the internal namespace.
	 */
	(void)acpi_pcidev_scan(sc->sc_root);
#if defined(__x86_64__) || defined(__i386__)
	acpi_tgl_root = acpi_tgl_find_root();
#endif
#endif
}

static void
acpi_add_dep(struct acpi_devnode *ad, struct acpi_devnode *depad)
{
	struct acpi_devnodedep *dd;

	dd = kmem_alloc(sizeof(*dd), KM_SLEEP);
	dd->dd_node = depad;
	SIMPLEQ_INSERT_TAIL(&ad->ad_deps, dd, dd_list);
}

static void
acpi_find_deps(struct acpi_softc *sc)
{
	struct acpi_devnode *ad;

	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {
		struct acpi_devnode *depad;
		ACPI_OBJECT *obj;
		ACPI_HANDLE _dep;
		ACPI_BUFFER buf;
		ACPI_STATUS rv;
		u_int ref;

		if (acpi_is_scope(ad) ||
		    ad->ad_parent == NULL ||
		    ad->ad_devinfo->Type != ACPI_TYPE_DEVICE) {
			continue;
		}

		/* Add an implicit dependency on parent devices. */
		if (!acpi_is_scope(ad->ad_parent) &&
		    ad->ad_parent->ad_devinfo->Type == ACPI_TYPE_DEVICE) {
			acpi_add_dep(ad, ad->ad_parent);
		}

		rv = AcpiGetHandle(ad->ad_handle, "_DEP", &_dep);
		if (ACPI_FAILURE(rv)) {
			goto logit;
		}

		buf.Pointer = NULL;
		buf.Length = ACPI_ALLOCATE_BUFFER;
		rv = AcpiEvaluateObjectTyped(_dep, NULL, NULL, &buf,
		    ACPI_TYPE_PACKAGE);
		if (ACPI_FAILURE(rv)) {
			goto logit;
		}
		obj = buf.Pointer;

		for (ref = 0; ref < obj->Package.Count; ref++) {
			ACPI_OBJECT *robj = &obj->Package.Elements[ref];
			ACPI_HANDLE rhdl;

			rv = acpi_eval_reference_handle(robj, &rhdl);
			if (ACPI_FAILURE(rv)) {
				continue;
			}

			depad = acpi_match_node(rhdl);
			if (depad != NULL) {
				acpi_add_dep(ad, depad);
			}
		}

		ACPI_FREE(buf.Pointer);

logit:
		if (!SIMPLEQ_EMPTY(&ad->ad_deps)) {
			struct acpi_devnodedep *dd;

			aprint_debug_dev(sc->sc_dev, "%s dependencies:",
			    ad->ad_name);
			SIMPLEQ_FOREACH(dd, &ad->ad_deps, dd_list) {
				aprint_debug(" %s", dd->dd_node->ad_name);
			}
			aprint_debug("\n");
		}
	}
}

static void
acpi_config_tree(struct acpi_softc *sc)
{
	/*
	 * Assign bus_dma resources
	 */
	acpi_config_dma(sc);

	/*
	 * Configure all everything found "at acpi?".
	 */
	(void)acpi_rescan(sc->sc_dev, NULL, NULL);

	/*
	 * Update GPE information.
	 *
	 * Note that this must be called after
	 * all GPE handlers have been installed.
	 */
	(void)AcpiUpdateAllGpes();

	/*
	 * Defer rest of the configuration.
	 */
	(void)config_defer(sc->sc_dev, acpi_rescan_capabilities);
}

// XXXNH?
static void
acpi_config_dma(struct acpi_softc *sc)
{
	struct acpi_devnode *ad;

	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {

		if (ad->ad_device != NULL)
			continue;

		if (ad->ad_devinfo->Type != ACPI_TYPE_DEVICE)
			continue;

		ad->ad_dmat = acpi_get_dma_tag(sc, ad);
		ad->ad_dmat64 = acpi_get_dma64_tag(sc, ad);
	}
}

static ACPI_STATUS
acpi_make_devnode(ACPI_HANDLE handle, uint32_t level,
    void *context, void **status)
{
	struct acpi_walkcontext *awc = context;
	struct acpi_softc *sc = awc->aw_sc;
	struct acpi_devnode *ad;
	ACPI_DEVICE_INFO *devinfo;
	ACPI_OBJECT_TYPE type;
	ACPI_STATUS rv;

	rv = AcpiGetObjectInfo(handle, &devinfo);

	if (ACPI_FAILURE(rv))
		return AE_OK;	/* Do not terminate the walk. */

	type = devinfo->Type;

	switch (type) {

	case ACPI_TYPE_DEVICE:
		acpi_activate_device(handle, &devinfo);
		/* FALLTHROUGH */

	case ACPI_TYPE_PROCESSOR:
	case ACPI_TYPE_THERMAL:
	case ACPI_TYPE_POWER:

		ad = kmem_zalloc(sizeof(*ad), KM_SLEEP);

		ad->ad_device = NULL;
		ad->ad_notify = NULL;
		ad->ad_pciinfo = NULL;
		ad->ad_wakedev = NULL;

		ad->ad_type = type;
		ad->ad_handle = handle;
		ad->ad_devinfo = devinfo;

		ad->ad_root = sc->sc_dev;
		ad->ad_parent = awc->aw_parent;

		acpi_match_node_init(ad);
		acpi_make_name(ad, devinfo->Name);

		/*
		 * Identify wake GPEs from the _PRW. Note that
		 * AcpiUpdateAllGpes() must be called afterwards.
		 */
		if (ad->ad_devinfo->Type == ACPI_TYPE_DEVICE)
			acpi_wakedev_init(ad);

		SIMPLEQ_INIT(&ad->ad_child_head);
		SIMPLEQ_INSERT_TAIL(&sc->sc_head, ad, ad_list);
		SIMPLEQ_INIT(&ad->ad_deps);

		if (ad->ad_parent != NULL) {

			SIMPLEQ_INSERT_TAIL(&ad->ad_parent->ad_child_head,
			    ad, ad_child_list);
		}

		awc->aw_parent = ad;
		break;

	default:
		ACPI_FREE(devinfo);
		break;
	}

	return AE_OK;
}

static ACPI_STATUS
acpi_make_devnode_post(ACPI_HANDLE handle, uint32_t level,
    void *context, void **status)
{
	struct acpi_walkcontext *awc = context;

	KASSERT(awc != NULL);
	KASSERT(awc->aw_parent != NULL);

	if (handle == awc->aw_parent->ad_handle)
		awc->aw_parent = awc->aw_parent->ad_parent;

	return AE_OK;
}

static void
acpi_make_name(struct acpi_devnode *ad, uint32_t name)
{
	ACPI_NAME_UNION *anu;
	int clear, i;

	anu = (ACPI_NAME_UNION *)&name;
	ad->ad_name[4] = '\0';

	for (i = 3, clear = 0; i >= 0; i--) {

		if (clear == 0 && anu->Ascii[i] == '_')
			ad->ad_name[i] = '\0';
		else {
			ad->ad_name[i] = anu->Ascii[i];
			clear = 1;
		}
	}

	if (ad->ad_name[0] == '\0')
		ad->ad_name[0] = '_';
}

bus_dma_tag_t
acpi_default_dma_tag(struct acpi_softc *sc, struct acpi_devnode *ad)
{
	return sc->sc_dmat;
}
__weak_alias(acpi_get_dma_tag,acpi_default_dma_tag);

bus_dma_tag_t
acpi_default_dma64_tag(struct acpi_softc *sc, struct acpi_devnode *ad)
{
	return sc->sc_dmat64;
}
__weak_alias(acpi_get_dma64_tag,acpi_default_dma64_tag);

pci_chipset_tag_t
acpi_default_pci_chipset_tag(struct acpi_softc *sc, int seg, int bbn)
{
	return NULL;
}
__weak_alias(acpi_get_pci_chipset_tag,acpi_default_pci_chipset_tag);

/*
 * Device attachment.
 */
static int
acpi_rescan(device_t self, const char *ifattr, const int *locators)
{
	struct acpi_softc *sc = device_private(self);
	struct acpi_attach_args aa;

	/*
	 * Try to attach hpet(4) first via a specific table.
	 */
	aa.aa_memt = sc->sc_memt;

	if (ifattr_match(ifattr, "acpihpetbus") && sc->sc_hpet == NULL) {
		sc->sc_hpet = config_found(sc->sc_dev, &aa, NULL,
					   CFARGS(.iattr = "acpihpetbus"));
	}

	/*
	 * A two-pass scan for acpinodebus.
	 */
	if (ifattr_match(ifattr, "acpinodebus")) {
		acpi_rescan_early(sc);
		acpi_rescan_nodes(sc);
	}

	/*
	 * Attach APM emulation and acpiwdrt(4).
	 */
	if (ifattr_match(ifattr, "acpiapmbus") && sc->sc_apmbus == NULL) {
		sc->sc_apmbus = config_found(sc->sc_dev, NULL, NULL,
					     CFARGS(.iattr = "acpiapmbus"));
	}

	if (ifattr_match(ifattr, "acpiwdrtbus") && sc->sc_wdrt == NULL) {
		sc->sc_wdrt = config_found(sc->sc_dev, NULL, NULL,
					   CFARGS(.iattr = "acpiwdrtbus"));
	}

	if (ifattr_match(ifattr, "apeibus") && sc->sc_apei == NULL) {
		sc->sc_apei = config_found(sc->sc_dev, NULL, NULL,
					   CFARGS(.iattr = "apeibus"));
	}

	return 0;
}

static void
acpi_rescan_node(struct acpi_softc *sc, struct acpi_devnode *ad)
{
	const char * const hpet_ids[] = { "PNP0103", NULL };
	struct acpi_attach_args aa;
	struct acpi_devnodedep *dd;
	ACPI_DEVICE_INFO *di = ad->ad_devinfo;

	if (ad->ad_scanned || ad->ad_device != NULL) {
		return;
	}

	/*
	 * Mark as scanned before checking dependencies to
	 * break out of dependency cycles.
	 */
	ad->ad_scanned = true;

	if (!acpi_device_present(ad->ad_handle)) {
		return;
	}

	if (acpi_match_hid(di, acpi_ignored_ids) != 0) {
		return;
	}

	if (acpi_match_hid(di, hpet_ids) != 0 && sc->sc_hpet != NULL) {
		return;
	}

	/* Rescan dependencies first. */
	SIMPLEQ_FOREACH(dd, &ad->ad_deps, dd_list) {
		if (!dd->dd_node->ad_scanned) {
			acpi_rescan_node(sc, dd->dd_node);
		}
	}

	/* Dependency scanning may have claimed this device. */
	if (ad->ad_device != NULL) {
		return;
	}

	aa.aa_node = ad;
	aa.aa_iot = sc->sc_iot;
	aa.aa_memt = sc->sc_memt;
	if (ad->ad_pciinfo != NULL) {
		aa.aa_pc = ad->ad_pciinfo->ap_pc;
		aa.aa_pciflags = sc->sc_pciflags;
	}
	aa.aa_ic = sc->sc_ic;
	aa.aa_dmat = ad->ad_dmat;
	aa.aa_dmat64 = ad->ad_dmat64;

	ad->ad_device = config_found(sc->sc_dev, &aa, acpi_print,
	    CFARGS(.iattr = "acpinodebus",
		   .devhandle = devhandle_from_acpi(devhandle_invalid(),
						    ad->ad_handle)));
}

static void
acpi_rescan_early(struct acpi_softc *sc)
{
	struct acpi_devnode *ad;

	/*
	 * First scan for devices such as acpiec(4) that
	 * should be always attached before anything else.
	 * We want these devices to attach regardless of
	 * the device status and other restrictions.
	 */
	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {

		if (ad->ad_device != NULL)
			continue;

		if (ad->ad_devinfo->Type != ACPI_TYPE_DEVICE)
			continue;

		if (acpi_match_hid(ad->ad_devinfo, acpi_early_ids) == 0)
			continue;

		KASSERT(ad->ad_handle != NULL);

		acpi_rescan_node(sc, ad);
	}
}

static void
acpi_rescan_nodes(struct acpi_softc *sc)
{
	struct acpi_devnode *ad;
	ACPI_DEVICE_INFO *di;

	/* Reset scan state. */
	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {
		ad->ad_scanned = false;
	}

	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {

		if (ad->ad_device != NULL)
			continue;

		/*
		 * There is a bug in ACPICA: it defines the type
		 * of the scopes incorrectly for its own reasons.
		 */
		if (acpi_is_scope(ad) != false)
			continue;

		di = ad->ad_devinfo;

		/*
		 * We only attach devices which are present, enabled, and
		 * functioning properly. However, if a device is enabled,
		 * it is decoding resources and we should claim these,
		 * if possible. This requires changes to bus_space(9).
		 */
		if (di->Type == ACPI_TYPE_DEVICE &&
		    !acpi_device_present(ad->ad_handle)) {
			continue;
		}

		if (di->Type == ACPI_TYPE_POWER)
			continue;

		if (di->Type == ACPI_TYPE_PROCESSOR)
			continue;

		if (acpi_match_hid(di, acpi_early_ids) != 0)
			continue;

		KASSERT(ad->ad_handle != NULL);

		acpi_rescan_node(sc, ad);
	}
}

static void
acpi_rescan_capabilities(device_t self)
{
	struct acpi_softc *sc = device_private(self);
	struct acpi_devnode *ad;
	ACPI_HANDLE tmp;
	ACPI_STATUS rv;

	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {

		if (ad->ad_devinfo->Type != ACPI_TYPE_DEVICE)
			continue;

		/*
		 * Scan power resource capabilities.
		 *
		 * If any power states are supported,
		 * at least _PR0 and _PR3 must be present.
		 */
		rv = AcpiGetHandle(ad->ad_handle, "_PR0", &tmp);

		if (ACPI_SUCCESS(rv)) {
			ad->ad_flags |= ACPI_DEVICE_POWER;
			acpi_power_add(ad);
		}

		/*
		 * Scan wake-up capabilities.
		 */
		if (ad->ad_wakedev != NULL) {
			ad->ad_flags |= ACPI_DEVICE_WAKEUP;
			acpi_wakedev_add(ad);
		}

		/*
		 * Scan docking stations.
		 */
		rv = AcpiGetHandle(ad->ad_handle, "_DCK", &tmp);

		if (ACPI_SUCCESS(rv))
			ad->ad_flags |= ACPI_DEVICE_DOCK;

		/*
		 * Scan devices that are ejectable.
		 */
		rv = AcpiGetHandle(ad->ad_handle, "_EJ0", &tmp);

		if (ACPI_SUCCESS(rv))
			ad->ad_flags |= ACPI_DEVICE_EJECT;
	}
}

static int
acpi_print(void *aux, const char *pnp)
{
	struct acpi_attach_args *aa = aux;
	struct acpi_devnode *ad;
	const char *hid, *uid;
	ACPI_DEVICE_INFO *di;

	ad = aa->aa_node;
	di = ad->ad_devinfo;

	hid = di->HardwareId.String;
	uid = di->UniqueId.String;

	if (pnp != NULL) {

		if (di->Type != ACPI_TYPE_DEVICE) {

			aprint_normal("%s (ACPI Object Type '%s') at %s",
			    ad->ad_name, AcpiUtGetTypeName(ad->ad_type), pnp);

			return UNCONF;
		}

		if ((di->Valid & ACPI_VALID_HID) == 0 || hid == NULL)
			return 0;

		aprint_normal("%s (%s) ", ad->ad_name, hid);
		acpi_print_dev(hid);
		aprint_normal("at %s", pnp);

		return UNCONF;
	}

	aprint_normal(" (%s", ad->ad_name);

	if ((di->Valid & ACPI_VALID_HID) != 0 && hid != NULL) {

		aprint_normal(", %s", hid);

		if ((di->Valid & ACPI_VALID_UID) != 0 && uid != NULL) {

			if (uid[0] == '\0')
				uid = "<null>";

			aprint_normal("-%s", uid);
		}
	}

	aprint_normal(")");

	return UNCONF;
}

/*
 * Notify.
 */
static void
acpi_notify_handler(ACPI_HANDLE handle, uint32_t event, void *aux)
{
	struct acpi_softc *sc = acpi_softc;
	struct acpi_devnode *ad;
	ACPI_NOTIFY_HANDLER notify;

	KASSERT(sc != NULL);
	KASSERT(aux == NULL);
	KASSERT(acpi_active != 0);

	if (acpi_suspended != 0)
		return;

	/*
	 *  System: 0x00 - 0x7F.
	 *  Device: 0x80 - 0xFF.
	 */
	switch (event) {

	case ACPI_NOTIFY_BUS_CHECK:
	case ACPI_NOTIFY_DEVICE_CHECK:
	case ACPI_NOTIFY_DEVICE_WAKE:
	case ACPI_NOTIFY_EJECT_REQUEST:
	case ACPI_NOTIFY_DEVICE_CHECK_LIGHT:
	case ACPI_NOTIFY_FREQUENCY_MISMATCH:
	case ACPI_NOTIFY_BUS_MODE_MISMATCH:
	case ACPI_NOTIFY_POWER_FAULT:
	case ACPI_NOTIFY_CAPABILITIES_CHECK:
	case ACPI_NOTIFY_DEVICE_PLD_CHECK:
	case ACPI_NOTIFY_RESERVED:
	case ACPI_NOTIFY_LOCALITY_UPDATE:
		break;
	}

	ACPI_DEBUG_PRINT((ACPI_DB_INFO, "notification 0x%02X for "
		"%s (%p)\n", event, acpi_name(handle), handle));

	/*
	 * We deliver notifications only to drivers
	 * that have been successfully attached and
	 * that have registered a handler with us.
	 * The opaque pointer is always the device_t.
	 */
	SIMPLEQ_FOREACH(ad, &sc->sc_head, ad_list) {

		if (ad->ad_device == NULL)
			continue;

		if ((notify = atomic_load_acquire(&ad->ad_notify)) == NULL)
			continue;

		if (ad->ad_handle != handle)
			continue;

		(*notify)(ad->ad_handle, event, ad->ad_device);

		return;
	}

	aprint_debug_dev(sc->sc_dev, "unhandled notify 0x%02X "
	    "for %s (%p)\n", event, acpi_name(handle), handle);
}

bool
acpi_register_notify(struct acpi_devnode *ad, ACPI_NOTIFY_HANDLER notify)
{
	struct acpi_softc *sc = acpi_softc;

	KASSERT(sc != NULL);
	KASSERT(acpi_active != 0);

	if (acpi_suspended != 0)
		goto fail;

	if (ad == NULL || notify == NULL)
		goto fail;

	KASSERTMSG(ad->ad_notify == NULL,
	    "%s: ACPI node %s already has notify handler: %p",
	    ad->ad_device ? device_xname(ad->ad_device) : "(unknown)",
	    ad->ad_name,
	    ad->ad_notify);
	atomic_store_release(&ad->ad_notify, notify);

	return true;

fail:
	aprint_error_dev(sc->sc_dev, "failed to register notify "
	    "handler for %s (%p)\n", ad->ad_name, ad->ad_handle);

	return false;
}

void
acpi_deregister_notify(struct acpi_devnode *ad)
{

	atomic_store_relaxed(&ad->ad_notify, NULL);

	/* Wait for any in-flight calls to the notifier to complete.  */
	AcpiOsWaitEventsComplete();
}

/*
 * Fixed buttons.
 */
static void
acpi_register_fixed_button(struct acpi_softc *sc, int event)
{
	struct sysmon_pswitch *smpsw;
	ACPI_STATUS rv;
	int type;

	switch (event) {

	case ACPI_EVENT_POWER_BUTTON:

		if ((AcpiGbl_FADT.Flags & ACPI_FADT_POWER_BUTTON) != 0)
			return;

		type = PSWITCH_TYPE_POWER;
		smpsw = &sc->sc_smpsw_power;
		break;

	case ACPI_EVENT_SLEEP_BUTTON:

		if ((AcpiGbl_FADT.Flags & ACPI_FADT_SLEEP_BUTTON) != 0)
			return;

		type = PSWITCH_TYPE_SLEEP;
		smpsw = &sc->sc_smpsw_sleep;
		break;

	default:
		rv = AE_TYPE;
		goto fail;
	}

	smpsw->smpsw_type = type;
	smpsw->smpsw_name = device_xname(sc->sc_dev);

	if (sysmon_pswitch_register(smpsw) != 0) {
		rv = AE_ERROR;
		goto fail;
	}

	AcpiClearEvent(event);

	rv = AcpiInstallFixedEventHandler(event,
	    acpi_fixed_button_handler, smpsw);

	if (ACPI_FAILURE(rv)) {
		sysmon_pswitch_unregister(smpsw);
		goto fail;
	}

	aprint_normal_dev(sc->sc_dev, "fixed %s button present\n",
	    (type != PSWITCH_TYPE_SLEEP) ? "power" : "sleep");

	return;

fail:
	aprint_error_dev(sc->sc_dev, "failed to register "
	    "fixed event %d: %s\n", event, AcpiFormatException(rv));
}

static void
acpi_deregister_fixed_button(struct acpi_softc *sc, int event)
{
	struct sysmon_pswitch *smpsw;
	ACPI_STATUS rv;

	switch (event) {

	case ACPI_EVENT_POWER_BUTTON:
		smpsw = &sc->sc_smpsw_power;

		if ((AcpiGbl_FADT.Flags & ACPI_FADT_POWER_BUTTON) != 0) {
			KASSERT(smpsw->smpsw_type != PSWITCH_TYPE_POWER);
			return;
		}

		break;

	case ACPI_EVENT_SLEEP_BUTTON:
		smpsw = &sc->sc_smpsw_sleep;

		if ((AcpiGbl_FADT.Flags & ACPI_FADT_SLEEP_BUTTON) != 0) {
			KASSERT(smpsw->smpsw_type != PSWITCH_TYPE_SLEEP);
			return;
		}

		break;

	default:
		rv = AE_TYPE;
		goto fail;
	}

	rv = AcpiRemoveFixedEventHandler(event, acpi_fixed_button_handler);

	if (ACPI_SUCCESS(rv)) {
		sysmon_pswitch_unregister(smpsw);
		return;
	}

fail:
	aprint_error_dev(sc->sc_dev, "failed to deregister "
	    "fixed event: %s\n", AcpiFormatException(rv));
}

static uint32_t
acpi_fixed_button_handler(void *context)
{
	static const int handler = OSL_NOTIFY_HANDLER;
	struct sysmon_pswitch *smpsw = context;

	(void)AcpiOsExecute(handler, acpi_fixed_button_pressed, smpsw);

	return ACPI_INTERRUPT_HANDLED;
}

static void
acpi_fixed_button_pressed(void *context)
{
	struct sysmon_pswitch *smpsw = context;

	if (acpi_freeze_wakeup())
		return;

	ACPI_DEBUG_PRINT((ACPI_DB_INFO, "%s fixed button pressed\n",
		(smpsw->smpsw_type != ACPI_EVENT_SLEEP_BUTTON) ?
		"power" : "sleep"));

	sysmon_pswitch_event(smpsw, PSWITCH_EVENT_PRESSED);
}

/*
 * Sleep.
 */
static void
acpi_sleep_init(struct acpi_softc *sc)
{
	uint8_t a, b, i;
	ACPI_STATUS rv;

	CTASSERT(ACPI_STATE_S0 == 0 && ACPI_STATE_S1 == 1);
	CTASSERT(ACPI_STATE_S2 == 2 && ACPI_STATE_S3 == 3);
	CTASSERT(ACPI_STATE_S4 == 4 && ACPI_STATE_S5 == 5);

	/*
	 * Evaluate supported sleep states.
	 */
	for (i = ACPI_STATE_S0; i <= ACPI_STATE_S5; i++) {

		rv = AcpiGetSleepTypeData(i, &a, &b);

		if (ACPI_SUCCESS(rv))
			sc->sc_sleepstates |= __BIT(i);
	}
}

/*
 * Must be called with interrupts enabled.
 */
void
acpi_enter_sleep_state(int state)
{
	struct acpi_softc *sc = acpi_softc;
	ACPI_STATUS rv;

	if (acpi_softc == NULL)
		return;

	if (state == sc->sc_sleepstate)
		return;

	if (state < ACPI_STATE_S0 || state > ACPI_STATE_S5)
		return;

	aprint_normal_dev(sc->sc_dev, "entering state S%d\n", state);

	switch (state) {

	case ACPI_STATE_S0:
		sc->sc_sleepstate = ACPI_STATE_S0;
		return;

	case ACPI_STATE_S1:
	case ACPI_STATE_S2:
	case ACPI_STATE_S3:
	case ACPI_STATE_S4:

		if ((sc->sc_sleepstates & __BIT(state)) == 0) {
			aprint_error_dev(sc->sc_dev, "sleep state "
			    "S%d is not available\n", state);
			return;
		}

		/*
		 * Evaluate the _TTS method. This should be done before
		 * pmf_system_suspend(9) and the evaluation of _PTS.
		 * We should also re-evaluate this once we return to
		 * S0 or if we abort the sleep state transition in the
		 * middle (see ACPI 3.0, section 7.3.6). In reality,
		 * however, the _TTS method is seldom seen in the field.
		 */
		rv = acpi_eval_set_integer(NULL, "\\_TTS", state);

		if (ACPI_SUCCESS(rv))
			aprint_debug_dev(sc->sc_dev, "evaluated _TTS\n");

		if (state != ACPI_STATE_S1 &&
		    pmf_system_suspend(PMF_Q_NONE) != true) {
			aprint_error_dev(sc->sc_dev, "aborting suspend\n");
			break;
		}

		/*
		 * This will evaluate the  _PTS and _SST methods,
		 * but unlike the documentation claims, not _GTS,
		 * which is evaluated in AcpiEnterSleepState().
		 * This must be called with interrupts enabled.
		 */
		rv = AcpiEnterSleepStatePrep(state);

		if (ACPI_FAILURE(rv)) {
			aprint_error_dev(sc->sc_dev, "failed to prepare "
			    "S%d: %s\n", state, AcpiFormatException(rv));
			break;
		}

		/*
		 * After the _PTS method has been evaluated, we can
		 * enable wake and evaluate _PSW (ACPI 4.0, p. 284).
		 */
		acpi_wakedev_commit(sc, state);

		sc->sc_sleepstate = state;

		if (state == ACPI_STATE_S1) {

			/*
			 * Before the transition to S1, CPU caches
			 * must be flushed (see ACPI 4.0, 7.3.4.2).
			 *
			 * Note that interrupts must be off before
			 * calling AcpiEnterSleepState(). Conversely,
			 * AcpiLeaveSleepState() should always be
			 * called with interrupts enabled.
			 */
			acpi_md_OsDisableInterrupt();

			ACPI_FLUSH_CPU_CACHE();
			rv = AcpiEnterSleepState(state);

			if (ACPI_FAILURE(rv))
				aprint_error_dev(sc->sc_dev, "failed to "
				    "enter S1: %s\n", AcpiFormatException(rv));

			/*
			 * Clear fixed events and disable all GPEs before
			 * interrupts are enabled.
			 */
			AcpiClearEvent(ACPI_EVENT_PMTIMER);
			AcpiClearEvent(ACPI_EVENT_GLOBAL);
			AcpiClearEvent(ACPI_EVENT_POWER_BUTTON);
			AcpiClearEvent(ACPI_EVENT_SLEEP_BUTTON);
			AcpiClearEvent(ACPI_EVENT_RTC);
#if (!ACPI_REDUCED_HARDWARE)
			AcpiHwDisableAllGpes();
#endif

			acpi_md_OsEnableInterrupt();
			rv = AcpiLeaveSleepState(state);

		} else {

			(void)acpi_md_sleep(state);

			if (state == ACPI_STATE_S4)
				AcpiEnable();

			(void)pmf_system_bus_resume(PMF_Q_NONE);
			(void)AcpiLeaveSleepState(state);
#if (!ACPI_REDUCED_HARDWARE)
			(void)AcpiSetFirmwareWakingVector(0, 0);
#endif
			(void)pmf_system_resume(PMF_Q_NONE);
		}

		/*
		 * No wake GPEs should be enabled at runtime.
		 */
		acpi_wakedev_commit(sc, ACPI_STATE_S0);
		break;

	case ACPI_STATE_S5:

		(void)acpi_eval_set_integer(NULL, "\\_TTS", ACPI_STATE_S5);

		rv = AcpiEnterSleepStatePrep(ACPI_STATE_S5);

		if (ACPI_FAILURE(rv)) {
			aprint_error_dev(sc->sc_dev, "failed to prepare "
			    "S%d: %s\n", state, AcpiFormatException(rv));
			break;
		}

		(void)AcpiDisableAllGpes();

		DELAY(1000000);

		sc->sc_sleepstate = state;
		acpi_md_OsDisableInterrupt();

		(void)AcpiEnterSleepState(ACPI_STATE_S5);

		aprint_error_dev(sc->sc_dev, "WARNING: powerdown failed!\n");

		break;
	}

	sc->sc_sleepstate = ACPI_STATE_S0;

	(void)acpi_eval_set_integer(NULL, "\\_TTS", ACPI_STATE_S0);
}

/*
 * Sysctl.
 */
SYSCTL_SETUP(sysctl_acpi_setup, "sysctl hw.acpi subtree setup")
{
	const struct sysctlnode *rnode, *snode;
	int err;

	err = sysctl_createv(clog, 0, NULL, &rnode,
	    CTLFLAG_PERMANENT, CTLTYPE_NODE,
	    "acpi", SYSCTL_DESCR("ACPI subsystem parameters"),
	    NULL, 0, NULL, 0,
	    CTL_HW, CTL_CREATE, CTL_EOL);

	if (err != 0)
		return;

	(void)sysctl_createv(NULL, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_QUAD,
	    "root", SYSCTL_DESCR("ACPI root pointer"),
	    NULL, 0, &acpi_root_pointer, sizeof(acpi_root_pointer),
	    CTL_CREATE, CTL_EOL);

	err = sysctl_createv(clog, 0, &rnode, &snode,
	    CTLFLAG_PERMANENT, CTLTYPE_NODE,
	    "sleep", SYSCTL_DESCR("ACPI sleep"),
	    NULL, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	if (err != 0)
		return;

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "state", SYSCTL_DESCR("System sleep state"),
	    sysctl_hw_acpi_sleepstate, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_STRING,
	    "states", SYSCTL_DESCR("Supported sleep states"),
	    sysctl_hw_acpi_sleepstates, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze", SYSCTL_DESCR("Enter s2idle freeze (write 1)"),
	    sysctl_hw_acpi_freeze, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_INT,
	    "freeze_resumes", SYSCTL_DESCR("Times userland was thawed after an s2idle freeze"),
	    NULL, 0, &acpi_freeze_resumes, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze_timeout", SYSCTL_DESCR("s2idle test timeout in seconds; 0 waits for wake"),
	    NULL, 0, &acpi_freeze_timeout, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze_ltr_ignore", SYSCTL_DESCR("Ignore Tiger Lake IP LTRs during s2idle"),
	    NULL, 0, &acpi_freeze_ltr_ignore, 0, CTL_CREATE, CTL_EOL);

	acpi_sleep_trace = (boothowto & AB_VERBOSE) != 0;
	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "trace", SYSCTL_DESCR("Print the per-device lines of a suspend and of the idle D3 policy"),
	    NULL, 0, &acpi_sleep_trace, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze_latch", SYSCTL_DESCR("PMC status latch of a hold: 0 at C10 entry, N at the entry of low-power mode N-1"),
	    NULL, 0, &acpi_freeze_latch, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze_storage", SYSCTL_DESCR("Suspend NVMe and drain its disk queues during s2idle"),
	    NULL, 0, &acpi_freeze_storage, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze_keep_net", SYSCTL_DESCR("Keep Wi-Fi running during s2idle (test aid)"),
	    NULL, 0, &acpi_freeze_keep_net, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "freeze_fsbarrier", SYSCTL_DESCR("s2idle filesystem barrier: 0 off, 1 best effort, 2 required"),
	    NULL, 0, &acpi_freeze_fsbarrier, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "idle_d3", SYSCTL_DESCR("Power down driverless platform IPs while awake (1 again retries)"),
	    sysctl_hw_acpi_adr_group, 0, (void *)&acpi_idle_group, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_INT,
	    "idle_d3_pending", SYSCTL_DESCR("idle_d3 devices requested off that are not off"),
	    sysctl_hw_acpi_adr_group_pending, 0, (void *)&acpi_idle_group, 0,
	    CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "tcss_d3", SYSCTL_DESCR("Power down the TCSS (USB-C host, Thunderbolt DMA and root ports) while awake (1 again retries)"),
	    sysctl_hw_acpi_adr_group, 0, (void *)&acpi_tcss_group, 0, CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_INT,
	    "tcss_d3_pending", SYSCTL_DESCR("tcss_d3 devices requested off that are not off"),
	    sysctl_hw_acpi_adr_group_pending, 0, (void *)&acpi_tcss_group, 0,
	    CTL_CREATE, CTL_EOL);
	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "idle_d3_exp", SYSCTL_DESCR("idle_d3 experiment bits: 1 run the root ports' _PS3 before cold, 2 no PMCSR D3hot, 4 TCSS xHCI cold under its suspended driver"),
	    NULL, 0, &acpi_idle_d3_exp, 0, CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "s0freeze", SYSCTL_DESCR("s2idle stage1 freeze-userspace test (write 1)"),
	    sysctl_hw_acpi_s0freeze, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "wake", SYSCTL_DESCR("Wake from s2idle freeze (write 1)"),
	    sysctl_hw_acpi_wake, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "lps0", SYSCTL_DESCR("LPS0 _DSM handshake (1=enter, 0=exit)"),
	    sysctl_hw_acpi_lps0, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_STRING,
	    "slp_s0", SYSCTL_DESCR("SLP_S0 platform residency (LPIT counter)"),
	    sysctl_hw_acpi_slp_s0, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(NULL, 0, &snode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READWRITE, CTLTYPE_INT,
	    "pmcreqs", SYSCTL_DESCR("dump TGL PMC LPM requirements (_DSM func1)"),
	    sysctl_hw_acpi_pmcreqs, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	err = sysctl_createv(clog, 0, &rnode, &rnode,
	    CTLFLAG_PERMANENT, CTLTYPE_NODE,
	    "stat", SYSCTL_DESCR("ACPI statistics"),
	    NULL, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	if (err != 0)
		return;

	(void)sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_QUAD,
	    "gpe", SYSCTL_DESCR("Number of dispatched GPEs"),
	    NULL, 0, &AcpiGpeCount, sizeof(AcpiGpeCount),
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_QUAD,
	    "sci", SYSCTL_DESCR("Number of SCI interrupts"),
	    NULL, 0, &AcpiSciCount, sizeof(AcpiSciCount),
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_QUAD,
	    "fixed", SYSCTL_DESCR("Number of fixed events"),
	    sysctl_hw_acpi_fixedstats, 0, NULL, 0,
	    CTL_CREATE, CTL_EOL);

	(void)sysctl_createv(clog, 0, &rnode, NULL,
	    CTLFLAG_PERMANENT | CTLFLAG_READONLY, CTLTYPE_QUAD,
	    "method", SYSCTL_DESCR("Number of methods executed"),
	    NULL, 0, &AcpiMethodCount, sizeof(AcpiMethodCount),
	    CTL_CREATE, CTL_EOL);

	CTASSERT(sizeof(AcpiGpeCount) == sizeof(uint64_t));
	CTASSERT(sizeof(AcpiSciCount) == sizeof(uint64_t));
}

static int
sysctl_hw_acpi_fixedstats(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	uint64_t t;
	int err, i;

	for (i = t = 0; i < __arraycount(AcpiFixedEventCount); i++)
		t += AcpiFixedEventCount[i];

	node = *rnode;
	node.sysctl_data = &t;

	err = sysctl_lookup(SYSCTLFN_CALL(&node));

	if (err || newp == NULL)
		return err;

	return 0;
}

static int
sysctl_hw_acpi_sleepstate(SYSCTLFN_ARGS)
{
	struct acpi_softc *sc = acpi_softc;
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;

	node = *rnode;
	t = sc->sc_sleepstate;
	node.sysctl_data = &t;

	err = sysctl_lookup(SYSCTLFN_CALL(&node));

	if (err || newp == NULL)
		return err;

	if (t < ACPI_STATE_S0 || t > ACPI_STATE_S5)
		return EINVAL;

	acpi_enter_sleep_state(t);

	return 0;
}

static int
sysctl_hw_acpi_sleepstates(SYSCTLFN_ARGS)
{
	struct acpi_softc *sc = acpi_softc;
	struct sysctlnode node;
	char t[3 * 6 + 1];
	int err;

	if (acpi_softc == NULL)
		return ENOSYS;

	(void)memset(t, '\0', sizeof(t));

	(void)snprintf(t, sizeof(t), "%s%s%s%s%s%s",
	    ((sc->sc_sleepstates & __BIT(0)) != 0) ? "S0 " : "",
	    ((sc->sc_sleepstates & __BIT(1)) != 0) ? "S1 " : "",
	    ((sc->sc_sleepstates & __BIT(2)) != 0) ? "S2 " : "",
	    ((sc->sc_sleepstates & __BIT(3)) != 0) ? "S3 " : "",
	    ((sc->sc_sleepstates & __BIT(4)) != 0) ? "S4 " : "",
	    ((sc->sc_sleepstates & __BIT(5)) != 0) ? "S5 " : "");

	node = *rnode;
	node.sysctl_data = &t;

	err = sysctl_lookup(SYSCTLFN_CALL(&node));

	if (err || newp == NULL)
		return err;

	return 0;
}

/*
 * Tables.
 */
ACPI_PHYSICAL_ADDRESS
acpi_OsGetRootPointer(void)
{
	ACPI_PHYSICAL_ADDRESS PhysicalAddress;

	/*
	 * We let MD code handle this since there are multiple ways to do it:
	 *
	 *	IA-32: Use AcpiFindRootPointer() to locate the RSDP.
	 *
	 *	IA-64: Use the EFI.
	 */
	PhysicalAddress = acpi_md_OsGetRootPointer();

	if (acpi_root_pointer == 0)
		acpi_root_pointer = PhysicalAddress;

	return PhysicalAddress;
}

static ACPI_TABLE_HEADER *
acpi_map_rsdt(void)
{
	ACPI_PHYSICAL_ADDRESS paddr;
	ACPI_TABLE_RSDP *rsdp;

	paddr = AcpiOsGetRootPointer();

	if (paddr == 0)
		return NULL;

	rsdp = AcpiOsMapMemory(paddr, sizeof(ACPI_TABLE_RSDP));

	if (rsdp == NULL)
		return NULL;

	if (rsdp->Revision > 1 && rsdp->XsdtPhysicalAddress)
		paddr = rsdp->XsdtPhysicalAddress;
	else
		paddr = rsdp->RsdtPhysicalAddress;

	AcpiOsUnmapMemory(rsdp, sizeof(ACPI_TABLE_RSDP));

	return AcpiOsMapMemory(paddr, sizeof(ACPI_TABLE_HEADER));
}

/*
 * XXX: Refactor to be a generic function that unmaps tables.
 */
static void
acpi_unmap_rsdt(ACPI_TABLE_HEADER *rsdt)
{

	if (rsdt == NULL)
		return;

	AcpiOsUnmapMemory(rsdt, sizeof(ACPI_TABLE_HEADER));
}

/*
 * XXX: Refactor to be a generic function that maps tables.
 */
ACPI_STATUS
acpi_madt_map(void)
{
	ACPI_STATUS  rv;

	if (madt_header != NULL)
		return AE_ALREADY_EXISTS;

	rv = AcpiGetTable(ACPI_SIG_MADT, 1, &madt_header);

	if (ACPI_FAILURE(rv))
		return rv;

	return AE_OK;
}

void
acpi_madt_unmap(void)
{
	madt_header = NULL;
}

ACPI_STATUS
acpi_gtdt_map(void)
{
	ACPI_STATUS  rv;

	if (gtdt_header != NULL)
		return AE_ALREADY_EXISTS;

	rv = AcpiGetTable(ACPI_SIG_GTDT, 1, &gtdt_header);

	if (ACPI_FAILURE(rv))
		return rv;

	return AE_OK;
}

void
acpi_gtdt_unmap(void)
{
	gtdt_header = NULL;
}

/*
 * XXX: Refactor to be a generic function that walks tables.
 */
void
acpi_madt_walk(ACPI_STATUS (*func)(ACPI_SUBTABLE_HEADER *, void *), void *aux)
{
	ACPI_SUBTABLE_HEADER *hdrp;
	char *madtend, *where;

	madtend = (char *)madt_header + madt_header->Length;
	where = (char *)madt_header + sizeof (ACPI_TABLE_MADT);

	while (where < madtend) {

		hdrp = (ACPI_SUBTABLE_HEADER *)where;

		if (hdrp->Length == 0 || ACPI_FAILURE(func(hdrp, aux)))
			break;

		where += hdrp->Length;
	}
}

void
acpi_gtdt_walk(ACPI_STATUS (*func)(ACPI_GTDT_HEADER *, void *), void *aux)
{
	ACPI_GTDT_HEADER *hdrp;
	char *gtdtend, *where;

	gtdtend = (char *)gtdt_header + gtdt_header->Length;
	where = (char *)gtdt_header + sizeof (ACPI_TABLE_GTDT);

	while (where < gtdtend) {

		hdrp = (ACPI_GTDT_HEADER *)where;

		if (hdrp->Length == 0 || ACPI_FAILURE(func(hdrp, aux)))
			break;

		where += hdrp->Length;
	}
}

/*
 * Miscellaneous.
 */
static bool
acpi_is_scope(struct acpi_devnode *ad)
{
	int i;

	/*
	 * Return true if the node is a root scope.
	 */
	if (ad->ad_parent == NULL)
		return false;

	if (ad->ad_parent->ad_handle != ACPI_ROOT_OBJECT)
		return false;

	for (i = 0; i < __arraycount(acpi_scopes); i++) {

		if (acpi_scopes[i] == NULL)
			continue;

		if (ad->ad_handle == acpi_scopes[i])
			return true;
	}

	return false;
}

bool
acpi_device_present(ACPI_HANDLE handle)
{
	ACPI_STATUS rv;
	ACPI_INTEGER sta;

	rv = acpi_eval_integer(handle, "_STA", &sta);

	if (ACPI_FAILURE(rv)) {
		/* No _STA method -> must be there */
		return rv == AE_NOT_FOUND;
	}

	return (sta & ACPI_STA_OK) == ACPI_STA_OK;
}

/*
 * ACPIVERBOSE.
 */
void
acpi_load_verbose(void)
{

	if (acpi_verbose_loaded == 0)
		module_autoload("acpiverbose", MODULE_CLASS_MISC);
}

void
acpi_print_verbose_stub(struct acpi_softc *sc)
{

	acpi_load_verbose();

	if (acpi_verbose_loaded != 0)
		acpi_print_verbose(sc);
}

void
acpi_print_dev_stub(const char *pnpstr)
{

	acpi_load_verbose();

	if (acpi_verbose_loaded != 0)
		acpi_print_dev(pnpstr);
}

MALLOC_DECLARE(M_ACPI); /* XXX: ACPI_ACTIVATE_DEV should use kmem(9). */

/*
 * ACPI_ACTIVATE_DEV.
 */
static void
acpi_activate_device(ACPI_HANDLE handle, ACPI_DEVICE_INFO **di)
{

#ifndef ACPI_ACTIVATE_DEV
	return;
}
#else
	static const int valid = ACPI_VALID_HID;
	ACPI_DEVICE_INFO *newdi;
	ACPI_STATUS rv;


	/*
	 * If the device is valid and present,
	 * but not enabled, try to activate it.
	 */
	if (((*di)->Valid & valid) != valid)
		return;

	if (!acpi_device_present(handle))
		return;

	rv = acpi_allocate_resources(handle);

	if (ACPI_FAILURE(rv))
		goto fail;

	rv = AcpiGetObjectInfo(handle, &newdi);

	if (ACPI_FAILURE(rv))
		goto fail;

	ACPI_FREE(*di);
	*di = newdi;

	aprint_verbose_dev(acpi_softc->sc_dev,
	    "%s activated\n", (*di)->HardwareId.String);

	return;

fail:
	aprint_error_dev(acpi_softc->sc_dev, "failed to "
	    "activate %s\n", (*di)->HardwareId.String);
}

/*
 * XXX: This very incomplete.
 */
ACPI_STATUS
acpi_allocate_resources(ACPI_HANDLE handle)
{
	ACPI_BUFFER bufp, bufc, bufn;
	ACPI_RESOURCE *resp, *resc, *resn;
	ACPI_RESOURCE_IRQ *irq;
#if 0
	ACPI_RESOURCE_EXTENDED_IRQ *xirq;
#endif
	ACPI_STATUS rv;
	uint delta;

	rv = acpi_get(handle, &bufp, AcpiGetPossibleResources);
	if (ACPI_FAILURE(rv))
		goto out;
	rv = acpi_get(handle, &bufc, AcpiGetCurrentResources);
	if (ACPI_FAILURE(rv)) {
		goto out1;
	}

	bufn.Length = 1000;
	bufn.Pointer = resn = malloc(bufn.Length, M_ACPI, M_WAITOK);
	resp = bufp.Pointer;
	resc = bufc.Pointer;
	while (resc->Type != ACPI_RESOURCE_TYPE_END_TAG &&
	       resp->Type != ACPI_RESOURCE_TYPE_END_TAG) {
		while (resc->Type != resp->Type && resp->Type != ACPI_RESOURCE_TYPE_END_TAG)
			resp = ACPI_NEXT_RESOURCE(resp);
		if (resp->Type == ACPI_RESOURCE_TYPE_END_TAG)
			break;
		/* Found identical Id */
		resn->Type = resc->Type;
		switch (resc->Type) {
		case ACPI_RESOURCE_TYPE_IRQ:
			memcpy(&resn->Data, &resp->Data,
			       sizeof(ACPI_RESOURCE_IRQ));
			irq = (ACPI_RESOURCE_IRQ *)&resn->Data;
			irq->Interrupts[0] =
			    ((ACPI_RESOURCE_IRQ *)&resp->Data)->
			        Interrupts[irq->InterruptCount-1];
			irq->InterruptCount = 1;
			resn->Length = ACPI_RS_SIZE(ACPI_RESOURCE_IRQ);
			break;
		case ACPI_RESOURCE_TYPE_EXTENDED_IRQ:
			memcpy(&resn->Data, &resp->Data,
			       sizeof(ACPI_RESOURCE_EXTENDED_IRQ));
#if 0
			xirq = (ACPI_RESOURCE_EXTENDED_IRQ *)&resn->Data;
			/*
			 * XXX:	Not duplicating the interrupt logic above
			 *	because its not clear what it accomplishes.
			 */
			xirq->Interrupts[0] =
			    ((ACPI_RESOURCE_EXT_IRQ *)&resp->Data)->
			    Interrupts[irq->NumberOfInterrupts-1];
			xirq->NumberOfInterrupts = 1;
#endif
			resn->Length = ACPI_RS_SIZE(ACPI_RESOURCE_EXTENDED_IRQ);
			break;
		case ACPI_RESOURCE_TYPE_IO:
			memcpy(&resn->Data, &resp->Data,
			       sizeof(ACPI_RESOURCE_IO));
			resn->Length = resp->Length;
			break;
		default:
			aprint_error_dev(acpi_softc->sc_dev,
			    "%s: invalid type %u\n", __func__, resc->Type);
			rv = AE_BAD_DATA;
			goto out2;
		}
		resc = ACPI_NEXT_RESOURCE(resc);
		resn = ACPI_NEXT_RESOURCE(resn);
		resp = ACPI_NEXT_RESOURCE(resp);
		delta = (uint8_t *)resn - (uint8_t *)bufn.Pointer;
		if (delta >=
		    bufn.Length-ACPI_RS_SIZE(ACPI_RESOURCE_DATA)) {
			bufn.Length *= 2;
			bufn.Pointer = realloc(bufn.Pointer, bufn.Length,
					       M_ACPI, M_WAITOK);
			resn = (ACPI_RESOURCE *)((uint8_t *)bufn.Pointer +
			    delta);
		}
	}

	if (resc->Type != ACPI_RESOURCE_TYPE_END_TAG) {
		aprint_error_dev(acpi_softc->sc_dev,
		    "%s: resc not exhausted\n", __func__);
		rv = AE_BAD_DATA;
		goto out3;
	}

	resn->Type = ACPI_RESOURCE_TYPE_END_TAG;
	rv = AcpiSetCurrentResources(handle, &bufn);

	if (ACPI_FAILURE(rv))
		aprint_error_dev(acpi_softc->sc_dev, "%s: failed to set "
		    "resources: %s\n", __func__, AcpiFormatException(rv));

out3:
	free(bufn.Pointer, M_ACPI);
out2:
	ACPI_FREE(bufc.Pointer);
out1:
	ACPI_FREE(bufp.Pointer);
out:
	return rv;
}

#endif	/* ACPI_ACTIVATE_DEV */


/*
 * LISPBSD s2idle (freeze): reuse pmf per-device suspend/resume but SKIP the
 * storage + PCI-topology so a fault can still write a crash dump (and syslog),
 * and log every device by name as it suspends -- so a panic gives us both a
 * backtrace and the exact culprit driver in the msgbuf.  Skips the firmware
 * S3 transition (acpi_md_sleep), which never resumes on this platform.
 */
static bool
acpi_s2idle_keep(device_t dev, bool suspend_storage)
{
	const char *n = device_xname(dev);
	device_t ancestor;

	/* Quiesce the complete I2C subtree before its LPSS controller. */
	for (ancestor = dev; ancestor != NULL; ancestor = device_parent(ancestor)) {
		if (device_is_a(ancestor, "dwiic"))
			return false;
		if (device_is_a(ancestor, "nvme"))
			return !suspend_storage;
	}

	/* Test aid: freeze and wake without dropping the Wi-Fi association. */
	if (acpi_freeze_keep_net && strncmp(n, "iwx", 3) == 0)
		return true;

	/*
	 * s2idle: suspend ONLY the display stack (biggest power/heat draw,
	 * proven safe via drvctl).  Keep everything else running -- suspending
	 * low-level infrastructure (interrupt controllers, timers, buses) is
	 * unnecessary for s2idle and hard-resets the box on resume.
	 */
	if (strncmp(n, "i915drmkms", 10) == 0 ||
	    strncmp(n, "intelfb", 7) == 0 ||
	    strncmp(n, "wsdisplay", 9) == 0 ||
	    strncmp(n, "iwx", 3) == 0 ||
	    strncmp(n, "xhci", 4) == 0 ||
	    strncmp(n, "hpet", 4) == 0 ||
	    strncmp(n, "uhub", 4) == 0 ||
	    strncmp(n, "ugen", 4) == 0 ||
	    strncmp(n, "uhidev", 6) == 0 ||
	    strncmp(n, "audio", 5) == 0 ||
	    strncmp(n, "hdafg", 5) == 0 ||
	    strncmp(n, "hdaudio", 7) == 0 ||
	    strncmp(n, "spkr", 4) == 0 ||
	    strncmp(n, "midi", 4) == 0)
		return false;	/* do NOT keep -> allow suspend */

	return true;		/* keep alive */
}

/* ---- SLP_S0 platform low-power-idle residency (LPIT) ---- */
static ACPI_GENERIC_ADDRESS acpi_slp_s0_gas;
static uint64_t		acpi_slp_s0_freq;
static bool		acpi_slp_s0_ok;
static bool		acpi_slp_s0_probed;

static void
acpi_slp_s0_probe(void)
{
	ACPI_TABLE_HEADER *hdr;
	ACPI_STATUS rv;
	char *p, *end;

	if (acpi_slp_s0_probed)
		return;
	acpi_slp_s0_probed = true;

	rv = AcpiGetTable(ACPI_SIG_LPIT, 1, &hdr);
	if (ACPI_FAILURE(rv))
		return;

	p = (char *)hdr + sizeof(ACPI_TABLE_HEADER);
	end = (char *)hdr + hdr->Length;
	while (p + sizeof(ACPI_LPIT_HEADER) <= end) {
		ACPI_LPIT_HEADER *lh = (ACPI_LPIT_HEADER *)p;

		if (lh->Length < sizeof(ACPI_LPIT_HEADER) ||
		    p + lh->Length > end)
			break;
		if (lh->Type == ACPI_LPIT_TYPE_NATIVE_CSTATE &&
		    (lh->Flags & ACPI_LPIT_NO_COUNTER) == 0 &&
		    lh->Length >= sizeof(ACPI_LPIT_NATIVE)) {
			ACPI_LPIT_NATIVE *ln = (ACPI_LPIT_NATIVE *)p;

			if (ln->ResidencyCounter.SpaceId ==
			    ACPI_ADR_SPACE_SYSTEM_MEMORY) {
				acpi_slp_s0_gas = ln->ResidencyCounter;
				acpi_slp_s0_freq = ln->CounterFrequency;
				acpi_slp_s0_ok = true;
				break; /* SystemMemory = SLP_S0 (PMC) */
			}
		}
		p += lh->Length;
	}
}

static int
acpi_slp_s0_read(uint64_t *valp)
{
	ACPI_STATUS rv;
	UINT64 v = 0;
	UINT32 w = acpi_slp_s0_gas.BitWidth ? acpi_slp_s0_gas.BitWidth : 32;

	if (!acpi_slp_s0_ok)
		return ENODEV;

	switch (acpi_slp_s0_gas.SpaceId) {
	case ACPI_ADR_SPACE_SYSTEM_MEMORY:
		rv = AcpiOsReadMemory(acpi_slp_s0_gas.Address, &v, w);
		break;
	case ACPI_ADR_SPACE_SYSTEM_IO: {
		UINT32 v32 = 0;
		rv = AcpiOsReadPort(acpi_slp_s0_gas.Address, &v32, w);
		v = v32;
		break;
	}
	default:
		return ENODEV;
	}
	if (ACPI_FAILURE(rv))
		return EIO;
	*valp = v;
	return 0;
}

static int
sysctl_hw_acpi_slp_s0(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	char buf[160];
	uint64_t val = 0;

	acpi_slp_s0_probe();
	if (acpi_slp_s0_ok && acpi_slp_s0_read(&val) == 0)
		snprintf(buf, sizeof(buf),
		    "residency=%llu freq=%llu spaceid=%u addr=0x%llx width=%u",
		    (unsigned long long)val,
		    (unsigned long long)acpi_slp_s0_freq,
		    acpi_slp_s0_gas.SpaceId,
		    (unsigned long long)acpi_slp_s0_gas.Address,
		    acpi_slp_s0_gas.BitWidth);
	else
		snprintf(buf, sizeof(buf),
		    "unavailable (LPIT residency counter not found)");

	node = *rnode;
	node.sysctl_data = buf;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

/* ---- LPS0 / Low Power S0 Idle (Modern Standby) _DSM handshake ---- */
/* UUIDs stored in ACPI ToUUID() byte order. */
static const uint8_t acpi_lps0_uuid_intel[16] = {
	0xa0, 0x40, 0xeb, 0xc4, 0xd2, 0x6c, 0xe2, 0x11,
	0xbc, 0xfd, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66 };
static const uint8_t acpi_lps0_uuid_msft[16] = {
	0x56, 0x0d, 0xe0, 0x11, 0x64, 0xce, 0xce, 0x47,
	0x83, 0x7b, 0x1f, 0x89, 0x8f, 0x9a, 0xa4, 0x61 };

#define ACPI_LPS0_SCREEN_OFF	3
#define ACPI_LPS0_SCREEN_ON	4
#define ACPI_LPS0_ENTRY		5
#define ACPI_LPS0_EXIT		6
#define ACPI_LPS0_MS_ENTRY	7
#define ACPI_LPS0_MS_EXIT	8
#define ACPI_LPS0_MS_DISPLAY_ON	9

static ACPI_HANDLE	acpi_lps0_handle;
static void		acpi_lps0_probe(void);
static uint32_t		acpi_lps0_intel_mask;
static uint32_t		acpi_lps0_msft_mask;
static int		acpi_lps0_probed;

static ACPI_STATUS
acpi_lps0_find(ACPI_HANDLE h, uint32_t lvl, void *ctx, void **rv)
{
	acpi_lps0_handle = h;
	return AE_OK;
}

/*
 * Evaluate _DSM(uuid, rev, func, empty-package) on the LPS0 device.
 * For func 0 (query) returns the supported-function bitmask; other
 * functions are fire-and-forget notifications to the platform.
 */
static uint32_t
acpi_lps0_dsm(const uint8_t *uuid, int rev, int func, bool query)
{
	ACPI_OBJECT_LIST list;
	ACPI_OBJECT args[4];
	ACPI_BUFFER buf = { ACPI_ALLOCATE_BUFFER, NULL };
	ACPI_OBJECT *ret;
	uint32_t mask = 0;
	ACPI_STATUS rv;

	if (acpi_lps0_handle == NULL)
		return 0;

	args[0].Type = ACPI_TYPE_BUFFER;
	args[0].Buffer.Length = 16;
	args[0].Buffer.Pointer = __UNCONST(uuid);
	args[1].Type = ACPI_TYPE_INTEGER;
	args[1].Integer.Value = rev;
	args[2].Type = ACPI_TYPE_INTEGER;
	args[2].Integer.Value = func;
	args[3].Type = ACPI_TYPE_PACKAGE;
	args[3].Package.Count = 0;
	args[3].Package.Elements = NULL;
	list.Count = 4;
	list.Pointer = args;

	rv = AcpiEvaluateObject(acpi_lps0_handle, __UNCONST("_DSM"), &list,
	    query ? &buf : NULL);
	if (ACPI_FAILURE(rv) || (!query && acpi_sleep_trace))
		aprint_normal_dev(acpi_softc->sc_dev,
		    "LPS0: %s _DSM rev %d function %d: %s\n",
		    uuid == acpi_lps0_uuid_msft ? "Microsoft" : "Intel",
		    rev, func, AcpiFormatException(rv));
	if (ACPI_FAILURE(rv)) {
		if (buf.Pointer != NULL)
			ACPI_FREE(buf.Pointer);
		return 0;
	}

	if (query && buf.Pointer != NULL) {
		ret = buf.Pointer;
		if (ret->Type == ACPI_TYPE_BUFFER) {
			uint32_t i;
			for (i = 0; i < ret->Buffer.Length && i < 4; i++)
				mask |= (uint32_t)ret->Buffer.Pointer[i] <<
				    (i * 8);
		}
	}
	if (buf.Pointer != NULL)
		ACPI_FREE(buf.Pointer);
	return mask;
}

/* ---- Tiger Lake PMC low-power-mode REQUIREMENTS (_DSM func 1) ---- */
static const uint8_t acpi_pmc_uuid[16] = {
	0x2e, 0x51, 0xa6, 0x57, 0x79, 0x39, 0x9d, 0x4e,
	0x97, 0x08, 0xff, 0x13, 0xb2, 0x50, 0x89, 0x72
};

static void
acpi_pmc_reqs_dump(void)
{
	ACPI_OBJECT_LIST list;
	ACPI_OBJECT args[4];
	ACPI_BUFFER buf = { ACPI_ALLOCATE_BUFFER, NULL };
	ACPI_OBJECT *ret;
	ACPI_STATUS rv;

	/* Discover PNP0D80 here too: only the sleep entry path probed it. */
	acpi_lps0_probe();
	if (acpi_lps0_handle == NULL) {
		aprint_normal_dev(acpi_softc->sc_dev, "PMC reqs: no LPS0 handle\n");
		return;
	}
	args[0].Type = ACPI_TYPE_BUFFER;
	args[0].Buffer.Length = 16;
	args[0].Buffer.Pointer = __UNCONST(acpi_pmc_uuid);
	args[1].Type = ACPI_TYPE_INTEGER;
	args[1].Integer.Value = 0;
	args[2].Type = ACPI_TYPE_INTEGER;
	args[2].Integer.Value = 1;
	args[3].Type = ACPI_TYPE_PACKAGE;
	args[3].Package.Count = 0;
	args[3].Package.Elements = NULL;
	list.Count = 4;
	list.Pointer = args;

	rv = AcpiEvaluateObject(acpi_lps0_handle, __UNCONST("_DSM"), &list, &buf);
	if (ACPI_FAILURE(rv)) {
		aprint_normal_dev(acpi_softc->sc_dev,
		    "PMC reqs _DSM(func1): %s\n", AcpiFormatException(rv));
		if (buf.Pointer != NULL)
			ACPI_FREE(buf.Pointer);
		return;
	}
	ret = buf.Pointer;
	if (ret != NULL && ret->Type == ACPI_TYPE_BUFFER) {
		uint32_t i;
		aprint_normal_dev(acpi_softc->sc_dev,
		    "PMC reqs (%u bytes):\n", ret->Buffer.Length);
		for (i = 0; i + 4 <= ret->Buffer.Length; i += 4) {
			uint32_t w = (uint32_t)ret->Buffer.Pointer[i] |
			    ((uint32_t)ret->Buffer.Pointer[i + 1] << 8) |
			    ((uint32_t)ret->Buffer.Pointer[i + 2] << 16) |
			    ((uint32_t)ret->Buffer.Pointer[i + 3] << 24);
			aprint_normal("  req[%u]=0x%08x\n", i / 4, w);
		}
	} else {
		aprint_normal_dev(acpi_softc->sc_dev,
		    "PMC reqs: unexpected type %d\n",
		    ret != NULL ? ret->Type : -1);
	}
	if (buf.Pointer != NULL)
		ACPI_FREE(buf.Pointer);
}

static int
sysctl_hw_acpi_pmcreqs(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;
	t = 0;
	node = *rnode;
	node.sysctl_data = &t;
	err = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (err || newp == NULL)
		return err;
	if (t != 0)
		acpi_pmc_reqs_dump();
	return 0;
}

static void
acpi_lps0_dump_obj(ACPI_OBJECT *o, int depth)
{
	uint32_t j;
	if (o == NULL || depth > 6)
		return;
	switch (o->Type) {
	case ACPI_TYPE_INTEGER:
		aprint_normal("LPI:%*s int %llu\n", depth*2, "",
		    (unsigned long long)o->Integer.Value);
		break;
	case ACPI_TYPE_STRING:
		aprint_normal("LPI:%*s str '%s'\n", depth*2, "",
		    o->String.Pointer);
		break;
	case ACPI_TYPE_PACKAGE:
		aprint_normal("LPI:%*s pkg[%u]\n", depth*2, "",
		    o->Package.Count);
		for (j = 0; j < o->Package.Count; j++)
			acpi_lps0_dump_obj(&o->Package.Elements[j], depth+1);
		break;
	default:
		aprint_normal("LPI:%*s type %d\n", depth*2, "", o->Type);
		break;
	}
}

static void
acpi_lps0_dump_constraints(void)
{
	ACPI_OBJECT_LIST list;
	ACPI_OBJECT args[4];
	ACPI_BUFFER cb = { ACPI_ALLOCATE_BUFFER, NULL };

	if ((acpi_lps0_intel_mask & (1U << 1)) == 0 || !acpi_sleep_trace)
		return;
	args[0].Type = ACPI_TYPE_BUFFER;
	args[0].Buffer.Length = 16;
	args[0].Buffer.Pointer = __UNCONST(acpi_lps0_uuid_intel);
	args[1].Type = ACPI_TYPE_INTEGER;
	args[1].Integer.Value = 1;
	args[2].Type = ACPI_TYPE_INTEGER;
	args[2].Integer.Value = 1;		/* GET_DEVICE_CONSTRAINTS */
	args[3].Type = ACPI_TYPE_PACKAGE;
	args[3].Package.Count = 0;
	args[3].Package.Elements = NULL;
	list.Count = 4;
	list.Pointer = args;
	if (ACPI_SUCCESS(AcpiEvaluateObject(acpi_lps0_handle,
	    __UNCONST("_DSM"), &list, &cb)) && cb.Pointer != NULL) {
		aprint_normal_dev(acpi_softc->sc_dev, "LPI constraints:\n");
		acpi_lps0_dump_obj((ACPI_OBJECT *)cb.Pointer, 0);
	}
	if (cb.Pointer != NULL)
		ACPI_FREE(cb.Pointer);
}

static void
acpi_lps0_probe(void)
{
	char hid[] = "PNP0D80";

	if (acpi_lps0_probed)
		return;
	acpi_lps0_probed = 1;

	(void)AcpiGetDevices(hid, acpi_lps0_find, NULL, NULL);
	if (acpi_lps0_handle == NULL) {
		aprint_normal_dev(acpi_softc->sc_dev,
		    "LPS0: no PNP0D80 device found\n");
		return;
	}
	acpi_lps0_intel_mask = acpi_lps0_dsm(acpi_lps0_uuid_intel, 1, 0, true);
	acpi_lps0_msft_mask  = acpi_lps0_dsm(acpi_lps0_uuid_msft, 0, 0, true);
	aprint_normal_dev(acpi_softc->sc_dev,
	    "LPS0: found, intel_mask=0x%x msft_mask=0x%x\n",
	    acpi_lps0_intel_mask, acpi_lps0_msft_mask);
	acpi_lps0_dump_constraints();
}

static void
acpi_lps0_run(int func, int use_msft)
{
	const uint8_t *uuid = use_msft ?
	    acpi_lps0_uuid_msft : acpi_lps0_uuid_intel;
	int rev = use_msft ? 0 : 1;
	uint32_t mask = use_msft ?
	    acpi_lps0_msft_mask : acpi_lps0_intel_mask;

	if ((mask & (1U << func)) == 0)
		return;
	(void)acpi_lps0_dsm(uuid, rev, func, false);
}

static void
acpi_lps0_enter(void)
{
	acpi_lps0_probe();
	if (acpi_lps0_handle == NULL)
		return;

	/* Both UUIDs may contribute functions; acpi_lps0_run checks each bit. */
	acpi_lps0_run(ACPI_LPS0_SCREEN_OFF, 0);
	acpi_lps0_run(ACPI_LPS0_SCREEN_OFF, 1);
	acpi_lps0_run(ACPI_LPS0_MS_ENTRY, 1);
	acpi_lps0_run(ACPI_LPS0_ENTRY, 1);
	acpi_lps0_run(ACPI_LPS0_ENTRY, 0);
	aprint_normal_dev(acpi_softc->sc_dev,
	    "LPS0: entry notifications attempted\n");
}

static void
acpi_lps0_exit(void)
{
	if (acpi_lps0_handle == NULL)
		return;

	acpi_lps0_run(ACPI_LPS0_EXIT, 0);
	acpi_lps0_run(ACPI_LPS0_EXIT, 1);
	acpi_lps0_run(ACPI_LPS0_MS_DISPLAY_ON, 1);
	acpi_lps0_run(ACPI_LPS0_MS_EXIT, 1);
	acpi_lps0_run(ACPI_LPS0_SCREEN_ON, 1);
	acpi_lps0_run(ACPI_LPS0_SCREEN_ON, 0);
	aprint_normal_dev(acpi_softc->sc_dev,
	    "LPS0: exit notifications attempted\n");
}

/*
 * The ACPI coordinator is a system thread. Hold user LWPs at the kernel
 * boundary while ticks continue. Thaw only the suspensions we requested.
 */
#if defined(__x86_64__) || defined(__i386__)
#include <machine/cpufunc.h>
#include <sys/xcall.h>
static uint64_t
acpi_s0_rdmsr(u_int m)
{
	uint64_t value;

	return rdmsr_safe(m, &value) == 0 ? value : 0;
}

/*
 * C1/C3 auto-demotion: aggressive package auto-demote can keep the package out
 * of its deepest C-state during s2idle.  Linux's Tiger Lake PMC suspend path
 * clears these bits on every online CPU and restores them on resume.
 * MSR_PKG_CST_CONFIG_CONTROL (0xe2): bit15 = config lock (writes ignored when
 * set), bit26 = C1 auto-demote enable, bit25 = C3 auto-demote enable.
 */
#define MSR_PKG_CST_CONFIG_CONTROL	0xe2
#define PKG_CST_CFG_LOCK		(1ULL << 15)
#define NHM_C1_AUTO_DEMOTE		(1ULL << 26)
#define NHM_C3_AUTO_DEMOTE		(1ULL << 25)
static uint64_t acpi_cstcfg_saved[MAXCPUS];
static uint64_t acpi_cstcfg_readback[MAXCPUS];
static bool acpi_cstcfg_changed[MAXCPUS];
static void
acpi_cstcfg_xc(void *disable, void *unused __unused)
{
	const uint64_t mask = NHM_C1_AUTO_DEMOTE | NHM_C3_AUTO_DEMOTE;
	uint64_t v, target;
	u_int idx = cpu_index(curcpu());

	if (idx >= MAXCPUS)
		return;
	if (disable != NULL)
		acpi_cstcfg_changed[idx] = false;
	else if (!acpi_cstcfg_changed[idx])
		return;
	if (rdmsr_safe(MSR_PKG_CST_CONFIG_CONTROL, &v) != 0)
		return;
	/* CFG_LOCK covers the low 16 bits. Only touch the demotion bits. */
	target = v & ~mask;
	if (disable != NULL) {
		acpi_cstcfg_saved[idx] = v & mask;
		acpi_cstcfg_changed[idx] = target != v;
	} else {
		target |= acpi_cstcfg_saved[idx];
	}
	if (target != v)
		wrmsr(MSR_PKG_CST_CONFIG_CONTROL, target);
	if (acpi_sleep_trace)
		acpi_cstcfg_readback[idx] = acpi_s0_rdmsr(MSR_PKG_CST_CONFIG_CONTROL);
}
#define ACPI_S2IDLE_CSTCFG	1
#else
static uint64_t acpi_s0_rdmsr(u_int m) { (void)m; return 0; }
#endif

/* Only use the fixed Tiger Lake PMC offsets with the matching LPIT window. */
static bool
acpi_s0_has_pmc(void)
{
	return acpi_tgl_root != NULL && acpi_slp_s0_ok &&
	    acpi_slp_s0_gas.SpaceId == ACPI_ADR_SPACE_SYSTEM_MEMORY &&
	    acpi_slp_s0_gas.Address == 0xfe00193c;
}

static ACPI_STATUS
acpi_s0_pmc_read(UINT32 offset, UINT64 *value)
{
	if (!acpi_s0_has_pmc())
		return AE_NOT_FOUND;
	return AcpiOsReadMemory(0xfe000000 + offset, value, 32);
}

static int acpi_freeze_mode;	/* 0 = S3-style freeze, 1 = s0 freezer test */

static void
acpi_s0_freeze_userspace(bool freeze)
{
	struct proc *p;
	struct lwp *l;

	if (!freeze)
		atomic_inc_uint((volatile unsigned int *)&acpi_freeze_resumes);
	mutex_enter(&proc_lock);
	PROCLIST_FOREACH(p, &allproc) {
		mutex_enter(p->p_lock);
		if ((p->p_flag & PK_SYSTEM) != 0 ||
		    (freeze && (p->p_sflag & (PS_WCORE | PS_WEXIT)) != 0)) {
			mutex_exit(p->p_lock);
			continue;
		}
		LIST_FOREACH(l, &p->p_lwps, l_sibling) {
			if (l == curlwp)
				continue;
			lwp_lock(l);
			lwp_freeze(l, freeze);	/* unlocks l */
		}
		mutex_exit(p->p_lock);
	}
	mutex_exit(&proc_lock);
}

static void
acpi_s0_freeze_test(void)
{
	struct acpi_softc *sc = acpi_softc;
	uint64_t t0, t1, p9a, p9b, p10a, p10b, c7a = 0, c7b = 0, s0a = 0, s0b = 0, dt;
	int r0 = -1, r1 = -1;
	uint64_t pmc[6], latch[6];
	int live_ok[6], latch_ok[6];
	uint64_t latch_save = 0, etr3 = 0, tmp = 0;
	uint64_t rmode0[8], rmode1[8];
	int latch_armed = 0;
	int io_ok = 1;			/* all latch/resid accesses succeeded */
	unsigned pi;
	ACPI_STATISTICS st0, st1;
	ACPI_STATUS str0, str1;
	static const struct { uint32_t off; const char *nm; } ltrtab[] = {
		{ 0x1b50, "CUR_PLT" }, { 0x1b54, "CUR_ASLT" }, { 0x1b0c, "IGNORE" },
		{ 0x1b60, "SPA" }, { 0x1b64, "SPB" }, { 0x1b68, "SATA" },
		{ 0x1b6c, "GBE" }, { 0x1b70, "XHCI" }, { 0x1b78, "ME" },
		{ 0x1b7c, "EVA" }, { 0x1b80, "SPC" }, { 0x1b84, "AZ" },
		{ 0x1b8c, "LPSS" }, { 0x1b90, "CAM" }, { 0x1b94, "SPD" },
		{ 0x1b98, "SPE" }, { 0x1b9c, "ESPI" }, { 0x1ba0, "SCC" },
		{ 0x1ba4, "ISH" }, { 0x1bf0, "CNV" }, { 0x1bf4, "EMMC" },
		{ 0x1bf8, "UFSX2" }, { 0x1c04, "THC0" }, { 0x1c08, "THC1" },
	};
	uint64_t ltrv[24];
	unsigned li;
	uint64_t ltr_ign_save = 0;
	int ltr_ign_done = 0;

	if (sc == NULL)
		return;
	aprint_normal_dev(sc->sc_dev,
	    "s0freeze: begin (freeze userspace, no dev changes, ticks on)\n");

	acpi_slp_s0_probe();

#if NWSDISPLAY > 0
	if (acpi_freeze_mode == 1)
		(void)wsdisplay_handlex(0);
#endif

	acpi_s0_freeze_userspace(true);
	kpause("s0qui", false, MAX(1, hz), NULL);	/* settle to LSSUSPENDED */

	/*
	 * Astra: arm the PMC LPM status latch to capture on C10 entry (not on
	 * a not-yet-reached S0ix substate).  Save the current latch select at
	 * 0xfe001c34, clear bit31 (=> C10 trigger), and clear the previous
	 * capture via ETR3 (0xfe001048) bit28.  Restore the select afterward.
	 */
	if (ACPI_SUCCESS(acpi_s0_pmc_read(0x1c34, &latch_save))) {
		tmp = latch_save & ~(1U << 31);
		if (ACPI_SUCCESS(AcpiOsWriteMemory(0xfe001c34, tmp, 32)))
			latch_armed = 1;
	}
	if (latch_armed && ACPI_SUCCESS(acpi_s0_pmc_read(0x1048, &etr3)))
		(void)AcpiOsWriteMemory(0xfe001048, etr3 | (1U << 28), 32);

	/* per-mode residency (8 modes) before the hold */
	for (pi = 0; pi < 8; pi++) {
		UINT64 v = 0;
		if (ACPI_FAILURE(acpi_s0_pmc_read(0x1c80 + pi * 4, &v)))
			io_ok = 0;
		rmode0[pi] = v;
	}
	/* SCI/GPE dispatch counters before the hold (Astra: pending-wake check) */
	memset(&st0, 0, sizeof(st0));
	str0 = AcpiGetStatistics(&st0);

	/*
	 * mode 3: ignore ALL per-IP LTRs (Intel S0ixSelftestTool remedy) to test
	 * whether any latency-tolerance report is gating S0ix.  LTR_IGNORE @0x1b0c,
	 * low 23 bits = TGL_NUM_IP_IGN_ALLOWED.  Saved and restored below.
	 */
	if (acpi_freeze_mode == 3) {
		if (ACPI_SUCCESS(acpi_s0_pmc_read(0x1b0c, &ltr_ign_save)) &&
		    ACPI_SUCCESS(AcpiOsWriteMemory(0xfe001b0c,
		    ltr_ign_save | 0x007fffff, 32)))
			ltr_ign_done = 1;
	}

	t0 = acpi_s0_rdmsr(0x10);	/* IA32_TSC */
	p9a = acpi_s0_rdmsr(0x631); p10a = acpi_s0_rdmsr(0x632);
	c7a = acpi_s0_rdmsr(0x3fe);
	r0 = acpi_slp_s0_read(&s0a);

	kpause("s0hold", false, MAX(1, hz * 10), NULL);	/* 10s hold, ticks on */

	t1 = acpi_s0_rdmsr(0x10);
	p9b = acpi_s0_rdmsr(0x631); p10b = acpi_s0_rdmsr(0x632);
	c7b = acpi_s0_rdmsr(0x3fe);
	r1 = acpi_slp_s0_read(&s0b);
	/* LIVE status (0xfe001c5c) -- taken while this CPU is awake */
	for (pi = 0; pi < 6; pi++) {
		UINT64 v = 0;
		ACPI_STATUS ls = acpi_s0_pmc_read(0x1c5c + pi * 4, &v);
		pmc[pi] = v;
		live_ok[pi] = ACPI_SUCCESS(ls);
	}
	/* LATCHED status (0xfe001c3c) -- captured at C10 entry during the hold */
	for (pi = 0; pi < 6; pi++) {
		UINT64 v = 0;
		ACPI_STATUS ls = acpi_s0_pmc_read(0x1c3c + pi * 4, &v);
		latch[pi] = v;
		latch_ok[pi] = ACPI_SUCCESS(ls);
	}
	/* per-mode residency (8 modes) after the hold */
	for (pi = 0; pi < 8; pi++) {
		UINT64 v = 0;
		if (ACPI_FAILURE(acpi_s0_pmc_read(0x1c80 + pi * 4, &v)))
			io_ok = 0;
		rmode1[pi] = v;
	}
	/* SCI/GPE dispatch counters after the hold */
	memset(&st1, 0, sizeof(st1));
	str1 = AcpiGetStatistics(&st1);
	/* LTR snapshot (devices quiesced, before restore) */
	for (li = 0; li < __arraycount(ltrtab); li++) {
		UINT64 v = 0;
		if (ACPI_FAILURE(acpi_s0_pmc_read(ltrtab[li].off, &v)))
			io_ok = 0;
		ltrv[li] = v;
	}
	/* restore the latch select */
	if (latch_armed &&
	    ACPI_FAILURE(AcpiOsWriteMemory(0xfe001c34, latch_save, 32)))
		io_ok = 0;
	/* restore the LTR ignore mask */
	if (ltr_ign_done &&
	    ACPI_FAILURE(AcpiOsWriteMemory(0xfe001b0c, ltr_ign_save, 32)))
		io_ok = 0;

	acpi_s0_freeze_userspace(false);

#if NWSDISPLAY > 0
	if (acpi_freeze_mode == 1)
		wsdisplay_handlex(1);
#endif

	dt = t1 - t0;
	if (dt == 0)
		dt = 1;
	aprint_normal_dev(sc->sc_dev,
	    "s0freeze: done tsc=%ju c7core~%ju%% pc9=%ju%% pc10=%ju%% slp_s0=%s a=%ju b=%ju d=%ju\n",
	    (uintmax_t)dt,
	    (uintmax_t)((c7b - c7a) * 100 / dt),
	    (uintmax_t)((p9b - p9a) * 100 / dt),
	    (uintmax_t)((p10b - p10a) * 100 / dt),
	    (r0 == 0 && r1 == 0) ? "ok" : "UNAVAIL",
	    (uintmax_t)s0a, (uintmax_t)s0b,
	    (uintmax_t)((uint32_t)(s0b - s0a)));
	aprint_normal_dev(sc->sc_dev,
	    "s0freeze: PMC live   %08x %08x %08x %08x %08x %08x (ok %d%d%d%d%d%d)\n",
	    (uint32_t)pmc[0], (uint32_t)pmc[1], (uint32_t)pmc[2],
	    (uint32_t)pmc[3], (uint32_t)pmc[4], (uint32_t)pmc[5],
	    live_ok[0], live_ok[1], live_ok[2], live_ok[3], live_ok[4], live_ok[5]);
	aprint_normal_dev(sc->sc_dev,
	    "s0freeze: PMC latch  %08x %08x %08x %08x %08x %08x (ok %d%d%d%d%d%d armed=%d en=%08x->%08x etr3=%08x)\n",
	    (uint32_t)latch[0], (uint32_t)latch[1], (uint32_t)latch[2],
	    (uint32_t)latch[3], (uint32_t)latch[4], (uint32_t)latch[5],
	    latch_ok[0], latch_ok[1], latch_ok[2], latch_ok[3], latch_ok[4],
	    latch_ok[5], latch_armed, (uint32_t)latch_save, (uint32_t)tmp,
	    (uint32_t)etr3);
	aprint_normal_dev(sc->sc_dev,
	    "s0freeze: mode resid d %08x %08x %08x %08x %08x %08x %08x %08x (io_ok=%d)\n",
	    (uint32_t)(rmode1[0] - rmode0[0]), (uint32_t)(rmode1[1] - rmode0[1]),
	    (uint32_t)(rmode1[2] - rmode0[2]), (uint32_t)(rmode1[3] - rmode0[3]),
	    (uint32_t)(rmode1[4] - rmode0[4]), (uint32_t)(rmode1[5] - rmode0[5]),
	    (uint32_t)(rmode1[6] - rmode0[6]), (uint32_t)(rmode1[7] - rmode0[7]),
	    io_ok);
	/* SCI/GPE dispatch deltas during the hold (pending-wake evidence) */
	if (ACPI_SUCCESS(str0) && ACPI_SUCCESS(str1))
		aprint_normal_dev(sc->sc_dev,
		    "s0freeze: SCI d=%u GPE d=%u (sci %u->%u gpe %u->%u)\n",
		    st1.SciCount - st0.SciCount, st1.GpeCount - st0.GpeCount,
		    st0.SciCount, st1.SciCount, st0.GpeCount, st1.GpeCount);
	else
		aprint_normal_dev(sc->sc_dev, "s0freeze: SCI/GPE stats UNAVAIL\n");
	if (ltr_ign_done)
		aprint_normal_dev(sc->sc_dev,
		    "s0freeze: LTR_IGNORE forced 0x7fffff (was %08x)\n",
		    (uint32_t)ltr_ign_save);
	/* LTR snapshot: raw per-agent (value bits[9:0], scale [12:10], req bit15
	 * snoop / bit31 nonsnoop).  A req bit set with a small value blocks S0ix. */
	for (li = 0; li < __arraycount(ltrtab); li += 6)
		aprint_normal_dev(sc->sc_dev,
		    "s0freeze: LTR %s=%08x %s=%08x %s=%08x %s=%08x %s=%08x %s=%08x\n",
		    ltrtab[li].nm, (uint32_t)ltrv[li],
		    li + 1 < __arraycount(ltrtab) ? ltrtab[li+1].nm : "-",
		    li + 1 < __arraycount(ltrtab) ? (uint32_t)ltrv[li+1] : 0,
		    li + 2 < __arraycount(ltrtab) ? ltrtab[li+2].nm : "-",
		    li + 2 < __arraycount(ltrtab) ? (uint32_t)ltrv[li+2] : 0,
		    li + 3 < __arraycount(ltrtab) ? ltrtab[li+3].nm : "-",
		    li + 3 < __arraycount(ltrtab) ? (uint32_t)ltrv[li+3] : 0,
		    li + 4 < __arraycount(ltrtab) ? ltrtab[li+4].nm : "-",
		    li + 4 < __arraycount(ltrtab) ? (uint32_t)ltrv[li+4] : 0,
		    li + 5 < __arraycount(ltrtab) ? ltrtab[li+5].nm : "-",
		    li + 5 < __arraycount(ltrtab) ? (uint32_t)ltrv[li+5] : 0);
}

/* Both sysctls share a single worker and a single outstanding request. */
static int
acpi_freeze_request(int mode)
{
	int error = 0;

	mutex_enter(&acpi_freeze_mtx);
	if (acpi_freeze_busy) {
		error = EBUSY;
		goto out;
	}
	if (!acpi_freeze_thread_started) {
		error = kthread_create(PRI_NONE, KTHREAD_MPSAFE, NULL,
		    acpi_freeze_thread, NULL, NULL, "s2idle");
		if (error)
			goto out;
		acpi_freeze_thread_started = 1;
	}
	acpi_freeze_mode = mode;
	/* Latch lid/button events even before the worker gets scheduled. */
	acpi_freeze_wake = false;
	acpi_freeze_busy = 1;
	acpi_freeze_req = 1;
	cv_signal(&acpi_freeze_cv);
out:
	mutex_exit(&acpi_freeze_mtx);
	return error;
}

static int
sysctl_hw_acpi_s0freeze(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;
	t = 0;
	node = *rnode;
	node.sysctl_data = &t;
	err = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (err || newp == NULL)
		return err;
	return t != 0 ? acpi_freeze_request(t) : 0;
}

/*
 * Apply ACPI device-state methods and target-state resource references after
 * driver quiescence.  acpi_power_set(D3) enables _PR3 resources, releases the
 * previous state's references and invokes _PS3; it does not imply D3cold.
 * Entries flagged ADRPWR_COLD go to D3cold instead: every power-resource
 * reference of the device is released, so a resource shared by several
 * functions (the TCSS D3C of the Thunderbolt DMA engines and the USB-C
 * xHCI) goes _OFF with the last of them.  D3cold resets the PCI function
 * (BARs, MSI, PMCSR; the firmware's TCOF loops until the vendor ID reads
 * all-ones), so the configuration space is captured before and restored
 * after the resource comes back.  Restore resources before resuming
 * drivers.  Storage is excluded.
 */
#ifndef ACPI_STATE_D3_COLD
#define ACPI_STATE_D3_COLD	4	/* acpi_power.c: _PS3 + release every resource */
#endif

struct acpi_adr_pwr {
	uint32_t		ap_adr;		/* PCI _ADR */
	int			ap_flags;
#define ADRPWR_COLD		0x01		/* D3cold instead of D3hot */
#define ADRPWR_NODRIVER		0x02		/* only with the driver absent or suspended and no device bound */
#define ADRPWR_NOPS3		0x04		/* cold without _PS3 (idle_d3_exp bit 0 runs it anyway) */
#define ADRPWR_UNBOUND		0x08		/* only with no driver attached, active or suspended */
	ACPI_HANDLE		ap_changed;	/* set while moved away from D0 */
	int			ap_previous;
	/*
	 * LISPBSD: what the last request did to this entry, so a request can
	 * be retried (only the entries not yet off) and the policy can report
	 * what is actually off rather than what was asked for.
	 */
	int			ap_state;
#define ADRPWR_ON		0		/* not requested, or restored */
#define ADRPWR_APPLIED		1		/* moved off by us (ap_changed) */
#define ADRPWR_ALREADY		2		/* was already in the target state */
#define ADRPWR_ABSENT		3		/* not in the namespace */
#define ADRPWR_SKIPPED		4		/* driver active or device bound */
#define ADRPWR_FAILED		5		/* power state not read or not set */
#define ADRPWR_BOUND		6		/* left on for its driver (ADRPWR_UNBOUND) */
	bool			ap_saved;	/* ap_conf holds the config space */
	pci_chipset_tag_t	ap_pc;
	pcitag_t		ap_tag;
	pcireg_t		ap_id;		/* function whose config was saved */
	struct pci_conf_state	ap_conf;
};

/*
 * Move the ACPI devices in the TABLE (by _ADR) to STATE, remembering what
 * changed so that a later call with ACPI_STATE_D0 restores exactly those.
 * Devices already in STATE are left alone and not restored.
 */
/*
 * hw.acpi.sleep.idle_d3_exp: experiment bits.
 *   1: run _PS3 on ADRPWR_NOPS3 entries after all.  The Thunderbolt root
 *      ports' _PS3 arms hot-plug/PME SCI on the port (config 0xd8 bits
 *      30/31) right before it goes cold; it made no difference to the idle
 *      residency (kernel 162 bisect) and an armed wake SCI on a cold port
 *      is a wake source during s2idle, so by default it is skipped
 *      (acpi_power_set_flags ACPI_POWER_NOPS3).
 *   2: do not write PMCSR D3hot before the cold-off.
 *   4: ignore ADRPWR_NODRIVER (the TCSS xHCI goes cold with its driver
 *      attached and suspended: the power-loss-aware xhci_resume experiment).
 */
static void
acpi_adr_power(struct acpi_softc *sc, const char *what,
    struct acpi_adr_pwr *table, unsigned n, int state)
{
	struct acpi_devnode *ad;
	struct acpi_adr_pwr *ap;
	unsigned i;
	int old, target;
	pcireg_t id, mpc;
	bool ok, nops3;

	if (acpi_tgl_root == NULL)
		return;
	if (state == ACPI_STATE_D0) {
		for (i = 0; i < n; i++) {
			ap = &table[i];
			if (ap->ap_changed == NULL) {
				ap->ap_state = ADRPWR_ON;
				continue;
			}
			ok = acpi_power_set(ap->ap_changed, ap->ap_previous);
			if (!ok || acpi_sleep_trace)
				aprint_normal_dev(sc->sc_dev,
				    "%s: restore adr=0x%x D%d -> %d\n", what,
				    ap->ap_adr, ap->ap_previous, (int)ok);
			if (!ok) {
				ap->ap_state = ADRPWR_FAILED;
				continue;
			}
			if (ap->ap_saved) {
				id = pci_conf_read(ap->ap_pc, ap->ap_tag,
				    PCI_ID_REG);
				if (id != ap->ap_id) {
					aprint_error_dev(sc->sc_dev,
					    "%s: adr=0x%x ID 0x%x after D0, "
					    "expected 0x%x, config not restored\n",
					    what, ap->ap_adr, id, ap->ap_id);
					ap->ap_state = ADRPWR_FAILED;
					continue;
				} else {
					struct acpi_devnode *rad;
					device_t rdv;

					(void)pci_set_powerstate(ap->ap_pc,
					    ap->ap_tag, PCI_PMCSR_STATE_D0);
					pci_conf_restore(ap->ap_pc, ap->ap_tag,
					    &ap->ap_conf);
					/*
					 * The function was reset by the power
					 * loss; its driver's resume cannot tell
					 * (Tiger Lake xHCI: CRS reports success
					 * without RSS or SRE on a fresh
					 * controller), so say so explicitly.
					 */
					rad = acpi_match_node(ap->ap_changed);
					rdv = rad != NULL ?
					    acpi_pcidev_find_dev(rad) : NULL;
					if (rdv != NULL)
						prop_dictionary_set_bool(
						    device_properties(rdv),
						    "lispbsd-power-lost", true);
				}
				ap->ap_saved = false;
			}
			ap->ap_changed = NULL;
			ap->ap_state = ADRPWR_ON;
		}
		return;
	}

	/*
	 * LISPBSD: a repeated request retries only what is not off yet.  An
	 * entry already moved keeps its saved configuration and previous
	 * state (resetting them lost both, and a device skipped while
	 * populated was never tried again after its device went away).
	 */
	for (i = 0; i < n; i++) {
		if (table[i].ap_changed != NULL)
			continue;
		table[i].ap_saved = false;
		table[i].ap_state = ADRPWR_ABSENT;
	}

	SIMPLEQ_FOREACH(ad, &acpi_tgl_root->ad_child_head, ad_child_list) {
		if (ad->ad_devinfo->Type != ACPI_TYPE_DEVICE ||
		    (ad->ad_devinfo->Valid & ACPI_VALID_ADR) == 0)
			continue;
		for (i = 0; i < n; i++) {
			ap = &table[i];
			if (ad->ad_devinfo->Address != ap->ap_adr)
				continue;
			target = (ap->ap_flags & ADRPWR_COLD) ?
			    ACPI_STATE_D3_COLD : state;
			if (ap->ap_changed != NULL &&
			    (ap->ap_changed != ad->ad_handle ||
			    ap->ap_state == ADRPWR_APPLIED))
				break;
			if (ap->ap_flags & ADRPWR_UNBOUND) {
				device_t gdv = acpi_pcidev_find_dev(ad);

				if (gdv != NULL) {
					if (acpi_sleep_trace)
						aprint_normal_dev(sc->sc_dev,
						    "%s: adr=0x%x has %s, "
						    "skipped\n", what,
						    ap->ap_adr,
						    device_xname(gdv));
					ap->ap_state = ap->ap_changed != NULL ?
					    ADRPWR_SKIPPED : ADRPWR_BOUND;
					break;
				}
			}
			if ((ap->ap_flags & ADRPWR_NODRIVER) &&
			    (acpi_idle_d3_exp & 4) == 0) {
				device_t gdv = acpi_pcidev_find_dev(ad);
				bool populated = false;

				if (gdv != NULL)
					(void)prop_dictionary_get_bool(
					    device_properties(gdv),
					    "lispbsd-usb-populated",
					    &populated);
				/*
				 * The power loss resets the function: only
				 * with its driver suspended (cold recovery
				 * restarts an empty controller on resume) or
				 * absent, and never with a device bound.
				 */
				if (gdv != NULL &&
				    (device_is_active(gdv) || populated)) {
					if (acpi_sleep_trace)
						aprint_normal_dev(sc->sc_dev,
						    "%s: adr=0x%x %s is %s, "
						    "skipped\n", what,
						    ap->ap_adr,
						    device_xname(gdv),
						    populated ? "populated" :
						    "active");
					ap->ap_state = ADRPWR_SKIPPED;
					break;
				}
			}
			/* Retry only after checking for new drivers and devices. */
			if (ap->ap_changed != NULL)
				goto apply;
			/* Do not power up devices on resume that were already off. */
			old = ACPI_STATE_ERROR;
			if (!acpi_power_get(ad->ad_handle, &old) ||
			    old == target) {
				if (old != target || acpi_sleep_trace)
					aprint_normal_dev(sc->sc_dev,
					    "%s: ACPI adr=0x%x current=%d "
					    "skipped\n", what, ap->ap_adr, old);
				ap->ap_state = old == target ? ADRPWR_ALREADY :
				    ADRPWR_FAILED;
				break;
			}
			/*
			 * D3cold resets the function: keep its configuration
			 * space and put it in D3hot first, as the PCI bus
			 * driver does for the functions it suspends.
			 */
			if ((ap->ap_flags & ADRPWR_COLD) &&
			    ad->ad_pciinfo != NULL) {
				ap->ap_pc = ad->ad_pciinfo->ap_pc;
				ap->ap_tag = pci_make_tag(ap->ap_pc,
				    ad->ad_pciinfo->ap_bus,
				    ad->ad_pciinfo->ap_device,
				    ad->ad_pciinfo->ap_function);
				id = pci_conf_read(ap->ap_pc, ap->ap_tag,
				    PCI_ID_REG);
				if (id != 0xffffffff && id != 0) {
					ap->ap_id = id;
					pci_conf_capture(ap->ap_pc, ap->ap_tag,
					    &ap->ap_conf);
					ap->ap_saved = true;
					mpc = pci_conf_read(ap->ap_pc,
					    ap->ap_tag, 0xd8);
					aprint_normal_dev(sc->sc_dev,
					    "%s: adr=0x%x config 0xd8 = 0x%x "
					    "before the cold-off\n", what,
					    ap->ap_adr, mpc);
					if ((acpi_idle_d3_exp & 2) == 0)
						(void)pci_set_powerstate(
						    ap->ap_pc, ap->ap_tag,
						    PCI_PMCSR_STATE_D3);
				}
			}
			/* Retain the old state even if a resource operation fails partway. */
			ap->ap_changed = ad->ad_handle;
			ap->ap_previous = old;
apply:
			nops3 = target == ACPI_STATE_D3_COLD &&
			    (ap->ap_flags & ADRPWR_NOPS3) != 0 &&
			    (acpi_idle_d3_exp & 1) == 0;
			ok = nops3 ? acpi_power_set_flags(ad->ad_handle, target,
			    ACPI_POWER_NOPS3) : acpi_power_set(ad->ad_handle,
			    target);
			if (!ok || acpi_sleep_trace)
				aprint_normal_dev(sc->sc_dev,
				    "%s: acpi_power_set adr=0x%x D%d%s%s -> "
				    "%d\n", what, ap->ap_adr,
				    target == ACPI_STATE_D3_COLD ? 3 : target,
				    target == ACPI_STATE_D3_COLD ? "cold" : "",
				    nops3 ? " (no _PS3)" : "", (int)ok);
			ap->ap_state = ok ? ADRPWR_APPLIED : ADRPWR_FAILED;
			break;
		}
	}
}

/*
 * The LPS0 "mode 0" PMC requirements (w1.22 LPSS_PG, w2.8 IS_D3) need the
 * power resources of these functions off, not merely D3hot, hence D3cold
 * for the driverless IPs and the Thunderbolt DMA engines.  The I2C
 * controllers (dwiic) and the PCH xHCI keep their drivers' D3hot: the
 * xHCI's internal devices (Bluetooth, camera, fingerprint) would not
 * survive a controller reset.
 */
static void
acpi_s2idle_powerdown(struct acpi_softc *sc, int state)
{
	static struct acpi_adr_pwr table[] = {
		{ .ap_adr = 0x00150000 },	/* LPSS I2C0 -> LPSS_PG (w1.22, mode0 REQUIRED) */
		{ .ap_adr = 0x00150003 },	/* LPSS I2C3 -> LPSS_PG */
		{ .ap_adr = 0x00050000, .ap_flags = ADRPWR_COLD }, /* IPU / image sensor -> IS_D3 (w2.8, mode0 REQUIRED) */
		{ .ap_adr = 0x00120000, .ap_flags = ADRPWR_COLD | ADRPWR_UNBOUND }, /* ISH (sensor hub): ish(4) keeps it in D0 */
		{ .ap_adr = 0x00140000 },	/* xHCI (USB2) */
		{ .ap_adr = 0x000d0000, .ap_flags = ADRPWR_COLD | ADRPWR_NODRIVER }, /* TCSS xHCI: cold when empty (its driver is suspended by the freeze) */
		{ .ap_adr = 0x00160000, .ap_flags = ADRPWR_COLD }, /* HECI / CSME */
		{ .ap_adr = 0x00080000, .ap_flags = ADRPWR_COLD }, /* GNA */
		{ .ap_adr = 0x000d0002, .ap_flags = ADRPWR_COLD }, /* Thunderbolt DMA 1 */
		{ .ap_adr = 0x000d0003, .ap_flags = ADRPWR_COLD }, /* Thunderbolt DMA 2 */
		{ .ap_adr = 0x00070000, .ap_flags = ADRPWR_COLD | ADRPWR_NOPS3 }, /* Thunderbolt PCIe root port 1 (holds D3C/TBT0) */
		{ .ap_adr = 0x00070002, .ap_flags = ADRPWR_COLD | ADRPWR_NOPS3 }, /* Thunderbolt PCIe root port 2 (holds D3C/TBT1) */
	};

	acpi_adr_power(sc, "s2idle", table, __arraycount(table), state);
	if (state == ACPI_STATE_D0) {
		/* Retry once after all other consumers have restored their rails. */
		for (unsigned i = 0; i < __arraycount(table); i++) {
			if (table[i].ap_changed == NULL)
				continue;
			acpi_adr_power(sc, "s2idle", &table[i], 1, state);
			/* A PCI snapshot is valid only for this suspend cycle. */
			table[i].ap_changed = NULL;
			table[i].ap_saved = false;
		}
	}
}

/*
 * LISPBSD: the platform IPs NetBSD has no driver for stay in D0 with their
 * power resources on while the machine runs.  hw.acpi.sleep.idle_d3 powers
 * them down while awake; rc.local sets it at boot.
 *
 * The TCSS functions are a separate group, hw.acpi.sleep.tcss_d3, driven by
 * /usr/local/bin/usb: the USB-C host (TXHC, 0:13:0), the Thunderbolt DMA
 * engines and the Thunderbolt PCIe root ports all hold the TCSS D3C
 * resource, which goes _OFF (TCOF: IOM D3cold entry, the package can reach
 * TC10/PC10) only when every one of them has released it.  With the DMA
 * resources on, an idle package spends about half its time in PC3 instead
 * of PC10.  usb suspends xhci0 before setting tcss_d3 (a merely halted
 * controller leaves the TCSS at PC9 after the cold-off, a suspended one lets
 * the package reach PC10).  The two used to be one switch, so turning USB-C
 * on also woke the camera, sensor hub, CSME and GNA.
 *
 * Writing 1 again retries what is not off yet (a populated TXHC is skipped,
 * and after its device is unplugged the next write takes it);
 * <name>_pending counts the entries requested off that are not off.
 */
static struct acpi_adr_pwr acpi_idle_table[] = {
	{ .ap_adr = 0x00050000, .ap_flags = ADRPWR_COLD }, /* IPU / image sensor */
	{ .ap_adr = 0x00120000, .ap_flags = ADRPWR_COLD | ADRPWR_UNBOUND }, /* ISH (sensor hub) */
	{ .ap_adr = 0x00160000, .ap_flags = ADRPWR_COLD }, /* HECI / CSME */
	{ .ap_adr = 0x00080000, .ap_flags = ADRPWR_COLD }, /* GNA */
};

static struct acpi_adr_pwr acpi_tcss_table[] = {
	{ .ap_adr = 0x000d0002, .ap_flags = ADRPWR_COLD }, /* Thunderbolt DMA 1 */
	{ .ap_adr = 0x000d0003, .ap_flags = ADRPWR_COLD }, /* Thunderbolt DMA 2 */
	{ .ap_adr = 0x000d0000, .ap_flags = ADRPWR_COLD | ADRPWR_NODRIVER }, /* TCSS xHCI */
	/*
	 * The Thunderbolt PCIe root ports (TRP0/TRP2, ppb drivers, nothing
	 * behind them) list D3C and TBT0/TBT1 in _PR0 too; D3C only goes _OFF
	 * once they have released it as well (kernel 159: everything else
	 * cold, TXHC still visible).
	 */
	{ .ap_adr = 0x00070000, .ap_flags = ADRPWR_COLD | ADRPWR_NOPS3 }, /* Thunderbolt PCIe root port 1 */
	{ .ap_adr = 0x00070002, .ap_flags = ADRPWR_COLD | ADRPWR_NOPS3 }, /* Thunderbolt PCIe root port 2 */
};

static int acpi_tcss_d3;
static struct acpi_adr_group acpi_idle_group = {
	"idle_d3", acpi_idle_table, __arraycount(acpi_idle_table), &acpi_idle_d3
};
static struct acpi_adr_group acpi_tcss_group = {
	"tcss_d3", acpi_tcss_table, __arraycount(acpi_tcss_table), &acpi_tcss_d3
};

/* Entries requested off that are not off. */
static int
acpi_adr_group_pending(const struct acpi_adr_group *ag)
{
	unsigned i;
	int pending = 0;

	if (*ag->ag_requested == 0)
		return 0;
	for (i = 0; i < ag->ag_n; i++)
		switch (ag->ag_table[i].ap_state) {
		case ADRPWR_APPLIED:
		case ADRPWR_ALREADY:
		case ADRPWR_ABSENT:
		case ADRPWR_BOUND:
			break;
		default:
			pending++;
		}
	return pending;
}

static int
sysctl_hw_acpi_adr_group(SYSCTLFN_ARGS)
{
	struct acpi_adr_group *ag = rnode->sysctl_data;
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;
	t = *ag->ag_requested;
	node = *rnode;
	node.sysctl_data = &t;
	err = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (err || newp == NULL)
		return err;
	if (t != 0 && t != 1)
		return EINVAL;
	if (t != 0 && acpi_tgl_root == NULL)
		return EOPNOTSUPP;
	/* Off again is a retry; on again changes nothing. */
	if (t == 0 && *ag->ag_requested == 0)
		return 0;
	if (acpi_freeze_in_progress())
		return EBUSY;
	/* Keep failed restores pending so usb on can retry before drvctl. */
	acpi_adr_power(acpi_softc, ag->ag_what, ag->ag_table, ag->ag_n,
	    t ? ACPI_STATE_D3 : ACPI_STATE_D0);
	if (t == 0) {
		for (unsigned i = 0; i < ag->ag_n; i++) {
			if (ag->ag_table[i].ap_changed != NULL)
				return EIO;
		}
	}
	*ag->ag_requested = t;
	return 0;
}

static int
sysctl_hw_acpi_adr_group_pending(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	int pending;

	if (newp != NULL)
		return EPERM;
	pending = acpi_adr_group_pending(rnode->sysctl_data);
	node.sysctl_data = &pending;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

/* Only a latched wake can signal the worker while a request is busy. */
static bool
acpi_freeze_wait(int seconds)
{
	bool woke;

	mutex_enter(&acpi_freeze_mtx);
	if (seconds <= 0) {
		while (!acpi_freeze_wake)
			cv_wait(&acpi_freeze_cv, &acpi_freeze_mtx);
	} else {
		/* Split only holds too long for the callout tick count. */
		while (!acpi_freeze_wake && seconds > 0) {
			int chunk = MIN(seconds, INT_MAX / hz);

			if (cv_timedwait(&acpi_freeze_cv, &acpi_freeze_mtx,
			    chunk * hz) == EWOULDBLOCK)
				seconds -= chunk;
		}
	}
	woke = acpi_freeze_wake;
	mutex_exit(&acpi_freeze_mtx);
	return woke;
}

void
acpi_enter_freeze(void)
{
	struct acpi_softc *sc = acpi_softc;
	device_t curdev, parent;
	deviter_t di;
	device_t suspended[128];
	unsigned nsuspended = 0;
	struct vfs_s2idle_mount *suspended_mounts = NULL;
	size_t nsuspended_mounts = 0;
	int fs_error;
	bool suspend_failed = false;
	const int fsbarrier_policy = acpi_freeze_fsbarrier;
	const bool storage_requested = acpi_freeze_storage != 0;
	const int latch_mode = acpi_freeze_latch;
	bool fsbarrier_held = false;
	bool suspend_storage;
	extern int i915_lispbsd_s0idle;
	int s0idle_save;
	uint64_t h_tsc0 = 0, h_pc10_0 = 0, h_s0_0 = 0, h_rapl0 = 0;
	uint64_t h_pc2, h_pc3, h_pc6, h_pc8, h_smi;
	UINT64 h_latchsave = 0, h_etr3 = 0;
	int h_s0r = -1, h_latch_armed = 0, h_latch_cleared = 0;
	UINT64 ltr_saved = 0;
	bool ltr_changed = false;
	bool woke;

	if (sc == NULL || sc->sc_sleepstate != ACPI_STATE_S0)
		return;

	aprint_normal_dev(sc->sc_dev,
	    "s2idle: freezing (S0-idle, selective suspend)\n");
	acpi_slp_s0_probe();

#if NWSDISPLAY > 0
	if (wsdisplay_handlex(0)) {
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: X server detach failed, aborting freeze\n");
		return;
	}
#endif

	/*
	 * Request userspace suspension, then let VFS exclude mount administration
	 * and drain filesystem transactions. Kernel sleepers need not return to
	 * userret before this barrier can be established.
	 */
	acpi_s0_freeze_userspace(true);
	/* Give runnable LWPs time to process their suspension requests. */
	if (acpi_freeze_wait(1))
		goto thaw;
	if (fsbarrier_policy == 0)
		fs_error = 0;
	else
		fs_error = vfs_suspend_all(&suspended_mounts, &nsuspended_mounts);
	fsbarrier_held = fsbarrier_policy != 0 && fs_error == 0;
	if (fs_error != 0 && fsbarrier_policy >= 2) {
		aprint_error_dev(sc->sc_dev,
		    "s2idle: filesystem barrier failed (%d), aborting freeze\n",
		    fs_error);
		goto thaw;
	}
	if (fs_error != 0) {
		aprint_error_dev(sc->sc_dev,
		    "s2idle: filesystem barrier not established (%d), "
		    "continuing without it\n", fs_error);
		suspended_mounts = NULL;
		nsuspended_mounts = 0;
	} else if (fsbarrier_held)
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: filesystem barrier over %zu mounts\n",
		    nsuspended_mounts);
	suspend_storage = storage_requested && fsbarrier_held;
	if (storage_requested && !fsbarrier_held)
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: keeping NVMe active without a filesystem barrier\n");

	/*
	 * Preserve GPU RC6 across the i915 suspend: otherwise the i915 S3
	 * path runs intel_rc6_disable() and pins the package out of deep
	 * C-states (measured pc10 0% without this vs ~45% with it, 3.0 W
	 * frozen).  Latched here as part of the transaction, restored on
	 * resume -- no longer dependent on a manual hw.i915s0idle sysctl.
	 */
	s0idle_save = i915_lispbsd_s0idle;
	i915_lispbsd_s0idle = 1;

	KERNEL_LOCK(1, NULL);
	for (curdev = deviter_first(&di, DEVITER_F_LEAVES_FIRST);
	     curdev != NULL; curdev = deviter_next(&di)) {
		if (!device_is_active(curdev) ||
		    acpi_s2idle_keep(curdev, suspend_storage))
			continue;
		if (nsuspended == __arraycount(suspended)) {
			suspend_failed = true;
			break;
		}
		suspended[nsuspended++] = curdev;
		if (pmf_device_suspend(curdev, PMF_Q_NONE)) {
			if (acpi_sleep_trace)
				aprint_normal("s2idle: suspend %s\n",
				    device_xname(curdev));
		} else {
			aprint_normal("s2idle: suspend %s FAILED\n",
			    device_xname(curdev));
			suspend_failed = true;
			break;
		}
	}
	deviter_release(&di);
	KERNEL_UNLOCK_ONE(NULL);
	if (suspend_failed)
		goto resume_devices;

	/* Notify the actual system state before runtime power-resource changes. */
	acpi_wakedev_prepare(sc, ACPI_STATE_S0);
	acpi_s2idle_powerdown(sc, ACPI_STATE_D3);

	sc->sc_sleepstate = ACPI_STATE_S3;

	acpi_lps0_enter();

#ifdef ACPI_S2IDLE_CSTCFG
	if (acpi_s0_has_pmc() && acpi_sleep_trace) {
		uint64_t cst = acpi_s0_rdmsr(MSR_PKG_CST_CONFIG_CONTROL);
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: PKG_CST_CFG 0x%jx (lock=%d C1AD=%d C3AD=%d)"
		    " -> clearing auto-demote\n", (uintmax_t)cst,
		    (int)!!(cst & PKG_CST_CFG_LOCK),
		    (int)!!(cst & NHM_C1_AUTO_DEMOTE),
		    (int)!!(cst & NHM_C3_AUTO_DEMOTE));
	}
	if (acpi_s0_has_pmc())
		xc_wait(xc_broadcast(0, acpi_cstcfg_xc, (void *)1, NULL));
	if (acpi_s0_has_pmc() && acpi_sleep_trace) {
		struct cpu_info *ci;
		CPU_INFO_ITERATOR cii;
		for (CPU_INFO_FOREACH(cii, ci))
			aprint_normal_dev(sc->sc_dev,
			    "s2idle: cpu%u CST_CFG readback=0x%jx\n",
			    cpu_index(ci), (uintmax_t)
			    acpi_cstcfg_readback[cpu_index(ci)]);
	}
#endif
	/* Match the Intel PMC suspend policy, with restoration before device resume. */
	if (acpi_freeze_ltr_ignore &&
	    ACPI_SUCCESS(acpi_s0_pmc_read(0x1b0c, &ltr_saved)))
		ltr_changed = ACPI_SUCCESS(AcpiOsWriteMemory(0xfe001b0c,
		    ltr_saved | 0x007fffff, 32));
	if (acpi_sleep_trace)
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: LTR ignore requested=%d applied=%d\n",
		    acpi_freeze_ltr_ignore, ltr_changed);
	h_tsc0 = acpi_s0_rdmsr(0x10);		/* TSC */
	h_pc10_0 = acpi_s0_rdmsr(0x632);	/* PC10 residency */
	h_s0r = acpi_slp_s0_read(&h_s0_0);	/* SLP_S0 residency */
	h_rapl0 = (uint32_t)acpi_s0_rdmsr(0x611);	/* RAPL pkg energy */
	h_pc2 = acpi_s0_rdmsr(0x60d);
	h_pc3 = acpi_s0_rdmsr(0x3f8);
	h_pc6 = acpi_s0_rdmsr(0x3f9);
	h_pc8 = acpi_s0_rdmsr(0x630);
	h_smi = acpi_s0_rdmsr(0x34);
	/*
	 * Arm the PMC status latch (0x1c34): bit 31 clear latches at the
	 * first C10 entry, bit 31 and the bit of a mode latch at the first
	 * entry of that low-power mode.
	 */
	if (ACPI_SUCCESS(acpi_s0_pmc_read(0x1c34, &h_latchsave))) {
		UINT64 sel = h_latchsave & ~(1U << 31);

		if (latch_mode >= 1 && latch_mode <= 8)
			sel = (1U << 31) | (1U << (latch_mode - 1));
		if (ACPI_SUCCESS(AcpiOsWriteMemory(0xfe001c34, sel, 32)))
			h_latch_armed = 1;
		if (h_latch_armed && ACPI_SUCCESS(acpi_s0_pmc_read(0x1048, &h_etr3)) &&
		    ACPI_SUCCESS(AcpiOsWriteMemory(0xfe001048,
		    h_etr3 | (1U << 28), 32)))
			h_latch_cleared = 1;
	}

	woke = acpi_freeze_wait(acpi_freeze_timeout);

	if (ltr_changed && ACPI_FAILURE(AcpiOsWriteMemory(0xfe001b0c,
	    ltr_saved, 32)))
		aprint_error_dev(sc->sc_dev, "s2idle: LTR restore failed\n");
	{
		uint64_t tsc1 = acpi_s0_rdmsr(0x10);
		uint64_t pc10_1 = acpi_s0_rdmsr(0x632);
		uint64_t s0_1 = 0, dt = tsc1 - h_tsc0;

		int s0r1 = acpi_slp_s0_read(&s0_1);

		if (dt == 0)
			dt = 1;
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: pc2=%ju%% pc3=%ju%% pc6=%ju%% pc8=%ju%% smi=%u\n",
		    (uintmax_t)((acpi_s0_rdmsr(0x60d) - h_pc2) * 100 / dt),
		    (uintmax_t)((acpi_s0_rdmsr(0x3f8) - h_pc3) * 100 / dt),
		    (uintmax_t)((acpi_s0_rdmsr(0x3f9) - h_pc6) * 100 / dt),
		    (uintmax_t)((acpi_s0_rdmsr(0x630) - h_pc8) * 100 / dt),
		    (uint32_t)(acpi_s0_rdmsr(0x34) - h_smi));
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: waking (woke=%d) hold pc10=%ju%% tsc=%ju "
		    "slp_s0=%s status=%d/%d a=%ju b=%ju freq=%ju\n",
		    woke,
		    (uintmax_t)((pc10_1 - h_pc10_0) * 100 / dt),
		    (uintmax_t)dt, h_s0r == 0 && s0r1 == 0 ? "ok" : "UNAVAIL",
		    h_s0r, s0r1, (uintmax_t)h_s0_0, (uintmax_t)s0_1,
		    (uintmax_t)acpi_slp_s0_freq);
		if (h_s0r == 0 && s0r1 == 0)
			aprint_normal_dev(sc->sc_dev, "s2idle: slp_s0 delta=%u\n",
			    (uint32_t)(s0_1 - h_s0_0));
	}
	{
		UINT64 w[6];
		unsigned pi, valid = 0;
		uint32_t de = (uint32_t)((uint32_t)acpi_s0_rdmsr(0x611) -
		    (uint32_t)h_rapl0);
		uint32_t esu = (uint32_t)((acpi_s0_rdmsr(0x606) >> 8) & 0x1f);

		for (pi = 0; pi < 6; pi++) {
			w[pi] = 0;
			if (ACPI_SUCCESS(acpi_s0_pmc_read(0x1c3c + pi * 4, &w[pi])))
				valid |= 1U << pi;
		}
		aprint_normal_dev(sc->sc_dev,
		    "s2idle: PMClatch %08x %08x %08x %08x %08x %08x "
		    "rapl_dE=%u esu=%u armed=%d cleared=%d valid=0x%x "
		    "latch=%d\n",
		    (uint32_t)w[0], (uint32_t)w[1], (uint32_t)w[2],
		    (uint32_t)w[3], (uint32_t)w[4], (uint32_t)w[5],
		    de, esu, h_latch_armed, h_latch_cleared, valid,
		    latch_mode >= 1 && latch_mode <= 8 ? latch_mode : 0);
		if (h_latch_armed && ACPI_FAILURE(AcpiOsWriteMemory(0xfe001c34,
		    h_latchsave, 32)))
			aprint_error_dev(sc->sc_dev, "s2idle: latch restore failed\n");
	}
#ifdef ACPI_S2IDLE_CSTCFG
	if (acpi_s0_has_pmc())
		xc_wait(xc_broadcast(0, acpi_cstcfg_xc, NULL, NULL));
#endif

	acpi_lps0_exit();

	/* Reacquire D0 rails before dropping temporary _PRW holds. */
	acpi_s2idle_powerdown(sc, ACPI_STATE_D0);
	acpi_wakedev_commit(sc, ACPI_STATE_S0);

resume_devices:
	/* Reverse only this transaction, preserving devices already suspended. */
	KERNEL_LOCK(1, NULL);
	for (curdev = deviter_first(&di, DEVITER_F_ROOT_FIRST);
	     curdev != NULL; curdev = deviter_next(&di)) {
		unsigned si;
		for (si = 0; si < nsuspended; si++)
			if (suspended[si] == curdev)
				break;
		if (si == nsuspended)
			continue;
		parent = device_parent(curdev);
		if (parent != NULL && !device_is_active(parent))
			continue;
		if (pmf_device_resume(curdev, PMF_Q_NONE)) {
			if (acpi_sleep_trace)
				aprint_normal("s2idle: resume %s\n",
				    device_xname(curdev));
		} else
			aprint_normal("s2idle: resume %s FAILED\n",
			    device_xname(curdev));
	}
	deviter_release(&di);
	KERNEL_UNLOCK_ONE(NULL);

	i915_lispbsd_s0idle = s0idle_save;	/* restore RC6-preserve latch */

	/* Filesystems resume only after all devices and storage power do. */
	if (fsbarrier_held)
		vfs_resume_all(suspended_mounts, nsuspended_mounts);
	suspended_mounts = NULL;
	nsuspended_mounts = 0;

thaw:
	acpi_s0_freeze_userspace(false);	/* thaw userspace once devices are back */

#if NWSDISPLAY > 0
	wsdisplay_handlex(1);
#endif

	sc->sc_sleepstate = ACPI_STATE_S0;
	aprint_normal_dev(sc->sc_dev, "s2idle: resumed\n");
}

bool
acpi_freeze_wakeup(void)
{
	bool active;

	mutex_enter(&acpi_freeze_mtx);
	active = acpi_freeze_busy && acpi_freeze_mode == 0;
	if (active) {
		acpi_freeze_wake = true;
		cv_signal(&acpi_freeze_cv);
	}
	mutex_exit(&acpi_freeze_mtx);
	return active;
}

static int
sysctl_hw_acpi_wake(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;

	t = 0;
	node = *rnode;
	node.sysctl_data = &t;

	err = sysctl_lookup(SYSCTLFN_CALL(&node));

	if (err || newp == NULL)
		return err;

	if (t != 0)
		(void)acpi_freeze_wakeup();

	return 0;
}

bool
acpi_freeze_in_progress(void)
{
	return acpi_freeze_busy != 0;
}
static void
acpi_freeze_thread(void *arg)
{
	for (;;) {
		mutex_enter(&acpi_freeze_mtx);
		while (acpi_freeze_req == 0)
			cv_wait(&acpi_freeze_cv, &acpi_freeze_mtx);
		acpi_freeze_req = 0;
		mutex_exit(&acpi_freeze_mtx);

		if (acpi_freeze_mode)
			acpi_s0_freeze_test();
		else
			acpi_enter_freeze();
		mutex_enter(&acpi_freeze_mtx);
		acpi_freeze_busy = 0;
		mutex_exit(&acpi_freeze_mtx);
	}
}

static int
sysctl_hw_acpi_lps0(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;

	t = 0;
	node = *rnode;
	node.sysctl_data = &t;

	err = sysctl_lookup(SYSCTLFN_CALL(&node));

	if (err || newp == NULL)
		return err;

	if (t != 0)
		acpi_lps0_enter();
	else
		acpi_lps0_exit();

	return 0;
}

static int
sysctl_hw_acpi_freeze(SYSCTLFN_ARGS)
{
	struct sysctlnode node;
	int err, t;

	if (acpi_softc == NULL)
		return ENOSYS;

	t = acpi_freeze_busy;
	node = *rnode;
	node.sysctl_data = &t;

	err = sysctl_lookup(SYSCTLFN_CALL(&node));

	if (err || newp == NULL)
		return err;

	return t != 0 ? acpi_freeze_request(0) : 0;
}
