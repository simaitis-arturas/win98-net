/* bsd_mbuf.h - mbufs, simplified (included by bsd_compat.h).
 *
 * Every mbuf owns one buffer of BSD_MHEAD + MCLBYTES bytes, in memory the
 * card can reach (port_dma_alloc(), taken in big blocks and kept), so the
 * physical address of any byte of any mbuf is known. A new mbuf's data
 * starts BSD_MHEAD bytes into the buffer: m_ext.ext_buf and ext_size
 * describe the MCLBYTES after that, as FreeBSD's cluster, and the bytes in
 * front are leading space for headers. There is no small mbuf without a
 * cluster and no cluster shared by two mbufs: m_copym() and m_copypacket()
 * copy the bytes, and every mbuf is writable. */
#ifndef BSD_MBUF_H
#define BSD_MBUF_H

#define MSIZE           256
#define MCLSHIFT        11
#define MCLBYTES        (1 << MCLSHIFT)
#define MJUMPAGESIZE    PAGE_SIZE
#define MJUM9BYTES      (9 * 1024)
#define MJUM16BYTES     (16 * 1024)
#define MLEN            MCLBYTES        /* what an mbuf from m_get() holds: here a cluster too */
#define MHLEN           MCLBYTES
#define MINCLSIZE       (MCLBYTES + 1)  /* "more than fits without a cluster": never */
#define BSD_MHEAD       128             /* leading space of a new mbuf */

struct ifnet;
struct m_tag {
    SLIST_ENTRY(m_tag) m_tag_link;
    uint16_t m_tag_id;
    uint16_t m_tag_len;
    uint32_t m_tag_cookie;
    void (*m_tag_free)(struct m_tag *);
};
struct pkthdr {
    struct ifnet *rcvif;
    int32_t len;                /* of the whole packet */
    SLIST_HEAD(packet_tags, m_tag) tags;
    uint32_t flowid;
    uint32_t csum_flags;
    uint32_t csum_data;
    uint16_t fibnum;
    uint8_t rsstype;
    uint8_t numa_domain;
    uint16_t tso_segsz;
    uint16_t ether_vtag;
    uint64_t rcv_tstmp;
};
struct m_ext {
    char *ext_buf;
    u_int ext_size;
    u_int ext_type;
};
struct mbuf {
    struct mbuf *m_next;        /* the next of this packet */
    struct mbuf *m_nextpkt;     /* the next packet of a queue */
    caddr_t m_data;
    int32_t m_len;
    uint32_t m_type : 8, m_flags : 24;
    struct pkthdr m_pkthdr;     /* valid if M_PKTHDR */
    struct m_ext m_ext;
    char *m_base;               /* ours: the buffer, BSD_MHEAD + MCLBYTES bytes */
    uint32_t m_phys;            /* ours: its physical address */
};

#define M_EXT           0x00000001
#define M_PKTHDR        0x00000002
#define M_EOR           0x00000004
#define M_RDONLY        0x00000008
#define M_BCAST         0x00000010
#define M_MCAST         0x00000020
#define M_PROMISC       0x00000040
#define M_VLANTAG       0x00000080
#define M_EXTPG         0x00000100
#define M_NOFREE        0x00000200
#define M_TSTMP         0x00000400
#define M_TSTMP_HPREC   0x00000800
#define M_TSTMP_LRO     0x00001000
#define M_PROTO1        0x00002000
#define M_PROTO2        0x00004000
#define M_PROTO3        0x00008000
#define M_PROTO4        0x00010000
#define M_PROTO5        0x00020000
#define M_PROTO6        0x00040000
#define M_PROTO7        0x00080000
#define M_PROTO8        0x00100000
#define M_PROTO9        0x00200000
#define M_PROTO10       0x00400000
#define M_PROTO11       0x00800000
#define M_PROTOFLAGS \
    (M_PROTO1|M_PROTO2|M_PROTO3|M_PROTO4|M_PROTO5|M_PROTO6|M_PROTO7|M_PROTO8|M_PROTO9|M_PROTO10|M_PROTO11)
#define M_COPYFLAGS \
    (M_PKTHDR|M_EOR|M_RDONLY|M_BCAST|M_MCAST|M_PROMISC|M_VLANTAG|M_TSTMP|M_TSTMP_HPREC|M_TSTMP_LRO|M_PROTOFLAGS)
