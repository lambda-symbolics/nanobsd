/*	LispBSD	*/

/*
 * ish(4): a host driver for the Intel Integrated Sensor Hub (ISH).
 *
 * The firmware of the ISH starts at power-on and waits for a host driver.
 * While it waits, it does not request its low-power state, and the PMC does
 * not enter the S0i3 states.  This driver starts the transport protocol
 * (ISHTP) of the firmware and reports the system states given in
 * hw.ishN.states to the system state client of the firmware.  By default it
 * reports suspend and connected standby, so the firmware enters D0i3.  The
 * driver does not connect to the sensor clients.
 *
 * The protocol follows the Linux intel-ish-hid driver (ipc/ipc.c and
 * ishtp/hbm.c).
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/atomic.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/mutex.h>
#include <sys/sysctl.h>
#include <sys/workqueue.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>
#include <dev/pci/pcidevs.h>

/* Registers of the IPC block in BAR 0. */
#define ISH_PIMR		0x08	/* interrupt mask of the host */
#define  ISH_PIMR_INT_EN	__BIT(0)
#define  ISH_PIMR_BUSYCLEAR	__BIT(8)
#define ISH_PISR		0x0c	/* interrupt status of the host */
#define ISH_FWSTS		0x34	/* firmware status */
#define  ISH_FWSTS_ILUP		__BIT(0)
#define  ISH_FWSTS_ISHTP_READY	__BIT(1)
#define  ISH_FWSTS_STATE	__BITS(15, 12)
#define  ISH_FWSTS_DMA		__BITS(19, 16)
#define ISH_HOST_COMM		0x38
#define  ISH_HOST_COMM_READY	__BIT(7)
#define ISH_HOST2ISH_DRBL	0x48
#define ISH_ISH2HOST_DRBL	0x54
#define ISH_ISH2HOST_MSG	0x60
#define ISH_HOST2ISH_MSG	0xe0
#define ISH_RMP2		0x368
#define  ISH_RMP2_DMA_ENABLED	__BIT(0)
#define ISH_BAR_SIZE		0x400

/* Doorbell registers. */
#define ISH_DRBL_BUSY		__BIT(31)
#define ISH_DRBL_LENGTH		__BITS(9, 0)
#define ISH_DRBL_PROTOCOL	__BITS(13, 10)
#define ISH_DRBL_MNG_CMD	__BITS(19, 16)
#define ISH_PROTOCOL_ISHTP	1
#define ISH_PROTOCOL_MNG	3
#define ISH_PAYLOAD_MAX		128

/* Management commands. */
#define ISH_MNG_RX_CMPL		2
#define ISH_MNG_RESET_NOTIFY	3
#define ISH_MNG_RESET_ACK	4

/* ISHTP message header. */
#define ISHTP_FW_ADDR		__BITS(7, 0)
#define ISHTP_HOST_ADDR		__BITS(15, 8)
#define ISHTP_LENGTH		__BITS(24, 16)
#define ISHTP_COMPLETE		__BIT(31)

/* Host bus messages. */
#define HBM_HOST_START_REQ	0x01
#define HBM_HOST_START_RES	0x81
#define HBM_MAJOR		1
#define HBM_MINOR		0

/* The system state client, a fixed client of the firmware. */
#define SYSSTATE_CLIENT		13
#define SYSSTATE_SUBSCRIBE	1
#define SYSSTATE_STATUS		2
#define SYSSTATE_QUERY		3
#define SYSSTATE_CS		__BIT(0)	/* connected standby */
#define SYSSTATE_SUSPEND	__BIT(1)
#define SYSSTATE_ALL		(SYSSTATE_CS | SYSSTATE_SUSPEND)

/* Events received by the interrupt handler. */
#define ISH_EV_RESET_NOTIFY	__BIT(0)
#define ISH_EV_RESET_ACK	__BIT(1)
#define ISH_EV_RX_CMPL		__BIT(2)
#define ISH_EV_HBM_START	__BIT(3)
#define ISH_EV_SUBSCRIBE	__BIT(4)

/* Work for the work queue. */
#define ISH_WORK_START		__BIT(0)
#define ISH_WORK_RESET		__BIT(1)
#define ISH_WORK_STATES		__BIT(2)

