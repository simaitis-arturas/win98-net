/* bsd_libc.c - the C library the imported code expects from the kernel:
 * memory and string functions, the kernel's printf (with its %b and %D),
 * the log, panic. In the Windows 98 driver there is no C library under
 * this; a host test (-DPORT_HAVE_LIBC) uses its own mem* and str*. */
#include "bsd_compat.h"
#include "port.h"

#ifndef PORT_HAVE_LIBC
#ifdef BSD_BASE_IS_AH_OSDEP
/* memcpy is the Wi-Fi driver's port/ah_port.c's */
#else
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;

    while (n--)
        *a++ = *b++;
    return d;
}
#endif
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;

    if (a == b || n == 0)
        return d;
    if (a < b) {
        while (n--)
            *a++ = *b++;
    } else {
        a += n;
        b += n;
        while (n--)
            *--a = *--b;
    }
    return d;
}

/* memset is not here: the Windows 98 miniport (win98/w98ath.c, w98alc.c) has
 * it, for this (the compiler calls it by itself) */

int memcmp(const void *a, const void *b, size_t n)
{
#ifdef BSD_BASE_IS_AH_OSDEP
    return port_memcmp(a, b, n);
#else
    const unsigned char *x = a, *y = b;

    for (; n--; x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
#endif
}

size_t strlen(const char *s)
{
    const char *p = s;

    while (*p)
        p++;
    return (size_t)(p - s);
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b)
            return (unsigned char)*a - (unsigned char)*b;
        if (!*a)
            break;
    }
    return 0;
}

size_t strlcpy(char *d, const char *s, size_t size)
{
    size_t n = strlen(s);

    if (size) {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(d, s, c);
        d[c] = 0;
    }
    return n;
}

size_t strlcat(char *d, const char *s, size_t size)
{
    size_t have = 0;

    while (have < size && d[have])
        have++;
    if (have == size)
        return size + strlen(s);
    return have + strlcpy(d + have, s, size - have);
}

char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;

    for (; i < n && s[i]; i++)
        d[i] = s[i];
    for (; i < n; i++)
        d[i] = 0;
    return d;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)(uintptr_t)s;
        if (!*s)
            return NULL;
    }
}
#endif

int copyinstr(const void *uaddr, void *kaddr, size_t len, size_t *done)
{
    const char *s = uaddr;
    char *d = kaddr;
    size_t i;

    for (i = 0; i < len; i++) {
        d[i] = s[i];
        if (!s[i]) {
            if (done)
                *done = i + 1;
            return 0;
        }
    }
    if (done)
        *done = len;
    return ENAMETOOLONG;
}

/* ---- the kernel's printf: FreeBSD's sys/kern/subr_prf.c is the model for
 * what is understood: flags - + space 0 #, width and precision (also *),
 * hh h l ll j z t q, d i u x X o p c s %, and the kernel's own
 *   %b   an integer, then a string: the base as a character (\10, \20),
 *        then names of bits, each after its bit number (1 = the lowest)
 *   %D   a pointer to bytes, then a separator string: the bytes in hex;
 *        the width is the number of bytes (%6D is a MAC address) */
struct out {
    char *buf;
    size_t size, n;         /* n: characters that a big enough buffer would hold */
};

static void put(struct out *o, char c)
{
    if (o->n + 1 < o->size)
        o->buf[o->n] = c;
    o->n++;
}

static int number(char *end, uintmax_t v, unsigned base, int upper)
{
    static const char lo[] = "0123456789abcdef", up[] = "0123456789ABCDEF";
    int n = 0;

    do {
        *--end = (upper ? up : lo)[v % base];
        v /= base;
        n++;
    } while (v);
    return n;
}

