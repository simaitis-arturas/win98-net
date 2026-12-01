/* ieee80211_port.c - net80211's side of the port: everything
 * net80211/ieee80211_freebsd.h declares, which in FreeBSD is
 * net80211/ieee80211_freebsd.c (the model for this file; what is the same
 * there is the same here). Different: no interface cloning (bsd_wlan_create()
 * makes the one station interface), no sysctl tree, and the messages for
 * the routing socket go to bsd_wlan_event().
 *
 * Also here: the few entry points of the modes that are not built (access
 * point, ad hoc, WDS). */
#include "opt_wlan.h"

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/mbuf.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/if_var.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <net/ethernet.h>

#include <net80211/ieee80211_var.h>
#include <net80211/ieee80211_input.h>
#include <net80211/ieee80211_hostap.h>
#include <net80211/ieee80211_adhoc.h>
#include <net80211/ieee80211_wds.h>

#include "port.h"
#include "ieee80211_port.h"

/* ---- privilege: every request comes from the driver itself */
int ieee80211_priv_check_vap_getkey(u_long cmd, struct ieee80211vap *vap, struct ifnet *ifp)
{
    return 0;
}

int ieee80211_priv_check_vap_manage(u_long cmd, struct ieee80211vap *vap, struct ifnet *ifp)
{
    return 0;
}

int ieee80211_priv_check_vap_setmac(u_long cmd, struct ieee80211vap *vap, struct ifnet *ifp)
{
    return 0;
}

int ieee80211_priv_check_create_vap(u_long cmd, struct ieee80211vap *vap, struct ifnet *ifp)
{
    return 0;
}

/* ---- the interface. FreeBSD: "ifconfig wlan0 create wlandev ath0" through
 * the interface cloner (wlan_clone_create()) */
struct ieee80211vap *bsd_wlan_create(struct ieee80211com *ic, enum ieee80211_opmode opmode,
    int flags, const uint8_t *macaddr)
{
    static const uint8_t nobssid[IEEE80211_ADDR_LEN];

    if (opmode >= IEEE80211_OPMODE_MAX || (ic->ic_caps & ieee80211_opcap[opmode]) == 0) {
        ic_printf(ic, "%s mode not supported\n",
            opmode < IEEE80211_OPMODE_MAX ? ieee80211_opmode_name[opmode] : "this");
        return NULL;
    }
    if (flags & IEEE80211_CLONE_TDMA) {
        ic_printf(ic, "TDMA not supported\n");
        return NULL;
    }
    return ic->ic_vap_create(ic, "wlan", 0, opmode, flags, nobssid,
        macaddr != NULL ? macaddr : ic->ic_macaddr);
}

void ieee80211_vap_destroy(struct ieee80211vap *vap)
{
    vap->iv_ic->ic_vap_delete(vap);
}

/* ---- sysctl: there is no tree */
int ieee80211_sysctl_msecs_ticks(SYSCTL_HANDLER_ARGS)
{
    int msecs = ticks_to_msecs((uint32_t)*(int *)arg1);
    int error;

    error = sysctl_handle_int(oidp, &msecs, 0, req);
    if (error || !req->newptr)
        return error;
    *(int *)arg1 = msecs_to_ticks((uint32_t)msecs);
    return 0;
}

void ieee80211_sysctl_attach(struct ieee80211com *ic)
{
}

void ieee80211_sysctl_detach(struct ieee80211com *ic)
{
}

#ifdef IEEE80211_DEBUG
/* a build with -DIEEE80211_DEBUG: what a new interface logs (IEEE80211_MSG_*;
 * FreeBSD: sysctl net.wlan.debug) */
int ieee80211_debug = 0;
#endif

void ieee80211_sysctl_vattach(struct ieee80211vap *vap)
{
#ifdef IEEE80211_DEBUG
    vap->iv_debug = ieee80211_debug;
#endif
    /* STUB: no sysctl tree: bmiss_max, inact_*, ampdu_mintraffic_* keep net80211's defaults */
}

void ieee80211_sysctl_vdetach(struct ieee80211vap *vap)
{
}

