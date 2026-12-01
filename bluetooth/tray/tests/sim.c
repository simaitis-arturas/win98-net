/* sim.c - see sim.h */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "sim.h"
#include "w98bt_api.h"

#define TAG_INQ 1

enum { ACT_LINK_UP_HOST, ACT_LINK_UP_DEV, ACT_OPEN, ACT_ACCEPT, ACT_DROP, ACT_PASSKEY, ACT_ACL_DONE, ACT_INQ_DONE };
enum { PS_NONE, PS_KEY, PS_PIN, PS_IOCAP, PS_CONFIRM, PS_PASSKEY };

/* A mouse with report IDs: report 2 holds 5 buttons, X and Y of 12 bits
 * each, and a wheel. */
const u8 sim_mouse_desc[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0xF8, 0x26, 0xFF, 0x07, 0x75, 0x0C, 0x95, 0x02, 0x81, 0x06,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0
};
const unsigned sim_mouse_desc_len = sizeof(sim_mouse_desc);

/* A keyboard: report 1 is the standard 8 bytes with the LED output report,
 * report 3 one consumer-control usage of 16 bits. */
const u8 sim_kbd_desc[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x05, 0x07, 0x19, 0x00, 0x2A, 0xFF, 0x00, 0x81, 0x00,
    0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03,
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xC0
};
const unsigned sim_kbd_desc_len = sizeof(sim_kbd_desc);

static void fail(struct sim *m, const char *fmt, ...)
{
    va_list ap;
    if (m->errors++ == 0) {
        va_start(ap, fmt);
        vsnprintf(m->error, sizeof(m->error), fmt, ap);
        va_end(ap);
    }
}

static u32 rnd(struct sim *m)
{
    m->rng = m->rng * 1103515245u + 12345u;
    return m->rng >> 8;
}

static int dev_index(struct sim *m, struct sim_dev *d)
{
    return (int)(d - m->dev);
}

/* -------------------------------------------------------------- the queue */

static struct sim_ev *ev_new(struct sim *m, u32 delay)
{
    struct sim_ev *e;
    if (m->nev == (int)(sizeof(m->ev) / sizeof(m->ev[0]))) {
        fail(m, "simulator: event queue full");
        m->nev--;
    }
    e = &m->ev[m->nev++];
    memset(e, 0, sizeof(*e));
    e->at = m->now + delay;
    e->seq = m->seq++;
    return e;
}

static void pkt(struct sim *m, u32 delay, int tag, int type, const u8 *p, unsigned n)
{
    struct sim_ev *e = ev_new(m, delay);
    if (n > sizeof(e->d)) {
        fail(m, "simulator: packet of %u bytes", n);
        n = sizeof(e->d);
    }
    e->tag = tag;
    e->type = type;
    e->len = n;
    memcpy(e->d, p, n);
}

static void evt(struct sim *m, u32 delay, int tag, unsigned code, const u8 *params, unsigned n)
{
    u8 b[2 + 255];
    b[0] = (u8)code;
    b[1] = (u8)n;
    memcpy(b + 2, params, n);
    pkt(m, delay, tag, W98BT_PKT_EVENT, b, 2 + n);
}

static void act(struct sim *m, u32 delay, struct sim_dev *d, int action, int arg)
{
    struct sim_ev *e = ev_new(m, delay);
    e->kind = 1;
    e->dev = d ? dev_index(m, d) : -1;
    e->action = action;
    e->arg = arg;
}

static void cc(struct sim *m, unsigned op, const u8 *ret, unsigned n)
{
    u8 b[3 + 64];
    b[0] = 1;
    put16(b + 1, op);
    memcpy(b + 3, ret, n);
    evt(m, 1, 0, HCI_EV_CMD_COMPLETE, b, 3 + n);
}

static void cc_status(struct sim *m, unsigned op, unsigned status)
{
    u8 st = (u8)status;
    cc(m, op, &st, 1);
}

static void cc_addr(struct sim *m, unsigned op, const u8 *addr)
{
    u8 b[7];
    b[0] = 0;
    memcpy(b + 1, addr, 6);
    cc(m, op, b, 7);
}

static void cs(struct sim *m, unsigned op, unsigned status)
{
    u8 b[4];
    b[0] = (u8)status;
    b[1] = 1;
    put16(b + 2, op);
    evt(m, 1, 0, HCI_EV_CMD_STATUS, b, 4);
}

/* ------------------------------------------------------------- the links */

static struct sim_dev *dev_by_addr(struct sim *m, const u8 *addr)
{
    int i;
    for (i = 0; i < m->ndev; i++)
        if (memcmp(m->dev[i].addr, addr, 6) == 0)
            return &m->dev[i];
    return 0;
}

static struct sim_dev *dev_by_handle(struct sim *m, unsigned handle)
{
    int i;
    for (i = 0; i < m->ndev; i++)
        if (m->dev[i].connected && m->dev[i].handle == handle)
            return &m->dev[i];
    return 0;
}

static void link_down(struct sim *m, struct sim_dev *d)
{
    d->connected = d->encrypted = d->authenticated = 0;
    d->pair_stage = PS_NONE;
    d->auth_by_host = d->auth_by_dev = 0;
    memset(d->ch, 0, sizeof(d->ch));
    m->acl_out -= d->out_pending;
    d->out_pending = 0;
    d->rx_len = 0;
    d->boot = 0;
}

static void link_up(struct sim *m, struct sim_dev *d)
{
    u8 b[11];
    link_down(m, d);
    d->connected = 1;
    d->handle = m->next_handle++;
    d->links++;
    b[0] = 0;
    put16(b + 1, d->handle);
    memcpy(b + 3, d->addr, 6);
    b[9] = 1;
    b[10] = 0;
    evt(m, 0, 0, HCI_EV_CONN_COMPLETE, b, 11);
}

static void conn_failed(struct sim *m, u32 delay, const u8 *addr, unsigned status)
{
    u8 b[11];
    memset(b, 0, sizeof(b));
    b[0] = (u8)status;
    memcpy(b + 3, addr, 6);
    b[9] = 1;
    evt(m, delay, 0, HCI_EV_CONN_COMPLETE, b, 11);
}

static void drop(struct sim *m, struct sim_dev *d, unsigned reason)
{
    u8 b[4];
    if (!d->connected)
        return;
    b[0] = 0;
    put16(b + 1, d->handle);
    b[3] = (u8)reason;
    link_down(m, d);
    evt(m, 0, 0, HCI_EV_DISCONN_COMPLETE, b, 4);
}

/* the device vanishes at this point, if the test asked for it */
static int stage(struct sim *m, struct sim_dev *d, int st)
{
    if (d->vanish_at != st)
        return 0;
    d->vanish_at = ST_NONE;
    d->in_range = 0;
    if (d->vanish_mute)
        d->mute = 1;
    else
        act(m, 500, d, ACT_DROP, 0x08);
    return 1;
}

/* --------------------------------------------------- devices: L2CAP side */

static void acl_to_host(struct sim *m, struct sim_dev *d, const u8 *frame, unsigned n)
{
    unsigned off = 0;
    if (!d->connected)
        return;
    while (off < n) {
        u8 b[4 + 320];
        unsigned k = n - off > m->air_mtu ? m->air_mtu : n - off;
        put16(b, d->handle | (off ? 0x1000 : 0x2000));
        put16(b + 2, k);
        memcpy(b + 4, frame + off, k);
        pkt(m, 1, 0, W98BT_PKT_ACL, b, 4 + k);
        off += k;
    }
}

