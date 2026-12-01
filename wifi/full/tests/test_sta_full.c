/* test_sta_full.c - the whole driver (full/wifi_full.c on FreeBSD's driver
 * and 802.11 stack) against simulated access points, through drv/wifi.h and
 * the simulated card only: the list of networks, joining an open one, data
 * both ways, a scan while connected, the choice of rate, a receive ring
 * that runs full, losing the access point and finding it again, WPA2 with
 * the keys handed down as Network Tray does it, WEP, a card without an
 * interrupt line, 802.11n with aggregates both ways, WPA2 with a TKIP group
 * key, WPA with TKIP, the multicast filter; and standby: put to sleep and
 * woken by the power requests with the card's power lost in between, power
 * lost without notice, a halt while asleep. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "port.h"
#include "wifi.h"
#include "simcard.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

#define OID_GEN_MEDIA_CONNECT_STATUS        0x00010114
#define OID_802_3_MULTICAST_LIST            0x01010103
#define OID_802_11_BSSID                    0x0D010101
#define OID_802_11_SSID                     0x0D010102
#define OID_802_11_INFRASTRUCTURE_MODE      0x0D010108
#define OID_802_11_ADD_WEP                  0x0D010113
#define OID_802_11_AUTHENTICATION_MODE      0x0D010118
#define OID_802_11_BSSID_LIST_SCAN          0x0D01011A
#define OID_802_11_ENCRYPTION_STATUS        0x0D01011B
#define OID_802_11_ADD_KEY                  0x0D01011D
#define OID_802_11_ASSOCIATION_INFORMATION  0x0D01011F
#define OID_802_11_RSSI                     0x0D010206
#define OID_802_11_BSSID_LIST               0x0D010217
#define OID_GEN_SUPPORTED_LIST              0x00010101
#define OID_GEN_CURRENT_PACKET_FILTER       0x0001010E
#define OID_PNP_CAPABILITIES                0xFD010100
#define OID_PNP_SET_POWER                   0xFD010101
#define OID_PNP_QUERY_POWER                 0xFD010102
#define OID_PNP_ENABLE_WAKE_UP              0xFD010106
#define D0                                  1
#define D3                                  4

static struct simcard card;
static struct wifi *w;
static const uint8_t mac[6] = { 0x00, 0x24, 0x2b, 0x12, 0x34, 0x56 };
static const uint8_t host[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x99 };     /* a computer behind the access points */
static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* what the driver handed to Windows */
static uint8_t up_frame[2048];
static unsigned up_len, up_count;
static char up_order[64];               /* the first byte of the body of each, in the order they came up */
static unsigned dma_bytes, dma_most;    /* memory for the card: all of it, and the biggest piece */
static int link_state, link_ups, link_downs;

static long live_allocs;                /* port_alloc()s not freed yet */
void *port_alloc(size_t size) { live_allocs++; return malloc(size); }
void port_free(void *p) { if (p) live_allocs--; free(p); }
void port_delay(unsigned usec) { card.delay_us += usec; }
void port_log(const char *fmt, va_list ap) { if (getenv("V")) vprintf(fmt, ap); }
void port_panic(const char *why) { printf("PANIC: %s\n", why); exit(2); }
int port_pci_read(void *os, unsigned off, void *buf, unsigned len) { return sim_pci_read(os, off, buf, len); }
int port_pci_write(void *os, unsigned off, const void *buf, unsigned len) { return sim_pci_write(os, off, buf, len); }
uint32_t port_reg_read(void *regs, unsigned reg) { return sim_read(regs, reg); }
void port_reg_write(void *regs, unsigned reg, uint32_t val) { sim_write(regs, reg, val); }
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys)
{
    dma_bytes += size;
    if (size > dma_most)
        dma_most = size;
    return sim_dma_alloc(os, size, phys);
}
void port_rx(void *os, const uint8_t *frame, unsigned len)
{
    memcpy(up_frame, frame, len);
    up_len = len;
    up_order[up_count % (sizeof(up_order) - 1)] = len > 14 ? (char)frame[14] : '?';
    up_count++;
}
void port_link(void *os, int up) { link_state = up; if (up) link_ups++; else link_downs++; }

/* ------------------------------------------------------------ the air */

static int key_slot(const uint8_t *addr, int group, unsigned type);

enum { OPEN, WEP, WPA2, WPA2_MIXED, WPA1 };    /* WPA2_MIXED: TKIP for what goes to everyone */
struct ap {
    uint8_t bssid[6];
    const char *ssid;
    unsigned mhz;
    int sec, on, deaf;                  /* deaf: hears nothing (so acknowledges nothing) */
    int gtk_id;                         /* the number of its group key */
    int rx_flags;                       /* SIM_RX_*: how its next data frames arrive */
    int ht;                             /* 802.11n: one stream, 20 MHz, takes and sends aggregates */
    int lose_seq;                       /* -1, or: the data frame with this sequence number is not heard, once */
    int addba_reqs, addba_resps, bars, aggr_frames;
    uint16_t next_seq;                  /* the next sequence number expected in an aggregate; 0xffff: any */
    int out_of_order;
    unsigned limit_kbps;                /* if not 0: data frames are only heard at rates up to this */
    uint16_t seq;
    /* what it saw */
    int probes, auths, assocs, deauths, disassocs, datas, nulls_pm1, nulls_pm0, associated;
    uint8_t assoc_ies[256];
    unsigned assoc_ie_len;
    uint8_t last[2048];                 /* the last data frame, as sent */
    unsigned last_len;
    uint32_t last_desc[24];
};
static struct ap aps[6];
static int n_aps;

static uint8_t *ap_hdr(struct ap *a, uint8_t *f, uint8_t fc0, uint8_t fc1, const uint8_t *da, const uint8_t *sa)
{
    memset(f, 0, 24);
    f[0] = fc0;
    f[1] = fc1;
    memcpy(f + 4, da, 6);
    memcpy(f + 10, a->bssid, 6);
    memcpy(f + 16, sa, 6);
    f[22] = (uint8_t)(a->seq << 4);
    f[23] = (uint8_t)(a->seq >> 4);
    a->seq++;
    return f + 24;
}

/* what an 802.11n access point adds: its QoS parameters (WMM), and what it
 * can do (MCS 0 to 7, short guard interval) and does (20 MHz, channel) */
static uint8_t *ap_ht_ies(struct ap *a, uint8_t *p)
{
    static const uint8_t wmm[] = { 221, 24, 0x00, 0x50, 0xf2, 2, 1, 1, 0, 0,
        0x03, 0xa4, 0, 0, 0x27, 0xa4, 0, 0, 0x42, 0x43, 0x5e, 0, 0x62, 0x32, 0x2f, 0 };
    memcpy(p, wmm, sizeof(wmm)); p += sizeof(wmm);
    memset(p, 0, 28 + 24);
    p[0] = 45; p[1] = 26; p[2] = 0x2c; p[3] = 0x00; p[4] = 0x03; p[5] = 0xff;
    p += 28;
    p[0] = 61; p[1] = 22; p[2] = (uint8_t)((a->mhz - 2407) / 5);
    return p + 24;
}

static const uint8_t ap_rates[] = { 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24, 50, 4, 0x30, 0x48, 0x60, 0x6c };

/* a beacon (to everyone) or the answer to a probe */
static void ap_beacon(struct ap *a, const uint8_t *da)
{
    static const uint8_t rsn[] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };
    static const uint8_t wpa[] = { 221, 22, 0x00, 0x50, 0xf2, 1, 1, 0, 0x00, 0x50, 0xf2, 2, 1, 0, 0x00, 0x50, 0xf2, 2,
                                   1, 0, 0x00, 0x50, 0xf2, 2 };
    uint8_t f[512], *p;
    unsigned n = (unsigned)strlen(a->ssid);

    if (!a->on || sim_mhz(&card) != a->mhz)
        return;
    p = ap_hdr(a, f, da ? 0x50 : 0x80, 0, da ? da : bcast, a->bssid);
    memset(p, 0x11, 8);                                 /* its clock */
    p[8] = 100; p[9] = 0;                               /* every 100 time units */
    p[10] = (uint8_t)(0x01 | (a->sec != OPEN ? 0x10 : 0) | 0x20);
    p[11] = 0x04;                                       /* short slot time */
    p += 12;
    *p++ = 0; *p++ = (uint8_t)n; memcpy(p, a->ssid, n); p += n;
    memcpy(p, ap_rates, sizeof(ap_rates)); p += sizeof(ap_rates);
    *p++ = 3; *p++ = 1; *p++ = (uint8_t)((a->mhz - 2407) / 5);
    *p++ = 42; *p++ = 1; *p++ = 0;
    if (a->sec == WPA2 || a->sec == WPA2_MIXED) {
        memcpy(p, rsn, sizeof(rsn));
        if (a->sec == WPA2_MIXED)
            p[7] = 2;                                   /* the group cipher: TKIP */
        p += sizeof(rsn);
    }
    if (a->sec == WPA1) { memcpy(p, wpa, sizeof(wpa)); p += sizeof(wpa); }
    if (a->ht)
        p = ap_ht_ies(a, p);
    sim_rx(&card, f, (unsigned)(p - f), 40, -1);
}

/* a data frame from the computer behind the access point; keyix as the chip
 * would report it (-1: sent in clear) */
