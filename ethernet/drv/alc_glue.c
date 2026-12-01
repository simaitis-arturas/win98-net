/* alc_glue.c - nic.h for FreeBSD's alc driver (freebsd/dev/alc/if_alc.c)
 * with its PHY driver (freebsd/dev/mii): the one file of drv/ that knows
 * which driver is underneath.
 *
 * FreeBSD's PCI bus code finds the card, asks the drivers which of them
 * wants it and calls that one's attach. Here the card is found already:
 * it is put on a bus of the stand-in (../../bsd/bsd_newbus.c), the three
 * drivers the imported files hold are added, and the same probe and attach
 * run. alc_attach() then does everything itself, the PHY included. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/bus.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/malloc.h>
#include <sys/mbuf.h>
#include <sys/mutex.h>
#include <sys/socket.h>
#include <sys/taskqueue.h>

#include <net/if.h>
#include <net/if_var.h>
#include <net/ethernet.h>
#include <net/if_media.h>

#include <dev/mii/mii.h>
#include <dev/mii/miivar.h>
#include <dev/pci/pcireg.h>
#include <dev/alc/if_alcreg.h>
#include <dev/alc/if_alcvar.h>

#include "port.h"
#include "look.h"
#include "nic.h"

/* what the card reads and writes by itself must not depend on the
 * compiler's defaults */
CTASSERT(sizeof(struct tx_desc) == 16);
CTASSERT(sizeof(struct rx_desc) == 8);
CTASSERT(sizeof(struct rx_rdesc) == 16);
CTASSERT(sizeof(struct ether_header) == 14);
/* an mbuf's buffer holds what the card puts into one receive buffer */
CTASSERT(RX_BUF_SIZE_MAX <= MCLBYTES);

/* What FreeBSD's loader would have collected: the DRIVER_MODULE() lines of
 * the imported files (see bsd_newbus.h). build.sh fails if the files leave
 * one that is not named here. */
#define DRIVERS(X) \
    X(alc, pci)         /* if_alc.c: the card */ \
    X(miibus, alc)      /* if_alc.c: the bus its PHY is on (the code is mii.c) */ \
    X(atphy, miibus)    /* atphy.c: the Atheros PHYs */
#define DECL_DRIVER(name, bus)  extern const struct bsd_driver_reg bsd_driver_##name##_on_##bus;
DRIVERS(DECL_DRIVER)

/* Frames the driver may hold to send, in its queue and its ring together.
 * A sent frame stays in the ring, with its packet buffer, until the driver
 * takes it back: alc does that when 153 have gathered (ALC_TX_DESC_HIWAT,
 * looked at whenever a frame is given to it) and once a second, not when
 * the chip says "sent". So the limit must lie above 153: below it the
 * driver would be full until the next second. build.sh's BSD_MBUF_MAX
 * counts on this number. */
#define NIC_TX_MAX  160
CTASSERT(NIC_TX_MAX > ALC_TX_DESC_HIWAT && NIC_TX_MAX < ALC_TX_RING_CNT - 3);

struct nic {
    device_t dev;
    struct alc_softc *sc;               /* the driver's, made by the attach */
    int polled;                         /* no interrupt line: the card must not ask */
    int quiet;                          /* the system is going down */
    volatile int asleep;                /* standby: the card may be without power */
    volatile int held;                  /* from nic_isr() until the work for it begins */
};

const char eth_name[] = "W98ALC.SYS, from FreeBSD's alc driver";

/* ---- attach, detach */
struct nic *nic_attach(void *os, void *regs, struct look *k)
{
    struct nic *n;
    struct alc_softc *sc;
    struct mii_data *mii;
    struct mii_softc *phy;
    if_t ifp;
    int err;

    k->failed = LOOK_IDENT;
    bsd_os = os;
#define ADD_DRIVER(name, bus)   bsd_driver_add(&bsd_driver_##name##_on_##bus);
    DRIVERS(ADD_DRIVER)

    n = malloc(sizeof(*n), M_DEVBUF, M_NOWAIT | M_ZERO);
    if (n == NULL)
        return NULL;
    n->dev = bsd_pci_add_card(regs);
    if (n->dev == NULL)
        goto bad;
    /* alc_probe(): is it one of the chips the driver knows? */
    if (device_probe(n->dev) != 0)
        goto bad;
    strlcpy(k->chip, device_get_desc(n->dev) != NULL ? device_get_desc(n->dev) : "", sizeof(k->chip));
    k->stage = LOOK_IDENT;

