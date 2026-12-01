/* simalc.c - see simalc.h. The register names and bits are FreeBSD's
 * (freebsd/dev/alc/if_alcreg.h, dev/mii/mii.h, dev/mii/atphyreg.h); what
 * the chip does with them is taken from how the driver uses them and from
 * the comments in it. */
#include <stdlib.h>
#include <string.h>
#include "simalc.h"
#include <dev/alc/if_alcreg.h>
#include <dev/mii/mii.h>
#include <dev/mii/atphyreg.h>

#define REG(c, r)       ((c)->reg[(r) / 4])
#define ANEG_MS         1500            /* what a negotiation takes */
#define SIM_CHIP_REV    0x00C0          /* the chip's revision register, as on an L2C */

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xffff); put16(p + 2, v >> 16); }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* ---- the PHY */
static void phy_defaults(struct simalc *c)
{
    memset(c->phy, 0, sizeof(c->phy));
    memset(c->phy_dbg, 0, sizeof(c->phy_dbg));
    c->phy[MII_BMCR] = BMCR_AUTOEN;
    /* OUI 00:C8:2E (Atheros), model 1 (F1), revision 2: mii.c's mii_oui() turns the two words back */
    c->phy[MII_PHYIDR1] = 0x004D;
    c->phy[MII_PHYIDR2] = 0xD012;
    c->phy[MII_ANAR] = ANAR_TX_FD | ANAR_TX | ANAR_10_FD | ANAR_10 | ANAR_CSMA;
    /* the F1 is a gigabit PHY and says so; the one in the AR8132 cannot do it */
    c->phy[MII_100T2CR] = GTCR_ADV_1000TFDX | GTCR_ADV_1000THDX;
    c->phy[MII_EXTSR] = EXTSR_1000TFDX | EXTSR_1000THDX;
}

static void phy_link_down(struct simalc *c)
{
    if (c->phy_link) {
        c->phy_link = 0;
        c->link_dropped = 1;
    }
}

static void phy_restart(struct simalc *c)
{
    phy_link_down(c);
    c->aneg_left_ms = ANEG_MS;
    c->phy_restarts++;
}

/* what both ends can do, the best first: 0 if nothing */
static uint16_t phy_common(struct simalc *c)
{
    uint16_t both = c->phy[MII_ANAR] & c->partner;

    return both & ANAR_TX_FD ? ANAR_TX_FD : both & ANAR_TX ? ANAR_TX :
           both & ANAR_10_FD ? ANAR_10_FD : both & ANAR_10 ? ANAR_10 : 0;
}

static int phy_dead(struct simalc *c)
{
    return !c->phy_present || c->phy_held;
}

void simalc_advance(struct simalc *c, unsigned ms)
{
    if (phy_dead(c) || !c->cable || (c->phy[MII_BMCR] & (BMCR_PDOWN | BMCR_ISO)) || c->aneg_left_ms < 0)
        return;
    c->aneg_left_ms -= (int)ms;
    if (c->aneg_left_ms <= 0) {
        c->aneg_left_ms = -1;
        if (phy_common(c) != 0)
            c->phy_link = 1;
    }
}

void simalc_cable(struct simalc *c, int in)
{
    c->cable = in;
    if (!in) {
        phy_link_down(c);
        c->aneg_left_ms = -1;
    } else if (!c->phy_link)
        c->aneg_left_ms = ANEG_MS;
}

