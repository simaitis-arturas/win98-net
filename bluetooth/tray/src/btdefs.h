/* btdefs.h - the small types and byte helpers every Bluetooth layer uses.
 * No OS calls. */
#ifndef BTDEFS_H
#define BTDEFS_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

static inline u16 get16(const u8 *p)
{
    return (u16)(p[0] | (p[1] << 8));
}

static inline void put16(u8 *p, unsigned v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
}

/* SDP is the one protocol here that is big-endian */
static inline u16 get16be(const u8 *p)
{
    return (u16)((p[0] << 8) | p[1]);
}

static inline void bt_copy(void *d, const void *s, unsigned n)
{
    u8 *a = d;
    const u8 *b = s;
    while (n--)
        *a++ = *b++;
}

static inline void bt_zero(void *d, unsigned n)
{
    u8 *a = d;
    while (n--)
        *a++ = 0;
}

static inline int bt_same(const u8 *a, const u8 *b, unsigned n)
{
    while (n--)
        if (*a++ != *b++)
            return 0;
    return 1;
}

#endif
