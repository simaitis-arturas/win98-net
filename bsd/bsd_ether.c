/* bsd_ether.c - what an Ethernet card's driver needs of an interface beyond
 * bsd_ifnet.c: the send queue of a driver with if_start (FreeBSD's net/if.c),
 * the CRC its multicast filter is made with (net/if_ethersubr.c), the
 * checksum of an IP pseudo header. For builds with BSD_IF_SENDQ. */
#include "bsd_compat.h"
#include <net/if.h>
#include <net/ethernet.h>
#include "port.h"

/* ---- the send queue */
void if_setsendqready(struct ifnet *ifp)
{
    if (ifp->if_snd.ifq_mtx.lock_object.lo_name == NULL)
        mtx_init(&ifp->if_snd.ifq_mtx, "if send queue", NULL, MTX_DEF);
    if (ifp->if_transmit == NULL)
        ifp->if_transmit = bsd_if_start_transmit;
}

struct mbuf *if_dequeue(struct ifnet *ifp)
{
    struct mbuf *m;

    IF_DEQUEUE(&ifp->if_snd, m);
    return m;
}

void if_sendq_prepend(struct ifnet *ifp, struct mbuf *m)
{
    IF_PREPEND(&ifp->if_snd, m);
}

void bsd_if_sendq_purge(struct ifnet *ifp)
{
    IF_DRAIN(&ifp->if_snd);
}

/* FreeBSD's if_transmit_default() with IFQ_HANDOFF(): a full queue drops the frame */
int bsd_if_start_transmit(struct ifnet *ifp, struct mbuf *m)
{
    if (_IF_QFULL(&ifp->if_snd)) {
        if_inc_counter(ifp, IFCOUNTER_OQDROPS, 1);
        m_freem(m);
        return ENOBUFS;
    }
    IF_ENQUEUE(&ifp->if_snd, m);
    if (!(ifp->if_drv_flags & IFF_DRV_OACTIVE) && ifp->if_start != NULL)
        ifp->if_start(ifp);
    return 0;
}

void ether_bpf_mtap_if(struct ifnet *ifp, struct mbuf *m)
{
    /* STUB: no bpf: nobody listens */
}

/* ---- FreeBSD's net/if_ethersubr.c */
uint32_t ether_crc32_le(const uint8_t *buf, size_t len)
{
    static const uint32_t crctab[] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };
    uint32_t crc = 0xffffffffU;
    size_t i;

    for (i = 0; i < len; i++) {
        crc ^= buf[i];
        crc = (crc >> 4) ^ crctab[crc & 0xf];
        crc = (crc >> 4) ^ crctab[crc & 0xf];
    }
    return crc;
}

uint32_t ether_crc32_be(const uint8_t *buf, size_t len)
{
    uint32_t crc = 0xffffffffU, carry;
    size_t i;
    int bit;
    uint8_t data;

    for (i = 0; i < len; i++)
        for (data = *buf++, bit = 0; bit < 8; bit++, data >>= 1) {
            carry = ((crc & 0x80000000U) ? 1 : 0) ^ (data & 0x01);
            crc <<= 1;
            if (carry)
                crc = (crc ^ 0x04c11db6) | carry;       /* ETHER_CRC_POLY_BE */
        }
    return crc;
}

/* ---- FreeBSD's in_pseudo(): the sum of three 32-bit words, folded to 16
 * bits and not complemented. Nothing here asks a driver for checksums or
 * TSO, so nothing calls it; it is what the imported code names */
u_short in_pseudo(u_int32_t a, u_int32_t b, u_int32_t c)
{
    uint64_t sum = (uint64_t)a + b + c;

    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (u_short)sum;
}
