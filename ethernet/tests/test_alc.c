/* test_alc.c - the Ethernet driver through drv/eth.h, as the Windows 98
 * miniport uses it, against the simulated AR8132 (simalc.c): FreeBSD's alc
 * and PHY drivers, unchanged, on the stand-in for FreeBSD's kernel. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include "port.h"
#include "bsd_hooks.h"
#include "eth.h"
#include "simalc.h"
#include <dev/alc/if_alcreg.h>
#include <dev/mii/mii.h>

#define OID_GEN_SUPPORTED_LIST          0x00010101
#define OID_GEN_LINK_SPEED              0x00010107
#define OID_GEN_CURRENT_PACKET_FILTER   0x0001010E
#define OID_GEN_MEDIA_CONNECT_STATUS    0x00010114
#define OID_GEN_XMIT_OK                 0x00020101
#define OID_GEN_RCV_OK                  0x00020102
#define OID_802_3_PERMANENT_ADDRESS     0x01010101
#define OID_802_3_CURRENT_ADDRESS       0x01010102
#define OID_802_3_MULTICAST_LIST        0x01010103
#define OID_802_3_MAXIMUM_LIST_SIZE     0x01010104
#define OID_802_11_SSID                 0x0D010102
#define OID_PNP_CAPABILITIES            0xFD010100
#define OID_PNP_SET_POWER               0xFD010101
#define OID_PNP_QUERY_POWER             0xFD010102
#define OID_PNP_ENABLE_WAKE_UP          0xFD010106
#define D0                              1
#define D3                              4
#define ST_SUCCESS                      0x00000000u
#define ST_BUFFER_TOO_SHORT             0xC0010016u

static struct simalc card;
static const uint8_t MAC[6] = { 0x00, 0x24, 0xBE, 0x12, 0x34, 0x56 };
static const uint8_t PEER[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const uint8_t BCAST[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static int failures, checks;
#define CHECK(cond, ...) do { \
    checks++; \
    if (!(cond)) { failures++; printf("  FAILED (line %d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

/* ---- what the driver asks of where it runs (port/port.h) */
static long live_allocs;                /* port_alloc()s not freed yet */
static unsigned long dma_bytes, dma_pieces, dma_most;
static uint8_t up_frame[2048];
static unsigned up_len;
static unsigned long up_count, up_bad;
static int link_now = -1;
static unsigned long link_calls;
static char last_log[512];

void *port_alloc(size_t size)
{
    live_allocs++;
    return malloc(size);
}
void port_free(void *p)
{
    if (p != NULL)
        live_allocs--;
    free(p);
}
void port_delay(unsigned usec) { card.delay_us += usec; }
void port_log(const char *fmt, va_list ap)
{
    vsnprintf(last_log, sizeof(last_log), fmt, ap);
    if (getenv("V"))
        fputs(last_log, stdout);
}
void port_panic(const char *why) { printf("PANIC: %s\n", why); exit(2); }
uint32_t port_reg_read(void *regs, unsigned reg) { return simalc_read(regs, reg); }
void port_reg_write(void *regs, unsigned reg, uint32_t val) { simalc_write(regs, reg, val); }
uint16_t port_reg_read16(void *regs, unsigned reg) { return simalc_read16(regs, reg); }
void port_reg_write16(void *regs, unsigned reg, uint16_t val) { simalc_write16(regs, reg, val); }
int port_pci_read(void *os, unsigned off, void *buf, unsigned len) { return simalc_pci_read(os, off, buf, len); }
int port_pci_write(void *os, unsigned off, const void *buf, unsigned len) { return simalc_pci_write(os, off, buf, len); }
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys)
{
    dma_bytes += size;
    dma_pieces++;
    if (size > dma_most)
        dma_most = size;
    return simalc_dma_alloc(os, size, phys);
}
void port_rx(void *os, const uint8_t *frame, unsigned len)
{
    if (len > sizeof(up_frame)) {
        up_bad++;
        return;
    }
    memcpy(up_frame, frame, len);
    up_len = len;
    up_count++;
}
void port_link(void *os, int up)
{
    link_now = up;
    link_calls++;
}

/* ---- the wire */
static uint8_t wire_frame[2048];
static unsigned wire_len;
static unsigned long wire_count, wire_wrong;
static unsigned wire_next_seq;          /* frames carry a number: they must come in order */

static void on_wire(struct simalc *c, const uint8_t *frame, unsigned len)
{
    if (len <= sizeof(wire_frame)) {
        memcpy(wire_frame, frame, len);
        wire_len = len;
    }
    if (len >= 18 && frame[12] == 0x88 && frame[13] == 0xB5) {    /* our numbered test frames */
        unsigned seq = frame[14] << 24 | frame[15] << 16 | frame[16] << 8 | frame[17];

        if (seq != wire_next_seq)
            wire_wrong++;
        wire_next_seq = seq + 1;
    }
    wire_count++;
}

/* an Ethernet frame: addresses, a type, a number, then a pattern */
static unsigned make_frame(uint8_t *f, const uint8_t *dst, const uint8_t *src, unsigned type, unsigned seq, unsigned len)
{
    unsigned i;

    memcpy(f, dst, 6);
    memcpy(f + 6, src, 6);
    f[12] = (uint8_t)(type >> 8);
    f[13] = (uint8_t)type;
    for (i = 14; i < len; i++)
        f[i] = (uint8_t)(seq * 7 + i);
    if (len >= 18) {
        f[14] = (uint8_t)(seq >> 24); f[15] = (uint8_t)(seq >> 16); f[16] = (uint8_t)(seq >> 8); f[17] = (uint8_t)seq;
    }
    return len;
}

/* ---- the miniport's part: the interrupt in two halves, the timer */
static int use_irq;
static unsigned long irqs, stray;

static void service(struct eth *e)
{
    int guard = 0;

    while (use_irq && simalc_irq(&card) && guard++ < 1000) {
        if (eth_isr(e)) {
            irqs++;
            /* the handler has made the card take its request back */
            if (simalc_irq(&card))
                stray++;
            eth_dpc(e);
        } else {
            stray++;
            break;
        }
    }
}

/* ms milliseconds pass */
static void run(struct eth *e, unsigned ms)
{
    unsigned t;

    for (t = 0; t < ms; t += eth_tick_ms) {
        simalc_advance(&card, eth_tick_ms);
        service(e);
        eth_tick(e);
        service(e);
    }
}

static int wait_link(struct eth *e, int want, unsigned max_ms)
{
    unsigned t;

    for (t = 0; t < max_ms && link_now != want; t += 100)
        run(e, 100);
    return link_now == want;
}

static uint32_t query32(struct eth *e, uint32_t oid)
{
    uint32_t v = 0xdeadbeef, written = 0, needed = 0;

    if (eth_query(e, oid, &v, sizeof(v), &written, &needed) != ST_SUCCESS || written != 4)
        return 0xdeadbeef;
    return v;
}

static uint32_t set_filter(struct eth *e, uint32_t filter)
{
    uint32_t rd = 0, needed = 0;

    return eth_set(e, OID_GEN_CURRENT_PACKET_FILTER, &filter, 4, &rd, &needed);
}

