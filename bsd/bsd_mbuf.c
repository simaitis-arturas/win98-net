/* bsd_mbuf.c - mbufs (see bsd_mbuf.h for what is simplified), and the
 * bus_dma functions, which here only have to know where memory is. */
#include "bsd_compat.h"
#include "port.h"

/* ------------------------------------------------------------------ the pool
 * Buffers are taken from port_dma_alloc() BSD_MBUF_BLOCK at a time, when the
 * free list is empty, and never given back. */
#define BSD_MBUF_BLOCK  30              /* 65,280 bytes: no request above 64 KB */
#ifndef BSD_MBUF_MAX                    /* a driver with bigger rings says so in its build */
#define BSD_MBUF_MAX    270             /* 9 blocks, 587 KB: 80 in the receive ring, 80 being
                                         * sent, the rest for frames on their way up or
                                         * waiting to be put in order */
#endif
#define BSD_MBUF_SIZE   (BSD_MHEAD + MCLBYTES)
#define MT_FREE         0xff            /* m_type of an mbuf on the free list */

static struct mbuf *mfree;
static unsigned mtotal, mnfree;
#ifdef BSD_MEM_RELEASE
static struct mbuf *mblocks[BSD_MBUF_MAX / BSD_MBUF_BLOCK];     /* what pool_grow() took, to give it back */
#endif

static int pool_grow(void)
{
    struct mbuf *m;
    uint32_t phys;
    char *buf;
    int i;

    if (mtotal + BSD_MBUF_BLOCK > BSD_MBUF_MAX)
        return 0;
    m = port_alloc(BSD_MBUF_BLOCK * sizeof(*m));
    if (m == NULL)
        return 0;
    buf = bsd_dma_alloc(BSD_MBUF_BLOCK * BSD_MBUF_SIZE, &phys);
    if (buf == NULL) {
        port_free(m);
        return 0;
    }
#ifdef BSD_MEM_RELEASE
    mblocks[mtotal / BSD_MBUF_BLOCK] = m;
#endif
    for (i = 0; i < BSD_MBUF_BLOCK; i++, m++) {
        memset(m, 0, sizeof(*m));
        m->m_base = buf + i * BSD_MBUF_SIZE;
        m->m_phys = phys + (uint32_t)i * BSD_MBUF_SIZE;
        m->m_type = MT_FREE;
        m->m_next = mfree;
        mfree = m;
    }
    mtotal += BSD_MBUF_BLOCK;
    mnfree += BSD_MBUF_BLOCK;
    return 1;
}

#ifdef BSD_MEM_RELEASE
void bsd_dma_forget(void);              /* bsd_kern.c */

unsigned bsd_mem_release(void)
{
    unsigned i, held = mtotal - mnfree;

    for (i = 0; i < mtotal / BSD_MBUF_BLOCK; i++)
        port_free(mblocks[i]);
    mfree = NULL;
    mtotal = mnfree = 0;
    bsd_dma_forget();
    return held;
}
#endif

void bsd_mbuf_stats(unsigned *total, unsigned *nfree)
{
    *total = mtotal;
    *nfree = mnfree;
}

static struct mbuf *m_new(short type, int flags)
{
    struct mbuf *m;

    if (mfree == NULL && !pool_grow())
        return NULL;
    m = mfree;
    mfree = m->m_next;
    mnfree--;
    m->m_next = m->m_nextpkt = NULL;
    m->m_data = m->m_base + BSD_MHEAD;
    m->m_len = 0;
    m->m_type = (uint8_t)type;
    m->m_flags = M_EXT | (flags & M_PKTHDR);
    m->m_ext.ext_buf = m->m_base + BSD_MHEAD;
    m->m_ext.ext_size = MCLBYTES;
    m->m_ext.ext_type = EXT_CLUSTER;
    memset(&m->m_pkthdr, 0, sizeof(m->m_pkthdr));
    SLIST_INIT(&m->m_pkthdr.tags);
    return m;
}

struct mbuf *m_get(int how, short type)
{
    return m_new(type, 0);
}

struct mbuf *m_gethdr(int how, short type)
{
    return m_new(type, M_PKTHDR);
}

struct mbuf *m_getcl(int how, short type, int flags)
{
    return m_new(type, flags);
}

struct mbuf *m_get2(int size, int how, short type, int flags)
{
    return size > MCLBYTES ? NULL : m_new(type, flags);
}

