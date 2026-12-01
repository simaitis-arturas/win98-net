/* hidparse.c - see hidparse.h */
#include "hidparse.h"

#define MAX_DEPTH   16              /* collections inside collections */
#define MAX_PUSH    4               /* saved global states */

/* the global items: they stay until changed */
struct globals {
    u32 page;
    int lmin, lmax;
    u32 size, count;
    u8 id;
};

/* the local items: they belong to the next main item only */
struct locals {
    u8 n;
    u8 have_min;
    u32 min;
    struct hid_range r[HID_MAX_RANGES];
    u8 over;                        /* more usages than we keep */
};

const u8 hid_boot_desc[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,     /* keyboard, report 1 */
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,                 /* 8 modifier bits */
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                 /* reserved byte */
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, /* 5 LEDs */
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x26, 0xFF, 0x00,
    0x05, 0x07, 0x19, 0x00, 0x2A, 0xFF, 0x00, 0x81, 0x00, /* 6 keys */
    0xC0,
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02,     /* mouse, report 2 */
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x81, 0x02,                 /* 3 buttons */
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, /* X, Y and, if sent, the wheel */
    0xC0, 0xC0
};
const unsigned hid_boot_desc_len = sizeof(hid_boot_desc);

/* where the next field of a report starts; adds it to the report's length.
 * Returns -1 when the table is full or the report gets too long. */
static int take_bits(struct hid_desc *d, unsigned type, unsigned id, u32 bits)
{
    int i, at;
    for (i = 0; i < d->nreports; i++)
        if (d->rep[i].type == type && d->rep[i].id == id)
            break;
    if (i == d->nreports) {
        if (i == HID_MAX_REPORTS)
            return -1;
        d->rep[i].type = (u8)type;
        d->rep[i].id = (u8)id;
        d->rep[i].bits = 0;
        d->nreports++;
    }
    if (bits > HID_MAX_BITS || d->rep[i].bits + bits > HID_MAX_BITS)
        return -1;
    at = d->rep[i].bits;
    d->rep[i].bits = (u16)(at + bits);
    return at;
}

unsigned hid_report_len(const struct hid_desc *d, unsigned type, unsigned id)
{
    int i;
    for (i = 0; i < d->nreports; i++)
        if (d->rep[i].type == type && d->rep[i].id == id)
            return (d->rep[i].bits + 7u) / 8;
    return 0;
}

/* a field with one of these usages in it */
static int has_usage(const struct hid_field *f, u32 u)
{
    unsigned i;
    for (i = 0; i < f->nranges; i++)
        if (u >= f->r[i].lo && u <= f->r[i].hi)
            return 1;
    return 0;
}

/* what the device is good for, from the finished table */
static void classify(struct hid_desc *d)
{
    int i, x = 0, y = 0;
    for (i = 0; i < d->nfields; i++) {
        const struct hid_field *f = &d->f[i];
        if (f->type == HID_INPUT && (f->flags & HID_F_VARIABLE) && (f->flags & HID_F_RELATIVE)) {
            x |= has_usage(f, HID_USAGE(HID_PAGE_DESKTOP, 0x30));
            y |= has_usage(f, HID_USAGE(HID_PAGE_DESKTOP, 0x31));
        }
        if (f->type == HID_INPUT && f->nranges && HID_PAGE(f->r[0].lo) == HID_PAGE_KEYBOARD)
            d->has_keyboard = 1;
        if (f->type == HID_OUTPUT && (f->flags & HID_F_VARIABLE) &&
            (has_usage(f, HID_USAGE(HID_PAGE_LED, 1)) || has_usage(f, HID_USAGE(HID_PAGE_LED, 2))))
            d->has_leds = 1;
    }
    d->has_mouse = (u8)(x && y);
}

