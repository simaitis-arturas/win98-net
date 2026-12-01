/* eth.c - eth.h on FreeBSD's driver: the interface up and down, frames both
 * ways, the link, and the general and 802.3 requests of NDIS. The same for
 * every card: the driver is reached through nic.h and through its network
 * interface (struct ifnet), as FreeBSD's network stack and ifconfig reach
 * it (if_ioctl, if_transmit, if_input). */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#include <sys/mbuf.h>
#include <sys/socket.h>
#include <sys/sockio.h>

#include <net/if.h>
#include <net/if_var.h>
#include <net/ethernet.h>
#include <net/if_media.h>

#include "port.h"
#include "look.h"
#include "nic.h"
#include "eth.h"

#define ST_SUCCESS              0x00000000u
#define ST_NOT_SUPPORTED        0xC00000BBu
#define ST_MULTICAST_FULL       0xC0010009u
#define ST_INVALID_LENGTH       0xC0010014u
#define ST_INVALID_DATA         0xC0010015u
#define ST_BUFFER_TOO_SHORT     0xC0010016u
#define ST_INVALID_OID          0xC0010017u

#define OID_GEN_SUPPORTED_LIST          0x00010101
#define OID_GEN_HARDWARE_STATUS         0x00010102
#define OID_GEN_MEDIA_SUPPORTED         0x00010103
#define OID_GEN_MEDIA_IN_USE            0x00010104
#define OID_GEN_MAXIMUM_LOOKAHEAD       0x00010105
#define OID_GEN_MAXIMUM_FRAME_SIZE      0x00010106
#define OID_GEN_LINK_SPEED              0x00010107
#define OID_GEN_TRANSMIT_BUFFER_SPACE   0x00010108
#define OID_GEN_RECEIVE_BUFFER_SPACE    0x00010109
#define OID_GEN_TRANSMIT_BLOCK_SIZE     0x0001010A
#define OID_GEN_RECEIVE_BLOCK_SIZE      0x0001010B
#define OID_GEN_VENDOR_ID               0x0001010C
#define OID_GEN_VENDOR_DESCRIPTION      0x0001010D
#define OID_GEN_CURRENT_PACKET_FILTER   0x0001010E
#define OID_GEN_CURRENT_LOOKAHEAD       0x0001010F
#define OID_GEN_DRIVER_VERSION          0x00010110
#define OID_GEN_MAXIMUM_TOTAL_SIZE      0x00010111
#define OID_GEN_MAC_OPTIONS             0x00010113
#define OID_GEN_MEDIA_CONNECT_STATUS    0x00010114
#define OID_GEN_MAXIMUM_SEND_PACKETS    0x00010115
#define OID_GEN_VENDOR_DRIVER_VERSION   0x00010116
#define OID_GEN_XMIT_OK                 0x00020101
#define OID_GEN_RCV_OK                  0x00020102
#define OID_GEN_XMIT_ERROR              0x00020103
#define OID_GEN_RCV_ERROR               0x00020104
#define OID_GEN_RCV_NO_BUFFER           0x00020105
#define OID_802_3_PERMANENT_ADDRESS     0x01010101
#define OID_802_3_CURRENT_ADDRESS       0x01010102
#define OID_802_3_MULTICAST_LIST        0x01010103
#define OID_802_3_MAXIMUM_LIST_SIZE     0x01010104
#define OID_802_3_RCV_ERROR_ALIGNMENT   0x01020101
#define OID_802_3_XMIT_ONE_COLLISION    0x01020102
#define OID_802_3_XMIT_MORE_COLLISIONS  0x01020103
#define OID_PNP_CAPABILITIES            0xFD010100
#define OID_PNP_SET_POWER               0xFD010101
#define OID_PNP_QUERY_POWER             0xFD010102
#define OID_PNP_ENABLE_WAKE_UP          0xFD010106
/* NDIS_DEVICE_POWER_STATE: D0 is "working", D1 to D3 are asleep */
#define POWER_D0                1
#define POWER_D3                4

