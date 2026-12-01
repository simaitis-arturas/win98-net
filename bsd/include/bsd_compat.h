/* bsd_compat.h - what FreeBSD's kernel headers give the imported drivers
 * (Wi-Fi: sys/dev/ath/if_ath*.c and the 802.11 stack, sys/net80211;
 * Ethernet: sys/dev/alc and sys/dev/mii): one header, and every <sys/...>,
 * <net/...>, <machine/...> name the imported files include is a one-line
 * file that includes it (bsd/include/).
 *
 * There is no kernel here. Everything runs single-threaded: one entry at a
 * time (interrupt work, timer, send, request), nothing sleeps, locks only
 * count. What needs a system comes from the driver's port.h and from
 * bsd_hooks.h.
 *
 * Both drivers are built on this one copy. What only one of them needs and
 * would change the other's code is behind a switch its build sets:
 *   BSD_BASE_IS_AH_OSDEP   (Wi-Fi) the base types are the Atheros HAL's
 *   BSD_NEWBUS             (Ethernet) the device tree, resources, PCI:
 *                          bsd_newbus.h
 *   BSD_IF_SENDQ           (Ethernet) an interface has a send queue for a
 *                          driver with if_start: bsd_net.h, bsd_ether.c
 *   BSD_MEM_RELEASE        (Ethernet) bsd_mem_release(): bsd_hooks.h
 *   BSD_MBUF_MAX=n         (Ethernet) more packet buffers: bsd_mbuf.c
 * W98ATH.SYS is, byte for byte, what it was before the Ethernet driver came. */
#ifndef BSD_COMPAT_H
#define BSD_COMPAT_H

/* The base: integer types, byte order, KASSERT, howmany... The Wi-Fi driver
 * has them from the layer under the Atheros HAL (wifi/port/ah_osdep.h),
 * which is compiled into the same files; everybody else from bsd_base.h */
#ifdef BSD_BASE_IS_AH_OSDEP
#include "ah_osdep.h"
#else
#include "bsd_base.h"
#endif
#include <stdbool.h>
#include <sys/queue.h>      /* imported */
#include <sys/errno.h>      /* imported */

/* ------------------------------------------------------------------ cdefs */
#undef __printflike
#ifdef __MINGW32__          /* mingw's "printf" is Microsoft's: no %ll, %j, %z */
#define __printflike(f, a)  __attribute__((__format__(__gnu_printf__, f, a)))
#else
#define __printflike(f, a)  __attribute__((__format__(__printf__, f, a)))
#endif
#define __FBSDID(s)         struct bsd_hack_fbsdid
#define __CONCAT1(x, y)     x ## y
#define __CONCAT(x, y)      __CONCAT1(x, y)
#define __XSTRING(x)        __STRING(x)
#define __dead2             __attribute__((__noreturn__))
#define __pure              __attribute__((__pure__))
#define __pure2             __attribute__((__const__))
#define __used              __attribute__((__used__))
#define __noinline          __attribute__((__noinline__))
#define __always_inline     __inline __attribute__((__always_inline__))
#define __section(x)        __attribute__((__section__(x)))
#define __weak_symbol       __attribute__((__weak__))
#undef __nonnull            /* clang has its own */
#define __nonnull(...)
#define __result_use_check
#define __malloc_like
#define __alloc_size(x)
#define __alloc_size2(x, y)
#define __diagused          __unused
#define __read_mostly
#define __exclusive_cache_line
#define __restrict          restrict
#define __DEVOLATILE(t, a)  ((t)(uintptr_t)(volatile void *)(a))
#define __DEQUALIFY(t, a)   ((t)(uintptr_t)(const volatile void *)(a))
#define __fallthrough       __attribute__((__fallthrough__))
#define __nosanitizeaddress
#define __nosanitizememory
#define __GNUCLIKE_BUILTIN_CONSTANT_P 1
#define __NO_STRICT_ALIGNMENT           /* x86 */
#define CTASSERT(x)         _Static_assert(x, "compile-time assertion failed")
#define __BSD_VISIBLE       1
#define __POSIX_VISIBLE     200809
#define __XSI_VISIBLE       700
#define __ISO_C_VISIBLE     2011
#define __EXT1_VISIBLE      1
#define __FreeBSD_version   1600032     /* sys/param.h of the imported commit */

/* ------------------------------------------------------------------ types */
typedef signed char         __int8_t;
typedef unsigned char       __uint8_t;
typedef short               __int16_t;
typedef unsigned short      __uint16_t;
typedef int                 __int32_t;
typedef unsigned int        __uint32_t;
typedef long long           __int64_t;
typedef unsigned long long  __uint64_t;
typedef size_t              __size_t;
typedef __PTRDIFF_TYPE__    ssize_t;
typedef int64_t             off_t;
/* FreeBSD's time_t is 64 bits; MinGW's own is 32 bits with msvcrt's
 * headers (Ubuntu's default for i686), so the two get separate names */
typedef int64_t             bsd_time_t;
#define time_t              bsd_time_t
typedef long                suseconds_t;
typedef int64_t             sbintime_t;
typedef int64_t             quad_t;
typedef uint64_t            u_quad_t;
typedef char               *caddr_t;
typedef const char         *c_caddr_t;
typedef unsigned int        uint;
typedef unsigned short      ushort;
typedef int                 boolean_t;
typedef intptr_t            register_t;
typedef uintptr_t           u_register_t;
typedef uintptr_t           vm_offset_t;
typedef uint32_t            vm_paddr_t;     /* physical addresses are 32 bits */
typedef size_t              vm_size_t;
typedef uintptr_t           uintfptr_t;
typedef int                 pid_t;
typedef uint32_t            uid_t;
typedef uint32_t            gid_t;
typedef int32_t             lwpid_t;
typedef uint8_t             sa_family_t;
typedef uint8_t             __sa_family_t;
typedef uint32_t            socklen_t;
typedef uint32_t            __socklen_t;
typedef uint32_t            in_addr_t;
typedef uint16_t            in_port_t;
typedef int                 accmode_t;
#define TRUE    1
#define FALSE   0
#define _SIZE_T_DECLARED
#define _SA_FAMILY_T_DECLARED
#define _SOCKLEN_T_DECLARED

