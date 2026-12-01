/* port_cdefs.h - what FreeBSD's <sys/cdefs.h> gives the imported code */
#ifndef PORT_CDEFS_H
#define PORT_CDEFS_H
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
#ifndef __printflike
#define __printflike(f, a)  __attribute__((__format__(__printf__, f, a)))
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
#endif