static void ap_data(struct ap *a, const uint8_t *da, uint16_t type, const uint8_t *body, unsigned len, int keyix,
                    uint32_t pn)
{
    uint8_t f[2048], *p = ap_hdr(a, f, 0x08, (uint8_t)(0x02 | (keyix != -1 ? 0x40 : 0)), da, host);
    unsigned trailer = 0;

    if (keyix != -1 && (a->sec == WPA1 || (a->sec == WPA2_MIXED && (da[0] & 1)))) {
        /* TKIP: the packet number, key id, extended; then the Michael check and the ICV */
        p[0] = (uint8_t)(pn >> 8); p[1] = (uint8_t)((p[0] | 0x20) & 0x7f); p[2] = (uint8_t)pn;
        p[3] = (uint8_t)(0x20 | ((da[0] & 1) ? a->gtk_id << 6 : 0));
        p[4] = (uint8_t)(pn >> 16); p[5] = (uint8_t)(pn >> 24); p[6] = p[7] = 0;
        p += 8;
        trailer = 12;
    } else if (keyix != -1 && (a->sec == WPA2 || a->sec == WPA2_MIXED)) {
        p[0] = (uint8_t)pn; p[1] = (uint8_t)(pn >> 8); p[2] = 0; p[3] = (uint8_t)(0x20 | (keyix >= 0 && keyix < 4 ? keyix << 6 : 0));
        p[4] = (uint8_t)(pn >> 16); p[5] = (uint8_t)(pn >> 24); p[6] = p[7] = 0;
        p += 8;
        trailer = 8;
    } else if (keyix >= 0) {
        p[0] = (uint8_t)pn; p[1] = p[2] = 0; p[3] = (uint8_t)(keyix << 6);
        p += 4;
        trailer = 4;
    }
    memcpy(p, "\xaa\xaa\x03\x00\x00\x00", 6);
    p[6] = (uint8_t)(type >> 8); p[7] = (uint8_t)type;
    memcpy(p + 8, body, len);
    p += 8 + len;
    memset(p, 0xee, trailer);                           /* where the MIC or ICV is */
    sim_rx_flags(&card, f, (unsigned)(p + trailer - f), 40, keyix, a->rx_flags, 0);
}

/* the rate of a try, from the chip's rate code in the descriptor */
static unsigned rate_kbps(unsigned code)
{
    static const struct { uint8_t code; uint16_t kbps; } t[] = {
        { 0x1b, 1000 }, { 0x1a, 2000 }, { 0x19, 5500 }, { 0x18, 11000 },
        { 0x0b, 6000 }, { 0x0f, 9000 }, { 0x0a, 12000 }, { 0x0e, 18000 },
        { 0x09, 24000 }, { 0x0d, 36000 }, { 0x08, 48000 }, { 0x0c, 54000 } };
    unsigned i;

    if (code & 0x80)                    /* 802.11n: MCS 0 to 7, one stream, 20 MHz */
        return (code & 0x7f) < 8 ? (unsigned[]){ 6500, 13000, 19500, 26000, 39000, 52000, 58500, 65000 }[code & 7] : 0;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (t[i].code == (code & ~4u))  /* 4: short preamble */
            return t[i].kbps;
    return 0;
}

/* which of the (up to four) tries of a frame the access point hears: 1 the
 * first ... 0 none. Tries: counts in word 4, rate codes in word 5 */
static int heard(const struct ap *a, const uint32_t *desc)
{
    int i;

    if (!a->limit_kbps)
        return 1;
    for (i = 0; i < 4; i++)
        if (((desc[4] >> (16 + 4 * i)) & 0xf) && rate_kbps((desc[5] >> (8 * i)) & 0xff) <= a->limit_kbps)
            return i + 1;
    return 0;
}

/* an 802.11n data frame from the computer behind the access point, with a
 * sequence number of the caller's, as part of an aggregate or not */
static void ap_qos_data(struct ap *a, unsigned seq, const char *body, int flags)
{
    uint8_t f[256], *p;
    unsigned n = (unsigned)strlen(body);

    memset(f, 0, 28);
    f[0] = 0x88; f[1] = 0x02;
    memcpy(f + 4, mac, 6);
    memcpy(f + 10, a->bssid, 6);
    memcpy(f + 16, host, 6);
    f[22] = (uint8_t)(seq << 4); f[23] = (uint8_t)(seq >> 4);
    p = f + 28;                                         /* QoS control: traffic class 0. The chip fills the header up to 28 bytes */
    memcpy(p, "\xaa\xaa\x03\x00\x00\x00\x08\x00", 8);
    memcpy(p + 8, body, n);
    sim_rx_flags(&card, f, 28 + 8 + n, 40, key_slot(a->bssid, 0, 7), flags, 0x87);  /* MCS 7 */
}

/* a block-ack action frame from the access point: 0 it asks us to take
 * aggregates from sequence number ssn on, 1 it agrees to take ours */
static void ap_addba(struct ap *a, int action, unsigned token, unsigned tid, unsigned ssn)
{
    uint8_t f[64], *p = ap_hdr(a, f, 0xd0, 0, mac, a->bssid);
    unsigned param = 64u << 6 | tid << 2 | 2;           /* 64 frames, immediate block ack */

    *p++ = 3; *p++ = (uint8_t)action; *p++ = (uint8_t)token;
    if (action == 1) { *p++ = 0; *p++ = 0; }            /* status: yes */
    *p++ = (uint8_t)param; *p++ = (uint8_t)(param >> 8);
    *p++ = 0; *p++ = 0;                                 /* no timeout */
    if (action == 0) { *p++ = (uint8_t)(ssn << 4); *p++ = (uint8_t)(ssn >> 4); }
    sim_rx(&card, f, (unsigned)(p - f), 40, -1);
}

static int on_tx(struct simcard *c, const uint8_t *f, unsigned len, const uint32_t *desc)
{
    int i, acked = 0;

    for (i = 0; i < n_aps; i++) {
        struct ap *a = &aps[i];
        uint8_t r[256], *p;
        int to_ap = !memcmp(f + 4, a->bssid, 6);

        if (!a->on || a->deaf || sim_mhz(c) != a->mhz)
            continue;
        if (f[0] == 0x40) {                             /* probe request */
            a->probes++;
            ap_beacon(a, f + 10);
            acked |= to_ap;
            continue;
        }
        if (!to_ap)
            continue;
        acked = 1;
        switch (f[0]) {
        case 0xb0:                                      /* authentication, first frame */
            a->auths++;
            p = ap_hdr(a, r, 0xb0, 0, f + 10, a->bssid);
            p[0] = 0; p[1] = 0; p[2] = 2; p[3] = 0; p[4] = 0; p[5] = 0;
            sim_rx(c, r, 30, 40, -1);
            break;
        case 0x00:                                      /* association request */
            a->assocs++;
            a->associated = 1;
            a->assoc_ie_len = len - 28;
            memcpy(a->assoc_ies, f + 28, a->assoc_ie_len);
            p = ap_hdr(a, r, 0x10, 0, f + 10, a->bssid);
            p[0] = 0x21; p[1] = 0x04; p[2] = 0; p[3] = 0; p[4] = 0x05; p[5] = 0xc0;  /* association id 5 */
            /* its rates, as in its beacon: net80211 takes them from this
             * answer, as the standard says */
            memcpy(p + 6, ap_rates, sizeof(ap_rates));
            p += 6 + sizeof(ap_rates);
            if (a->ht)
                p = ap_ht_ies(a, p);
            sim_rx(c, r, (unsigned)(p - r), 40, -1);
            break;
        case 0xd0:                                      /* action: block ack */
            if (len >= 27 && f[24] == 3 && f[25] == 0) {
                a->addba_reqs++;
                a->next_seq = 0xffff;
                ap_addba(a, 1, f[26], (unsigned)(f[27] >> 2) & 0xf, 0);
            } else if (len >= 27 && f[24] == 3 && f[25] == 1)
                a->addba_resps++;
            break;
        case 0x84:                                      /* block ack request */
            a->bars++;
            break;
        case 0x88: {                                    /* data, 802.11n style */
            unsigned seq = (unsigned)(f[22] | f[23] << 8) >> 4;

            acked = heard(a, desc);
            if ((int)seq == a->lose_seq) {
                a->lose_seq = -1;
                acked = 0;
            }
            if (!acked)
                break;
            if (desc[3] & 0x40000000)                   /* part of an aggregate */
                a->aggr_frames++;
            if (a->next_seq != 0xffff && seq != a->next_seq)
                a->out_of_order++;
            a->next_seq = (uint16_t)((seq + 1) & 0xfff);
            a->datas++;
            a->last_len = len;
            memcpy(a->last, f, len);
            memcpy(a->last_desc, desc, sizeof(a->last_desc));
            break;
        }
        case 0xc0:
            a->deauths++;
            a->associated = 0;
            break;
        case 0xa0:
            a->disassocs++;
            a->associated = 0;
            break;
        case 0x48:                                      /* data with nothing in it */
            if (f[1] & 0x10) a->nulls_pm1++; else a->nulls_pm0++;
            break;
        case 0x08:
            acked = heard(a, desc);
            if (!acked)
                break;
            a->datas++;
            a->last_len = len;
            memcpy(a->last, f, len);
            memcpy(a->last_desc, desc, sizeof(a->last_desc));
            break;
        }
    }
    return acked;
}

/* ------------------------------------------------------------ helpers */

static void pump(void)
{
    int n = 0;
    while (sim_irq(&card) && n++ < 100)
        if (wifi_isr(w))
            wifi_dpc(w);
}

/* a tenth of a second: the access points on the channel send their beacon */
static void tick(int n)
{
    int i;
    while (n--) {
        for (i = 0; i < n_aps; i++)
            ap_beacon(&aps[i], NULL);
        for (unsigned t = 0; t < 100; t += wifi_tick_ms) {
            pump();
            wifi_tick(w);
        }
        pump();
    }
}

static uint32_t set32(uint32_t oid, uint32_t v)
{
    uint32_t a, b;
    return wifi_set(w, oid, &v, 4, &a, &b);
}

static uint32_t query(uint32_t oid, void *buf, uint32_t len, uint32_t *got)
{
    uint32_t need;
    return wifi_query(w, oid, buf, len, got, &need);
}

static uint32_t set_ssid(const char *ssid)
{
    uint8_t b[36];
    uint32_t a, c;
    memset(b, 0, sizeof(b));
    b[0] = (uint8_t)strlen(ssid);
    memcpy(b + 4, ssid, strlen(ssid));
    return wifi_set(w, OID_802_11_SSID, b, 36, &a, &c);
}

