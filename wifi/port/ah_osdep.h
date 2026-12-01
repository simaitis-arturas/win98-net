/* ah_osdep.h - what the Atheros HAL asks of the system it runs on. FreeBSD's
 * own is sys/dev/ath/ah_osdep.h; this one has no system under it: the driver
 * (or the host test's simulated card) supplies the few functions below. */
#ifndef _ATH_AH_OSDEP_H_
#define _ATH_AH_OSDEP_H_
#include "port_cdefs.h"

#ifndef PORT_HOST_TEST      /* a host test has these from its own system */
typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef uint8_t u_int8_t;
typedef uint16_t u_int16_t;
typedef uint32_t u_int32_t;
typedef uint64_t u_int64_t;
typedef va_list __va_list;
#else
#include <sys/types.h>
#define __va_list va_list
#endif
#ifndef NULL
#define NULL ((void *)0)
#endif

/* x86 only */
#define _LITTLE_ENDIAN  1234
#define _BIG_ENDIAN     4321
#define _BYTE_ORDER     _LITTLE_ENDIAN
#define __bswap16(x)    __builtin_bswap16(x)
#define __bswap32(x)    __builtin_bswap32(x)

#ifndef howmany
#define howmany(x, y)   (((x) + ((y) - 1)) / (y))
#endif
#define roundup(x, y)   ((((x) + ((y) - 1)) / (y)) * (y))
#define nitems(x)       (sizeof(x) / sizeof((x)[0]))
#ifndef MIN
#define MIN(a, b)       ((a) < (b) ? (a) : (b))
#define MAX(a, b)       ((a) > (b) ? (a) : (b))
#endif

typedef void *HAL_SOFTC;
typedef void *HAL_BUS_TAG;
typedef void *HAL_BUS_HANDLE;       /* where the card's registers are mapped */
typedef uint32_t HAL_DMA_ADDR;

/* the chips and radios compiled in: a fixed list (port/ah_port.c) instead of
 * FreeBSD's linker sets */
#define OS_DATA_SET(set, item)      struct ath_hal
#define OS_SET_DECLARE(set, ptype)  extern ptype * const set##_port[]
#define OS_SET_FOREACH(pvar, set)   for (pvar = set##_port; *pvar != NULL; pvar++)

void port_delay(u_int usec);
void port_memzero(void *p, size_t n);
void *port_memcpy(void *d, const void *s, size_t n);
int port_memcmp(const void *a, const void *b, size_t n);
void port_panic(const char *why);

#define OS_DELAY(_n)            port_delay(_n)
#define OS_INLINE               __inline
#define OS_MEMZERO(_a, _n)      port_memzero((_a), (_n))
#define OS_MEMCPY(_d, _s, _n)   port_memcpy(_d, _s, _n)
#define OS_MEMCMP(_a, _b, _l)   port_memcmp((_a), (_b), (_l))
#define KASSERT(e, msg)         do { if (!(e)) port_panic(#e); } while (0)

struct ath_hal;

/* a few files of the HAL call the kernel's own functions directly */
void ath_hal_printf(struct ath_hal *, const char *, ...) __printflike(2, 3);
#ifndef PORT_HOST_TEST
#define printf(...)             ath_hal_printf((struct ath_hal *)0, __VA_ARGS__)
#define panic(...)              port_panic("panic")
#define bzero(_a, _n)           port_memzero((_a), (_n))
#define abs(a)                  __builtin_abs(a)
static __inline u_int min(u_int a, u_int b) { return a < b ? a : b; }
#endif

#define OS_REG_UNSWAPPED(_reg)  (0)
#define OS_REG_WRITE_BUFFER_ENABLE(_ah)     do { } while (0)
#define OS_REG_WRITE_BUFFER_DISABLE(_ah)    do { } while (0)
#define OS_REG_WRITE_BUFFER_FLUSH(_ah)      do { } while (0)
#define OS_BUS_BARRIER_READ     1
#define OS_BUS_BARRIER_WRITE    2
#define OS_BUS_BARRIER_RW       3
#define OS_BUS_BARRIER(_ah, _start, _len, _t)   do { } while (0)
#define OS_BUS_BARRIER_REG(_ah, _reg, _t)       do { } while (0)

#define OS_REG_WRITE(_ah, _reg, _val)   ath_hal_reg_write(_ah, _reg, _val)
#define OS_REG_READ(_ah, _reg)          ath_hal_reg_read(_ah, _reg)
void ath_hal_reg_write(struct ath_hal *ah, u_int reg, u_int32_t val);
u_int32_t ath_hal_reg_read(struct ath_hal *ah, u_int reg);

#define OS_MARK(_ah, _id, _v)

#endif