#define M_FLAG_BITS \
    "\20\1M_EXT\2M_PKTHDR\3M_EOR\4M_RDONLY\5M_BCAST\6M_MCAST\7M_PROMISC\10M_VLANTAG\11M_EXTPG\12M_NOFREE\13M_TSTMP\14M_TSTMP_HPREC\15M_TSTMP_LRO"
#define M_FLAG_PROTOBITS \
    "\16M_PROTO1\17M_PROTO2\20M_PROTO3\21M_PROTO4\22M_PROTO5\23M_PROTO6\24M_PROTO7\25M_PROTO8\26M_PROTO9\27M_PROTO10\30M_PROTO11"
#define M_FLAG_PRINTF   (M_FLAG_BITS M_FLAG_PROTOBITS)
#define M_HASHTYPE_NONE 0
#define M_HASHTYPE_CLEAR(m)     ((m)->m_pkthdr.rsstype = 0)
#define M_HASHTYPE_GET(m)       ((m)->m_pkthdr.rsstype)
#define M_HASHTYPE_SET(m, v)    ((m)->m_pkthdr.rsstype = (v))
#define CSUM_SND_TAG    0x80000000
/* what a driver may be asked to do to a frame (m_pkthdr.csum_flags). Nothing
 * here ever asks: frames come complete */
#define CSUM_IP         0x00000001
#define CSUM_UDP        0x00000002
#define CSUM_TCP        0x00000004
#define CSUM_TSO        0x00001010
#define EXT_CLUSTER     1
#define MT_DATA         1
#define MT_HEADER       MT_DATA
#define MT_SONAME       8
#define MT_CONTROL      14
#define M_COPYALL       1000000000
#define M_DONTWAIT      M_NOWAIT
#define M_WAIT          M_WAITOK
#define MTAG_PERSISTENT 0x800
#define PACKET_TAG_NONE 0
#define MTAG_ABI_COMPAT 0

#define mtod(m, t)      ((t)((m)->m_data))
#define mtodo(m, o)     ((void *)(((m)->m_data) + (o)))
#define M_START(m)      ((m)->m_ext.ext_buf)
#define M_SIZE(m)       ((int)(m)->m_ext.ext_size)
#define M_WRITABLE(m)   (((m)->m_flags & M_RDONLY) == 0)
#define M_LEADINGSPACE(m)   ((int)((m)->m_data - (m)->m_base))
#define M_TRAILINGSPACE(m)  ((int)((m)->m_base + BSD_MHEAD + MCLBYTES - ((m)->m_data + (m)->m_len)))
#define M_ASSERTPKTHDR(m)   KASSERT((m) != NULL && ((m)->m_flags & M_PKTHDR), ("no mbuf packet header"))
#define M_ASSERTVALID(m)    do { } while (0)
#define M_ALIGN(m, len)     m_align(m, len)
#define MH_ALIGN(m, len)    m_align(m, len)
#define MEXT_ALIGN(m, len)  m_align(m, len)
#define M_MOVE_PKTHDR(to, from) m_move_pkthdr((to), (from))
#define MGET(m, how, type)      ((m) = m_get((how), (type)))
#define MGETHDR(m, how, type)   ((m) = m_gethdr((how), (type)))
#define MCLGET(m, how)          m_clget((m), (how))
#define M_PREPEND(m, plen, how) ((m) = m_prepend_room((m), (plen), (how)))
#define MCHTYPE(m, t)       ((m)->m_type = (t))

/* all of these: NULL if there is no memory (how is ignored, nothing waits),
 * or if size is more than MCLBYTES */
