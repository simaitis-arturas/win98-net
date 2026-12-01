/* bsd_hooks.h - the two sides of the FreeBSD layer that are not FreeBSD's:
 * what the system's side must supply besides the driver's port.h, and what
 * it calls. Plain C types only: a file that knows nothing of FreeBSD can
 * include it (after <stdint.h> and <stddef.h>).
 *
 * This is the part every driver on the layer has. What only the Wi-Fi
 * driver has (net80211's events and registrations) is in
 * wifi/full/wlan_hooks.h. */
#ifndef BSD_HOOKS_H
#define BSD_HOOKS_H

struct mbuf;

/* ---- supplied by the system's side: port.h's functions, and the two
 * below, which the top of each driver has (wifi/full/wifi_full.c,
 * ethernet/drv/eth.c: it turns them into port_rx() and port_link()); a test
 * of the layer alone has its own. os is what bsd_os was set to. */

/* memory the card can read and write by itself, as port/port.h's, but for
 * any size, and physically contiguous. Used for the descriptors and, in
 * blocks of BSD_MBUF_BLOCK mbuf buffers, for all packet data */
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys);
/* an Ethernet frame received (14-byte header first; it may be a chain:
 * m_copydata() flattens it). The hook owns the mbuf: copy, then m_freem() */
void bsd_ether_input(void *os, struct mbuf *m);
/* the link came up (1) or went away (0): associated, or not; the cable */
void bsd_link_state(void *os, int up);

/* ---- called by the system's side */

/* a packet's bytes, for a side that does not know struct mbuf: its length,
 * a copy of len bytes from off on, the end of it */
unsigned bsd_mbuf_len(const struct mbuf *m);
void bsd_mbuf_copy(const struct mbuf *m, unsigned off, unsigned len, void *out);
void bsd_mbuf_free(struct mbuf *m);
/* how many packet buffers exist, and how many of them are free */
void bsd_mbuf_stats(unsigned *total, unsigned *nfree);
/* The layer keeps the memory it got from port_dma_alloc() (packet buffers,
 * the driver's rings) for as long as it lives, and hands a freed piece out
 * again. This makes it forget all of it, and frees what it kept to remember
 * it: after the driver is detached and before the system's side takes that
 * memory back. Only in a build with BSD_MEM_RELEASE (the Ethernet driver:
 * its Windows 98 side frees the memory when the adapter is halted, and the
 * adapter may be started again without the driver being loaded anew).
 * Returns how many packet buffers were not free: 0, unless the driver lost
 * some (they are forgotten all the same: nobody is left to use them). */
unsigned bsd_mem_release(void);

/* The card's PCI configuration header (its first 64 bytes), for standby:
 * the card may come back from it with the header blank. Through the
 * driver's port_pci_read() and port_pci_write() (bsd_pcicfg.c).
 * bsd_pcicfg_save(): once the driver is attached, when the header is as the
 * system and the driver want it.
 * bsd_pcicfg_restore(): before the card's registers are touched again.
 * Writes back the BARs, cache line size, latency, interrupt line and, last,
 * the command register, where they differ from what was saved. Returns how
 * many it wrote; -1 if the card does not answer with its own IDs (it is not
 * there, or has no power yet): nothing is written then.
 * bsd_pcicfg_lost(): 1 if the command register has lost "memory" or "bus
 * master" or the first BAR is not the saved one: the card has been without
 * power and nobody put its header back. */
struct bsd_pcicfg {
    uint8_t b[64];
    int valid;                      /* the header could be read when it was saved */
};
void bsd_pcicfg_save(void *os, struct bsd_pcicfg *s);
int bsd_pcicfg_restore(void *os, const struct bsd_pcicfg *s);
int bsd_pcicfg_lost(void *os, const struct bsd_pcicfg *s);

/* the time: ms milliseconds have passed. Advances ticks (10 ms each) and
 * runs the callouts that are due */
void bsd_tick(unsigned ms);
/* runs the queued tasks until none is left. At the end of every entry */
void bsd_run_pending(void);
/* a device hint, as FreeBSD's /boot/device.hints "hint.ath.0.<name>=<value>":
 * "btcoex_profile", "rx_chainmask", "tx_chainmask". Before the attach;
 * the two strings must stay where they are */
void bsd_hint_set(const char *name, const char *value);
/* mixes bytes into the random numbers (keys' nonces, backoff): the time,
 * the MAC address, whatever varies */
void bsd_random_seed(const void *bytes, size_t len);

#endif
