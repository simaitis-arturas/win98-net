/* simcard.c - see simcard.h */
#include <string.h>
#include <stdlib.h>
#include "opt_ah.h"
#include "ah.h"
#include "ah_internal.h"
#include "ah_eeprom_v14.h"
#include "ah_eeprom_v4k.h"
#include "ar5416/ar5416reg.h"
#include "ar5416/ar5416phy.h"
#include "ar5416/ar5416desc.h"
#include "simcard.h"

void sim_init(struct simcard *c, const uint8_t mac[6])
{
    sim_init_rd(c, mac, 0x0000);                        /* no fixed country */
}

void sim_init_rd(struct simcard *c, const uint8_t mac[6], uint16_t regdomain)
{
    struct ar5416eeprom_4k ee;
    uint16_t *w = (uint16_t *)&ee, sum = 0;
    unsigned i, n = sizeof(ee) / 2;

    memset(c, 0, sizeof(*c));
    memset(&ee, 0, sizeof(ee));
    /* on the chip the first and third words are the other way round */
    ee.baseEepHeader.version = sizeof(ee);              /* length */
    ee.baseEepHeader.length = (AR5416_EEP_VER << 12) | 0x00E;   /* version 14.14 */
    ee.baseEepHeader.opCapFlags = AR5416_OPFLAGS_11G;
    ee.baseEepHeader.regDmn[0] = regdomain;
    memcpy(ee.baseEepHeader.macAddr, mac, 6);
    ee.baseEepHeader.rxMask = 1;
    ee.baseEepHeader.txMask = 1;
    ee.baseEepHeader.txGainType = AR5416_EEP_TXGAIN_ORIG;
    for (i = 0; i < n; i++)
        sum ^= w[i];
    ee.baseEepHeader.checksum = sum ^ 0xffff;
    c->eeprom[AR5416_EEPROM_MAGIC_OFFSET] = AR5416_EEPROM_MAGIC;
    memcpy(&c->eeprom[64], &ee, sizeof(ee));            /* owl_eep_start_loc */

    /* as the VAIO's card after Windows has set it up */
    c->pci[0x00] = 0x8c; c->pci[0x01] = 0x16;           /* Atheros */
    c->pci[0x02] = 0x2b; c->pci[0x03] = 0x00;           /* AR9285 */
    c->pci[0x04] = 0x06;                                /* command: memory, bus master */
    c->pci[0x06] = 0x10;                                /* status: has a capability list */
    c->pci[0x08] = 0x01;                                /* revision */
    c->pci[0x0a] = 0x80; c->pci[0x0b] = 0x02;           /* class: network, other */
    c->pci[0x0c] = 0x10;                                /* cache line size */
    c->pci[0x10] = 0x04; c->pci[0x12] = 0x90; c->pci[0x13] = 0xfe;      /* BAR 0: memory, 64 bits, at FE900000 */
    c->pci[0x2c] = 0x5b; c->pci[0x2d] = 0x10; c->pci[0x2e] = 0x17; c->pci[0x2f] = 0xe0;    /* subsystem 105B:E017 */
    c->pci[0x34] = 0x40;                                /* the capabilities start at 40h */
    c->pci[0x3c] = 11; c->pci[0x3d] = 1;                /* interrupt line and pin */
    /* power management; the next one is at 50h. (Assumed, as PCI Express
     * cards usually have it: the VAIO's has not been looked at) */
    c->pci[0x40] = 0x01; c->pci[0x41] = 0x50;
    c->bar0 = 0xfe900004;
}

static uint32_t pci32(const struct simcard *c, unsigned off)
{
    return c->pci[off] | c->pci[off + 1] << 8 | c->pci[off + 2] << 16 | (uint32_t)c->pci[off + 3] << 24;
}

/* the card answers at its registers */
static int decoded(const struct simcard *c)
{
    return (c->pci[0x04] & 0x02) && pci32(c, 0x10) == c->bar0;
}

/* the card may read and write memory by itself */
static int bus_master(const struct simcard *c)
{
    return (c->pci[0x04] & 0x04) != 0;
}

/* the registers that are only there while the chip is awake */
static int sleeps(unsigned reg)
{
    return reg >= 0x8000 && reg < 0x9800;
}