/* ---- references of a vap from the driver's deferred work */
int ieee80211_com_vincref(struct ieee80211vap *vap)
{
    uint32_t ostate;

    ostate = atomic_fetchadd_32(&vap->iv_com_state, IEEE80211_COM_REF_ADD);
    if (ostate & IEEE80211_COM_DETACHED) {
        atomic_subtract_32(&vap->iv_com_state, IEEE80211_COM_REF_ADD);
        return (ENETDOWN);
    }
    if (_IEEE80211_MASKSHIFT(ostate, IEEE80211_COM_REF) == IEEE80211_COM_REF_MAX) {
        atomic_subtract_32(&vap->iv_com_state, IEEE80211_COM_REF_ADD);
        return (EOVERFLOW);
    }
    return (0);
}

void ieee80211_com_vdecref(struct ieee80211vap *vap)
{
    uint32_t ostate;

    ostate = atomic_fetchadd_32(&vap->iv_com_state, -IEEE80211_COM_REF_ADD);
    KASSERT(_IEEE80211_MASKSHIFT(ostate, IEEE80211_COM_REF) != 0,
        ("com reference counter underflow"));
    (void)ostate;
}

/* STUB: FreeBSD sleeps until the references are gone: other threads hold them.
 * Here a reference is taken and dropped inside one entry, so there can be
 * none when this is called; if there is one, waiting would not end */
void ieee80211_com_vdetach(struct ieee80211vap *vap)
{
    atomic_set_32(&vap->iv_com_state, IEEE80211_COM_DETACHED);
    if (_IEEE80211_MASKSHIFT(atomic_load_32(&vap->iv_com_state), IEEE80211_COM_REF) != 0)
        port_panic("ieee80211_com_vdetach: the vap is still referenced");
}

int ieee80211_node_dectestref(struct ieee80211_node *ni)
{
    /* XXX need equivalent of atomic_dec_and_test */
    atomic_subtract_int(&ni->ni_refcnt, 1);
    return atomic_cmpset_int(&ni->ni_refcnt, 0, 1);
}

void ieee80211_drain_ifq(struct ifqueue *ifq)
{
    struct ieee80211_node *ni;
    struct mbuf *m;

    for (;;) {
        IF_DEQUEUE(ifq, m);
        if (m == NULL)
            break;

        ni = (struct ieee80211_node *)m->m_pkthdr.rcvif;
        KASSERT(ni != NULL, ("frame w/o node"));
        ieee80211_free_node(ni);
        m->m_pkthdr.rcvif = NULL;

        m_freem(m);
    }
}

void ieee80211_flush_ifq(struct ifqueue *ifq, struct ieee80211vap *vap)
{
    struct ieee80211_node *ni;
    struct mbuf *m, **mprev;

    IF_LOCK(ifq);
    mprev = &ifq->ifq_head;
    while ((m = *mprev) != NULL) {
        ni = (struct ieee80211_node *)m->m_pkthdr.rcvif;
        if (ni != NULL && ni->ni_vap == vap) {
            *mprev = m->m_nextpkt;      /* remove from list */
            ifq->ifq_len--;

            m_freem(m);
            ieee80211_free_node(ni);    /* reclaim ref */
        } else
            mprev = &m->m_nextpkt;
    }
    /* recalculate tail ptr */
    m = ifq->ifq_head;
    for (; m != NULL && m->m_nextpkt != NULL; m = m->m_nextpkt)
        ;
    ifq->ifq_tail = m;
    IF_UNLOCK(ifq);
}

/* ---- mbufs */

/* a management frame's mbuf: room for headroom + pktlen bytes, the data
 * pointer after the headroom, *frm where the frame's body starts. (A new
 * mbuf has BSD_MHEAD bytes in front besides.) */
struct mbuf *ieee80211_getmgtframe(uint8_t **frm, int headroom, int pktlen)
{
    struct mbuf *m;
    u_int len;