static uint16_t phy_read(struct simalc *c, unsigned r)
{
    uint16_t v;

    if (phy_dead(c))
        return 0xffff;
    switch (r) {
    case MII_BMSR:
        v = BMSR_100TXFDX | BMSR_100TXHDX | BMSR_10TFDX | BMSR_10THDX | BMSR_EXTSTAT | BMSR_ANEG | BMSR_EXTCAP;
        if (c->phy_link) {
            v |= BMSR_ACOMP;
            if (!c->link_dropped)       /* "link" stays 0 until it was read once after a loss */
                v |= BMSR_LINK;
        }
        c->link_dropped = 0;
        return v;
    case MII_ANLPAR:
        return c->phy_link ? (uint16_t)(c->partner | ANLPAR_ACK | ANLPAR_CSMA) : 0;
    case ATPHY_SSR:
        if (!c->phy_link)
            return 0;
        v = ATPHY_SSR_SPD_DPLX_RESOLVED | 0x0400;       /* resolved, link */
        if (phy_common(c) & (ANAR_TX_FD | ANAR_TX))
            v |= ATPHY_SSR_100MBS;
        if (phy_common(c) & (ANAR_TX_FD | ANAR_10_FD))
            v |= ATPHY_SSR_DUPLEX;
        return v;
    case 30:                            /* the debug register chosen through 29 */
        return c->phy_dbg[c->phy[29] & 63];
    default:
        return c->phy[r & 31];
    }
}

static void phy_write(struct simalc *c, unsigned r, uint16_t v)
{
    if (phy_dead(c))
        return;
    switch (r) {
    case MII_BMCR:
        if (v & BMCR_RESET) {           /* the other registers stay, as the driver counts on */
            v &= ~BMCR_RESET;
            phy_restart(c);
        } else if (v & BMCR_STARTNEG)
            phy_restart(c);
        if (v & (BMCR_PDOWN | BMCR_ISO))
            phy_link_down(c);
        c->phy[MII_BMCR] = v & ~BMCR_STARTNEG;
        break;
    case MII_BMSR: case MII_PHYIDR1: case MII_PHYIDR2: case MII_ANLPAR: case MII_EXTSR: case ATPHY_SSR:
        break;                          /* read only */
    case 30:
        c->phy_dbg[c->phy[29] & 63] = v;
        break;
    default:
        c->phy[r & 31] = v;
        break;
    }
}

/* ---- memory */
void simalc_memory(struct simalc *c, uint32_t size)
{
    c->mem = calloc(1, size);
    c->mem_base = 0x01000000;
    c->mem_size = size;
    c->mem_used = 0;
}

void *simalc_dma_alloc(struct simalc *c, unsigned size, uint32_t *phys)
{
    void *p;

    size = (size + 4095) & ~4095u;      /* whole pages, as the Windows 98 side gives */
    if (c->mem == NULL || c->mem_used + size > c->mem_size)
        return NULL;
    p = c->mem + c->mem_used;
    *phys = c->mem_base + c->mem_used;
    c->mem_used += size;
    return p;
}

static uint8_t *at(struct simalc *c, uint64_t phys, unsigned len)
{
    if (phys < c->mem_base || phys + len > (uint64_t)c->mem_base + c->mem_used) {
        c->bad_dma++;
        return NULL;
    }
    return c->mem + (uint32_t)(phys - c->mem_base);
}

/* ---- the chip */
/* what power-on leaves in the registers and in the PHY */
static void power_on(struct simalc *c)
{
    const uint8_t *m = c->eeprom_mac;

    memset(c->reg, 0, sizeof(c->reg));
    REG(c, ALC_MASTER_CFG) = (uint32_t)SIM_CHIP_REV << MASTER_CHIP_REV_SHIFT;
    REG(c, ALC_SRAM_RX_FIFO_LEN) = 0x02A0;
    REG(c, ALC_SRAM_TX_FIFO_LEN) = 0x0100;
    if (c->eeprom) {                    /* the chip loads its address by itself */
        REG(c, ALC_PAR0) = (uint32_t)m[2] << 24 | m[3] << 16 | m[4] << 8 | m[5];
        REG(c, ALC_PAR1) = m[0] << 8 | m[1];
    }
    c->isr = c->imr = 0;
    c->held_off = 1;                    /* nothing asked */
    c->tx_base = c->rx_base = c->rr_base = 0;
    c->tx_cnt = c->rx_cnt = c->rr_cnt = c->rx_bufsize = 0;
    c->tx_at = c->tx_prod = c->rd_at = c->rd_prod = c->rr_at = 0;
    c->txlen = 0;
    c->mib_rx = c->mib_tx = 0;
    c->phy_held = 0;
    c->phy_link = 0;
    c->link_dropped = 0;
    phy_defaults(c);
    c->aneg_left_ms = ANEG_MS;
}

