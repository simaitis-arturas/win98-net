/* wifi.h - the driver without the system: the card (ath.c), the 802.11
 * station (sta.c) and the requests Windows sends (oid.c). What needs a
 * system comes from port.h; the Windows 98 miniport and the host tests are
 * two users of the functions below.
 *
 * All calls except wifi_isr() must come one at a time (NDIS does that for a
 * serialized miniport). wifi_isr() may interrupt any of them.
 *
 * Standby. The driver is put to sleep and woken through wifi_set() with
 * OID_PNP_SET_POWER. Asleep it keeps away from the card, which may be
 * without power: wifi_isr() says "not mine" without reading a register,
 * wifi_tick() does no work on the card, wifi_send() takes frames and drops
 * them, the link is reported as gone, requests are answered from what is
 * kept. Waking puts the card's PCI configuration header back as it was
 * after wifi_create(), starts the chip from blank and joins the network
 * that was wanted, as after a lost access point: the keys are gone, and
 * whoever ran the handshake runs it again. And once a second wifi_tick()
 * looks whether the card has lost power without anybody having said so,
 * and then does the same by itself. */
#ifndef WIFI_H
#define WIFI_H
#include "port_cdefs.h"
#include "look.h"

struct wifi;

/* which implementation of this interface was linked in, for the report */
extern const char wifi_name[];

/* regs: the card's registers, mapped. os: handed back in port_rx() and
 * port_link(). k: filled with what was found (stage, chip, address,
 * channels) whether or not the card could be brought up. NULL if not. */
struct wifi *wifi_create(void *os, void *regs, struct look *k);
void wifi_destroy(struct wifi *w);
/* the radio on and receiving. use_irq: the card's interrupt line is
 * connected to wifi_isr(); without it the card is only polled by
 * wifi_tick(). 0 = failed */
int wifi_start(struct wifi *w, int use_irq);
/* leaves the network (the access point is told) and turns the radio off */
void wifi_stop(struct wifi *w);
/* the computer is going down: no more interrupts or DMA, nothing else */
void wifi_quiet(struct wifi *w);

/* the interrupt itself: 1 if the card asked (its interrupts are then held
 * off until wifi_dpc() has run), 0 if it was another device on the line */
int wifi_isr(struct wifi *w);
void wifi_dpc(struct wifi *w);
/* every wifi_tick_ms milliseconds (each implementation of this interface
 * names its own period) */
extern const unsigned wifi_tick_ms;
void wifi_tick(struct wifi *w);

/* an Ethernet frame from Windows. 1 = taken (sent later, or dropped because
 * there is no link), 0 = no room now */
int wifi_send(struct wifi *w, const uint8_t *eth, unsigned len);
const uint8_t *wifi_mac(struct wifi *w);

/* NDIS requests; the result is an NDIS_STATUS */
uint32_t wifi_query(struct wifi *w, uint32_t oid, void *buf, uint32_t len, uint32_t *written, uint32_t *needed);
uint32_t wifi_set(struct wifi *w, uint32_t oid, const void *buf, uint32_t len, uint32_t *read, uint32_t *needed);

/* counters for a look from outside (ATHLOOK, the tests) */
struct wifi_stats {
    uint32_t rx_frames, rx_data, rx_dropped, rx_crypt_err, rx_restarts;
    uint32_t tx_frames, tx_ok, tx_failed, tx_retries, tx_dropped, tx_timeouts;
    uint32_t interrupts, resets, scans, joins, link_ups, link_downs, beacons;
    int noise_dbm, rssi_dbm;
    uint32_t rate_kbps;
    uint16_t channel_mhz;
    uint8_t state;
    uint8_t asleep;                     /* 1: put to sleep, or the card is not back yet */
};
void wifi_get_stats(struct wifi *w, struct wifi_stats *s);

/* What was seen of standby since the driver was loaded: the counts outlive
 * wifi_destroy(), so that a start after a halt can report them.
 * sleeps, wakes: the times OID_PNP_SET_POWER put the driver to sleep and
 * woke it. recoveries: the times the driver found by itself that the card
 * had been without power, and brought it back. */
struct wifi_power {
    uint32_t sleeps, wakes, recoveries;
};
void wifi_power_counts(struct wifi_power *p);

#endif