static void new_card(void)
{
    free(card.mem);
    simalc_init(&card, MAC);
    simalc_memory(&card, 4 << 20);
    card.on_tx = on_wire;
    link_now = -1;
    link_calls = 0;
}

/* sends one numbered frame, the way the miniport does: if the driver has
 * no room, the interrupt work and time are let through and it is tried again */
static int send_seq(struct eth *e, unsigned seq, unsigned len)
{
    uint8_t f[1514];
    int tries;

    make_frame(f, PEER, MAC, 0x88B5, seq, len);
    for (tries = 0; tries < 300; tries++) {
        if (eth_send(e, f, len)) {
            service(e);
            return 1;
        }
        run(e, 10);
    }
    return 0;
}

/* ---- standby */
static uint32_t set32(struct eth *e, uint32_t oid, uint32_t v)
{
    uint32_t rd = 0, needed = 0;

    return eth_set(e, oid, &v, 4, &rd, &needed);
}

/* every access to the card: its registers, its PHY, its PCI configuration */
static unsigned long touches(void)
{
    return card.reads + card.writes + card.mdio_ops + card.pci_reads + card.pci_writes;
}

/* n numbered frames out and n frames in; 1 if every one arrived as it was */
static int traffic(struct eth *e, const uint8_t *our, unsigned n)
{
    uint8_t f[1514];
    unsigned long tx0 = card.tx_seen, up0 = up_count;
    unsigned i, len = 0, ok = 1;

    wire_next_seq = 0;
    wire_wrong = 0;
    for (i = 0; i < n; i++) {
        make_frame(f, PEER, our, 0x88B5, i, 60 + i * 61);
        if (!eth_send(e, f, 60 + i * 61)) {
            run(e, 10);
            eth_send(e, f, 60 + i * 61);
        }
        service(e);
        len = make_frame(f, our, PEER, 0x0800, 500 + i, 64 + i * 59);
        simalc_rx(&card, f, len);
        run(e, 10);
        ok &= up_len == len && memcmp(up_frame, f, len) == 0;
    }
    run(e, 20);
    return ok && card.tx_seen - tx0 == n && wire_wrong == 0 && up_count - up0 == n;
}

/* the driver asleep for ms milliseconds, on a line that another device
 * keeps asking on: the interrupt handler, the timer, a frame from Windows,
 * the work after an interrupt, requests. Returns how often the card or its
 * configuration was touched */
static unsigned long asleep_for(struct eth *e, unsigned ms, int *claimed)
{
    unsigned long before = touches(), wire0 = card.tx_seen;
    uint8_t f[200], buf[64];
    uint32_t written, needed;
    unsigned t;

    *claimed = 0;
    for (t = 0; t < ms; t += eth_tick_ms) {
        simalc_advance(&card, eth_tick_ms);
        *claimed += eth_isr(e);
        eth_tick(e);
        if (t % 500 == 0) {
            make_frame(f, PEER, MAC, 0x0800, t, 200);
            CHECK(eth_send(e, f, 200) == 1, "asleep: a frame was not taken");
            eth_dpc(e);
            CHECK(set_filter(e, 0x0B) == ST_SUCCESS, "asleep: the packet filter was refused");
            CHECK(query32(e, OID_GEN_MEDIA_CONNECT_STATUS) == 1, "asleep: OID_GEN_MEDIA_CONNECT_STATUS says connected");
            CHECK(query32(e, OID_GEN_LINK_SPEED) == 100000, "asleep: OID_GEN_LINK_SPEED");
            (void)query32(e, OID_GEN_XMIT_OK);
            (void)query32(e, OID_GEN_RCV_OK);
            CHECK(eth_query(e, OID_802_3_CURRENT_ADDRESS, buf, 6, &written, &needed) == ST_SUCCESS,
                "asleep: OID_802_3_CURRENT_ADDRESS");
            CHECK(eth_link(e, NULL, NULL) == 0, "asleep: eth_link() says up");
        }
    }
    CHECK(card.tx_seen == wire0, "asleep: %lu frames went out", card.tx_seen - wire0);
    return touches() - before;
}