void simalc_power_lost(struct simalc *c, int blank_config)
{
    power_on(c);
    if (blank_config) {
        uint8_t *p = c->pci;

        put16(p + 0x04, 0);             /* command */
        p[0x0c] = p[0x0d] = 0;          /* cache line size, latency */
        memset(p + 0x10, 0, 0x18);      /* the BARs */
        put32(p + 0x30, 0);
        p[0x3c] = 0;                    /* interrupt line */
    }
}

/* the card answers at its registers */
static int decoded(struct simalc *c)
{
    return (c->pci[0x04] & 0x02) && get32(c->pci + 0x10) == c->bar0;
}

/* the card may read and write memory by itself */
static int bus_master(struct simalc *c)
{
    return (c->pci[0x04] & 0x04) != 0;
}

void simalc_init(struct simalc *c, const uint8_t mac[6])
{
    uint8_t *p = c->pci;

    memset(c, 0, sizeof(*c));
    put16(p + 0x00, 0x1969);            /* Atheros (Attansic) */
    put16(p + 0x02, 0x1062);            /* AR8132 */
    put16(p + 0x04, 0x0006);            /* command: memory, bus master */
    put16(p + 0x06, 0x0010);            /* status: has a capability list */
    p[0x08] = 0xC0;                     /* revision */
    p[0x0b] = 0x02;                     /* class: network, Ethernet */
    put32(p + 0x10, 0xFEA00004);        /* BAR 0: memory, 64 bits */
    put16(p + 0x2c, 0x104D);            /* subsystem: Sony */
    put16(p + 0x2e, 0x9064);
    p[0x34] = 0x40;
    p[0x3c] = 11;
    p[0x3d] = 1;
    p[0x40] = 0x01; p[0x41] = 0x48;     /* power management */
    put16(p + 0x42, 0xC3C3);
    p[0x48] = 0x05; p[0x49] = 0x58;     /* MSI */
    p[0x58] = 0x10; p[0x59] = 0x00;     /* PCI Express */
    put16(p + 0x5a, 0x0011);
    put16(p + 0x58 + 0x08, 0x2010);     /* device control: read requests of 512, payload of 128 bytes */
    put32(p + 0x58 + 0x0c, 0x0006EC11); /* link capabilities: ASPM L0s and L1 */
    put16(p + 0x58 + 0x10, 0x0000);     /* link control: ASPM off */
    c->bar0 = get32(p + 0x10);

    memcpy(c->eeprom_mac, mac, 6);
    c->phy_present = 1;
    c->cable = 1;
    c->partner = ANLPAR_TX_FD | ANLPAR_TX | ANLPAR_10_FD | ANLPAR_10 | ANLPAR_FC;
    power_on(c);
    /* the BIOS has set the station address */
    REG(c, ALC_PAR0) = (uint32_t)mac[2] << 24 | mac[3] << 16 | mac[4] << 8 | mac[5];
    REG(c, ALC_PAR1) = mac[0] << 8 | mac[1];
}

int simalc_irq(struct simalc *c)
{
    return !c->held_off && (c->isr & c->imr) != 0;
}

static int tx_on(struct simalc *c)
{
    return (REG(c, ALC_MAC_CFG) & MAC_CFG_TX_ENB) && (REG(c, ALC_TXQ_CFG) & TXQ_CFG_ENB) && c->tx_base != 0;
}