void sim_raw_l2cap(struct sim *m, struct sim_dev *d, unsigned cid, const u8 *data, unsigned n)
{
    u8 f[4 + 1200];
    if (n > 1200)
        n = 1200;
    put16(f, n);
    put16(f + 2, cid);
    memcpy(f + 4, data, n);
    acl_to_host(m, d, f, 4 + n);
}

void sim_raw_acl(struct sim *m, const u8 *p, unsigned n)
{
    pkt(m, 1, 0, W98BT_PKT_ACL, p, n);
}

void sim_raw_event(struct sim *m, const u8 *ev, unsigned n)
{
    pkt(m, 1, 0, W98BT_PKT_EVENT, ev, n);
}

void sim_signal(struct sim *m, struct sim_dev *d, unsigned code, unsigned ident, const u8 *data, unsigned n)
{
    u8 b[4 + 256];
    b[0] = (u8)code;
    b[1] = (u8)ident;
    put16(b + 2, n);
    memcpy(b + 4, data, n);
    sim_raw_l2cap(m, d, 1, b, 4 + n);
}

static unsigned dev_ident(struct sim_dev *d)
{
    d->ident = d->ident % 255 + 1;
    return d->ident;
}

static struct sim_chan *ch_by_lcid(struct sim_dev *d, unsigned lcid)
{
    int i;
    for (i = 0; i < SIM_MAX_CHAN; i++)
        if (d->ch[i].used && d->ch[i].lcid == lcid)
            return &d->ch[i];
    return 0;
}

static struct sim_chan *ch_alloc(struct sim_dev *d, unsigned psm)
{
    int i;
    for (i = 0; i < SIM_MAX_CHAN; i++)
        if (!d->ch[i].used) {
            memset(&d->ch[i], 0, sizeof(d->ch[i]));
            d->ch[i].used = 1;
            d->ch[i].psm = psm;
            d->ch[i].lcid = 0x70u + (unsigned)i;    /* not the host's numbers, to catch mix-ups */
            return &d->ch[i];
        }
    return 0;
}

int sim_dev_open(const struct sim_dev *d, unsigned psm)
{
    int i;
    for (i = 0; i < SIM_MAX_CHAN; i++)
        if (d->ch[i].used && d->ch[i].open && d->ch[i].psm == psm)
            return 1;
    return 0;
}

static struct sim_chan *ch_open(struct sim_dev *d, unsigned psm)
{
    int i;
    for (i = 0; i < SIM_MAX_CHAN; i++)
        if (d->ch[i].used && d->ch[i].open && d->ch[i].psm == psm)
            return &d->ch[i];
    return 0;
}

/* the device's configuration: an MTU; on the interrupt channel also a flush
 * timeout and a quality-of-service option, as real HID devices send */
static void dev_send_config(struct sim *m, struct sim_dev *d, struct sim_chan *c)
{
    u8 b[4 + 4 + 4 + 24];
    unsigned n = 4;
    put16(b, c->rcid);
    put16(b + 2, 0);
    b[n++] = 0x01;
    b[n++] = 2;
    put16(b + n, c->psm == PSM_HID_INTR ? 48 : 672);
    n += 2;
    if (c->psm == PSM_HID_INTR) {
        b[n++] = 0x02;
        b[n++] = 2;
        put16(b + n, 0xFFFF);
        n += 2;
        b[n++] = 0x03;
        b[n++] = 22;
        memset(b + n, 0, 22);
        b[n + 1] = 1;                       /* best effort */
        n += 22;
    }
    sim_signal(m, d, 0x04, dev_ident(d), b, n);
}

static void dev_open_chan(struct sim *m, struct sim_dev *d, unsigned psm)
{
    struct sim_chan *c = ch_alloc(d, psm);
    u8 b[4];
    if (!c || !d->connected)
        return;
    c->ours = 1;
    put16(b, psm);
    put16(b + 2, c->lcid);
    sim_signal(m, d, 0x02, dev_ident(d), b, 4);
}

static void dev_chan_check(struct sim *m, struct sim_dev *d, struct sim_chan *c)
{
    if (c->open || !c->cfg_in || !c->cfg_out)
        return;
    c->open = 1;
    if (c->ours && c->psm == PSM_HID_CTRL)
        dev_open_chan(m, d, PSM_HID_INTR);
}

static void dev_accept(struct sim *m, struct sim_dev *d, struct sim_chan *c, unsigned ident)
{
    u8 b[8];
    put16(b, c->lcid);
    put16(b + 2, c->rcid);
    put16(b + 4, 0);
    put16(b + 6, 0);
    sim_signal(m, d, 0x03, ident, b, 8);
    dev_send_config(m, d, c);
}