    /*
     * NB: we know the mbuf routines will align the data area
     *     so we don't need to do anything special.
     */
    len = roundup2(headroom + pktlen, 4);
    KASSERT(len <= MCLBYTES, ("802.11 mgt frame too large: %u", len));
    m = m_gethdr(IEEE80211_M_NOWAIT, MT_DATA);
    if (m != NULL) {
        M_ALIGN(m, len);
        m->m_data += headroom;
        *frm = (uint8_t *)m->m_data;
    }
    return m;
}

int ieee80211_add_callback(struct mbuf *m,
    void (*func)(struct ieee80211_node *, void *, int), void *arg)
{
    struct m_tag *mtag;
    struct ieee80211_cb *cb;

    mtag = m_tag_alloc(MTAG_ABI_NET80211, NET80211_TAG_CALLBACK,
        sizeof(struct ieee80211_cb), IEEE80211_M_NOWAIT);
    if (mtag == NULL)
        return 0;

    cb = (struct ieee80211_cb *)(mtag + 1);
    cb->func = func;
    cb->arg = arg;
    m_tag_prepend(m, mtag);
    m->m_flags |= M_TXCB;
    return 1;
}

int ieee80211_add_xmit_params(struct mbuf *m, const struct ieee80211_bpf_params *params)
{
    struct m_tag *mtag;
    struct ieee80211_tx_params *tx;

    mtag = m_tag_alloc(MTAG_ABI_NET80211, NET80211_TAG_XMIT_PARAMS,
        sizeof(struct ieee80211_tx_params), IEEE80211_M_NOWAIT);
    if (mtag == NULL)
        return (0);

    tx = (struct ieee80211_tx_params *)(mtag + 1);
    memcpy(&tx->params, params, sizeof(struct ieee80211_bpf_params));
    m_tag_prepend(m, mtag);
    return (1);
}

int ieee80211_get_xmit_params(struct mbuf *m, struct ieee80211_bpf_params *params)
{
    struct m_tag *mtag;
    struct ieee80211_tx_params *tx;

    mtag = m_tag_locate(m, MTAG_ABI_NET80211, NET80211_TAG_XMIT_PARAMS, NULL);
    if (mtag == NULL)
        return (-1);
    tx = (struct ieee80211_tx_params *)(mtag + 1);
    memcpy(params, &tx->params, sizeof(struct ieee80211_bpf_params));
    return (0);
}

void ieee80211_process_callback(struct ieee80211_node *ni, struct mbuf *m, int status)
{
    struct m_tag *mtag;

    mtag = m_tag_locate(m, MTAG_ABI_NET80211, NET80211_TAG_CALLBACK, NULL);
    if (mtag != NULL) {
        struct ieee80211_cb *cb = (struct ieee80211_cb *)(mtag + 1);
        cb->func(ni, cb->arg, status);
    }
}

/*
 * Add RX parameters to the given mbuf.
 *
 * Returns 1 if OK, 0 on error.
 */
int ieee80211_add_rx_params(struct mbuf *m, const struct ieee80211_rx_stats *rxs)
{
    struct m_tag *mtag;
    struct ieee80211_rx_params *rx;

    mtag = m_tag_alloc(MTAG_ABI_NET80211, NET80211_TAG_RECV_PARAMS,
        sizeof(struct ieee80211_rx_stats), IEEE80211_M_NOWAIT);
    if (mtag == NULL)
        return (0);

    rx = (struct ieee80211_rx_params *)(mtag + 1);
    memcpy(&rx->params, rxs, sizeof(*rxs));
    m_tag_prepend(m, mtag);
    return (1);
}

int ieee80211_get_rx_params(struct mbuf *m, struct ieee80211_rx_stats *rxs)
{
    struct m_tag *mtag;
    struct ieee80211_rx_params *rx;

    mtag = m_tag_locate(m, MTAG_ABI_NET80211, NET80211_TAG_RECV_PARAMS, NULL);
    if (mtag == NULL)
        return (-1);
    rx = (struct ieee80211_rx_params *)(mtag + 1);
    memcpy(rxs, &rx->params, sizeof(*rxs));
    return (0);
}

