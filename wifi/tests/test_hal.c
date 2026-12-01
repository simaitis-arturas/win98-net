/* test_hal.c - the ported Atheros HAL against the simulated card */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "opt_ah.h"
#include "ah.h"
#include "ah_internal.h"
#include "ah_devid.h"
#include "net80211/_ieee80211.h"
#include "net80211/ieee80211_regdomain.h"
#include "ar5416/ar5416reg.h"
#include "ar5416/ar5416phy.h"
#include "port.h"
#include "simcard.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static struct simcard card;
static int verbose;

void *port_alloc(size_t size) { return malloc(size); }
void port_free(void *p) { free(p); }
void port_delay(unsigned usec) { card.delay_us += usec; }
void port_log(const char *fmt, va_list ap) { if (verbose) vprintf(fmt, ap); }
void port_panic(const char *why) { printf("PANIC: %s\n", why); exit(2); }
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys) { return NULL; }
void port_rx(void *os, const uint8_t *frame, unsigned len) { }
void port_link(void *os, int up) { }
uint32_t port_reg_read(void *regs, unsigned reg) { return sim_read(regs, reg); }
void port_reg_write(void *regs, unsigned reg, uint32_t val) { sim_write(regs, reg, val); }

int main(int argc, char **argv)
{
    static const uint8_t mac[6] = { 0x00, 0x24, 0x2b, 0x12, 0x34, 0x56 };
    uint8_t got[6];
    struct ath_hal *ah;
    HAL_STATUS st = HAL_OK;
    HAL_OPS_CONFIG cfg;

    verbose = argc > 1 && !strcmp(argv[1], "-v");

    /* the VAIO's card (168C:002B) is known; another vendor's is not */
    CHECK(ath_hal_probe(ATHEROS_VENDOR_ID, 0x002b) != NULL);
    CHECK(ath_hal_probe(0x8086, 0x002b) == NULL);

    sim_init(&card, mac);
    memset(&cfg, 0, sizeof(cfg));
    ah = ath_hal_attach(0x002b, NULL, NULL, &card, NULL, &cfg, &st);
    CHECK(ah != NULL);
    if (!ah) {
        printf("attach failed: status %d after %lu reads, %lu writes\n", st, card.reads, card.writes);
        return 1;
    }
    CHECK(st == HAL_OK);
    CHECK(strstr(ath_hal_mac_name(ah), "9285") != NULL);
    ah->ah_getMacAddress(ah, got);
    CHECK(!memcmp(got, mac, 6));
    /* what the chip can do, as the EEPROM says: 2.4 GHz, 802.11n, WPA2's cipher in hardware */
    CHECK(AH_PRIVATE(ah)->ah_caps.halCipherAesCcmSupport);
    CHECK(AH_PRIVATE(ah)->ah_caps.halHTSupport);
    CHECK(AH_PRIVATE(ah)->ah_caps.halTxChainMask == 1 && AH_PRIVATE(ah)->ah_caps.halRxChainMask == 1);
    CHECK(AH_PRIVATE(ah)->ah_caps.halWirelessModes & HAL_MODE_11G);
    CHECK(AH_PRIVATE(ah)->ah_caps.halWirelessModes & HAL_MODE_11NG_HT20);

    printf("attach: %lu register reads, %lu writes, %lu us of waiting\n", card.reads, card.writes, card.delay_us);

    /* the channels the EEPROM's regulatory domain allows, then a full reset
     * of the chip onto channel 6 as a station */
    {
        static struct ieee80211_channel chans[128];
        struct ieee80211_channel *c6 = NULL;
        int n = 0, i;
        unsigned long r0 = card.reads, w0 = card.writes, d0 = card.delay_us;

        st = ath_hal_init_channels(ah, chans, 128, &n, HAL_MODE_11G | HAL_MODE_11B | HAL_MODE_11NG_HT20,
                                   CTRY_DEFAULT, SKU_NONE, AH_FALSE);
        CHECK(st == HAL_OK);
        CHECK(n > 0);
        for (i = 0; i < n; i++) {
            CHECK(chans[i].ic_freq >= 2412 && chans[i].ic_freq <= 2484);
            if (chans[i].ic_freq == 2437 && IEEE80211_IS_CHAN_G(&chans[i]) && !IEEE80211_IS_CHAN_HT(&chans[i]))
                c6 = &chans[i];
        }
        printf("channels: %d entries, status %d\n", n, st);
        CHECK(c6 != NULL);
        if (c6) {
            HAL_BOOL ok = ah->ah_reset(ah, HAL_M_STA, c6, AH_FALSE, HAL_RESET_NORMAL, &st);
            CHECK(ok);
            if (!ok)
                printf("reset failed: status %d\n", st);
            printf("reset to 2437 MHz: %lu register reads, %lu writes, %lu us of waiting\n",
                   card.reads - r0, card.writes - w0, card.delay_us - d0);
            /* the chip is left awake, with the station's address in it */
            CHECK(card.awake);
            CHECK((sim_read(&card, AR_STA_ID0) & 0xffffffffu) == 0x122b2400u);
            CHECK((sim_read(&card, AR_STA_ID1) & 0xffff) == 0x5634);
            /* and its synthesizer is on the channel (2 GHz, fractional mode) */
            CHECK((sim_read(&card, AR_PHY_SYNTH_CONTROL) & 0x20ffffff) == (0x20000000u | (2437u * 0x10000 / 15)));
            /* a second reset onto another channel (the fast path is allowed) */
            for (i = 0; i < n; i++)
                if (chans[i].ic_freq == 2462 && IEEE80211_IS_CHAN_G(&chans[i]) && !IEEE80211_IS_CHAN_HT(&chans[i]))
                    break;
            CHECK(i < n);
            if (i < n)
                CHECK(ah->ah_reset(ah, HAL_M_STA, &chans[i], AH_TRUE, HAL_RESET_NORMAL, &st));
            CHECK((sim_read(&card, AR_PHY_SYNTH_CONTROL) & 0x20ffffff) == (0x20000000u | (2462u * 0x10000 / 15)));
        }
    }

    /* a bad EEPROM checksum must stop the attach */
    {
        struct ath_hal *bad;
        static struct simcard c2;
        sim_init(&c2, mac);
        c2.eeprom[64 + 10] ^= 0x0100;
        bad = ath_hal_attach(0x002b, NULL, NULL, &c2, NULL, &cfg, &st);
        CHECK(bad == NULL && st == HAL_EEBADSUM);
    }

    ah->ah_detach(ah);

    if (failures)
        printf("%d FAILED\n", failures);
    else
        printf("ALL TESTS PASSED (0 failures)\n");
    return failures != 0;
}
