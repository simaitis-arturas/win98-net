/* look.h - how the start of the driver went: the stages it goes through
 * with the card (wifi_create, wifi_start), the last one finished,
 * the one that failed, and what was read on the way; as a structure and as
 * lines of text for ATHLOOK.EXE. */
#ifndef LOOK_H
#define LOOK_H
#include "port_cdefs.h"

enum {
    LOOK_NONE,
    LOOK_IDENT,         /* the chip's revision register was read */
    LOOK_ATTACH,        /* the HAL knows the chip and its EEPROM is good */
    LOOK_CHANNELS,      /* the channels the EEPROM's regulatory domain allows */
    LOOK_MEMORY,        /* buffers the card can reach, the send queue, the key cache */
    LOOK_START,         /* a full reset onto a channel; receiving */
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
    /* filled by wifi_create and wifi_start */
    int stage;              /* the last stage that was finished */
    int failed;             /* the stage that failed, 0 if none */
    int hal_status;         /* the HAL's reason (HAL_STATUS) */
    uint32_t srev;          /* the revision register as read */
    char chip[32];
    uint8_t mac[6];
    uint16_t regdomain;
    int nchans;
    uint16_t first_mhz, last_mhz, reset_mhz;
    /* what the card and this driver can do together, as text */
    char supports[64];      /* "802.11b/g/n, 2.4 GHz, 1 stream, 20 MHz, up to 72 Mbit/s" */
    char security[64];      /* "open, WEP, WPA (TKIP), WPA2 (AES)" */
};

struct look_line { char name[16]; char text[64]; };
/* the result as lines of text ("Chip" / "AR9285 ..."); returns how many */
int look_report(const struct look *k, struct look_line *lines, int max);
const char *look_stage_name(int stage);

#endif