static int connected(void)
{
    uint32_t v = 9, n;
    CHECK(query(OID_GEN_MEDIA_CONNECT_STATUS, &v, 4, &n) == 0);
    return v == 0;
}

static uint8_t list[65536];
/* the list of networks as Network Tray reads it; returns the entry of ssid */
static const uint8_t *find_net(const char *ssid, uint32_t *count)
{
    uint32_t n = 0, off = 4, i;
    const uint8_t *hit = NULL;

    CHECK(query(OID_802_11_BSSID_LIST, list, sizeof(list), &n) == 0);
    memcpy(count, list, 4);
    for (i = 0; i < *count; i++) {
        const uint8_t *e = list + off;
        uint32_t elen, slen;
        memcpy(&elen, e, 4);
        memcpy(&slen, e + 12, 4);
        CHECK(elen >= 116 && off + elen <= n && (elen & 3) == 0);
        if (slen == strlen(ssid) && !memcmp(e + 16, ssid, slen))
            hit = e;
        off += elen;
    }
    CHECK(off == n);
    return hit;
}

/* The chip's key cache: the entry of the given cipher type (7 none, 0 or 1
 * WEP, 4 TKIP, 6 CCM) for this address, -1 if there is none. Which entry a
 * key is in is the driver's choice (FreeBSD: the group keys in 0 to 3 by
 * their number, the others where there is room), so the tests ask the chip,
 * as it would itself for a frame that comes in. group: the entry for the
 * frames this address sends to everyone (the chip keeps the address shifted
 * by one bit, and what would be its "unicast" mark is off for such a key). */
static int key_slot(const uint8_t *addr, int group, unsigned type)
{
    uint32_t lo = (uint32_t)addr[0] | addr[1] << 8 | addr[2] << 16 | (uint32_t)addr[3] << 24;
    uint32_t hi = (uint32_t)(addr[4] | addr[5] << 8);
    int i;

    lo = lo >> 1 | (hi & 1) << 31;
    hi = hi >> 1 | (group ? 0 : 0x8000);
    for (i = 0; i < 128; i++)
        if (sim_read(&card, 0x8800 + (unsigned)i * 32 + 24) == lo && sim_read(&card, 0x8800 + (unsigned)i * 32 + 28) == hi &&
            (sim_read(&card, 0x8800 + (unsigned)i * 32 + 20) & 7) == type)
            return i;
    return -1;
}

/* an Ethernet frame from Windows: destination, source, type, body */
static int send_eth(const uint8_t *da, uint16_t type, const char *body)
{
    uint8_t e[1514];
    unsigned n = (unsigned)strlen(body);
    memcpy(e, da, 6);
    memcpy(e + 6, mac, 6);
    e[12] = (uint8_t)(type >> 8);
    e[13] = (uint8_t)type;
    memcpy(e + 14, body, n);
    n = wifi_send(w, e, 14 + n);
    pump();
    return (int)n;
}

/* ------------------------------------------------------------ standby */

/* every access to the card: its registers and its PCI configuration */
static unsigned long touches(void)
{
    return card.reads + card.writes + card.pci_reads + card.pci_writes;
}

static struct wifi_power counts(void)
{
    struct wifi_power pw;
    wifi_power_counts(&pw);
    return pw;
}

static int is_asleep(void)
{
    struct wifi_stats st;
    wifi_get_stats(w, &st);
    return st.asleep;
}

/* the keys of a WPA2 network, handed down as Network Tray does after its
 * handshake: ours, then the group's key 1 with the number it is at */
