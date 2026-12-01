/* l2cap.c - L2CAP (Bluetooth Core 2.1, volume 3 part A): the signalling
 * channel and connection-oriented channels in basic mode, opened by us or
 * by the device. Written from the specification.
 *
 * A channel is open when it was connected and both sides have accepted the
 * other's configuration. The layer above (mgr.c) hears of a channel when it
 * is open, when data arrives on it and when it is gone. */
#include "bt.h"

#define SIG_REJECT      0x01
#define SIG_CONN_REQ    0x02
#define SIG_CONN_RSP    0x03
#define SIG_CONF_REQ    0x04
#define SIG_CONF_RSP    0x05
#define SIG_DISC_REQ    0x06
#define SIG_DISC_RSP    0x07
#define SIG_ECHO_REQ    0x08
#define SIG_ECHO_RSP    0x09
#define SIG_INFO_REQ    0x0A
#define SIG_INFO_RSP    0x0B

#define CID_SIGNAL      0x0001
#define CID_FIRST       0x0040      /* our channel i has CID 0x40 + i */
#define MTU_MIN         48          /* every device must take this much */

#define T_CONNECT       15000       /* an answer to our connection request */
#define T_PENDING       60000       /* the same, after the peer said "pending" */
#define T_CONFIG        15000       /* both configurations done */
#define T_SECURITY      30000       /* the link encrypted, for a request we hold */
#define T_DISCONNECT    5000

static const char *sig_name(unsigned code)
{
    static const char *const names[] = {
        "?", "Command Reject", "Connection Request", "Connection Response", "Configure Request",
        "Configure Response", "Disconnection Request", "Disconnection Response", "Echo Request",
        "Echo Response", "Information Request", "Information Response"
    };
    return code < sizeof(names) / sizeof(names[0]) ? names[code] : "?";
}

static void sig_send(struct bt_stack *s, unsigned ci, unsigned code, unsigned ident, const u8 *data, unsigned n)
{
    u8 f[8 + 64];
    if (n > 64)
        n = 64;
    put16(f, 4 + n);
    put16(f + 2, CID_SIGNAL);
    f[4] = (u8)code;
    f[5] = (u8)ident;
    put16(f + 6, n);
    bt_copy(f + 8, data, n);
    bt_logf(s, "l2cap -> %s id %u: %h", sig_name(code), ident, data, n);
    host_send(s, ci, f, 8 + n);
}

static unsigned next_ident(struct bt_stack *s)
{
    if (++s->l2_ident == 0)
        s->l2_ident = 1;                    /* 0 is not a valid identifier */
    return s->l2_ident;
}

static void reject(struct bt_stack *s, unsigned ci, unsigned ident, unsigned reason, unsigned a, unsigned b)
{
    u8 d[6];
    put16(d, reason);
    put16(d + 2, a);
    put16(d + 4, b);
    sig_send(s, ci, SIG_REJECT, ident, d, reason == 2 ? 6 : 2);
}

/* our channel with this CID on this link, or 0 */
static struct bt_chan *chan_by_lcid(struct bt_stack *s, unsigned ci, unsigned lcid)
{
    unsigned i = lcid - CID_FIRST;
    if (lcid < CID_FIRST || i >= BT_MAX_CHAN || s->chan[i].state == LC_FREE || s->chan[i].conn != ci)
        return 0;
    return &s->chan[i];
}

static struct bt_chan *chan_alloc(struct bt_stack *s, unsigned ci, unsigned psm)
{
    unsigned i;
    for (i = 0; i < BT_MAX_CHAN; i++)
        if (s->chan[i].state == LC_FREE) {
            struct bt_chan *c = &s->chan[i];
            bt_zero(c, sizeof(*c));
            c->conn = (u8)ci;
            c->psm = (u16)psm;
            c->lcid = (u16)(CID_FIRST + i);
            c->rmtu = BT_L2CAP_MTU;         /* the default, until the peer says otherwise */
            return c;
        }
    return 0;
}

/* the channel is gone and the layer above is told */
static void chan_lost(struct bt_stack *s, struct bt_chan *c)
{
    unsigned ci = c->conn, psm = c->psm;
    c->state = LC_FREE;
    mgr_l2cap_closed(s, ci, psm, (unsigned)(c - s->chan));
}

/* Our configuration: the largest payload we take. A peer that will not
 * have that gets an empty request the second time, which asks for the
 * defaults (the same MTU). */
