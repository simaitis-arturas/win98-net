/* bsd_pcicfg.c - the card's PCI configuration header kept and put back (see
 * bsd_hooks.h), for both drivers: a card that was without power comes back
 * with its command register, its BARs and its interrupt line blank, and its
 * registers are not reachable until they are set again. FreeBSD's PCI bus
 * code does this around a driver's suspend and resume (dev/pci/pci.c,
 * pci_cfg_save() and pci_cfg_restore()); here nobody else is known to. */
#include "bsd_compat.h"
#include "port.h"
#include "bsd_hooks.h"

#define CFG_VENDOR      0x00            /* vendor and device ID: 4 bytes */
#define CFG_COMMAND     0x04
#define CFG_CMD_MEM     0x0002          /* the card answers at its memory range */
#define CFG_CMD_MASTER  0x0004          /* the card may read and write memory by itself */
#define CFG_BAR0        0x10

static unsigned cfg16(const uint8_t *b, unsigned off)
{
    return (unsigned)(b[off] | b[off + 1] << 8);
}

void bsd_pcicfg_save(void *os, struct bsd_pcicfg *s)
{
    s->valid = port_pci_read(os, 0, s->b, sizeof(s->b)) == (int)sizeof(s->b) &&
        cfg16(s->b, CFG_VENDOR) != 0xffff;
}

/* What a driver or the system sets, and nothing else: not the status
 * register (writing a 1 there clears a bit), not what the card only says of
 * itself. The command register last: the card must not answer at a range
 * that is not set yet. */
int bsd_pcicfg_restore(void *os, const struct bsd_pcicfg *s)
{
    static const struct { uint8_t off, len; } field[] = {
        { 0x10, 4 }, { 0x14, 4 }, { 0x18, 4 }, { 0x1c, 4 }, { 0x20, 4 }, { 0x24, 4 },   /* the BARs */
        { 0x30, 4 },                    /* the expansion ROM's */
        { 0x0c, 1 }, { 0x0d, 1 },       /* cache line size, latency timer */
        { 0x3c, 1 },                    /* interrupt line */
        { 0x04, 2 },                    /* command */
    };
    uint8_t now[sizeof(s->b)];
    unsigned i;
    int written = 0;

    if (!s->valid)
        return 0;
    if (port_pci_read(os, 0, now, sizeof(now)) != (int)sizeof(now) || memcmp(now, s->b, 4) != 0)
        return -1;
    for (i = 0; i < sizeof(field) / sizeof(field[0]); i++)
        if (memcmp(now + field[i].off, s->b + field[i].off, field[i].len) != 0) {
            (void)port_pci_write(os, field[i].off, s->b + field[i].off, field[i].len);
            written++;
        }
    return written;
}

int bsd_pcicfg_lost(void *os, const struct bsd_pcicfg *s)
{
    uint8_t now[4];
    unsigned had = cfg16(s->b, CFG_COMMAND) & (CFG_CMD_MEM | CFG_CMD_MASTER);

    if (!s->valid)
        return 0;
    if (port_pci_read(os, CFG_COMMAND, now, 2) != 2 || (cfg16(now, 0) & had) != had)
        return 1;
    return port_pci_read(os, CFG_BAR0, now, 4) != 4 || memcmp(now, s->b + CFG_BAR0, 4) != 0;
}
