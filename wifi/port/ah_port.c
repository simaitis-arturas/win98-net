/* ah_port.c - the Atheros HAL's side of the port: the chips compiled in and
 * the helper functions FreeBSD has in sys/dev/ath/ah_osdep.c. What needs a
 * system (memory, time, the log, the card's registers) is in port.h and
 * comes from the driver or from the host test. */
#include "opt_ah.h"
#include "ah.h"
#include "ah_internal.h"
#include "port.h"

/* the AR9285 and its radio; nothing else is built */
extern struct ath_hal_chip AR9285_chip;
extern struct ath_hal_rf RF9285_rf;
struct ath_hal_chip * const ah_chips_port[] = { &AR9285_chip, NULL };
struct ath_hal_rf * const ah_rfs_port[] = { &RF9285_rf, NULL };

int ath_hal_debug = 0;

void *ath_hal_malloc(size_t size)
{
    void *p = port_alloc(size);
    if (p)
        port_memzero(p, size);      /* the HAL expects zeroed memory */
    return p;
}

void ath_hal_free(void *p)
{
    port_free(p);
}

void ath_hal_vprintf(struct ath_hal *ah, const char *fmt, va_list ap)
{
    (void)ah;
    port_log(fmt, ap);
}

void ath_hal_printf(struct ath_hal *ah, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ath_hal_vprintf(ah, fmt, ap);
    va_end(ap);
}

const char *ath_hal_ether_sprintf(const uint8_t *mac)
{
    static const char hex[] = "0123456789abcdef";
    static char buf[18];
    int i;
    for (i = 0; i < 6; i++) {
        buf[i * 3] = hex[mac[i] >> 4];
        buf[i * 3 + 1] = hex[mac[i] & 15];
        buf[i * 3 + 2] = i < 5 ? ':' : 0;
    }
    return buf;
}

void ath_hal_assert_failed(const char *file, int line, const char *why)
{
    (void)file;
    (void)line;
    port_panic(why);
}

/* the card's registers: memory mapped, 32 bits wide, little endian (ah_sh is
 * where they are mapped) */
void ath_hal_reg_write(struct ath_hal *ah, u_int reg, u_int32_t val)
{
    port_reg_write(ah->ah_sh, reg, val);
}

u_int32_t ath_hal_reg_read(struct ath_hal *ah, u_int reg)
{
    return port_reg_read(ah->ah_sh, reg);
}

#ifndef PORT_HAVE_LIBC
/* the compiler copies structures with memcpy */
void *memcpy(void *d, const void *s, size_t n)
{
    return port_memcpy(d, s, n);
}
#endif

void port_memzero(void *p, size_t n)
{
    unsigned char *b = p;
    while (n--)
        *b++ = 0;
}

void *port_memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;
    while (n--)
        *a++ = *b++;
    return d;
}

int port_memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (; n--; x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}