static void send_config(struct bt_stack *s, struct bt_chan *c)
{
    u8 d[8];
    unsigned n = 4;
    put16(d, c->rcid);
    put16(d + 2, 0);
    if (c->cfg_tries == 0) {
        d[4] = 0x01;
        d[5] = 2;
        put16(d + 6, BT_L2CAP_MTU);
        n = 8;
    }
    c->ident = (u8)next_ident(s);
    sig_send(s, c->conn, SIG_CONF_REQ, c->ident, d, n);
}

static void start_config(struct bt_stack *s, struct bt_chan *c)
{
    c->state = LC_CONFIG;
    c->deadline = bt_after(s, T_CONFIG);
    send_config(s, c);
}

static void check_open(struct bt_stack *s, struct bt_chan *c)
{
    if (c->state == LC_CONFIG && c->cfg_in_done && c->cfg_out_done) {
        c->state = LC_OPEN;
        c->deadline = 0;
        bt_logf(s, "l2cap: channel %04x open (psm %04x, peer %04x, peer takes %u bytes)",
                c->lcid, c->psm, c->rcid, c->rmtu);
        mgr_l2cap_open(s, (unsigned)(c - s->chan));
    }
}

static void conn_rsp(struct bt_stack *s, unsigned ci, unsigned ident, unsigned dcid, unsigned scid,
                     unsigned result)
{
    u8 d[8];
    put16(d, dcid);
    put16(d + 2, scid);
    put16(d + 4, result);
    put16(d + 6, result == L2CAP_PENDING ? 1 : 0);  /* pending: authentication */
    sig_send(s, ci, SIG_CONN_RSP, ident, d, 8);
}

/* ------------------------------------------------------- for the layer above */

int l2cap_find(struct bt_stack *s, unsigned ci, unsigned psm)
{
    int i;
    for (i = 0; i < BT_MAX_CHAN; i++)
        if (s->chan[i].state != LC_FREE && s->chan[i].state != LC_WAIT_DISCONNECT &&
            s->chan[i].conn == ci && s->chan[i].psm == psm)
            return i;
    return -1;
}

int l2cap_connect(struct bt_stack *s, unsigned ci, unsigned psm)
{
    struct bt_chan *c;
    u8 d[4];
    if (ci >= BT_MAX_CONN || s->conn[ci].state != CS_OPEN)
        return -1;
    c = chan_alloc(s, ci, psm);
    if (!c) {
        bt_logf(s, "l2cap: no free channel");
        return -1;
    }
    c->state = LC_WAIT_CONNECT;
    c->deadline = bt_after(s, T_CONNECT);
    c->ident = (u8)next_ident(s);
    put16(d, psm);
    put16(d + 2, c->lcid);
    sig_send(s, ci, SIG_CONN_REQ, c->ident, d, 4);
    return (int)(c - s->chan);
}

void l2cap_disconnect(struct bt_stack *s, unsigned ch)
{
    struct bt_chan *c = &s->chan[ch];
    u8 d[4];
    switch (c->state) {
    case LC_CONFIG:
    case LC_OPEN:
        put16(d, c->rcid);
        put16(d + 2, c->lcid);
        c->ident = (u8)next_ident(s);
        c->state = LC_WAIT_DISCONNECT;
        c->deadline = bt_after(s, T_DISCONNECT);
        sig_send(s, c->conn, SIG_DISC_REQ, c->ident, d, 4);
        break;
    case LC_WAIT_SECURITY:
        conn_rsp(s, c->conn, c->peer_ident, 0, c->rcid, L2CAP_REFUSE_SEC);
        c->state = LC_FREE;
        break;
    case LC_WAIT_CONNECT:
        /* The peer does not know the channel yet. If it accepts it later,
         * the response finds no channel and is answered with a disconnect. */
        c->state = LC_FREE;
        break;
    }
}

int l2cap_send(struct bt_stack *s, unsigned ch, const u8 *data, unsigned len)
{
    struct bt_chan *c;
    u8 f[BT_TX_MAX];
    if (ch >= BT_MAX_CHAN)
        return -1;
    c = &s->chan[ch];
    if (c->state != LC_OPEN || len > c->rmtu || 4 + len > BT_TX_MAX)
        return -1;
    put16(f, len);
    put16(f + 2, c->rcid);
    bt_copy(f + 4, data, len);
    return host_send(s, c->conn, f, 4 + len);
}

void l2cap_conn_closed(struct bt_stack *s, unsigned ci)
{
    unsigned i;
    for (i = 0; i < BT_MAX_CHAN; i++)
        if (s->chan[i].state != LC_FREE && s->chan[i].conn == ci) {
            if (s->chan[i].state == LC_WAIT_DISCONNECT)
                s->chan[i].state = LC_FREE; /* the layer above let go of it already */
            else
                chan_lost(s, &s->chan[i]);
        }
}

