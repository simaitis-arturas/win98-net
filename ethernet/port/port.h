/* port.h - what the Ethernet driver needs from where it runs: the Windows 98
 * miniport (win98/w98alc.c), or the host test with its simulated card
 * (tests/). The same functions as the Wi-Fi driver's port.h, and two more:
 * 16-bit register access. */
#ifndef PORT_H
#define PORT_H
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

void *port_alloc(size_t size);
void port_free(void *p);
void port_delay(unsigned usec);                 /* busy wait */
void port_log(const char *fmt, va_list ap);     /* printf-style */
void port_panic(const char *why);
/* a register of the card, 32 or 16 bits wide; regs is where the caller
 * mapped the card's first memory range (BAR 0) */
uint32_t port_reg_read(void *regs, unsigned reg);
void port_reg_write(void *regs, unsigned reg, uint32_t val);
uint16_t port_reg_read16(void *regs, unsigned reg);
void port_reg_write16(void *regs, unsigned reg, uint16_t val);
/* the card's PCI configuration space: len bytes from offset off on.
 * Returns the number of bytes done (len, or less if it cannot) */
int port_pci_read(void *os, unsigned off, void *buf, unsigned len);
int port_pci_write(void *os, unsigned off, const void *buf, unsigned len);

/* memory the card can read and write by itself: it does not move, is below
 * 4 GB and in one piece. NULL if there is none */
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys);
/* an Ethernet frame for Windows */
void port_rx(void *os, const uint8_t *frame, unsigned len);
/* the link came up (1) or went away (0) */
void port_link(void *os, int up);

#endif