/* ------------------------------------------------------------------ param */
#define MAXPATHLEN      1024
#define MAXCOMLEN       19
#define PAGE_SHIFT      12
#define PAGE_SIZE       (1 << PAGE_SHIFT)
#define PAGE_MASK       (PAGE_SIZE - 1)
#define CACHE_LINE_SIZE 64
#define NBBY            8
#define setbit(a, i)    (((unsigned char *)(a))[(i) / NBBY] |= 1 << ((i) % NBBY))
#define clrbit(a, i)    (((unsigned char *)(a))[(i) / NBBY] &= ~(1 << ((i) % NBBY)))
#define isset(a, i)     (((const unsigned char *)(a))[(i) / NBBY] & (1 << ((i) % NBBY)))
#define isclr(a, i)     ((((const unsigned char *)(a))[(i) / NBBY] & (1 << ((i) % NBBY))) == 0)
#define rounddown(x, y) (((x) / (y)) * (y))
#define rounddown2(x, y) ((x) & (~((y) - 1)))
#define roundup2(x, y)  (((x) + ((y) - 1)) & (~((y) - 1)))
#define powerof2(x)     ((((x) - 1) & (x)) == 0)
#define _ALIGNBYTES     (sizeof(register_t) - 1)
#define _ALIGN(p)       (((uintptr_t)(p) + _ALIGNBYTES) & ~_ALIGNBYTES)
#define ALIGN(p)        _ALIGN(p)
#define ALIGNED_POINTER(p, t) 1
#define INT_MAX         0x7fffffff
#define INT_MIN         (-0x7fffffff - 1)
#define UINT_MAX        0xffffffffU
#define SHRT_MAX        0x7fff
#define USHRT_MAX       0xffff
#define UCHAR_MAX       0xff
#define CHAR_BIT        8
#define LONG_MAX        __LONG_MAX__
#define ULONG_MAX       (2UL * __LONG_MAX__ + 1)
#define QUAD_MAX        0x7fffffffffffffffLL
#define PZERO           0
#define PCATCH          0x100
#define PDROP           0x200
#define PI_NET          0
#define PRI_MIN_KERN    0
#define PWAIT           0
#define PSOCK           0

