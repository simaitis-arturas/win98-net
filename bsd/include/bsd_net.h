/* bsd_net.h - sockets' few structures, struct ifnet and its functions, bpf
 * (included by bsd_compat.h). The constants (IFF_*, struct ifreq, media
 * words, Ethernet) are FreeBSD's own headers, imported: <net/if.h>,
 * <net/if_media.h>, <net/ethernet.h> ... */
#ifndef BSD_NET_H
#define BSD_NET_H

/* ---- <sys/socket.h>, <netinet/in.h> */
struct sockaddr {
    unsigned char sa_len;
    sa_family_t sa_family;
    char sa_data[14];
};
struct sockaddr_storage {
    unsigned char ss_len;
    sa_family_t ss_family;
    char __ss_pad1[6];
    int64_t __ss_align;
    char __ss_pad2[112];
};
#define AF_UNSPEC       0
#define AF_INET         2
#define AF_LINK         18
#define AF_INET6        28
#define pseudo_AF_HDRCMPLT 31
#define AF_IEEE80211    37
#define AF_MAX          42
#define SOCK_DGRAM      2
struct in_addr { in_addr_t s_addr; };
struct in6_addr { union { uint8_t __u6_addr8[16]; uint16_t __u6_addr16[8]; uint32_t __u6_addr32[4]; } __u6_addr; };
#define s6_addr __u6_addr.__u6_addr8
struct sockaddr_in { uint8_t sin_len; sa_family_t sin_family; in_port_t sin_port; struct in_addr sin_addr; char sin_zero[8]; };
#define IPPROTO_IP      0
#define IPPROTO_TCP     6
#define IPPROTO_UDP     17
#define IPPROTO_IPV6    41
#define INADDR_ANY      0
#define INADDR_BROADCAST 0xffffffffU

/* ---- vnet, routing socket: there is one network stack and nobody listens */
struct vnet;
struct rtentry;
struct route {
    char *ro_prepend;           /* a header made by the caller (bpf's writes) */
    uint16_t ro_plen;
    uint16_t ro_flags;
    uint16_t ro_mtu;
};
#define RT_HAS_HEADER   0x0010
#define max_linkhdr_grow(len)   do { } while (0)    /* STUB: no protocol stack to tell */
#define CURVNET_SET(v)          do { } while (0)
#define CURVNET_SET_QUIET(v)    do { } while (0)
#define CURVNET_RESTORE()       do { } while (0)
#define VNET_DEFINE(t, n)       t n
#define VNET_DEFINE_STATIC(t, n) static t n
#define VNET_DECLARE(t, n)      extern t n
#define VNET(n)                 (n)
#define VNET_ASSERT(e, m)       do { } while (0)
#define VNET_PCPUSTAT_DECLARE(t, n) struct bsd_hack_vnetstat
#define IS_DEFAULT_VNET(v)      1

/* ---- struct ifnet. The fields have FreeBSD's names; only those that
 * something reads or sets exist. */
struct ifnet;
struct ifaddr {
    struct sockaddr *ifa_addr;
    struct ifnet *ifa_ifp;
};
struct sockaddr_dl;
struct ifmultiaddr;
struct bpf_if;
struct ifreq;
typedef struct ifnet *if_t;
typedef enum {
    IFCOUNTER_IPACKETS = 0, IFCOUNTER_IERRORS, IFCOUNTER_OPACKETS, IFCOUNTER_OERRORS,
    IFCOUNTER_COLLISIONS, IFCOUNTER_IBYTES, IFCOUNTER_OBYTES, IFCOUNTER_IMCASTS,
    IFCOUNTER_OMCASTS, IFCOUNTER_IQDROPS, IFCOUNTER_OQDROPS, IFCOUNTER_NOPROTO,
    IFCOUNTERS
} ift_counter;
typedef void (*if_start_fn_t)(if_t);
typedef int (*if_ioctl_fn_t)(if_t, u_long, caddr_t);
typedef void (*if_init_fn_t)(void *);
typedef void (*if_input_fn_t)(if_t, struct mbuf *);
typedef int (*if_output_fn_t)(if_t, struct mbuf *, const struct sockaddr *, struct route *);
typedef void (*if_qflush_fn_t)(if_t);
typedef int (*if_transmit_fn_t)(if_t, struct mbuf *);
typedef uint64_t (*if_get_counter_t)(if_t, ift_counter);
typedef u_int if_addr_cb_t(void *, struct sockaddr_dl *, u_int);