static void dev_signal(struct sim *m, struct sim_dev *d, unsigned code, unsigned ident, const u8 *p, unsigned n)
{
    struct sim_chan *c;
    u8 b[16];

    if (code < 32)
        d->seen |= 1u << code;
    d->last_sig_len = n > sizeof(d->last_sig) ? sizeof(d->last_sig) : n;
    memcpy(d->last_sig, p, d->last_sig_len);

    switch (code) {
    case 0x02: {                            /* connection request */
        unsigned psm, scid, result = 0;
        if (n != 4) {
            fail(m, "connection request of %u bytes", n);
            return;
        }
        psm = get16(p);
        scid = get16(p + 2);
        if (scid < 0x40)
            fail(m, "connection request with source channel %04x", scid);
        if (stage(m, d, psm == PSM_SDP ? ST_SDP_CONNECT : psm == PSM_HID_CTRL ? ST_HID_CTRL : ST_HID_INTR))
            return;
        if (psm != PSM_SDP && psm != PSM_HID_CTRL && psm != PSM_HID_INTR)
            result = 2;
        else if (psm == PSM_SDP && d->no_sdp)
            result = 2;
        else if (psm != PSM_SDP && !d->encrypted && !d->no_encryption) {
            fail(m, "HID channel asked for on a link that is not encrypted");
            result = 3;
        }
        c = result ? 0 : ch_alloc(d, psm);
        if (!c) {
            put16(b, 0);
            put16(b + 2, scid);
            put16(b + 4, result ? result : 4);
            put16(b + 6, 0);
            sim_signal(m, d, 0x03, ident, b, 8);
            return;
        }
        c->rcid = scid;
        if (d->conn_pending) {
            put16(b, c->lcid);
            put16(b + 2, scid);
            put16(b + 4, 1);
            put16(b + 6, 2);
            sim_signal(m, d, 0x03, ident, b, 8);
            act(m, 100, d, ACT_ACCEPT, (int)((c - d->ch) | (ident << 8)));
        } else
            dev_accept(m, d, c, ident);
        break;
    }
    case 0x03:                              /* connection response */
        if (n != 8) {
            fail(m, "connection response of %u bytes", n);
            return;
        }
        c = ch_by_lcid(d, get16(p + 2));
        if (!c || !c->ours)
            return;
        if (get16(p + 4) == 0) {
            c->rcid = get16(p);
            if (c->rcid < 0x40)
                fail(m, "connection accepted with channel %04x", c->rcid);
            dev_send_config(m, d, c);
        } else if (get16(p + 4) != 1) {
            d->refused = get16(p + 4);
            c->used = 0;
            if (d->kind != SIM_OTHER)       /* headphones stay on the link, without their channel */
                act(m, 50, d, ACT_DROP, 0x13);  /* a refused device gives up */
        }
        break;
    case 0x04: {                            /* configure request */
        unsigned i;
        if (n < 4) {
            fail(m, "configure request of %u bytes", n);
            return;
        }
        c = ch_by_lcid(d, get16(p));
        if (!c)
            return;
        if (c->psm == PSM_HID_CTRL && stage(m, d, ST_HID_CONFIG))
            return;
        for (i = 4; i + 2 <= n; i += 2 + p[i + 1])
            if (p[i] == 0x01 && p[i + 1] == 2 && i + 4 <= n)
                d->mtu_seen = get16(p + i + 2);
        if (i != n)
            fail(m, "configure request with broken options");
        put16(b, c->rcid);
        put16(b + 2, 0);
        if (d->cfg_refuse_first) {
            d->cfg_refuse_first = 0;
            put16(b + 4, 1);                /* unacceptable parameters */
            b[6] = 0x01;
            b[7] = 2;
            put16(b + 8, 1024);
            sim_signal(m, d, 0x05, ident, b, 10);
            return;
        }
        put16(b + 4, 0);
        sim_signal(m, d, 0x05, ident, b, 6);
        c->cfg_in = 1;
        dev_chan_check(m, d, c);
        break;
    }
    case 0x05:                              /* configure response */
        if (n < 6) {
            fail(m, "configure response of %u bytes", n);
            return;
        }
        c = ch_by_lcid(d, get16(p));
        if (!c)
            return;
        if (get16(p + 4) != 0)
            fail(m, "the host refused the device's configuration (result %u)", get16(p + 4));
        c->cfg_out = 1;
        dev_chan_check(m, d, c);
        break;
    case 0x06:                              /* disconnection request */
        if (n != 4) {
            fail(m, "disconnection request of %u bytes", n);
            return;
        }
        c = ch_by_lcid(d, get16(p));
        if (c && c->rcid == get16(p + 2)) {
            c->used = 0;
            sim_signal(m, d, 0x07, ident, p, 4);
        } else {
            put16(b, 2);
            memcpy(b + 2, p, 4);
            sim_signal(m, d, 0x01, ident, b, 6);
        }
        break;
    case 0x07:                              /* disconnection response */
        if (n == 4 && (c = ch_by_lcid(d, get16(p + 2))) != 0)
            c->used = 0;
        break;
    case 0x08:                              /* echo request */
        sim_signal(m, d, 0x09, ident, p, n);
        break;
    }
}

/* --------------------------------------------------- devices: SDP server */

static unsigned de_seq(u8 *out, const u8 *body, unsigned n)
{
    unsigned h = n < 256 ? 2 : 3;
    memmove(out + h, body, n);
    if (n < 256) {
        out[0] = 0x35;
        out[1] = (u8)n;
    } else {
        out[0] = 0x36;
        out[1] = (u8)(n >> 8);
        out[2] = (u8)n;
    }
    return h + n;
}

static unsigned de_attr(u8 *out, unsigned id)
{
    out[0] = 0x09;
    out[1] = (u8)(id >> 8);
    out[2] = (u8)id;
    return 3;
}

static unsigned de_u16(u8 *out, unsigned id, unsigned v)
{
    unsigned n = de_attr(out, id);
    out[n++] = 0x09;
    out[n++] = (u8)(v >> 8);
    out[n++] = (u8)v;
    return n;
}

static unsigned de_bool(u8 *out, unsigned id, int v)
{
    unsigned n = de_attr(out, id);
    out[n++] = 0x28;
    out[n++] = (u8)(v != 0);
    return n;
}

static unsigned de_str(u8 *out, const u8 *s, unsigned n)
{
    unsigned h;
    if (n < 256) {
        out[0] = 0x25;
        out[1] = (u8)n;
        h = 2;
    } else {
        out[0] = 0x26;
        out[1] = (u8)(n >> 8);
        out[2] = (u8)n;
        h = 3;
    }
    memcpy(out + h, s, n);
    return h + n;
}

/* the answer to a search for one service class: a list with one record, or
 * an empty list */
static unsigned sdp_record(struct sim_dev *d, unsigned uuid, u8 *out)
{
    static u8 r[2048], t[1200];
    unsigned n = 0, k;

    if (uuid == 0x1124 && !d->no_hid_record) {
        static const u8 classes[] = { 0x35, 0x03, 0x19, 0x11, 0x24 };
        static const u8 protos[] = { 0x35, 0x0D, 0x35, 0x06, 0x19, 0x01, 0x00, 0x09, 0x00, 0x11,
                                     0x35, 0x03, 0x19, 0x00, 0x11 };
        static const u8 langs[] = { 0x35, 0x09, 0x09, 0x65, 0x6E, 0x09, 0x00, 0x6A, 0x09, 0x01, 0x00 };
        n += de_attr(r + n, 0x0000);
        memcpy(r + n, "\x0A\x00\x01\x00\x01", 5);
        n += 5;
        n += de_attr(r + n, 0x0001);
        memcpy(r + n, classes, sizeof(classes));
        n += sizeof(classes);
        n += de_attr(r + n, 0x0004);
        memcpy(r + n, protos, sizeof(protos));
        n += sizeof(protos);
        n += de_attr(r + n, 0x0006);
        memcpy(r + n, langs, sizeof(langs));
        n += sizeof(langs);
        n += de_attr(r + n, 0x0100);
        n += de_str(r + n, (const u8 *)d->name, (unsigned)strlen(d->name));
        n += de_u16(r + n, 0x0200, 0x0100);
        n += de_u16(r + n, 0x0201, 0x0111);
        n += de_attr(r + n, 0x0202);
        r[n++] = 0x08;
        r[n++] = d->kind == SIM_MOUSE ? 0x80 : 0x40;
        n += de_bool(r + n, 0x0204, 1);
        n += de_bool(r + n, 0x0205, 1);
        n += de_attr(r + n, 0x0206);        /* list of (0x22, descriptor) */
        t[0] = 0x08;
        t[1] = 0x22;
        k = 2 + de_str(t + 2, d->desc, d->desc_len);
        k = de_seq(t, t, k);
        k = de_seq(t, t, k);
        memcpy(r + n, t, k);
        n += k;
        n += de_bool(r + n, 0x020D, d->kind == SIM_KEYBOARD);
        n += de_bool(r + n, 0x020E, d->has_boot);
    } else if (uuid == 0x1200 && !d->no_pnp) {
        n += de_attr(r + n, 0x0001);
        memcpy(r + n, "\x35\x03\x19\x12\x00", 5);
        n += 5;
        n += de_u16(r + n, 0x0200, 0x0103);
        n += de_u16(r + n, 0x0201, d->vendor);
        n += de_u16(r + n, 0x0202, d->product);
        n += de_u16(r + n, 0x0203, 0x0123);
        n += de_bool(r + n, 0x0204, 1);
        n += de_u16(r + n, 0x0205, 0x0002);
    } else if (uuid == 0x0100 && d->kind == SIM_OTHER) {
        /* three services, each with its class list only (what was asked
         * for): Audio Sink; Hands-Free with Generic Audio, one of them as a
         * 128-bit UUID; Remote Control twice over */
        static const u8 recs[] = {
            0x35, 0x08, 0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x0B,
            0x35, 0x19, 0x09, 0x00, 0x01, 0x35, 0x14, 0x19, 0x11, 0x1E,
                0x1C, 0x00, 0x00, 0x12, 0x03, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB,
            0x35, 0x0B, 0x09, 0x00, 0x01, 0x35, 0x06, 0x19, 0x11, 0x0E, 0x19, 0x11, 0x0F,
            0x35, 0x08, 0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x0B     /* the same class again */
        };
        memcpy(r, recs, sizeof(recs));
        return de_seq(out, r, sizeof(recs));
    } else
        return de_seq(out, r, 0);
    n = de_seq(r, r, n);
    return de_seq(out, r, n);
}