/* NDIS_PACKET_TYPE_* */
#define FILTER_DIRECTED         0x00000001
#define FILTER_MULTICAST        0x00000002
#define FILTER_ALL_MULTICAST    0x00000004
#define FILTER_BROADCAST        0x00000008
#define FILTER_PROMISCUOUS      0x00000020
#define FILTER_KNOWN            (FILTER_DIRECTED | FILTER_MULTICAST | FILTER_ALL_MULTICAST | \
                                 FILTER_BROADCAST | FILTER_PROMISCUOUS)

#define FRAME_MAX   1514
#define NMCAST      BSD_IF_MAXMULTI
/* how often eth_tick() looks whether the card has lost power unnoticed, and
 * how often it asks a card that did not answer whether it is back. 0: never
 * (to rule this out when testing: the look reads the card's PCI
 * configuration from the timer, which no driver of ours did before) */
#define LOSS_CHECK_MS   1000

struct eth {
    void *os;
    struct nic *nic;
    struct ifnet *ifp;
    struct look *k;
    uint8_t mac[ETHER_ADDR_LEN];
    int started;
    int quiet;                          /* the system is going down: hands off the card */
    /* standby */
    int asleep;                         /* hands off the card: it may be without power */
    int suspended;                      /* ... and the driver's own suspend has run */
    int lost;                           /* asleep, and to be woken as soon as the card answers */
    int recovering;                     /* the card lost power without anybody having said so */
    unsigned check_ms;                  /* since the last look (LOSS_CHECK_MS) */
    struct bsd_pcicfg pci;              /* the card's PCI configuration header after the attach */
    int link;                           /* as the driver said last */
    int media_known;                    /* speed and duplex were asked since the link came */
    unsigned mbps;
    int fdx;
    uint32_t filter, lookahead;
    uint8_t mcast[NMCAST][ETHER_ADDR_LEN];
    int n_mcast;
    uint32_t rx_up, rx_dropped, tx_taken, tx_dropped, tx_no_room, link_ups, link_downs;
    uint8_t rx_flat[FRAME_MAX];         /* a received frame that came in pieces */
};

const unsigned eth_tick_ms = 10;

/* the hooks have only the caller's pointer: there is one card */
static struct eth *the_eth;
/* not in struct eth: it is to outlive eth_destroy() */
static struct eth_power power;

/* ---- the layer's hooks (../../bsd/bsd_hooks.h) */
/* a frame from the driver: up to Windows, if it wants any */
void bsd_ether_input(void *os, struct mbuf *m)
{
    struct eth *e = the_eth;
    unsigned len = bsd_mbuf_len(m);

    if (e == NULL || e->filter == 0 || len < ETHER_HDR_LEN || len > FRAME_MAX) {
        /* longer than a frame: a jumbo frame, which the chip takes in
         * pieces. Windows 98 was not told of any */
        if (e != NULL)
            e->rx_dropped++;
    } else {
        if (m->m_next == NULL)
            port_rx(os, mtod(m, const uint8_t *), len);
        else {
            m_copydata(m, 0, (int)len, (caddr_t)e->rx_flat);
            port_rx(os, e->rx_flat, len);
        }
        e->rx_up++;
    }
    m_freem(m);
}

/* the PHY has a link, or lost it (FreeBSD's if_link_state_change()) */
void bsd_link_state(void *os, int up)
{
    struct eth *e = the_eth;

    if (e == NULL || e->link == up)
        return;
    e->link = up;
    e->media_known = 0;
    if (up)
        e->link_ups++;
    else {
        e->link_downs++;
        /* what waits to be sent would go out when the cable is back */
        bsd_if_sendq_purge(e->ifp);
    }
    port_link(os, up);
}

/* ---- the interface */
static int eth_ioctl(struct eth *e, u_long cmd)
{
    struct ifreq ifr;

    memset(&ifr, 0, sizeof(ifr));
    return e->ifp->if_ioctl(e->ifp, cmd, (caddr_t)&ifr);
}

/* NDIS's packet filter and multicast list as the interface's flags and
 * addresses, and the driver told to load them into the chip. (The chip
 * always takes frames to its own address.) */