struct ish_softc {
	device_t		sc_dev;
	pci_chipset_tag_t	sc_pc;
	pcitag_t		sc_tag;
	bus_space_tag_t		sc_st;
	bus_space_handle_t	sc_sh;
	bus_size_t		sc_size;
	pci_intr_handle_t	*sc_ihp;
	void			*sc_ih;
	struct workqueue	*sc_wq;
	struct work		sc_wk;
	struct sysctllog	*sc_log;
	bool			sc_pmf;		/* power handlers registered */

	/* The interrupt lock protects the fields up to sc_hbm_ok. */
	kmutex_t		sc_intr_lock;
	uint32_t		sc_ev;
	uint32_t		sc_work;
	bool			sc_queued;
	bool			sc_starting;
	bool			sc_dying;
	uint16_t		sc_reset_id;
	uint8_t			sc_hbm_ok;

	/* The transmit lock protects the doorbell and the fields below. */
	kmutex_t		sc_tx_lock;
	bool			sc_up;
	int			sc_states;
	uint64_t		sc_rx;
	uint64_t		sc_tx;
	uint64_t		sc_starts;
};

static int	ish_match(device_t, cfdata_t, void *);
static void	ish_attach(device_t, device_t, void *);
static void	ish_attach_deferred(device_t);
static int	ish_detach(device_t, int);

CFATTACH_DECL_NEW(ish, sizeof(struct ish_softc),
    ish_match, ish_attach, ish_detach, NULL);

static inline uint32_t
ish_read(struct ish_softc *sc, bus_size_t off)
{

	return bus_space_read_4(sc->sc_st, sc->sc_sh, off);
}

static inline void
ish_write(struct ish_softc *sc, bus_size_t off, uint32_t val)
{

	bus_space_write_4(sc->sc_st, sc->sc_sh, off, val);
}

/*
 * Queue the work in WORK for the work queue.  The caller holds the
 * interrupt lock.
 */
static void
ish_queue(struct ish_softc *sc, uint32_t work)
{

	KASSERT(mutex_owned(&sc->sc_intr_lock));
	if (sc->sc_dying)
		return;
	sc->sc_work |= work;
	if (!sc->sc_queued) {
		sc->sc_queued = true;
		workqueue_enqueue(sc->sc_wq, &sc->sc_wk, NULL);
	}
}

static int
ish_intr(void *arg)
{
	struct ish_softc *sc = arg;
	uint32_t pisr, drbl, hdr, w0, ev = 0;
	unsigned length;

	pisr = ish_read(sc, ISH_PISR);
	if (pisr == 0 || pisr == 0xffffffff)
		return 0;
	ish_write(sc, ISH_PISR, pisr);

	drbl = ish_read(sc, ISH_ISH2HOST_DRBL);
	if ((drbl & ISH_DRBL_BUSY) == 0)
		return 1;
	length = __SHIFTOUT(drbl, ISH_DRBL_LENGTH);

	mutex_enter(&sc->sc_intr_lock);
	switch (__SHIFTOUT(drbl, ISH_DRBL_PROTOCOL)) {
	case ISH_PROTOCOL_MNG:
		switch (__SHIFTOUT(drbl, ISH_DRBL_MNG_CMD)) {
		case ISH_MNG_RX_CMPL:
			ev = ISH_EV_RX_CMPL;
			break;
		case ISH_MNG_RESET_NOTIFY:
			sc->sc_reset_id = ish_read(sc, ISH_ISH2HOST_MSG) &
			    0xffff;
			ev = ISH_EV_RESET_NOTIFY;
			if (!sc->sc_starting)
				ish_queue(sc, ISH_WORK_RESET);
			break;
		case ISH_MNG_RESET_ACK:
			ev = ISH_EV_RESET_ACK;
			break;
		}
		break;
	case ISH_PROTOCOL_ISHTP:
		if (length < 8 || length > ISH_PAYLOAD_MAX)
			break;
		hdr = ish_read(sc, ISH_ISH2HOST_MSG);
		w0 = ish_read(sc, ISH_ISH2HOST_MSG + 4);
		if (__SHIFTOUT(hdr, ISHTP_HOST_ADDR) != 0)
			break;
		if (__SHIFTOUT(hdr, ISHTP_FW_ADDR) == 0 &&
		    (w0 & 0xff) == HBM_HOST_START_RES) {
			sc->sc_hbm_ok = (w0 >> 8) & 0xff;
			ev = ISH_EV_HBM_START;
		} else if (__SHIFTOUT(hdr, ISHTP_FW_ADDR) == SYSSTATE_CLIENT &&
		    w0 == SYSSTATE_SUBSCRIBE) {
			ev = ISH_EV_SUBSCRIBE;
			ish_queue(sc, ISH_WORK_STATES);
		}
		break;
	}
	sc->sc_ev |= ev;
	mutex_exit(&sc->sc_intr_lock);

	ish_write(sc, ISH_ISH2HOST_DRBL, 0);
	(void)ish_read(sc, ISH_FWSTS);
	atomic_inc_64(&sc->sc_rx);
	return 1;
}