int bsd_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct out o = { buf, size, 0 };
    char tmp[24];

    for (; *fmt; fmt++) {
        int left = 0, plus = 0, space = 0, zero = 0, alt = 0, width = 0, prec = -1, len = 0;
        int neg = 0, upper = 0, n, pad;
        unsigned base = 10;
        uintmax_t v = 0;
        const char *s;
        char c, sign = 0;

        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        for (fmt++;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == ' ') space = 1;
            else if (*fmt == '0') zero = 1;
            else if (*fmt == '#') alt = 1;
            else break;
        }
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            fmt++;
        } else
            for (; *fmt >= '0' && *fmt <= '9'; fmt++)
                width = width * 10 + (*fmt - '0');
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            } else
                for (; *fmt >= '0' && *fmt <= '9'; fmt++)
                    prec = prec * 10 + (*fmt - '0');
        }
        /* the length: 1 l, 2 ll/q, 3 j, 4 z/t, -1 h, -2 hh */
        for (;; fmt++) {
            if (*fmt == 'l') len = len == 1 ? 2 : 1;
            else if (*fmt == 'q') len = 2;
            else if (*fmt == 'j') len = 3;
            else if (*fmt == 'z' || *fmt == 't') len = 4;
            else if (*fmt == 'h') len = len == -1 ? -2 : -1;
            else break;
        }
        c = *fmt;
        switch (c) {
        case 0:
            fmt--;                  /* a '%' at the end */
            continue;
        case '%':
            put(&o, '%');
            continue;
        case 'c':
            tmp[0] = (char)va_arg(ap, int);
            s = tmp;
            n = 1;
            goto string;
        case 's':
            s = va_arg(ap, const char *);
            if (s == NULL)
                s = "(null)";
            for (n = 0; s[n] && (prec < 0 || n < prec); n++)
                ;
        string:
            pad = width - n;
            if (!left)
                for (; pad > 0; pad--)
                    put(&o, ' ');
            for (; n > 0; n--)
                put(&o, *s++);
            for (; pad > 0; pad--)
                put(&o, ' ');
            continue;
        case 'D': {
            const unsigned char *p = va_arg(ap, const unsigned char *);
            const char *sep = va_arg(ap, const char *);
            int i;

            if (width == 0)
                width = 16;
            for (i = 0; i < width; i++) {
                const char *q;
                if (i)
                    for (q = sep; *q; q++)
                        put(&o, *q);
                put(&o, "0123456789abcdef"[p[i] >> 4]);
                put(&o, "0123456789abcdef"[p[i] & 15]);
            }
            continue;
        }
        case 'b': {
            unsigned bits = va_arg(ap, unsigned);
            const char *names = va_arg(ap, const char *);
            int any = 0, bit;

            base = (unsigned char)*names++;
            if (base != 8 && base != 10 && base != 16)
                base = 16;
            n = number(tmp + sizeof(tmp), bits, base, 0);
            if (base == 16) {
                put(&o, '0');
                put(&o, 'x');
            } else if (base == 8)
                put(&o, '0');
            for (s = tmp + sizeof(tmp) - n; n > 0; n--)
                put(&o, *s++);
            while ((bit = (unsigned char)*names++) != 0) {
                if (bit <= 32 && (bits & (1U << (bit - 1)))) {
                    put(&o, any ? ',' : '<');
                    any = 1;
                    for (; (unsigned char)*names > 32; names++)
                        put(&o, *names);
                } else
                    for (; (unsigned char)*names > 32; names++)
                        ;
            }
            if (any)
                put(&o, '>');
            continue;
        }
        case 'd':
        case 'i': {
            intmax_t sv;

            if (len == 1) sv = va_arg(ap, long);
            else if (len == 2) sv = va_arg(ap, long long);
            else if (len == 3) sv = va_arg(ap, intmax_t);
            else if (len == 4) sv = va_arg(ap, ssize_t);
            else if (len == -1) sv = (short)va_arg(ap, int);
            else if (len == -2) sv = (signed char)va_arg(ap, int);
            else sv = va_arg(ap, int);
            neg = sv < 0;
            v = neg ? 0 - (uintmax_t)sv : (uintmax_t)sv;
            break;
        }
        case 'p':
            v = (uintptr_t)va_arg(ap, void *);
            base = 16;
            alt = 1;
            break;
        case 'X':
            upper = 1;
            /* fall through */
        case 'x':
        case 'o':
        case 'u':
            base = c == 'o' ? 8 : c == 'u' ? 10 : 16;
            if (len == 1) v = va_arg(ap, unsigned long);
            else if (len == 2) v = va_arg(ap, unsigned long long);
            else if (len == 3) v = va_arg(ap, uintmax_t);
            else if (len == 4) v = va_arg(ap, size_t);
            else if (len == -1) v = (unsigned short)va_arg(ap, unsigned);
            else if (len == -2) v = (unsigned char)va_arg(ap, unsigned);
            else v = va_arg(ap, unsigned);
            break;
        default:                    /* not known: shown as it is */
            put(&o, '%');
            put(&o, c);
            continue;
        }
        /* a number: sign, prefix, zeros, digits */
        n = number(tmp + sizeof(tmp), v, base, upper);
        s = tmp + sizeof(tmp) - n;
        if (neg) sign = '-';
        else if (plus && (c == 'd' || c == 'i')) sign = '+';
        else if (space && (c == 'd' || c == 'i')) sign = ' ';
        {
            int prefix = (alt && base == 16 && (v || c == 'p')) ? 2 : (alt && base == 8) ? 1 : 0;
            int zeros = prec > n ? prec - n : 0;

            pad = width - n - zeros - prefix - (sign ? 1 : 0);
            if (zero && !left && prec < 0 && pad > 0) {
                zeros += pad;
                pad = 0;
            }
            if (!left)
                for (; pad > 0; pad--)
                    put(&o, ' ');
            if (sign)
                put(&o, sign);
            if (prefix) {
                put(&o, '0');
                if (prefix == 2)
                    put(&o, upper ? 'X' : 'x');
            }
            for (; zeros > 0; zeros--)
                put(&o, '0');
            for (; n > 0; n--)
                put(&o, *s++);
            for (; pad > 0; pad--)
                put(&o, ' ');
        }
    }
    if (size)
        buf[o.n < size ? o.n : size - 1] = 0;
    return (int)o.n;
}

