/* ath_glue.c - chip.h for FreeBSD's Atheros driver (freebsd/dev/ath/if_ath*.c):
 * the one file of full/ that knows which driver is underneath. The model is FreeBSD's sys/dev/ath/if_ath_pci.c
 * (ath_pci_attach(), ath_pci_detach()). */
#include "opt_ath.h"
#include "opt_wlan.h"

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/errno.h>
#include <sys/bus.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/mbuf.h>
#include <machine/bus.h>

#include <net/if.h>
#include <net/if_var.h>
#include <net/if_media.h>
#include <net/ethernet.h>

#include <net80211/ieee80211_var.h>

#include <dev/ath/if_athvar.h>
#include <dev/ath/ath_hal/ah_devid.h>
#include <dev/ath/ath_hal/ar5416/ar5416reg.h>

#include "port.h"
#include "ieee80211_port.h"
#include "look.h"
#include "wifi.h"
#include "chip.h"

/* if_ath.c's tunables: how many buffers ath_attach() allocates */
extern int ath_rxbuf, ath_txbuf, ath_txbuf_mgmt;

/* the layout of what goes on the air and to the card must not depend on the
 * compiler's defaults (mingw's -mms-bitfields would change packed structures) */
CTASSERT(sizeof(struct ieee80211_frame) == 24);
CTASSERT(sizeof(struct ieee80211_qosframe_addr4) == 32);
CTASSERT(sizeof(struct ether_header) == 14);
CTASSERT(sizeof(struct ieee80211_qosframe) == 26);

/* the driver's softc, and around it what if_ath_pci.c keeps in
 * struct ath_pci_softc */
struct chip {
    struct ath_softc sc;                /* first: the two are the same pointer */
    struct bsd_device dev;
    /* the HAL's own functions, where the driver now finds ours */
    HAL_BOOL (*hal_intrpend)(struct ath_hal *);
    HAL_BOOL (*hal_getisr)(struct ath_hal *, HAL_INT *);
    HAL_INT (*hal_setints)(struct ath_hal *, HAL_INT);
    HAL_STATUS (*hal_procrx)(struct ath_hal *, struct ath_desc *, uint32_t, struct ath_desc *, uint64_t,
        struct ath_rx_status *);
    int polled;                         /* no interrupt line: the card must not ask */
    int rx_off_polls;                   /* polls in a row that found the receiver stopped */
    int rx_kick_at;                     /* tick of the last restart we asked for */
    int in_poll;
    int asleep;                         /* between chip_suspend() and chip_resume() */
    uint32_t srev;                      /* the chip's revision register, as read at the attach */
    /* from chip_isr() to chip_dpc() */
    volatile uint32_t isr_status;
    volatile uint32_t isr_pending;
};

/* ---- the interrupt
 * FreeBSD runs ath_intr() in a thread of its own, which may take its time.
 * A Windows 98 interrupt handler may not: chip_isr() only asks the chip
 * why (which clears the reasons there), keeps the answer and holds the
 * card's interrupts off; ath_intr() runs later, from chip_dpc(), and
 * gets the kept answer through these three, which stand in the HAL's table
 * in place of ah_isInterruptPending, ah_getPendingInterrupts and
 * ah_getTxIntrQueue. */
static HAL_BOOL glue_intrpend(struct ath_hal *ah)
{
    struct chip *af = (struct chip *)ah->ah_sc;

    return af->isr_pending ? AH_TRUE : AH_FALSE;
}

static HAL_BOOL glue_getisr(struct ath_hal *ah, HAL_INT *masked)
{
    struct chip *af = (struct chip *)ah->ah_sc;

    af->isr_pending = 0;
    /* one instruction: chip_isr() may come at any time and add to it */
    *masked = (HAL_INT)__sync_lock_test_and_set(&af->isr_status, 0);
    return AH_TRUE;
}

/* "Which transmit queues did the interrupts name?" The HAL collects that in
 * its own state when the reasons are read, which is now in the interrupt
 * handler, while this is asked later: taking it out there could lose a
 * queue. So every queue the caller asks about counts as named; the driver
 * then looks at each of its queues, and finds nothing on an idle one. */
static void glue_gettxintrtxqs(struct ath_hal *ah, uint32_t *txqs)
{
}

