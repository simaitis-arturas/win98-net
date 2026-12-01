/* eth.h - the Ethernet driver without the system: FreeBSD's driver for the
 * card on the stand-in for FreeBSD's kernel, and the requests Windows sends
 * an Ethernet adapter. What needs a system comes from port/port.h; the
 * Windows 98 miniport (win98/w98alc.c) and the host tests are two users of
 * the functions below.
 *
 * All calls except eth_isr() must come one at a time (NDIS does that for a
 * serialized miniport). eth_isr() may interrupt any of them.
 *
 * Standby. The driver is put to sleep and woken through eth_set() with
 * OID_PNP_SET_POWER. Asleep it keeps away from the card, which may be
 * without power: eth_isr() says "not mine" without reading a register,
 * eth_tick() does no work on the card, eth_send() takes frames and drops
 * them, the link is reported as gone, requests are answered from what is
 * kept. Waking puts the card's PCI configuration header back as it was
 * after eth_create(), starts the chip from blank and lets the PHY
 * negotiate; the link comes later (port_link()). And once a second
 * eth_tick() looks whether the card has lost power without anybody having
 * said so, and then does the same by itself. */
#ifndef ETH_H
#define ETH_H
#include <stdint.h>
#include "look.h"

struct eth;

/* which driver was linked in, for the report */
extern const char eth_name[];

/* regs: the card's first memory range (BAR 0), mapped. os: handed back in
 * the port functions. k: how the system sees the card; gets what was found
 * (stage, chip, address, PHY) whether or not the card could be brought up.
 * NULL if not. */
struct eth *eth_create(void *os, void *regs, struct look *k);
/* After this (and after a failed eth_create) nothing of what port_alloc()
 * and port_dma_alloc() gave is in use any more: all of the first has been
 * freed, and the caller may take back the second. Returns the number of
 * packet buffers the driver had not given back: 0, or there is a fault. */
unsigned eth_destroy(struct eth *e);
/* the interface up: the chip started, the PHY negotiating; the link comes
 * later (port_link()). use_irq: the card's interrupt line is connected to
 * eth_isr(); without it the card is only polled by eth_tick(). 0 = failed */
int eth_start(struct eth *e, int use_irq);
/* the interface down: the chip stopped, its interrupts off */
void eth_stop(struct eth *e);
/* the computer is going down: no more interrupts or DMA, nothing else */
void eth_quiet(struct eth *e);

/* the interrupt itself: 1 if the card asked (its interrupts are then held
 * off until eth_dpc() has run), 0 if it was another device on the line */
int eth_isr(struct eth *e);
void eth_dpc(struct eth *e);
/* every eth_tick_ms milliseconds */
extern const unsigned eth_tick_ms;
void eth_tick(struct eth *e);

/* an Ethernet frame from Windows, 14 to 1514 bytes, without checksum.
 * 1 = taken (sent later, or dropped because there is no link), 0 = no room
 * now */
int eth_send(struct eth *e, const uint8_t *frame, unsigned len);
const uint8_t *eth_mac(struct eth *e);

/* NDIS requests (the general and the 802.3 ones); the result is an
 * NDIS_STATUS */
uint32_t eth_query(struct eth *e, uint32_t oid, void *buf, uint32_t len, uint32_t *written, uint32_t *needed);
uint32_t eth_set(struct eth *e, uint32_t oid, const void *buf, uint32_t len, uint32_t *read, uint32_t *needed);

/* the link: 1 if it is up; then its speed and whether it is full duplex,
 * as the PHY negotiated them */
int eth_link(struct eth *e, unsigned *mbps, int *full_duplex);

/* counters for a look from outside (the tests) */
struct eth_stats {
    uint32_t rx_frames, rx_up, rx_dropped, rx_errors, rx_no_buffer;
    uint32_t tx_frames, tx_taken, tx_dropped, tx_no_room, tx_errors;
    uint32_t link_ups, link_downs;
    /* packet buffers of the layer: how many there are, how many are free */
    uint32_t bufs, bufs_free;
    uint32_t asleep;                    /* 1: put to sleep, or the card is not back yet */
};
void eth_get_stats(struct eth *e, struct eth_stats *s);

/* What was seen of standby since the driver was loaded: the counts outlive
 * eth_destroy(), so that a start after a halt can report them.
 * sleeps, wakes: the times OID_PNP_SET_POWER put the driver to sleep and
 * woke it. recoveries: the times the driver found by itself that the card
 * had been without power, and brought it back. */
struct eth_power {
    uint32_t sleeps, wakes, recoveries;
};
void eth_power_counts(struct eth_power *p);

#endif