int bsd_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = bsd_vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int bsd_sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = bsd_vsnprintf(buf, 0x7fffffff, fmt, ap);
    va_end(ap);
    return n;
}

/* The log: the text is made here (port_log()'s side need not know %b, %D,
 * %j) and handed over as "%s". One line buffer: nothing runs beside us. */
static char logline[512];

static void log_text(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    port_log(fmt, ap);
    va_end(ap);
}

int bsd_vprintf(const char *fmt, va_list ap)
{
    int n = bsd_vsnprintf(logline, sizeof(logline), fmt, ap);

    log_text("%s", logline);
    return n;
}

int bsd_printf(const char *fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = bsd_vprintf(fmt, ap);
    va_end(ap);
    return n;
}

void bsd_log(int level, const char *fmt, ...)
{
    va_list ap;

    (void)level;
    va_start(ap, fmt);
    bsd_vprintf(fmt, ap);
    va_end(ap);
}

void bsd_panic(const char *fmt, ...)
{
    static char why[160];
    va_list ap;

    va_start(ap, fmt);
    bsd_vsnprintf(why, sizeof(why), fmt, ap);
    va_end(ap);
    port_panic(why);
    for (;;)                        /* port_panic() does not return */
        ;
}

void bsd_hexdump(const void *p, int length, const char *prefix, int flags)
{
    const unsigned char *b = p;
    int i, cols = (flags & HD_COLUMN_MASK) ? (flags & HD_COLUMN_MASK) : 16;

    for (i = 0; i < length; i += cols) {
        int j, n = 0;

        n += bsd_snprintf(logline + n, sizeof(logline) - (size_t)n, "%s%04x ", prefix ? prefix : "", (unsigned)i);
        for (j = i; j < i + cols && j < length && n < (int)sizeof(logline) - 4; j++)
            n += bsd_snprintf(logline + n, sizeof(logline) - (size_t)n, " %02x", b[j]);
        log_text("%s\n", logline);
    }
}