static int rx_on(struct simalc *c)
{
    return (REG(c, ALC_MAC_CFG) & MAC_CFG_RX_ENB) && (REG(c, ALC_RXQ_CFG) & RXQ_CFG_QUEUE0_ENB) &&
        c->rx_base != 0 && c->rr_base != 0;
}

/* the transmitter: from where it stands to where the driver said it had
 * filled the ring; a frame ends at the descriptor marked "end of packet" */
static void tx_run(struct simalc *c)
{
    int sent = 0;

    if (!tx_on(c) || c->tx_stall || c->tx_cnt == 0 || !bus_master(c))
        return;
    while (c->tx_at != c->tx_prod) {
        const uint8_t *d = at(c, (uint64_t)c->tx_base + c->tx_at * 16, 16);
        uint32_t len, flags;
        const uint8_t *data;

        if (d == NULL)
            break;
        len = get32(d) & TD_BUFLEN_MASK;
        flags = get32(d + 4);
        if ((flags & (TD_CUSTOM_CSUM | TD_IPCSUM | TD_TCPCSUM | TD_UDPCSUM | TD_TSO | TD_INS_VLAN_TAG)) ||
            (get32(d) & TD_VLAN_MASK))
            c->tx_offload++;
        data = at(c, get32(d + 8) | (uint64_t)get32(d + 12) << 32, len);
        if (data != NULL && c->txlen + len <= sizeof(c->txbuf)) {
            memcpy(c->txbuf + c->txlen, data, len);
            c->txlen += len;
        }
        c->tx_at = (c->tx_at + 1) % c->tx_cnt;
        if (flags & TD_EOP) {
            if (c->txlen < 60 && (REG(c, ALC_MAC_CFG) & MAC_CFG_TX_AUTO_PAD)) {
                memset(c->txbuf + c->txlen, 0, 60 - c->txlen);
                c->txlen = 60;
            }
            c->tx_seen++;
            c->mib_tx++;
            if (c->on_tx != NULL && c->phy_link)
                c->on_tx(c, c->txbuf, c->txlen);
            c->txlen = 0;
            sent = 1;
        }
    }
    REG(c, ALC_MBOX_TD_CONS_IDX) = (c->tx_at << MBOX_TD_CONS_LO_IDX_SHIFT) & MBOX_TD_CONS_LO_IDX_MASK;
    if (sent)
        c->isr |= INTR_TX_PKT;
}

/* the chip's multicast filter: a bit in a table of 64, chosen by the CRC of
 * the address (the driver's alc_hash_maddr() is the other half of this) */
static uint32_t crc32_be(const uint8_t *p, unsigned len)
{
    uint32_t crc = 0xffffffffU;
    unsigned i;
    int bit;

    for (i = 0; i < len; i++)
        for (bit = 0; bit < 8; bit++) {
            uint32_t in = (p[i] >> bit) & 1, top = crc >> 31;

            crc <<= 1;
            if (top ^ in)
                crc = (crc ^ 0x04c11db6) | 1;
        }
    return crc;
}

static int rx_wanted(struct simalc *c, const uint8_t *f)
{
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    uint32_t cfg = REG(c, ALC_MAC_CFG), par0 = REG(c, ALC_PAR0), par1 = REG(c, ALC_PAR1), crc;
    uint8_t mac[6] = { (uint8_t)(par1 >> 8), (uint8_t)par1, (uint8_t)(par0 >> 24), (uint8_t)(par0 >> 16),
                       (uint8_t)(par0 >> 8), (uint8_t)par0 };

    if (cfg & MAC_CFG_PROMISC)
        return 1;
    if (memcmp(f, bcast, 6) == 0)
        return (cfg & MAC_CFG_BCAST) != 0;
    if (f[0] & 1) {
        if (cfg & MAC_CFG_ALLMULTI)
            return 1;
        crc = crc32_be(f, 6);
        return (c->reg[(ALC_MAR0 + 4 * (crc >> 31)) / 4] >> ((crc >> 26) & 0x1f)) & 1;
    }
    return memcmp(f, mac, 6) == 0;
}