struct mbuf *m_get(int how, short type);
struct mbuf *m_gethdr(int how, short type);
struct mbuf *m_getcl(int how, short type, int flags);
struct mbuf *m_get2(int size, int how, short type, int flags);
struct mbuf *m_getjcl(int how, short type, int flags, int size);
/* a chain for len bytes, appended to m (which may be NULL) */
struct mbuf *m_getm2(struct mbuf *m, int len, int how, short type, int flags);
#define m_getm(m, len, how, type)   m_getm2((m), (len), (how), (type), M_PKTHDR)
int m_clget(struct mbuf *m, int how);       /* 1: it has its cluster already */
struct mbuf *m_free(struct mbuf *m);        /* returns m_next */
void m_freem(struct mbuf *m);               /* a packet (the m_next chain) */
void m_freemp(struct mbuf *m);              /* a list of packets (m_nextpkt) */
void m_adj(struct mbuf *m, int len);        /* trim: from the front, or the back if len < 0 */
void m_align(struct mbuf *m, int len);      /* a new mbuf: put len bytes at the buffer's end */
struct mbuf *m_pullup(struct mbuf *m, int len);     /* frees the chain if it cannot */
struct mbuf *m_prepend(struct mbuf *m, int len, int how);
struct mbuf *m_prepend_room(struct mbuf *m, int len, int how);  /* M_PREPEND */
void m_copydata(const struct mbuf *m, int off, int len, caddr_t out);
void m_copyback(struct mbuf *m, int off, int len, c_caddr_t in);
int m_append(struct mbuf *m, int len, c_caddr_t in);            /* 1 if all of it went in */
struct mbuf *m_dup(const struct mbuf *m, int how);
struct mbuf *m_copym(struct mbuf *m, int off, int len, int how);
struct mbuf *m_copypacket(struct mbuf *m, int how);
void m_cat(struct mbuf *m, struct mbuf *n);
void m_catpkt(struct mbuf *m, struct mbuf *n);
struct mbuf *m_split(struct mbuf *m, int len, int how);
struct mbuf *m_collapse(struct mbuf *m, int how, int maxfrags);
struct mbuf *m_defrag(struct mbuf *m, int how);
struct mbuf *m_unshare(struct mbuf *m, int how);
void m_move_pkthdr(struct mbuf *to, struct mbuf *from);
int m_dup_pkthdr(struct mbuf *to, const struct mbuf *from, int how);
u_int m_length(struct mbuf *m, struct mbuf **last);
u_int m_fixhdr(struct mbuf *m);
struct mbuf *m_last(struct mbuf *m);
static __inline void m_clrprotoflags(struct mbuf *m)
{
    for (; m != NULL; m = m->m_next)
        m->m_flags &= ~M_PROTOFLAGS;
}
static __inline struct ifnet *m_rcvif(struct mbuf *m) { return m->m_pkthdr.rcvif; }

struct m_tag *m_tag_alloc(uint32_t cookie, uint16_t type, int len, int wait);
void m_tag_free(struct m_tag *);
void m_tag_prepend(struct mbuf *, struct m_tag *);
void m_tag_unlink(struct mbuf *, struct m_tag *);
void m_tag_delete(struct mbuf *, struct m_tag *);
void m_tag_delete_chain(struct mbuf *, struct m_tag *);
struct m_tag *m_tag_locate(struct mbuf *, uint32_t cookie, uint16_t type, struct m_tag *start);
#define m_tag_get(type, len, wait)  m_tag_alloc(MTAG_ABI_COMPAT, type, len, wait)
#define m_tag_find(m, type, start)  m_tag_locate(m, MTAG_ABI_COMPAT, type, start)
#define m_tag_first(m)              SLIST_FIRST(&(m)->m_pkthdr.tags)
#define m_tag_next(m, t)            SLIST_NEXT(t, m_tag_link)

/* the physical address of a byte inside m's buffer */
static __inline uint32_t bsd_mbuf_phys(const struct mbuf *m, const void *p)
{
    return m->m_phys + (uint32_t)((const char *)p - m->m_base);
}

/* struct ifqueue: a list of packets */
struct ifqueue {
    struct mbuf *ifq_head;
    struct mbuf *ifq_tail;
    int ifq_len;
    int ifq_maxlen;
    struct mtx ifq_mtx;
};
#define IF_LOCK(ifq)        mtx_lock(&(ifq)->ifq_mtx)
#define IF_UNLOCK(ifq)      mtx_unlock(&(ifq)->ifq_mtx)
#define IF_LOCK_ASSERT(ifq) mtx_assert(&(ifq)->ifq_mtx, MA_OWNED)
#define _IF_QFULL(ifq)      ((ifq)->ifq_len >= (ifq)->ifq_maxlen)
#define _IF_QLEN(ifq)       ((ifq)->ifq_len)
#define IF_QFULL(ifq)       _IF_QFULL(ifq)
#define IF_QLEN(ifq)        _IF_QLEN(ifq)
#define IFQ_SET_MAXLEN(ifq, len) ((ifq)->ifq_maxlen = (len))
#define _IF_ENQUEUE(ifq, m) do { \
    (m)->m_nextpkt = NULL; \
    if ((ifq)->ifq_tail == NULL) (ifq)->ifq_head = (m); else (ifq)->ifq_tail->m_nextpkt = (m); \
    (ifq)->ifq_tail = (m); (ifq)->ifq_len++; } while (0)
#define _IF_PREPEND(ifq, m) do { \
    (m)->m_nextpkt = (ifq)->ifq_head; \
    if ((ifq)->ifq_tail == NULL) (ifq)->ifq_tail = (m); \
    (ifq)->ifq_head = (m); (ifq)->ifq_len++; } while (0)