static void eth_filter(struct eth *e)
{
    struct ifnet *ifp = e->ifp;
    int flags = ifp->if_flags & ~(IFF_PROMISC | IFF_ALLMULTI | IFF_BROADCAST);

    if (e->filter & FILTER_PROMISCUOUS)
        flags |= IFF_PROMISC;
    if (e->filter & FILTER_ALL_MULTICAST)
        flags |= IFF_ALLMULTI;
    if (e->filter & FILTER_BROADCAST)
        flags |= IFF_BROADCAST;
    ifp->if_flags = flags;
    bsd_if_setmulti(ifp, e->mcast, (e->filter & FILTER_MULTICAST) ? e->n_mcast : 0);
    if (e->quiet || e->asleep)
        return;                         /* asleep: waking the chip loads the filter from the above */
    /* "the list of multicast addresses changed": the driver then makes its
     * whole receive filter again, from all of the above. Nothing happens
     * while the interface is down; bringing it up loads the filter too */
    (void)eth_ioctl(e, SIOCADDMULTI);
    bsd_run_pending();
}

/* The layer takes memory for packet buffers from the system when it has
 * none left, a block at a time. Here it is made to take all it may ever
 * have, now, while the adapter starts: later it would be from interrupt
 * work, where Windows should not be asked for memory the card can reach.
 * With less than all of it the driver still runs (the receive ring is
 * filled first). */
static void eth_reserve_buffers(void)
{
    struct mbuf *list = NULL, *m;

    while ((m = m_getcl(M_NOWAIT, MT_DATA, M_PKTHDR)) != NULL) {
        m->m_nextpkt = list;
        list = m;
    }
    m_freemp(list);
}

struct eth *eth_create(void *os, void *regs, struct look *k)
{
    struct eth *e;

    k->stage = LOOK_NONE;
    k->failed = 0;
    k->error = 0;
    e = malloc(sizeof(*e), M_DEVBUF, M_NOWAIT | M_ZERO);
    if (e == NULL) {
        k->failed = LOOK_IDENT;
        k->error = ENOMEM;
        return NULL;
    }
    e->os = os;
    e->k = k;
    the_eth = e;
    e->nic = nic_attach(os, regs, k);
    if (e->nic == NULL) {
        the_eth = NULL;
        free(e, M_DEVBUF);
        (void)bsd_mem_release();
        return NULL;
    }
    /* now: the driver has turned "bus master" on if it was off */
    bsd_pcicfg_save(os, &e->pci);
    eth_reserve_buffers();
    e->ifp = nic_ifp(e->nic);
    memcpy(e->mac, IF_LLADDR(e->ifp), ETHER_ADDR_LEN);
    e->lookahead = FRAME_MAX - ETHER_HDR_LEN;
    bsd_random_seed(e->mac, sizeof(e->mac));
    return e;
}

unsigned eth_destroy(struct eth *e)
{
    if (e == NULL)
        return 0;
    if (e->started)
        eth_stop(e);
    nic_detach(e->nic);
    if (the_eth == e)
        the_eth = NULL;
    free(e, M_DEVBUF);
    /* the caller may now take back the memory it gave for the card */
    return bsd_mem_release();
}

int eth_start(struct eth *e, int use_irq)
{
    struct ifnet *ifp = e->ifp;

    if (e->started)
        return 1;
    e->k->failed = LOOK_START;
    nic_set_polled(e->nic, !use_irq);
    /* as "ifconfig alc0 up": the driver resets the chip, loads the rings
     * and the filter and starts the PHY's negotiation */
    ifp->if_flags |= IFF_UP;
    (void)eth_ioctl(e, SIOCSIFFLAGS);
    bsd_run_pending();
    if (!(ifp->if_drv_flags & IFF_DRV_RUNNING)) {
        ifp->if_flags &= ~IFF_UP;
        e->k->error = ENOBUFS;          /* the one reason the driver has: no packet buffers */
        return 0;
    }
    e->started = 1;
    eth_filter(e);
    nic_poll(e->nic);                   /* a polled card: its interrupt mask off at once */
    e->k->failed = 0;
    e->k->stage = LOOK_START;
    return 1;
}