/* Without an interrupt line the card's own switch stays off, whatever mask
 * the driver sets: the reasons still collect in the chip, for chip_poll() */
static HAL_INT glue_setints(struct ath_hal *ah, HAL_INT ints)
{
    struct chip *af = (struct chip *)ah->ah_sc;

    if (af->polled)
        ints &= ~HAL_INT_GLOBAL;
    return af->hal_setints(ah, ints);
}

/* A protected frame for which the chip found no key ("key miss") comes
 * out of it as it was on the air. FreeBSD's driver passes it on, and
 * net80211, whose key says "the chip decrypts", takes it for decrypted: the
 * cipher text would go up as data. Here the chip's report is turned into
 * "could not be decrypted", which the driver counts and drops. (It happens
 * between the handshake and the keys, and when a group key changes.) */
static HAL_STATUS glue_procrx(struct ath_hal *ah, struct ath_desc *ds, uint32_t pa, struct ath_desc *nds,
    uint64_t tsf, struct ath_rx_status *rs)
{
    struct chip *af = (struct chip *)ah->ah_sc;
    HAL_STATUS status = af->hal_procrx(ah, ds, pa, nds, tsf, rs);

    if (status == HAL_OK && (rs->rs_status & HAL_RXERR_KEYMISS)) {
        rs->rs_status = (rs->rs_status & ~HAL_RXERR_KEYMISS) | HAL_RXERR_DECRYPT;
        if (rs->rs_keyix == HAL_RXKEYIX_INVALID)
            rs->rs_keyix = 0;           /* "a key was tried": else the driver lets it through */
    }
    return status;
}

void chip_set_polled(struct chip *af, int polled)
{
    af->polled = polled;
}

/* What an interrupt would have said, for a card that is not asked through
 * one (or was, and the interrupt got lost). Finished frames are found by
 * their descriptors, so "receive" and "transmit" can always be said. With
 * an interrupt line only that is done: the chip's reasons are then the
 * interrupt handler's to read. Without one they are read here. */
static void glue_collect(struct chip *af)
{
    struct ath_softc *sc = &af->sc;
    struct ath_hal *ah = sc->sc_ah;
    HAL_INT status = HAL_INT_RX | HAL_INT_TX;

    if (af->polled) {
        HAL_INT chip = 0;

        if (af->hal_intrpend(ah) && af->hal_getisr(ah, &chip))
            status |= chip;
        /* If the chip does not show its reasons while its interrupts are
         * off, a receiver that ran out of buffers would stay stopped: the
         * chip takes "receive enable" back when that happens. Seen three
         * times in a row, and not more than once a second: start it again */
        if (sc->sc_running && !(port_reg_read(sc->sc_sh, AR_CR) & AR_CR_RXE)) {
            if (++af->rx_off_polls >= 3 && (u_int)(ticks - af->rx_kick_at) >= (u_int)hz) {
                af->rx_off_polls = 0;
                af->rx_kick_at = ticks;
                status |= HAL_INT_RXEOL;
            }
        } else
            af->rx_off_polls = 0;
    }
    __sync_fetch_and_or(&af->isr_status, (uint32_t)status);
    af->isr_pending = 1;
}

void chip_poll(struct chip *af)
{
    struct ath_softc *sc = &af->sc;

    if (sc->sc_ah == NULL || sc->sc_invalid || af->hal_intrpend == NULL || !sc->sc_running)
        return;
    glue_collect(af);
    chip_dpc(af);
}

/* bsd_sleep_poll: FreeBSD's code waits, for a frame to have been sent (the
 * "we are away" frame before a background scan leaves the channel) or for
 * the driver's other threads to finish. There are no other threads, and no
 * interrupt work is done while one entry runs: so the waiting itself takes
 * in what the card has finished, as chip_poll() does, and runs the
 * driver's own task queue (not net80211's: in FreeBSD that is the thread
 * which is waiting). */
static struct chip *the_card;

static void glue_sleep_poll(void)
{
    struct chip *af = the_card;
    struct ath_softc *sc;

    if (af == NULL || af->in_poll)
        return;
    sc = &af->sc;
    if (sc->sc_ah == NULL || sc->sc_invalid || af->hal_intrpend == NULL || !sc->sc_running ||
        sc->sc_inreset_cnt)
        return;
    af->in_poll = 1;
    glue_collect(af);
    ath_intr(sc);
    taskqueue_drain_all(sc->sc_tq);
    af->in_poll = 0;
}