int hid_parse(struct hid_desc *d, const u8 *p, unsigned n)
{
    struct globals g, saved[MAX_PUSH];
    struct locals l;
    unsigned i = 0, depth = 0, npush = 0;
    u32 app = 0;
    int bad = 0;

    bt_zero(d, sizeof(*d));
    bt_zero(&g, sizeof(g));
    bt_zero(&l, sizeof(l));

    while (i < n && !bad) {
        unsigned b = p[i], size = b & 3, type = (b >> 2) & 3, tag = b >> 4;
        u32 uv = 0;
        int sv;
        unsigned k;

        if (b == 0xFE) {                    /* long item: its length, a tag, data. None is defined. */
            if (i + 2 >= n || i + 3 + p[i + 1] > n) {
                bad = 1;
                break;
            }
            i += 3 + p[i + 1];
            continue;
        }
        if (size == 3)
            size = 4;
        if (i + 1 + size > n) {             /* an item cut short */
            bad = 1;
            break;
        }
        for (k = 0; k < size; k++)
            uv |= (u32)p[i + 1 + k] << (8 * k);
        sv = size == 1 ? (signed char)uv : size == 2 ? (short)uv : (int)uv;
        i += 1 + size;

        if (type == 1) {                    /* global */
            switch (tag) {
            case 0: g.page = uv & 0xFFFF; break;
            case 1: g.lmin = sv; break;
            case 2: g.lmax = sv; break;
            case 7: g.size = uv; break;
            case 8:
                g.id = (u8)uv;
                d->uses_ids = 1;
                if (uv == 0 || uv > 255)    /* ID 0 is reserved */
                    bad = 1;
                break;
            case 9: g.count = uv; break;
            case 10:
                if (npush == MAX_PUSH)
                    bad = 1;
                else
                    saved[npush++] = g;
                break;
            case 11:
                if (npush == 0)
                    bad = 1;
                else
                    g = saved[--npush];
                break;
            }                               /* physical range and units: not needed */
        } else if (type == 2) {             /* local */
            /* a usage of 4 bytes carries its page; a shorter one takes the
             * page in force at the main item (kept as page 0 until then) */
            u32 u = size == 4 ? uv : (uv & 0xFFFF);
            switch (tag) {
            case 0:
                if (l.n < HID_MAX_RANGES) {
                    l.r[l.n].lo = l.r[l.n].hi = u;
                    l.n++;
                } else
                    l.over = 1;
                break;
            case 1:
                l.min = u;
                l.have_min = 1;
                break;
            case 2:
                if (l.have_min && l.n < HID_MAX_RANGES && u >= l.min) {
                    l.r[l.n].lo = l.min;
                    l.r[l.n].hi = u;
                    l.n++;
                } else if (l.have_min)
                    l.over = 1;
                l.have_min = 0;
                break;
            }                               /* designators, strings, delimiters: not needed */
        } else if (type == 0) {             /* main */
            for (k = 0; k < l.n; k++) {
                if (HID_PAGE(l.r[k].lo) == 0)
                    l.r[k].lo |= g.page << 16;
                if (HID_PAGE(l.r[k].hi) == 0)
                    l.r[k].hi |= g.page << 16;
            }
            if (tag == 10) {                /* collection */
                if (depth == MAX_DEPTH)
                    bad = 1;
                else if (depth++ == 0)
                    app = l.n ? l.r[0].lo : 0;
            } else if (tag == 12) {         /* end collection */
                if (depth == 0)
                    bad = 1;
                else if (--depth == 0)
                    app = 0;
            } else if (tag == 8 || tag == 9 || tag == 11) {
                unsigned rtype = tag == 8 ? HID_INPUT : tag == 9 ? HID_OUTPUT : HID_FEATURE;
                int at;
                /* a count or size no report could hold ends the parse; the
                 * product is taken in 64 bits so that it cannot wrap */
                if (g.size > HID_MAX_BITS || g.count > HID_MAX_BITS ||
                    (unsigned long long)g.size * g.count > HID_MAX_BITS)
                    at = -1;
                else
                    at = take_bits(d, rtype, g.id, g.size * g.count);
                if (at < 0)
                    bad = 1;
                else if (!(uv & HID_F_CONST) && l.n && g.size >= 1 && g.size <= 32 && g.count) {
                    if (d->nfields == HID_MAX_FIELDS)
                        d->truncated = 1;
                    else {
                        struct hid_field *f = &d->f[d->nfields++];
                        f->type = (u8)rtype;
                        f->id = g.id;
                        f->flags = (u8)uv;
                        f->size = (u8)g.size;
                        f->count = (u16)g.count;
                        f->bit = (u16)at;
                        f->lmin = g.lmin;
                        f->lmax = g.lmax;
                        f->app = app;
                        f->nranges = l.n;
                        for (k = 0; k < l.n; k++)
                            f->r[k] = l.r[k];
                        if (l.over)
                            d->truncated = 1;
                    }
                }
            }
            bt_zero(&l, sizeof(l));
        }
    }
    if (depth != 0)
        bad = 1;
    if (bad) {
        bt_zero(d, sizeof(*d));
        return -1;
    }
    classify(d);
    return 0;
}

int hid_get(const struct hid_field *f, unsigned i, const u8 *rep, unsigned len, int *val)
{
    u32 bit = f->bit + i * (u32)f->size, v = 0;
    unsigned k;
    if (i >= f->count || bit + f->size > len * 8u)
        return 0;
    for (k = 0; k < f->size; k++, bit++)
        if (rep[bit >> 3] & (1u << (bit & 7)))
            v |= 1u << k;
    /* a field whose minimum is negative holds signed numbers */
    if (f->lmin < 0 && f->size < 32 && (v & (1u << (f->size - 1))))
        v |= ~0u << f->size;
    *val = (int)v;
    return 1;
}

void hid_put(const struct hid_field *f, unsigned i, u8 *rep, unsigned len, unsigned val)
{
    u32 bit = f->bit + i * (u32)f->size;
    unsigned k;
    if (i >= f->count || bit + f->size > len * 8u)
        return;
    for (k = 0; k < f->size; k++, bit++) {
        if (val & (1u << k))
            rep[bit >> 3] |= (u8)(1u << (bit & 7));
        else
            rep[bit >> 3] &= (u8)~(1u << (bit & 7));
    }
}

u32 hid_var_usage(const struct hid_field *f, unsigned i)
{
    unsigned k;
    for (k = 0; k < f->nranges; k++) {
        u32 span = f->r[k].hi - f->r[k].lo;
        if (i <= span)
            return f->r[k].lo + i;
        i -= span + 1;
    }
    /* more elements than usages: the last usage serves the rest (6.2.2.8) */
    return f->nranges ? f->r[f->nranges - 1].hi : 0;
}

u32 hid_array_usage(const struct hid_field *f, int val)
{
    unsigned k, i;
    if (val < f->lmin || val > f->lmax)
        return 0;
    i = (unsigned)(val - f->lmin);
    for (k = 0; k < f->nranges; k++) {
        u32 span = f->r[k].hi - f->r[k].lo;
        if (i <= span)
            return f->r[k].lo + i;
        i -= span + 1;
    }
    return 0;
}