struct mbuf *m_getjcl(int how, short type, int flags, int size)
{
    return size > MCLBYTES ? NULL : m_new(type, flags);
}

int m_clget(struct mbuf *m, int how)
{
    return 1;
}

struct mbuf *m_getm2(struct mbuf *m, int len, int how, short type, int flags)
{
    struct mbuf *top = NULL, **tail = &top, *n;

    for (; len > 0; len -= MCLBYTES) {
        n = m_new(type, top == NULL && m == NULL ? flags : 0);
        if (n == NULL) {
            m_freem(top);
            return NULL;
        }
        *tail = n;
        tail = &n->m_next;
    }
    if (m == NULL)
        return top;
    m_last(m)->m_next = top;
    return m;
}

struct mbuf *m_free(struct mbuf *m)
{
    struct mbuf *n = m->m_next;

    if (m->m_type == MT_FREE)
        port_panic("m_free: freed twice");
    if (m->m_flags & M_PKTHDR)
        m_tag_delete_chain(m, NULL);
    m->m_type = MT_FREE;
    m->m_flags = 0;
    m->m_nextpkt = NULL;
    m->m_next = mfree;
    mfree = m;
    mnfree++;
    return n;
}

void m_freem(struct mbuf *m)
{
    while (m != NULL)
        m = m_free(m);
}

void m_freemp(struct mbuf *m)
{
    while (m != NULL) {
        struct mbuf *n = m->m_nextpkt;

        m_freem(m);
        m = n;
    }
}

unsigned bsd_mbuf_len(const struct mbuf *m)
{
    return (unsigned)m->m_pkthdr.len;
}

void bsd_mbuf_copy(const struct mbuf *m, unsigned off, unsigned len, void *out)
{
    m_copydata(m, (int)off, (int)len, out);
}

void bsd_mbuf_free(struct mbuf *m)
{
    m_freem(m);
}

/* ------------------------------------------------------------------ the data */
struct mbuf *m_last(struct mbuf *m)
{
    while (m->m_next != NULL)
        m = m->m_next;
    return m;
}

u_int m_length(struct mbuf *m, struct mbuf **last)
{
    struct mbuf *l = m;
    u_int len = 0;

    for (; m != NULL; m = m->m_next) {
        len += (u_int)m->m_len;
        l = m;
    }
    if (last != NULL)
        *last = l;
    return len;
}

u_int m_fixhdr(struct mbuf *m)
{
    u_int len = m_length(m, NULL);

    m->m_pkthdr.len = (int32_t)len;
    return len;
}

void m_align(struct mbuf *m, int len)
{
    int adjust = M_SIZE(m) - len;

    m->m_data += adjust & ~(int)(sizeof(long) - 1);
}

/* FreeBSD's uipc_mbuf.c */
void m_adj(struct mbuf *mp, int req_len)
{
    struct mbuf *m = mp;
    int len = req_len, count;

    if (m == NULL)
        return;
    if (len >= 0) {
        while (m != NULL && len > 0) {
            if (m->m_len <= len) {
                len -= m->m_len;
                m->m_len = 0;
                m = m->m_next;
            } else {
                m->m_len -= len;
                m->m_data += len;
                len = 0;
            }
        }
        if (mp->m_flags & M_PKTHDR)
            mp->m_pkthdr.len -= req_len - len;
        return;
    }
    len = -len;
    count = 0;
    for (;;) {
        count += m->m_len;
        if (m->m_next == NULL)
            break;
        m = m->m_next;
    }
    if (m->m_len >= len) {
        m->m_len -= len;
        if (mp->m_flags & M_PKTHDR)
            mp->m_pkthdr.len -= len;
        return;
    }
    count -= len;
    if (count < 0)
        count = 0;
    m = mp;
    if (m->m_flags & M_PKTHDR)
        m->m_pkthdr.len = count;
    for (; m != NULL; m = m->m_next) {
        if (m->m_len >= count) {
            m->m_len = count;
            if (m->m_next != NULL) {
                m_freem(m->m_next);
                m->m_next = NULL;
            }
            break;
        }
        count -= m->m_len;
    }
}

/* the first len bytes into the first mbuf */
struct mbuf *m_pullup(struct mbuf *m, int len)
{
    struct mbuf *n;