static int give_keys(struct ap *a)
{
    static const uint8_t tk[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    uint8_t b[48];
    uint32_t v, n;
    int ok;

    memset(b, 0, sizeof(b));
    b[0] = 48; b[7] = 0xc0; b[8] = 16;
    memcpy(b + 12, a->bssid, 6);
    memcpy(b + 32, tk, 16);
    ok = wifi_set(w, OID_802_11_ADD_KEY, b, 48, &v, &n) == 0;
    memset(b, 0, sizeof(b));
    b[0] = 48; b[4] = 1; b[7] = 0x20; b[8] = 16;
    memcpy(b + 12, bcast, 6);
    b[24] = 7;
    memcpy(b + 32, tk, 16);
    return ok && wifi_set(w, OID_802_11_ADD_KEY, b, 48, &v, &n) == 0;
}

/* a WPA2 network with its keys in place: a frame out, protected with our
 * key, one in to us and one to everyone */
static int wpa2_both_ways(struct ap *a)
{
    int pk = key_slot(a->bssid, 0, 6), gk = key_slot(a->bssid, 1, 6), d = a->datas, ok;
    unsigned u = up_count;
    uint32_t v = 0, n;

    ok = pk >= 4 && gk == 1 && query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 6;
    ok &= send_eth(host, 0x0800, "secret") == 1 && a->datas == d + 1 && (a->last[1] & 0x40) &&
        !memcmp(a->last + 32, "\xaa\xaa\x03\x00\x00\x00\x08\x00secret", 14) && (int)((a->last_desc[3] >> 13) & 0x7f) == pk;
    ap_data(a, mac, 0x0800, (const uint8_t *)"for your eyes", 13, pk, 1);
    pump();
    ok &= up_count == u + 1 && up_len == 14 + 13 && !memcmp(up_frame + 14, "for your eyes", 13);
    ap_data(a, bcast, 0x0806, (const uint8_t *)"to all", 6, gk, 8);
    pump();
    return ok && up_count == u + 2 && !memcmp(up_frame, bcast, 6) && !memcmp(up_frame + 14, "to all", 6);
}

/* joined to a WPA2 network, the keys not there yet: nothing passes but the
 * handshake. Then the keys, and data both ways */
static int wpa2_up(struct ap *a)
{
    uint8_t b[8];
    uint32_t v = 0, n;
    int d = a->datas, ok;

    ok = connected() && link_state == 1 && query(OID_802_11_BSSID, b, 6, &n) == 0 && !memcmp(b, a->bssid, 6) &&
        sim_mhz(&card) == a->mhz;
    ok &= query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 7;       /* AES, no key */
    ok &= send_eth(host, 0x0800, "too early") == 1 && a->datas == d;
    ok &= send_eth(a->bssid, 0x888e, "handshake 2") == 1 && a->datas == d + 1 && !(a->last[1] & 0x40);
    return ok && give_keys(a) && wpa2_both_ways(a);
}

/* The driver asleep for some tenths of a second, on an interrupt line that
 * another device keeps asking on: the handler, the timer, the work after an
 * interrupt, frames and requests from Windows. Returns how often the card
 * or its configuration was touched */
static unsigned long asleep_for(int tenths, int *claimed)
{
    unsigned long before = touches(), tx = card.tx_seen;
    uint8_t b[256];
    uint32_t v, n, count;
    int i;

    *claimed = 0;
    while (tenths--) {
        for (i = 0; i < n_aps; i++)
            ap_beacon(&aps[i], NULL);
        for (unsigned t = 0; t < 100; t += wifi_tick_ms) {
            *claimed += wifi_isr(w);
            wifi_tick(w);
        }
        wifi_dpc(w);
        memset(b, 0x55, 100);
        CHECK(wifi_send(w, b, 100) == 1);                       /* taken, and dropped */
        CHECK(!connected() && link_state == 0);
        CHECK(query(OID_802_11_SSID, b, 36, &n) == 0 && n == 36 && b[0] == 0);
        CHECK(query(OID_802_11_BSSID, b, 6, &n) != 0);
        CHECK(query(OID_802_11_RSSI, &v, 4, &n) == 0 && (int32_t)v == -100);
        CHECK(query(OID_802_11_AUTHENTICATION_MODE, &v, 4, &n) == 0);
        CHECK(query(0x0D020212, b, sizeof(b), &n) == 0);        /* OID_802_11_STATISTICS */
        CHECK(query(0x00010107, &v, 4, &n) == 0);               /* OID_GEN_LINK_SPEED */
        CHECK(wifi_set(w, OID_802_11_BSSID_LIST_SCAN, b, 0, &v, &n) == 0);
        find_net("home", &count);
    }
    CHECK(card.tx_seen == tx);
    return touches() - before;
}

/* tenths of a second for a card without an interrupt line */
static void tick_polled(int n)
{
    int i;

    while (n--) {
        for (i = 0; i < n_aps; i++)
            ap_beacon(&aps[i], NULL);
        CHECK(!sim_irq(&card));
        for (unsigned t = 0; t < 100; t += wifi_tick_ms)
            wifi_tick(w);
    }
}

/* an open network, polled: a frame out and one in */
static int polled_both_ways(struct ap *a)
{
    int d = a->datas, ok;
    unsigned u = up_count;
    uint8_t e[64];

    memcpy(e, host, 6);
    memcpy(e + 6, mac, 6);
    e[12] = 0x08; e[13] = 0x00;
    memcpy(e + 14, "polled out", 10);
    ok = wifi_send(w, e, 24) == 1;
    tick_polled(1);
    ok &= a->datas == d + 1 && !memcmp(a->last + 32, "polled out", 10);
    ap_data(a, mac, 0x0800, (const uint8_t *)"polled in", 9, -1, 0);
    tick_polled(1);
    return ok && up_count == u + 1 && !memcmp(up_frame + 14, "polled in", 9);
}

/* a new card for a new start: Windows has taken the old one's memory back */
static void new_card(void)
{
    free(card.mem);
    sim_init(&card, mac);
    sim_memory(&card, 1 << 20);
    card.on_tx = on_tx;
    link_state = 0;
}

static void two_networks(void)
{
    struct ap *cafe = &aps[0], *home = &aps[1];

    memset(aps, 0, sizeof(aps));
    memcpy(cafe->bssid, "\x02\xaa\x00\x00\x00\x01", 6); cafe->ssid = "cafe"; cafe->mhz = 2437; cafe->sec = OPEN; cafe->on = 1;
    memcpy(home->bssid, "\x02\xaa\x00\x00\x00\x02", 6); home->ssid = "home"; home->mhz = 2462; home->sec = WPA2; home->on = 1;
    home->gtk_id = 1;
    n_aps = 2;
}

/* per_start: the allocations one start and halt leave behind, as main()
 * measured them without any standby (one: the interface's, which the layer
 * does not free; not standby's doing) */
static void standby_tests(long per_start)
{
    struct ap *cafe = &aps[0], *home = &aps[1];
    struct look k;
    uint8_t b[512], saved_pci[64];
    uint32_t v, n, count;
    unsigned long before, us;
    long allocs_gone;
    int claimed, i, told;

    /* all of main() above, with its scans, its changes of channel and its
     * polled card: the look for a card that lost power never took it for one */
    CHECK(counts().sleeps == 0 && counts().wakes == 0 && counts().recoveries == 0);
    allocs_gone = live_allocs;

    printf("standby: the power requests\n");
    new_card();
    two_networks();
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x168c; k.pci_device = 0x002b;
    w = wifi_create(&card, &card, &k);
    CHECK(w != NULL && wifi_start(w, 1) == 1);
    if (!w)
        return;
    memcpy(saved_pci, card.pci, 64);
    CHECK(set32(OID_GEN_CURRENT_PACKET_FILTER, 0x0b) == 0);
    memset(b, 0xaa, sizeof(b));
    CHECK(query(OID_PNP_CAPABILITIES, b, sizeof(b), &n) == 0 && n == 16);
    for (i = 0; i < 16; i++)
        CHECK(b[i] == 0);
    CHECK(query(OID_PNP_CAPABILITIES, b, 8, &n) != 0);
    v = D3;
    CHECK(query(OID_PNP_QUERY_POWER, &v, 4, &n) == 0);
    CHECK(set32(OID_PNP_ENABLE_WAKE_UP, 0) == 0 && set32(OID_PNP_ENABLE_WAKE_UP, 1) != 0 && set32(OID_PNP_ENABLE_WAKE_UP, 2) != 0);
    CHECK(set32(OID_PNP_SET_POWER, 0) != 0 && set32(OID_PNP_SET_POWER, 5) != 0);
    CHECK(wifi_set(w, OID_PNP_SET_POWER, b, 2, &v, &n) != 0);
    CHECK(query(OID_GEN_SUPPORTED_LIST, b, sizeof(b), &n) == 0 && n == (33 + 22 + 4) * 4 &&
          memmem(b, n, "\x01\x01\x01\xfd", 4) != NULL);
    /* waking while awake: nothing happens */
    before = touches();
    CHECK(set32(OID_PNP_SET_POWER, D0) == 0 && touches() == before && !is_asleep());
    CHECK(counts().sleeps == 0 && counts().wakes == 0);

    /* a WPA2 network, joined and keyed */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0 && set32(OID_802_11_AUTHENTICATION_MODE, 7) == 0 &&
          set32(OID_802_11_ENCRYPTION_STATUS, 6) == 0 && set_ssid("home") == 0);
    tick(30);
    CHECK(home->assocs == 1 && wpa2_up(home));

    printf("standby: asleep, power lost, woken (the configuration kept)\n");
    told = home->disassocs + home->deauths;
    us = card.delay_us;
    CHECK(set32(OID_PNP_SET_POWER, D3) == 0);
    printf("  going to sleep: %lu us of waiting\n", card.delay_us - us);
    /* Windows is told, the access point is told, the chip sleeps */
    CHECK(link_state == 0 && !connected() && is_asleep());
    CHECK(home->disassocs + home->deauths == told + 1);
    CHECK(!card.awake && !card.rx_on && !sim_irq(&card));
    CHECK(query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 7);       /* our key is gone */
    before = touches();
    CHECK(set32(OID_PNP_SET_POWER, D3) == 0 && set32(OID_PNP_SET_POWER, 2) == 0 && touches() == before);
    CHECK(counts().sleeps == 1);
    sim_power_lost(&card, 0);
    n = (uint32_t)asleep_for(30, &claimed);
    CHECK(n == 0 && claimed == 0);
    if (n)
        printf("  asleep: the card was touched %u times\n", (unsigned)n);
    /* what Windows sets while the driver sleeps is kept for the wake */
    CHECK(set32(OID_GEN_CURRENT_PACKET_FILTER, 0x2b) == 0);
    CHECK(wifi_set(w, OID_802_3_MULTICAST_LIST, "\x01\x00\x5e\x00\x00\xfb", 6, &v, &n) == 0);
    CHECK(touches() == before);
    before = card.pci_writes;
    us = card.delay_us;
    CHECK(set32(OID_PNP_SET_POWER, D0) == 0);
    printf("  waking: %lu us of waiting\n", card.delay_us - us);
    /* nothing of the configuration had to be put back; FreeBSD's one byte was written */
    CHECK(card.pci_writes == before + 1 && card.retry_writes == 1);
    CHECK(!is_asleep() && card.awake && card.rx_on && !connected());
    CHECK(counts().sleeps == 1 && counts().wakes == 1 && counts().recoveries == 0);
    CHECK((sim_read(&card, 0x803c) & 0x20) != 0);                               /* the receive filter: promiscuous */
    CHECK((sim_read(&card, 0x8040) | sim_read(&card, 0x8044)) != 0);            /* the multicast filter */
    CHECK(set32(OID_GEN_CURRENT_PACKET_FILTER, 0x0b) == 0 && (sim_read(&card, 0x803c) & 0x20) == 0);
    /* the network that was wanted is joined again: the same access point,
     * and no keys until they are handed down again */
    i = link_ups;
    tick(40);
    CHECK(home->assocs == 2 && link_ups == i + 1 && wpa2_up(home));
    CHECK(set32(OID_PNP_SET_POWER, D0) == 0 && counts().wakes == 1 && connected());

    printf("standby: asleep, power lost with the configuration, woken\n");
    CHECK(set32(OID_PNP_SET_POWER, D3) == 0 && link_state == 0);
    sim_power_lost(&card, 1);
    CHECK(sim_read(&card, 0x4020) == 0xffffffffu);      /* the test's own card: nothing answers */
    n = (uint32_t)asleep_for(30, &claimed);
    CHECK(n == 0 && claimed == 0);
    before = card.pci_writes;
    CHECK(set32(OID_PNP_SET_POWER, D0) == 0);
    CHECK(card.pci_writes > before + 1 && !memcmp(card.pci, saved_pci, 64));
    tick(40);
    CHECK(home->assocs == 3 && wpa2_up(home));
    /* power stays on through the sleep */
    CHECK(set32(OID_PNP_SET_POWER, 3) == 0 && link_state == 0);
    n = (uint32_t)asleep_for(10, &claimed);
    CHECK(n == 0 && claimed == 0);
    CHECK(set32(OID_PNP_SET_POWER, D0) == 0);
    tick(40);
    CHECK(home->assocs == 4 && wpa2_up(home));
    CHECK(counts().sleeps == 3 && counts().wakes == 3 && counts().recoveries == 0);

    printf("standby: power lost while running, and nobody says so\n");
    for (i = 0; i < 2; i++) {
        int downs = link_downs, assocs = home->assocs;

        sim_power_lost(&card, i);
        tick(20);
        /* within two seconds: noticed, Windows told, the chip running again */
        CHECK((int)counts().recoveries == i + 1 && !is_asleep() && card.awake && card.rx_on);
        CHECK(link_downs == downs + 1 && !memcmp(card.pci, saved_pci, 64));
        tick(30);
        CHECK(home->assocs == assocs + 1 && wpa2_up(home));
    }
    CHECK(counts().sleeps == 3 && counts().wakes == 3);
    /* the same with no network wanted: the chip is up and listens to nobody */
    CHECK(set_ssid("\x01\x02\x03\x04\x05\x06\x07\x08") == 0 && !connected());
    tick(10);
    sim_power_lost(&card, 0);
    tick(20);
    CHECK(counts().recoveries == 3 && !is_asleep() && card.awake && card.rx_on);
    CHECK(wifi_set(w, OID_802_11_BSSID_LIST_SCAN, b, 0, &v, &n) == 0);
    tick(25);
    CHECK(find_net("home", &count) != NULL && count == 2);
    /* the card is not there for a while (it reads as all ones, its
     * configuration too): the driver leaves it alone and asks once a
     * second, and takes it up when it is back */
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 0) == 0 && set32(OID_802_11_ENCRYPTION_STATUS, 1) == 0 && set_ssid("cafe") == 0);
    tick(30);
    CHECK(connected() && cafe->assocs == 1);
    sim_power_lost(&card, 1);
    card.pci[0] = card.pci[1] = 0xff;
    tick(15);
    CHECK(is_asleep() && !connected() && link_state == 0);
    before = card.reads + card.writes + card.pci_writes;
    tick(50);
    CHECK(card.reads + card.writes + card.pci_writes == before);
    card.pci[0] = saved_pci[0]; card.pci[1] = saved_pci[1];
    tick(11);
    CHECK(counts().recoveries == 4 && !is_asleep());
    tick(40);
    CHECK(connected() && cafe->assocs == 2);
    i = cafe->datas;
    CHECK(send_eth(host, 0x0800, "back again") == 1 && cafe->datas == i + 1);

    printf("standby: halted while asleep, and started again\n");
    CHECK(set32(OID_PNP_SET_POWER, D3) == 0);
    sim_power_lost(&card, 1);
    wifi_stop(w);
    wifi_destroy(w);
    /* nothing more is left behind than by a halt of a driver that is awake */
    CHECK(live_allocs == allocs_gone + per_start);
    if (live_allocs != allocs_gone + per_start)
        printf("  %ld allocations left, %ld before, %ld for a start\n", live_allocs, allocs_gone, per_start);
    /* Windows starts the adapter again: it has put the configuration back */
    new_card();
    two_networks();
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x168c; k.pci_device = 0x002b;
    w = wifi_create(&card, &card, &k);
    CHECK(w != NULL && wifi_start(w, 1) == 1);
    if (!w)
        return;
    CHECK(!is_asleep() && set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0 && set32(OID_802_11_AUTHENTICATION_MODE, 7) == 0 &&
          set32(OID_802_11_ENCRYPTION_STATUS, 6) == 0 && set_ssid("home") == 0);
    tick(30);
    CHECK(home->assocs == 1 && wpa2_up(home));
    wifi_destroy(w);
    CHECK(live_allocs == allocs_gone + 2 * per_start);

    printf("standby: a card without an interrupt line\n");
    new_card();
    two_networks();
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x168c; k.pci_device = 0x002b;
    w = wifi_create(&card, &card, &k);
    CHECK(w != NULL && wifi_start(w, 0) == 1);
    if (!w)
        return;
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0 && set_ssid("cafe") == 0);
    tick_polled(60);
    CHECK(connected() && cafe->assocs == 1 && polled_both_ways(cafe));
    CHECK(set32(OID_PNP_SET_POWER, D3) == 0 && link_state == 0);
    sim_power_lost(&card, 1);
    n = (uint32_t)asleep_for(20, &claimed);
    CHECK(n == 0 && claimed == 0);
    CHECK(set32(OID_PNP_SET_POWER, D0) == 0 && !sim_irq(&card));
    tick_polled(60);
    CHECK(connected() && cafe->assocs == 2 && polled_both_ways(cafe));
    CHECK(!(sim_read(&card, 0x0024) & 1));              /* the chip's own switch for its interrupts: off */
    sim_power_lost(&card, 0);                           /* and without notice */
    tick_polled(20);
    CHECK(counts().recoveries == 5 && !is_asleep());
    tick_polled(50);
    CHECK(connected() && cafe->assocs == 3 && polled_both_ways(cafe));
    CHECK(!(sim_read(&card, 0x0024) & 1));
    wifi_destroy(w);
    CHECK(live_allocs == allocs_gone + 3 * per_start);
    CHECK(counts().sleeps == 5 && counts().wakes == 4 && counts().recoveries == 5);

    /* the two lines of the report */
    {
        struct look_line lines[12];
        int nl;

        k.starts = 3; k.sleeps = counts().sleeps; k.wakes = counts().wakes; k.recoveries = counts().recoveries;
        nl = look_report(&k, lines, 12);
        CHECK(nl >= 2 && !strcmp(lines[nl - 2].name, "Starts") && !strcmp(lines[nl - 2].text, "3") &&
              !strcmp(lines[nl - 1].name, "Power") && !strcmp(lines[nl - 1].text, "5 sleeps, 4 wakes, 5 recoveries"));
    }
}