/*
 * Wait up to MS milliseconds for one of the events in MASK.  Returns the
 * events of MASK that were received and clears them.
 */
static uint32_t
ish_wait(struct ish_softc *sc, uint32_t mask, int ms)
{
	uint32_t ev;

	for (;;) {
		mutex_enter(&sc->sc_intr_lock);
		ev = sc->sc_ev & mask;
		sc->sc_ev &= ~ev;
		mutex_exit(&sc->sc_intr_lock);
		if (ev != 0 || ms <= 0)
			return ev;
		kpause("ishwait", false, MAX(1, mstohz(10)), NULL);
		ms -= 10;
	}
}

/*
 * Wait up to MS milliseconds until all bits of MASK are set in the firmware
 * status.  Returns true if they are.
 */
static bool
ish_wait_fwsts(struct ish_softc *sc, uint32_t mask, int ms)
{

	for (;;) {
		if ((ish_read(sc, ISH_FWSTS) & mask) == mask)
			return true;
		if (ms <= 0)
			return false;
		kpause("ishfw", false, MAX(1, mstohz(10)), NULL);
		ms -= 10;
	}
}

/*
 * Send one IPC message with the doorbell value DRBL and NWORDS words of
 * payload.  The firmware has up to 100 ms to take the previous message.
 * Returns 0, or EBUSY if the firmware did not take it.
 */
static int
ish_send(struct ish_softc *sc, uint32_t drbl, const uint32_t *words,
    unsigned nwords)
{
	unsigned i;

	KASSERT(mutex_owned(&sc->sc_tx_lock));
	for (i = 0; ish_read(sc, ISH_HOST2ISH_DRBL) & ISH_DRBL_BUSY; i++) {
		if (i == 100)
			return EBUSY;
		delay(1000);
	}
	for (i = 0; i < nwords; i++)
		ish_write(sc, ISH_HOST2ISH_MSG + 4 * i, words[i]);
	ish_write(sc, ISH_HOST2ISH_DRBL, drbl);
	(void)ish_read(sc, ISH_FWSTS);
	sc->sc_tx++;
	return 0;
}

/* Send the management command CMD with the one payload word WORD. */
static int
ish_send_mng(struct ish_softc *sc, unsigned cmd, uint32_t word)
{

	return ish_send(sc, ISH_DRBL_BUSY |
	    __SHIFTIN(ISH_PROTOCOL_MNG, ISH_DRBL_PROTOCOL) |
	    __SHIFTIN(cmd, ISH_DRBL_MNG_CMD) |
	    __SHIFTIN(sizeof(word), ISH_DRBL_LENGTH), &word, 1);
}

/*
 * Send an ISHTP message of NWORDS payload words to the firmware client
 * FWADDR.  Address 0 is the host bus.
 */
static int
ish_send_ishtp(struct ish_softc *sc, unsigned fwaddr, const uint32_t *payload,
    unsigned nwords)
{
	uint32_t words[1 + 4];
	unsigned length = 4 * nwords;

	KASSERT(nwords <= 4);
	words[0] = __SHIFTIN(fwaddr, ISHTP_FW_ADDR) |
	    __SHIFTIN(length, ISHTP_LENGTH) | ISHTP_COMPLETE;
	memcpy(&words[1], payload, length);
	return ish_send(sc, ISH_DRBL_BUSY |
	    __SHIFTIN(ISH_PROTOCOL_ISHTP, ISH_DRBL_PROTOCOL) |
	    __SHIFTIN(4 + length, ISH_DRBL_LENGTH), words, 1 + nwords);
}