#define BSD_IF_MAXMULTI 32
struct ifnet {
    char if_xname[16];              /* "wlan0" */
    const char *if_dname;           /* "wlan" */
    int if_dunit;
    void *if_softc;
    void *if_l2com;
    struct vnet *if_vnet;
    void *if_bridge;
    struct bpf_if *if_bpf;
    u_char if_type;
    u_char if_addrlen;
    u_char if_hdrlen;
    u_char if_link_state;
    uint32_t if_mtu;
    uint64_t if_baudrate;
    int if_flags;                   /* IFF_* */
    int if_drv_flags;               /* IFF_DRV_* */
    int if_capabilities;
    int if_capenable;
    int if_refcount;
    uint8_t if_lladdr[6];           /* IF_LLADDR() */
    const uint8_t *if_broadcastaddr;
    if_output_fn_t if_output;
    if_input_fn_t if_input;
    if_start_fn_t if_start;
    if_ioctl_fn_t if_ioctl;
    if_init_fn_t if_init;
    if_qflush_fn_t if_qflush;
    if_transmit_fn_t if_transmit;
    if_get_counter_t if_get_counter;
    struct task if_linktask;
    uint64_t if_counters[IFCOUNTERS];
    /* the multicast addresses the system wants (bsd_if_setmulti()) */
    int if_nmulti;
    uint8_t if_multi[BSD_IF_MAXMULTI][6];
#ifdef BSD_IF_SENDQ
    /* for a driver that takes its frames from a queue (if_start) */
    struct ifqueue if_snd;
    uint64_t if_hwassist;           /* CSUM_*: what the driver would do to a frame */
#endif
};
#define IF_LLADDR(ifp)      ((ifp)->if_lladdr)
#define IFT_ETHER_          0x6

struct ifnet *if_alloc(u_char type);
void if_free(struct ifnet *);
void if_initname(struct ifnet *, const char *name, int unit);
void if_ref(struct ifnet *);
void if_rele(struct ifnet *);
int if_printf(struct ifnet *, const char *, ...) __printflike(2, 3);
void if_link_state_change(struct ifnet *, int state);   /* -> bsd_link_state() */
void if_inc_counter(struct ifnet *, ift_counter, int64_t);
uint64_t if_get_counter_default(struct ifnet *, ift_counter);
/* calls cb for each multicast address of the interface; returns their number */
u_int if_foreach_llmaddr(struct ifnet *, if_addr_cb_t *cb, void *arg);
/* the list if_foreach_llmaddr() walks (for the system's side) */
void bsd_if_setmulti(struct ifnet *, const uint8_t (*addrs)[6], int n);
#define if_name(ifp)                ((const char *)(ifp)->if_xname)
#define if_getsoftc(ifp)            ((ifp)->if_softc)
#define if_setsoftc(ifp, sc)        ((ifp)->if_softc = (sc))
#define if_getflags(ifp)            ((ifp)->if_flags)
#define if_setflags(ifp, f)         ((ifp)->if_flags = (f))
#define if_setflagbits(ifp, s, c)   ((ifp)->if_flags = ((ifp)->if_flags & ~(c)) | (s))
#define if_getdrvflags(ifp)         ((ifp)->if_drv_flags)
#define if_setdrvflags(ifp, f)      ((ifp)->if_drv_flags = (f))
#define if_setdrvflagbits(ifp, s, c) ((ifp)->if_drv_flags = ((ifp)->if_drv_flags & ~(c)) | (s))
#define if_getmtu(ifp)              ((int)(ifp)->if_mtu)
#define if_setmtu(ifp, mtu)         ((ifp)->if_mtu = (mtu))
#define if_getcapabilities(ifp)     ((ifp)->if_capabilities)
#define if_setcapabilities(ifp, c)  ((ifp)->if_capabilities = (c))
#define if_getcapenable(ifp)        ((ifp)->if_capenable)
#define if_setcapenable(ifp, c)     ((ifp)->if_capenable = (c))
#define if_getlladdr(ifp)           ((caddr_t)(ifp)->if_lladdr)
#define if_getbroadcastaddr(ifp)    ((ifp)->if_broadcastaddr)
#define if_getdunit(ifp)            ((ifp)->if_dunit)
#define if_getlinkstate(ifp)        ((ifp)->if_link_state)
#define if_getcounter(ifp, c)       ((ifp)->if_get_counter(ifp, c))
#define if_setbaudrate(ifp, b)      ((ifp)->if_baudrate = (b))
#define if_sethdrlen(ifp, l)        ((ifp)->if_hdrlen = (l))
#define if_settransmitfn(ifp, f)    ((ifp)->if_transmit = (f))
#define if_setinputfn(ifp, f)       ((ifp)->if_input = (f))
#define if_setioctlfn(ifp, f)       ((ifp)->if_ioctl = (f))
#define if_setinitfn(ifp, f)        ((ifp)->if_init = (f))
#define if_setqflushfn(ifp, f)      ((ifp)->if_qflush = (f))
#define if_setstartfn(ifp, f)       ((ifp)->if_start = (f))
#define if_setgetcounterfn(ifp, f)  ((ifp)->if_get_counter = (f))
#define if_setifheaderlen(ifp, l)   ((ifp)->if_hdrlen = (u_char)(l))
#define if_setcapabilitiesbit(ifp, s, c) ((ifp)->if_capabilities = ((ifp)->if_capabilities | (s)) & ~(c))
#define if_setcapenablebit(ifp, s, c) ((ifp)->if_capenable = ((ifp)->if_capenable | (s)) & ~(c))
#define if_togglecapenable(ifp, b)  ((ifp)->if_capenable ^= (b))
#ifdef BSD_IF_SENDQ
/* The send queue (bsd_ether.c). A frame for the interface goes to
 * if_transmit; for a driver that has only if_start that is
 * bsd_if_start_transmit(), FreeBSD's if_transmit_default(): onto the queue,
 * then if_start, which takes frames off with if_dequeue() */