int main(void)
{
    static const uint8_t tk[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    struct look k;
    struct wifi_stats st;
    static const uint8_t tkip_key[32] = { 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30,
        0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8,     /* NDIS: the Michael key for what we send */
        0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8 };   /* ... and for what we receive */
    struct ap *cafe = &aps[0], *home = &aps[1], *old = &aps[2], *fast = &aps[3], *mixed = &aps[4], *wpa1 = &aps[5];
    const uint8_t *e;
    uint32_t count, v, n;
    static uint8_t big[1200];
    uint8_t b[512];
    int i, pk, gk, full = 0;
    long allocs_first;

    sim_init(&card, mac);
    sim_memory(&card, 1 << 20);
    card.on_tx = on_tx;
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x168c; k.pci_device = 0x002b;

    /* ---- start */
    w = wifi_create(&card, &card, &k);
    CHECK(w != NULL);
    if (!w) {
        printf("create failed at stage %s, HAL status %d\n", look_stage_name(k.failed), k.hal_status);
        return 1;
    }
    CHECK(k.stage == LOOK_MEMORY && !memcmp(k.mac, mac, 6) && !memcmp(wifi_mac(w), mac, 6));
    printf("  supports: %s; security: %s\n", k.supports, k.security);
    /* this card's EEPROM names no country, and the channel list then has 40 MHz
     * pairs; with the VAIO's domain (0x65) it has none, and the line says "20 MHz" */
    CHECK(!strcmp(k.supports, "802.11b/g/n, 2.4 GHz, 1 stream, 20/40 MHz, up to 150 Mbit/s"));
    CHECK(!strcmp(k.security, "open, WEP, WPA (TKIP), WPA2 (AES)"));
    CHECK(!sim_irq(&card));
    CHECK(wifi_start(w, 1) == 1);
    CHECK(k.stage == LOOK_START && k.failed == 0 && card.rx_on);
    {
        struct look_line lines[12];
        int nl = look_report(&k, lines, 12);
        for (i = 0; i < nl; i++)
            printf("  %-10s %s\n", lines[i].name, lines[i].text);
        CHECK(nl == 12 && !strcmp(lines[0].text, "all stages done"));
    }
    /* an interrupt of another device on the same line is not ours */
    CHECK(wifi_isr(w) == 0);
    /* it answers as a wireless adapter that is not connected (how Network Tray tells) */
    CHECK(query(OID_802_11_SSID, b, 36, &n) == 0 && n == 36 && b[0] == 0);
    CHECK(!connected());
    CHECK(query(OID_802_11_BSSID, b, 6, &n) != 0);

    /* ---- nobody on the air */
    CHECK(wifi_set(w, OID_802_11_BSSID_LIST_SCAN, b, 0, &v, &n) == 0);
    tick(25);                                           /* net80211 listens 200 ms on a silent channel: 2.2 s (Network Tray waits 3) */
    find_net("cafe", &count);
    CHECK(count == 0);
    wifi_get_stats(w, &st);
    CHECK(st.scans == 1 && st.tx_frames >= 11);         /* a probe on every channel */

    /* ---- three networks */
    n_aps = 3;
    memcpy(cafe->bssid, "\x02\xaa\x00\x00\x00\x01", 6); cafe->ssid = "cafe"; cafe->mhz = 2437; cafe->sec = OPEN; cafe->on = 1;
    memcpy(home->bssid, "\x02\xaa\x00\x00\x00\x02", 6); home->ssid = "home"; home->mhz = 2462; home->sec = WPA2; home->on = 1;
    memcpy(old->bssid, "\x02\xaa\x00\x00\x00\x03", 6); old->ssid = "old"; old->mhz = 2412; old->sec = WEP; old->on = 1;
    CHECK(wifi_set(w, OID_802_11_BSSID_LIST_SCAN, b, 4, &v, &n) == 0);
    tick(25);
    e = find_net("cafe", &count);
    CHECK(count == 3 && e != NULL);
    if (e) {
        memcpy(&v, e + 48, 4); CHECK(v == 0);           /* no privacy */
        memcpy(&v, e + 52, 4); CHECK((int32_t)v == -96 + 40);
        memcpy(&v, e + 72, 4); CHECK(v == 2437000);
        memcpy(&v, e + 92, 4); CHECK(v == 1);
        CHECK(!memcmp(e + 4, cafe->bssid, 6));
    }
    e = find_net("home", &count);
    CHECK(e != NULL);
    if (e) {
        memcpy(&v, e + 48, 4); CHECK(v == 1);
        memcpy(&v, e + 112, 4);                         /* its elements, with the RSN one */
        CHECK(v > 12 + 22 && memmem(e + 116 + 12, v - 12, "\x30\x14\x01\x00\x00\x0f\xac\x04", 8) != NULL);
    }
    CHECK(cafe->probes >= 1 && home->probes >= 1);

    /* ---- an open network */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0);
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 0) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 1) == 0);
    CHECK(set_ssid("cafe") == 0);
    tick(3);
    CHECK(connected() && link_state == 1 && link_ups == 1);
    CHECK(cafe->auths == 1 && cafe->assocs == 1 && sim_mhz(&card) == 2437);
    CHECK(query(OID_802_11_BSSID, b, 6, &n) == 0 && !memcmp(b, cafe->bssid, 6));
    CHECK(query(OID_802_11_SSID, b, 36, &n) == 0 && b[0] == 4 && !memcmp(b + 4, "cafe", 4));
    CHECK(query(OID_802_11_RSSI, &v, 4, &n) == 0 && (int32_t)v == -56);
    /* the chip knows its access point and number: BSSID and association id 5 */
    CHECK(sim_read(&card, 0x8008) == 0x0000aa02 && (sim_read(&card, 0x800c) & 0xffff) == 0x0100 &&
          ((sim_read(&card, 0x800c) >> 16) & 0x3fff) == 5);
    /* out: 802.11 header to the access point, LLC/SNAP, the body */
    CHECK(send_eth(host, 0x0800, "hello over the air") == 1);
    CHECK(cafe->datas == 1 && cafe->last_len == 24 + 8 + 18);
    CHECK(cafe->last[0] == 0x08 && cafe->last[1] == 0x01);
    CHECK(!memcmp(cafe->last + 4, cafe->bssid, 6) && !memcmp(cafe->last + 10, mac, 6) && !memcmp(cafe->last + 16, host, 6));
    CHECK(!memcmp(cafe->last + 24, "\xaa\xaa\x03\x00\x00\x00\x08\x00hello over the air", 26));
    /* FreeBSD gives every access point a key cache entry, also without a key
     * (the chip then says with each frame whom it is from): the descriptor
     * names it, and says "no cipher" */
    CHECK(((cafe->last_desc[8] >> 26) & 3) == 0);       /* no key */
    CHECK((cafe->last_desc[2] & 0xfff) == cafe->last_len + 4);
    /* in */
    ap_data(cafe, mac, 0x0800, (const uint8_t *)"and back", 8, -1, 0);
    pump();
    CHECK(up_count == 1 && up_len == 14 + 8 && !memcmp(up_frame, mac, 6) && !memcmp(up_frame + 6, host, 6));
    CHECK(up_frame[12] == 0x08 && up_frame[13] == 0x00 && !memcmp(up_frame + 14, "and back", 8));
    /* a broadcast; one for somebody else is not ours */
    ap_data(cafe, bcast, 0x0806, (const uint8_t *)"who has", 7, -1, 0);
    ap_data(cafe, host, 0x0800, (const uint8_t *)"not for us", 10, -1, 0);
    ap_data(home, mac, 0x0800, (const uint8_t *)"other network", 13, -1, 0);
    pump();
    CHECK(up_count == 2 && !memcmp(up_frame, bcast, 6));

    /* ---- a scan while connected: the access point is told (and has heard it
     * before we leave the channel), the link stays. FreeBSD's driver, built
     * for 802.11n, scans in one piece, 2.2 s, not channel by channel with
     * visits home in between: one "asleep" and one "awake", not eleven */
    CHECK(wifi_set(w, OID_802_11_BSSID_LIST_SCAN, b, 4, &v, &n) == 0);
    tick(1);
    CHECK(sim_mhz(&card) != 2437 && cafe->nulls_pm1 == 1 && cafe->nulls_pm0 == 0);
    tick(29);
    CHECK(sim_mhz(&card) == 2437 && cafe->nulls_pm1 == 1 && cafe->nulls_pm0 == 1);
    CHECK(connected() && link_downs == 0);
    find_net("home", &count);
    CHECK(count == 3);
    wifi_get_stats(w, &st);
    CHECK(st.scans == 3 && st.beacons > 10);
    /* what Windows sends during a scan is not kept until its end: FreeBSD
     * ends the scan for it, and the frame goes out when we are back */
    CHECK(wifi_set(w, OID_802_11_BSSID_LIST_SCAN, b, 4, &v, &n) == 0);
    tick(1);
    CHECK(sim_mhz(&card) != 2437 && cafe->nulls_pm1 == 2);
    CHECK(send_eth(host, 0x0800, "sent when we are back") == 1);
    CHECK(sim_mhz(&card) == 2437 && cafe->nulls_pm0 == 2 && cafe->datas == 2);
    CHECK(!memcmp(cafe->last + 32, "sent when we are back", 21));
    tick(10);
    CHECK(connected() && link_downs == 0 && sim_mhz(&card) == 2437);
    wifi_get_stats(w, &st);
    CHECK(st.scans == 3);                               /* a scan that was cut short is not announced as done */

    /* ---- rates: a link that carries no more than 24 Mbit/s gets a rate that fits, a good link the top one.
     * FreeBSD's "sample" goes by the time frames took over a while, and tries
     * other rates now and then: the link here is one that hears rates up to
     * a limit (not one that hears every second try), and it gets seconds of
     * traffic, not 25 and 100 frames */
    wifi_get_stats(w, &st);
    v = st.rate_kbps;
    CHECK(v == 54000);                                  /* heard well, so it started at the top */
    cafe->limit_kbps = 24000;
    for (i = 0; i < 30; i++) {
        int j;
        for (j = 0; j < 5; j++)
            send_eth(host, 0x0800, "x");
        tick(1);
    }
    /* "the rate" is where a frame's tries start: one step above what the
     * link carries, the next try being at what it carries, is what costs
     * the least time here */
    wifi_get_stats(w, &st);
    CHECK(st.rate_kbps < v && st.rate_kbps >= 12000 && st.tx_retries > 0);
    cafe->limit_kbps = 0;
    for (i = 0; i < 130; i++) {                         /* a rate that failed is left alone for ten seconds */
        int j;
        for (j = 0; j < 5; j++)
            send_eth(host, 0x0800, "x");
        tick(1);
    }
    wifi_get_stats(w, &st);
    CHECK(st.rate_kbps == 54000);

    /* ---- the receive ring runs full before anyone looks: it is started again */
    for (i = 0; i < 100; i++)                           /* 80 buffers here */
        ap_data(cafe, mac, 0x0800, (const uint8_t *)"flood", 5, -1, 0);
    pump();
    wifi_get_stats(w, &st);
    CHECK(card.rx_lost > 0 && st.rx_restarts == 1 && card.rx_on);
    i = (int)up_count;
    ap_data(cafe, mac, 0x0800, (const uint8_t *)"after", 5, -1, 0);
    pump();
    CHECK((int)up_count == i + 1 && !memcmp(up_frame + 14, "after", 5));

    /* ---- the access point goes away, and comes back */
    /* net80211 counts beacons in periods of 14 beacon times (1.4 s): after
     * one without any it asks the access point, after the second it gives
     * up: 3 to 4.5 s */
    cafe->on = 0;
    tick(25);
    CHECK(connected());                                 /* not that fast */
    tick(25);
    CHECK(!connected() && link_state == 0 && link_downs == 1);
    CHECK(send_eth(host, 0x0800, "nowhere") == 1);      /* taken and dropped */
    tick(100);
    CHECK(!connected());
    cafe->on = 1;
    tick(150);
    CHECK(connected() && link_ups == 2 && cafe->assocs == 2);
    /* it throws us out: joined again */
    {
        uint8_t f[26];
        ap_hdr(cafe, f, 0xc0, 0, mac, cafe->bssid);
        f[24] = 4; f[25] = 0;
        sim_rx(&card, f, 26, 40, -1);
        pump();
        CHECK(!connected() && link_downs == 2);
        tick(30);
        CHECK(connected() && link_ups == 3);
    }

    /* ---- WPA2, as Network Tray drives it */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0);
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 7) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 6) == 0);
    CHECK(set_ssid("home") == 0);
    /* the old network was told: by a disassociation, which is what FreeBSD
     * sends when it leaves a network it is associated with */
    CHECK(cafe->disassocs == 1 && cafe->deauths == 0 && link_downs == 3);
    tick(30);
    CHECK(connected() && home->assocs == 1 && sim_mhz(&card) == 2462);
    /* the request carried the RSN element, and the driver can say which */
    CHECK(memmem(home->assoc_ies, home->assoc_ie_len, "\x30\x14\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x02\x00\x00", 22) != NULL);
    CHECK(query(OID_802_11_ASSOCIATION_INFORMATION, b, sizeof(b), &n) == 0 && n >= 40);
    memcpy(&v, b + 16, 4);
    memcpy(&count, b + 20, 4);
    CHECK(count == 40 && v == home->assoc_ie_len && !memcmp(b + 40, home->assoc_ies, v));
    CHECK(query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 7);   /* AES, no key yet */
    /* before the keys: only the handshake passes, in clear */
    i = home->datas;
    CHECK(send_eth(host, 0x0800, "too early") == 1 && home->datas == i);
    CHECK(send_eth(home->bssid, 0x888e, "handshake 2") == 1 && home->datas == i + 1);
    CHECK(!(home->last[1] & 0x40) && !memcmp(home->last + 30, "\x88\x8ehandshake 2", 13));
    i = (int)up_count;
    ap_data(home, mac, 0x0800, (const uint8_t *)"too early", 9, -1, 0);
    ap_data(home, mac, 0x888e, (const uint8_t *)"handshake 3", 11, -1, 0);
    pump();
    CHECK((int)up_count == i + 1 && up_frame[12] == 0x88 && up_frame[13] == 0x8e);
    /* the pairwise key, then the group key with the number it is at */
    memset(b, 0, sizeof(b));
    b[0] = 48; b[7] = 0xc0; b[8] = 16;                  /* index 0xC0000000: pairwise, transmit */
    memcpy(b + 12, home->bssid, 6);
    memcpy(b + 32, tk, 16);
    CHECK(wifi_set(w, OID_802_11_ADD_KEY, b, 48, &v, &n) == 0);
    memset(b, 0, sizeof(b));
    b[0] = 48; b[4] = 1; b[7] = 0x20; b[8] = 16;        /* index 0x20000001: group key 1, with its number */
    memcpy(b + 12, bcast, 6);
    b[24] = 7;
    memcpy(b + 32, tk, 16);
    CHECK(wifi_set(w, OID_802_11_ADD_KEY, b, 48, &v, &n) == 0);
    CHECK(query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 6);
    /* the keys are in the chip's key cache: ours with the access point's
     * address, the group's as key 1 with that address as a group address */
    pk = key_slot(home->bssid, 0, 6);
    gk = key_slot(home->bssid, 1, 6);
    CHECK(pk >= 4 && gk == 1);
    CHECK(sim_read(&card, 0x8800 + (unsigned)pk * 32 + 0) == 0x04030201u);
    /* out: protected, a packet number, the key named in the descriptor, room for the MIC */
    CHECK(send_eth(host, 0x0800, "secret") == 1);
    CHECK(home->last_len == 24 + 8 + 8 + 6 && (home->last[1] & 0x40));
    CHECK(home->last[24] == 1 && home->last[27] == 0x20 && !memcmp(home->last + 32, "\xaa\xaa\x03\x00\x00\x00\x08\x00secret", 14));
    CHECK((home->last_desc[2] & 0x40000000) && (int)((home->last_desc[3] >> 13) & 0x7f) == pk);
    CHECK((home->last_desc[2] & 0xfff) == home->last_len + 8 + 4);
    CHECK(((home->last_desc[8] >> 26) & 3) == 2);      /* cipher: AES */
    send_eth(host, 0x0800, "secret");
    CHECK(home->last[24] == 2);
    /* in: header and MIC taken off; the same number again is refused */
    i = (int)up_count;
    ap_data(home, mac, 0x0800, (const uint8_t *)"for your eyes", 13, pk, 1);
    pump();
    CHECK((int)up_count == i + 1 && up_len == 14 + 13 && !memcmp(up_frame + 14, "for your eyes", 13));
    ap_data(home, mac, 0x0800, (const uint8_t *)"for your eyes", 13, pk, 1);
    ap_data(home, mac, 0x0800, (const uint8_t *)"in clear", 8, -1, 0);
    ap_data(home, mac, 0x0800, (const uint8_t *)"no key", 6, -2, 9);
    pump();
    CHECK((int)up_count == i + 1);
    ap_data(home, bcast, 0x0806, (const uint8_t *)"to all", 6, gk, 7);        /* not newer than the group key's number */
    pump();
    CHECK((int)up_count == i + 1);
    ap_data(home, bcast, 0x0806, (const uint8_t *)"to all", 6, gk, 8);
    pump();
    CHECK((int)up_count == i + 2 && !memcmp(up_frame, bcast, 6) && !memcmp(up_frame + 14, "to all", 6));
    wifi_get_stats(w, &st);
    /* the two repeated and the one without a key, as with the small
     * driver; and the two in clear (before the keys, and after), which
     * net80211 counts among these */
    CHECK(st.rx_crypt_err == 5);

    /* ---- "disconnect": Windows names a network of control characters */
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 0) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 1) == 0);
    CHECK(set_ssid("\x01\x02\x03\x04\x05\x06\x07\x08") == 0);
    CHECK(!connected() && home->disassocs == 1 && home->deauths == 0);
    wifi_get_stats(w, &st);
    i = (int)st.scans;
    tick(100);
    wifi_get_stats(w, &st);
    /* and it does not go looking. Joins: here the times it got associated
     * (cafe, cafe when it was back, cafe after being thrown out, home) */
    CHECK(!connected() && (int)st.scans == i && st.joins == 4);

    /* ---- WEP: the key first, then the network */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0);
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 0) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 0) == 0);
    memset(b, 0, sizeof(b));
    b[0] = 17; b[7] = 0x80; b[8] = 5;                   /* key 0, the one to send with */
    memcpy(b + 12, "abcde", 5);
    CHECK(wifi_set(w, OID_802_11_ADD_WEP, b, 17, &v, &n) == 0);
    CHECK(set_ssid("old") == 0);
    tick(30);
    CHECK(connected() && old->assocs == 1 && sim_mhz(&card) == 2412);
    CHECK(send_eth(host, 0x0800, "wep") == 1);
    CHECK(old->last_len == 24 + 4 + 8 + 3 && (old->last[1] & 0x40) && (old->last[27] >> 6) == 0);
    CHECK((old->last_desc[2] & 0x40000000) && ((old->last_desc[3] >> 13) & 0x7f) == 0);
    CHECK((old->last_desc[2] & 0xfff) == old->last_len + 4 + 4);
    i = (int)up_count;
    ap_data(old, mac, 0x0800, (const uint8_t *)"wep back", 8, 0, 5);
    pump();
    CHECK((int)up_count == i + 1 && up_len == 14 + 8 && !memcmp(up_frame + 14, "wep back", 8));
    /* what this driver does not do is refused, not half done */
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 1) != 0);       /* shared-key WEP */
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 3) != 0);       /* WPA with 802.1X */

    /* ---- 802.11n: an access point that offers it is joined with it */
    n_aps = 6;
    memcpy(fast->bssid, "\x02\xaa\x00\x00\x00\x04", 6); fast->ssid = "fast"; fast->mhz = 2452; fast->sec = OPEN; fast->ht = 1; fast->on = 1;
    memcpy(mixed->bssid, "\x02\xaa\x00\x00\x00\x05", 6); mixed->ssid = "mixed"; mixed->mhz = 2422; mixed->sec = WPA2_MIXED; mixed->gtk_id = 2; mixed->on = 1;
    memcpy(wpa1->bssid, "\x02\xaa\x00\x00\x00\x06", 6); wpa1->ssid = "wpa1"; wpa1->mhz = 2427; wpa1->sec = WPA1; wpa1->gtk_id = 1; wpa1->on = 1;
    fast->lose_seq = mixed->lose_seq = wpa1->lose_seq = -1;
    fast->next_seq = 0xffff;
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0);
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 0) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 1) == 0);
    CHECK(set_ssid("fast") == 0);
    CHECK(old->disassocs == 1);
    tick(40);
    CHECK(connected() && fast->assocs == 1 && sim_mhz(&card) == 2452);
    /* our request said what we can do: the QoS element and the 802.11n one (MCS 0 to 7) */
    CHECK(memmem(fast->assoc_ies, fast->assoc_ie_len, "\xdd\x07\x00\x50\xf2\x02\x00\x01", 8) != NULL);
    e = memmem(fast->assoc_ies, fast->assoc_ie_len, "\x2d\x1a", 2);
    CHECK(e != NULL && e[5] == 0xff && e[6] == 0x00);
    /* data goes as QoS data, at an 802.11n rate */
    CHECK(send_eth(host, 0x0800, "quick") == 1);
    /* (the chip wants the header's 26 bytes filled up to 28, and takes the two out on the air) */
    CHECK(fast->datas == 1 && fast->last[0] == 0x88 && fast->last_len == 28 + 8 + 5);
    CHECK(!memcmp(fast->last + 28, "\xaa\xaa\x03\x00\x00\x00\x08\x00quick", 13));
    CHECK(fast->last_desc[5] & 0x80);                   /* the first try's rate code: an MCS */
    i = (int)up_count;
    ap_qos_data(fast, 700, "n back", 0);
    pump();
    CHECK((int)up_count == i + 1 && up_len == 14 + 6 && !memcmp(up_frame + 14, "n back", 6));
    /* enough traffic, and net80211 asks for a block-ack agreement; with it
     * the driver sends frames that wait together as aggregates. The access
     * point gets every frame once and in order, also when it misses one of
     * an aggregate at first: its block ack says so and the frame comes again */
    CHECK(fast->addba_reqs == 0 && card.tx_aggregates == 0);
    memset(big, 'S', sizeof(big));
    memcpy(big, "\x02\x00\x00\x00\x00\x99\x00\x24\x2b\x12\x34\x56\x08\x00", 14);
    for (i = 0; i < 30; i++) {
        int j;
        for (j = 0; j < 30; j++)                        /* 300 frames of 1200 bytes a second */
            CHECK(wifi_send(w, big, sizeof(big)) == 1);
        if (i == 25)
            fast->lose_seq = (fast->next_seq + 3) & 0xfff;
        tick(1);
    }
    wifi_get_stats(w, &st);
    printf("  802.11n: %lu aggregates with %lu frames\n", card.tx_aggregates, card.tx_aggr_frames);
    CHECK(fast->addba_reqs == 1 && card.tx_aggregates > 10 && card.tx_aggr_frames > 4 * card.tx_aggregates);
    /* all of them, once. Out of order: the one after the missed one, the
     * missed one when it came again, and the one after that */
    CHECK(fast->datas == 1 + 900 && fast->lose_seq == -1 && fast->out_of_order == 3);
    /* more at once than the driver has buffers for: it says "no room now"
     * (Windows then keeps the frame), and what it took arrives */
    for (i = 0, full = 0; i < 100; i++)
        if (!wifi_send(w, big, sizeof(big)))
            full++;
    tick(3);
    CHECK(full > 20 && full < 80 && fast->datas == 1 + 900 + 100 - full);
    CHECK(st.rate_kbps >= 6500 && st.rate_kbps % 500 == 0 && connected());     /* an 802.11n rate; "sample" is still trying which */
    /* the other way: the access point asks, we agree, and frames of its
     * aggregates that arrive out of order go up in order */
    ap_addba(fast, 0, 9, 0, 100);
    pump();
    CHECK(fast->addba_resps == 1);
    i = (int)up_count;
    ap_qos_data(fast, 101, "B second", SIM_RX_AGGR | SIM_RX_MORE_AGGR);
    ap_qos_data(fast, 102, "C third", SIM_RX_AGGR);
    pump();
    CHECK((int)up_count == i);                          /* kept: 100 is missing */
    ap_qos_data(fast, 100, "A first", SIM_RX_AGGR);
    pump();
    CHECK((int)up_count == i + 3 && !memcmp(up_order + (i % 63), "ABC", 3));
    ap_qos_data(fast, 101, "B again", SIM_RX_AGGR);     /* a frame it sends twice goes up once */
    pump();
    CHECK((int)up_count == i + 3);
    /* a frame after one that never comes waits until the access point says
     * it gave that one up (a block ack request that names where it goes on) */
    ap_qos_data(fast, 104, "E fifth", SIM_RX_AGGR);
    pump();
    CHECK((int)up_count == i + 3);
    {
        uint8_t f[20] = { 0x84, 0x00, 0, 0 };
        memcpy(f + 4, mac, 6);
        memcpy(f + 10, fast->bssid, 6);
        f[16] = 0x04; f[17] = 0x00;                     /* compressed bitmap, traffic class 0 */
        f[18] = (uint8_t)(104 << 4); f[19] = (uint8_t)(104 >> 4);
        sim_rx(&card, f, 20, 40, -1);
    }
    pump();
    CHECK((int)up_count == i + 4 && !memcmp(up_frame + 14, "E fifth", 7));

    /* ---- WPA2 with TKIP for the frames to everyone (a network that also has
     * old WPA stations): our frames CCMP, the group key a TKIP key */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0);
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 7) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 6) == 0);
    CHECK(set_ssid("mixed") == 0);
    tick(40);
    CHECK(connected() && mixed->assocs == 1 && sim_mhz(&card) == 2422);
    /* the element names the access point's group cipher, and CCMP for us */
    CHECK(memmem(mixed->assoc_ies, mixed->assoc_ie_len, "\x30\x14\x01\x00\x00\x0f\xac\x02\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x02\x00\x00", 22) != NULL);
    memset(b, 0, sizeof(b));
    b[0] = 48; b[7] = 0xc0; b[8] = 16;
    memcpy(b + 12, mixed->bssid, 6);
    memcpy(b + 32, tk, 16);
    CHECK(wifi_set(w, OID_802_11_ADD_KEY, b, 48, &v, &n) == 0);
    memset(b, 0, sizeof(b));
    b[0] = 64; b[4] = 2; b[7] = 0x20; b[8] = 32;        /* group key 2, TKIP: 32 bytes, with its number */
    memcpy(b + 12, bcast, 6);
    b[24] = 0x10;
    memcpy(b + 32, tkip_key, 32);
    CHECK(wifi_set(w, OID_802_11_ADD_KEY, b, 64, &v, &n) == 0);
    pk = key_slot(mixed->bssid, 0, 6);
    gk = key_slot(mixed->bssid, 1, 4);
    CHECK(pk >= 4 && gk == 2);
    /* the chip has the key, and beside it (entry + 64) the key of the
     * Michael check for what we receive: bytes 24 to 31 of what Windows gave */
    CHECK(sim_read(&card, 0x8800 + (unsigned)gk * 32 + 0) == 0x24232221u);
    CHECK(sim_read(&card, 0x8800 + (unsigned)(gk + 64) * 32 + 0) == 0xa4a3a2a1u &&
          sim_read(&card, 0x8800 + (unsigned)(gk + 64) * 32 + 8) == 0xa8a7a6a5u);
    CHECK(send_eth(host, 0x0800, "ccmp out") == 1);
    CHECK((mixed->last[1] & 0x40) && ((mixed->last_desc[8] >> 26) & 3) == 2 && (int)((mixed->last_desc[3] >> 13) & 0x7f) == pk);
    i = (int)up_count;
    ap_data(mixed, bcast, 0x0806, (const uint8_t *)"tkip to all", 11, gk, 0x11);
    pump();
    CHECK((int)up_count == i + 1 && up_len == 14 + 11 && !memcmp(up_frame + 14, "tkip to all", 11));
    ap_data(mixed, bcast, 0x0806, (const uint8_t *)"tkip to all", 11, gk, 0x11);      /* the same number again */
    pump();
    CHECK((int)up_count == i + 1);
    mixed->rx_flags = SIM_RX_MIC_ERROR;                 /* the chip says the Michael check failed */
    ap_data(mixed, bcast, 0x0806, (const uint8_t *)"forged", 6, gk, 0x12);
    pump();
    mixed->rx_flags = 0;
    CHECK((int)up_count == i + 1);
    ap_data(mixed, mac, 0x0800, (const uint8_t *)"ccmp to us", 10, pk, 1);
    pump();
    CHECK((int)up_count == i + 2 && !memcmp(up_frame + 14, "ccmp to us", 10));

    /* ---- WPA (the first one): TKIP for everything */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0);
    CHECK(set32(OID_802_11_AUTHENTICATION_MODE, 4) == 0);
    CHECK(set32(OID_802_11_ENCRYPTION_STATUS, 4) == 0);
    CHECK(set_ssid("wpa1") == 0);
    tick(40);
    CHECK(connected() && wpa1->assocs == 1 && sim_mhz(&card) == 2427);
    CHECK(memmem(wpa1->assoc_ies, wpa1->assoc_ie_len, "\xdd\x16\x00\x50\xf2\x01\x01\x00\x00\x50\xf2\x02\x01\x00\x00\x50\xf2\x02\x01\x00\x00\x50\xf2\x02", 24) != NULL);
    CHECK(query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 5);   /* TKIP, no key yet */
    i = wpa1->datas;
    CHECK(send_eth(host, 0x0800, "too early") == 1 && wpa1->datas == i);
    CHECK(send_eth(wpa1->bssid, 0x888e, "handshake 2") == 1 && wpa1->datas == i + 1 && !(wpa1->last[1] & 0x40));
    memset(b, 0, sizeof(b));
    b[0] = 64; b[7] = 0xc0; b[8] = 32;                  /* pairwise, 32 bytes: TKIP */
    memcpy(b + 12, wpa1->bssid, 6);
    memcpy(b + 32, tkip_key, 32);
    CHECK(wifi_set(w, OID_802_11_ADD_KEY, b, 64, &v, &n) == 0);
    memset(b, 0, sizeof(b));
    b[0] = 64; b[4] = 1; b[7] = 0x20; b[8] = 32;
    memcpy(b + 12, bcast, 6);
    memcpy(b + 32, tkip_key, 32);
    CHECK(wifi_set(w, OID_802_11_ADD_KEY, b, 64, &v, &n) == 0);
    CHECK(query(OID_802_11_ENCRYPTION_STATUS, &v, 4, &n) == 0 && v == 4);
    pk = key_slot(wpa1->bssid, 0, 4);
    gk = key_slot(wpa1->bssid, 1, 4);
    CHECK(pk >= 4 && gk == 1);
    CHECK(sim_read(&card, 0x8800 + (unsigned)pk * 32 + 0) == 0x24232221u && sim_read(&card, 0x8800 + (unsigned)pk * 32 + 16) == 0x302f2e2du);
    /* our key's Michael keys: to receive in words 0 and 2, to send in 3, 1 and 4 */
    CHECK(sim_read(&card, 0x8800 + (unsigned)(pk + 64) * 32 + 0) == 0xa4a3a2a1u &&
          sim_read(&card, 0x8800 + (unsigned)(pk + 64) * 32 + 8) == 0xa8a7a6a5u);
    CHECK((sim_read(&card, 0x8800 + (unsigned)(pk + 64) * 32 + 12) & 0xffff) == 0xb2b1 &&
          (sim_read(&card, 0x8800 + (unsigned)(pk + 64) * 32 + 4) & 0xffff) == 0xb4b3 &&
          sim_read(&card, 0x8800 + (unsigned)(pk + 64) * 32 + 16) == 0xb8b7b6b5u);
    /* out: the TKIP header (packet number 1, extended), the key and the cipher in the descriptor,
     * room for the Michael check and the ICV */
    CHECK(send_eth(host, 0x0800, "tkip out") == 1);
    CHECK(wpa1->last_len == 24 + 8 + 8 + 8 && (wpa1->last[1] & 0x40));
    CHECK(wpa1->last[26] == 1 && wpa1->last[27] == 0x20 && !memcmp(wpa1->last + 32, "\xaa\xaa\x03\x00\x00\x00\x08\x00tkip out", 16));
    CHECK((int)((wpa1->last_desc[3] >> 13) & 0x7f) == pk && ((wpa1->last_desc[8] >> 26) & 3) == 3);
    CHECK((wpa1->last_desc[2] & 0xfff) == wpa1->last_len + 8 + 4 + 4);
    i = (int)up_count;
    ap_data(wpa1, mac, 0x0800, (const uint8_t *)"tkip in", 7, pk, 1);
    ap_data(wpa1, bcast, 0x0806, (const uint8_t *)"tkip all", 8, gk, 1);
    pump();
    CHECK((int)up_count == i + 2 && up_len == 14 + 8 && !memcmp(up_frame + 14, "tkip all", 8));
    ap_data(wpa1, mac, 0x0800, (const uint8_t *)"tkip in", 7, pk, 1);
    pump();
    CHECK((int)up_count == i + 2);

    /* ---- the multicast addresses Windows listens to end in the chip's filter (two 32-bit registers) */
    CHECK(sim_read(&card, 0x8040) == 0 && sim_read(&card, 0x8044) == 0);
    CHECK(wifi_set(w, OID_802_3_MULTICAST_LIST, "\x01\x00\x5e\x00\x00\xfb\x01\x00\x5e\x7f\xff\xfa", 12, &v, &n) == 0);
    v = sim_read(&card, 0x8040); n = sim_read(&card, 0x8044);
    CHECK((v | n) != 0 && __builtin_popcount(v) + __builtin_popcount(n) == 2);
    CHECK(query(OID_802_3_MULTICAST_LIST, b, sizeof(b), &n) == 0 && n == 12);
    CHECK(wifi_set(w, OID_802_3_MULTICAST_LIST, b, 0, &v, &n) == 0);
    CHECK(sim_read(&card, 0x8040) == 0 && sim_read(&card, 0x8044) == 0);

    /* ---- stop: the access point is told, the card sleeps */
    wifi_destroy(w);
    allocs_first = live_allocs;
    CHECK(wpa1->disassocs == 1 && !card.awake && !sim_irq(&card));
    printf("  memory for the card: %u KB, the biggest piece %u bytes\n", dma_bytes >> 10, dma_most);
    CHECK(dma_bytes <= 700 * 1024 && dma_most <= 64 * 1024);

    /* ---- without an interrupt line: the card never asks, and is polled.
     * The driver is started a second time without having been loaded anew,
     * as Windows does when the adapter is disabled and enabled. The memory
     * it had for the card is gone (Windows took it back at the halt): the
     * old is freed and filled with rubbish first, and what the driver uses
     * now must all be newly asked for */
    {
        uint8_t *old_mem = card.mem;

        memset(old_mem, 0xa5, card.mem_size);
        free(old_mem);
        sim_init(&card, mac);
        sim_memory(&card, 1 << 20);
        dma_bytes = 0;
    }
    card.on_tx = on_tx;
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x168c; k.pci_device = 0x002b;
    memset(cafe, 0, sizeof(*cafe));
    memcpy(cafe->bssid, "\x02\xaa\x00\x00\x00\x01", 6); cafe->ssid = "cafe"; cafe->mhz = 2437; cafe->on = 1;
    n_aps = 1;
    link_state = 0;
    w = wifi_create(&card, &card, &k);
    CHECK(w != NULL && wifi_start(w, 0) == 1);
    CHECK(dma_bytes >= 64 * 1024);      /* asked for again, not kept from the first time */
    CHECK(set32(OID_802_11_INFRASTRUCTURE_MODE, 1) == 0 && set_ssid("cafe") == 0);
    for (i = 0; i < 60; i++) {
        ap_beacon(cafe, NULL);
        CHECK(!sim_irq(&card));
        for (unsigned t = 0; t < 100; t += wifi_tick_ms)
            wifi_tick(w);
    }
    CHECK(connected() && link_state == 1);
    i = (int)up_count;
    ap_data(cafe, mac, 0x0800, (const uint8_t *)"polled", 6, -1, 0);
    for (unsigned t = 0; t < 100; t += wifi_tick_ms)
        wifi_tick(w);
    CHECK((int)up_count == i + 1 && !memcmp(up_frame + 14, "polled", 6));
    /* the computer goes down: the card is silenced, nothing else */
    wifi_quiet(w);
    CHECK(!card.rx_on && !sim_irq(&card));
    wifi_destroy(w);

    standby_tests(live_allocs - allocs_first);

    if (failures)
        printf("%d FAILED\n", failures);
    else
        printf("ALL TESTS PASSED (0 failures)\n");
    return failures != 0;
}