const struct ieee80211_rx_stats *ieee80211_get_rx_params_ptr(struct mbuf *m)
{
    struct m_tag *mtag;
    struct ieee80211_rx_params *rx;

    mtag = m_tag_locate(m, MTAG_ABI_NET80211, NET80211_TAG_RECV_PARAMS, NULL);
    if (mtag == NULL)
        return (NULL);
    rx = (struct ieee80211_rx_params *)(mtag + 1);
    return (&rx->params);
}

/*
 * Add TOA parameters to the given mbuf.
 */
int ieee80211_add_toa_params(struct mbuf *m, const struct ieee80211_toa_params *p)
{
    struct m_tag *mtag;
    struct ieee80211_toa_params *rp;

    mtag = m_tag_alloc(MTAG_ABI_NET80211, NET80211_TAG_TOA_PARAMS,
        sizeof(struct ieee80211_toa_params), IEEE80211_M_NOWAIT);
    if (mtag == NULL)
        return (0);

    rp = (struct ieee80211_toa_params *)(mtag + 1);
    memcpy(rp, p, sizeof(*rp));
    m_tag_prepend(m, mtag);
    return (1);
}

int ieee80211_get_toa_params(struct mbuf *m, struct ieee80211_toa_params *p)
{
    struct m_tag *mtag;
    struct ieee80211_toa_params *rp;

    mtag = m_tag_locate(m, MTAG_ABI_NET80211, NET80211_TAG_TOA_PARAMS, NULL);
    if (mtag == NULL)
        return (0);
    rp = (struct ieee80211_toa_params *)(mtag + 1);
    if (p != NULL)
        memcpy(p, rp, sizeof(*p));
    return (1);
}

/*
 * Transmit a frame to the parent interface.
 */
int ieee80211_parent_xmitpkt(struct ieee80211com *ic, struct mbuf *m)
{
    int error;

    /*
     * Assert the IC TX lock is held - this enforces the
     * processing -> queuing order is maintained
     */
    IEEE80211_TX_LOCK_ASSERT(ic);
    error = ic->ic_transmit(ic, m);
    if (error) {
        struct ieee80211_node *ni;

        ni = (struct ieee80211_node *)m->m_pkthdr.rcvif;

        /* XXX number of fragments */
        if_inc_counter(ni->ni_vap->iv_ifp, IFCOUNTER_OERRORS, 1);
        ieee80211_free_node(ni);
        ieee80211_free_mbuf(m);
    }
    return (error);
}

/*
 * Transmit a frame to the VAP interface.
 */
int ieee80211_vap_xmitpkt(struct ieee80211vap *vap, struct mbuf *m)
{
    struct ifnet *ifp = vap->iv_ifp;

    /*
     * When transmitting via the VAP, we shouldn't hold
     * any IC TX lock as the VAP TX path will acquire it.
     */
    IEEE80211_TX_UNLOCK_ASSERT(vap->iv_ic);

    return (ifp->if_transmit(ifp, m));
}

void net80211_get_random_bytes(void *p, size_t n)
{
    arc4random_buf(p, n);
}

/* ---- what FreeBSD tells the routing socket (wpa_supplicant listens there) */
static void notify(struct ifnet *ifp, int what, const void *data, size_t len)
{
    bsd_wlan_event(bsd_os, what, data, len);
}

static void notify_macaddr(struct ifnet *ifp, int op, const uint8_t mac[IEEE80211_ADDR_LEN])
{
    struct ieee80211_join_event iev;

    memset(&iev, 0, sizeof(iev));
    IEEE80211_ADDR_COPY(iev.iev_addr, mac);
    notify(ifp, op, &iev, sizeof(iev));
}

void ieee80211_notify_node_join(struct ieee80211_node *ni, int newassoc)
{
    struct ieee80211vap *vap = ni->ni_vap;
    struct ifnet *ifp = vap->iv_ifp;

    IEEE80211_NOTE(vap, IEEE80211_MSG_NODE, ni, "%snode join",
        (ni == vap->iv_bss) ? "bss " : "");

    if (ni == vap->iv_bss) {
        notify_macaddr(ifp, newassoc ?
            RTM_IEEE80211_ASSOC : RTM_IEEE80211_REASSOC, ni->ni_bssid);
        if_link_state_change(ifp, LINK_STATE_UP);
    } else {
        notify_macaddr(ifp, newassoc ?
            RTM_IEEE80211_JOIN : RTM_IEEE80211_REJOIN, ni->ni_macaddr);
    }
}

