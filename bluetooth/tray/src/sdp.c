/* sdp.c - a minimal SDP client (Bluetooth Core 2.1, volume 3 part B; the
 * attributes are those of the HID profile 1.0, section 7.11, and of the
 * Device ID profile). Written from the specifications.
 *
 * It asks a device being added for its HID service record and takes from
 * it what a HID host needs: the report descriptor, whether the device knows
 * boot protocol, who connects to whom later, and a name. A second question
 * asks for the Device ID record: vendor and product. One search runs at a
 * time. Every length in an answer is checked against what is there.
 *
 * A device that is no mouse or keyboard is asked something else: the class
 * of every service it has (headphones: Audio Sink, Hands-Free, ...). Nothing
 * here can use those; the list is for the log and for the user to read. */
#include "bt.h"

#define PDU_ERROR       0x01
#define PDU_SSA_REQ     0x06        /* ServiceSearchAttributeRequest */
#define PDU_SSA_RSP     0x07

#define UUID_HID        0x1124
#define UUID_PNP        0x1200
#define UUID_L2CAP      0x0100      /* every service runs over L2CAP: a search for it finds them all */

#define DE_UUID 3

#define DE_UINT 1
#define DE_STR  4
#define DE_BOOL 5
#define DE_SEQ  6

#define T_ANSWER    10000
#define MAX_ROUNDS  64              /* answers one record may be cut into */

/* a data element: its type, and where its value is */
struct de {
    unsigned type, len;
    const u8 *d;
};

/* reads the element at p; returns the bytes it takes, 0 if it is cut short */
static unsigned de_get(const u8 *p, unsigned n, struct de *e)
{
    unsigned hl = 1, len;
    if (n < 1)
        return 0;
    e->type = p[0] >> 3;
    switch (p[0] & 7) {
    case 0: len = e->type == 0 ? 0 : 1; break;
    case 1: len = 2; break;
    case 2: len = 4; break;
    case 3: len = 8; break;
    case 4: len = 16; break;
    case 5:
        if (n < 2)
            return 0;
        len = p[1];
        hl = 2;
        break;
    case 6:
        if (n < 3)
            return 0;
        len = get16be(p + 1);
        hl = 3;
        break;
    default:
        if (n < 5 || p[1] || p[2])      /* nothing here is 64 KB long */
            return 0;
        len = get16be(p + 3);
        hl = 5;
    }
    if (len > n - hl)
        return 0;
    e->len = len;
    e->d = p + hl;
    return hl + len;
}

static unsigned de_uint(const struct de *e)
{
    if (e->type != DE_UINT && e->type != DE_BOOL)
        return 0;
    return e->len == 1 ? e->d[0] : e->len == 2 ? get16be(e->d) : 0;
}

static void set_flag(struct bt_sdp_result *r, unsigned flag, const struct de *v)
{
    if (v->type == DE_BOOL && v->len == 1 && v->d[0])
        r->flags |= (u8)flag;
}

static void hid_attr(struct bt_sdp_result *r, unsigned id, const struct de *v)
{
    switch (id) {
    case 0x0100:                            /* ServiceName, in the primary language */
        if (v->type == DE_STR && !r->name[0]) {
            unsigned i, k = 0;
            for (i = 0; i < v->len && k + 1 < sizeof(r->name); i++)
                if (v->d[i] >= 0x20 && v->d[i] < 0x7F)
                    r->name[k++] = (char)v->d[i];
            r->name[k] = 0;
        }
        break;
    case 0x0204: set_flag(r, BT_RF_VCABLE, v); break;
    case 0x0205: set_flag(r, BT_RF_RECONNECT, v); break;
    case 0x020D: set_flag(r, BT_RF_CONNECTABLE, v); break;
    case 0x020E: set_flag(r, BT_RF_BOOT, v); break;
    case 0x0206: {                          /* HIDDescriptorList: a list of (type, descriptor) */
        const u8 *p = v->d;
        unsigned n = v->len, used;
        struct de pair, type, data;
        if (v->type != DE_SEQ)
            break;
        while (n && (used = de_get(p, n, &pair)) != 0) {
            unsigned u;
            p += used;
            n -= used;
            if (pair.type != DE_SEQ || (u = de_get(pair.d, pair.len, &type)) == 0 ||
                de_get(pair.d + u, pair.len - u, &data) == 0)
                continue;
            if (de_uint(&type) != 0x22 || data.type != DE_STR)     /* 0x22: report descriptor */
                continue;
            r->have_hid = 1;
            r->flags |= BT_RF_SDP;
            if (data.len <= HID_DESC_MAX && !r->desc_len) {
                bt_copy(r->desc, data.d, data.len);
                r->desc_len = (u16)data.len;
            }
        }
        break;
    }
    }
}