void sim_power_lost(struct simcard *c, int blank_config)
{
    memset(c->reg, 0, sizeof(c->reg));
    c->ee_latch = 0;
    c->awake = 0;
    c->isr = c->isr_s0 = c->isr_s1 = 0;
    c->rx_on = 0;
    c->rx_at = 0;
    memset(c->tx_at, 0, sizeof(c->tx_at));
    memset(c->tx_at_done, 0, sizeof(c->tx_at_done));
    if (blank_config) {
        c->pci[0x04] = c->pci[0x05] = 0;                /* command */
        c->pci[0x0c] = c->pci[0x0d] = 0;                /* cache line size, latency */
        memset(c->pci + 0x10, 0, 0x18);                 /* the BARs */
        memset(c->pci + 0x30, 0, 4);
        c->pci[0x3c] = 0;                               /* interrupt line */
    }
}

int sim_pci_read(struct simcard *c, unsigned off, void *buf, unsigned len)
{
    if (off + len > sizeof(c->pci))
        return 0;
    c->pci_reads++;
    memcpy(buf, c->pci + off, len);
    return (int)len;
}

int sim_pci_write(struct simcard *c, unsigned off, const void *buf, unsigned len)
{
    if (off + len > sizeof(c->pci))
        return 0;
    c->pci_writes++;
    if (off == 0x41 && len == 1 && *(const uint8_t *)buf == 0)
        c->retry_writes++;
    if (off >= 0x40)                                    /* the capabilities: nothing here takes a write */
        return (int)len;
    memcpy(c->pci + off, buf, len);
    return (int)len;
}

void sim_memory(struct simcard *c, uint32_t size)
{
    c->mem = calloc(1, size);
    c->mem_base = 0x01000000;
    c->mem_size = size;
    c->mem_used = 0;
}

void *sim_dma_alloc(struct simcard *c, unsigned size, uint32_t *phys)
{
    void *p;
    size = (size + 4095) & ~4095u;
    if (!c->mem || c->mem_used + size > c->mem_size)
        return NULL;
    p = c->mem + c->mem_used;
    *phys = c->mem_base + c->mem_used;
    c->mem_used += size;
    return p;
}

static void *at(struct simcard *c, uint32_t pa)
{
    if (pa < c->mem_base || pa - c->mem_base >= c->mem_size)
        return NULL;
    return c->mem + (pa - c->mem_base);
}

int sim_irq(struct simcard *c)
{
    return (c->isr & c->reg[AR_IMR / 4]) && (c->reg[AR_IER / 4] & AR_IER_ENABLE);
}

unsigned sim_mhz(struct simcard *c)
{
    /* 2 GHz, fractional mode: the channel select field is MHz * 65536 / 15 */
    uint32_t sel = c->reg[AR_PHY_SYNTH_CONTROL / 4] & 0x00ffffff;
    return (unsigned)(((uint64_t)sel * 15 + 32768) / 65536);
}

/* descriptor words: 0 link, 1 buffer, 2-3 control; receive status in 4-12;
 * transmit control in 4-13 and status in 14-23 */
void sim_rx(struct simcard *c, const uint8_t *frame, unsigned len, int rssi, int keyix)
{
    sim_rx_flags(c, frame, len, rssi, keyix, 0, 0);
}

void sim_rx_flags(struct simcard *c, const uint8_t *frame, unsigned len, int rssi, int keyix, int flags, unsigned rate)
{
    uint32_t *d = c->rx_on && bus_master(c) ? at(c, c->rx_at) : NULL;
    uint8_t *buf;

    if (d && (d[12] & 1)) {             /* stopped at the end of the chain: was more linked on? */
        d = d[0] ? at(c, d[0]) : NULL;
        if (d)
            c->rx_at = (uint32_t)((uint8_t *)d - c->mem) + c->mem_base;
    }
    buf = d ? at(c, d[1]) : NULL;
    if (!d || !buf || len + 4 > (d[3] & 0xfff)) {
        c->rx_lost++;
        c->isr |= AR_ISR_RXEOL;
        return;
    }
    memcpy(buf, frame, len);
    memset(buf + len, 0, 4);            /* the checksum */
    d[4] = d[6] = d[7] = d[9] = d[10] = d[11] = 0;
    d[4] = (uint32_t)rate << 24;        /* the rate code (this chip has it in the first status word) */
    d[5] = len + 4;
    d[8] = (uint32_t)(rssi & 0xff) << 24;
    d[12] = 1 | 2;                      /* done, frame good */
    if (flags & SIM_RX_AGGR)
        d[12] |= AR_RxAggr | ((flags & SIM_RX_MORE_AGGR) ? AR_RxMoreAggr : 0);
    if (flags & SIM_RX_MIC_ERROR)
        d[12] = (d[12] & ~(uint32_t)AR_RxFrameOK) | AR_MichaelErr;  /* not "frame good" then */
    if (keyix >= 0)
        d[12] |= 0x100 | ((uint32_t)keyix << 9);
    else if (keyix == -2)
        d[12] |= 0x80000000u;           /* no key for it */
    c->rx_given++;
    c->isr |= AR_ISR_RXOK;
    if (d[0])
        c->rx_at = d[0];
    else
        c->isr |= AR_ISR_RXEOL;         /* that was the last buffer */
}