    if (m->m_len >= len)
        return m;
    if (len > MCLBYTES)
        goto bad;
    if (M_TRAILINGSPACE(m) < len - m->m_len) {
        /* make room behind the data: move it to where a new mbuf's starts */
        char *start = m->m_base + (M_LEADINGSPACE(m) < BSD_MHEAD ? M_LEADINGSPACE(m) : BSD_MHEAD);

        memmove(start, m->m_data, (size_t)m->m_len);
        m->m_data = start;
    }
    while (m->m_len < len && (n = m->m_next) != NULL) {
        int take = len - m->m_len < n->m_len ? len - m->m_len : n->m_len;

        memcpy(m->m_data + m->m_len, n->m_data, (size_t)take);
        m->m_len += take;
        n->m_data += take;
        n->m_len -= take;
        if (n->m_len == 0)
            m->m_next = m_free(n);
    }
    if (m->m_len >= len)
        return m;
bad:
    m_freem(m);
    return NULL;
}

void m_copydata(const struct mbuf *m, int off, int len, caddr_t out)
{
    for (; m != NULL && off >= m->m_len; m = m->m_next)
        off -= m->m_len;
    for (; len > 0; m = m->m_next) {
        int n;

        if (m == NULL)
            port_panic("m_copydata: the chain is too short");
        n = m->m_len - off < len ? m->m_len - off : len;
        memcpy(out, m->m_data + off, (size_t)n);
        out += n;
        len -= n;
        off = 0;
    }
}

/* writes over the packet from off on; lengthens the chain if it must */
void m_copyback(struct mbuf *m0, int off, int len, c_caddr_t in)
{
    struct mbuf *m = m0, *n;
    int total = 0, mlen;

    if (m0 == NULL)
        return;
    while (off > (mlen = m->m_len)) {
        off -= mlen;
        total += mlen;
        if (m->m_next == NULL) {
            n = m_new(m->m_type, 0);
            if (n == NULL)
                goto out;
            memset(n->m_data, 0, MCLBYTES);
            n->m_len = len + off < MCLBYTES ? len + off : MCLBYTES;
            m->m_next = n;
        }
        m = m->m_next;
    }
    while (len > 0) {
        if (m->m_next == NULL && len > m->m_len - off)
            m->m_len += len - (m->m_len - off) < M_TRAILINGSPACE(m) ?
                len - (m->m_len - off) : M_TRAILINGSPACE(m);
        mlen = m->m_len - off < len ? m->m_len - off : len;
        memcpy(m->m_data + off, in, (size_t)mlen);
        in += mlen;
        len -= mlen;
        mlen += off;
        off = 0;
        total += mlen;
        if (len == 0)
            break;
        if (m->m_next == NULL) {
            n = m_new(m->m_type, 0);
            if (n == NULL)
                break;
            n->m_len = len < MCLBYTES ? len : MCLBYTES;
            m->m_next = n;
        }
        m = m->m_next;
    }
out:
    if ((m0->m_flags & M_PKTHDR) && m0->m_pkthdr.len < total)
        m0->m_pkthdr.len = total;
}

int m_append(struct mbuf *m0, int len, c_caddr_t in)
{
    struct mbuf *m = m_last(m0), *n;
    int remainder = len, space = M_TRAILINGSPACE(m);

    if (space > 0) {
        if (space > remainder)
            space = remainder;
        memcpy(m->m_data + m->m_len, in, (size_t)space);
        m->m_len += space;
        in += space;
        remainder -= space;
    }
    while (remainder > 0) {
        n = m_new(m->m_type, 0);
        if (n == NULL)
            break;
        n->m_len = remainder < M_TRAILINGSPACE(n) ? remainder : M_TRAILINGSPACE(n);
        memcpy(n->m_data, in, (size_t)n->m_len);
        in += n->m_len;
        remainder -= n->m_len;
        m->m_next = n;
        m = n;
    }
    if (m0->m_flags & M_PKTHDR)
        m0->m_pkthdr.len += len - remainder;
    return remainder == 0;
}

void m_move_pkthdr(struct mbuf *to, struct mbuf *from)
{
    if (to->m_flags & M_PKTHDR)
        m_tag_delete_chain(to, NULL);
    to->m_flags = (from->m_flags & M_COPYFLAGS) | (to->m_flags & M_EXT);
    to->m_pkthdr = from->m_pkthdr;
    SLIST_INIT(&from->m_pkthdr.tags);       /* the tags went along */
    from->m_flags &= ~M_PKTHDR;
}

