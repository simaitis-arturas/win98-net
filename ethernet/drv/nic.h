/* nic.h - what eth.c needs from the driver of one kind of card: FreeBSD's
 * driver for it and what FreeBSD's bus code does for that driver (hand the
 * card to the driver's probe and attach, connect the interrupt), for a card
 * that the caller has found and mapped already.
 *
 * alc_glue.c is this for FreeBSD's alc (freebsd/dev/alc). Another card
 * needs another file like it and FreeBSD's driver for the card; eth.c
 * reaches the driver through this header and through its network interface
 * (struct ifnet) only.
 *
 * The caller supplies port/port.h's functions and the hooks of
 * ../../bsd/bsd_hooks.h. Every call except nic_isr() must come one at a
 * time. nic_isr() may interrupt any of them. */
#ifndef NIC_H
#define NIC_H
#include <stdint.h>

struct nic;
struct look;
struct ifnet;

/* drv/eth.h's eth_name: each driver is a file of its own */

/* Attaches the driver to a card. os: given back in the port functions and
 * the hooks. regs: where the card's first memory range is mapped. k: gets
 * how far it came (stage, failed, error) and what the card said of itself.
 * NULL: it cannot. The card's interrupts stay off until the interface is
 * brought up. */
struct nic *nic_attach(void *os, void *regs, struct look *k);
void nic_detach(struct nic *n);         /* leaves the PHY powered down */
/* the driver's interface: up and down, filters and frames go through it */
struct ifnet *nic_ifp(struct nic *n);

/* 1: no interrupt line is connected. The card is then kept from asking for
 * one, and nic_poll() does all the work. Before the interface is brought up */
void nic_set_polled(struct nic *n, int polled);
/* every tick: takes in what the card has finished without having been asked
 * by an interrupt. All there is, if the card is polled; with an interrupt
 * line, the net under an interrupt that got lost */
void nic_poll(struct nic *n);

/* The interrupt, in two halves.
 * nic_isr(): in the interrupt handler. If the card asks, holds its
 * interrupts off and returns 1: nic_dpc() must then be called, later, from
 * where the other calls come from. 0: not this card's interrupt.
 * nic_dpc(): the driver's interrupt work; it turns the card's interrupts
 * on again when it is through. */
int nic_isr(struct nic *n);
void nic_dpc(struct nic *n);

/* The system goes down: the card's interrupts off, its receiver and
 * transmitter stopped, and the driver keeps away from the card from now on */
void nic_quiet(struct nic *n);

/* Standby.
 * nic_suspend(): the driver's own suspend (FreeBSD: the system goes to
 * sleep): the chip stopped, every kind of wake-up off, the PHY powered
 * down. From its first moment nic_isr() says "not mine" without reading a
 * register, and nic_poll() and nic_dpc() do nothing: the card may be
 * without power from now on.
 * nic_resume(): the driver's own resume, for a card whose registers may
 * all be blank: the PHY out of its reset, and if the interface is up the
 * chip reset and started as when it was brought up; the link comes later.
 * The caller has put the card's PCI configuration back before.
 * nic_present(): 1 if the card answers at its registers as the chip that
 * was attached; 0: it is not there or has no power (it reads as all ones).
 * nic_lost(): 1 if the interface is up and the chip has lost what the
 * driver loaded into it. Not from inside any other call. */
void nic_suspend(struct nic *n);
void nic_resume(struct nic *n);
int nic_present(struct nic *n);
int nic_lost(struct nic *n);

/* 1: the driver has room for one more frame. 0: the caller keeps it and
 * asks again */
int nic_tx_room(struct nic *n);

/* what the card counts (taken from it once a second) */
struct nic_stats {
    uint32_t rx_frames, rx_errors, rx_no_buffer, rx_align_errors;
    uint32_t tx_frames, tx_errors, tx_one_collision, tx_more_collisions;
};
void nic_get_stats(struct nic *n, struct nic_stats *s);

#endif