void eth_stop(struct eth *e)
{
    struct ifnet *ifp = e->ifp;

    if (!e->started)
        return;
    e->started = 0;
    ifp->if_flags &= ~IFF_UP;
    (void)eth_ioctl(e, SIOCSIFFLAGS);
    bsd_if_sendq_purge(ifp);
    bsd_run_pending();
    /* the driver forgets the link without saying so */
    bsd_link_state(e->os, 0);
    ifp->if_link_state = LINK_STATE_UNKNOWN;
}

/* From here on the driver's timers do not run either: its once-a-second
 * work reads the PHY and the chip's counters, and its watchdog would start
 * the chip again */
void eth_quiet(struct eth *e)
{
    e->quiet = 1;
    nic_quiet(e->nic);
}

/* ---- standby
 * FreeBSD: the PCI bus code keeps every card's configuration header, calls
 * the driver's suspend, and on the way back puts the header in again and
 * calls the driver's resume. Here that is nic_suspend(), bsd_pcicfg_restore()
 * and nic_resume(); what Windows 98 does around them is not known. */

/* the driver's suspend, and what it leaves undone: it forgets the link
 * without telling anybody (as when it is stopped: eth_stop()) */
static void eth_suspend(struct eth *e)
{
    nic_suspend(e->nic);
    e->suspended = 1;
    bsd_if_sendq_purge(e->ifp);
    bsd_run_pending();
    bsd_link_state(e->os, 0);
    e->ifp->if_link_state = LINK_STATE_UNKNOWN;
}

/* The card is to work again. Its PCI configuration first: without it the
 * registers are not there. Then: does it answer? If not (it has no power
 * yet, or is gone) nothing is done to it, and eth_tick() asks again. */
static void eth_wake_try(struct eth *e)
{
    if (e->quiet)
        return;
    if (bsd_pcicfg_restore(e->os, &e->pci) < 0 || !nic_present(e->nic)) {
        e->lost = 1;
        e->check_ms = 0;
        return;
    }
    /* power was lost without notice: the driver still believes the chip is
     * running. Its suspend takes back what it had there (the frames in the
     * rings), on a card that answers again */
    if (!e->suspended)
        eth_suspend(e);
    e->asleep = e->suspended = e->lost = 0;
    e->check_ms = 0;
    nic_resume(e->nic);
    if (e->started)
        nic_poll(e->nic);               /* a polled card: its interrupt mask off at once */
    if (e->recovering) {
        e->recovering = 0;
        power.recoveries++;
    }
}

static void eth_sleep(struct eth *e)
{
    if (e->asleep && !e->lost)
        return;                         /* asleep already */
    power.sleeps++;
    /* told so while waiting for a card that does not answer: no more asking */
    e->lost = 0;
    if (e->asleep || e->quiet)
        return;
    e->asleep = 1;
    eth_suspend(e);
}

static void eth_wake(struct eth *e)
{
    if (!e->asleep)
        return;                         /* awake already */
    if (!e->lost)
        power.wakes++;
    eth_wake_try(e);
}

/* The card has been without power and nobody said so: the same as sleep
 * and wake. From now on the driver keeps off the card and the link counts
 * as gone; the rest is done when the card answers, which is at once if it
 * has power again */
static void eth_power_lost(struct eth *e)
{
    e->asleep = 1;
    e->lost = 1;
    e->recovering = 1;
    bsd_link_state(e->os, 0);
    eth_wake_try(e);
}

void eth_power_counts(struct eth_power *p)
{
    *p = power;
}

int eth_isr(struct eth *e)
{
    return nic_isr(e->nic);
}

void eth_dpc(struct eth *e)
{
    nic_dpc(e->nic);
}