/* The link is encrypted, or will not be: answer the connection requests
 * that were told "pending". */
void l2cap_security(struct bt_stack *s, unsigned ci, int ok)
{
    unsigned i;
    for (i = 0; i < BT_MAX_CHAN; i++) {
        struct bt_chan *c = &s->chan[i];
        if (c->state != LC_WAIT_SECURITY || c->conn != ci)
            continue;
        if (ok) {
            conn_rsp(s, ci, c->peer_ident, c->lcid, c->rcid, L2CAP_ACCEPT);
            start_config(s, c);
        } else {
            conn_rsp(s, ci, c->peer_ident, 0, c->rcid, L2CAP_REFUSE_SEC);
            chan_lost(s, c);
        }
    }
}

void l2cap_tick(struct bt_stack *s)
{
    unsigned i;
    for (i = 0; i < BT_MAX_CHAN; i++) {
        struct bt_chan *c = &s->chan[i];
        if (c->state == LC_FREE || !bt_due(s, c->deadline))
            continue;
        c->deadline = 0;
        if (c->state == LC_WAIT_DISCONNECT) {
            c->state = LC_FREE;
            continue;
        }
        bt_logf(s, "l2cap: channel %04x (psm %04x): no answer from the device", c->lcid, c->psm);
        if (c->state == LC_CONFIG) {
            unsigned ci = c->conn, psm = c->psm;
            l2cap_disconnect(s, i);
            mgr_l2cap_closed(s, ci, psm, i);
        } else {
            if (c->state == LC_WAIT_SECURITY)
                conn_rsp(s, c->conn, c->peer_ident, 0, c->rcid, L2CAP_REFUSE_SEC);
            chan_lost(s, c);
        }
    }
}

/* ---------------------------------------------------------------- signals */

static void on_conn_req(struct bt_stack *s, unsigned ci, unsigned ident, const u8 *d, unsigned n)
{
    unsigned psm, scid, i;
    int r;
    struct bt_chan *c = 0;

    if (n < 4) {
        reject(s, ci, ident, 0, 0, 0);
        return;
    }
    psm = get16(d);
    scid = get16(d + 2);
    r = scid < CID_FIRST ? L2CAP_REFUSE_RES : mgr_l2cap_incoming(s, ci, psm);
    /* the same request again (the peer did not see our answer): no second channel */
    for (i = 0; i < BT_MAX_CHAN; i++)
        if (s->chan[i].state != LC_FREE && s->chan[i].conn == ci && s->chan[i].rcid == scid)
            r = L2CAP_REFUSE_RES;
    if ((r == L2CAP_ACCEPT || r == L2CAP_PENDING) && (c = chan_alloc(s, ci, psm)) == 0)
        r = L2CAP_REFUSE_RES;
    if (!c) {
        conn_rsp(s, ci, ident, 0, scid, (unsigned)r);
        return;
    }
    c->incoming = 1;
    c->rcid = (u16)scid;
    conn_rsp(s, ci, ident, c->lcid, scid, (unsigned)r);
    if (r == L2CAP_ACCEPT)
        start_config(s, c);
    else {
        c->state = LC_WAIT_SECURITY;
        c->peer_ident = (u8)ident;
        c->deadline = bt_after(s, T_SECURITY);
    }
}

static void on_conn_rsp(struct bt_stack *s, unsigned ci, unsigned ident, const u8 *d, unsigned n)
{
    unsigned dcid, scid, result;
    struct bt_chan *c;

    if (n < 8)
        return;
    dcid = get16(d);
    scid = get16(d + 2);
    result = get16(d + 4);
    c = chan_by_lcid(s, ci, scid);
    if (!c || c->state != LC_WAIT_CONNECT || c->ident != ident) {
        /* an answer to a request we gave up: do not leave the peer with half a channel */
        if (result == L2CAP_ACCEPT && dcid >= CID_FIRST) {
            u8 q[4];
            put16(q, dcid);
            put16(q + 2, scid);
            sig_send(s, ci, SIG_DISC_REQ, next_ident(s), q, 4);
        }
        return;
    }
    if (result == L2CAP_PENDING) {
        c->deadline = bt_after(s, T_PENDING);
        return;
    }
    if (result != L2CAP_ACCEPT || dcid < CID_FIRST) {
        bt_logf(s, "l2cap: the device refused psm %04x (result %u)", c->psm, result);
        chan_lost(s, c);
        return;
    }
    c->rcid = (u16)dcid;
    start_config(s, c);
}