/* byte order: x86 only */
#define LITTLE_ENDIAN   _LITTLE_ENDIAN
#define BIG_ENDIAN      _BIG_ENDIAN
#define BYTE_ORDER      _BYTE_ORDER
#define bswap16(x)      __builtin_bswap16(x)
#define bswap32(x)      __builtin_bswap32(x)
#define bswap64(x)      __builtin_bswap64(x)
#define htole16(x)      ((uint16_t)(x))
#define htole32(x)      ((uint32_t)(x))
#define htole64(x)      ((uint64_t)(x))
#define le16toh(x)      ((uint16_t)(x))
#define le32toh(x)      ((uint32_t)(x))
#define le64toh(x)      ((uint64_t)(x))
#define htobe16(x)      bswap16((uint16_t)(x))
#define htobe32(x)      bswap32((uint32_t)(x))
#define htobe64(x)      bswap64((uint64_t)(x))
#define be16toh(x)      bswap16((uint16_t)(x))
#define be32toh(x)      bswap32((uint32_t)(x))
#define be64toh(x)      bswap64((uint64_t)(x))
#define htons(x)        htobe16(x)
#define ntohs(x)        be16toh(x)
#define htonl(x)        htobe32(x)
#define ntohl(x)        be32toh(x)
static __inline uint16_t le16dec(const void *p) { const uint8_t *b = p; return (uint16_t)(b[0] | b[1] << 8); }
static __inline uint32_t le32dec(const void *p) { const uint8_t *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static __inline uint64_t le64dec(const void *p) { return le32dec(p) | (uint64_t)le32dec((const uint8_t *)p + 4) << 32; }
static __inline uint16_t be16dec(const void *p) { const uint8_t *b = p; return (uint16_t)(b[0] << 8 | b[1]); }
static __inline uint32_t be32dec(const void *p) { const uint8_t *b = p; return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }
static __inline uint64_t be64dec(const void *p) { return (uint64_t)be32dec(p) << 32 | be32dec((const uint8_t *)p + 4); }
static __inline void le16enc(void *p, uint16_t v) { uint8_t *b = p; b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static __inline void le32enc(void *p, uint32_t v) { uint8_t *b = p; b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static __inline void le64enc(void *p, uint64_t v) { le32enc(p, (uint32_t)v); le32enc((uint8_t *)p + 4, (uint32_t)(v >> 32)); }
static __inline void be16enc(void *p, uint16_t v) { uint8_t *b = p; b[0] = (uint8_t)(v >> 8); b[1] = (uint8_t)v; }
static __inline void be32enc(void *p, uint32_t v) { uint8_t *b = p; b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16); b[2] = (uint8_t)(v >> 8); b[3] = (uint8_t)v; }
static __inline void be64enc(void *p, uint64_t v) { be32enc(p, (uint32_t)(v >> 32)); be32enc((uint8_t *)p + 4, (uint32_t)v); }

/* ------------------------------------------------------------------ libkern */
/* On the host these four and the str* functions are the C library's; in the
 * Windows 98 driver they are ours (bsd_libc.c; memcpy is port/ah_port.c's). */
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
size_t strlcpy(char *, const char *, size_t);
size_t strlcat(char *, const char *, size_t);
char *strncpy(char *, const char *, size_t);
char *strchr(const char *, int);
/* same name as the C library's but another meaning or another signature:
 * renamed, so that a host test can link both */
#undef printf
#undef panic
#define printf          bsd_printf
#define vprintf         bsd_vprintf
#define snprintf        bsd_snprintf
#define vsnprintf       bsd_vsnprintf
#define sprintf         bsd_sprintf
#define log             bsd_log
#define panic           bsd_panic
#define malloc          bsd_malloc
#define free            bsd_free
#define realloc         bsd_realloc
#define random          bsd_random
#define arc4random      bsd_arc4random
#define arc4random_buf  bsd_arc4random_buf
#define pause           bsd_pause
#define wakeup          bsd_wakeup
#define hexdump         bsd_hexdump
int bsd_printf(const char *, ...) __printflike(1, 2);
int bsd_vprintf(const char *, va_list);
int bsd_snprintf(char *, size_t, const char *, ...) __printflike(3, 4);
int bsd_vsnprintf(char *, size_t, const char *, va_list);
int bsd_sprintf(char *, const char *, ...) __printflike(2, 3);
void bsd_log(int, const char *, ...) __printflike(2, 3);
void bsd_panic(const char *, ...) __dead2 __printflike(1, 2);
void bsd_hexdump(const void *, int, const char *, int);
#define uprintf         printf
#define LOG_EMERG 0
#define LOG_ALERT 1
#define LOG_CRIT 2
#define LOG_ERR 3
#define LOG_WARNING 4
#define LOG_NOTICE 5
#define LOG_INFO 6
#define LOG_DEBUG 7
#define HD_COLUMN_MASK 0xff
#define HD_DELIM_MASK 0xff00
#define HD_OMIT_COUNT (1 << 16)
#define HD_OMIT_HEX (1 << 17)
#define HD_OMIT_CHARS (1 << 18)

#define bcopy(s, d, n)  memmove((d), (s), (n))
#define ovbcopy(s, d, n) memmove((d), (s), (n))
#define bcmp(a, b, n)   memcmp((a), (b), (n))
#define explicit_bzero(p, n) memset((p), 0, (n))
/* STUB: no sscanf; its one use reads a MAC address from the kernel environment, which is empty */
#define sscanf(...)     0
#define MPASS(e)        KASSERT(e, ("assertion"))
#define __assert_unreachable() __builtin_unreachable()

static __inline int imax(int a, int b) { return a > b ? a : b; }
static __inline int imin(int a, int b) { return a < b ? a : b; }
static __inline long lmax(long a, long b) { return a > b ? a : b; }
static __inline long lmin(long a, long b) { return a < b ? a : b; }
static __inline u_int max(u_int a, u_int b) { return a > b ? a : b; }
static __inline u_int umin(u_int a, u_int b) { return a < b ? a : b; }
static __inline u_int umax(u_int a, u_int b) { return a > b ? a : b; }
static __inline u_long ulmax(u_long a, u_long b) { return a > b ? a : b; }
static __inline u_long ulmin(u_long a, u_long b) { return a < b ? a : b; }
static __inline quad_t qmax(quad_t a, quad_t b) { return a > b ? a : b; }
static __inline quad_t qmin(quad_t a, quad_t b) { return a < b ? a : b; }
static __inline int ffs(int v) { return __builtin_ffs(v); }
static __inline int ffsl(long v) { return __builtin_ffsl(v); }
static __inline int fls(int v) { return v ? 32 - __builtin_clz((unsigned)v) : 0; }
static __inline int flsl(long v) { return v ? (int)sizeof(long) * 8 - __builtin_clzl((unsigned long)v) : 0; }
static __inline int flsll(long long v) { return v ? 64 - __builtin_clzll((unsigned long long)v) : 0; }
static __inline int bitcount32(uint32_t v) { int n = 0; for (; v; v &= v - 1) n++; return n; }
#define bitcount16(x)   bitcount32((uint16_t)(x))
#define ilog2(x)        (fls(x) - 1)

uint32_t bsd_arc4random(void);
void bsd_arc4random_buf(void *, size_t);
long bsd_random(void);
#define arc4rand(p, n, reseed)  arc4random_buf((p), (n))
#define read_random(p, n)       (arc4random_buf((p), (n)), (int)(n))

/* user space is the caller's memory: requests come from kernel context */
static __inline int copyin(const void *uaddr, void *kaddr, size_t len) { memcpy(kaddr, uaddr, len); return 0; }
static __inline int copyout(const void *kaddr, void *uaddr, size_t len) { memcpy(uaddr, kaddr, len); return 0; }
int copyinstr(const void *uaddr, void *kaddr, size_t len, size_t *done);

/* ------------------------------------------------------------------ threads, privilege */
struct ucred { int cr_dummy; };
struct thread { struct ucred *td_ucred; int td_tid; };
struct proc { int p_dummy; };
extern struct thread bsd_thread0;
#define curthread       (&bsd_thread0)
#define curproc         ((struct proc *)0)
#define cold            0
#define bootverbose     0
#define mp_ncpus        1
#define curcpu          0
#define SCHEDULER_STOPPED() 0
#define KERNEL_PANICKED()   0
#define critical_enter()    do { } while (0)
#define critical_exit()     do { } while (0)
#define kdb_backtrace()     do { } while (0)
#define DROP_GIANT()        do { } while (0)
#define PICKUP_GIANT()      do { } while (0)
#define WITNESS_WARN(...)   do { } while (0)
#define GIANT_REQUIRED      do { } while (0)
#define suser(td)           0
static __inline int priv_check_always(void) { return 0; }

/* ------------------------------------------------------------------ atomic */
#define BSD_ATOMIC(T, N) \
static __inline void atomic_add_##N(volatile T *p, T v) { *p += v; } \
static __inline void atomic_subtract_##N(volatile T *p, T v) { *p -= v; } \
static __inline void atomic_set_##N(volatile T *p, T v) { *p |= v; } \
static __inline void atomic_clear_##N(volatile T *p, T v) { *p &= ~v; } \
static __inline T atomic_load_##N(const volatile T *p) { return *p; } \
static __inline void atomic_store_##N(volatile T *p, T v) { *p = v; } \
static __inline T atomic_fetchadd_##N(volatile T *p, T v) { T o = *p; *p += v; return o; } \
static __inline T atomic_readandclear_##N(volatile T *p) { T o = *p; *p = 0; return o; } \
static __inline T atomic_swap_##N(volatile T *p, T v) { T o = *p; *p = v; return o; } \
static __inline int atomic_cmpset_##N(volatile T *p, T o, T n) { if (*p != o) return 0; *p = n; return 1; } \
static __inline int atomic_fcmpset_##N(volatile T *p, T *o, T n) { if (*p != *o) { *o = *p; return 0; } *p = n; return 1; }
BSD_ATOMIC(u_int, int)
BSD_ATOMIC(uint32_t, 32)
BSD_ATOMIC(u_long, long)
BSD_ATOMIC(uint64_t, 64)
BSD_ATOMIC(uint16_t, 16)
#define atomic_load_acq_int     atomic_load_int
#define atomic_store_rel_int    atomic_store_int
#define atomic_add_acq_int      atomic_add_int
#define atomic_cmpset_acq_int   atomic_cmpset_int
#define atomic_cmpset_rel_int   atomic_cmpset_int
#define mb()    do { } while (0)
#define wmb()   do { } while (0)
#define rmb()   do { } while (0)
#define cpu_spinwait() do { } while (0)

/* counter(9): plain 64-bit counters */
typedef uint64_t *counter_u64_t;
counter_u64_t counter_u64_alloc(int flags);
void counter_u64_free(counter_u64_t);
#define counter_u64_add(c, v)   (*(c) += (v))
#define counter_u64_fetch(c)    (*(c))
#define counter_u64_zero(c)     (*(c) = 0)

/* ------------------------------------------------------------------ time */
struct timeval { time_t tv_sec; suseconds_t tv_usec; };
struct timespec { time_t tv_sec; long tv_nsec; };
struct bintime { time_t sec; uint64_t frac; };
extern const int hz;                    /* 100: 10 ms a tick */
extern volatile int ticks;              /* bsd_tick() advances it */
extern uint64_t bsd_uptime_ms;          /* milliseconds given to bsd_tick() */
/* seconds; never 0, as in FreeBSD (code uses 0 for "never") */
#define time_uptime     ((time_t)(1 + bsd_uptime_ms / 1000))
#define time_second     time_uptime     /* STUB: no wall clock, the time since the start */
/* FreeBSD's sys/time.h */
#define TICKS_2_MSEC(t) max(1, (uint32_t)(hz == 1000) ? \
    (t) : (((uint64_t)(t) * (uint64_t)1000)/(uint64_t)hz))
#define TICKS_2_USEC(t) max(1, (uint32_t)(hz == 1000) ? \
    ((t) * 1000) : (((uint64_t)(t) * (uint64_t)1000000)/(uint64_t)hz))
