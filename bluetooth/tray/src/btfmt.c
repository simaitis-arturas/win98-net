/* btfmt.c - text for the log and the status line (see bt.h). The programs
 * have no C runtime, and the tests must print the same as Windows does, so
 * the little formatting needed is done here. */
#include "bt.h"

static void put(char *out, unsigned max, unsigned *n, char c)
{
    if (*n + 1 < max)
        out[(*n)++] = c;
}

static void put_num(char *out, unsigned max, unsigned *n, unsigned v, unsigned base, unsigned width, char pad)
{
    static const char digits[] = "0123456789abcdef";
    char t[12];
    unsigned k = 0;
    do {
        t[k++] = digits[v % base];
        v /= base;
    } while (v && k < sizeof(t));
    while (width > k) {
        put(out, max, n, pad);
        width--;
    }
    while (k)
        put(out, max, n, t[--k]);
}

unsigned bt_vfmt(char *out, unsigned max, const char *fmt, va_list ap)
{
    unsigned n = 0;
    if (max == 0)
        return 0;
    for (; *fmt; fmt++) {
        unsigned width = 0;
        char pad = ' ';
        if (*fmt != '%') {
            put(out, max, &n, *fmt);
            continue;
        }
        fmt++;
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (unsigned)(*fmt++ - '0');
        switch (*fmt) {
        case 's': {
            const char *t = va_arg(ap, const char *);
            for (; t && *t; t++)
                put(out, max, &n, *t);
            break;
        }
        case 'd': {
            int v = va_arg(ap, int);
            unsigned u = (unsigned)v;
            if (v < 0) {
                put(out, max, &n, '-');
                u = 0u - u;
            }
            put_num(out, max, &n, u, 10, width, pad);
            break;
        }
        case 'u':
            put_num(out, max, &n, va_arg(ap, unsigned), 10, width, pad);
            break;
        case 'x':
            put_num(out, max, &n, va_arg(ap, unsigned), 16, width, pad);
            break;
        case 'a': {
            char t[20];
            unsigned k;
            hci_addr_text(va_arg(ap, const u8 *), t);
            for (k = 0; t[k]; k++)
                put(out, max, &n, t[k]);
            break;
        }
        case 'h': {
            const u8 *p = va_arg(ap, const u8 *);
            unsigned len = va_arg(ap, unsigned), k;
            for (k = 0; k < len && k < 40; k++) {
                if (k)
                    put(out, max, &n, ' ');
                put_num(out, max, &n, p[k], 16, 2, '0');
            }
            if (k < len) {
                put(out, max, &n, '.');
                put(out, max, &n, '.');
            }
            break;
        }
        case 0:
            fmt--;
            break;
        default:
            put(out, max, &n, *fmt);
        }
    }
    out[n] = 0;
    return n;
}

unsigned bt_fmt(char *out, unsigned max, const char *fmt, ...)
{
    va_list ap;
    unsigned n;
    va_start(ap, fmt);
    n = bt_vfmt(out, max, fmt, ap);
    va_end(ap);
    return n;
}

void bt_logf(struct bt_stack *s, const char *fmt, ...)
{
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    bt_vfmt(line, sizeof(line), fmt, ap);
    va_end(ap);
    s->ops.log(s->ops.ctx, line);
}

void bt_notify(struct bt_stack *s, unsigned what)
{
    s->ops.notify(s->ops.ctx, what);
}

void bt_set_status(struct bt_stack *s, int state, const char *fmt, ...)
{
    va_list ap;
    s->state = state;
    va_start(ap, fmt);
    bt_vfmt(s->status, sizeof(s->status), fmt, ap);
    va_end(ap);
    bt_logf(s, "status %d: %s", state, s->status);
    bt_notify(s, BT_N_STATUS);
}

void bt_set_status_quiet(struct bt_stack *s, int state, const char *fmt, ...)
{
    va_list ap;
    s->state = state;
    va_start(ap, fmt);
    bt_vfmt(s->status, sizeof(s->status), fmt, ap);
    va_end(ap);
    bt_notify(s, BT_N_STATUS);
}

u32 bt_after(const struct bt_stack *s, u32 ms)
{
    u32 t = s->now + ms;
    return t ? t : 1;
}

int bt_due(const struct bt_stack *s, u32 deadline)
{
    return deadline != 0 && (int)(s->now - deadline) >= 0;
}