int chip_isr(struct chip *af)
{
    struct ath_softc *sc = &af->sc;
    struct ath_hal *ah = sc->sc_ah;
    HAL_INT status = 0;

    if (ah == NULL || sc->sc_invalid || af->hal_intrpend == NULL || af->polled || !af->hal_intrpend(ah))
        return 0;
    /* the reasons, then the same three registers
     * the HAL writes to disable the card's interrupts, and none of the
     * HAL's state */
    af->hal_getisr(ah, &status);
    __sync_fetch_and_or(&af->isr_status, (uint32_t)status);
    af->isr_pending = 1;
    port_reg_write(sc->sc_sh, AR_IER, AR_IER_DISABLE);
    (void)port_reg_read(sc->sc_sh, AR_IER);
    port_reg_write(sc->sc_sh, AR_INTR_ASYNC_ENABLE, 0);
    (void)port_reg_read(sc->sc_sh, AR_INTR_ASYNC_ENABLE);
    port_reg_write(sc->sc_sh, AR_INTR_SYNC_ENABLE, 0);
    (void)port_reg_read(sc->sc_sh, AR_INTR_SYNC_ENABLE);
    return 1;
}

void chip_dpc(struct chip *af)
{
    struct ath_softc *sc = &af->sc;

    ath_intr(sc);
    /* chip_isr() turned the card's interrupts off behind the HAL's back:
     * on again, with the mask the driver wants now (ath_intr() may have
     * changed it). Not if the driver itself has them off: stopped, or gone */
    if (sc->sc_ah != NULL && !sc->sc_invalid && sc->sc_running)
        ath_hal_intrset(sc->sc_ah, sc->sc_imask);
    bsd_run_pending();
}

/* ---- attach, detach */
const char wifi_name[] = "W98ATH.SYS, from FreeBSD's driver";

/* why the HAL refused: asked again, for its own reason */
static void glue_why(void *regs, struct look *k)
{
    HAL_OPS_CONFIG cfg;
    HAL_STATUS st = HAL_OK;
    struct ath_hal *ah;

    memset(&cfg, 0, sizeof(cfg));
    ah = ath_hal_attach(k->pci_device, NULL, NULL, regs, NULL, &cfg, &st);
    k->hal_status = st;
    if (ah != NULL)
        ath_hal_detach(ah);
}

struct chip *chip_attach(void *os, void *regs, struct look *k)
{
    struct chip *af;
    struct ath_softc *sc;
    struct ath_hal *ah;
    int err;

    k->failed = LOOK_IDENT;
    k->srev = port_reg_read(regs, AR_SREV);
    if (k->pci_vendor != ATHEROS_VENDOR_ID || !ath_hal_probe(k->pci_vendor, k->pci_device))
        return NULL;
    k->stage = LOOK_IDENT;
    /* the driver's own attach does the next three stages in one go: the
     * HAL, the channels, the buffers and queues */
    k->failed = LOOK_ATTACH;

    bsd_os = os;
    bsd_net80211_init();

    af = malloc(sizeof(*af), M_DEVBUF, M_NOWAIT | M_ZERO);
    if (af == NULL) {
        err = ENOMEM;
        goto bad;
    }
    sc = &af->sc;
    af->dev.dv_name = "ath";
    af->dev.dv_unit = 0;
    strlcpy(af->dev.dv_nameunit, "ath0", sizeof(af->dev.dv_nameunit));
    af->dev.dv_softc = sc;
    sc->sc_dev = &af->dev;
    /* STUB: the quirks of particular cards (if_ath_pci_devlist.h) go by the
     * PCI subsystem IDs, which we are not told. For the AR9285 there is one
     * entry, an AzureWave card's (1A3B:2C37, ATH_PCI_BT_ANT_DIV); the
     * VAIO's is 105B:E017 */
    sc->sc_pci_devinfo = 0;
    sc->sc_st = NULL;
    sc->sc_sh = regs;
    /* until the HAL is set up, interrupts are not ours */
    sc->sc_invalid = 1;

    ATH_LOCK_INIT(sc);
    ATH_PCU_LOCK_INIT(sc);
    ATH_RX_LOCK_INIT(sc);
    ATH_TX_LOCK_INIT(sc);
    ATH_TXSTATUS_LOCK_INIT(sc);