#define MSEC_2_TICKS(m) max(1, (uint32_t)((hz == 1000) ? \
    (m) : ((uint64_t)(m) * (uint64_t)hz)/(uint64_t)1000))
#define USEC_2_TICKS(u) max(1, (uint32_t)((hz == 1000) ? \
    ((u) / 1000) : ((uint64_t)(u) * (uint64_t)hz)/(uint64_t)1000000))
#define SBT_1S          ((sbintime_t)1 << 32)
#define SBT_1MS         (SBT_1S / 1000)
#define SBT_1US         (SBT_1S / 1000000)
#define C_HARDCLOCK     0
void getmicrouptime(struct timeval *);
void getnanouptime(struct timespec *);
#define microuptime(tv)     getmicrouptime(tv)
#define nanouptime(ts)      getnanouptime(ts)
#define getmicrotime(tv)    getmicrouptime(tv)      /* STUB: no wall clock */
#define microtime(tv)       getmicrouptime(tv)
#define getnanotime(ts)     getnanouptime(ts)
sbintime_t getsbinuptime(void);
#define sbinuptime()        getsbinuptime()
int tvtohz(struct timeval *);
int ratecheck(struct timeval *lasttime, const struct timeval *mininterval);
int ppsratecheck(struct timeval *lasttime, int *curpps, int maxpps);
#define timevalcmp(a, b, cmp) \
    (((a)->tv_sec == (b)->tv_sec) ? ((a)->tv_usec cmp (b)->tv_usec) : ((a)->tv_sec cmp (b)->tv_sec))
#define timevalisset(tv)    ((tv)->tv_sec || (tv)->tv_usec)
#define timevalclear(tv)    ((tv)->tv_sec = (tv)->tv_usec = 0)
static __inline void timevaladd(struct timeval *a, const struct timeval *b)
{
    a->tv_sec += b->tv_sec; a->tv_usec += b->tv_usec;
    if (a->tv_usec >= 1000000) { a->tv_sec++; a->tv_usec -= 1000000; }
}
static __inline void timevalsub(struct timeval *a, const struct timeval *b)
{
    a->tv_sec -= b->tv_sec; a->tv_usec -= b->tv_usec;
    if (a->tv_usec < 0) { a->tv_sec--; a->tv_usec += 1000000; }
}

/* waiting. DELAY is a busy wait.
 * Nothing can sleep. tsleep/msleep/pause/cv_wait wait busily for the time
 * asked, at most BSD_SLEEP_MAX_US. While they wait, what FreeBSD's other
 * threads would do meanwhile is done by bsd_sleep_poll, if somebody set it
 * (ath_glue.c: the card's finished frames are taken in); and they end early,
 * with 0, when that led to a wakeup() on what they wait for. Otherwise the
 * result is EWOULDBLOCK ("timed out"), and the code they are in looks again
 * at what it waited for. The mutex given is free while they wait. */
#define DELAY(us)       port_delay(us)
#define BSD_SLEEP_MAX_US 10000
struct mtx;
int bsd_sleep(const void *chan, struct mtx *mtx, int timo_ticks);
void bsd_wakeup(const void *chan);
extern void (*bsd_sleep_poll)(void);
#define tsleep(chan, pri, wmesg, timo)          bsd_sleep(chan, NULL, timo)
#define msleep(chan, mtx, pri, wmesg, timo)     bsd_sleep(chan, mtx, timo)
#define mtx_sleep(chan, mtx, pri, wmesg, timo)  bsd_sleep(chan, mtx, timo)
#define bsd_pause(wmesg, timo)                  bsd_sleep(NULL, NULL, timo)
#define pause_sbt(wmesg, sbt, pr, flags)        bsd_sleep(NULL, NULL, (int)((sbt) / (SBT_1S / hz)))
#define wakeup_one(chan)                        bsd_wakeup(chan)

/* ------------------------------------------------------------------ locks */
struct lock_object { const char *lo_name; };
struct mtx { struct lock_object lock_object; int mtx_depth; };
#define MTX_DEF         0x00
#define MTX_SPIN        0x01
#define MTX_RECURSE     0x04
#define MTX_NOWITNESS   0x08
#define MTX_QUIET       0x02
#define MTX_DUPOK       0x10
#define MTX_NETWORK_LOCK "network driver"
#define MA_OWNED        0x01
#define MA_NOTOWNED     0x02
#define MA_RECURSED     0x04
#define MA_NOTRECURSED  0x08
static __inline void mtx_init(struct mtx *m, const char *name, const char *type, int opts)
{
    m->lock_object.lo_name = name; m->mtx_depth = 0;
}
static __inline void mtx_destroy(struct mtx *m) { m->mtx_depth = 0; }
static __inline void mtx_lock(struct mtx *m) { m->mtx_depth++; }
static __inline int mtx_trylock(struct mtx *m) { m->mtx_depth++; return 1; }
static __inline void mtx_unlock(struct mtx *m)
{
    if (m->mtx_depth <= 0)
        port_panic("mtx_unlock: not locked");
    m->mtx_depth--;
}
static __inline int mtx_owned(const struct mtx *m) { return m->mtx_depth > 0; }
static __inline int mtx_initialized(const struct mtx *m) { return m->lock_object.lo_name != NULL; }
static __inline int mtx_recursed(const struct mtx *m) { return m->mtx_depth > 1; }
/* "owned" is checked. "Not owned" is not: work that FreeBSD hands to another
 * thread, which would then wait for the lock, runs here at once. */
