/* test_link.c - FreeBSD's driver and 802.11 stack on the layer of ../bsd,
 * against the simulated card (tests/simcard.c): that it all links, attaches,
 * brings a station interface up, scans, and goes away again without leaving
 * anything behind. Not yet a test of the driver's behaviour. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include "port.h"
#include "simcard.h"
#include "wlan_hooks.h"
#include "look.h"
#include "chip.h"
#include "wlan.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

struct ieee80211com;
int bsd_test_nchans(struct ieee80211com *ic);
int bsd_test_chan(struct ieee80211com *ic, int i, int *passive);
unsigned bsd_mem_release(void);

static struct simcard card;
static int verbose;
static long allocs, dma_bytes;
static unsigned long rx_frames, tx_frames, events, scans_done, links;

void *port_alloc(size_t size) { allocs++; return malloc(size); }
void port_free(void *p) { if (p) allocs--; free(p); }
void port_delay(unsigned usec) { card.delay_us += usec; }
void port_log(const char *fmt, va_list ap) { if (verbose) vprintf(fmt, ap); }
void port_panic(const char *why) { printf("PANIC: %s\n", why); exit(2); }
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys)
{
    void *p = sim_dma_alloc(os, size, phys);
    if (p) dma_bytes += size;
    if (verbose) printf("port_dma_alloc: %u bytes\n", size);
    return p;
}
void port_rx(void *os, const uint8_t *frame, unsigned len) { }
void port_link(void *os, int up) { }
int port_pci_read(void *os, unsigned off, void *buf, unsigned len) { return sim_pci_read(os, off, buf, len); }
int port_pci_write(void *os, unsigned off, const void *buf, unsigned len) { return sim_pci_write(os, off, buf, len); }
uint32_t port_reg_read(void *regs, unsigned reg) { return sim_read(regs, reg); }
void port_reg_write(void *regs, unsigned reg, uint32_t val) { sim_write(regs, reg, val); }

void bsd_ether_input(void *os, struct mbuf *m)
{
    rx_frames++;
    bsd_mbuf_free(m);
}
void bsd_link_state(void *os, int up) { links++; }
void bsd_wlan_event(void *os, int what, const void *data, size_t len)
{
    events++;
    if (what == 105)        /* RTM_IEEE80211_SCAN */
        scans_done++;
    if (verbose)
        printf("event %d (%u bytes)\n", what, (unsigned)len);
}

/* tests/test_bsd.c */
int bsd_selftest(void);
int bsd_selftest_scan(struct ieee80211vap *vap, const char *ssid);

/* an access point on channel 6 that answers probe requests */
static const uint8_t ap_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const char ap_ssid[] = "vaio98-test";
static unsigned long probes_answered;

static void ap_probe_response(struct simcard *c, const uint8_t *da)
{
    uint8_t f[128], *p = f;
    size_t n = strlen(ap_ssid);

    memset(f, 0, sizeof(f));
    *p++ = 0x50; *p++ = 0;                      /* probe response */
    p += 2;                                     /* duration */
    memcpy(p, da, 6); p += 6;
    memcpy(p, ap_mac, 6); p += 6;
    memcpy(p, ap_mac, 6); p += 6;
    p += 2;                                     /* sequence */
    p += 8;                                     /* timestamp */
    *p++ = 100; *p++ = 0;                       /* beacon interval */
    *p++ = 0x01; *p++ = 0x04;                   /* an access point, short slot time */
    *p++ = 0; *p++ = (uint8_t)n; memcpy(p, ap_ssid, n); p += n;
    *p++ = 1; *p++ = 8;                         /* rates: 1 2 5.5 11 (basic), 6 12 24 54 */
    *p++ = 0x82; *p++ = 0x84; *p++ = 0x8b; *p++ = 0x96; *p++ = 12; *p++ = 24; *p++ = 48; *p++ = 108;
    *p++ = 3; *p++ = 1; *p++ = 6;               /* channel 6 */
    sim_rx(c, f, (unsigned)(p - f), 40, -1);
    probes_answered++;
}

/* the frames the driver sends: counted, and acknowledged at the first try */
static int on_tx(struct simcard *c, const uint8_t *frame, unsigned len, const uint32_t *desc)
{
    tx_frames++;
    if (len >= 24 && frame[0] == 0x40 && sim_mhz(c) == 2437)
        ap_probe_response(c, frame + 10);
    if (verbose)
        printf("tx: %u bytes, frame control %02x %02x\n", len, frame[0], frame[1]);
    return 1;
}