void eth_tick(struct eth *e)
{
    int look = 0;

    if (e->quiet)
        return;
    if (LOSS_CHECK_MS != 0 && (e->check_ms += eth_tick_ms) >= LOSS_CHECK_MS) {
        e->check_ms = 0;
        look = 1;
    }
    if (e->asleep) {
        /* no time passes for the driver and nothing looks at the card,
         * except to ask one that did not answer whether it is back */
        if (e->lost && look)
            eth_wake_try(e);
        return;
    }
    bsd_tick(eth_tick_ms);
    if (e->started)
        nic_poll(e->nic);
    bsd_run_pending();
    /* Did the card lose power while the driver believes it is running?
     * Asked of the chip itself (nic_lost()), through its registers, which costs
     * nothing. The PCI configuration is not read here: with "memory" off or
     * the address gone the registers read as all ones, which the chip's
     * check takes for lost too, and Windows 98's call for reading the
     * configuration has only ever been used at the start, never from a
     * timer once a second. It is read when a loss has been found. */
    if (look && e->started && nic_lost(e->nic))
        eth_power_lost(e);
}

int eth_send(struct eth *e, const uint8_t *frame, unsigned len)
{
    struct mbuf *m;

    if (len < ETHER_HDR_LEN || len > FRAME_MAX || !e->started || !e->link || e->quiet || e->asleep) {
        e->tx_dropped++;
        return 1;
    }
    if (!nic_tx_room(e->nic) || (m = m_getcl(M_NOWAIT, MT_DATA, M_PKTHDR)) == NULL) {
        e->tx_no_room++;
        return 0;
    }
    memcpy(mtod(m, void *), frame, len);
    m->m_len = m->m_pkthdr.len = (int32_t)len;
    /* the interface takes it (and frees it if it cannot) */
    if (bsd_ether_output(e->ifp, m) == 0)
        e->tx_taken++;
    else
        e->tx_dropped++;
    bsd_run_pending();
    return 1;
}

const uint8_t *eth_mac(struct eth *e)
{
    return e->mac;
}

/* Speed and duplex: asked of the driver as "ifconfig" asks (SIOCGIFMEDIA),
 * once after the link came up; it reads the PHY for the answer */
int eth_link(struct eth *e, unsigned *mbps, int *full_duplex)
{
    if (e->link && !e->media_known && !e->quiet && !e->asleep) {
        struct ifmediareq ifmr;

        memset(&ifmr, 0, sizeof(ifmr));
        if (e->ifp->if_ioctl(e->ifp, SIOCGIFMEDIA, (caddr_t)&ifmr) == 0 &&
            (ifmr.ifm_status & (IFM_AVALID | IFM_ACTIVE)) == (IFM_AVALID | IFM_ACTIVE)) {
            e->mbps = (unsigned)(ifmedia_baudrate(ifmr.ifm_active) / 1000000);
            e->fdx = (ifmr.ifm_active & IFM_FDX) != 0;
            e->media_known = 1;
        }
        bsd_run_pending();
    }
    if (mbps != NULL)
        *mbps = e->link && e->media_known ? e->mbps : 0;
    if (full_duplex != NULL)
        *full_duplex = e->link && e->media_known ? e->fdx : 0;
    return e->link;
}

void eth_get_stats(struct eth *e, struct eth_stats *s)
{
    struct nic_stats ns;
    unsigned total, nfree;

    nic_get_stats(e->nic, &ns);
    bsd_mbuf_stats(&total, &nfree);
    memset(s, 0, sizeof(*s));
    s->rx_frames = ns.rx_frames;
    s->rx_up = e->rx_up;
    s->rx_dropped = e->rx_dropped;
    s->rx_errors = ns.rx_errors;
    s->rx_no_buffer = ns.rx_no_buffer;
    s->tx_frames = ns.tx_frames;
    s->tx_taken = e->tx_taken;
    s->tx_dropped = e->tx_dropped;
    s->tx_no_room = e->tx_no_room;
    s->tx_errors = ns.tx_errors;
    s->link_ups = e->link_ups;
    s->link_downs = e->link_downs;
    s->bufs = total;
    s->bufs_free = nfree;
    s->asleep = (uint32_t)e->asleep;
}