#define _IF_DEQUEUE(ifq, m) do { \
    (m) = (ifq)->ifq_head; \
    if (m) { \
        if (((ifq)->ifq_head = (m)->m_nextpkt) == NULL) (ifq)->ifq_tail = NULL; \
        (m)->m_nextpkt = NULL; (ifq)->ifq_len--; \
    } } while (0)
#define _IF_POLL(ifq, m)    ((m) = (ifq)->ifq_head)
#define IF_ENQUEUE(ifq, m)  do { IF_LOCK(ifq); _IF_ENQUEUE(ifq, m); IF_UNLOCK(ifq); } while (0)
#define IF_PREPEND(ifq, m)  do { IF_LOCK(ifq); _IF_PREPEND(ifq, m); IF_UNLOCK(ifq); } while (0)
#define IF_DEQUEUE(ifq, m)  do { IF_LOCK(ifq); _IF_DEQUEUE(ifq, m); IF_UNLOCK(ifq); } while (0)
#define IF_POLL(ifq, m)     _IF_POLL(ifq, m)
#define _IF_DRAIN(ifq) do { \
    struct mbuf *bsd_m_; \
    for (;;) { _IF_DEQUEUE(ifq, bsd_m_); if (bsd_m_ == NULL) break; m_freem(bsd_m_); } } while (0)
#define IF_DRAIN(ifq)       do { IF_LOCK(ifq); _IF_DRAIN(ifq); IF_UNLOCK(ifq); } while (0)


/* struct mbufq: a list of packets with a limit */
struct mbufq {
    struct mbuf *mq_head, *mq_tail;
    int mq_len;
    int mq_maxlen;
};
static __inline void mbufq_init(struct mbufq *mq, int maxlen)
{
    mq->mq_head = mq->mq_tail = NULL; mq->mq_len = 0; mq->mq_maxlen = maxlen;
}
static __inline struct mbuf *mbufq_first(const struct mbufq *mq) { return mq->mq_head; }
static __inline struct mbuf *mbufq_last(const struct mbufq *mq) { return mq->mq_tail; }
static __inline int mbufq_full(const struct mbufq *mq) { return mq->mq_maxlen > 0 && mq->mq_len >= mq->mq_maxlen; }
static __inline int mbufq_empty(const struct mbufq *mq) { return mq->mq_len == 0; }
static __inline int mbufq_len(const struct mbufq *mq) { return mq->mq_len; }
static __inline int mbufq_enqueue(struct mbufq *mq, struct mbuf *m)
{
    if (mbufq_full(mq))
        return ENOBUFS;
    m->m_nextpkt = NULL;
    if (mq->mq_tail == NULL) mq->mq_head = m; else mq->mq_tail->m_nextpkt = m;
    mq->mq_tail = m; mq->mq_len++;
    return 0;
}
static __inline struct mbuf *mbufq_dequeue(struct mbufq *mq)
{
    struct mbuf *m = mq->mq_head;
    if (m != NULL) {
        if ((mq->mq_head = m->m_nextpkt) == NULL) mq->mq_tail = NULL;
        m->m_nextpkt = NULL; mq->mq_len--;
    }
    return m;
}
static __inline void mbufq_prepend(struct mbufq *mq, struct mbuf *m)
{
    m->m_nextpkt = mq->mq_head;
    if (mq->mq_tail == NULL) mq->mq_tail = m;
    mq->mq_head = m; mq->mq_len++;
}
/* takes the whole list: the packets linked through m_nextpkt */
static __inline struct mbuf *mbufq_flush(struct mbufq *mq)
{
    struct mbuf *m = mq->mq_head;
    mq->mq_head = mq->mq_tail = NULL; mq->mq_len = 0;
    return m;
}
static __inline void mbufq_concat(struct mbufq *dst, struct mbufq *src)
{
    if (src->mq_head == NULL)
        return;
    if (dst->mq_tail == NULL) dst->mq_head = src->mq_head; else dst->mq_tail->m_nextpkt = src->mq_head;
    dst->mq_tail = src->mq_tail; dst->mq_len += src->mq_len;
    src->mq_head = src->mq_tail = NULL; src->mq_len = 0;
}
static __inline void mbufq_drain(struct mbufq *mq)
{
    struct mbuf *m;
    while ((m = mbufq_dequeue(mq)) != NULL)
        m_freem(m);
}

#endif