/* Send the system states in sc_states to the system state client. */
static int
ish_send_states(struct ish_softc *sc)
{
	const uint32_t msg[4] = {
		SYSSTATE_STATUS, 0, SYSSTATE_ALL, sc->sc_states,
	};

	KASSERT(mutex_owned(&sc->sc_tx_lock));
	return ish_send_ishtp(sc, SYSSTATE_CLIENT, msg, __arraycount(msg));
}

/* Clear the DMA enable bit and wait up to 20 ms for the DMA to stop. */
static void
ish_disable_dma(struct ish_softc *sc)
{
	int i;

	ish_write(sc, ISH_RMP2, 0);
	for (i = 0; i < 4 && (ish_read(sc, ISH_FWSTS) & ISH_FWSTS_DMA); i++)
		delay(5000);
}

/*
 * Bring up the link to the firmware after a reset handshake: wait for the
 * firmware, start the host bus and send the system states.  Returns 0 or an
 * error number.
 */
static int
ish_link(struct ish_softc *sc)
{
	const uint32_t start[1] = {
		HBM_HOST_START_REQ | HBM_MINOR << 16 | HBM_MAJOR << 24,
	};
	const uint32_t query[2] = { SYSSTATE_QUERY, 0 };
	int error;

	if (!ish_wait_fwsts(sc, ISH_FWSTS_ILUP | ISH_FWSTS_ISHTP_READY, 2000)) {
		aprint_error_dev(sc->sc_dev, "firmware not ready, FWSTS %#x\n",
		    ish_read(sc, ISH_FWSTS));
		return ETIMEDOUT;
	}
	kpause("ishrdy", false, MAX(1, mstohz(300)), NULL);

	mutex_enter(&sc->sc_intr_lock);
	sc->sc_ev &= ~ISH_EV_HBM_START;
	sc->sc_hbm_ok = 0;
	mutex_exit(&sc->sc_intr_lock);
	mutex_enter(&sc->sc_tx_lock);
	error = ish_send_ishtp(sc, 0, start, __arraycount(start));
	mutex_exit(&sc->sc_tx_lock);
	if (error)
		return error;
	if (ish_wait(sc, ISH_EV_HBM_START, 7000) == 0) {
		aprint_error_dev(sc->sc_dev, "no host bus start response\n");
		return ETIMEDOUT;
	}
	if (sc->sc_hbm_ok == 0) {
		aprint_error_dev(sc->sc_dev, "host bus version refused\n");
		return ENOTSUP;
	}

	mutex_enter(&sc->sc_tx_lock);
	sc->sc_up = true;
	error = ish_send_ishtp(sc, SYSSTATE_CLIENT, query,
	    __arraycount(query));
	if (error == 0)
		error = ish_send_states(sc);
	mutex_exit(&sc->sc_tx_lock);
	return error;
}

/*
 * Start the firmware from the host side: set host ready, enable the
 * interrupt and the DMA, and do the reset handshake.  Returns 0 or an error
 * number.
 */
static int
ish_start(struct ish_softc *sc)
{
	uint32_t ev, v;
	int error;

	mutex_enter(&sc->sc_tx_lock);
	sc->sc_up = false;
	sc->sc_starts++;
	mutex_exit(&sc->sc_tx_lock);
	mutex_enter(&sc->sc_intr_lock);
	sc->sc_starting = true;
	sc->sc_ev = 0;
	mutex_exit(&sc->sc_intr_lock);

	ish_write(sc, ISH_HOST_COMM,
	    ish_read(sc, ISH_HOST_COMM) | ISH_HOST_COMM_READY);
	v = ish_read(sc, ISH_PIMR);
	v |= ISH_PIMR_INT_EN;
	v &= ~ISH_PIMR_BUSYCLEAR;
	ish_write(sc, ISH_PIMR, v);
	ish_write(sc, ISH_RMP2, ISH_RMP2_DMA_ENABLED);
	ish_write(sc, ISH_ISH2HOST_DRBL, 0);
	(void)ish_read(sc, ISH_FWSTS);

	mutex_enter(&sc->sc_tx_lock);
	error = ish_send_mng(sc, ISH_MNG_RESET_NOTIFY, 1);
	mutex_exit(&sc->sc_tx_lock);
	if (error)
		goto out;
	ev = ish_wait(sc, ISH_EV_RESET_ACK | ISH_EV_RESET_NOTIFY, 10000);
	if (ev == 0) {
		aprint_error_dev(sc->sc_dev, "no reset response, FWSTS %#x\n",
		    ish_read(sc, ISH_FWSTS));
		error = ETIMEDOUT;
		goto out;
	}
	if (ev & ISH_EV_RESET_NOTIFY) {
		mutex_enter(&sc->sc_tx_lock);
		error = ish_send_mng(sc, ISH_MNG_RESET_ACK, sc->sc_reset_id);
		mutex_exit(&sc->sc_tx_lock);
		if (error)
			goto out;
	}
	error = ish_link(sc);
out:
	mutex_enter(&sc->sc_intr_lock);
	sc->sc_starting = false;
	mutex_exit(&sc->sc_intr_lock);
	return error;
}