static void dev_sdp(struct sim *m, struct sim_dev *d, struct sim_chan *c, const u8 *p, unsigned n)
{
    static u8 body[2100];
    u8 rsp[5 + 2 + 700 + 3];
    unsigned plen, uuid, off = 0, total, chunk, at, cont;

    d->sdp_requests++;
    if (n < 5 + 5 + 2 + 7 + 1 || p[0] != 0x06 || (plen = get16be(p + 3)) + 5 != n ||
        p[5] != 0x35 || p[6] != 3 || p[7] != 0x19) {
        fail(m, "SDP request the device cannot read (%u bytes)", n);
        return;
    }
    uuid = get16be(p + 8);
    at = 10 + 2 + 7;                        /* after pattern, byte count, attribute list */
    cont = p[at];
    if (at + 1 + cont != n || (cont != 0 && cont != 2)) {
        fail(m, "SDP request with a broken continuation");
        return;
    }
    if (cont)
        off = get16be(p + at + 1);
    if (stage(m, d, cont ? ST_SDP_MORE : ST_SDP_QUERY))
        return;
    total = sdp_record(d, uuid, body);
    if (off > total) {
        fail(m, "SDP continuation beyond the record");
        return;
    }
    chunk = total - off;
    if (chunk > (unsigned)d->sdp_chunk)
        chunk = (unsigned)d->sdp_chunk;
    rsp[0] = 0x07;
    rsp[1] = p[1];
    rsp[2] = p[2];
    rsp[5] = (u8)(chunk >> 8);
    rsp[6] = (u8)chunk;
    memcpy(rsp + 7, body + off, chunk);
    at = 7 + chunk;
    if (off + chunk < total) {
        rsp[at++] = 2;
        rsp[at++] = (u8)((off + chunk) >> 8);
        rsp[at++] = (u8)(off + chunk);
    } else
        rsp[at++] = 0;
    rsp[3] = (u8)((at - 5) >> 8);
    rsp[4] = (u8)(at - 5);
    sim_raw_l2cap(m, d, c->rcid, rsp, at);
}

/* ------------------------------------------------------ devices: HID side */

static void dev_frame(struct sim *m, struct sim_dev *d, const u8 *f, unsigned n)
{
    unsigned cid = get16(f + 2), i;
    const u8 *p = f + 4;
    struct sim_chan *c;

    n -= 4;
    if (d->mute)
        return;
    if (cid == 1) {
        for (i = 0; i + 4 <= n; i += 4 + get16(p + i + 2)) {
            if (i + 4 + get16(p + i + 2) > n || p[i + 1] == 0) {
                fail(m, "broken signalling command from the host");
                return;
            }
            dev_signal(m, d, p[i], p[i + 1], p + i + 4, get16(p + i + 2));
            if (!d->connected || d->mute)
                return;
        }
        if (i != n)
            fail(m, "signalling frame with %u stray bytes", n - i);
        return;
    }
    c = ch_by_lcid(d, cid);
    if (!c || !c->open)
        return;                             /* closed a moment ago */
    if (c->psm == PSM_SDP)
        dev_sdp(m, d, c, p, n);
    else if (c->psm == PSM_HID_CTRL && n >= 1) {
        u8 r;
        d->last_ctrl_len = n > sizeof(d->last_ctrl) ? sizeof(d->last_ctrl) : n;
        memcpy(d->last_ctrl, p, d->last_ctrl_len);
        if ((p[0] & 0xFE) == 0x70) {        /* SET_PROTOCOL */
            if (stage(m, d, ST_SET_PROTOCOL))
                return;
            if (d->has_boot)
                d->boot = p[0] == 0x70;
            r = d->has_boot ? 0x00 : 0x03;
            sim_raw_l2cap(m, d, c->rcid, &r, 1);
        } else if (p[0] == 0x15) {          /* virtual cable unplug */
            d->unplugged = 1;
            d->has_key = 0;
        }
    } else if (c->psm == PSM_HID_INTR && n >= 3 && p[0] == 0xA2 && p[1] == 0x01) {
        d->leds = p[2];
        d->led_reports++;
    } else if (c->psm == PSM_HID_INTR)
        fail(m, "unexpected data on the interrupt channel (%u bytes, first %02x)", n, n ? p[0] : 0u);
}

void sim_dev_input(struct sim *m, struct sim_dev *d, const u8 *rep, unsigned n)
{
    struct sim_chan *c = ch_open(d, PSM_HID_INTR);
    u8 b[1 + 64];
    if (!c || n > 64)
        return;
    b[0] = 0xA1;
    memcpy(b + 1, rep, n);
    sim_raw_l2cap(m, d, c->rcid, b, 1 + n);
}

void sim_dev_unplug(struct sim *m, struct sim_dev *d)
{
    struct sim_chan *c = ch_open(d, PSM_HID_CTRL);
    u8 b = 0x15;
    d->has_key = 0;
    if (c)
        sim_raw_l2cap(m, d, c->rcid, &b, 1);
}

void sim_dev_sleep(struct sim *m, struct sim_dev *d)
{
    static const unsigned order[] = { PSM_HID_INTR, PSM_HID_CTRL };
    unsigned i;
    for (i = 0; i < 2; i++) {
        struct sim_chan *c = ch_open(d, order[i]);
        u8 b[4];
        if (!c)
            continue;
        put16(b, c->rcid);
        put16(b + 2, c->lcid);
        c->open = 0;
        sim_signal(m, d, 0x06, dev_ident(d), b, 4);
    }
    act(m, 100, d, ACT_DROP, 0x13);
}

void sim_dev_drop(struct sim *m, struct sim_dev *d, unsigned reason)
{
    act(m, 0, d, ACT_DROP, (int)reason);
}

void sim_dev_vanish(struct sim *m, struct sim_dev *d)
{
    d->in_range = 0;
    d->mute = 1;
    if (d->connected)
        act(m, 2000, d, ACT_DROP, 0x08);    /* link supervision timeout */
}

void sim_dev_factory_reset(struct sim_dev *d)
{
    d->has_key = 0;
    d->pairable = 1;
}

