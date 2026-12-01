/* bsd_ifnet.c - network interfaces: struct ifnet's functions and Ethernet's
 * side of an interface (FreeBSD's net/if.c and net/if_ethersubr.c, as far as
 * the drivers use them). The media words are FreeBSD's own net/if_media.c,
 * imported. There is no network stack above: a received frame goes to
 * bsd_ether_input(), a frame to send comes in through bsd_ether_output(). */
#include "bsd_compat.h"
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_types.h>
#include <net/ethernet.h>
#include <sys/sockio.h>
#include "port.h"

static const uint8_t etherbroadcastaddr[ETHER_ADDR_LEN] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

struct ifnet *if_alloc(u_char type)
{
    struct ifnet *ifp = bsd_malloc(sizeof(*ifp), M_DEVBUF, M_ZERO);

    if (ifp == NULL)
        port_panic("if_alloc: no memory");  /* FreeBSD's cannot fail either */
    ifp->if_type = type;
    ifp->if_refcount = 1;
    ifp->if_link_state = LINK_STATE_UNKNOWN;
    ifp->if_get_counter = if_get_counter_default;
    return ifp;
}

void if_free(struct ifnet *ifp)
{
    if (--ifp->if_refcount <= 0)
        bsd_free(ifp, M_DEVBUF);
}

void if_ref(struct ifnet *ifp)
{
    ifp->if_refcount++;
}

void if_rele(struct ifnet *ifp)
{
    if_free(ifp);
}

void if_initname(struct ifnet *ifp, const char *name, int unit)
{
    ifp->if_dname = name;
    ifp->if_dunit = unit;
    bsd_snprintf(ifp->if_xname, sizeof(ifp->if_xname), "%s%d", name, unit);
}

int if_printf(struct ifnet *ifp, const char *fmt, ...)
{
    static char line[384];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = bsd_vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    bsd_printf("%s: %s", ifp->if_xname, line);
    return n;
}

/* FreeBSD queues a task that tells the routing socket. Here the system's
 * side is told at once */
void if_link_state_change(struct ifnet *ifp, int state)
{
    if (ifp->if_link_state == state)
        return;
    ifp->if_link_state = (u_char)state;
    bsd_link_state(bsd_os, state == LINK_STATE_UP);
}

void if_inc_counter(struct ifnet *ifp, ift_counter cnt, int64_t inc)
{
    ifp->if_counters[cnt] += (uint64_t)inc;
}

uint64_t if_get_counter_default(struct ifnet *ifp, ift_counter cnt)
{
    return ifp->if_counters[cnt];
}

void bsd_if_setmulti(struct ifnet *ifp, const uint8_t (*addrs)[6], int n)
{
    if (n > BSD_IF_MAXMULTI)
        n = BSD_IF_MAXMULTI;
    memcpy(ifp->if_multi, addrs, (size_t)n * 6);
    ifp->if_nmulti = n;
}

u_int if_foreach_llmaddr(struct ifnet *ifp, if_addr_cb_t *cb, void *arg)
{
    struct sockaddr_dl sdl;
    u_int count = 0;
    int i;

    for (i = 0; i < ifp->if_nmulti; i++) {
        memset(&sdl, 0, sizeof(sdl));
        sdl.sdl_len = sizeof(sdl);
        sdl.sdl_family = AF_LINK;
        sdl.sdl_type = IFT_ETHER;
        sdl.sdl_alen = ETHER_ADDR_LEN;
        memcpy(LLADDR(&sdl), ifp->if_multi[i], ETHER_ADDR_LEN);
        count += cb(arg, &sdl, count);
    }
    return count;
}

/* ------------------------------------------------------------------ Ethernet */
char *ether_sprintf(const uint8_t *mac)
{
    static char buf[ETHER_ADDR_LEN * 3];

    bsd_snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
}

/* if_input of an Ethernet interface: up, to the system */
static void ether_input(struct ifnet *ifp, struct mbuf *m)
{
    if (!(ifp->if_flags & IFF_UP) || (m->m_flags & M_PKTHDR) == 0 ||
        m->m_pkthdr.len < ETHER_HDR_LEN) {
        if_inc_counter(ifp, IFCOUNTER_IERRORS, 1);
        m_freem(m);
        return;
    }
    if_inc_counter(ifp, IFCOUNTER_IPACKETS, 1);
    if_inc_counter(ifp, IFCOUNTER_IBYTES, m->m_pkthdr.len);
    bsd_ether_input(bsd_os, m);
}