/* ---- NDIS requests */
static const uint32_t oids[] = {
    OID_GEN_SUPPORTED_LIST, OID_GEN_HARDWARE_STATUS, OID_GEN_MEDIA_SUPPORTED, OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD, OID_GEN_MAXIMUM_FRAME_SIZE, OID_GEN_LINK_SPEED, OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE, OID_GEN_TRANSMIT_BLOCK_SIZE, OID_GEN_RECEIVE_BLOCK_SIZE, OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION, OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_CURRENT_LOOKAHEAD, OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE, OID_GEN_MAC_OPTIONS, OID_GEN_MEDIA_CONNECT_STATUS, OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_VENDOR_DRIVER_VERSION, OID_GEN_XMIT_OK, OID_GEN_RCV_OK, OID_GEN_XMIT_ERROR, OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER, OID_802_3_PERMANENT_ADDRESS, OID_802_3_CURRENT_ADDRESS, OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE, OID_802_3_RCV_ERROR_ALIGNMENT, OID_802_3_XMIT_ONE_COLLISION,
    OID_802_3_XMIT_MORE_COLLISIONS,
    OID_PNP_CAPABILITIES, OID_PNP_SET_POWER, OID_PNP_QUERY_POWER, OID_PNP_ENABLE_WAKE_UP,
};
/* NDIS_PNP_CAPABILITIES: flags, and the deepest sleep from which a magic
 * packet, a pattern or a change of the link can wake the computer. All 0
 * ("unspecified"): none can */
static const uint8_t no_wake_up[16];
static const char vendor_text[] = "Atheros AR813x/AR815x Ethernet NET98";

uint32_t eth_query(struct eth *e, uint32_t oid, void *buf, uint32_t len, uint32_t *written, uint32_t *needed)
{
    struct nic_stats st;
    uint8_t tmp[2];
    uint32_t v = 0, n = 4;
    const void *src = &v;
    unsigned mbps = 0;

    switch (oid) {
    case OID_GEN_XMIT_OK: case OID_GEN_RCV_OK: case OID_GEN_XMIT_ERROR: case OID_GEN_RCV_ERROR:
    case OID_GEN_RCV_NO_BUFFER: case OID_802_3_RCV_ERROR_ALIGNMENT: case OID_802_3_XMIT_ONE_COLLISION:
    case OID_802_3_XMIT_MORE_COLLISIONS:
        nic_get_stats(e->nic, &st);
        break;
    default:
        memset(&st, 0, sizeof(st));
        break;
    }
    switch (oid) {
    case OID_GEN_SUPPORTED_LIST:        src = oids; n = sizeof(oids); break;
    case OID_GEN_HARDWARE_STATUS:       v = 0; break;                   /* ready */
    case OID_GEN_MEDIA_SUPPORTED:
    case OID_GEN_MEDIA_IN_USE:          v = 0; break;                   /* 802.3 */
    case OID_GEN_MAXIMUM_LOOKAHEAD:
    case OID_GEN_MAXIMUM_FRAME_SIZE:    v = FRAME_MAX - ETHER_HDR_LEN; break;
    case OID_GEN_CURRENT_LOOKAHEAD:     v = e->lookahead; break;
    case OID_GEN_LINK_SPEED:
        /* in units of 100 bit/s; without a link, the slowest the card does */
        v = eth_link(e, &mbps, NULL) && mbps ? mbps * 10000 : 100000;
        break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE: v = FRAME_MAX * 64; break;
    case OID_GEN_RECEIVE_BUFFER_SPACE:  v = FRAME_MAX * 256; break;
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
    case OID_GEN_MAXIMUM_TOTAL_SIZE:    v = FRAME_MAX; break;
    case OID_GEN_VENDOR_ID:             v = e->mac[0] | e->mac[1] << 8 | e->mac[2] << 16; break;
    case OID_GEN_VENDOR_DESCRIPTION:    src = vendor_text; n = sizeof(vendor_text); break;
    case OID_GEN_CURRENT_PACKET_FILTER: v = e->filter; break;
    case OID_GEN_DRIVER_VERSION:        tmp[0] = 0x00; tmp[1] = 0x05; src = tmp; n = 2; break;  /* NDIS 5.0 */
    case OID_GEN_VENDOR_DRIVER_VERSION: v = 0x00000001; break;
    case OID_GEN_MAC_OPTIONS:
        /* received data may be copied at once; transfers do not pend; no loopback by the card */
        v = 0x00000001 | 0x00000004 | 0x00000008;
        break;
    case OID_GEN_MEDIA_CONNECT_STATUS:  v = e->link ? 0 : 1; break;
    case OID_GEN_MAXIMUM_SEND_PACKETS:  v = 1; break;
    case OID_GEN_XMIT_OK:               v = st.tx_frames; break;
    case OID_GEN_RCV_OK:                v = st.rx_frames; break;
    case OID_GEN_XMIT_ERROR:            v = st.tx_errors; break;
    case OID_GEN_RCV_ERROR:             v = st.rx_errors; break;
    case OID_GEN_RCV_NO_BUFFER:         v = st.rx_no_buffer; break;
    case OID_802_3_RCV_ERROR_ALIGNMENT: v = st.rx_align_errors; break;
    case OID_802_3_XMIT_ONE_COLLISION:  v = st.tx_one_collision; break;
    case OID_802_3_XMIT_MORE_COLLISIONS: v = st.tx_more_collisions; break;
    case OID_802_3_PERMANENT_ADDRESS:
    case OID_802_3_CURRENT_ADDRESS:     src = e->mac; n = ETHER_ADDR_LEN; break;
    case OID_802_3_MULTICAST_LIST:      src = e->mcast; n = (uint32_t)e->n_mcast * ETHER_ADDR_LEN; break;
    case OID_802_3_MAXIMUM_LIST_SIZE:   v = NMCAST; break;
    case OID_PNP_CAPABILITIES:          src = no_wake_up; n = sizeof(no_wake_up); break;
    case OID_PNP_QUERY_POWER:           n = 0; break;                   /* "may I be put to sleep?" Yes */
    case OID_PNP_ENABLE_WAKE_UP:        v = 0; break;
    default:
        return ST_NOT_SUPPORTED;
    }
    if (len < n) {
        *needed = n;
        return ST_BUFFER_TOO_SHORT;
    }
    memcpy(buf, src, n);
    *written = n;
    return ST_SUCCESS;
}