void sim_dev_connect(struct sim *m, struct sim_dev *d)
{
    u8 b[10];
    d->connect_refused = 0;
    d->refused = 0;
    if (d->connected)
        return;
    if (!(m->scan_enable & 2)) {
        d->connect_refused = -1;            /* the host does not listen for pages */
        return;
    }
    memcpy(b, d->addr, 6);
    b[6] = (u8)d->cod;
    b[7] = (u8)(d->cod >> 8);
    b[8] = (u8)(d->cod >> 16);
    b[9] = 1;
    d->pair_stage = PS_NONE;
    evt(m, 0, 0, HCI_EV_CONN_REQUEST, b, 10);
}

/* ------------------------------------------------- controller: pairing */

static void auth_end(struct sim *m, struct sim_dev *d, unsigned status)
{
    int by_host = d->auth_by_host, by_dev = d->auth_by_dev;
    u8 b[4];

    d->pair_stage = PS_NONE;
    d->auth_by_host = d->auth_by_dev = 0;
    if (!status)
        d->authenticated = 1;
    if (by_host) {
        b[0] = (u8)status;
        put16(b + 1, d->handle);
        evt(m, 1, 0, HCI_EV_AUTH_COMPLETE, b, 3);
    }
    if (by_dev && status) {
        act(m, 10, d, ACT_DROP, 0x05);      /* a device that cannot authenticate the host leaves */
    } else if (by_dev) {
        d->encrypted = 1;
        b[0] = 0;
        put16(b + 1, d->handle);
        b[3] = 1;
        evt(m, 2, 0, HCI_EV_ENCRYPTION_CHANGE, b, 4);
        if (!d->lazy)
            act(m, 30, d, ACT_OPEN, d->kind == SIM_OTHER ? 0x19 : PSM_HID_CTRL);
    }
}

static void auth_start(struct sim *m, struct sim_dev *d, int by_host)
{
    if (by_host)
        d->auth_by_host = 1;
    else
        d->auth_by_dev = 1;
    d->pair_stage = PS_KEY;
    evt(m, 1, 0, HCI_EV_LINK_KEY_REQUEST, d->addr, 6);
}

static void ssp_complete(struct sim *m, struct sim_dev *d, unsigned status)
{
    u8 b[7];
    b[0] = (u8)status;
    memcpy(b + 1, d->addr, 6);
    evt(m, 1, 0, HCI_EV_SIMPLE_PAIRING_DONE, b, 7);
}

static void pair_done(struct sim *m, struct sim_dev *d, unsigned key_type)
{
    u8 b[23];
    int i;
    for (i = 0; i < 16; i++)
        d->key[i] = (u8)rnd(m);
    d->key[0] |= 0x80;                      /* never all zero, and easy to find in a log */
    d->has_key = 1;
    memcpy(b, d->addr, 6);
    memcpy(b + 6, d->key, 16);
    b[22] = (u8)key_type;
    evt(m, 1, 0, HCI_EV_LINK_KEY_NOTIFY, b, 23);
    auth_end(m, d, 0);
}

static void pair_start(struct sim *m, struct sim_dev *d)
{
    if (!d->pairable) {
        auth_end(m, d, 0x06);
        return;
    }
    if (stage(m, d, ST_PAIR)) {
        if (d->vanish_mute && d->auth_by_host) {
            u8 b[3];
            b[0] = 0x22;                    /* LMP response timeout */
            put16(b + 1, d->handle);
            evt(m, 30000, 0, HCI_EV_AUTH_COMPLETE, b, 3);
        }
        return;
    }
    if (m->ssp_mode && d->ssp) {
        d->pair_stage = PS_IOCAP;
        evt(m, 1, 0, HCI_EV_IO_CAP_REQUEST, d->addr, 6);
    } else {
        d->pair_stage = PS_PIN;
        evt(m, 1, 0, HCI_EV_PIN_CODE_REQUEST, d->addr, 6);
    }
}

/* ------------------------------------------------ controller: commands */

static const struct {
    u16 op;
    u8 len;
} cmd_len[] = {
    { HCI_INQUIRY, 5 }, { HCI_INQUIRY_CANCEL, 0 }, { HCI_CREATE_CONNECTION, 13 }, { HCI_DISCONNECT, 3 },
    { HCI_ACCEPT_CONN_REQUEST, 7 }, { HCI_REJECT_CONN_REQUEST, 7 }, { HCI_LINK_KEY_REPLY, 22 },
    { HCI_LINK_KEY_NEG_REPLY, 6 }, { HCI_PIN_CODE_REPLY, 23 }, { HCI_PIN_CODE_NEG_REPLY, 6 },
    { HCI_AUTH_REQUESTED, 2 }, { HCI_SET_CONN_ENCRYPTION, 3 }, { HCI_REMOTE_NAME_REQUEST, 10 },
    { HCI_IO_CAPABILITY_REPLY, 9 }, { HCI_USER_CONFIRM_REPLY, 6 }, { HCI_USER_CONFIRM_NEG_REPLY, 6 },
    { HCI_USER_PASSKEY_NEG_REPLY, 6 }, { HCI_REMOTE_OOB_NEG_REPLY, 6 }, { HCI_IO_CAPABILITY_NEG_REPLY, 7 },
    { HCI_WRITE_DEFAULT_LINK_POLICY, 2 }, { HCI_SET_EVENT_MASK, 8 }, { HCI_RESET, 0 },
    { HCI_WRITE_LOCAL_NAME, 248 }, { HCI_WRITE_SCAN_ENABLE, 1 }, { HCI_WRITE_CLASS_OF_DEVICE, 3 },
    { HCI_WRITE_INQUIRY_MODE, 1 }, { HCI_WRITE_SIMPLE_PAIRING, 1 }, { HCI_READ_LOCAL_VERSION, 0 },
    { HCI_READ_LOCAL_FEATURES, 0 }, { HCI_READ_BUFFER_SIZE, 0 }, { HCI_READ_BD_ADDR, 0 },
};

static void inquiry_results(struct sim *m)
{
    int i;
    for (i = 0; i < m->ndev; i++) {
        struct sim_dev *d = &m->dev[i];
        u8 b[255];
        u32 at = 400 + 100u * (unsigned)i;
        if (!d->in_range || !d->pairable)
            continue;
        memset(b, 0, sizeof(b));
        b[0] = 1;
        memcpy(b + 1, d->addr, 6);
        b[7] = 1;                           /* page scan repetition mode R1 */
        if (m->inq_mode == 0) {
            b[10] = (u8)d->cod;
            b[11] = (u8)(d->cod >> 8);
            b[12] = (u8)(d->cod >> 16);
            put16(b + 13, 0x1234);
            evt(m, at, TAG_INQ, HCI_EV_INQUIRY_RESULT, b, 15);
            continue;
        }
        b[9] = (u8)d->cod;
        b[10] = (u8)(d->cod >> 8);
        b[11] = (u8)(d->cod >> 16);
        put16(b + 12, 0x1234);
        b[14] = (u8)(-50 - 10 * i);
        if (m->inq_mode == 2 && d->eir_name) {
            unsigned l = (unsigned)strlen(d->name);
            b[15] = (u8)(l + 1);
            b[16] = 0x09;
            memcpy(b + 17, d->name, l);
            evt(m, at, TAG_INQ, HCI_EV_EXT_INQUIRY_RESULT, b, 255);
        } else
            evt(m, at, TAG_INQ, HCI_EV_INQUIRY_RESULT_RSSI, b, 15);
    }
}