    err = bus_dma_tag_create(bus_get_dma_tag(sc->sc_dev), 1, 0,
        BUS_SPACE_MAXADDR_32BIT, BUS_SPACE_MAXADDR, NULL, NULL,
        0x3ffff, ATH_MAX_SCATTER, 0x3ffff, BUS_DMA_ALLOCNOW, NULL, NULL, &sc->sc_dmat);
    if (err != 0)
        goto bad1;

    /* FreeBSD's defaults (512 buffers each way) are an access point's. One
     * station: 80 to receive into (an aggregate is at most 64 frames), 64
     * to send from (a block-ack window), 16 for our own management frames */
    ath_rxbuf = 80;
    ath_txbuf = 64;
    ath_txbuf_mgmt = 16;

    err = ath_attach(k->pci_device, sc);
    if (err != 0) {
        /* how far it came: ath_attach() leaves these as they were when it gave up */
        if (sc->sc_ah == NULL)
            glue_why(regs, k);
        else {
            k->stage = LOOK_ATTACH;
            k->nchans = sc->sc_ic.ic_nchans;
            k->failed = k->nchans > 0 ? LOOK_MEMORY : LOOK_CHANNELS;
            if (k->nchans > 0)
                k->stage = LOOK_CHANNELS;
        }
        goto bad2;
    }

    /* how many frames may wait for one station: FreeBSD takes a quarter of
     * the buffers (there may be many stations). Here there is one access
     * point: all but a reserve (FreeBSD: sysctl dev.ath.0.txq_node_maxdepth) */
    sc->sc_txq_node_maxdepth = ath_txbuf - sc->sc_txq_data_minfree - 6;

    ah = sc->sc_ah;
    af->hal_intrpend = ah->ah_isInterruptPending;
    af->hal_getisr = ah->ah_getPendingInterrupts;
    ah->ah_isInterruptPending = glue_intrpend;
    ah->ah_getPendingInterrupts = glue_getisr;
    ah->ah_getTxIntrQueue = glue_gettxintrtxqs;
    af->hal_procrx = ah->ah_procRxDesc;
    ah->ah_procRxDesc = glue_procrx;
    af->hal_setints = ah->ah_setInterrupts;
    ah->ah_setInterrupts = glue_setints;
    the_card = af;
    bsd_sleep_poll = glue_sleep_poll;

    /* the modes whose net80211 files are not built (ieee80211_port.c) */
    sc->sc_ic.ic_caps &= ~(IEEE80211_C_IBSS | IEEE80211_C_HOSTAP | IEEE80211_C_AHDEMO |
        IEEE80211_C_WDS | IEEE80211_C_MBSS | IEEE80211_C_TDMA);

    bsd_run_pending();

    k->hal_status = HAL_OK;
    k->srev = af->srev = port_reg_read(regs, AR_SREV);
    strlcpy(k->chip, ath_hal_mac_name(ah) != NULL ? ath_hal_mac_name(ah) : "", sizeof(k->chip));
    k->regdomain = (uint16_t)sc->sc_eerd;
    k->stage = LOOK_ATTACH;
    return af;

bad2:
    bus_dma_tag_destroy(sc->sc_dmat);
bad1:
    ATH_TXSTATUS_LOCK_DESTROY(sc);
    ATH_PCU_LOCK_DESTROY(sc);
    ATH_RX_LOCK_DESTROY(sc);
    ATH_TX_LOCK_DESTROY(sc);
    ATH_LOCK_DESTROY(sc);
    free(af, M_DEVBUF);
bad:
    return NULL;
}

void chip_detach(struct chip *af)
{
    struct ath_softc *sc;

    if (af == NULL)
        return;
    sc = &af->sc;
    /* from here chip_isr() says "not mine" (ath_detach() takes the HAL
     * away while it runs) */
    af->hal_intrpend = NULL;
    if (the_card == af) {
        the_card = NULL;
        bsd_sleep_poll = NULL;
    }
    ath_detach(sc);
    bsd_run_pending();

    bus_dma_tag_destroy(sc->sc_dmat);
    if (sc->sc_eepromdata)
        free(sc->sc_eepromdata, M_TEMP);

    ATH_TXSTATUS_LOCK_DESTROY(sc);
    ATH_PCU_LOCK_DESTROY(sc);
    ATH_RX_LOCK_DESTROY(sc);
    ATH_TX_LOCK_DESTROY(sc);
    ATH_LOCK_DESTROY(sc);
    free(af, M_DEVBUF);
}