int main(void)
{
    struct look k;
    struct eth *e;
    struct eth_stats st;
    struct eth_power pw;
    int claimed;
    uint8_t f[4096], buf[512];
    uint32_t written, needed, v;
    unsigned mbps, i, n, bufs_total, bufs_free;
    int fdx;
    unsigned long base_dma, before, first_pieces, one_pieces = 0, one_bytes = 0;

    /* ---------------------------------------------------------------- */
    printf("a card the driver does not know\n");
    new_card();
    card.pci[2] = 0x99; card.pci[3] = 0x99;
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x1969; k.pci_device = 0x9999;
    e = eth_create(&card, &card, &k);
    CHECK(e == NULL, "eth_create() took PCI 1969:9999");
    CHECK(k.failed == LOOK_IDENT && k.stage == LOOK_NONE, "stage %d, failed %d", k.stage, k.failed);
    CHECK(live_allocs == 0, "%ld allocations left", live_allocs);
    CHECK(card.writes == 0, "the card was written to (%lu times)", card.writes);

    /* ---------------------------------------------------------------- */
    printf("a card whose PHY does not answer\n");
    new_card();
    card.phy_present = 0;
    memset(&k, 0, sizeof(k));
    e = eth_create(&card, &card, &k);
    CHECK(e == NULL, "eth_create() worked without a PHY");
    CHECK(k.failed == LOOK_ATTACH && k.stage == LOOK_IDENT && k.error != 0,
        "stage %d, failed %d, error %d", k.stage, k.failed, k.error);
    CHECK(strcmp(k.chip, "Atheros AR8132 PCIe Fast Ethernet") == 0, "chip \"%s\"", k.chip);
    CHECK(live_allocs == 0, "%ld allocations left after a failed attach", live_allocs);
    CHECK(card.bad_dma == 0, "the card was sent outside its memory");
    bsd_mbuf_stats(&bufs_total, &bufs_free);
    CHECK(bufs_total == 0, "the layer has %u packet buffers after a failed attach", bufs_total);

    /* ---------------------------------------------------------------- */
    printf("attach: the chip, the PHY, the address\n");
    new_card();
    card.pci[4] = 0x02;                 /* the BIOS left "bus master" off */
    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x1969; k.pci_device = 0x1062; k.pci_rev = 0xC0;
    before = dma_pieces;
    base_dma = dma_bytes;
    e = eth_create(&card, &card, &k);
    CHECK(e != NULL, "eth_create() failed at stage %d, error %d: %s", k.failed, k.error, last_log);
    if (e == NULL)
        return 1;
    CHECK(k.stage == LOOK_ATTACH && k.failed == 0, "stage %d, failed %d", k.stage, k.failed);
    CHECK(strcmp(k.chip, "Atheros AR8132 PCIe Fast Ethernet") == 0, "chip \"%s\"", k.chip);
    CHECK(memcmp(k.mac, MAC, 6) == 0 && memcmp(eth_mac(e), MAC, 6) == 0, "the address is not the card's");
    CHECK(strcmp(k.phy, "atphy0") == 0, "PHY driver \"%s\"", k.phy);
    CHECK(strcmp(k.supports, "10 and 100 Mbit/s, half and full duplex, autonegotiation") == 0, "supports \"%s\"", k.supports);
    CHECK(k.phy_oui == 0x00c82e && k.phy_model == 1 && k.phy_rev == 2, "PHY OUI %06x model %x rev %u",
        (unsigned)k.phy_oui, k.phy_model, k.phy_rev);
    CHECK(k.chip_rev == 0x00C0, "chip revision %04x", (unsigned)k.chip_rev);
    CHECK(card.resets >= 1, "the chip was not reset");
    CHECK(card.pci[4] & 0x04, "\"bus master\" was not turned on");
    CHECK(!simalc_irq(&card), "the card asks for an interrupt before it was started");
    /* all memory for the card is taken now, while the adapter starts */
    first_pieces = dma_pieces;
    one_pieces = dma_pieces - before;
    one_bytes = dma_bytes - base_dma;
    CHECK(card.phy[MII_100T2CR] == 0, "the PHY still offers 1000 Mbit/s (%04x)", card.phy[MII_100T2CR]);
    CHECK(card.phy_restarts >= 1, "the PHY was not told to negotiate");
    written = needed = 0;
    CHECK(eth_query(e, OID_802_3_PERMANENT_ADDRESS, buf, 6, &written, &needed) == ST_SUCCESS && written == 6 &&
        memcmp(buf, MAC, 6) == 0, "OID_802_3_PERMANENT_ADDRESS");
    CHECK(eth_query(e, OID_802_3_CURRENT_ADDRESS, buf, 4, &written, &needed) == ST_BUFFER_TOO_SHORT && needed == 6,
        "a short buffer is not refused");
    CHECK(eth_query(e, OID_GEN_SUPPORTED_LIST, buf, sizeof(buf), &written, &needed) == ST_SUCCESS && written == 37 * 4,
        "OID_GEN_SUPPORTED_LIST: %u bytes", (unsigned)written);
    CHECK(eth_query(e, OID_802_11_SSID, buf, sizeof(buf), &written, &needed) != ST_SUCCESS, "an 802.11 request was answered");
    CHECK(query32(e, OID_802_3_MAXIMUM_LIST_SIZE) == 32, "OID_802_3_MAXIMUM_LIST_SIZE");
    CHECK(query32(e, OID_GEN_MEDIA_CONNECT_STATUS) == 1, "connected before the start");
    CHECK(eth_send(e, f, make_frame(f, PEER, MAC, 0x88B5, 0, 100)) == 1 && card.tx_seen == 0,
        "a frame was not dropped before the start");

    /* ---------------------------------------------------------------- */
    printf("start: the link comes up at 100 Mbit/s, full duplex\n");
    use_irq = 1;
    CHECK(eth_start(e, use_irq) == 1, "eth_start() failed: %s", last_log);
    CHECK(k.stage == LOOK_START && k.failed == 0, "stage %d, failed %d", k.stage, k.failed);
    CHECK(set_filter(e, 0x0B) == ST_SUCCESS, "the packet filter was refused");     /* directed, multicast, broadcast */
    CHECK(link_now != 1, "a link before the PHY has negotiated");
    CHECK(card.phy[MII_100T2CR] == 0 && (card.phy[MII_ANAR] & (ANAR_TX_FD | ANAR_TX | ANAR_10_FD | ANAR_10)) ==
        (ANAR_TX_FD | ANAR_TX | ANAR_10_FD | ANAR_10), "the PHY does not offer 10 and 100 Mbit/s, both ways, and nothing else (%04x, %04x)",
        card.phy[MII_ANAR], card.phy[MII_100T2CR]);
    CHECK(!(simalc_read(&card, ALC_MAC_CFG) & (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB)), "the MAC runs without a link");
    CHECK(wait_link(e, 1, 5000), "no link after 5 seconds");
    CHECK(link_calls >= 1 && link_now == 1, "port_link(1) was not called");
    CHECK(eth_link(e, &mbps, &fdx) == 1 && mbps == 100 && fdx == 1, "link: %u Mbit/s, full duplex %d", mbps, fdx);
    CHECK(query32(e, OID_GEN_LINK_SPEED) == 1000000, "OID_GEN_LINK_SPEED %u", (unsigned)query32(e, OID_GEN_LINK_SPEED));
    CHECK(query32(e, OID_GEN_MEDIA_CONNECT_STATUS) == 0, "OID_GEN_MEDIA_CONNECT_STATUS says disconnected");
    v = simalc_read(&card, ALC_MAC_CFG);
    CHECK((v & (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB)) == (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB), "the MAC was not started (%08x)", (unsigned)v);
    CHECK((v & MAC_CFG_FULL_DUPLEX) && (v & MAC_CFG_SPEED_MASK) == MAC_CFG_SPEED_10_100, "the MAC's speed and duplex (%08x)", (unsigned)v);
    CHECK(!(v & MAC_CFG_VLAN_TAG_STRIP), "the MAC takes VLAN tags off");
    CHECK(card.imr == ALC_INTRS, "interrupt mask %08x", (unsigned)card.imr);
    CHECK(card.rx_cnt == 256 && card.rr_cnt == 256 && card.tx_cnt == 256 && card.rx_bufsize == 1536,
        "rings %u/%u/%u, buffers of %u", (unsigned)card.rx_cnt, (unsigned)card.rr_cnt, (unsigned)card.tx_cnt, (unsigned)card.rx_bufsize);
    eth_get_stats(e, &st);
    CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use, not the 256 of the receive ring",
        (unsigned)(st.bufs - st.bufs_free));
    CHECK(!eth_isr(e), "eth_isr() claims an interrupt the card did not ask for");

    /* ---------------------------------------------------------------- */
    printf("send: frames go out as they were given\n");
    make_frame(f, PEER, MAC, 0x0800, 1, 200);
    CHECK(eth_send(e, f, 200) == 1, "eth_send() had no room");
    service(e);
    CHECK(card.tx_seen == 1 && wire_len == 200 && memcmp(wire_frame, f, 200) == 0, "the frame on the wire is not the frame sent");
    make_frame(f, BCAST, MAC, 0x0806, 2, 42);       /* as an ARP request: shorter than Ethernet's 60 */
    CHECK(eth_send(e, f, 42) == 1, "eth_send() had no room");
    service(e);
    CHECK(card.tx_seen == 2 && wire_len == 60 && memcmp(wire_frame, f, 42) == 0, "a short frame: %u bytes on the wire", wire_len);
    make_frame(f, PEER, MAC, 0x0800, 3, 1514);
    CHECK(eth_send(e, f, 1514) == 1, "eth_send() had no room");
    service(e);
    CHECK(card.tx_seen == 3 && wire_len == 1514 && memcmp(wire_frame, f, 1514) == 0, "a full-size frame");
    CHECK(eth_send(e, f, 1515) == 1 && card.tx_seen == 3, "a frame that is too long went out");
    /* many, around the transmit ring several times */
    wire_next_seq = 0;
    wire_wrong = 0;
    before = card.tx_seen;
    for (i = 0; i < 2000; i++)
        if (!send_seq(e, i, 60 + (i * 37) % 1455))
            break;
    CHECK(i == 2000, "sending stopped at frame %u", i);
    CHECK(card.tx_seen - before == 2000 && wire_wrong == 0, "%lu of 2000 frames on the wire, %lu out of order",
        card.tx_seen - before, wire_wrong);
    CHECK(card.tx_offload == 0, "%lu descriptors asked the chip for checksums, TSO or a VLAN tag", card.tx_offload);
    run(e, 1100);                       /* the driver takes sent frames back once a second at the latest */
    eth_get_stats(e, &st);
    CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use after sending", (unsigned)(st.bufs - st.bufs_free));
    CHECK(query32(e, OID_GEN_XMIT_OK) == 2003, "OID_GEN_XMIT_OK %u", (unsigned)query32(e, OID_GEN_XMIT_OK));
    CHECK(st.tx_taken == 2003 && st.tx_dropped == 2, "taken %u, dropped %u", (unsigned)st.tx_taken, (unsigned)st.tx_dropped);

    /* ---------------------------------------------------------------- */
    printf("receive: frames come up as they were on the wire\n");
    up_count = 0;
    n = make_frame(f, MAC, PEER, 0x0800, 10, 300);
    CHECK(simalc_rx(&card, f, n) == 1, "the card did not take a frame to its address");
    service(e);
    CHECK(up_count == 1 && up_len == 300 && memcmp(up_frame, f, 300) == 0, "the frame for Windows is not the frame received");
    n = make_frame(f, BCAST, PEER, 0x0806, 11, 60);
    simalc_rx(&card, f, n);
    service(e);
    CHECK(up_count == 2 && up_len == 60 && memcmp(up_frame, f, 60) == 0, "a broadcast frame");
    n = make_frame(f, MAC, PEER, 0x0800, 12, 1514);
    simalc_rx(&card, f, n);
    service(e);
    CHECK(up_count == 3 && up_len == 1514 && memcmp(up_frame, f, 1514) == 0, "a full-size frame");
    n = make_frame(f, PEER, MAC, 0x0800, 13, 100);  /* to somebody else */
    CHECK(simalc_rx(&card, f, n) == 0, "the card took a frame for another station");
    service(e);
    CHECK(up_count == 3, "a frame for another station came up");
    {
        static const uint8_t group[6] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };
        static const uint8_t other[6] = { 0x01, 0x00, 0x5E, 0x7F, 0x12, 0x34 };

        n = make_frame(f, group, PEER, 0x0800, 14, 100);
        CHECK(simalc_rx(&card, f, n) == 0, "a multicast frame nobody asked for was taken");
        CHECK(eth_set(e, OID_802_3_MULTICAST_LIST, group, 6, &written, &needed) == ST_SUCCESS, "the multicast list was refused");
        CHECK(simalc_rx(&card, f, n) == 1, "a multicast frame of the list was not taken");
        service(e);
        CHECK(up_count == 4 && memcmp(up_frame, f, 100) == 0, "the multicast frame did not come up");
        n = make_frame(f, other, PEER, 0x0800, 15, 100);
        CHECK(simalc_rx(&card, f, n) == 0, "a multicast frame of another group was taken");
        CHECK(set_filter(e, 0x0B | 0x04) == ST_SUCCESS && simalc_rx(&card, f, n) == 1, "\"all multicast\"");
        service(e);
        CHECK(up_count == 5, "\"all multicast\": the frame did not come up");
        n = make_frame(f, PEER, MAC, 0x0800, 16, 100);
        CHECK(set_filter(e, 0x0B | 0x20) == ST_SUCCESS && simalc_rx(&card, f, n) == 1, "promiscuous");
        service(e);
        CHECK(up_count == 6, "promiscuous: the frame did not come up");
        CHECK(set_filter(e, 0x0B) == ST_SUCCESS && simalc_rx(&card, f, n) == 0, "back from promiscuous");
        CHECK(set_filter(e, 0x40) != ST_SUCCESS, "a filter the driver does not know was taken");
        CHECK(query32(e, OID_GEN_CURRENT_PACKET_FILTER) == 0x0B, "the packet filter reads back wrong");
    }
    /* The line is shared. Between the handler and the work that follows it
     * the card does not ask, though its reasons go on collecting: an
     * interrupt then is somebody else's */
    n = make_frame(f, MAC, PEER, 0x0800, 20, 100);
    before = up_count;
    simalc_rx(&card, f, n);
    CHECK(simalc_irq(&card) && eth_isr(e) == 1 && !simalc_irq(&card), "the handler did not take the card's interrupt");
    simalc_rx(&card, f, n);
    CHECK(!simalc_irq(&card) && eth_isr(e) == 0, "the handler claims an interrupt while the card's are held off");
    eth_dpc(e);
    CHECK(up_count == before + 2 && !simalc_irq(&card), "after the work: %lu frames up", up_count - before);
    up_count = before;
    /* the same on a chip that does not show "held off" in its status
     * register: the handler must know by itself that it has taken one */
    card.hide_held_off = 1;
    simalc_rx(&card, f, n);
    CHECK(simalc_irq(&card) && eth_isr(e) == 1 && !simalc_irq(&card), "hidden bit: the handler did not take the card's interrupt");
    simalc_rx(&card, f, n);
    CHECK(eth_isr(e) == 0 && eth_isr(e) == 0, "hidden bit: the handler claims an interrupt while the card's are held off");
    eth_dpc(e);
    CHECK(up_count == before + 2 && !simalc_irq(&card), "hidden bit, after the work: %lu frames up", up_count - before);
    simalc_rx(&card, f, n);
    CHECK(simalc_irq(&card) && eth_isr(e) == 1, "hidden bit: the next interrupt was not taken");
    eth_dpc(e);
    CHECK(up_count == before + 3, "hidden bit: the next frame did not come up");
    card.hide_held_off = 0;
    up_count = before;
    /* a frame longer than Ethernet's: the chip puts it into several
     * buffers; Windows 98 was promised 1514 bytes, so it stops here */
    n = make_frame(f, MAC, PEER, 0x0800, 17, 3000);
    CHECK(simalc_rx(&card, f, n) == 1, "the card did not take a long frame");
    service(e);
    eth_get_stats(e, &st);
    CHECK(up_count == 6 && up_bad == 0 && st.rx_dropped == 1, "a 3000-byte frame came up (%lu), or was not counted (%u)",
        up_count, (unsigned)st.rx_dropped);
    CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use after a long frame", (unsigned)(st.bufs - st.bufs_free));
    /* bursts, around the ring: 40 frames at a time between two interrupts */
    up_count = 0;
    for (i = 0; i < 1000; i++) {
        n = make_frame(f, MAC, PEER, 0x0800, 100 + i, 60 + (i * 53) % 1455);
        if (!simalc_rx(&card, f, n))
            break;
        if (i % 40 == 39) {
            service(e);
            CHECK(up_len == n && memcmp(up_frame, f, n) == 0, "burst: frame %u is not the last one up", i);
        }
    }
    service(e);
    CHECK(i == 1000 && up_count == 1000, "bursts: %u given, %lu came up", i, up_count);
    /* more at once than the ring holds: what does not fit is lost at the
     * card, the rest comes up, and it goes on afterwards */
    up_count = 0;
    before = card.rx_lost;
    for (i = 0; i < 300; i++) {
        n = make_frame(f, MAC, PEER, 0x0800, 2000 + i, 200);
        simalc_rx(&card, f, n);
    }
    service(e);
    run(e, 50);
    CHECK(up_count == 255 && card.rx_lost - before == 45, "300 at once: %lu came up, %lu lost at the card",
        up_count, card.rx_lost - before);
    n = make_frame(f, MAC, PEER, 0x0800, 3000, 500);
    CHECK(simalc_rx(&card, f, n) == 1, "the receive ring did not come back");
    service(e);
    CHECK(up_count == 256 && up_len == 500 && memcmp(up_frame, f, 500) == 0, "after the overrun");
    run(e, 1100);
    eth_get_stats(e, &st);
    CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use after receiving", (unsigned)(st.bufs - st.bufs_free));
    CHECK(query32(e, OID_GEN_RCV_OK) == 6 + 2 + 3 + 1 + 1000 + 256, "OID_GEN_RCV_OK %u", (unsigned)query32(e, OID_GEN_RCV_OK));
    CHECK(stray == 0, "%lu interrupts were not handled as they should", stray);
    CHECK(irqs > 0, "no interrupt was ever taken");

    /* ---------------------------------------------------------------- */
    printf("the cable out and in again\n");
    simalc_cable(&card, 0);
    CHECK(wait_link(e, 0, 3000), "the lost link was not noticed");
    CHECK(query32(e, OID_GEN_MEDIA_CONNECT_STATUS) == 1, "OID_GEN_MEDIA_CONNECT_STATUS says connected");
    CHECK(eth_link(e, &mbps, &fdx) == 0 && mbps == 0, "eth_link() says up");
    CHECK(!(simalc_read(&card, ALC_MAC_CFG) & (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB)), "the MAC still runs");
    before = card.tx_seen;
    for (i = 0; i < 300; i++) {
        make_frame(f, PEER, MAC, 0x0800, i, 100);
        if (!eth_send(e, f, 100))
            break;
    }
    CHECK(i == 300 && card.tx_seen == before, "without a link: %u frames taken, %lu sent", i, card.tx_seen - before);
    run(e, 3000);
    eth_get_stats(e, &st);
    CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use without a link", (unsigned)(st.bufs - st.bufs_free));
    /* into a hub that does 10 Mbit/s half duplex only */
    card.partner = ANLPAR_10;
    simalc_cable(&card, 1);
    CHECK(wait_link(e, 1, 5000), "no link after the cable came back");
    CHECK(eth_link(e, &mbps, &fdx) == 1 && mbps == 10 && fdx == 0, "link: %u Mbit/s, full duplex %d", mbps, fdx);
    CHECK(query32(e, OID_GEN_LINK_SPEED) == 100000, "OID_GEN_LINK_SPEED %u", (unsigned)query32(e, OID_GEN_LINK_SPEED));
    CHECK(!(simalc_read(&card, ALC_MAC_CFG) & MAC_CFG_FULL_DUPLEX), "the MAC is full duplex on a half duplex link");
    CHECK(card.tx_seen == before, "frames from before came out when the link was back");
    wire_next_seq = 0;
    for (i = 0; i < 20; i++)
        send_seq(e, i, 100);
    n = make_frame(f, MAC, PEER, 0x0800, 1, 100);
    up_count = 0;
    simalc_rx(&card, f, n);
    service(e);
    CHECK(card.tx_seen - before == 20 && wire_wrong == 0 && up_count == 1, "traffic after the link came back");
    /* and back to the switch */
    simalc_cable(&card, 0);
    CHECK(wait_link(e, 0, 3000), "the lost link was not noticed the second time");
    card.partner = ANLPAR_TX_FD | ANLPAR_TX | ANLPAR_10_FD | ANLPAR_10;
    simalc_cable(&card, 1);
    CHECK(wait_link(e, 1, 5000) && eth_link(e, &mbps, &fdx) == 1 && mbps == 100 && fdx == 1, "back at 100 Mbit/s full duplex");
    eth_get_stats(e, &st);
    CHECK(st.link_ups == 3 && st.link_downs == 2, "link came %u times and went %u times", (unsigned)st.link_ups, (unsigned)st.link_downs);

    /* ---------------------------------------------------------------- */
    printf("a transmitter that hangs: no room, then the driver's watchdog\n");
    card.tx_stall = 1;
    before = card.resets;
    for (i = 0; i < 400; i++) {
        make_frame(f, PEER, MAC, 0x88B5, i, 100);
        if (!eth_send(e, f, 100))
            break;
    }
    CHECK(i > 0 && i < 400, "the driver took %u frames that cannot go out", i);
    eth_get_stats(e, &st);
    CHECK(st.bufs - st.bufs_free <= 256 + 1 + 160, "%u packet buffers in use", (unsigned)(st.bufs - st.bufs_free));
    run(e, 7000);
    CHECK(card.resets > before, "the watchdog did not reset the chip");
    card.tx_stall = 0;
    CHECK(wait_link(e, 1, 5000), "no link after the watchdog's reset");
    before = card.tx_seen;
    wire_next_seq = 1000;
    wire_wrong = 0;
    for (i = 0; i < 50; i++)
        send_seq(e, 1000 + i, 100);
    CHECK(card.tx_seen - before == 50 && wire_wrong == 0, "after the reset: %lu of 50 frames on the wire", card.tx_seen - before);
    run(e, 1100);
    eth_get_stats(e, &st);
    CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use after the reset", (unsigned)(st.bufs - st.bufs_free));

    /* ---------------------------------------------------------------- */
    printf("stop, start again, quiet, destroy\n");
    eth_stop(e);
    CHECK(link_now == 0, "the link was not taken back at the stop");
    CHECK(!simalc_irq(&card) && card.imr == 0, "the card may still ask for an interrupt (mask %08x)", (unsigned)card.imr);
    CHECK(!(simalc_read(&card, ALC_MAC_CFG) & (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB)), "the MAC still runs");
    eth_get_stats(e, &st);
    CHECK(st.bufs == st.bufs_free, "%u packet buffers in use after the stop", (unsigned)(st.bufs - st.bufs_free));
    n = make_frame(f, MAC, PEER, 0x0800, 1, 100);
    up_count = 0;
    CHECK(simalc_rx(&card, f, n) == 0 && eth_send(e, f, 100) == 1, "frames while stopped");
    run(e, 200);
    CHECK(up_count == 0 && !eth_isr(e), "something happened while stopped");
    CHECK(eth_start(e, use_irq) == 1 && wait_link(e, 1, 5000), "no link after the second start");
    before = card.tx_seen;
    wire_next_seq = 0;
    send_seq(e, 0, 100);
    simalc_rx(&card, f, n);
    service(e);
    CHECK(card.tx_seen - before == 1 && up_count == 1, "traffic after the second start");
    CHECK(query32(e, OID_GEN_CURRENT_PACKET_FILTER) == 0x0B, "the packet filter was lost");
    CHECK(dma_pieces == first_pieces, "memory for the card was asked for after the start (%lu pieces more)",
        dma_pieces - first_pieces);
    for (i = 0; i < 10; i++)
        simalc_rx(&card, f, n);         /* waiting in the ring when the system goes down */
    eth_quiet(e);
    CHECK(!simalc_irq(&card) && card.imr == 0, "quiet: the card may still ask for an interrupt");
    CHECK(!(simalc_read(&card, ALC_MAC_CFG) & (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB)), "quiet: the MAC still runs");
    CHECK(!eth_isr(e), "quiet: eth_isr() claims an interrupt");
    before = card.writes + card.reads;
    run(e, 3000);
    eth_dpc(e);
    eth_send(e, f, 100);
    set_filter(e, 0x2B);
    (void)query32(e, OID_GEN_LINK_SPEED);
    (void)query32(e, OID_GEN_XMIT_OK);
    CHECK(card.writes + card.reads == before, "quiet: the driver still touches the card (%lu accesses)",
        card.writes + card.reads - before);
    n = eth_destroy(e);
    CHECK(n == 0, "%u packet buffers were not given back", n);
    CHECK(card.phy_held, "the PHY was not powered down");
    bsd_mbuf_stats(&bufs_total, &bufs_free);
    CHECK(bufs_total == 0, "the layer still has %u packet buffers", bufs_total);
    CHECK(live_allocs == 0, "%ld allocations left after the driver is gone", live_allocs);
    base_dma = dma_bytes;
    CHECK(card.bad_dma == 0, "the card was sent outside its memory %lu times", card.bad_dma);

    /* ---------------------------------------------------------------- */
    printf("a card without an interrupt line, with an EEPROM\n");
    {
        static const uint8_t EEMAC[6] = { 0x00, 0x1F, 0x16, 0xAA, 0xBB, 0xCC };
        static const uint8_t ZERO[6] = { 0 };

        /* the system has taken the first card's memory back */
        new_card();
        memcpy(card.reg + ALC_PAR0 / 4, ZERO, 4);
        memcpy(card.reg + ALC_PAR1 / 4, ZERO, 4);
        card.eeprom = 1;
        memcpy(card.eeprom_mac, EEMAC, 6);
        link_now = -1;
        memset(&k, 0, sizeof(k));
        e = eth_create(&card, &card, &k);
        CHECK(e != NULL, "the second eth_create() failed at stage %d, error %d", k.failed, k.error);
        if (e == NULL)
            return 1;
        CHECK(memcmp(eth_mac(e), EEMAC, 6) == 0, "the address is not the EEPROM's");
        use_irq = 0;
        irqs = 0;
        CHECK(eth_start(e, 0) == 1, "eth_start() failed");
        set_filter(e, 0x0B);
        CHECK(wait_link(e, 1, 5000), "no link");
        up_count = 0;
        before = card.tx_seen;
        wire_next_seq = 0;
        wire_wrong = 0;
        for (i = 0; i < 500; i++) {
            n = make_frame(f, EEMAC, PEER, 0x0800, i, 60 + (i * 31) % 1400);
            simalc_rx(&card, f, n);
            CHECK(!simalc_irq(&card), "a polled card asks for an interrupt");
            if (i % 20 == 19)
                run(e, 10);
            make_frame(f, PEER, EEMAC, 0x88B5, i, 100);
            if (!eth_send(e, f, 100)) {
                run(e, 10);
                eth_send(e, f, 100);
            }
        }
        run(e, 50);
        CHECK(up_count == 500, "polled: %lu of 500 frames came up", up_count);
        CHECK(card.tx_seen - before == 500 && wire_wrong == 0, "polled: %lu of 500 frames went out", card.tx_seen - before);
        CHECK(card.imr == 0 && !eth_isr(e), "polled: the interrupt mask is %08x", (unsigned)card.imr);
        n = eth_destroy(e);             /* without a stop first */
        CHECK(n == 0, "%u packet buffers were not given back by the second card", n);
    }
    CHECK(live_allocs == 0, "%ld allocations left after the second card", live_allocs);
    CHECK(dma_bytes - base_dma == one_bytes, "memory for the card: %lu bytes for the first card, %lu for the second",
        one_bytes, dma_bytes - base_dma);
    CHECK(card.bad_dma == 0, "the card was sent outside its memory %lu times", card.bad_dma);

    /* all of the above, seconds of it with resets by the watchdog, a cable
     * out and in, stops and starts and a polled card: the look for a card
     * that lost power never took it for one */
    eth_power_counts(&pw);
    CHECK(pw.sleeps == 0 && pw.wakes == 0 && pw.recoveries == 0, "before any standby: %u sleeps, %u wakes, %u recoveries",
        (unsigned)pw.sleeps, (unsigned)pw.wakes, (unsigned)pw.recoveries);

    /* ---------------------------------------------------------------- */
    printf("standby: the power requests\n");
    {
        static const uint8_t group[6] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };
        uint8_t saved_pci[64];
        unsigned long us;

        new_card();
        memset(&k, 0, sizeof(k));
        e = eth_create(&card, &card, &k);
        CHECK(e != NULL, "eth_create() failed at stage %d, error %d", k.failed, k.error);
        if (e == NULL)
            return 1;
        use_irq = 1;
        stray = 0;
        CHECK(eth_start(e, 1) == 1 && set_filter(e, 0x0B) == ST_SUCCESS && wait_link(e, 1, 5000), "no link");
        CHECK(eth_set(e, OID_802_3_MULTICAST_LIST, group, 6, &written, &needed) == ST_SUCCESS, "the multicast list was refused");
        memcpy(saved_pci, card.pci, 64);

        memset(buf, 0xaa, sizeof(buf));
        written = needed = 0;
        CHECK(eth_query(e, OID_PNP_CAPABILITIES, buf, sizeof(buf), &written, &needed) == ST_SUCCESS && written == 16,
            "OID_PNP_CAPABILITIES: %u bytes", (unsigned)written);
        for (i = 0; i < 16; i++)
            CHECK(buf[i] == 0, "OID_PNP_CAPABILITIES: byte %u is %02x", i, buf[i]);
        CHECK(eth_query(e, OID_PNP_CAPABILITIES, buf, 8, &written, &needed) == ST_BUFFER_TOO_SHORT && needed == 16,
            "OID_PNP_CAPABILITIES into 8 bytes");
        v = D3;
        CHECK(eth_query(e, OID_PNP_QUERY_POWER, &v, 4, &written, &needed) == ST_SUCCESS, "OID_PNP_QUERY_POWER");
        CHECK(set32(e, OID_PNP_ENABLE_WAKE_UP, 0) == ST_SUCCESS, "OID_PNP_ENABLE_WAKE_UP 0 was refused");
        CHECK(set32(e, OID_PNP_ENABLE_WAKE_UP, 1) != ST_SUCCESS && set32(e, OID_PNP_ENABLE_WAKE_UP, 4) != ST_SUCCESS,
            "a wake-up was taken");
        CHECK(set32(e, OID_PNP_SET_POWER, 0) != ST_SUCCESS && set32(e, OID_PNP_SET_POWER, 5) != ST_SUCCESS,
            "a power state that does not exist was taken");
        CHECK(eth_set(e, OID_PNP_SET_POWER, buf, 2, &written, &needed) != ST_SUCCESS, "a short OID_PNP_SET_POWER was taken");
        eth_get_stats(e, &st);
        CHECK(link_now == 1 && !st.asleep, "the refused requests changed something");
        /* waking while awake: nothing happens */
        before = touches();
        CHECK(set32(e, OID_PNP_SET_POWER, D0) == ST_SUCCESS && touches() == before, "D0 while awake touched the card");
        eth_power_counts(&pw);
        CHECK(pw.sleeps == 0 && pw.wakes == 0, "counted: %u sleeps, %u wakes", (unsigned)pw.sleeps, (unsigned)pw.wakes);
        CHECK(traffic(e, MAC, 10), "traffic before the first sleep");

        /* -------- */
        printf("standby: asleep, power lost, woken (the configuration kept)\n");
        us = card.delay_us;
        CHECK(set32(e, OID_PNP_SET_POWER, D3) == ST_SUCCESS, "OID_PNP_SET_POWER D3");
        printf("  going to sleep: %lu us of waiting\n", card.delay_us - us);
        CHECK(link_now == 0, "the link was not taken back");
        CHECK(!simalc_irq(&card) && card.imr == 0, "asleep: the card may still ask (mask %08x)", (unsigned)card.imr);
        CHECK(!(simalc_read(&card, ALC_MAC_CFG) & (MAC_CFG_RX_ENB | MAC_CFG_TX_ENB)), "asleep: the MAC still runs");
        /* no wake-up of any kind: the register is clear, the PHY is off */
        CHECK(simalc_read(&card, ALC_WOL_CFG) == 0 && card.phy_held, "asleep: wake-up %08x, PHY %s",
            (unsigned)simalc_read(&card, ALC_WOL_CFG), card.phy_held ? "off" : "on");
        eth_get_stats(e, &st);
        CHECK(st.asleep && st.bufs == st.bufs_free, "asleep: %u packet buffers in use", (unsigned)(st.bufs - st.bufs_free));
        before = touches();
        CHECK(set32(e, OID_PNP_SET_POWER, D3) == ST_SUCCESS && set32(e, OID_PNP_SET_POWER, 2) == ST_SUCCESS &&
            touches() == before, "sleeping twice touched the card");
        simalc_power_lost(&card, 0);
        /* another device on the line asks all the time */
        card.isr = INTR_RX_PKT; card.imr = ALC_INTRS; card.held_off = 0;
        CHECK(simalc_irq(&card), "the test's own interrupt");
        n = (unsigned)asleep_for(e, 3000, &claimed);
        CHECK(n == 0 && claimed == 0, "asleep: the card was touched %u times, %d interrupts claimed", n, claimed);
        card.isr = 0;
        eth_power_counts(&pw);
        CHECK(pw.sleeps == 1 && pw.wakes == 0 && pw.recoveries == 0, "counted: %u sleeps, %u wakes, %u recoveries",
            (unsigned)pw.sleeps, (unsigned)pw.wakes, (unsigned)pw.recoveries);
        before = card.pci_writes;
        us = card.delay_us;
        CHECK(set32(e, OID_PNP_SET_POWER, D0) == ST_SUCCESS, "OID_PNP_SET_POWER D0");
        printf("  waking: %lu us of waiting\n", card.delay_us - us);
        CHECK(card.pci_writes == before, "the configuration was written though nothing was lost");
        CHECK(link_now == 0, "a link before the PHY has negotiated");
        CHECK(wait_link(e, 1, 5000), "no link after waking");
        CHECK(eth_link(e, &mbps, &fdx) == 1 && mbps == 100 && fdx == 1, "link: %u Mbit/s, full duplex %d", mbps, fdx);
        CHECK(card.imr == ALC_INTRS, "interrupt mask %08x", (unsigned)card.imr);
        /* the station address was gone with the power */
        CHECK(simalc_read(&card, ALC_PAR0) == 0xBE123456 && simalc_read(&card, ALC_PAR1) == 0x0024, "the station address in the chip");
        CHECK(traffic(e, MAC, 20), "traffic after waking");
        /* what Windows had set is in the chip again */
        n = make_frame(f, group, PEER, 0x0800, 1, 100);
        CHECK(simalc_rx(&card, f, n) == 1 && query32(e, OID_GEN_CURRENT_PACKET_FILTER) == 0x0B, "the multicast list after waking");
        service(e);
        run(e, 1100);                   /* the driver takes sent frames back once a second at the latest */
        eth_get_stats(e, &st);
        CHECK(!st.asleep && st.bufs - st.bufs_free == 256, "%u packet buffers in use after waking", (unsigned)(st.bufs - st.bufs_free));
        CHECK(set32(e, OID_PNP_SET_POWER, D0) == ST_SUCCESS, "D0 again");
        eth_power_counts(&pw);
        CHECK(pw.sleeps == 1 && pw.wakes == 1 && pw.recoveries == 0, "counted: %u sleeps, %u wakes, %u recoveries",
            (unsigned)pw.sleeps, (unsigned)pw.wakes, (unsigned)pw.recoveries);

        /* -------- */
        printf("standby: asleep, power lost with the configuration, woken\n");
        CHECK(set32(e, OID_PNP_SET_POWER, D3) == ST_SUCCESS, "OID_PNP_SET_POWER D3");
        simalc_power_lost(&card, 1);
        CHECK(simalc_read(&card, ALC_MASTER_CFG) == 0xffffffff, "the test's own card answers without its configuration");
        card.reads = 0;
        n = (unsigned)asleep_for(e, 3000, &claimed);
        CHECK(n == 0 && claimed == 0, "asleep, no power: the card was touched %u times, %d interrupts claimed", n, claimed);
        before = card.pci_writes;
        CHECK(set32(e, OID_PNP_SET_POWER, D0) == ST_SUCCESS, "OID_PNP_SET_POWER D0");
        CHECK(card.pci_writes > before && memcmp(card.pci, saved_pci, 64) == 0, "the configuration is not what it was (%lu writes)",
            card.pci_writes - before);
        CHECK(wait_link(e, 1, 5000), "no link after waking");
        CHECK(traffic(e, MAC, 20), "traffic after waking");
        /* power stays on through the sleep */
        CHECK(set32(e, OID_PNP_SET_POWER, 3) == ST_SUCCESS && link_now == 0, "D2");
        n = (unsigned)asleep_for(e, 1000, &claimed);
        CHECK(n == 0 && claimed == 0, "asleep with power: the card was touched %u times", n);
        CHECK(set32(e, OID_PNP_SET_POWER, D0) == ST_SUCCESS && wait_link(e, 1, 5000) && traffic(e, MAC, 20),
            "sleep and wake without a loss of power");
        eth_power_counts(&pw);
        CHECK(pw.sleeps == 3 && pw.wakes == 3 && pw.recoveries == 0, "counted: %u sleeps, %u wakes, %u recoveries",
            (unsigned)pw.sleeps, (unsigned)pw.wakes, (unsigned)pw.recoveries);
        CHECK(stray == 0, "%lu interrupts were not handled as they should", stray);

        /* -------- */
        printf("standby: power lost while running, and nobody says so\n");
        for (i = 0; i < 2; i++) {
            unsigned long downs;

            eth_get_stats(e, &st);
            downs = st.link_downs;
            for (n = 0; n < 5; n++)         /* frames on their way when it happens */
                send_seq(e, n, 100);
            simalc_power_lost(&card, (int)i);
            run(e, 2000);
            eth_power_counts(&pw);
            eth_get_stats(e, &st);
            CHECK(pw.recoveries == i + 1 && !st.asleep, "%s: %u recoveries after 2 seconds, asleep %u",
                i ? "configuration lost" : "configuration kept", (unsigned)pw.recoveries, (unsigned)st.asleep);
            CHECK(st.link_downs == downs + 1, "the link was not reported as gone");
            CHECK(memcmp(card.pci, saved_pci, 64) == 0, "the configuration is not what it was");
            CHECK(wait_link(e, 1, 5000), "no link after the recovery");
            CHECK(traffic(e, MAC, 20), "traffic after the recovery");
            run(e, 1100);
            eth_get_stats(e, &st);
            CHECK(st.bufs - st.bufs_free == 256, "%u packet buffers in use after the recovery", (unsigned)(st.bufs - st.bufs_free));
        }
        CHECK(pw.sleeps == 3 && pw.wakes == 3, "a recovery was counted as a sleep or a wake");
        /* the card is not there for a while (it reads as all ones, its
         * configuration too): the driver leaves it alone and asks once a
         * second, and takes it up when it is back */
        simalc_power_lost(&card, 1);
        card.pci[0] = card.pci[1] = 0xff;
        run(e, 1500);
        eth_get_stats(e, &st);
        CHECK(st.asleep && link_now == 0, "a card that is gone: asleep %u, link %d", (unsigned)st.asleep, link_now);
        before = card.reads + card.writes + card.mdio_ops + card.pci_writes;
        run(e, 5000);
        CHECK(card.reads + card.writes + card.mdio_ops + card.pci_writes == before, "a card that is gone was touched %lu times",
            card.reads + card.writes + card.mdio_ops + card.pci_writes - before);
        card.pci[0] = saved_pci[0]; card.pci[1] = saved_pci[1];
        run(e, 1100);
        eth_power_counts(&pw);
        eth_get_stats(e, &st);
        CHECK(pw.recoveries == 3 && !st.asleep, "the card is back: %u recoveries, asleep %u", (unsigned)pw.recoveries, (unsigned)st.asleep);
        CHECK(wait_link(e, 1, 5000) && traffic(e, MAC, 20), "traffic after the card came back");
        CHECK(stray == 0, "%lu interrupts were not handled as they should", stray);

        /* -------- */
        printf("standby: halted while asleep, and started again\n");
        CHECK(set32(e, OID_PNP_SET_POWER, D3) == ST_SUCCESS, "OID_PNP_SET_POWER D3");
        simalc_power_lost(&card, 1);
        eth_stop(e);
        n = eth_destroy(e);
        CHECK(n == 0, "%u packet buffers were not given back", n);
        bsd_mbuf_stats(&bufs_total, &bufs_free);
        CHECK(bufs_total == 0 && live_allocs == 0, "left behind: %u packet buffers, %ld allocations", bufs_total, live_allocs);
        /* Windows starts the adapter again: it has put the configuration back */
        new_card();
        memset(&k, 0, sizeof(k));
        e = eth_create(&card, &card, &k);
        CHECK(e != NULL && eth_start(e, 1) == 1 && set_filter(e, 0x0B) == ST_SUCCESS && wait_link(e, 1, 5000),
            "the start after a halt while asleep");
        if (e == NULL)
            return 1;
        eth_get_stats(e, &st);
        CHECK(!st.asleep && traffic(e, MAC, 20), "traffic after the new start");
        n = eth_destroy(e);
        CHECK(n == 0 && live_allocs == 0, "%u packet buffers, %ld allocations left", n, live_allocs);

        /* -------- */
        printf("standby: a card without an interrupt line\n");
        new_card();
        memset(&k, 0, sizeof(k));
        e = eth_create(&card, &card, &k);
        CHECK(e != NULL, "eth_create() failed");
        if (e == NULL)
            return 1;
        use_irq = 0;
        CHECK(eth_start(e, 0) == 1 && set_filter(e, 0x0B) == ST_SUCCESS && wait_link(e, 1, 5000), "polled: no link");
        CHECK(traffic(e, MAC, 20), "polled: traffic before the sleep");
        CHECK(set32(e, OID_PNP_SET_POWER, D3) == ST_SUCCESS, "OID_PNP_SET_POWER D3");
        simalc_power_lost(&card, 1);
        n = (unsigned)asleep_for(e, 2000, &claimed);
        CHECK(n == 0 && claimed == 0, "polled, asleep: the card was touched %u times", n);
        CHECK(set32(e, OID_PNP_SET_POWER, D0) == ST_SUCCESS, "OID_PNP_SET_POWER D0");
        CHECK(card.imr == 0 && !simalc_irq(&card), "polled: the interrupt mask is %08x after waking", (unsigned)card.imr);
        CHECK(wait_link(e, 1, 5000) && traffic(e, MAC, 20), "polled: traffic after waking");
        CHECK(card.imr == 0 && !eth_isr(e), "polled: the card asks for an interrupt");
        simalc_power_lost(&card, 0);        /* and without notice */
        run(e, 2000);
        eth_power_counts(&pw);
        CHECK(pw.recoveries == 4 && wait_link(e, 1, 5000) && traffic(e, MAC, 20), "polled: %u recoveries", (unsigned)pw.recoveries);
        CHECK(card.imr == 0, "polled: the interrupt mask is %08x after the recovery", (unsigned)card.imr);
        n = eth_destroy(e);
        CHECK(n == 0 && live_allocs == 0, "%u packet buffers, %ld allocations left", n, live_allocs);
        CHECK(card.bad_dma == 0, "the card was sent outside its memory %lu times", card.bad_dma);
        eth_power_counts(&pw);
        CHECK(pw.sleeps == 5 && pw.wakes == 4 && pw.recoveries == 4, "in all: %u sleeps, %u wakes, %u recoveries",
            (unsigned)pw.sleeps, (unsigned)pw.wakes, (unsigned)pw.recoveries);

        /* the two lines of the report */
        {
            struct look_line lines[12];
            int nl;

            k.starts = 2; k.sleeps = pw.sleeps; k.wakes = pw.wakes; k.recoveries = pw.recoveries;
            nl = look_report(&k, lines, 12);
            CHECK(nl >= 2 && strcmp(lines[nl - 2].name, "Starts") == 0 && strcmp(lines[nl - 2].text, "2") == 0 &&
                strcmp(lines[nl - 1].name, "Power") == 0 && strcmp(lines[nl - 1].text, "5 sleeps, 4 wakes, 4 recoveries") == 0,
                "the report's last lines: %s: %s / %s: %s", nl >= 2 ? lines[nl - 2].name : "", nl >= 2 ? lines[nl - 2].text : "",
                nl >= 1 ? lines[nl - 1].name : "", nl >= 1 ? lines[nl - 1].text : "");
        }
    }

    printf("memory for one card: %lu bytes in %lu pieces, the biggest %lu\n", one_bytes, one_pieces, dma_most);
    printf("%d checks, %d failed: %s\n", checks, failures, failures ? "FAILED" : "all passed");
    return failures != 0;
}