    /* alc_attach(): the PHY and the chip reset, the rings, the address,
     * the PHY's driver. It cleans up after itself if it fails */
    k->failed = LOOK_ATTACH;
    err = device_attach(n->dev);
    bsd_run_pending();
    if (err != 0) {
        k->error = err;
        goto bad;
    }
    sc = n->sc = device_get_softc(n->dev);
    ifp = sc->alc_ifp;

    /* The driver offers the system checksums, TSO and VLAN tags done by the
     * card, and turns most of it on. Windows 98 uses none of it: all off,
     * so that a frame goes out and comes in as it is (a VLAN tag included). */
    if_setcapenable(ifp, if_getcapenable(ifp) & IFCAP_LINKSTATE);
    if_sethwassist(ifp, 0);

    memcpy(k->mac, sc->alc_eaddr, ETHER_ADDR_LEN);
    k->chip_rev = (uint32_t)sc->alc_chip_rev;
    mii = device_get_softc(sc->alc_miibus);
    phy = LIST_FIRST(&mii->mii_phys);
    if (phy != NULL) {
        device_t *list;
        int count;

        /* what the PHY says it can do, less what the driver takes away
         * for this chip (no gigabit on the Fast Ethernet ones) */
        {
            u_int c = phy->mii_capabilities, x = phy->mii_extcapabilities;
            int m10 = (c & (BMSR_10THDX | BMSR_10TFDX)) != 0, m100 = (c & (BMSR_100TXHDX | BMSR_100TXFDX)) != 0;
            int m1000 = (c & BMSR_EXTSTAT) && (x & (EXTSR_1000THDX | EXTSR_1000TFDX)) != 0;
            int half = (c & (BMSR_10THDX | BMSR_100TXHDX)) != 0 || (m1000 && (x & EXTSR_1000THDX));
            int full = (c & (BMSR_10TFDX | BMSR_100TXFDX)) != 0 || (m1000 && (x & EXTSR_1000TFDX));

            snprintf(k->supports, sizeof(k->supports), "%s%s%s%s%s Mbit/s, %s duplex%s",
                m10 ? "10" : "", m10 && (m100 || m1000) ? (m100 && m1000 ? ", " : " and ") : "",
                m100 ? "100" : "", m100 && m1000 ? " and " : "", m1000 ? "1000" : "",
                half && full ? "half and full" : full ? "full" : "half",
                (c & BMSR_ANEG) ? ", autonegotiation" : "");
        }
        k->phy_oui = phy->mii_mpd_oui;
        k->phy_model = (uint16_t)phy->mii_mpd_model;
        k->phy_rev = (uint16_t)phy->mii_mpd_rev;
        /* the PHY's own device: the first child of the miibus */
        if (device_get_children(sc->alc_miibus, &list, &count) == 0) {
            if (count > 0)
                strlcpy(k->phy, device_get_nameunit(list[0]), sizeof(k->phy));
            free(list, M_TEMP);
        }
    }
    k->failed = 0;
    k->stage = LOOK_ATTACH;
    return n;

bad:
    if (n->dev != NULL)
        bsd_pci_remove_card(n->dev);
    free(n, M_DEVBUF);
    return NULL;
}

void nic_detach(struct nic *n)
{
    if (n == NULL)
        return;
    /* from here nic_isr() says "not mine" */
    n->sc = NULL;
    /* alc_detach(): stops the card, frees the rings and the PHY's devices,
     * powers the PHY down */
    bsd_pci_remove_card(n->dev);
    bsd_run_pending();
    free(n, M_DEVBUF);
}

struct ifnet *nic_ifp(struct nic *n)
{
    return n->sc->alc_ifp;
}

/* ---- the interrupt
 * FreeBSD's handler, alc_intr(), reads the card's reasons, holds its
 * interrupts off and queues the task that does the work (alc_int_task()),
 * which turns them on again at its end. A Windows 98 interrupt handler may
 * come in the middle of anything, and the stand-in's task queues are lists
 * without a lock: so alc_intr() itself is not called. nic_isr() does its
 * two register accesses, and the task is queued later, by nic_dpc(), from
 * where every other call comes from.
 *
 * (The driver gives alc_intr() to bus_setup_intr(); the stand-in keeps it
 * and never calls it. For the AR8151 with the "MT" flag alc_intr() does not
 * touch the registers at all; such a card would have to be polled.)
 *
 * One thing is added to what alc_intr() does. The card's line is shared
 * with other devices (IRQ 11 on the VAIO), and Windows asks the handlers on
 * a line one after the other until one says "mine": saying so for somebody
 * else's interrupt keeps that device from being served. Between nic_isr()
 * and the end of the task the card's interrupts are held off, but its
 * reasons go on collecting (a frame comes in), and alc_intr() would say
 * "mine" to anything. Two things keep nic_isr() from that:
 *
 * - its own mark, "held", from the moment it took an interrupt until the
 *   work for it begins. This needs nothing of the chip.
 * - the chip's "held off" bit, if it reads back from the status register
 *   as it was written, for the time the task itself runs. That is not
 *   known for the AR8132 (Linux's atl1c tests the bit, but only after
 *   masking it away). If it does not read back, an interrupt of another
 *   device that comes while the task runs can be taken for ours once: the
 *   mark is then set, the next ask on the line is answered "not mine", and
 *   the other device is served.
 *
 * The chip's bit is also set while the interface is down (alc_stop()). */