int m_dup_pkthdr(struct mbuf *to, const struct mbuf *from, int how)
{
    struct m_tag *t, *copy, *last = NULL;

    if (to->m_flags & M_PKTHDR)
        m_tag_delete_chain(to, NULL);
    to->m_flags = (from->m_flags & M_COPYFLAGS) | (to->m_flags & M_EXT);
    to->m_pkthdr = from->m_pkthdr;
    SLIST_INIT(&to->m_pkthdr.tags);
    SLIST_FOREACH(t, &from->m_pkthdr.tags, m_tag_link) {
        copy = m_tag_alloc(t->m_tag_cookie, t->m_tag_id, t->m_tag_len, how);
        if (copy == NULL) {
            m_tag_delete_chain(to, NULL);
            return 0;
        }
        memcpy(copy + 1, t + 1, t->m_tag_len);
        if (last == NULL)
            SLIST_INSERT_HEAD(&to->m_pkthdr.tags, copy, m_tag_link);
        else
            SLIST_INSERT_AFTER(last, copy, m_tag_link);
        last = copy;
    }
    return 1;
}

/* a copy of len bytes from off on (M_COPYALL: to the end), packed into as
 * few mbufs as they need; with the packet header if off is 0 */
struct mbuf *m_copym(struct mbuf *m, int off, int len, int how)
{
    struct mbuf *top, *n;
    int copyhdr = off == 0 && (m->m_flags & M_PKTHDR), total;

    total = (int)m_length(m, NULL) - off;
    if (total < 0)
        port_panic("m_copym: the chain is too short");
    if (len == M_COPYALL || len > total)
        len = total;
    top = n = m_new(m->m_type, 0);
    if (top == NULL)
        return NULL;
    if (copyhdr) {
        if (!m_dup_pkthdr(top, m, how))
            goto bad;
        top->m_pkthdr.len = len;
    }
    while (len > 0) {
        int take = len < M_TRAILINGSPACE(n) ? len : M_TRAILINGSPACE(n);

        if (take == 0) {
            n->m_next = m_new(m->m_type, 0);
            if (n->m_next == NULL)
                goto bad;
            n = n->m_next;
            n->m_data = n->m_base;          /* a later mbuf needs no room in front */
            continue;
        }
        m_copydata(m, off, take, n->m_data + n->m_len);
        n->m_len += take;
        off += take;
        len -= take;
    }
    return top;
bad:
    m_freem(top);
    return NULL;
}

struct mbuf *m_dup(const struct mbuf *m, int how)
{
    return m_copym((struct mbuf *)(uintptr_t)m, 0, M_COPYALL, how);
}

struct mbuf *m_copypacket(struct mbuf *m, int how)
{
    return m_copym(m, 0, M_COPYALL, how);
}

void m_cat(struct mbuf *m, struct mbuf *n)
{
    m_last(m)->m_next = n;
}

void m_catpkt(struct mbuf *m, struct mbuf *n)
{
    struct mbuf *t;

    m->m_pkthdr.len += n->m_pkthdr.len;
    m_tag_delete_chain(n, NULL);
    for (t = n; t != NULL; t = t->m_next)
        t->m_flags &= ~M_PKTHDR;
    m_cat(m, n);
}

/* cuts the packet after len0 bytes; returns the rest as a packet of its own */
struct mbuf *m_split(struct mbuf *m0, int len0, int how)
{
    struct mbuf *m, *n;
    int len = len0, remain;

    for (m = m0; m != NULL && len > m->m_len; m = m->m_next)
        len -= m->m_len;
    if (m == NULL)
        return NULL;
    remain = m->m_len - len;
    if (!(m0->m_flags & M_PKTHDR) && remain == 0) {
        n = m->m_next;
        m->m_next = NULL;
        return n;
    }
    n = m_new(m0->m_type, m0->m_flags & M_PKTHDR);
    if (n == NULL)
        return NULL;
    if (m0->m_flags & M_PKTHDR) {
        n->m_pkthdr.rcvif = m0->m_pkthdr.rcvif;
        n->m_pkthdr.len = m0->m_pkthdr.len - len0;
        m0->m_pkthdr.len = len0;
    }
    memcpy(n->m_data, m->m_data + len, (size_t)remain);
    n->m_len = remain;
    m->m_len = len;
    n->m_next = m->m_next;
    m->m_next = NULL;
    return n;
}