int simalc_rx(struct simalc *c, const uint8_t *frame, unsigned len)
{
    static const uint8_t fcs[4] = { 0xde, 0xad, 0xbe, 0xef };  /* the chip leaves the checksum on */
    unsigned total = len + 4, nsegs, done = 0, seg, free_bufs;
    uint32_t first = c->rd_at, status;
    uint8_t *rrd;

    if (!rx_on(c) || !c->phy_link || !bus_master(c)) {
        c->rx_lost++;
        return 0;
    }
    if (!rx_wanted(c, frame)) {
        c->rx_filtered++;
        return 0;
    }
    nsegs = (total + c->rx_bufsize - 1) / c->rx_bufsize;
    free_bufs = (c->rd_prod + c->rx_cnt - c->rd_at) % c->rx_cnt;
    rrd = at(c, (uint64_t)c->rr_base + c->rr_at * 16, 16);
    /* no buffers, or the driver has not taken the return descriptor yet */
    if (rrd == NULL || nsegs > free_bufs || nsegs > 15 || (get32(rrd + 12) & RRD_VALID)) {
        c->rx_lost++;
        c->isr |= INTR_RX_FIFO_OFLOW;
        return 0;
    }
    for (seg = 0; seg < nsegs; seg++) {
        const uint8_t *rd = at(c, (uint64_t)c->rx_base + c->rd_at * 8, 8);
        unsigned n = total - done < c->rx_bufsize ? total - done : c->rx_bufsize, i;
        uint8_t *buf = rd != NULL ? at(c, get32(rd) | (uint64_t)get32(rd + 4) << 32, n) : NULL;

        for (i = 0; buf != NULL && i < n; i++)
            buf[i] = done + i < len ? frame[done + i] : fcs[done + i - len];
        done += n;
        c->rd_at = (c->rd_at + 1) % c->rx_cnt;
    }
    status = RRD_VALID | (total & RRD_LEN_MASK);
    if (frame[0] & 1)
        status |= frame[0] == 0xff ? RRD_BCAST : RRD_MCAST;
    put32(rrd + 0, first << RRD_RD_IDX_SHIFT | nsegs << RRD_RD_CNT_SHIFT);
    put32(rrd + 4, 0);
    put32(rrd + 8, 0);
    put32(rrd + 12, status);
    c->rr_at = (c->rr_at + 1) % c->rr_cnt;
    c->rx_given++;
    c->mib_rx++;
    c->isr |= INTR_RX_PKT;
    return 1;
}

static void chip_reset(struct simalc *c)
{
    c->resets++;
    REG(c, ALC_MAC_CFG) = 0;
    REG(c, ALC_TXQ_CFG) = 0;
    REG(c, ALC_RXQ_CFG) = 0;
    REG(c, ALC_MBOX_TD_PROD_IDX) = 0;
    REG(c, ALC_MBOX_TD_CONS_IDX) = 0;
    REG(c, ALC_MBOX_RD0_PROD_IDX) = 0;
    /* where the rings are: whether the real chip's reset clears these is
     * not known; here it does, which is the harder case for the driver's
     * look at one of them (drv/alc_glue.c, nic_lost()) */
    REG(c, ALC_TDL_HEAD_ADDR_LO) = 0;
    REG(c, ALC_RD0_HEAD_ADDR_LO) = 0;
    REG(c, ALC_RRD0_HEAD_ADDR_LO) = 0;
    c->isr = c->imr = 0;
    c->tx_base = c->rx_base = c->rr_base = 0;
    c->tx_at = c->tx_prod = c->rd_at = c->rd_prod = c->rr_at = 0;
    c->txlen = 0;
}