static __inline void mtx_assert(const struct mtx *m, int what)
{
    if ((what & MA_OWNED) && m->mtx_depth <= 0)
        port_panic("mtx_assert: not locked");
}
#define mtx_lock_spin(m)    mtx_lock(m)
#define mtx_unlock_spin(m)  mtx_unlock(m)
#define mtx_name(m)         ((m)->lock_object.lo_name)
#define MTX_SYSINIT(name, mtx, desc, opts) struct bsd_hack_mtxsysinit_##name
extern struct mtx Giant;

struct rwlock { struct mtx rw_mtx; };
#define RA_LOCKED 1
#define RA_WLOCKED 1
#define RA_RLOCKED 1
#define RA_UNLOCKED 2
#define rw_init(rw, name)       mtx_init(&(rw)->rw_mtx, name, NULL, 0)
#define rw_init_flags(rw, name, f) mtx_init(&(rw)->rw_mtx, name, NULL, 0)
#define rw_destroy(rw)          mtx_destroy(&(rw)->rw_mtx)
#define rw_rlock(rw)            mtx_lock(&(rw)->rw_mtx)
#define rw_wlock(rw)            mtx_lock(&(rw)->rw_mtx)
#define rw_runlock(rw)          mtx_unlock(&(rw)->rw_mtx)
#define rw_wunlock(rw)          mtx_unlock(&(rw)->rw_mtx)
#define rw_assert(rw, what)     mtx_assert(&(rw)->rw_mtx, what)
#define rw_wowned(rw)           mtx_owned(&(rw)->rw_mtx)
struct sx { struct mtx sx_mtx; };
#define SA_XLOCKED 1
#define SA_LOCKED 1
#define SA_SLOCKED 1
#define SA_UNLOCKED 2
#define sx_init(sx, name)       mtx_init(&(sx)->sx_mtx, name, NULL, 0)
#define sx_destroy(sx)          mtx_destroy(&(sx)->sx_mtx)
#define sx_xlock(sx)            mtx_lock(&(sx)->sx_mtx)
#define sx_slock(sx)            mtx_lock(&(sx)->sx_mtx)
#define sx_xunlock(sx)          mtx_unlock(&(sx)->sx_mtx)
#define sx_sunlock(sx)          mtx_unlock(&(sx)->sx_mtx)
#define sx_assert(sx, what)     mtx_assert(&(sx)->sx_mtx, what)
#define sx_xlocked(sx)          mtx_owned(&(sx)->sx_mtx)
struct cv { const char *cv_description; };
#define cv_init(cv, desc)       ((cv)->cv_description = (desc))
#define cv_destroy(cv)          do { } while (0)
#define cv_signal(cv)           bsd_wakeup(cv)
#define cv_broadcast(cv)        bsd_wakeup(cv)
#define cv_wait(cv, mtx)        ((void)bsd_sleep((cv), (mtx), 1))
#define cv_timedwait(cv, mtx, timo) bsd_sleep((cv), (mtx), timo)
/* the network epoch: nothing to protect against */
struct epoch_tracker { int et_dummy; };
#define NET_EPOCH_ENTER(et)     ((void)&(et))
#define NET_EPOCH_EXIT(et)      ((void)&(et))
#define NET_EPOCH_ASSERT()      do { } while (0)
#define NET_EPOCH_WAIT()        do { } while (0)
#define NET_EPOCH_CALL(f, c)    (f)(c)
#define epoch_enter_preempt(e, et) ((void)&(et))
#define epoch_exit_preempt(e, et)  ((void)&(et))

/* ------------------------------------------------------------------ malloc */
struct malloc_type { const char *ks_shortdesc; };
#define MALLOC_DEFINE(type, shortdesc, longdesc) struct malloc_type type[1] = { { shortdesc } }
#define MALLOC_DECLARE(type)    extern struct malloc_type type[1]
MALLOC_DECLARE(M_DEVBUF);
MALLOC_DECLARE(M_TEMP);
MALLOC_DECLARE(M_IFADDR);
MALLOC_DECLARE(M_IFMADDR);
#define M_NOWAIT        0x0001
#define M_WAITOK        0x0002
#define M_ZERO          0x0100
#define M_NOVM          0x0200
#define M_USE_RESERVE   0x0400
#define M_NODUMP        0x0800
/* port_alloc()/port_free(). M_WAITOK cannot wait: without memory it stops
 * the driver (port_panic()), as its callers do not expect NULL */
void *bsd_malloc(size_t size, struct malloc_type *type, int flags);
void bsd_free(void *p, struct malloc_type *type);
void *bsd_realloc(void *p, size_t size, struct malloc_type *type, int flags);
#define mallocarray(n, sz, type, flags) bsd_malloc((size_t)(n) * (sz), type, flags)
#define reallocf(p, sz, type, flags)    bsd_realloc(p, sz, type, flags)
#define zfree(p, type)                  bsd_free(p, type)
/* memory the card can reach: port_dma_alloc(); it is never given back */
void *contigmalloc(unsigned long size, struct malloc_type *type, int flags,
    vm_paddr_t low, vm_paddr_t high, unsigned long alignment, vm_paddr_t boundary);
#define contigfree(p, size, type)       bsd_dma_free(p)
/* the physical address of a byte in memory from bsd_dma_alloc(); 0 if it is not */
vm_paddr_t bsd_vtophys(const void *p);
/* port_dma_alloc(), remembered for bsd_vtophys(); a freed piece is used
 * again for the next request of its size (it cannot be given back) */
void *bsd_dma_alloc(size_t size, uint32_t *phys);
void bsd_dma_free(void *p);

/* ------------------------------------------------------------------ callout */
struct callout {
    TAILQ_ENTRY(callout) c_link;
    int c_time;                     /* the tick it is due at */
    void (*c_func)(void *);
    void *c_arg;
    struct mtx *c_lock;             /* held around c_func */
    int c_flags;                    /* CALLOUT_ACTIVE, CALLOUT_RETURNUNLOCKED */
    int c_iflags;                   /* CALLOUT_PENDING */
};
#define CALLOUT_ACTIVE          0x0002
#define CALLOUT_PENDING         0x0004
#define CALLOUT_MPSAFE          0x0008
#define CALLOUT_RETURNUNLOCKED  0x0010
void callout_init(struct callout *, int mpsafe);
void callout_init_mtx(struct callout *, struct mtx *, int flags);
#define callout_init_rw(c, rw, flags) callout_init_mtx(c, &(rw)->rw_mtx, flags)
int callout_reset(struct callout *, int to_ticks, void (*)(void *), void *);
int callout_schedule(struct callout *, int to_ticks);
int callout_stop(struct callout *);
#define callout_drain(c)        callout_stop(c)     /* no handler can be running */
#define callout_async_drain(c, d) callout_stop(c)
#define callout_pending(c)      ((c)->c_iflags & CALLOUT_PENDING)
#define callout_active(c)       ((c)->c_flags & CALLOUT_ACTIVE)
#define callout_deactivate(c)   ((c)->c_flags &= ~CALLOUT_ACTIVE)
#define callout_reset_sbt(c, sbt, pr, fn, arg, flags) \
    callout_reset(c, (int)howmany((sbt), SBT_1S / hz), fn, arg)