int nic_isr(struct nic *n)
{
    struct alc_softc *sc = n->sc;
    uint32_t status;

    if (sc == NULL || n->asleep || n->polled || n->quiet || sc->alc_res[0] == NULL)
        return 0;
    if (n->held)
        return 0;
    status = CSR_READ_4(sc, ALC_INTR_STATUS);
    if ((status & INTR_DIS_INT) != 0 || (status & ALC_INTRS) == 0)
        return 0;
    CSR_WRITE_4(sc, ALC_INTR_STATUS, INTR_DIS_INT);
    n->held = 1;
    return 1;
}

static int nic_running(struct nic *n)
{
    return n->sc != NULL && !n->quiet && !n->asleep && n->sc->alc_ifp != NULL &&
        (if_getdrvflags(n->sc->alc_ifp) & IFF_DRV_RUNNING) != 0;
}

void nic_dpc(struct nic *n)
{
    struct alc_softc *sc = n->sc;

    if (sc == NULL || n->quiet || n->asleep || sc->alc_tq == NULL)
        return;
    /* before the task, not after: the task turns the card's interrupts on
     * at its end, and one that comes right then must find nic_isr() ready */
    n->held = 0;
    taskqueue_enqueue(sc->alc_tq, &sc->alc_int_task);
    bsd_run_pending();
}

void nic_set_polled(struct nic *n, int polled)
{
    n->polled = polled;
}

/* The task looks at the receive ring only if the card's status says
 * "received", except when the driver's own "there is more" mark is set.
 * That mark is set here, so the ring is looked at whatever the status says:
 * the task clears every reason when it turns the interrupts on again, and
 * a frame that came just then would wait for the next one otherwise.
 *
 * (This run of the task has the same gap at its own end, a few register
 * accesses wide; what falls into it waits for the next tick.)
 *
 * A polled card is kept from asking: the driver sets the interrupt mask
 * every time it starts the chip, so it is cleared again every time. */
void nic_poll(struct nic *n)
{
    struct alc_softc *sc = n->sc;

    if (!nic_running(n))
        return;
    if (n->polled)
        CSR_WRITE_4(sc, ALC_INTR_MASK, 0);
    sc->alc_morework = 1;
    n->held = 0;                        /* as nic_dpc(); and should its call ever not come */
    taskqueue_enqueue(sc->alc_tq, &sc->alc_int_task);
    bsd_run_pending();
}

/* What alc_stop() does first, and no more: no waiting, nothing freed. */
void nic_quiet(struct nic *n)
{
    struct alc_softc *sc = n->sc;
    uint32_t reg;

    n->quiet = 1;
    /* asleep: the driver's suspend has stopped the chip already, and the
     * card may be without power */
    if (sc == NULL || n->asleep || sc->alc_res[0] == NULL)
        return;
    CSR_WRITE_4(sc, ALC_INTR_MASK, 0);
    CSR_WRITE_4(sc, ALC_INTR_STATUS, 0xFFFFFFFF);       /* all reasons cleared, and held off */
    reg = CSR_READ_4(sc, ALC_RXQ_CFG);
    CSR_WRITE_4(sc, ALC_RXQ_CFG, reg & ~RXQ_CFG_ENB);
    reg = CSR_READ_4(sc, ALC_TXQ_CFG);
    CSR_WRITE_4(sc, ALC_TXQ_CFG, reg & ~TXQ_CFG_ENB);
    reg = CSR_READ_4(sc, ALC_MAC_CFG);
    CSR_WRITE_4(sc, ALC_MAC_CFG, reg & ~(MAC_CFG_TX_ENB | MAC_CFG_RX_ENB));
}