static void
ish_work(struct work *wk, void *arg)
{
	struct ish_softc *sc = arg;
	uint32_t work;
	int error = 0;

	mutex_enter(&sc->sc_intr_lock);
	sc->sc_queued = false;
	work = sc->sc_work;
	sc->sc_work = 0;
	if (work & ISH_WORK_RESET)
		sc->sc_starting = true;
	mutex_exit(&sc->sc_intr_lock);

	if (work & ISH_WORK_START) {
		error = ish_start(sc);
		if (error == 0)
			aprint_normal_dev(sc->sc_dev,
			    "firmware started, system states %#x reported\n",
			    sc->sc_states);
	} else if (work & ISH_WORK_RESET) {
		/* The firmware reset itself: acknowledge and start again. */
		mutex_enter(&sc->sc_tx_lock);
		sc->sc_up = false;
		ish_write(sc, ISH_HOST_COMM,
		    ish_read(sc, ISH_HOST_COMM) | ISH_HOST_COMM_READY);
		error = ish_send_mng(sc, ISH_MNG_RESET_ACK, sc->sc_reset_id);
		mutex_exit(&sc->sc_tx_lock);
		if (error == 0)
			error = ish_link(sc);
		mutex_enter(&sc->sc_intr_lock);
		sc->sc_starting = false;
		mutex_exit(&sc->sc_intr_lock);
		aprint_normal_dev(sc->sc_dev,
		    "firmware reset, restart error %d\n", error);
	} else if (work & ISH_WORK_STATES) {
		mutex_enter(&sc->sc_tx_lock);
		if (sc->sc_up)
			error = ish_send_states(sc);
		mutex_exit(&sc->sc_tx_lock);
	}
	if (error)
		aprint_error_dev(sc->sc_dev, "error %d\n", error);
}

static int
ish_sysctl_states(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct ish_softc *sc = node.sysctl_data;
	int states, error;

	states = sc->sc_states;
	node.sysctl_data = &states;
	error = sysctl_lookup(SYSCTLFN_CALL(&node));
	if (error || newp == NULL)
		return error;
	if (states < 0 || states > (int)SYSSTATE_ALL)
		return EINVAL;
	mutex_enter(&sc->sc_tx_lock);
	sc->sc_states = states;
	error = sc->sc_up ? ish_send_states(sc) : ENXIO;
	mutex_exit(&sc->sc_tx_lock);
	return error;
}

static int
ish_sysctl_fwsts(SYSCTLFN_ARGS)
{
	struct sysctlnode node = *rnode;
	struct ish_softc *sc = node.sysctl_data;
	int fwsts;

	fwsts = ish_read(sc, ISH_FWSTS);
	node.sysctl_data = &fwsts;
	return sysctl_lookup(SYSCTLFN_CALL(&node));
}