#define callout_reset_curcpu(c, t, fn, arg) callout_reset(c, t, fn, arg)
#define callout_reset_on(c, t, fn, arg, cpu) callout_reset(c, t, fn, arg)

/* ------------------------------------------------------------------ taskqueue */
typedef void task_fn_t(void *context, int pending);
struct task {
    STAILQ_ENTRY(task) ta_link;
    uint16_t ta_pending;
    uint8_t ta_priority;
    uint8_t ta_flags;
    task_fn_t *ta_func;
    void *ta_context;
};
struct taskqueue;
struct timeout_task {
    struct taskqueue *q;
    struct task t;
    struct callout c;
    int f;
};
typedef void (*taskqueue_enqueue_fn)(void *context);
#define TASK_INIT(task, priority, func, context) do { \
    (task)->ta_pending = 0; (task)->ta_priority = (priority); (task)->ta_flags = 0; \
    (task)->ta_func = (func); (task)->ta_context = (context); } while (0)
#define NET_TASK_INIT(task, priority, func, context) TASK_INIT(task, priority, func, context)
#define TASK_INITIALIZER(priority, func, context) \
    { .ta_priority = (priority), .ta_func = (func), .ta_context = (context) }
void bsd_timeout_task_init(struct taskqueue *, struct timeout_task *, int pri, task_fn_t *, void *);
#define TIMEOUT_TASK_INIT(queue, tt, pri, func, ctx) bsd_timeout_task_init(queue, tt, pri, func, ctx)
struct taskqueue *taskqueue_create(const char *name, int mflags, taskqueue_enqueue_fn, void *context);
#define taskqueue_create_fast taskqueue_create
int taskqueue_start_threads(struct taskqueue **, int count, int pri, const char *name, ...);
void taskqueue_free(struct taskqueue *);
int taskqueue_enqueue(struct taskqueue *, struct task *);
int taskqueue_enqueue_timeout(struct taskqueue *, struct timeout_task *, int ticks);
int taskqueue_cancel(struct taskqueue *, struct task *, u_int *pendp);
int taskqueue_cancel_timeout(struct taskqueue *, struct timeout_task *, u_int *pendp);
void taskqueue_drain(struct taskqueue *, struct task *);        /* runs it now if it is pending */
void taskqueue_drain_timeout(struct taskqueue *, struct timeout_task *);
void taskqueue_drain_all(struct taskqueue *);
void taskqueue_quiesce(struct taskqueue *);
void taskqueue_block(struct taskqueue *);
void taskqueue_unblock(struct taskqueue *);
void taskqueue_thread_enqueue(void *context);
extern struct taskqueue *taskqueue_thread, *taskqueue_swi, *taskqueue_fast;
#define TASKQUEUE_DECLARE(name) extern struct taskqueue *taskqueue_##name

/* kernel threads: there are none. kproc_create/kthread_add fail */
#define kproc_create(...)   (ENOSYS)    /* STUB: no threads */
#define kthread_add(...)    (ENOSYS)    /* STUB: no threads */
#define kproc_exit(x)       do { } while (0)
#define kthread_exit()      do { } while (0)

/* ------------------------------------------------------------------ SYSINIT, modules, linker sets
 * There is no loader. Each of these leaves a global with a name made from
 * its arguments; the Wi-Fi driver's bsd_net80211_init() (wifi/full/bsd/
 * bsd_init.c) names them one by one, in the order the kernel would have run
 * them. Its build fails if a file leaves one that bsd_init.c does not name. */
enum sysinit_sub_id {
    SI_SUB_DUMMY = 0, SI_SUB_KLD = 0x2000000, SI_SUB_DRIVERS = 0x3100000,
    SI_SUB_CONFIGURE = 0x3800000, SI_SUB_PSEUDO = 0x7000000,
    SI_SUB_PROTO_IF = 0x8400000, SI_SUB_PROTO_DOMAIN = 0x8800000, SI_SUB_LAST = 0xfffffff
};
enum sysinit_elem_order {
    SI_ORDER_FIRST = 0, SI_ORDER_SECOND = 1, SI_ORDER_THIRD = 2, SI_ORDER_FOURTH = 3,
    SI_ORDER_MIDDLE = 0x1000000, SI_ORDER_ANY = 0xfffffff
};
#define SYSINIT(uniq, sub, order, func, ident) \
    void bsd_sysinit_##uniq(void); \
    void bsd_sysinit_##uniq(void) { ((void (*)(const void *))(func))((const void *)(uintptr_t)(ident)); } \
    struct bsd_hack_sysinit_##uniq
#define SYSUNINIT(uniq, sub, order, func, ident) \
    void bsd_sysuninit_##uniq(void); \
    void bsd_sysuninit_##uniq(void) { ((void (*)(const void *))(func))((const void *)(uintptr_t)(ident)); } \
    struct bsd_hack_sysuninit_##uniq
#define C_SYSINIT(uniq, sub, order, func, ident) SYSINIT(uniq, sub, order, func, ident)
#define C_SYSUNINIT(uniq, sub, order, func, ident) SYSUNINIT(uniq, sub, order, func, ident)

struct module;
typedef struct module *module_t;
typedef int (*modeventhand_t)(module_t, int, void *);
typedef struct moduledata {
    const char *name;
    modeventhand_t evhand;
    void *priv;
} moduledata_t;
enum { MOD_LOAD, MOD_UNLOAD, MOD_SHUTDOWN, MOD_QUIESCE };
#define DECLARE_MODULE(name, data, sub, order) \
    extern moduledata_t * const bsd_module_##name; \
    moduledata_t * const bsd_module_##name = &data