void ieee80211_notify_node_leave(struct ieee80211_node *ni)
{
    struct ieee80211vap *vap = ni->ni_vap;
    struct ifnet *ifp = vap->iv_ifp;

    IEEE80211_NOTE(vap, IEEE80211_MSG_NODE, ni, "%snode leave",
        (ni == vap->iv_bss) ? "bss " : "");

    if (ni == vap->iv_bss) {
        notify(ifp, RTM_IEEE80211_DISASSOC, NULL, 0);
        if_link_state_change(ifp, LINK_STATE_DOWN);
    } else {
        /* fire off wireless event station leaving */
        notify_macaddr(ifp, RTM_IEEE80211_LEAVE, ni->ni_macaddr);
    }
}

void ieee80211_notify_scan_done(struct ieee80211vap *vap)
{
    IEEE80211_DPRINTF(vap, IEEE80211_MSG_SCAN, "%s\n", "notify scan done");

    /* dispatch wireless event indicating scan completed */
    notify(vap->iv_ifp, RTM_IEEE80211_SCAN, NULL, 0);
}

void ieee80211_notify_replay_failure(struct ieee80211vap *vap,
    const struct ieee80211_frame *wh, const struct ieee80211_key *k,
    u_int64_t rsc, int tid)
{
    struct ifnet *ifp = vap->iv_ifp;

    IEEE80211_NOTE_MAC(vap, IEEE80211_MSG_CRYPTO, wh->i_addr2,
        "%s replay detected tid %d <rsc %ju (%jx), csc %ju (%jx), keyix %u rxkeyix %u>",
        k->wk_cipher->ic_name, tid,
        (intmax_t) rsc,
        (intmax_t) rsc,
        (intmax_t) k->wk_keyrsc[tid],
        (intmax_t) k->wk_keyrsc[tid],
        k->wk_keyix, k->wk_rxkeyix);

    if (ifp != NULL) {      /* NB: for cipher test modules */
        struct ieee80211_replay_event iev;

        IEEE80211_ADDR_COPY(iev.iev_dst, wh->i_addr1);
        IEEE80211_ADDR_COPY(iev.iev_src, wh->i_addr2);
        iev.iev_cipher = k->wk_cipher->ic_cipher;
        if (k->wk_rxkeyix != IEEE80211_KEYIX_NONE)
            iev.iev_keyix = k->wk_rxkeyix;
        else
            iev.iev_keyix = k->wk_keyix;
        iev.iev_keyrsc = k->wk_keyrsc[tid];
        iev.iev_rsc = rsc;
        notify(ifp, RTM_IEEE80211_REPLAY, &iev, sizeof(iev));
    }
}

void ieee80211_notify_michael_failure(struct ieee80211vap *vap,
    const struct ieee80211_frame *wh, ieee80211_keyix keyix)
{
    struct ifnet *ifp = vap->iv_ifp;

    IEEE80211_NOTE_MAC(vap, IEEE80211_MSG_CRYPTO, wh->i_addr2,
        "michael MIC verification failed <keyix %u>", keyix);
    vap->iv_stats.is_rx_tkipmic++;

    if (ifp != NULL) {      /* NB: for cipher test modules */
        struct ieee80211_michael_event iev;

        IEEE80211_ADDR_COPY(iev.iev_dst, wh->i_addr1);
        IEEE80211_ADDR_COPY(iev.iev_src, wh->i_addr2);
        iev.iev_cipher = IEEE80211_CIPHER_TKIP;
        iev.iev_keyix = keyix;
        notify(ifp, RTM_IEEE80211_MICHAEL, &iev, sizeof(iev));
    }
}

void ieee80211_notify_wds_discover(struct ieee80211_node *ni)
{
    notify_macaddr(ni->ni_vap->iv_ifp, RTM_IEEE80211_WDS, ni->ni_macaddr);
}

