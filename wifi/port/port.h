/* port.h - what the ported Atheros code needs from where it runs: the
 * Windows 98 driver, or the host test with its simulated card */
#ifndef PORT_H
#define PORT_H
#include "port_cdefs.h"

void *port_alloc(size_t size);
void port_free(void *p);
void port_delay(unsigned usec);                 /* busy wait */
void port_log(const char *fmt, va_list ap);     /* printf-style */
void port_panic(const char *why);
/* a register of the card; regs is what was given as the HAL's bus handle */
uint32_t port_reg_read(void *regs, unsigned reg);
void port_reg_write(void *regs, unsigned reg, uint32_t val);


/* ---- for the driver, not the HAL */
/* memory the card can read and write by itself: it does not move, is below
 * 4 GB and at most a page (4096 bytes) per call. NULL if there is none */
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys);
/* the card's PCI configuration space: len bytes from offset off on.
 * Returns the number of bytes done (len, or less if it cannot). Used for
 * standby only: the header is kept at the start and put back at the wake */
int port_pci_read(void *os, unsigned off, void *buf, unsigned len);
int port_pci_write(void *os, unsigned off, const void *buf, unsigned len);
/* an Ethernet frame for Windows */
void port_rx(void *os, const uint8_t *frame, unsigned len);
/* the link came up (1) or went away (0) */
void port_link(void *os, int up);

#endif