/* the packet again, in as few mbufs as it needs. NULL if there is no
 * memory: then m0 is as it was */
struct mbuf *m_defrag(struct mbuf *m0, int how)
{
    struct mbuf *top, *n;
    int off = 0, len = (int)m_length(m0, NULL);

    top = n = m_new(m0->m_type, 0);
    if (top == NULL)
        return NULL;
    while (len > 0) {
        int take = len < M_TRAILINGSPACE(n) ? len : M_TRAILINGSPACE(n);

        if (take == 0) {
            n->m_next = m_new(m0->m_type, 0);
            if (n->m_next == NULL) {
                m_freem(top);
                return NULL;
            }
            n = n->m_next;
            n->m_data = n->m_base;
            continue;
        }
        m_copydata(m0, off, take, n->m_data + n->m_len);
        n->m_len += take;
        off += take;
        len -= take;
    }
    if (m0->m_flags & M_PKTHDR)
        m_move_pkthdr(top, m0);
    m_freem(m0);
    return top;
}

/* at most maxfrags mbufs. NULL if it cannot: then m is as it was */
struct mbuf *m_collapse(struct mbuf *m, int how, int maxfrags)
{
    struct mbuf *n;
    int count = 0;

    for (n = m; n != NULL; n = n->m_next)
        count++;
    if (count <= maxfrags)
        return m;
    /* m_defrag(): MCLBYTES in the first, the whole buffer in the others */
    count = (int)m_length(m, NULL) - MCLBYTES;
    if (1 + (count > 0 ? (count + BSD_MBUF_SIZE - 1) / BSD_MBUF_SIZE : 0) > maxfrags)
        return NULL;
    return m_defrag(m, how);
}

/* FreeBSD: private, writable copies of shared clusters. Nothing is shared */
struct mbuf *m_unshare(struct mbuf *m, int how)
{
    return m;
}

/* a new mbuf in front, holding len bytes at its end. Frees m if it cannot */
struct mbuf *m_prepend(struct mbuf *m, int len, int how)
{
    struct mbuf *mn = m_new(m->m_type, 0);

    if (mn == NULL || len > BSD_MBUF_SIZE) {
        if (mn != NULL)
            m_free(mn);
        m_freem(m);
        return NULL;
    }
    if (m->m_flags & M_PKTHDR)
        m_move_pkthdr(mn, m);
    mn->m_next = m;
    mn->m_data = mn->m_base + ((BSD_MBUF_SIZE - len) & ~(int)(sizeof(long) - 1));
    mn->m_len = len;
    return mn;
}

struct mbuf *m_prepend_room(struct mbuf *m, int len, int how)
{
    if (M_LEADINGSPACE(m) >= len) {
        m->m_data -= len;
        m->m_len += len;
    } else
        m = m_prepend(m, len, how);
    if (m != NULL && (m->m_flags & M_PKTHDR))
        m->m_pkthdr.len += len;
    return m;
}

/* ------------------------------------------------------------------ tags */
static void m_tag_free_default(struct m_tag *t)
{
    bsd_free(t, M_TEMP);
}

struct m_tag *m_tag_alloc(uint32_t cookie, uint16_t type, int len, int wait)
{
    struct m_tag *t;

    if (len < 0)
        return NULL;
    t = bsd_malloc(sizeof(*t) + (size_t)len, M_TEMP, wait);
    if (t == NULL)
        return NULL;
    t->m_tag_id = type;
    t->m_tag_len = (uint16_t)len;
    t->m_tag_cookie = cookie;
    t->m_tag_free = m_tag_free_default;
    return t;
}

void m_tag_free(struct m_tag *t)
{
    t->m_tag_free(t);
}

void m_tag_prepend(struct mbuf *m, struct m_tag *t)
{
    SLIST_INSERT_HEAD(&m->m_pkthdr.tags, t, m_tag_link);
}

void m_tag_unlink(struct mbuf *m, struct m_tag *t)
{
    SLIST_REMOVE(&m->m_pkthdr.tags, t, m_tag, m_tag_link);
}

void m_tag_delete(struct mbuf *m, struct m_tag *t)
{
    m_tag_unlink(m, t);
    m_tag_free(t);
}