void ieee80211_notify_csa(struct ieee80211com *ic,
    const struct ieee80211_channel *c, int mode, int count)
{
    struct ieee80211_csa_event iev;
    struct ieee80211vap *vap;

    memset(&iev, 0, sizeof(iev));
    iev.iev_flags = c->ic_flags;
    iev.iev_freq = c->ic_freq;
    iev.iev_ieee = c->ic_ieee;
    iev.iev_mode = mode;
    iev.iev_count = count;
    TAILQ_FOREACH(vap, &ic->ic_vaps, iv_next)
        notify(vap->iv_ifp, RTM_IEEE80211_CSA, &iev, sizeof(iev));
}

void ieee80211_notify_radar(struct ieee80211com *ic, const struct ieee80211_channel *c)
{
    struct ieee80211_radar_event iev;
    struct ieee80211vap *vap;

    memset(&iev, 0, sizeof(iev));
    iev.iev_flags = c->ic_flags;
    iev.iev_freq = c->ic_freq;
    iev.iev_ieee = c->ic_ieee;
    TAILQ_FOREACH(vap, &ic->ic_vaps, iv_next)
        notify(vap->iv_ifp, RTM_IEEE80211_RADAR, &iev, sizeof(iev));
}

void ieee80211_notify_cac(struct ieee80211com *ic,
    const struct ieee80211_channel *c, enum ieee80211_notify_cac_event type)
{
    struct ieee80211_cac_event iev;
    struct ieee80211vap *vap;

    memset(&iev, 0, sizeof(iev));
    iev.iev_flags = c->ic_flags;
    iev.iev_freq = c->ic_freq;
    iev.iev_ieee = c->ic_ieee;
    iev.iev_type = type;
    TAILQ_FOREACH(vap, &ic->ic_vaps, iv_next)
        notify(vap->iv_ifp, RTM_IEEE80211_CAC, &iev, sizeof(iev));
}

void ieee80211_notify_node_deauth(struct ieee80211_node *ni)
{
    struct ieee80211vap *vap = ni->ni_vap;

    IEEE80211_NOTE(vap, IEEE80211_MSG_NODE, ni, "%s", "node deauth");

    notify_macaddr(vap->iv_ifp, RTM_IEEE80211_DEAUTH, ni->ni_macaddr);
}

void ieee80211_notify_node_auth(struct ieee80211_node *ni)
{
    struct ieee80211vap *vap = ni->ni_vap;

    IEEE80211_NOTE(vap, IEEE80211_MSG_NODE, ni, "%s", "node auth");

    notify_macaddr(vap->iv_ifp, RTM_IEEE80211_AUTH, ni->ni_macaddr);
}

void ieee80211_notify_country(struct ieee80211vap *vap,
    const uint8_t bssid[IEEE80211_ADDR_LEN], const uint8_t cc[2])
{
    struct ieee80211_country_event iev;

    memset(&iev, 0, sizeof(iev));
    IEEE80211_ADDR_COPY(iev.iev_addr, bssid);
    iev.iev_cc[0] = cc[0];
    iev.iev_cc[1] = cc[1];
    notify(vap->iv_ifp, RTM_IEEE80211_COUNTRY, &iev, sizeof(iev));
}

void ieee80211_notify_radio(struct ieee80211com *ic, int state)
{
    struct ieee80211_radio_event iev;
    struct ieee80211vap *vap;

    memset(&iev, 0, sizeof(iev));
    iev.iev_state = state;
    TAILQ_FOREACH(vap, &ic->ic_vaps, iv_next)
        notify(vap->iv_ifp, RTM_IEEE80211_RADIO, &iev, sizeof(iev));
}

void ieee80211_notify_ifnet_change(struct ieee80211vap *vap, int if_flags_mask)
{
    IEEE80211_DPRINTF(vap, IEEE80211_MSG_DEBUG, "%s\n", "interface state change");
    /* STUB: FreeBSD: rt_ifmsg(). Nobody is told of the interface's flags */
}