int sim_host_cmd(struct sim *m, const u8 *pk, unsigned len)
{
    unsigned op, n, i;
    const u8 *p = pk + 3;
    struct sim_dev *d;
    u8 b[64];

    if (len < 3 || pk[2] + 3u != len) {
        fail(m, "command packet with a wrong length (%u)", len);
        return 0;
    }
    op = get16(pk);
    n = pk[2];
    if (m->ncmds < (int)(sizeof(m->cmds) / sizeof(m->cmds[0])))
        m->cmds[m->ncmds++] = (u16)op;
    if (m->cmd_outstanding)
        fail(m, "command %04x sent before the one before it was answered", op);
    if (m->dead)
        return 0;
    m->cmd_outstanding = 1;
    for (i = 0; i < sizeof(cmd_len) / sizeof(cmd_len[0]); i++)
        if (cmd_len[i].op == op)
            break;
    if (i == sizeof(cmd_len) / sizeof(cmd_len[0])) {
        cc_status(m, op, 0x01);             /* unknown command */
        return 0;
    }
    if (cmd_len[i].len != n) {
        fail(m, "command %04x with %u parameter bytes, not %u", op, n, (unsigned)cmd_len[i].len);
        cc_status(m, op, 0x12);
        return 0;
    }

    switch (op) {
    case HCI_RESET:
        sim_power_cycle(m);
        m->cmd_outstanding = 1;
        cc_status(m, op, 0);
        break;
    case HCI_READ_LOCAL_VERSION:
        memcpy(b, "\x00\x04\x00\x40\x04\x0F\x00\x1C\x42", 9);  /* 2.1, Broadcom */
        cc(m, op, b, 9);
        break;
    case HCI_READ_BD_ADDR:
        memcpy(b, "\x00\x55\x44\x33\x22\x11\x00", 7);
        cc(m, op, b, 7);
        break;
    case HCI_READ_LOCAL_FEATURES:
        memcpy(b, "\x00\xFF\xFF\x8F\xFE\x9B\xFF\x59\x83", 9);
        if (m->no_ssp)
            b[7] &= (u8)~0x08;
        cc(m, op, b, 9);
        break;
    case HCI_READ_BUFFER_SIZE:
        b[0] = 0;
        put16(b + 1, m->host_mtu);
        b[3] = 64;
        put16(b + 4, m->host_pkts);
        put16(b + 6, 1);
        cc(m, op, b, 8);
        break;
    case HCI_SET_EVENT_MASK:
        if (m->refuse_event_mask) {
            cc_status(m, op, 0x12);
            break;
        }
        memcpy(m->event_mask, p, 8);
        cc_status(m, op, 0);
        break;
    case HCI_WRITE_SIMPLE_PAIRING:
        if (m->no_ssp) {
            cc_status(m, op, 0x01);
            break;
        }
        m->ssp_mode = p[0];
        cc_status(m, op, 0);
        break;
    case HCI_WRITE_INQUIRY_MODE:
        /* extended results need their event unmasked */
        if (p[0] > 2 || (p[0] == 2 && !(m->event_mask[5] & 0x40))) {
            cc_status(m, op, 0x12);
            break;
        }
        m->inq_mode = p[0];
        cc_status(m, op, 0);
        break;
    case HCI_WRITE_LOCAL_NAME:
        memcpy(m->name, p, 248);
        cc_status(m, op, 0);
        break;
    case HCI_WRITE_CLASS_OF_DEVICE:
        memcpy(m->cod, p, 3);
        cc_status(m, op, 0);
        break;
    case HCI_WRITE_DEFAULT_LINK_POLICY:
        m->policy = get16(p);
        cc_status(m, op, 0);
        break;
    case HCI_WRITE_SCAN_ENABLE:
        m->scan_enable = p[0];
        cc_status(m, op, 0);
        break;

    case HCI_INQUIRY:
        if (m->inquiring || p[3] < 1 || p[3] > 0x30) {
            cs(m, op, 0x0C);
            break;
        }
        cs(m, op, 0);
        m->inquiring = 1;
        inquiry_results(m);
        if (m->inquiry_early > 0) {
            m->inquiry_early--;
            act(m, 300, 0, ACT_INQ_DONE, 0);
        } else if (!m->inquiry_never_ends)
            act(m, p[3] * 1280u, 0, ACT_INQ_DONE, 0);
        break;
    case HCI_INQUIRY_CANCEL: {
        int k, kept = 0;
        if (!m->inquiring) {
            cc_status(m, op, 0x0C);
            break;
        }
        m->inquiring = 0;
        for (k = 0; k < m->nev; k++)
            if (m->ev[k].tag != TAG_INQ && !(m->ev[k].kind == 1 && m->ev[k].action == ACT_INQ_DONE))
                m->ev[kept++] = m->ev[k];
        m->nev = kept;
        cc_status(m, op, 0);
        break;
    }
    case HCI_REMOTE_NAME_REQUEST:
        cs(m, op, 0);
        d = dev_by_addr(m, p);
        memset(b, 0, sizeof(b));
        memcpy(b + 1, p, 6);
        if (d && d->in_range) {
            u8 big[255];
            memset(big, 0, sizeof(big));
            memcpy(big + 1, p, 6);
            memcpy(big + 7, d->name, strlen(d->name));
            evt(m, 200, 0, HCI_EV_REMOTE_NAME, big, 255);
        } else {
            b[0] = 0x04;
            evt(m, 5120, 0, HCI_EV_REMOTE_NAME, b, 7 + 1);
        }
        break;

    case HCI_CREATE_CONNECTION:
        d = dev_by_addr(m, p);
        if (m->inquiring) {
            cs(m, op, 0x0C);                /* a controller does not page while it inquires */
            break;
        }
        if (d && d->connected) {
            cs(m, op, 0x0B);
            break;
        }
        if (get16(p + 6) != 0xCC18 || p[12] > 1)
            fail(m, "Create Connection with packet types %04x, role switch %u", get16(p + 6), (unsigned)p[12]);
        cs(m, op, 0);
        if (d && d->in_range)
            act(m, 100, d, ACT_LINK_UP_HOST, 0);
        else
            conn_failed(m, 5120, p, 0x04);  /* page timeout */
        break;
    case HCI_ACCEPT_CONN_REQUEST:
        d = dev_by_addr(m, p);
        if (!d || d->connected) {
            cs(m, op, 0x0C);
            break;
        }
        cs(m, op, 0);
        m->accept_role = p[6];
        act(m, 50, d, ACT_LINK_UP_DEV, p[6]);
        break;
    case HCI_REJECT_CONN_REQUEST:
        d = dev_by_addr(m, p);
        cs(m, op, 0);
        m->rejected++;
        if (d)
            d->connect_refused = p[6];
        conn_failed(m, 5, p, p[6]);
        break;
    case HCI_DISCONNECT:
        d = dev_by_handle(m, get16(p));
        if (!d) {
            cs(m, op, 0x02);
            break;
        }
        cs(m, op, 0);
        b[0] = 0;
        put16(b + 1, d->handle);
        b[3] = 0x16;
        link_down(m, d);
        evt(m, 20, 0, HCI_EV_DISCONN_COMPLETE, b, 4);
        break;

    case HCI_AUTH_REQUESTED:
        d = dev_by_handle(m, get16(p));
        if (!d) {
            cs(m, op, 0x02);
            break;
        }
        cs(m, op, 0);
        if (stage(m, d, ST_AUTH)) {
            if (d->vanish_mute) {
                b[0] = 0x22;
                put16(b + 1, d->handle);
                evt(m, 30000, 0, HCI_EV_AUTH_COMPLETE, b, 3);
            }
            break;
        }
        if (d->pair_stage != PS_NONE)
            d->auth_by_host = 1;            /* the device's own authentication is running: one result for both */
        else
            auth_start(m, d, 1);
        break;
    case HCI_LINK_KEY_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (!d || !d->connected || d->pair_stage != PS_KEY) {
            fail(m, "Link Key Request Reply that nobody asked for");
            break;
        }
        if (!d->has_key)
            auth_end(m, d, 0x06);           /* the device has no key for us */
        else if (memcmp(d->key, p + 6, 16) != 0)
            auth_end(m, d, 0x05);
        else
            auth_end(m, d, 0);
        break;
    case HCI_LINK_KEY_NEG_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (!d || !d->connected || d->pair_stage != PS_KEY) {
            fail(m, "Link Key Request Negative Reply that nobody asked for");
            break;
        }
        pair_start(m, d);
        break;
    case HCI_PIN_CODE_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (!d || !d->connected || d->pair_stage != PS_PIN) {
            fail(m, "PIN Code Request Reply that nobody asked for");
            break;
        }
        if (p[6] < 1 || p[6] > 16) {
            fail(m, "PIN of %u bytes", (unsigned)p[6]);
            break;
        }
        if (p[6] == strlen(d->pin) && memcmp(p + 7, d->pin, p[6]) == 0)
            pair_done(m, d, 0);             /* combination key */
        else
            auth_end(m, d, 0x05);
        break;
    case HCI_PIN_CODE_NEG_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (d && d->connected && d->pair_stage == PS_PIN)
            auth_end(m, d, 0x06);
        break;
    case HCI_IO_CAPABILITY_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (!d || !d->connected || d->pair_stage != PS_IOCAP) {
            fail(m, "IO Capability Request Reply that nobody asked for");
            break;
        }
        d->host_io = p[6];
        d->host_auth = p[8];
        memcpy(b, d->addr, 6);
        b[6] = (u8)d->io_cap;
        b[7] = 0;
        b[8] = (u8)d->auth_req;
        evt(m, 1, 0, HCI_EV_IO_CAP_RESPONSE, b, 9);
        memcpy(b, d->addr, 6);
        d->passkey = rnd(m) % 1000000;
        b[6] = (u8)d->passkey;
        b[7] = (u8)(d->passkey >> 8);
        b[8] = (u8)(d->passkey >> 16);
        b[9] = 0;
        /* the device types and the host shows: Passkey Entry, when one side
         * wants protection against a man in the middle */
        if (d->io_cap == 2 && p[6] != 3 && ((p[8] | d->auth_req) & 1)) {
            d->pair_stage = PS_PASSKEY;
            evt(m, 2, 0, HCI_EV_PASSKEY_NOTIFY, b, 10);
            if (d->passkey_mode != 2)
                act(m, 2000, d, ACT_PASSKEY, 0);
            else
                act(m, 30000, d, ACT_PASSKEY, 1);
        } else {
            d->pair_stage = PS_CONFIRM;
            evt(m, 2, 0, HCI_EV_USER_CONFIRM_REQUEST, b, 10);
        }
        break;
    case HCI_IO_CAPABILITY_NEG_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (d && d->connected && d->pair_stage == PS_IOCAP)
            auth_end(m, d, p[6]);
        break;
    case HCI_USER_CONFIRM_REPLY:
    case HCI_USER_CONFIRM_NEG_REPLY:
        cc_addr(m, op, p);
        d = dev_by_addr(m, p);
        if (!d || !d->connected || d->pair_stage != PS_CONFIRM) {
            fail(m, "User Confirmation Request Reply that nobody asked for");
            break;
        }
        if (op == HCI_USER_CONFIRM_NEG_REPLY || d->refuse_confirm) {
            ssp_complete(m, d, 0x05);
            auth_end(m, d, 0x05);
        } else {
            ssp_complete(m, d, 0);
            /* a key from Numeric Comparison is authenticated, one from Just Works is not */
            pair_done(m, d, d->io_cap == 3 || !((d->host_auth | d->auth_req) & 1) ? 4 : 5);
        }
        break;
    case HCI_USER_PASSKEY_NEG_REPLY:
    case HCI_REMOTE_OOB_NEG_REPLY:
        cc_addr(m, op, p);
        break;
    case HCI_SET_CONN_ENCRYPTION:
        d = dev_by_handle(m, get16(p));
        if (!d) {
            cs(m, op, 0x02);
            break;
        }
        if (!d->authenticated) {
            fail(m, "encryption asked for on a link that is not authenticated");
            cs(m, op, 0x0C);
            break;
        }
        cs(m, op, 0);
        put16(b + 1, d->handle);
        if (stage(m, d, ST_ENCRYPT)) {
            if (d->vanish_mute) {
                b[0] = 0x22;
                b[3] = 0;
                evt(m, 30000, 0, HCI_EV_ENCRYPTION_CHANGE, b, 4);
            }
            break;
        }
        b[0] = d->no_encryption ? 0x1A : 0;
        b[3] = d->no_encryption ? 0 : (p[2] != 0);
        if (!d->no_encryption)
            d->encrypted = p[2] != 0;
        evt(m, 5, 0, HCI_EV_ENCRYPTION_CHANGE, b, 4);
        break;
    }
    return 0;
}

