/* bsd_base.h - the bottom of bsd_compat.h for a driver that brings no layer
 * of its own for it: what FreeBSD's <sys/cdefs.h> and <sys/types.h> give,
 * byte order, KASSERT, and the two port functions the headers themselves
 * call. (The Wi-Fi driver has all this from the layer under the Atheros
 * HAL, wifi/port/ah_osdep.h and port_cdefs.h, and does not see this file.) */
#ifndef BSD_BASE_H
#define BSD_BASE_H
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#ifndef __packed
#define __packed            __attribute__((__packed__))
#endif
#ifndef __aligned
#define __aligned(x)        __attribute__((__aligned__(x)))
#endif
#ifndef __unused
#define __unused            __attribute__((__unused__))
#endif
#ifndef __STRING
#define __STRING(x)         #x
#endif
#ifndef __offsetof
#define __offsetof(t, f)    offsetof(t, f)
#endif
#ifndef __containerof
#define __containerof(x, s, m) ((s *)(void *)((char *)(x) - offsetof(s, m)))
#endif
#ifndef __DECONST
#define __DECONST(t, a)     ((t)(uintptr_t)(const void *)(a))
#endif
#ifndef __predict_false
#define __predict_false(e)  __builtin_expect((e), 0)
#define __predict_true(e)   __builtin_expect((e), 1)
#endif
#ifndef __BEGIN_DECLS
#define __BEGIN_DECLS
#define __END_DECLS
#endif

typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef uint8_t u_int8_t;
typedef uint16_t u_int16_t;
typedef uint32_t u_int32_t;
typedef uint64_t u_int64_t;
typedef va_list __va_list;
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

void port_delay(unsigned usec);
void port_panic(const char *why);
void *memset(void *, int, size_t);

#define KASSERT(e, msg)     do { if (!(e)) port_panic(#e); } while (0)
#define bzero(p, n)         memset((p), 0, (n))
#define abs(a)              __builtin_abs(a)
static __inline u_int min(u_int a, u_int b) { return a < b ? a : b; }

#endif
