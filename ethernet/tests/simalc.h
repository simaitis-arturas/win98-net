/* simalc.h - a simulated Atheros AR8132 (the "L2C" Fast Ethernet chip, PCI
 * 1969:1062) for the host tests: as much of the chip as FreeBSD's alc
 * driver uses.
 *
 *  - PCI configuration space with its capability list (power management,
 *    MSI, PCI Express), also readable through the first 256 bytes of the
 *    register range, as the chip has it;
 *  - the master reset, the "idle" status, the station address (kept by the
 *    reset; with an EEPROM, loaded from it on request);
 *  - MDIO: the PHY's registers (an Atheros F1, as the AR8132 says it has),
 *    with autonegotiation against a link partner, which takes its time
 *    after every restart, the latched link bit, the debug registers;
 *  - the transmit ring: on the driver's kick, frames are put together from
 *    their descriptors and go to the wire (short ones padded);
 *  - the receive ring and the return ring: a frame from the wire passes the
 *    address filter, is copied into the next free buffers (more than one
 *    for a long frame) and reported in the next return descriptor;
 *  - the interrupt status and mask, with the "hold off" bit;
 *  - the two frame counters of the statistics block;
 *  - power: the card answers at its registers only while its configuration
 *    has "memory" on and the first BAR where it was put, and reaches memory
 *    by itself only with "bus master" on; simalc_power_lost() is what
 *    standby does to it.
 *
 * Registers nobody special-cases read back what was written. */
#ifndef SIMALC_H
#define SIMALC_H
#include <stdint.h>

#define SIMALC_REGS 0x10000             /* the size of BAR 0 */

struct simalc {
    uint32_t reg[0x2000 / 4];           /* registers up to 0x1FFF; above reads 0 */
    uint8_t pci[256];
    unsigned long reads, writes, mdio_ops, pci_reads, pci_writes, delay_us, resets;
    uint32_t bar0;                      /* where the system put the registers (simalc_init) */
    /* memory the card reaches by itself: "physical" addresses from mem_base up */
    uint8_t *mem;
    uint32_t mem_base, mem_size, mem_used;
    unsigned long bad_dma;              /* accesses outside of it */
    /* the station address in the EEPROM, if there is one */
    int eeprom;
    uint8_t eeprom_mac[6];
    /* the PHY */
    int phy_present;                    /* 0: nothing answers on the MDIO bus */
    int phy_held;                       /* in reset or powered down by the chip's pins */
    uint16_t phy[32], phy_dbg[64];
    int cable;                          /* plugged in */
    uint16_t partner;                   /* what the other end can do (ANLPAR bits) */
    int aneg_left_ms;                   /* negotiation still takes this long; -1: not negotiating */
    int phy_link;                       /* the link is up */
    int link_dropped;                   /* ... and was down since the status register was read */
    unsigned long phy_restarts;
    /* interrupts */
    uint32_t isr, imr;
    int held_off;                       /* the driver's "no interrupts now" */
    int hide_held_off;                  /* a chip whose status register does not show that bit */
    /* the rings, as loaded when the driver says "load" */
    uint32_t tx_base, rx_base, rr_base, tx_cnt, rx_cnt, rr_cnt, rx_bufsize;
    uint32_t tx_at, tx_prod;            /* transmit: the descriptor it stands at, the driver's last */
    uint32_t rd_at, rd_prod;            /* receive buffers: the next to fill, the driver's last + 1 */
    uint32_t rr_at;                     /* the next return descriptor */
    int tx_stall;                       /* 1: the transmitter takes nothing (to test the watchdog) */
    /* the wire */
    void (*on_tx)(struct simalc *c, const uint8_t *frame, unsigned len);
    unsigned long tx_seen, tx_offload;  /* frames sent; descriptors that asked for checksums, TSO, VLAN */
    unsigned long rx_given, rx_filtered, rx_lost;
    uint32_t mib_rx, mib_tx;            /* the statistics block: cleared when read */
    uint8_t txbuf[16384];
    unsigned txlen;
};

/* an AR8132 as in the VAIO: this station address (set by the BIOS, no
 * EEPROM), the cable plugged into a 100 Mbit/s full duplex switch */
void simalc_init(struct simalc *c, const uint8_t mac[6]);
/* gives the card memory to work with (once, after simalc_init) */
void simalc_memory(struct simalc *c, uint32_t size);
void *simalc_dma_alloc(struct simalc *c, unsigned size, uint32_t *phys);
/* time passes (the PHY's negotiation) */
void simalc_advance(struct simalc *c, unsigned ms);
/* the cable out (0) or in (1) */
void simalc_cable(struct simalc *c, int in);
/* 1 while the card asks for an interrupt */
int simalc_irq(struct simalc *c);
/* a frame arrives from the wire (without its checksum). 1: the card took it */
int simalc_rx(struct simalc *c, const uint8_t *frame, unsigned len);

/* The card was without power: every register has its reset value again
 * (the station address is gone unless there is an EEPROM to load it from),
 * the PHY is as after its reset and negotiates anew, nothing is asked or
 * held. blank_config: its PCI configuration header is as after power-on
 * too: command 0, no BARs, no interrupt line (nobody put it back). What
 * the system holds (the card's memory, the counters here) stays. */
void simalc_power_lost(struct simalc *c, int blank_config);

uint32_t simalc_read(struct simalc *c, unsigned reg);
void simalc_write(struct simalc *c, unsigned reg, uint32_t val);
uint16_t simalc_read16(struct simalc *c, unsigned reg);
void simalc_write16(struct simalc *c, unsigned reg, uint16_t val);
int simalc_pci_read(struct simalc *c, unsigned off, void *buf, unsigned len);
int simalc_pci_write(struct simalc *c, unsigned off, const void *buf, unsigned len);

#endif