uint32_t simalc_read(struct simalc *c, unsigned reg)
{
    uint32_t v;

    c->reads++;
    if (!decoded(c))                    /* nothing answers: the bus reads as all ones */
        return 0xffffffffU;
    if (reg < 0x100)                    /* the configuration space again */
        return get32(c->pci + (reg & ~3u));
    if (reg >= sizeof(c->reg))
        return 0;
    switch (reg) {
    case ALC_INTR_STATUS:
        return c->isr | (c->held_off && !c->hide_held_off ? INTR_DIS_INT : 0);
    case ALC_INTR_MASK:
        return c->imr;
    case ALC_IDLE_STATUS:
        v = REG(c, ALC_MAC_CFG);
        return ((v & MAC_CFG_RX_ENB) ? IDLE_STATUS_RXMAC : 0) | ((v & MAC_CFG_TX_ENB) ? IDLE_STATUS_TXMAC : 0) |
            ((REG(c, ALC_RXQ_CFG) & RXQ_CFG_ENB) ? IDLE_STATUS_RXQ : 0) |
            ((REG(c, ALC_TXQ_CFG) & TXQ_CFG_ENB) ? IDLE_STATUS_TXQ : 0);
    case ALC_TWSI_DEBUG:
        return c->eeprom ? TWSI_DEBUG_DEV_EXIST : 0;
    case ALC_MASTER_CFG:
        return REG(c, reg) | (c->eeprom ? MASTER_OTP_SEL : 0);
    case ALC_RX_MIB_BASE:               /* received frames */
        v = c->mib_rx;
        c->mib_rx = 0;
        return v;
    case ALC_TX_MIB_BASE:               /* sent frames */
        v = c->mib_tx;
        c->mib_tx = 0;
        return v;
    default:
        return REG(c, reg);
    }
}

void simalc_write(struct simalc *c, unsigned reg, uint32_t val)
{
    c->writes++;
    if (!decoded(c))
        return;
    if (reg < 0x100) {
        put32(c->pci + (reg & ~3u), val);
        return;
    }
    if (reg >= sizeof(c->reg))
        return;
    switch (reg) {
    case ALC_MASTER_CFG:
        if (val & MASTER_RESET)
            chip_reset(c);
        REG(c, reg) = (val & ~(MASTER_RESET | MASTER_CHIP_REV_MASK | MASTER_CHIP_ID_MASK | MASTER_OTP_SEL)) |
            (uint32_t)SIM_CHIP_REV << MASTER_CHIP_REV_SHIFT;
        break;
    case ALC_INTR_STATUS:               /* a 1 clears the reason; the top bit is the driver's switch */
        c->isr &= ~(val & ~INTR_DIS_INT);
        c->held_off = (val & INTR_DIS_INT) != 0;
        break;
    case ALC_INTR_MASK:
        c->imr = val;
        break;
    case ALC_MDIO:
        if (val & MDIO_OP_EXECUTE) {
            unsigned r = (val & MDIO_REG_ADDR_MASK) >> MDIO_REG_ADDR_SHIFT;

            c->mdio_ops++;
            if (val & MDIO_MODE_EXT)    /* the extended registers: nothing there */
                val &= ~MDIO_DATA_MASK;
            else if (val & MDIO_OP_READ)
                val = (val & ~MDIO_DATA_MASK) | phy_read(c, r);
            else
                phy_write(c, r, (uint16_t)(val & MDIO_DATA_MASK));
            val &= ~(MDIO_OP_EXECUTE | MDIO_OP_BUSY);
        }
        REG(c, reg) = val;
        break;
    case ALC_TWSI_CFG:
        if ((val & TWSI_CFG_SW_LD_START) && c->eeprom) {
            const uint8_t *m = c->eeprom_mac;

            REG(c, ALC_PAR0) = (uint32_t)m[2] << 24 | m[3] << 16 | m[4] << 8 | m[5];
            REG(c, ALC_PAR1) = m[0] << 8 | m[1];
        }
        REG(c, reg) = val & ~TWSI_CFG_SW_LD_START;
        break;
    case ALC_DMA_BLOCK:                 /* "load": the rings are where the registers say now */
        if (val & DMA_BLOCK_LOAD) {
            c->tx_base = REG(c, ALC_TDL_HEAD_ADDR_LO);
            c->rx_base = REG(c, ALC_RD0_HEAD_ADDR_LO);
            c->rr_base = REG(c, ALC_RRD0_HEAD_ADDR_LO);
            c->tx_cnt = REG(c, ALC_TD_RING_CNT) & TD_RING_CNT_MASK;
            c->rx_cnt = REG(c, ALC_RD_RING_CNT) & RD_RING_CNT_MASK;
            c->rr_cnt = REG(c, ALC_RRD_RING_CNT) & RRD_RING_CNT_MASK;
            c->rx_bufsize = REG(c, ALC_RX_BUF_SIZE);
            c->rd_prod = REG(c, ALC_MBOX_RD0_PROD_IDX) & ALC_MBOX_RD_PROD_MASK;
        }
        break;
    case ALC_MBOX_RD0_PROD_IDX:
        REG(c, reg) = val;
        c->rd_prod = val & ALC_MBOX_RD_PROD_MASK;
        break;
    case ALC_MBOX_TD_PROD_IDX:
        REG(c, reg) = val;
        c->tx_prod = (val & MBOX_TD_PROD_LO_IDX_MASK) >> MBOX_TD_PROD_LO_IDX_SHIFT;
        tx_run(c);
        break;
    case ALC_MAC_CFG:
    case ALC_TXQ_CFG:
        REG(c, reg) = val;
        tx_run(c);
        break;
    case ALC_IDLE_STATUS: case ALC_TWSI_DEBUG: case ALC_SRAM_RX_FIFO_LEN: case ALC_SRAM_TX_FIFO_LEN:
        break;                          /* read only here */
    default:
        REG(c, reg) = val;
        break;
    }
}