static void
ish_sysctl_attach(struct ish_softc *sc)
{
	const struct sysctlnode *rnode;

	if (sysctl_createv(&sc->sc_log, 0, NULL, &rnode, 0, CTLTYPE_NODE,
	    device_xname(sc->sc_dev), SYSCTL_DESCR("Integrated Sensor Hub"),
	    NULL, 0, NULL, 0, CTL_HW, CTL_CREATE, CTL_EOL) != 0)
		return;
	sysctl_createv(&sc->sc_log, 0, &rnode, NULL, CTLFLAG_READWRITE,
	    CTLTYPE_INT, "states",
	    SYSCTL_DESCR("System states reported to the firmware: "
		"1 connected standby, 2 suspend"),
	    ish_sysctl_states, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&sc->sc_log, 0, &rnode, NULL, 0, CTLTYPE_INT, "fwsts",
	    SYSCTL_DESCR("Firmware status register"),
	    ish_sysctl_fwsts, 0, (void *)sc, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&sc->sc_log, 0, &rnode, NULL, 0, CTLTYPE_BOOL, "up",
	    SYSCTL_DESCR("Host bus started"),
	    NULL, 0, &sc->sc_up, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&sc->sc_log, 0, &rnode, NULL, 0, CTLTYPE_QUAD, "rx",
	    SYSCTL_DESCR("Messages received"),
	    NULL, 0, &sc->sc_rx, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&sc->sc_log, 0, &rnode, NULL, 0, CTLTYPE_QUAD, "tx",
	    SYSCTL_DESCR("Messages sent"),
	    NULL, 0, &sc->sc_tx, 0, CTL_CREATE, CTL_EOL);
	sysctl_createv(&sc->sc_log, 0, &rnode, NULL, 0, CTLTYPE_QUAD, "starts",
	    SYSCTL_DESCR("Firmware starts"),
	    NULL, 0, &sc->sc_starts, 0, CTL_CREATE, CTL_EOL);
}

static bool
ish_suspend(device_t self, const pmf_qual_t *qual)
{
	struct ish_softc *sc = device_private(self);

	/* The PCI layer puts the function in D3, which stops the firmware. */
	mutex_enter(&sc->sc_tx_lock);
	sc->sc_up = false;
	ish_disable_dma(sc);
	mutex_exit(&sc->sc_tx_lock);
	return true;
}

static bool
ish_resume(device_t self, const pmf_qual_t *qual)
{
	struct ish_softc *sc = device_private(self);

	mutex_enter(&sc->sc_intr_lock);
	ish_queue(sc, ISH_WORK_START);
	mutex_exit(&sc->sc_intr_lock);
	return true;
}

static int
ish_match(device_t parent, cfdata_t match, void *aux)
{
	struct pci_attach_args *pa = aux;

	if (PCI_VENDOR(pa->pa_id) != PCI_VENDOR_INTEL)
		return 0;
	switch (PCI_PRODUCT(pa->pa_id)) {
	case 0xa0fc:	/* Tiger Lake LP */
	case 0x43fc:	/* Tiger Lake H */
		return 1;
	}
	return 0;
}

