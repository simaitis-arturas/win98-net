/* look.h - how the start of the Ethernet driver went: the stages it goes
 * through with the card (eth_create, eth_start), the last one finished, the
 * one that failed, and what was read on the way; as a structure and as
 * lines of text for ALCLOOK.EXE. */
#ifndef LOOK_H
#define LOOK_H
#include <stdint.h>

enum {
    LOOK_NONE,
    LOOK_IDENT,         /* the PCI IDs are a card FreeBSD's driver knows */
    LOOK_ATTACH,        /* the driver's attach: reset, the PHY found, the rings, the address */
    LOOK_START,         /* the interface is up: rings loaded, the PHY negotiating */
    LOOK_STAGES
};

struct look {
    /* filled by the caller: how the system sees the card */
    uint16_t pci_vendor, pci_device, pci_subvendor, pci_subsystem;
    uint8_t pci_rev, irq;
    uint32_t mem_phys, mem_len;
    /* filled by the caller too: what was seen of standby before this start,
     * since the driver was loaded. starts: how many times it was started,
     * this one included */
    uint32_t starts, sleeps, wakes, recoveries;
    /* filled by eth_create and eth_start */
    int stage;              /* the last stage that was finished */
    int failed;             /* the stage that failed, 0 if none */
    int error;              /* the driver's reason (a FreeBSD errno) */
    char chip[48];          /* the driver's name for the card */
    uint32_t chip_rev;      /* the chip's own revision register */
    uint8_t mac[6];
    char phy[24];           /* the PHY's driver, "atphy0" */
    char supports[64];      /* "10 and 100 Mbit/s, half and full duplex, autonegotiation" */
    uint32_t phy_oui;
    uint16_t phy_model, phy_rev;
};

struct look_line { char name[16]; char text[64]; };
/* the result as lines of text ("Chip" / "Atheros AR8132 ..."); returns how many */
int look_report(const struct look *k, struct look_line *lines, int max);
const char *look_stage_name(int stage);

#endif