/* ---- what the layer above asks about the card */

struct ieee80211com *chip_ic(struct chip *af)
{
    return &af->sc.sc_ic;
}

int chip_running(struct chip *af)
{
    return af->sc.sc_running;
}

/* the chip's interrupts off, its DMA stopped;
 * and from now on the driver keeps away from the card (sc_invalid,
 * FreeBSD's mark for "the card is gone") */
void chip_quiet(struct chip *af)
{
    struct ath_softc *sc = &af->sc;
    struct ath_hal *ah = sc->sc_ah;
    int q;

    sc->sc_invalid = 1;
    ath_hal_intrset(ah, 0);
    for (q = 0; q < HAL_NUM_TX_QUEUES; q++)
        if (ATH_TXQ_SETUP(sc, q))
            ath_hal_stoptxdma(ah, (u_int)q);
    ath_hal_stoppcurecv(ah);
    ath_hal_setrxfilter(ah, 0);
    ath_hal_stopdmarecv(ah);
}

/* ---- standby
 * The model is again if_ath_pci.c: ath_pci_suspend() is ath_suspend(), and
 * ath_pci_resume() is ath_pci_setup() and ath_resume().
 *
 * ath_suspend() stops every interface that is up and marks it to be
 * started again (ieee80211_suspend_all()); with the last one down the
 * driver stops the chip and puts it into its deepest sleep. Then it turns
 * the chip's interrupts off, blocks its own task queue and switches the
 * PCI Express part of the chip off. Three things are added here:
 *
 * - The driver believes the chip is awake. One that lost power behind its
 *   back is not, and its registers above 8000h are not to be had until it
 *   is: so the chip is woken first, with the chip layer's own call. On a
 *   chip that is awake this changes nothing.
 * - FreeBSD's own note in ath_suspend(): "ensure sc_invalid is 1". That is
 *   the driver's mark for "the card is gone", which keeps its other
 *   entries from the registers, and chip_isr() and chip_poll() with them.
 *   It is set after ath_suspend(), not before: the driver's stop does its
 *   work on the chip only without it.
 * - An interrupt that chip_isr() took and chip_dpc() has not worked on is
 *   forgotten. */
void chip_suspend(struct chip *af)
{
    struct ath_softc *sc = &af->sc;

    if (sc->sc_ah == NULL || af->asleep)
        return;
    if (!sc->sc_invalid && sc->sc_cur_powerstate == HAL_PM_AWAKE)
        ath_hal_setpower(sc->sc_ah, HAL_PM_AWAKE);
    ath_suspend(sc);
    bsd_run_pending();
    sc->sc_invalid = 1;
    af->asleep = 1;
    af->isr_status = 0;
    af->isr_pending = 0;
    af->rx_off_polls = 0;
}

/* ath_pci_setup() makes the cache line size and the latency timer what the
 * driver wants and clears the "retry timeout" byte (41h of the
 * configuration space) "to keep PCI Tx retries from interfering with C3 CPU
 * state". The first two are in the header that the caller has put back as
 * it was when Windows started the card, and are left at that. The byte is
 * written as FreeBSD writes it, for all its Atheros cards. (The name is from
 * the PCI cards. On a PCI Express chip like the AR9285 the byte may belong
 * to the list of capabilities and take no write; what the VAIO's card has
 * there has not been looked at. Our attach never wrote it.)
 *
 * ath_resume() wakes the chip, resets it onto the channel it was on, loads
 * the key cache from net80211's keys and starts the interfaces marked at
 * the suspend (ieee80211_resume_all()): the first one up makes the driver
 * start the chip (ath_init(), which it does only without the "gone" mark).
 * The HAL's table still holds the glue's functions in place of its own
 * (see "the interrupt" above): a reset does not write the table. On a
 * polled card the driver's ath_hal_intrset() goes through glue_setints()
 * as before and the chip's own switch stays off.
 *
 * (ath_suspend() blocked the driver's task queue, and ath_resume() does not
 * unblock it: the driver does that at the next change of channel, which is
 * the scan that comes before anything is joined. Until then what the chip
 * receives waits, as it does whenever no network is joined: the driver
 * blocks the queue itself when its last interface leaves a network.) */