/* The peer's configuration. We take any MTU of 48 or more, any flush
 * timeout and any quality-of-service wish (HID devices send one for the
 * interrupt channel), and basic mode only. */
static void on_conf_req(struct bt_stack *s, unsigned ci, unsigned ident, const u8 *d, unsigned n)
{
    struct bt_chan *c;
    u8 out[6 + 40];
    unsigned i, on = 6, result = 0, mtu = 0, flags, nunknown = 0;
    u8 unknown[16];

    if (n < 4) {
        reject(s, ci, ident, 0, 0, 0);
        return;
    }
    c = chan_by_lcid(s, ci, get16(d));
    if (!c || (c->state != LC_CONFIG && c->state != LC_OPEN)) {
        reject(s, ci, ident, 2, get16(d), 0);
        return;
    }
    flags = get16(d + 2);
    for (i = 4; i < n && result != 2; ) {
        unsigned type, olen;
        const u8 *o = d + i;
        if (i + 2 > n || i + 2 + d[i + 1] > n) {
            result = 2;                     /* an option cut short: rejected */
            break;
        }
        type = o[0];
        olen = o[1];
        i += 2 + olen;
        switch (type & 0x7F) {
        case 0x01:                          /* MTU */
            if (olen != 2)
                result = 2;
            else if (get16(o + 2) < MTU_MIN) {
                result = 1;
                if (on + 4 > sizeof(out))
                    break;                  /* said often enough */
                out[on++] = 0x01;
                out[on++] = 2;
                put16(out + on, MTU_MIN);
                on += 2;
            } else
                mtu = get16(o + 2);
            break;
        case 0x02:                          /* flush timeout */
        case 0x03:                          /* quality of service */
        case 0x05:                          /* frame check sequence: only matters outside basic mode */
            break;
        case 0x04:                          /* retransmission and flow control */
            if (olen != 9)
                result = 2;
            else if (o[2] != 0) {           /* not basic mode: offer basic */
                result = 1;
                if (on + 11 > sizeof(out))
                    break;
                out[on++] = 0x04;
                out[on++] = 9;
                bt_zero(out + on, 9);
                on += 9;
            }
            break;
        default:
            if (!(type & 0x80) && nunknown < sizeof(unknown))   /* a hint may be skipped */
                unknown[nunknown++] = (u8)type;
        }
    }
    if (result == 2)
        on = 6;
    else if (nunknown) {
        result = 3;                         /* unknown options: name them */
        bt_copy(out + 6, unknown, nunknown);
        on = 6 + nunknown;
    } else if (result == 0 && mtu) {
        on = 6;
        out[on++] = 0x01;
        out[on++] = 2;
        put16(out + on, mtu);
        on += 2;
    }
    put16(out, c->rcid);
    put16(out + 2, result == 0 ? (flags & 1) : 0);
    put16(out + 4, result);
    sig_send(s, ci, SIG_CONF_RSP, ident, out, on);
    if (result == 0) {
        if (mtu)
            c->rmtu = (u16)mtu;
        if (!(flags & 1)) {                 /* bit 0: more options follow in another request */
            c->cfg_in_done = 1;
            check_open(s, c);
        }
    }
}

static void on_conf_rsp(struct bt_stack *s, unsigned ci, unsigned ident, const u8 *d, unsigned n)
{
    struct bt_chan *c;
    unsigned result;

    if (n < 6)
        return;
    c = chan_by_lcid(s, ci, get16(d));
    if (!c || c->state != LC_CONFIG || c->ident != ident || c->cfg_out_done)
        return;
    result = get16(d + 4);
    if (result == 0) {
        if (!(get16(d + 2) & 1)) {
            c->cfg_out_done = 1;
            check_open(s, c);
        }
    } else if (result == 4) {
        ;                                   /* pending: the answer comes later */
    } else if (c->cfg_tries == 0) {
        c->cfg_tries = 1;
        send_config(s, c);
    } else {
        unsigned psm = c->psm;
        bt_logf(s, "l2cap: the device refused our configuration (result %u)", result);
        l2cap_disconnect(s, (unsigned)(c - s->chan));
        mgr_l2cap_closed(s, ci, psm, (unsigned)(c - s->chan));
    }
}

static void on_disc_req(struct bt_stack *s, unsigned ci, unsigned ident, const u8 *d, unsigned n)
{
    struct bt_chan *c;
    if (n < 4) {
        reject(s, ci, ident, 0, 0, 0);
        return;
    }
    c = chan_by_lcid(s, ci, get16(d));
    if (!c || c->rcid != get16(d + 2) || c->state == LC_WAIT_CONNECT) {
        reject(s, ci, ident, 2, get16(d), get16(d + 2));
        return;
    }
    sig_send(s, ci, SIG_DISC_RSP, ident, d, 4);
    if (c->state == LC_WAIT_DISCONNECT)
        c->state = LC_FREE;                 /* both sides closed it at once */
    else
        chan_lost(s, c);
}