#define DEV_MODULE(name, evh, arg) \
    static moduledata_t name##_mod = { #name, evh, arg }; \
    DECLARE_MODULE(name, name##_mod, SI_SUB_DRIVERS, SI_ORDER_MIDDLE)
#define MODULE_VERSION(module, version) struct bsd_hack_modversion_##module
#define MODULE_DEPEND(module, mdepend, vmin, vpref, vmax) struct bsd_hack_moddepend_##module##_##mdepend
#define MODULE_PNP_INFO(...)

#define BSD_SET_ENTRY(set, sym) \
    extern const void * const bsd_set_##set##_sym_##sym; \
    const void * const bsd_set_##set##_sym_##sym = &(sym)
#define TEXT_SET(set, sym)      BSD_SET_ENTRY(set, sym)
#define DATA_SET(set, sym)      BSD_SET_ENTRY(set, sym)
#define SET_DECLARE(set, ptype) extern ptype *bsd_setlist_##set[]     /* bsd_init.c fills them */
#define SET_FOREACH(pvar, set)  for (pvar = bsd_setlist_##set; *pvar != NULL; pvar++)

/* STUB: no tunables from a loader: the variables keep their defaults */
#define TUNABLE_INT(path, var)          struct bsd_hack_tunable
#define TUNABLE_LONG(path, var)         struct bsd_hack_tunable
#define TUNABLE_STR(path, var, size)    struct bsd_hack_tunable
#define TUNABLE_INT_FETCH(path, var)    0
#define TUNABLE_STR_FETCH(path, var, size) 0
#define kern_getenv(name)               ((char *)NULL)      /* STUB: no kernel environment */
#define freeenv(p)                      do { } while (0)
/* device hints ("hint.ath.0.btcoex_profile" ...): what bsd_hint_set() was
 * given, for any device and unit; ENOENT for the rest */
int resource_int_value(const char *name, int unit, const char *res, int *valp);
int resource_string_value(const char *name, int unit, const char *res, const char **valp);

/* STUB: eventhandler(9): nothing can register, nothing is invoked */
typedef void *eventhandler_tag;
#define EVENTHANDLER_DECLARE(name, type) struct bsd_hack_eventhandler_##name
#define EVENTHANDLER_REGISTER(name, func, arg, pri) ((eventhandler_tag)0)
#define EVENTHANDLER_DEREGISTER(name, tag) do { } while (0)
#define EVENTHANDLER_INVOKE(name, ...)  do { } while (0)
#define EVENTHANDLER_PRI_ANY 10000

/* ------------------------------------------------------------------ sysctl
 * STUB: the tree does not exist: declarations are nothing, the handlers stay
 * unreachable. sysctl_handle_int() works, for a caller that makes a request
 * by hand. */
struct sysctl_oid;
struct sysctl_oid_list;
struct sysctl_ctx_list { int ctx_dummy; };
struct sysctl_req {
    void *oldptr; size_t oldlen; size_t oldidx;
    const void *newptr; size_t newlen; size_t newidx;
};
#define SYSCTL_HANDLER_ARGS struct sysctl_oid *oidp, void *arg1, intmax_t arg2, struct sysctl_req *req
int sysctl_handle_int(SYSCTL_HANDLER_ARGS);
int sysctl_handle_string(SYSCTL_HANDLER_ARGS);
int sysctl_handle_opaque(SYSCTL_HANDLER_ARGS);
#define sysctl_handle_long sysctl_handle_opaque
#define sysctl_handle_64 sysctl_handle_opaque
#define sysctl_wire_old_buffer(req, len) 0
int bsd_sysctl_out(struct sysctl_req *, const void *, size_t);
#define SYSCTL_OUT(r, p, l)     bsd_sysctl_out(r, p, l)
#define SYSCTL_OUT_STR(r, p)    bsd_sysctl_out(r, p, strlen(p) + 1)
#define SYSCTL_IN(r, p, l)      ((r)->newptr == NULL ? 0 : (memcpy(p, (r)->newptr, l), 0))
#define sysctl_ctx_init(ctx)    0
#define sysctl_ctx_free(ctx)    0
#define SYSCTL_DECL(name)       struct bsd_hack_sysctl
#define SYSCTL_NODE(...)        struct bsd_hack_sysctl
#define SYSCTL_INT(...)         struct bsd_hack_sysctl
#define SYSCTL_UINT(...)        struct bsd_hack_sysctl
#define SYSCTL_LONG(...)        struct bsd_hack_sysctl
#define SYSCTL_QUAD(...)        struct bsd_hack_sysctl
#define SYSCTL_U64(...)         struct bsd_hack_sysctl
#define SYSCTL_STRING(...)      struct bsd_hack_sysctl
#define SYSCTL_PROC(...)        struct bsd_hack_sysctl
#define SYSCTL_STRUCT(...)      struct bsd_hack_sysctl
#define SYSCTL_OPAQUE(...)      struct bsd_hack_sysctl
#define SYSCTL_BOOL(...)        struct bsd_hack_sysctl
#define SYSCTL_ADD_NODE(...)    ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_PROC(...)    ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_INT(...)     ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_UINT(...)    ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_LONG(...)    ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_QUAD(...)    ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_U64(...)     ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_UQUAD(...)   ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_STRING(...)  ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_OPAQUE(...)  ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_STRUCT(...)  ((struct sysctl_oid *)NULL)
#define SYSCTL_ADD_BOOL(...)    ((struct sysctl_oid *)NULL)
#define SYSCTL_CHILDREN(oid)    ((struct sysctl_oid_list *)NULL)
#define SYSCTL_STATIC_CHILDREN(name) ((struct sysctl_oid_list *)NULL)
#define OID_AUTO (-1)
#define CTL_KERN 1
#define CTL_NET 4
#define CTL_HW 6
#define CTLTYPE_NODE 1
#define CTLTYPE_INT 2
#define CTLTYPE_STRING 3
#define CTLTYPE_S64 4
#define CTLTYPE_OPAQUE 5
#define CTLTYPE_STRUCT CTLTYPE_OPAQUE
#define CTLTYPE_UINT 6
#define CTLTYPE_LONG 7
#define CTLTYPE_ULONG 8
#define CTLTYPE_U64 9
#define CTLFLAG_RD 0x80000000
#define CTLFLAG_WR 0x40000000
#define CTLFLAG_RW (CTLFLAG_RD | CTLFLAG_WR)
#define CTLFLAG_ANYBODY 0x10000000
#define CTLFLAG_SECURE 0x08000000
#define CTLFLAG_PRISON 0x04000000
#define CTLFLAG_DYN 0x02000000
#define CTLFLAG_SKIP 0x01000000
#define CTLFLAG_TUN 0x00080000
#define CTLFLAG_RDTUN (CTLFLAG_RD | CTLFLAG_TUN)
#define CTLFLAG_RWTUN (CTLFLAG_RW | CTLFLAG_TUN)
#define CTLFLAG_MPSAFE 0x00040000
#define CTLFLAG_VNET 0x00020000
#define CTLFLAG_NEEDGIANT 0x00000800
#define CTLFLAG_STATS 0x00002000
#define CTLFLAG_NOFETCH 0x00001000

/* sbuf(9): used only to print sysctl values that nothing reads */
struct sbuf { int s_dummy; };
#define sbuf_new_for_sysctl(s, buf, len, req) ((struct sbuf *)NULL)     /* STUB: no sbuf */
#define sbuf_printf(s, ...)     0
#define sbuf_clear_flags(s, f)  do { } while (0)
#define sbuf_finish(s)          0
#define sbuf_delete(s)          do { } while (0)
#define SBUF_INCLUDENUL 0

/* STUB: ktr(9), alq(9), ddb(4): nothing */
#define CTR0(m, f)                          do { } while (0)
#define CTR1(m, f, a)                       do { } while (0)
#define CTR2(m, f, a, b)                    do { } while (0)
#define CTR3(m, f, a, b, c)                 do { } while (0)
#define CTR4(m, f, a, b, c, d)              do { } while (0)
#define CTR5(m, f, a, b, c, d, e)           do { } while (0)
#define CTR6(m, f, a, b, c, d, e, g)        do { } while (0)
#define KTR_DEV 0
#define KTR_NET 0

/* firmware(9): there is none */
struct firmware { const char *name; const void *data; size_t datasize; unsigned int version; };
#define firmware_get(name)      ((const struct firmware *)NULL)     /* STUB: no firmware files */
#define firmware_put(fw, flags) do { } while (0)
#define FIRMWARE_UNLOAD 1

/* ------------------------------------------------------------------ device, bus_space, bus_dma */
struct bsd_device {
    const char *dv_name;        /* "ath" */
    int dv_unit;
    char dv_nameunit[16];       /* "ath0" */
    void *dv_softc;
};
/* what port_dma_alloc() and the hooks are given: there is one card */
extern void *bsd_os;
typedef struct bsd_device *device_t;
#define device_get_softc(dev)       ((dev)->dv_softc)
#define device_get_nameunit(dev)    ((const char *)(dev)->dv_nameunit)
#define device_get_name(dev)        ((dev)->dv_name)
#define device_get_unit(dev)        ((dev)->dv_unit)
#define device_set_desc(dev, d)     do { } while (0)
#define device_get_sysctl_ctx(dev)  ((struct sysctl_ctx_list *)NULL)
#define device_get_sysctl_tree(dev) ((struct sysctl_oid *)NULL)
#define device_is_attached(dev)     1
#define bus_child_present(dev)      1
int device_printf(device_t, const char *, ...) __printflike(2, 3);

struct resource;
typedef void *bus_space_tag_t;      /* the HAL's HAL_BUS_TAG */
typedef void *bus_space_handle_t;   /* the HAL's HAL_BUS_HANDLE: where the registers are mapped */
typedef uint32_t bus_addr_t;        /* what the card is told: a 32-bit physical address */
typedef size_t bus_size_t;
#define BUS_SPACE_MAXADDR_32BIT 0xffffffffU
#define BUS_SPACE_MAXADDR       0xffffffffU
#define BUS_SPACE_MAXSIZE_32BIT 0xffffffffU
#define BUS_SPACE_MAXSIZE       0xffffffffU
#define BUS_SPACE_UNRESTRICTED  (~0)
#define BUS_DMA_WAITOK      0x00
#define BUS_DMA_NOWAIT      0x01
#define BUS_DMA_ALLOCNOW    0x02
#define BUS_DMA_COHERENT    0x04
#define BUS_DMA_ZERO        0x08
#define BUS_DMASYNC_PREREAD     1
#define BUS_DMASYNC_POSTREAD    2
#define BUS_DMASYNC_PREWRITE    4
#define BUS_DMASYNC_POSTWRITE   8
typedef struct bus_dma_segment { bus_addr_t ds_addr; bus_size_t ds_len; } bus_dma_segment_t;
struct bus_dma_tag;
struct bus_dmamap;
typedef struct bus_dma_tag *bus_dma_tag_t;
typedef struct bus_dmamap *bus_dmamap_t;
typedef void bus_dmamap_callback_t(void *, bus_dma_segment_t *, int, int);
typedef void bus_dma_lock_t(void *, int);
struct mbuf;
int bus_dma_tag_create(bus_dma_tag_t parent, bus_size_t alignment, bus_addr_t boundary,
    bus_addr_t lowaddr, bus_addr_t highaddr, void *filter, void *filterarg,
    bus_size_t maxsize, int nsegments, bus_size_t maxsegsz, int flags,
    bus_dma_lock_t *lockfunc, void *lockfuncarg, bus_dma_tag_t *dmat);
int bus_dma_tag_destroy(bus_dma_tag_t);
#define bus_get_dma_tag(dev)    ((bus_dma_tag_t)NULL)
int bus_dmamap_create(bus_dma_tag_t, int flags, bus_dmamap_t *);
int bus_dmamap_destroy(bus_dma_tag_t, bus_dmamap_t);
/* memory from port_dma_alloc(), for the whole size; never given back */
int bus_dmamem_alloc(bus_dma_tag_t, void **vaddr, int flags, bus_dmamap_t *);
void bus_dmamem_free(bus_dma_tag_t, void *vaddr, bus_dmamap_t);
/* buf must be bus_dmamem_alloc'ed memory or inside an mbuf: the callback
 * gets one segment */
int bus_dmamap_load(bus_dma_tag_t, bus_dmamap_t, void *buf, bus_size_t buflen,
    bus_dmamap_callback_t *, void *arg, int flags);
/* one segment for each mbuf of the chain that has data */
int bus_dmamap_load_mbuf_sg(bus_dma_tag_t, bus_dmamap_t, struct mbuf *,
    bus_dma_segment_t *segs, int *nsegs, int flags);
#define bus_dmamap_unload(tag, map)     do { } while (0)
#define bus_dmamap_sync(tag, map, op)   do { } while (0)
#define busdma_lock_mutex               ((bus_dma_lock_t *)NULL)

#ifdef BSD_NEWBUS
#include "bsd_newbus.h"
#endif

#include "bsd_mbuf.h"
#include "bsd_net.h"
#include "bsd_hooks.h"

#endif