/* One frame: the descriptors from d on that hold it (AR_TxMore: there is
 * another), put together in c->txbuf. Returns its last descriptor, NULL if
 * the chain is broken. */
static uint32_t *tx_frame(struct simcard *c, uint32_t *d, unsigned *len)
{
    unsigned n = 0;

    for (;;) {
        const uint8_t *seg = at(c, d[1]);
        unsigned seglen = d[3] & AR_BufLen;

        if (seg == NULL || n + seglen > sizeof(c->txbuf))
            return NULL;
        memcpy(c->txbuf + n, seg, seglen);
        n += seglen;
        if (!(d[3] & AR_TxMore))
            break;
        d = d[0] ? at(c, d[0]) : NULL;
        if (d == NULL)
            return NULL;
    }
    *len = n;
    return d;
}

static void tx_run(struct simcard *c, unsigned q)
{
    uint32_t pa = c->tx_at[q];
    uint32_t *d = at(c, pa);

    if (d == NULL || !bus_master(c))
        return;
    if (c->tx_at_done[q]) {             /* told to go on: is something linked on now? */
        pa = d[0];
        d = pa ? at(c, pa) : NULL;
        if (d == NULL)
            return;
    }
    for (;;) {
        uint32_t *first = d, *last;
        unsigned len = 0;
        int how = 1;

        if (first[3] & AR_IsAggr) {
            /* an aggregate: all its frames, then the block ack. The frames'
             * sequence numbers say which bit is whose; the first frame's
             * number is the start of the window */
            uint32_t ba[2] = { 0, 0 };
            unsigned start = 0, tid = 0, nframes = 0, more;

            do {
                more = d[3] & AR_MoreAggr;
                last = tx_frame(c, d, &len);
                if (last == NULL)
                    return;
                c->tx_seen++;
                how = c->on_tx ? c->on_tx(c, c->txbuf, len, d) : 1;
                if (len >= 26) {
                    unsigned seq = (unsigned)(c->txbuf[22] | c->txbuf[23] << 8) >> 4, bit;
                    if (nframes == 0) {
                        start = seq;
                        tid = c->txbuf[24] & 0xf;
                    }
                    bit = (seq - start) & 0xfff;
                    if (how && bit < 64)
                        ba[bit / 32] |= 1u << (bit % 32);
                }
                nframes++;
                if (more) {
                    d = last[0] ? at(c, last[0]) : NULL;
                    if (d == NULL)
                        return;         /* the aggregate is not all there */
                }
            } while (more);
            c->tx_aggregates++;
            c->tx_aggr_frames += nframes;
            c->tx_aggr_last = nframes;
            memset(&last[14], 0, 10 * 4);
            last[14] = AR_TxBaStatus;
            last[15] = AR_FrmXmitOK;
            last[17] = ba[0];
            last[18] = ba[1];
            last[23] = AR_TxDone | (start << AR_SeqNum_S) | (tid << AR_TxTid_S);
            c->isr |= AR_ISR_TXOK;
            c->isr_s0 |= 1u << q;
        } else {
            last = tx_frame(c, d, &len);
            if (last == NULL)
                return;
            c->tx_seen++;
            if (c->on_tx)
                how = c->on_tx(c, c->txbuf, len, first);
            if (first[3] & AR_NoAck)    /* sent without waiting for an answer */
                how = 1;
            memset(&last[14], 0, 10 * 4);
            if (how == 0) {
                last[15] = AR_ExcessiveRetries | (((first[4] >> 16) & 0xf) << 8);   /* the last series' count */
                last[23] = AR_TxDone | (3u << AR_FinalTxIdx_S);
                c->isr |= AR_ISR_TXERR;
                c->isr_s1 |= 1u << q;
            } else {
                last[15] = AR_FrmXmitOK;
                last[23] = AR_TxDone | ((uint32_t)(how - 1) << AR_FinalTxIdx_S);
                c->isr |= AR_ISR_TXOK;
                c->isr_s0 |= 1u << q;
            }
        }
        pa = (uint32_t)((uint8_t *)last - c->mem) + c->mem_base;
        c->tx_at[q] = pa;
        c->tx_at_done[q] = 1;
        if (!last[0] || (d = at(c, last[0])) == NULL)
            break;
    }
    c->isr |= AR_ISR_TXEOL;
    c->isr_s1 |= 0x10000u << q;
}