void chip_resume(struct chip *af)
{
    struct ath_softc *sc = &af->sc;
    uint8_t zero = 0;

    if (sc->sc_ah == NULL || !af->asleep)
        return;
    (void)port_pci_write(bsd_os, 0x41, &zero, 1);       /* PCIR_RETRY_TIMEOUT */
    sc->sc_invalid = 0;
    af->asleep = 0;
    ath_resume(sc);
    bsd_run_pending();
}

/* The chip's revision register: outside the part of the chip that sleeps
 * (it is the first register read at the attach, before the chip layer has
 * woken anything), and no reset changes it */
int chip_present(struct chip *af)
{
    uint32_t srev = port_reg_read(af->sc.sc_sh, AR_SREV);

    return srev == af->srev && srev != 0xffffffffu;
}

/* The register that tells: AR_STA_ID1, the upper half of the station's
 * address with the chip's station settings above it. Every reset the chip
 * layer does (ar5416Reset(): the start, each change of channel in a scan,
 * the watchdog's, the one at a resume) ends with this register written
 * anew: the last two bytes of our address, and with them the bit "RTS with
 * the default antenna", always. Everything else that writes it changes
 * single bits of what it read (the power-save bit, the antenna, the rate
 * of acknowledgements) and leaves these alone. So once the driver has
 * started the chip the bit is set and the address is ours: the register is
 * never 0 and never all ones, with an interrupt line or polled.
 *
 * A reset itself clears the register for a moment. It runs from beginning
 * to end inside one call from outside (the driver counts itself into
 * sc_inreset_cnt for it; looked at here all the same), and this is called
 * between two such calls. The driver must believe the chip awake too: the
 * registers from 8000h on read as something else while the chip sleeps
 * (Linux's ath9k takes DEADBEEFh in such a register for "failed to wake
 * up"). It keeps it awake whenever an interface is up; net80211's power
 * saving, which nothing turns on here, would be the exception.
 *
 * A chip that was without power has lost the address: it reads 0 there,
 * or, not being awake, that other value; a card whose memory range is
 * switched off reads as all ones. All of these are "not ours". */
int chip_lost(struct chip *af)
{
    struct ath_softc *sc = &af->sc;
    uint8_t mac[IEEE80211_ADDR_LEN];
    uint32_t id1;

    if (sc->sc_ah == NULL || sc->sc_invalid || !sc->sc_running || sc->sc_inreset_cnt != 0 ||
        sc->sc_cur_powerstate != HAL_PM_AWAKE)
        return 0;
    ath_hal_getmac(sc->sc_ah, mac);     /* the address the chip layer writes at a reset */
    id1 = port_reg_read(sc->sc_sh, AR_STA_ID1);
    return id1 == 0xffffffffu || !(id1 & AR_STA_ID1_RTS_USE_DEF) ||
        (id1 & 0xffff) != (uint32_t)(mac[4] | mac[5] << 8);
}

/* the driver drops what it has no buffer for, and what is more than may
 * wait for one station */
int chip_tx_room(struct chip *af, struct ieee80211_node *ni)
{
    struct ath_softc *sc = &af->sc;

    return sc->sc_txbuf_cnt > sc->sc_txq_data_minfree &&
        (int)ATH_NODE(ni)->an_swq_depth < sc->sc_txq_node_maxdepth;
}

void chip_get_stats(struct chip *af, struct chip_stats *s)
{
    const struct ath_stats *as = &af->sc.sc_stats;

    s->rx_frames = as->ast_rx_packets;
    s->rx_crc_err = as->ast_rx_crcerr;
    s->rx_bad_crypt = as->ast_rx_badcrypt;
    s->rx_bad_mic = as->ast_rx_badmic;
    s->rx_restarts = as->ast_rxeol + as->ast_rxorn;
    s->tx_frames = as->ast_tx_packets + as->ast_tx_mgmt + as->ast_tx_raw;
    s->tx_failed = as->ast_tx_xretries;
    s->tx_retries = as->ast_tx_shortretry + as->ast_tx_longretry;
    s->tx_timeouts = as->ast_watchdog;
    s->resets = as->ast_hardware + as->ast_watchdog + as->ast_bstuck;
}
