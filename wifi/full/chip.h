/* chip.h - what the rest of full/ needs from the driver of one kind of
 * card: FreeBSD's driver for it and what FreeBSD's bus code does for that
 * driver (find the card, hand it to the driver's attach, connect the
 * interrupt), for a card that the caller has found and mapped already.
 *
 * ath_glue.c is this for the Atheros driver (freebsd/dev/ath). Another
 * maker's card needs another file like it, FreeBSD's driver for the card,
 * and nothing else changed in full/: wifi_full.c and wlan.c reach the
 * driver through this header and through net80211 only (the build checks
 * that).
 *
 * The caller supplies port/port.h's functions and the hooks of wlan_hooks.h.
 * Every call except chip_isr() must come one at a time. chip_isr() may
 * interrupt any of them. */
#ifndef CHIP_H
#define CHIP_H
#include "wlan_hooks.h"

struct chip;
struct look;
struct ieee80211com;
struct ieee80211_node;

/* drv/wifi.h's wifi_name: each driver is a file of its own */

/* Attaches the driver to a card. os: given back in port_dma_alloc() and
 * the hooks. regs: where the card's registers are mapped (what
 * port_reg_read()/port_reg_write() get). k: how the system sees the card
 * (its PCI IDs); gets how far the attach came (stage, failed) and what the
 * card said of itself (srev, chip, regdomain, the chip layer's reason if it
 * refused), up to LOOK_ATTACH; the rest of it is the caller's to fill from
 * net80211. NULL: it cannot. The card's interrupts stay off until an
 * interface is brought up. Calls bsd_net80211_init() itself. */
struct chip *chip_attach(void *os, void *regs, struct look *k);
void chip_detach(struct chip *c);       /* leaves the chip asleep */
/* net80211's side of the card */
struct ieee80211com *chip_ic(struct chip *c);
/* after the interface was brought up: did the driver start the card? */
int chip_running(struct chip *c);

/* 1: no interrupt line is connected. The card then never asks for an
 * interrupt, and chip_poll() must be called often (every tick). Before
 * the interface is brought up */
void chip_set_polled(struct chip *c, int polled);
/* takes in what the card has finished without having been asked by an
 * interrupt: all there is, if the card is polled; with an interrupt line,
 * a safety net for a lost interrupt */
void chip_poll(struct chip *c);

/* The interrupt, in two halves.
 * chip_isr(): in the interrupt handler. If the card asks, reads why, keeps
 * that, holds the card's interrupts off and returns 1: chip_dpc() must
 * then be called, later, from where the other calls come from. 0: not this
 * card's interrupt.
 * chip_dpc(): the driver's interrupt work and the tasks it queues, then
 * the card's interrupts on again. */
int chip_isr(struct chip *c);
void chip_dpc(struct chip *c);

/* The system goes down: the card's interrupts off, its DMA stopped, and
 * the driver keeps away from the card from now on */
void chip_quiet(struct chip *c);

/* Standby.
 * chip_suspend(): the driver's own suspend (FreeBSD: the system goes to
 * sleep): the station interface is stopped, which leaves the network (the
 * access point is told), the chip is stopped and put to sleep. After it the
 * driver keeps away from the card, which may be without power: chip_isr()
 * says "not mine" without reading a register, chip_poll() and chip_dpc()
 * do nothing.
 * chip_resume(): the driver's own resume, for a chip whose registers may
 * all be blank: woken, reset, the key cache loaded again from what net80211
 * holds, and an interface that was up at the suspend is brought up again
 * (ask chip_running()). Nothing is joined: that is the caller's. The caller
 * has put the card's PCI configuration header back before.
 * chip_present(): 1 if the card answers at its registers as the chip that
 * was attached; 0: it is not there or has no power (it reads as all ones).
 * chip_lost(): 1 if the driver believes the chip is running and the chip
 * has lost what the driver loaded into it. Not from inside any other call. */
void chip_suspend(struct chip *c);
void chip_resume(struct chip *c);
int chip_present(struct chip *c);
int chip_lost(struct chip *c);

/* 1: the driver has room for one more frame to this station (the access
 * point). 0: it would drop it; the caller keeps it and asks again */
int chip_tx_room(struct chip *c, struct ieee80211_node *ni);

/* what the driver counts and net80211 does not */
struct chip_stats {
    uint32_t rx_frames;
    uint32_t rx_crc_err;
    uint32_t rx_bad_crypt, rx_bad_mic;  /* the chip could not decrypt; Michael failures it found */
    uint32_t rx_restarts;               /* the receiver ran out of buffers */
    uint32_t tx_frames, tx_failed, tx_retries, tx_timeouts;
    uint32_t resets;
};
void chip_get_stats(struct chip *c, struct chip_stats *s);

#endif