/* ms milliseconds: the timers every 10 ms, and the card's interrupts */
static void run(struct chip *sc, unsigned ms)
{
    unsigned t;

    for (t = 0; t < ms; t += 10) {
        int n = 0;

        wlan_tick(10);
        while (sim_irq(&card) && n++ < 100)
            if (chip_isr(sc))
                chip_dpc(sc);
    }
}

int main(int argc, char **argv)
{
    static const uint8_t mac[6] = { 0x00, 0x24, 0x2b, 0x12, 0x34, 0x56 };
    struct chip *sc;
    struct ieee80211vap *vap;
    struct look k;
    unsigned total, nfree;

    verbose = argc > 1 && !strcmp(argv[1], "-v");

    bsd_net80211_init();
    bsd_random_seed(mac, sizeof(mac));

    /* The VAIO's card: its EEPROM names regulatory domain 0x65, one of
     * the "world" domains. The driver must offer channels 12 and 13 with
     * it (2467 and 2472 MHz, which most of the world outside North America
     * uses) */
    {
        struct ieee80211com *ic;
        int i, have12 = 0, have13 = 0, passive = 0, last = 0;

        sim_init_rd(&card, mac, 0x65);
        sim_memory(&card, 8 << 20);
        memset(&k, 0, sizeof(k));
        k.pci_vendor = 0x168c;
        k.pci_device = 0x002b;
        sc = chip_attach(&card, &card, &k);
        CHECK(sc != NULL);
        if (sc != NULL) {
            ic = chip_ic(sc);
            for (i = 0; i < bsd_test_nchans(ic); i++) {
                int mhz = bsd_test_chan(ic, i, &passive);
                if (mhz == 2467) have12 = passive ? 1 : -1;
                if (mhz == 2472) have13 = passive ? 1 : -1;
                if (mhz > last) last = mhz;
            }
            printf("regulatory domain 0x65: %d channel entries, 12 %s, 13 %s\n", bsd_test_nchans(ic),
                   have12 == 1 ? "passive" : have12 ? "active" : "missing",
                   have13 == 1 ? "passive" : have13 ? "active" : "missing");
            CHECK(k.regdomain == 0x65 && have12 != 0 && have13 != 0 && last == 2472);
            chip_detach(sc);
        }
        /* the card's memory goes back: the layer must not keep any of it */
        (void)bsd_mem_release();
        free(card.mem);
        dma_bytes = 0;
    }

    sim_init(&card, mac);
    sim_memory(&card, 8 << 20);
    card.on_tx = on_tx;

    memset(&k, 0, sizeof(k));
    k.pci_vendor = 0x168c;
    k.pci_device = 0x002b;
    sc = chip_attach(&card, &card, &k);
    CHECK(sc != NULL);
    if (sc == NULL) {
        printf("attach failed at stage \"%s\" after %lu reads, %lu writes\n", look_stage_name(k.failed),
               card.reads, card.writes);
        return 1;
    }
    CHECK(k.stage == LOOK_ATTACH && !strncmp(k.chip, "AR9285", 6));
    printf("attach: %lu register reads, %lu writes, %ld allocations, %ld KB for the card\n",
           card.reads, card.writes, allocs, dma_bytes >> 10);
    CHECK(!sim_irq(&card));
    CHECK(chip_isr(sc) == 0);

    /* the layer by itself */
    CHECK(bsd_selftest() == 0);

    /* a station interface: it comes up and scans by itself */
    vap = wlan_create(chip_ic(sc));
    CHECK(vap != NULL);
    if (vap != NULL) {
        CHECK(wlan_updown(vap, 1) == 0);
        run(sc, 8000);
        bsd_mbuf_stats(&total, &nfree);
        printf("up for 8 s: on %u MHz, %lu frames sent, %lu scans done, %lu events, %u of %u packet buffers in use\n",
               sim_mhz(&card), tx_frames, scans_done, events, total - nfree, total);
        CHECK(tx_frames > 0);           /* probe requests */
        CHECK(scans_done > 0);
        /* the access point answered, the frame came up through the receive
         * ring and net80211's input, and a request finds it */
        CHECK(probes_answered > 0);
        CHECK(bsd_selftest_scan(vap, ap_ssid) == 1);
        CHECK(wlan_updown(vap, 0) == 0);
        run(sc, 200);
        CHECK(!sim_irq(&card));
        wlan_destroy(vap);
    }

    chip_detach(sc);
    bsd_mbuf_stats(&total, &nfree);
    printf("detach: %ld allocations left, %u of %u packet buffers in use\n", allocs, total - nfree, total);
    CHECK(total == nfree);              /* every mbuf came back */

    if (failures)
        printf("%d FAILED\n", failures);
    else
        printf("test_link: all passed\n");
    return failures != 0;
}