/* ---- standby
 * FreeBSD's bus code calls the driver's device_suspend and device_resume
 * methods; so does this, through the stand-in (alc_suspend(), alc_resume()).
 *
 * alc_suspend() stops the chip (alc_stop()) and sets it up for the sleep
 * (alc_setwol()). The stand-in has told the driver that the card has no
 * power management (pci_has_pm() is 0, so ALC_FLAG_PM is never set): it
 * then takes the branch "disable WOL", which clears the wake-up register,
 * powers the PHY down and stops the chip's clock, and asks for no PME.
 * Nothing wakes the computer.
 *
 * alc_resume() resets the PHY and, if the interface is up, runs the same
 * alc_init_locked() as "ifconfig up": master reset, station address, rings,
 * filter, the PHY's negotiation. What only alc_attach() loads is not loaded
 * again (alc_init_pcie(): the PCI Express error and link registers), in
 * FreeBSD as here. */
void nic_suspend(struct nic *n)
{
    if (n->sc == NULL || n->quiet)
        return;
    /* first: an interrupt of another device on the line must find
     * nic_isr() keeping away from now on */
    n->asleep = 1;
    n->held = 0;
    (void)DEVICE_SUSPEND(n->dev);
    bsd_run_pending();
}

void nic_resume(struct nic *n)
{
    if (n->sc == NULL || n->quiet)
        return;
    /* before, not after: alc_init_locked() ends by turning the card's
     * interrupts on, and nic_isr() must take one that comes at once */
    n->asleep = 0;
    n->held = 0;
    (void)DEVICE_RESUME(n->dev);
    bsd_run_pending();
}

/* The chip's own identity and revision (the upper half of its master
 * register), which the driver read when it attached and which no reset
 * changes; a card that is not there reads as all ones */
int nic_present(struct nic *n)
{
    struct alc_softc *sc = n->sc;
    uint32_t rev;

    if (sc == NULL || sc->alc_res[0] == NULL)
        return 0;
    rev = CSR_READ_4(sc, ALC_MASTER_CFG) >> MASTER_CHIP_REV_SHIFT;
    return rev == (uint32_t)sc->alc_chip_rev && rev != 0xffff;
}

/* The register that tells: where the transmit ring is (the low half of its
 * address). alc_init_locked() writes it every time it starts the chip,
 * before it marks the interface as running, and nothing else writes it:
 * not alc_stop(), not the link's coming and going, not the interrupt work.
 * Every reset of the chip the driver does (the watchdog's, the one after a
 * DMA error) is inside one alc_init_locked() with the mark taken away
 * first, and that runs from beginning to end within one call from outside:
 * a call that comes between two others never sees the register between the
 * reset and the write. The value is the address of memory for DMA, aligned
 * to 16 bytes: not 0 and not all ones. Polling changes nothing here (it is
 * the interrupt mask that is 0 on a polled card, which is why that
 * register is no use for this). A chip that was without power has 0 here; a
 * card whose memory range is switched off reads as all ones. */
int nic_lost(struct nic *n)
{
    struct alc_softc *sc = n->sc;
    uint32_t ring;

    if (!nic_running(n) || sc->alc_res[0] == NULL)
        return 0;
    ring = CSR_READ_4(sc, ALC_TDL_HEAD_ADDR_LO);
    return ring == 0 || ring == 0xFFFFFFFFu;
}

int nic_tx_room(struct nic *n)
{
    struct alc_softc *sc = n->sc;

    return nic_running(n) && sc->alc_cdata.alc_tx_cnt + sc->alc_ifp->if_snd.ifq_len < NIC_TX_MAX;
}

void nic_get_stats(struct nic *n, struct nic_stats *s)
{
    const struct alc_hw_stats *h;
    if_t ifp;

    memset(s, 0, sizeof(*s));
    if (n->sc == NULL)
        return;
    h = &n->sc->alc_stats;
    ifp = n->sc->alc_ifp;
    s->rx_frames = h->rx_frames;
    /* the driver's own sums: the chip's error counters; and for sending
     * also the times its watchdog had to start the chip again */
    s->rx_errors = (uint32_t)if_getcounter(ifp, IFCOUNTER_IERRORS);
    s->tx_errors = (uint32_t)if_getcounter(ifp, IFCOUNTER_OERRORS);
    s->rx_no_buffer = h->rx_fifo_oflows + h->rx_rrs_errs + (uint32_t)if_getcounter(ifp, IFCOUNTER_IQDROPS);
    s->rx_align_errors = h->rx_alignerrs;
    s->tx_frames = h->tx_frames;
    s->tx_one_collision = h->tx_single_colls;
    s->tx_more_collisions = h->tx_multi_colls;
}