uint32_t eth_set(struct eth *e, uint32_t oid, const void *buf, uint32_t len, uint32_t *read, uint32_t *needed)
{
    uint32_t v;

    switch (oid) {
    case OID_GEN_CURRENT_PACKET_FILTER:
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_PNP_SET_POWER:
    case OID_PNP_ENABLE_WAKE_UP:
        if (len < 4) {
            *needed = 4;
            return ST_INVALID_LENGTH;
        }
        memcpy(&v, buf, 4);
        *read = 4;
        if (oid == OID_GEN_CURRENT_LOOKAHEAD) {
            e->lookahead = v;
            return ST_SUCCESS;
        }
        if (oid == OID_PNP_ENABLE_WAKE_UP)
            return v == 0 ? ST_SUCCESS : ST_NOT_SUPPORTED;      /* nothing wakes the computer */
        if (oid == OID_PNP_SET_POWER) {
            if (v < POWER_D0 || v > POWER_D3)
                return ST_INVALID_DATA;
            if (v == POWER_D0)
                eth_wake(e);
            else
                eth_sleep(e);
            return ST_SUCCESS;
        }
        if (v & ~(uint32_t)FILTER_KNOWN)
            return ST_NOT_SUPPORTED;
        e->filter = v;
        eth_filter(e);
        return ST_SUCCESS;
    case OID_802_3_MULTICAST_LIST:
        if (len % ETHER_ADDR_LEN)
            return ST_INVALID_LENGTH;
        if (len / ETHER_ADDR_LEN > NMCAST)
            return ST_MULTICAST_FULL;
        memcpy(e->mcast, buf, len);
        e->n_mcast = (int)(len / ETHER_ADDR_LEN);
        *read = len;
        eth_filter(e);
        return ST_SUCCESS;
    default:
        return ST_INVALID_OID;
    }
}