static void on_signal(struct bt_stack *s, unsigned ci, unsigned code, unsigned ident, const u8 *d, unsigned n)
{
    struct bt_chan *c;
    unsigned i;
    u8 out[12];

    bt_logf(s, "l2cap <- %s id %u: %h", sig_name(code), ident, d, n);
    switch (code) {
    case SIG_REJECT:
        /* the peer did not understand a request: the channel that waits for
         * its answer will not get one */
        for (i = 0; i < BT_MAX_CHAN; i++) {
            c = &s->chan[i];
            if (c->conn != ci || c->ident != ident)
                continue;
            if (c->state == LC_WAIT_DISCONNECT)
                c->state = LC_FREE;
            else if (c->state == LC_WAIT_CONNECT)
                chan_lost(s, c);
            else if (c->state == LC_CONFIG && !c->cfg_out_done) {
                unsigned psm = c->psm;
                l2cap_disconnect(s, i);
                mgr_l2cap_closed(s, ci, psm, i);
            }
        }
        break;
    case SIG_CONN_REQ:
        on_conn_req(s, ci, ident, d, n);
        break;
    case SIG_CONN_RSP:
        on_conn_rsp(s, ci, ident, d, n);
        break;
    case SIG_CONF_REQ:
        on_conf_req(s, ci, ident, d, n);
        break;
    case SIG_CONF_RSP:
        on_conf_rsp(s, ci, ident, d, n);
        break;
    case SIG_DISC_REQ:
        on_disc_req(s, ci, ident, d, n);
        break;
    case SIG_DISC_RSP:
        if (n >= 4 && (c = chan_by_lcid(s, ci, get16(d + 2))) != 0 && c->state == LC_WAIT_DISCONNECT)
            c->state = LC_FREE;
        break;
    case SIG_ECHO_REQ:
        sig_send(s, ci, SIG_ECHO_RSP, ident, d, n > 40 ? 40 : n);
        break;
    case SIG_INFO_REQ:
        if (n < 2) {
            reject(s, ci, ident, 0, 0, 0);
            break;
        }
        bt_zero(out, sizeof(out));
        out[0] = d[0];
        out[1] = d[1];
        if (get16(d) == 2)                  /* extended features: none */
            sig_send(s, ci, SIG_INFO_RSP, ident, out, 8);
        else if (get16(d) == 3) {           /* fixed channels: signalling */
            out[4] = 0x02;
            sig_send(s, ci, SIG_INFO_RSP, ident, out, 12);
        } else {
            put16(out + 2, 1);              /* not supported */
            sig_send(s, ci, SIG_INFO_RSP, ident, out, 4);
        }
        break;
    case SIG_ECHO_RSP:
    case SIG_INFO_RSP:
        break;
    default:
        reject(s, ci, ident, 0, 0, 0);      /* command not understood */
    }
}

/* one whole L2CAP frame: length, channel, payload */
void l2cap_rx(struct bt_stack *s, unsigned ci, const u8 *frame, unsigned len)
{
    unsigned cid, n, i;
    const u8 *d;
    struct bt_chan *c;

    if (len < 4 || 4u + get16(frame) != len)
        return;
    cid = get16(frame + 2);
    d = frame + 4;
    n = len - 4;
    if (cid == CID_SIGNAL) {
        /* several commands may share a frame */
        for (i = 0; i + 4 <= n; ) {
            unsigned code = d[i], ident = d[i + 1], clen = get16(d + i + 2);
            if (i + 4 + clen > n || ident == 0) {
                bt_logf(s, "l2cap: bad signalling command (code %u, length %u), frame dropped", code, clen);
                if (ident)
                    reject(s, ci, ident, 0, 0, 0);
                return;
            }
            on_signal(s, ci, code, ident, d + i + 4, clen);
            if (s->conn[ci].state == CS_FREE)
                return;
            i += 4 + clen;
        }
        return;
    }
    c = chan_by_lcid(s, ci, cid);
    if (!c || c->state != LC_OPEN) {
        if (s->debug)
            bt_logf(s, "l2cap: %u bytes for channel %04x, which is not open", n, cid);
        return;
    }
    mgr_l2cap_data(s, (unsigned)(c - s->chan), d, n);
}