static void
ish_attach(device_t parent, device_t self, void *aux)
{
	struct ish_softc *sc = device_private(self);
	struct pci_attach_args *pa = aux;
	int counts[PCI_INTR_TYPE_SIZE] = {
		[PCI_INTR_TYPE_MSI] = 1,
		[PCI_INTR_TYPE_INTX] = 1,
	};
	char intrbuf[PCI_INTRSTR_LEN];
	const char *intrstr;
	pcireg_t csr, type;

	sc->sc_dev = self;
	sc->sc_pc = pa->pa_pc;
	sc->sc_tag = pa->pa_tag;
	sc->sc_states = SYSSTATE_ALL;
	mutex_init(&sc->sc_intr_lock, MUTEX_DEFAULT, IPL_VM);
	mutex_init(&sc->sc_tx_lock, MUTEX_DEFAULT, IPL_NONE);

	pci_aprint_devinfo(pa, "Integrated Sensor Hub");

	(void)pci_set_powerstate(sc->sc_pc, sc->sc_tag, PCI_PMCSR_STATE_D0);
	csr = pci_conf_read(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG);
	pci_conf_write(sc->sc_pc, sc->sc_tag, PCI_COMMAND_STATUS_REG,
	    csr | PCI_COMMAND_MEM_ENABLE | PCI_COMMAND_MASTER_ENABLE);

	type = pci_mapreg_type(sc->sc_pc, sc->sc_tag, PCI_BAR0);
	if (pci_mapreg_map(pa, PCI_BAR0, type, 0, &sc->sc_st, &sc->sc_sh,
	    NULL, &sc->sc_size) != 0 || sc->sc_size < ISH_BAR_SIZE) {
		aprint_error_dev(self, "cannot map registers\n");
		sc->sc_size = 0;
		return;
	}

	if (workqueue_create(&sc->sc_wq, device_xname(self), ish_work, sc,
	    PRI_NONE, IPL_VM, WQ_MPSAFE) != 0) {
		aprint_error_dev(self, "cannot create work queue\n");
		return;
	}

	if (pci_intr_alloc(pa, &sc->sc_ihp, counts, PCI_INTR_TYPE_MSI) != 0) {
		aprint_error_dev(self, "cannot allocate interrupt\n");
		return;
	}
	intrstr = pci_intr_string(sc->sc_pc, sc->sc_ihp[0], intrbuf,
	    sizeof(intrbuf));
	pci_intr_setattr(sc->sc_pc, &sc->sc_ihp[0], PCI_INTR_MPSAFE, true);
	sc->sc_ih = pci_intr_establish_xname(sc->sc_pc, sc->sc_ihp[0], IPL_VM,
	    ish_intr, sc, device_xname(self));
	if (sc->sc_ih == NULL) {
		aprint_error_dev(self, "cannot establish interrupt\n");
		pci_intr_release(sc->sc_pc, sc->sc_ihp, 1);
		sc->sc_ihp = NULL;
		return;
	}
	aprint_normal_dev(self, "interrupting at %s, FWSTS %#x\n", intrstr,
	    ish_read(sc, ISH_FWSTS));

	ish_sysctl_attach(sc);
	sc->sc_pmf = pmf_device_register(self, ish_suspend, ish_resume);
	if (!sc->sc_pmf)
		aprint_error_dev(self, "cannot establish power handler\n");

	config_interrupts(self, ish_attach_deferred);
}

/* Queue the start of the firmware.  The start waits for interrupts. */
static void
ish_attach_deferred(device_t self)
{
	struct ish_softc *sc = device_private(self);

	mutex_enter(&sc->sc_intr_lock);
	ish_queue(sc, ISH_WORK_START);
	mutex_exit(&sc->sc_intr_lock);
}

static int
ish_detach(device_t self, int flags)
{
	struct ish_softc *sc = device_private(self);

	if (sc->sc_pmf)
		pmf_device_deregister(self);
	sysctl_teardown(&sc->sc_log);

	mutex_enter(&sc->sc_intr_lock);
	sc->sc_dying = true;
	mutex_exit(&sc->sc_intr_lock);
	if (sc->sc_wq != NULL) {
		workqueue_wait(sc->sc_wq, &sc->sc_wk);
		workqueue_destroy(sc->sc_wq);
	}
	if (sc->sc_size != 0)
		ish_write(sc, ISH_PIMR, ish_read(sc, ISH_PIMR) & ~ISH_PIMR_INT_EN);
	if (sc->sc_ih != NULL)
		pci_intr_disestablish(sc->sc_pc, sc->sc_ih);
	if (sc->sc_ihp != NULL)
		pci_intr_release(sc->sc_pc, sc->sc_ihp, 1);
	if (sc->sc_size != 0) {
		ish_disable_dma(sc);
		ish_write(sc, ISH_HOST_COMM,
		    ish_read(sc, ISH_HOST_COMM) & ~ISH_HOST_COMM_READY);
		bus_space_unmap(sc->sc_st, sc->sc_sh, sc->sc_size);
	}
	mutex_destroy(&sc->sc_tx_lock);
	mutex_destroy(&sc->sc_intr_lock);
	return 0;
}

MODULE(MODULE_CLASS_DRIVER, ish, "pci");

#ifdef _MODULE
#include "ioconf.c"
#endif

static int
ish_modcmd(modcmd_t cmd, void *opaque)
{
	int error = 0;

	switch (cmd) {
	case MODULE_CMD_INIT:
#ifdef _MODULE
		error = config_init_component(cfdriver_ioconf_ish,
		    cfattach_ioconf_ish, cfdata_ioconf_ish);
#endif
		return error;
	case MODULE_CMD_FINI:
#ifdef _MODULE
		error = config_fini_component(cfdriver_ioconf_ish,
		    cfattach_ioconf_ish, cfdata_ioconf_ish);
#endif
		return error;
	default:
		return ENOTTY;
	}
}