uint32_t sim_read(struct simcard *c, unsigned reg)
{
    c->reads++;
    if (reg >= SIM_REGS || !decoded(c))                 /* nothing answers: the bus reads as all ones */
        return 0xffffffffu;
    if (sleeps(reg) && !c->awake) {
        c->asleep_reads++;
        return 0xdeadbeefu;
    }
    /* an EEPROM word: reading its address fetches it into the data register */
    if (reg >= AR5416_EEPROM_OFFSET && reg < AR5416_EEPROM_OFFSET + (SIM_EEPROM_WORDS << AR5416_EEPROM_S)) {
        c->ee_latch = c->eeprom[(reg - AR5416_EEPROM_OFFSET) >> AR5416_EEPROM_S];
        return 0;
    }
    switch (reg) {
    case AR_ISR:
        return c->isr;
    case AR_ISR_RAC: {                                  /* read and clear */
        uint32_t v = c->isr;
        c->isr = 0;
        return v;
    }
    case AR_ISR_S0_S: { uint32_t v = c->isr_s0; c->isr_s0 = 0; return v; }
    case AR_ISR_S1_S: { uint32_t v = c->isr_s1; c->isr_s1 = 0; return v; }
    case AR_INTR_ASYNC_CAUSE:
        return (c->isr & c->reg[AR_IMR / 4]) ? AR_INTR_MAC_IRQ : 0;
    case AR_INTR_SYNC_CAUSE:
        return 0;
    case AR_CR:
        return c->rx_on ? AR_CR_RXE : 0;
    case AR_Q_TXE:
        return 0;                                       /* a frame is out at once */
    case AR_EEPROM_STATUS_DATA:
        return c->ee_latch;                             /* never busy */
    case AR_SREV:                                       /* AR9285 (Kite) 1.2, PCI Express */
        return 0xff | (AR_XSREV_VERSION_KITE << AR_XSREV_TYPE_S) | (AR_XSREV_REVISION_KITE_12 << 8);
    case AR_RTC_STATUS:
        return c->awake ? AR_RTC_STATUS_ON : 0;
    case AR_RTC_RC:
        return 0;                                       /* a reset is over at once */
    case AR_PHY_AGC_CONTROL:                            /* so are the calibrations */
        return c->reg[reg / 4] & ~(AR_PHY_AGC_CONTROL_CAL | AR_PHY_AGC_CONTROL_NF);
    }
    return c->reg[reg / 4];
}

void sim_write(struct simcard *c, unsigned reg, uint32_t val)
{
    c->writes++;
    if (reg >= SIM_REGS || !decoded(c))
        return;
    if (sleeps(reg) && !c->awake) {
        c->asleep_writes++;
        return;
    }
    if (reg == AR_RTC_FORCE_WAKE)
        c->awake = (val & AR_RTC_FORCE_WAKE_EN) != 0;
    c->reg[reg / 4] = val;
    switch (reg) {
    case AR_RXDP:
        c->rx_at = val;
        break;
    case AR_Q0_TXDP: case AR_Q1_TXDP: case AR_Q2_TXDP: case AR_Q3_TXDP: case AR_Q4_TXDP:
    case AR_Q5_TXDP: case AR_Q6_TXDP: case AR_Q7_TXDP: case AR_Q8_TXDP: case AR_Q9_TXDP:
        c->tx_at[(reg - AR_Q0_TXDP) / 4] = val;
        c->tx_at_done[(reg - AR_Q0_TXDP) / 4] = 0;
        break;
    case AR_CR:
        if (val & AR_CR_RXE)
            c->rx_on = 1;
        if (val & AR_CR_RXD)
            c->rx_on = 0;
        break;
    case AR_ISR:
        c->isr &= ~val;
        break;
    case AR_RTC_RC:
        /* a reset of the MAC: the station's address is gone (the chip
         * layer keeps bits of that register over its reset, and writes the
         * address anew after it). The harder case for the driver's look
         * at it (full/ath_glue.c, chip_lost()) */
        if (val & (AR_RTC_RC_MAC_WARM | AR_RTC_RC_MAC_COLD))
            c->reg[AR_STA_ID0 / 4] = c->reg[AR_STA_ID1 / 4] = 0;
        break;
    case AR_Q_TXE: {
        unsigned q;
        for (q = 0; q < 10; q++)
            if (val & (1u << q))
                tx_run(c, q);
        break;
    }
    }
}