int sim_host_acl(struct sim *m, const u8 *pk, unsigned len)
{
    unsigned handle, pb, n;
    struct sim_dev *d;

    if (len < 4 || get16(pk + 2) + 4u != len) {
        fail(m, "ACL packet with a wrong length (%u)", len);
        return 0;
    }
    handle = get16(pk) & 0x0FFF;
    pb = (pk[1] >> 4) & 3;
    n = len - 4;
    if (n > m->host_mtu || n == 0)
        fail(m, "ACL packet of %u bytes; the controller takes %u", n, m->host_mtu);
    if (pk[1] & 0xC0)
        fail(m, "ACL packet with broadcast flags");
    d = dev_by_handle(m, handle);
    if (!d) {
        fail(m, "ACL packet for handle %04x, which is not a link", handle);
        return 0;
    }
    m->acl_out++;
    d->out_pending++;
    if (m->acl_out > (int)m->host_pkts)
        fail(m, "%d ACL packets held; the controller has %u buffers", m->acl_out, m->host_pkts);
    if (m->acl_out > m->acl_max)
        m->acl_max = m->acl_out;
    act(m, 3, d, ACT_ACL_DONE, (int)handle);

    if (pb == 2) {
        if (d->rx_len)
            fail(m, "start of a frame inside a frame");
        d->rx_len = 0;
    } else if (pb == 1) {
        if (!d->rx_len)
            fail(m, "continuation without a start");
        m->acl_fragments++;
    } else
        fail(m, "ACL packet with boundary flag %u", pb);
    if (d->rx_len + n > sizeof(d->rx)) {
        fail(m, "frame too long for the device");
        d->rx_len = 0;
        return 0;
    }
    memcpy(d->rx + d->rx_len, pk + 4, n);
    d->rx_len += n;
    if (d->rx_len >= 4) {
        unsigned want = 4u + get16(d->rx);
        if (d->rx_len > want) {
            fail(m, "frame longer than its length field says");
            d->rx_len = 0;
        } else if (d->rx_len == want) {
            d->rx_len = 0;
            dev_frame(m, d, d->rx, want);
        }
    }
    return 0;
}