uint16_t simalc_read16(struct simalc *c, unsigned reg)
{
    return (uint16_t)(simalc_read(c, reg & ~3u) >> ((reg & 2) * 8));
}

void simalc_write16(struct simalc *c, unsigned reg, uint16_t val)
{
    if (reg == ALC_GPHY_CFG) {
        /* the PHY's pins: held in reset while "release" is 0, or powered down */
        int held = !(val & GPHY_CFG_EXT_RESET) || (val & (GPHY_CFG_PWDOWN_HW | GPHY_CFG_PHY_IDDQ));

        c->writes++;
        if (!decoded(c))
            return;
        if (held && !c->phy_held) {
            phy_link_down(c);
            c->aneg_left_ms = -1;
        } else if (!held && c->phy_held) {
            c->phy_held = 0;
            phy_defaults(c);
            phy_restart(c);
        }
        c->phy_held = held;
        REG(c, reg) = (REG(c, reg) & 0xffff0000) | val;
        return;
    }
    if (reg < 0x100) {
        c->writes++;
        if (decoded(c))
            put16(c->pci + (reg & ~1u), val);
        return;
    }
    simalc_write(c, reg & ~3u, (simalc_read(c, reg & ~3u) & ~(0xffffu << ((reg & 2) * 8))) |
        (uint32_t)val << ((reg & 2) * 8));
}

int simalc_pci_read(struct simalc *c, unsigned off, void *buf, unsigned len)
{
    if (off + len > sizeof(c->pci))
        return 0;
    c->pci_reads++;
    memcpy(buf, c->pci + off, len);
    return (int)len;
}

int simalc_pci_write(struct simalc *c, unsigned off, const void *buf, unsigned len)
{
    if (off + len > sizeof(c->pci))
        return 0;
    c->pci_writes++;
    memcpy(c->pci + off, buf, len);
    return (int)len;
}