static void pnp_attr(struct bt_sdp_result *r, unsigned id, const struct de *v)
{
    if (v->type != DE_UINT || v->len != 2)
        return;
    switch (id) {
    case 0x0201:
        r->vendor = (u16)de_uint(v);
        r->flags |= BT_RF_PNP;
        break;
    case 0x0202: r->product = (u16)de_uint(v); break;
    case 0x0203: r->version = (u16)de_uint(v); break;
    }
}

/* ServiceClassIDList: the UUIDs of what a record is. The 16-bit number of
 * each is kept (a 128-bit one that is not on the Bluetooth base has none) */
static void svc_attr(struct bt_sdp_result *r, unsigned id, const struct de *v)
{
    static const u8 base[12] = { 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB };
    const u8 *p = v->d;
    unsigned n = v->len, used, i;
    struct de u;

    if (id != 0x0001 || v->type != DE_SEQ)
        return;
    while (n && (used = de_get(p, n, &u)) != 0) {
        unsigned uuid;
        p += used;
        n -= used;
        if (u.type != DE_UUID)
            continue;
        if (u.len == 2)
            uuid = get16be(u.d);
        else if (u.len == 4 && !u.d[0] && !u.d[1])
            uuid = get16be(u.d + 2);
        else if (u.len == 16 && !u.d[0] && !u.d[1] && bt_same(u.d + 4, base, 12))
            uuid = get16be(u.d + 2);
        else
            continue;
        for (i = 0; i < r->nsvc && r->svc[i] != uuid; i++)
            ;
        if (i == r->nsvc && r->nsvc < BT_SVC_MAX)
            r->svc[r->nsvc++] = (u16)uuid;
    }
}

const char *sdp_service_name(unsigned uuid)
{
    switch (uuid) {
    case 0x1101: return "Serial Port";
    case 0x1105: return "Object Push";
    case 0x1106: return "File Transfer";
    case 0x1108: return "Headset";
    case 0x110A: return "Audio Source";
    case 0x110B: return "Audio Sink (music)";
    case 0x110C: return "Remote Control Target";
    case 0x110D: return "Advanced Audio";
    case 0x110E: return "Remote Control";
    case 0x110F: return "Remote Control Controller";
    case 0x1112: return "Headset Gateway";
    case 0x1115: return "Network (PANU)";
    case 0x1116: return "Network Access Point";
    case 0x111E: return "Hands-Free";
    case 0x111F: return "Hands-Free Gateway";
    case 0x1124: return "Mouse or Keyboard (HID)";
    case 0x1200: return "Device ID";
    case 0x1203: return "Generic Audio";
    }
    return 0;
}

/* the whole answer: a list of records, each a list of attribute ID and value */
static void parse(struct bt_stack *s)
{
    struct bt_sdp *q = &s->sdp;
    struct de lists, rec, id, val;
    const u8 *p;
    unsigned n, used;

    if (!de_get(q->buf, q->len, &lists) || lists.type != DE_SEQ)
        return;
    p = lists.d;
    n = lists.len;
    while (n && (used = de_get(p, n, &rec)) != 0) {
        const u8 *a = rec.d;
        unsigned an = rec.len, u;
        p += used;
        n -= used;
        if (rec.type != DE_SEQ)
            continue;
        while (an && (u = de_get(a, an, &id)) != 0 && id.type == DE_UINT && id.len == 2) {
            a += u;
            an -= u;
            if ((u = de_get(a, an, &val)) == 0)
                break;
            a += u;
            an -= u;
            if (q->query == 0)
                hid_attr(&q->res, get16be(id.d), &val);
            else if (q->query == 1)
                pnp_attr(&q->res, get16be(id.d), &val);
            else
                svc_attr(&q->res, get16be(id.d), &val);
        }
    }
}