void ieee80211_load_module(const char *modname)
{
    /* everything there is, is linked in */
}

const char *ieee80211_get_vap_ifname(struct ieee80211vap *vap)
{
    if (vap->iv_ifp == NULL)
        return "(none)";
    return (if_name(vap->iv_ifp));
}

void ieee80211_vap_sync_mac_address(struct ieee80211vap *vap)
{
    const struct ifnet *ifp = vap->iv_ifp;

    if (ifp->if_ioctl == ieee80211_ioctl &&
        (ifp->if_flags & IFF_UP) == 0 &&
        !IEEE80211_ADDR_EQ(vap->iv_myaddr, IF_LLADDR(ifp)))
        IEEE80211_ADDR_COPY(vap->iv_myaddr, IF_LLADDR(ifp));
}

void ieee80211_vap_copy_mac_address(struct ieee80211vap *vap)
{
    IEEE80211_ADDR_COPY(vap->iv_myaddr, IF_LLADDR(vap->iv_ifp));
}

/* a received data frame, as an Ethernet frame: up (ether_input() in
 * bsd/bsd_ifnet.c, which gives it to bsd_ether_input()) */
void ieee80211_vap_deliver_data(struct ieee80211vap *vap, struct mbuf *m)
{
    if_input(vap->iv_ifp, m);
}

bool ieee80211_vap_ifp_check_is_monitor(struct ieee80211vap *vap)
{
    return ((if_getflags(vap->iv_ifp) & IFF_MONITOR) != 0);
}

bool ieee80211_vap_ifp_check_is_simplex(struct ieee80211vap *vap)
{
    return ((if_getflags(vap->iv_ifp) & IFF_SIMPLEX) != 0);
}

bool ieee80211_vap_ifp_check_is_running(struct ieee80211vap *vap)
{
    return ((if_getdrvflags(vap->iv_ifp) & IFF_DRV_RUNNING) != 0);
}

void ieee80211_vap_ifp_set_running_state(struct ieee80211vap *vap, bool state)
{
    if (state)
        if_setdrvflagbits(vap->iv_ifp, IFF_DRV_RUNNING, 0);
    else
        if_setdrvflagbits(vap->iv_ifp, 0, IFF_DRV_RUNNING);
}

const uint8_t *ieee80211_vap_get_broadcast_address(struct ieee80211vap *vap)
{
    return (if_getbroadcastaddr(vap->iv_ifp));
}

/* ---- the log */
static char if_fmt[256];        /* not on the stack: the Windows 98 kernel's is small */

void net80211_printf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

void net80211_vap_printf(const struct ieee80211vap *vap, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    snprintf(if_fmt, sizeof(if_fmt), "%s: %s", if_name(vap->iv_ifp), fmt);
    vprintf(if_fmt, ap);
    va_end(ap);
}

void net80211_ic_printf(const struct ieee80211com *ic, const char *fmt, ...)
{
    va_list ap;

    snprintf(if_fmt, sizeof(if_fmt), "%s: %s", ic->ic_name, fmt);
    va_start(ap, fmt);
    vprintf(if_fmt, ap);
    va_end(ap);
}

/* ---- STUB: the modes that are not built: net80211/ieee80211_hostap.c,
 * _adhoc.c, _wds.c. Their attach functions would put the mode's vap-attach function
 * into ic->ic_vattach[]; without it ieee80211_vap_attach() cannot make such
 * a vap, and the driver does not offer them (ath_glue.c takes them out of
 * ic_caps). */
void ieee80211_hostap_attach(struct ieee80211com *ic)
{
}

void ieee80211_hostap_detach(struct ieee80211com *ic)
{
}

void ieee80211_adhoc_attach(struct ieee80211com *ic)
{
}

void ieee80211_adhoc_detach(struct ieee80211com *ic)
{
}

void ieee80211_wds_attach(struct ieee80211com *ic)
{
}

void ieee80211_wds_detach(struct ieee80211com *ic)
{
}

/* called for an access point's multicast frames only */
void ieee80211_dwds_mcast(struct ieee80211vap *vap0, struct mbuf *m)
{
}
