/* simcard.h - a simulated AR9285 for the host tests: just enough of the
 * chip for the HAL to bring it up (identity, reset and wake-up, the EEPROM,
 * calibrations that finish at once) and for the driver to use it: frames
 * out through the transmit descriptors, frames in through the receive ring,
 * the interrupt registers. No radio, no ciphers: a protected frame is the
 * same bytes with room for what the chip would add. Registers nobody
 * special-cases read back what was written.
 *
 * Transmit: each of the ten queues goes down its chain of descriptors, as
 * the chip does: it starts where the queue's pointer register was set, and
 * when it is told to go on (AR_Q_TXE) after the end of a chain, it reads the
 * last descriptor's link again. A frame may be in several descriptors, and
 * frames may be marked as one aggregate (802.11n A-MPDU): the frames of an
 * aggregate go out together, and the last descriptor says which of them the
 * receiver acknowledged in its block ack.
 *
 * Power: the card has a PCI configuration header, and answers at its
 * registers only while that has "memory" on and the first BAR where it was
 * put; it reaches memory by itself only with "bus master" on. While the
 * chip is not awake its registers from 8000h on (the station's) read as
 * DEADBEEFh and take no write. sim_power_lost() is what standby does. */
#ifndef SIMCARD_H
#define SIMCARD_H
#include <stdint.h>

#define SIM_REGS 0x10000                /* 64 KB of register space */
#define SIM_EEPROM_WORDS 0x400

struct simcard {
    uint32_t reg[SIM_REGS / 4];
    uint16_t eeprom[SIM_EEPROM_WORDS];
    uint16_t ee_latch;                  /* the word the last EEPROM access fetched */
    unsigned long reads, writes, delay_us;
    int awake;
    /* PCI configuration space, and where the system put the registers (sim_init) */
    uint8_t pci[256];
    uint32_t bar0;
    unsigned long pci_reads, pci_writes;
    unsigned long retry_writes;         /* writes of 0 to byte 41h, which FreeBSD calls "retry timeout" */
    unsigned long asleep_reads, asleep_writes;  /* accesses to the station's registers while the chip was not awake */
    /* memory the card reaches by itself (descriptors, frames): "physical"
     * addresses from mem_base up */
    uint8_t *mem;
    uint32_t mem_base, mem_size, mem_used;
    /* interrupts */
    uint32_t isr, isr_s0, isr_s1;
    /* the receiver: on or off, and the descriptor it stands at */
    int rx_on;
    uint32_t rx_at;
    unsigned long rx_given, rx_lost, tx_seen;
    /* a frame goes out: the air's answer is 1 (acknowledged at the first
     * try), 2 (at the second rate of the series) or 0 (never). For a frame
     * of an aggregate: in the block ack (not 0) or not. desc: the frame's
     * first descriptor */
    int (*on_tx)(struct simcard *c, const uint8_t *frame, unsigned len, const uint32_t *desc);
    void *air;
    /* the transmit queues: the descriptor each stands at, and whether that
     * one has been sent */
    uint32_t tx_at[10];
    uint8_t tx_at_done[10];
    unsigned long tx_aggregates, tx_aggr_frames;    /* aggregates sent, and frames in them */
    unsigned tx_aggr_last;                          /* frames in the last one */
    uint8_t txbuf[4096];                            /* a frame put together from its descriptors */
};

/* a card as it leaves the factory: Kite 1.2, a valid EEPROM with this MAC
 * address, 2.4 GHz only, one chain */
void sim_init(struct simcard *c, const uint8_t mac[6]);
/* the same, with the regulatory domain in the EEPROM (sim_init: 0, none fixed) */
void sim_init_rd(struct simcard *c, const uint8_t mac[6], uint16_t regdomain);
/* gives the card memory to work with (once, after sim_init) */
void sim_memory(struct simcard *c, uint32_t size);
void *sim_dma_alloc(struct simcard *c, unsigned size, uint32_t *phys);
/* 1 while the card asks for an interrupt */
int sim_irq(struct simcard *c);
/* a frame arrives from the air (802.11, no checksum). keyix: the key cache
 * entry the chip decrypted it with, -1 for none, -2 for "no key found" */
void sim_rx(struct simcard *c, const uint8_t *frame, unsigned len, int rssi, int keyix);
/* the same, with what an 802.11n receiver reports besides. rate: the chip's
 * rate code (0x80 + n: MCS n; 0: as sim_rx(), 1 Mbit/s as the chip counts) */
#define SIM_RX_AGGR         1   /* part of an aggregate */
#define SIM_RX_MORE_AGGR    2   /* and not its last frame */
#define SIM_RX_MIC_ERROR    4   /* the Michael check (TKIP) failed */
void sim_rx_flags(struct simcard *c, const uint8_t *frame, unsigned len, int rssi, int keyix, int flags, unsigned rate);
/* the frequency the synthesizer is on, MHz */
unsigned sim_mhz(struct simcard *c);
uint32_t sim_read(struct simcard *c, unsigned reg);
void sim_write(struct simcard *c, unsigned reg, uint32_t val);
int sim_pci_read(struct simcard *c, unsigned off, void *buf, unsigned len);
int sim_pci_write(struct simcard *c, unsigned off, const void *buf, unsigned len);
/* The card was without power: every register is 0 again, the chip is not
 * awake, nothing is asked, the receiver is off, the key cache is empty.
 * blank_config: its PCI configuration header is as after power-on too:
 * command 0, no BARs, no interrupt line (nobody put it back). The EEPROM
 * and what the system holds (the card's memory, the counters here) stay. */
void sim_power_lost(struct simcard *c, int blank_config);

#endif