#define if_sethwassist(ifp, v)      ((ifp)->if_hwassist = (v))
#define if_sethwassistbits(ifp, s, c) ((ifp)->if_hwassist = ((ifp)->if_hwassist | (s)) & ~(uint64_t)(c))
#define if_gethwassist(ifp)         ((ifp)->if_hwassist)
#define if_setsendqlen(ifp, n)      ((ifp)->if_snd.ifq_maxlen = (n))
void if_setsendqready(struct ifnet *);
#define if_sendq_empty(ifp)         ((ifp)->if_snd.ifq_len == 0)
struct mbuf *if_dequeue(struct ifnet *);
void if_sendq_prepend(struct ifnet *, struct mbuf *);
int bsd_if_start_transmit(struct ifnet *, struct mbuf *);
/* frees what waits in the queue */
void bsd_if_sendq_purge(struct ifnet *);
#endif
/* STUB: no VLANs above the interface to tell of a change */
#define VLAN_CAPABILITIES(ifp)      do { } while (0)
/* STUB: no debugnet (netdump): a driver's hooks for it are not built */
#define DEBUGNET_DEFINE(driver)     struct bsd_hack_debugnet
#define DEBUGNET_SET(ifp, driver)   do { } while (0)
/* the checksum of an IP pseudo header, folded (machine/in_cksum.h; bsd_ether.c) */
u_short in_pseudo(u_int32_t sum, u_int32_t b, u_int32_t c);
/* (functions, not macros: the fields have the same names) */
static __inline void if_input(struct ifnet *ifp, struct mbuf *m) { ifp->if_input(ifp, m); }
static __inline int if_transmit(struct ifnet *ifp, struct mbuf *m) { return ifp->if_transmit(ifp, m); }
static __inline int if_output(struct ifnet *ifp, struct mbuf *m, const struct sockaddr *dst, struct route *ro)
{
    return ifp->if_output(ifp, m, dst, ro);
}
static __inline void if_init(struct ifnet *ifp, void *ctx) { ifp->if_init(ctx); }
#define ifr_data_get_ptr(ifr)       ((void *)((struct ifreq *)(ifr))->ifr_ifru.ifru_data)
#define if_up(ifp)                  ((ifp)->if_flags |= IFF_UP)
#define if_down(ifp)                ((ifp)->if_flags &= ~IFF_UP)
/* routing-socket messages: net80211's own go to bsd_wlan_event() (in
 * ieee80211_port.c).
 * STUB: a change of the interface flags is not announced */
#define rt_ifmsg(ifp, mask)         do { } while (0)

/* Ethernet's side of an interface (bsd_ifnet.c) */
struct ether_addr;
/* an Ethernet frame from the system, to be sent: what ether_output() would
 * hand the interface. Takes the mbuf; returns 0 or an errno */
int bsd_ether_output(struct ifnet *vap_ifp, struct mbuf *m);

/* ---- STUB: bpf: no taps, nobody listens */
#define bpf_peers_present(bpf)      0
#define BPF_MTAP(ifp, m)            do { } while (0)
#define BPF_MTAP2(ifp, d, l, m)     do { } while (0)
#define BPF_TAP(ifp, p, l)          do { } while (0)
#define bpf_mtap(bpf, m)            do { } while (0)
#define bpf_mtap2(bpf, d, l, m)     do { } while (0)
#define bpfattach(ifp, dlt, hdrlen)             do { } while (0)
#define bpfattach2(ifp, dlt, hdrlen, driverp)   (*(driverp) = NULL)
#define bpfdetach(ifp)              do { } while (0)
struct bpf_d;
typedef void bif_attachd_t(void *);
typedef void bif_detachd_t(void *);
typedef bool bif_chkdir_t(void *, const struct mbuf *, int);
typedef int bif_write_t(void *, struct mbuf *, struct mbuf *, int);
typedef uint32_t bif_wrsize_t(void *);
typedef int bif_promisc_t(void *, bool);
typedef int bif_mac_check_receive_t(void *, struct bpf_d *);
struct bif_methods {
    bif_attachd_t *bif_attachd;
    bif_detachd_t *bif_detachd;
    bif_chkdir_t *bif_chkdir;
    bif_promisc_t *bif_promisc;
    bif_write_t *bif_write;
    bif_wrsize_t *bif_wrsize;
    bif_mac_check_receive_t *bif_mac_check_receive;
};
extern bif_wrsize_t bpf_ifnet_wrsize;
extern bif_promisc_t bpf_ifnet_promisc;
/* STUB: no bpf: a tap is never attached, bpf_attach() returns NULL */
#define bpf_attach(name, dlt, hdrlen, methods, sc)  ((struct bpf_if *)NULL)
#define bpf_detach(bp)              do { } while (0)
#define BPF_D_IN 0
#define BPF_D_INOUT 1
#define BPF_D_OUT 2

#endif