static void ask(struct bt_stack *s)
{
    struct bt_sdp *q = &s->sdp;
    u8 p[5 + 15 + 16];
    unsigned n = 5, uuid = q->query == 0 ? UUID_HID : q->query == 1 ? UUID_PNP : UUID_L2CAP;
    /* of every service only its class list (attribute 0001h): a device with
     * many services would not fit into the buffer with all it has to say */
    unsigned lo = q->query == 2 ? 0x0001 : 0x0000, hi = q->query == 2 ? 0x0001 : 0xFFFF;

    p[n++] = 0x35;                          /* ServiceSearchPattern: one 16-bit UUID */
    p[n++] = 3;
    p[n++] = 0x19;
    p[n++] = (u8)(uuid >> 8);
    p[n++] = (u8)uuid;
    p[n++] = 0xFF;                          /* MaximumAttributeByteCount */
    p[n++] = 0xFF;
    p[n++] = 0x35;                          /* AttributeIDList: one range, lo to hi */
    p[n++] = 5;
    p[n++] = 0x0A;
    p[n++] = (u8)(lo >> 8);
    p[n++] = (u8)lo;
    p[n++] = (u8)(hi >> 8);
    p[n++] = (u8)hi;
    p[n++] = q->cont_len;                   /* ContinuationState, from the answer before */
    bt_copy(p + n, q->cont, q->cont_len);
    n += q->cont_len;
    q->tid++;
    p[0] = PDU_SSA_REQ;
    p[1] = (u8)(q->tid >> 8);
    p[2] = (u8)q->tid;
    p[3] = 0;
    p[4] = (u8)(n - 5);
    q->deadline = bt_after(s, T_ANSWER);
    bt_logf(s, "sdp -> search %04x%s", uuid, q->cont_len ? " (continued)" : "");
    l2cap_send(s, q->chan, p, n);
}

static void finish(struct bt_stack *s)
{
    s->sdp.active = 0;
    s->sdp.deadline = 0;
    mgr_sdp_done(s, s->sdp.query == 2 ? s->sdp.res.nsvc != 0 : s->sdp.res.have_hid);
}

/* this question is answered, or will not be: the next, or the end */
static void next_query(struct bt_stack *s)
{
    struct bt_sdp *q = &s->sdp;
    if (q->query == 0 && q->res.have_hid) {
        q->query = 1;
        q->len = 0;
        q->cont_len = 0;
        q->rounds = 0;
        ask(s);
    } else
        finish(s);
}

void sdp_start(struct bt_stack *s, unsigned ch)
{
    bt_zero(&s->sdp, sizeof(s->sdp));
    s->sdp.active = 1;
    s->sdp.chan = (u8)ch;
    ask(s);
}

void sdp_start_services(struct bt_stack *s, unsigned ch)
{
    bt_zero(&s->sdp, sizeof(s->sdp));
    s->sdp.active = 1;
    s->sdp.chan = (u8)ch;
    s->sdp.query = 2;
    ask(s);
}

void sdp_abort(struct bt_stack *s)
{
    s->sdp.active = 0;
    s->sdp.deadline = 0;
}

void sdp_tick(struct bt_stack *s)
{
    if (s->sdp.active && bt_due(s, s->sdp.deadline)) {
        bt_logf(s, "sdp: no answer from the device");
        finish(s);
    }
}

void sdp_rx(struct bt_stack *s, unsigned ch, const u8 *d, unsigned len)
{
    struct bt_sdp *q = &s->sdp;
    unsigned plen, count, cont;

    if (!q->active || ch != q->chan || len < 5)
        return;
    plen = get16be(d + 3);
    if (get16be(d + 1) != q->tid || 5 + plen != len) {
        bt_logf(s, "sdp: answer with a wrong transaction or length, ignored");
        return;
    }
    if (d[0] == PDU_ERROR) {
        bt_logf(s, "sdp <- error %u", plen >= 2 ? get16be(d + 5) : 0u);
        next_query(s);
        return;
    }
    if (d[0] != PDU_SSA_RSP)
        return;
    /* AttributeListsByteCount, that many bytes, ContinuationState */
    if (plen < 3 || (count = get16be(d + 5)) > plen - 3 || (cont = d[7 + count]) > 16 ||
        cont > plen - 3 - count || count > sizeof(q->buf) - q->len) {
        bt_logf(s, "sdp: broken or oversized answer, given up");
        next_query(s);
        return;
    }
    bt_logf(s, "sdp <- %u bytes%s", count, cont ? ", more to come" : "");
    bt_copy(q->buf + q->len, d + 7, count);
    q->len = (u16)(q->len + count);
    if (cont) {
        /* an answer that brings nothing but asks to be continued would never end */
        if (count == 0 || ++q->rounds > MAX_ROUNDS) {
            next_query(s);
            return;
        }
        q->cont_len = (u8)cont;
        bt_copy(q->cont, d + 8 + count, cont);
        ask(s);
        return;
    }
    parse(s);
    next_query(s);
}