/* ------------------------------------------------------------ the clock */

static void do_action(struct sim *m, struct sim_ev *e)
{
    struct sim_dev *d = e->dev >= 0 ? &m->dev[e->dev] : 0;
    u8 b[8];

    switch (e->action) {
    case ACT_INQ_DONE:
        if (m->inquiring) {
            m->inquiring = 0;
            b[0] = 0;
            evt(m, 0, 0, HCI_EV_INQUIRY_COMPLETE, b, 1);
        }
        break;
    case ACT_LINK_UP_HOST:
        if (!d->connected && d->in_range)
            link_up(m, d);
        else if (!d->connected)
            conn_failed(m, 5000, d->addr, 0x04);
        break;
    case ACT_LINK_UP_DEV:
        if (d->connected)
            break;
        link_up(m, d);
        if (e->arg == 0) {                  /* the host asked to be master */
            b[0] = 0;
            memcpy(b + 1, d->addr, 6);
            b[7] = 0;
            evt(m, 0, 0, HCI_EV_ROLE_CHANGE, b, 8);
        }
        if (d->self_secure)
            auth_start(m, d, 0);
        else if (!d->lazy)
            act(m, 0, d, ACT_OPEN, d->kind == SIM_OTHER ? 0x19 : PSM_HID_CTRL);   /* at once: before the host has encrypted the link */
        break;
    case ACT_OPEN:
        if (d->connected && !d->mute)
            dev_open_chan(m, d, (unsigned)e->arg);
        break;
    case ACT_ACCEPT:
        if (d->connected && !d->mute && d->ch[e->arg & 0xFF].used)
            dev_accept(m, d, &d->ch[e->arg & 0xFF], (unsigned)e->arg >> 8);
        break;
    case ACT_DROP:
        drop(m, d, (unsigned)e->arg);
        break;
    case ACT_PASSKEY:
        if (!d->connected || d->pair_stage != PS_PASSKEY)
            break;
        if (e->arg == 1) {                  /* nobody typed */
            ssp_complete(m, d, 0x22);
            auth_end(m, d, 0x22);
        } else if (d->passkey_mode == 1) {
            ssp_complete(m, d, 0x05);
            auth_end(m, d, 0x05);
        } else {
            ssp_complete(m, d, 0);
            pair_done(m, d, 5);             /* authenticated combination key */
        }
        break;
    case ACT_ACL_DONE:
        if (d->connected && d->handle == (unsigned)e->arg && d->out_pending) {
            d->out_pending--;
            m->acl_out--;
            b[0] = 1;
            put16(b + 1, d->handle);
            put16(b + 3, 1);
            evt(m, 0, 0, HCI_EV_NUM_COMPLETED, b, 5);
        }
        break;
    }
}

void sim_step(struct sim *m, u32 now)
{
    m->now = now;
    for (;;) {
        int i, best = -1;
        struct sim_ev e;
        for (i = 0; i < m->nev; i++)
            if ((int)(now - m->ev[i].at) >= 0 &&
                (best < 0 || (int)(m->ev[i].at - m->ev[best].at) < 0 ||
                 (m->ev[i].at == m->ev[best].at && m->ev[i].seq < m->ev[best].seq)))
                best = i;
        if (best < 0)
            return;
        e = m->ev[best];
        m->ev[best] = m->ev[--m->nev];
        if (e.kind == 1) {
            do_action(m, &e);
            continue;
        }
        if (m->dead)
            continue;
        if (e.type == W98BT_PKT_EVENT && e.len >= 6 &&
            ((e.d[0] == HCI_EV_CMD_COMPLETE && get16(e.d + 3) != 0) || e.d[0] == HCI_EV_CMD_STATUS))
            m->cmd_outstanding = 0;
        bts_rx(m->stack, (unsigned)e.type, e.d, e.len);
    }
}

/* ------------------------------------------------------------------ setup */

void sim_power_cycle(struct sim *m)
{
    int i;
    for (i = 0; i < m->ndev; i++)
        link_down(m, &m->dev[i]);
    m->nev = 0;
    m->scan_enable = m->ssp_mode = m->inq_mode = m->policy = 0;
    memcpy(m->event_mask, "\xFF\xFF\xFF\xFF\xFF\x1F\x00\x00", 8);     /* the default mask */
    memset(m->name, 0, sizeof(m->name));
    memset(m->cod, 0, 3);
    m->inquiring = 0;
    m->cmd_outstanding = 0;
    m->acl_out = 0;
}

void sim_init(struct sim *m, struct bt_stack *stack)
{
    memset(m, 0, sizeof(*m));
    m->stack = stack;
    m->host_mtu = 20;                       /* small, so that frames are cut both ways */
    m->host_pkts = 4;
    m->air_mtu = 9;
    m->next_handle = 0x000B;
    m->rng = 20261130;
    sim_power_cycle(m);
}

static struct sim_dev *add(struct sim *m, int kind, unsigned n)
{
    struct sim_dev *d = &m->dev[m->ndev++];
    memset(d, 0, sizeof(*d));
    d->kind = kind;
    d->addr[0] = (u8)(0x10 * (kind + 1) + n);
    memcpy(d->addr + 1, "\x22\x33\x44\x55\x00", 5);
    d->ssp = 1;
    d->pairable = 1;
    d->in_range = 1;
    d->has_boot = 1;
    d->sdp_chunk = 40;
    return d;
}

struct sim_dev *sim_add_mouse(struct sim *m, unsigned n)
{
    struct sim_dev *d = add(m, SIM_MOUSE, n);
    d->cod = 0x002580;
    d->name = "Test Mouse";
    d->desc = sim_mouse_desc;
    d->desc_len = sim_mouse_desc_len;
    d->vendor = 0x046D;
    d->product = 0xB001;
    d->io_cap = 3;                          /* no input, no output: Just Works */
    d->auth_req = 0x04;
    d->pin = "0000";
    return d;
}

struct sim_dev *sim_add_keyboard(struct sim *m, unsigned n)
{
    struct sim_dev *d = add(m, SIM_KEYBOARD, n);
    d->cod = 0x002540;
    d->name = "Test Keyboard";
    d->eir_name = 1;
    d->desc = sim_kbd_desc;
    d->desc_len = sim_kbd_desc_len;
    d->vendor = 0x05AC;
    d->product = 0x0255;
    d->io_cap = 2;                          /* keyboard only: Passkey Entry */
    d->auth_req = 0x05;
    d->pin = "4821";
    return d;
}

struct sim_dev *sim_add_headphones(struct sim *m, unsigned n)
{
    struct sim_dev *d = add(m, SIM_OTHER, n);
    d->cod = 0x240404;                      /* audio: wearable headset, rendering and audio services */
    d->name = "Test Headphones";
    d->no_hid_record = 1;
    d->no_pnp = 1;
    d->has_boot = 0;
    d->io_cap = 3;                          /* no input, no output: Just Works */
    d->auth_req = 0x04;
    d->pin = "0000";
    return d;
}