/* t and all after it; all of them if t is NULL */
void m_tag_delete_chain(struct mbuf *m, struct m_tag *t)
{
    struct m_tag *p, *q;

    p = t != NULL ? t : SLIST_FIRST(&m->m_pkthdr.tags);
    if (p == NULL)
        return;
    while ((q = SLIST_NEXT(p, m_tag_link)) != NULL)
        m_tag_delete(m, q);
    m_tag_delete(m, p);
}

struct m_tag *m_tag_locate(struct mbuf *m, uint32_t cookie, uint16_t type, struct m_tag *start)
{
    struct m_tag *p = start != NULL ? SLIST_NEXT(start, m_tag_link) : SLIST_FIRST(&m->m_pkthdr.tags);

    for (; p != NULL; p = SLIST_NEXT(p, m_tag_link))
        if (p->m_tag_cookie == cookie && p->m_tag_id == type)
            return p;
    return NULL;
}

/* ------------------------------------------------------------------ bus_dma
 * All memory that is ever mapped comes from bsd_dma_alloc() (descriptors) or
 * is an mbuf's buffer: "mapping" is looking up the physical address. */
struct bus_dma_tag {
    bus_size_t maxsize;
    int nsegments;
};
struct bus_dmamap {
    void *vaddr;
};
static struct bus_dmamap plain_map;     /* a map for mbufs holds nothing */

int bus_dma_tag_create(bus_dma_tag_t parent, bus_size_t alignment, bus_addr_t boundary,
    bus_addr_t lowaddr, bus_addr_t highaddr, void *filter, void *filterarg,
    bus_size_t maxsize, int nsegments, bus_size_t maxsegsz, int flags,
    bus_dma_lock_t *lockfunc, void *lockfuncarg, bus_dma_tag_t *dmat)
{
    struct bus_dma_tag *t = bsd_malloc(sizeof(*t), M_DEVBUF, M_ZERO);

    if (t == NULL)
        return ENOMEM;
    t->maxsize = maxsize;
    t->nsegments = nsegments;
    *dmat = t;
    return 0;
}

int bus_dma_tag_destroy(bus_dma_tag_t t)
{
    bsd_free(t, M_DEVBUF);
    return 0;
}

int bus_dmamap_create(bus_dma_tag_t t, int flags, bus_dmamap_t *mapp)
{
    *mapp = &plain_map;
    return 0;
}

int bus_dmamap_destroy(bus_dma_tag_t t, bus_dmamap_t map)
{
    return 0;
}

int bus_dmamem_alloc(bus_dma_tag_t t, void **vaddr, int flags, bus_dmamap_t *mapp)
{
    void *p = bsd_dma_alloc(t->maxsize, NULL);

    if (p == NULL)
        return ENOMEM;
    if (flags & BUS_DMA_ZERO)
        memset(p, 0, t->maxsize);
    *vaddr = p;
    *mapp = &plain_map;
    return 0;
}

void bus_dmamem_free(bus_dma_tag_t t, void *vaddr, bus_dmamap_t map)
{
    bsd_dma_free(vaddr);
}

int bus_dmamap_load(bus_dma_tag_t t, bus_dmamap_t map, void *buf, bus_size_t buflen,
    bus_dmamap_callback_t *callback, void *arg, int flags)
{
    bus_dma_segment_t seg;

    seg.ds_addr = bsd_vtophys(buf);
    seg.ds_len = buflen;
    if (seg.ds_addr == 0) {
        callback(arg, NULL, 0, EINVAL);     /* not memory the card can reach */
        return EINVAL;
    }
    callback(arg, &seg, 1, 0);
    return 0;
}

int bus_dmamap_load_mbuf_sg(bus_dma_tag_t t, bus_dmamap_t map, struct mbuf *m,
    bus_dma_segment_t *segs, int *nsegs, int flags)
{
    int n = 0;

    for (; m != NULL; m = m->m_next) {
        if (m->m_len == 0)
            continue;
        if (n >= t->nsegments) {
            *nsegs = 0;
            return EFBIG;
        }
        segs[n].ds_addr = bsd_mbuf_phys(m, m->m_data);
        segs[n].ds_len = (bus_size_t)m->m_len;
        n++;
    }
    *nsegs = n;
    return 0;
}