/* if_output of an Ethernet interface, which net80211 keeps as iv_output
 * and calls for everything that is not a raw 802.11 frame. There is no
 * protocol above that would call it: only a frame that has its Ethernet
 * header (as bpf's writes) or brings it in dst (AF_UNSPEC) can come */
int ether_output(struct ifnet *ifp, struct mbuf *m, const struct sockaddr *dst, struct route *ro)
{
    if (dst->sa_family == AF_UNSPEC && !(ro != NULL && (ro->ro_flags & RT_HAS_HEADER))) {
        M_PREPEND(m, ETHER_HDR_LEN, M_NOWAIT);
        if (m == NULL)
            return ENOBUFS;
        memcpy(mtod(m, void *), dst->sa_data, ETHER_HDR_LEN);
    } else if (dst->sa_family != AF_UNSPEC && dst->sa_family != pseudo_AF_HDRCMPLT) {
        m_freem(m);
        return EAFNOSUPPORT;
    }
    return bsd_ether_output(ifp, m);
}

/* FreeBSD's ether_output_frame(): the frame is complete, the interface
 * takes it (for a vap: ieee80211_vap_transmit(), which wants the multicast
 * mark that ether_output() sets) */
int bsd_ether_output(struct ifnet *ifp, struct mbuf *m)
{
    const struct ether_header *eh;

    M_ASSERTPKTHDR(m);
    if (!(ifp->if_flags & IFF_UP) || !(ifp->if_drv_flags & IFF_DRV_RUNNING)) {
        m_freem(m);
        return ENETDOWN;
    }
    if (m->m_len < ETHER_HDR_LEN && (m = m_pullup(m, ETHER_HDR_LEN)) == NULL)
        return ENOBUFS;
    eh = mtod(m, const struct ether_header *);
    m->m_flags &= ~(M_BCAST | M_MCAST);
    if (ETHER_IS_MULTICAST(eh->ether_dhost))
        m->m_flags |= memcmp(eh->ether_dhost, etherbroadcastaddr, ETHER_ADDR_LEN) == 0 ? M_BCAST : M_MCAST;
    return ifp->if_transmit(ifp, m);
}

void ether_ifattach(struct ifnet *ifp, const uint8_t *lla)
{
    ifp->if_addrlen = ETHER_ADDR_LEN;
    ifp->if_hdrlen = ETHER_HDR_LEN;
    ifp->if_mtu = ETHERMTU;
    ifp->if_output = ether_output;
    ifp->if_input = ether_input;
    ifp->if_broadcastaddr = etherbroadcastaddr;
    ifp->if_baudrate = IF_Mbps(10);
    memcpy(ifp->if_lladdr, lla, ETHER_ADDR_LEN);
}

void ether_ifdetach(struct ifnet *ifp)
{
    ifp->if_flags &= ~IFF_UP;
}

int ether_ioctl(struct ifnet *ifp, u_long command, caddr_t data)
{
    struct ifreq *ifr = (struct ifreq *)data;

    switch (command) {
    case SIOCSIFADDR:
        ifp->if_flags |= IFF_UP;
        ifp->if_init(ifp->if_softc);
        return 0;
    case SIOCGIFADDR:
        memcpy(&ifr->ifr_addr.sa_data[0], IF_LLADDR(ifp), ETHER_ADDR_LEN);
        return 0;
    case SIOCSIFMTU:
        if (ifr->ifr_mtu > ETHERMTU)
            return EINVAL;
        ifp->if_mtu = (uint32_t)ifr->ifr_mtu;
        return 0;
    default:
        return EINVAL;
    }
}

/* bpf: net80211 names these two in a table of functions for a tap that is
 * never attached (bpf_attach() is nothing) */
uint32_t bpf_ifnet_wrsize(void *arg)
{
    return 0;   /* STUB: no bpf */
}

int bpf_ifnet_promisc(void *arg, bool on)
{
    return 0;   /* STUB: no bpf */
}
