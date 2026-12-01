/* mgr.c - the devices: adding one (connect, pair, read its HID record, open
 * its two HID channels), taking it back when it connects to us later, and
 * removing it. One state per device says how far its link has come; every
 * step has a time limit, and a step that fails closes the link, so nothing
 * stays half-open.
 *
 * A device may only pair while the user is adding it, and may only connect
 * to us when it is paired. */
#include "bt.h"

#define T_AUTH      70000       /* pairing, with the user typing */
#define T_ENCRYPT   10000
#define T_SDP       25000
#define T_CHANNELS  20000
#define T_GRACE     3000        /* a device that connected to us opens its channels itself;
                                   if it has not after this long, we do */
#define T_SETUP     5000

static void channels_step(struct bt_stack *s, struct bt_dev *d);

static const char *dev_name(const struct bt_dev *d)
{
    return d->rec.name[0] ? d->rec.name : devlist_type_text(d->rec.cod);
}

/* a line for the user that is not about adding a device */
static void say(struct bt_stack *s, int alert, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bt_vfmt(s->status, sizeof(s->status), fmt, ap);
    va_end(ap);
    bt_logf(s, "status %d: %s", s->state, s->status);
    bt_notify(s, BT_N_STATUS | (alert ? BT_N_ALERT : 0));
}

struct bt_dev *mgr_find(struct bt_stack *s, const u8 addr[6])
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (s->dev[i].used && bt_same(s->dev[i].rec.addr, addr, 6))
            return &s->dev[i];
    return 0;
}

struct bt_dev *mgr_by_conn(struct bt_stack *s, unsigned ci)
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (s->dev[i].used && s->dev[i].conn == ci)
            return &s->dev[i];
    return 0;
}

static void dev_clear(struct bt_dev *d)
{
    bt_zero(d, sizeof(*d));
    d->conn = BT_NO_CONN;
    d->ctrl = d->intr = BT_NO_CHAN;
}

/* The link is down or was never up: the device is idle again. One that was
 * being added for the first time, or is being removed, leaves the table.
 * d may not be used after this. */
static void dev_reset(struct bt_stack *s, struct bt_dev *d)
{
    int was_adding = d->adding, by_user = d->by_user && !d->failed && d->state != DS_CONNECTED;
    char name[BT_NAME_MAX];

    bt_fmt(name, sizeof(name), "%s", dev_name(d));
    pair_prompt_clear(s, d->rec.addr);
    input_release(s, d);
    if (d->state == DS_SDP)
        sdp_abort(s);
    if (d->removing || (was_adding && d->is_new))
        dev_clear(d);
    else {
        d->conn = BT_NO_CONN;
        d->ctrl = d->intr = BT_NO_CHAN;
        d->state = DS_IDLE;
        d->adding = d->opener = d->boot = d->failed = d->by_user = d->auto_pin = 0;
        d->deadline = 0;
    }
    if (was_adding)
        bt_set_status(s, BS_READY, "%s", s->result[0] ? s->result : "Ready.");
    else if (by_user)
        say(s, 0, "%s did not answer. Wake it up (press a key or a button) and try again.", name);
    bt_notify(s, BT_N_DEVICES);
}

/* closes the device's link, if it has one; the rest follows when the
 * controller reports it closed. d may be gone after this. */
static void close_link(struct bt_stack *s, struct bt_dev *d)
{
    pair_prompt_clear(s, d->rec.addr);
    input_release(s, d);
    if (d->conn == BT_NO_CONN) {
        dev_reset(s, d);
        return;
    }
    if (d->state == DS_SDP)
        sdp_abort(s);
    d->state = DS_CLOSING;                  /* a link still being made is closed when it is up */
    d->deadline = 0;
    host_disconnect(s, d->conn, 0x13);
    bt_notify(s, BT_N_DEVICES);
}

/* this attempt has failed. d may be gone after this. */
void mgr_fail(struct bt_stack *s, struct bt_dev *d, const char *why)
{
    if (d->failed)
        return;
    d->failed = 1;
    bt_logf(s, "%a: %s", d->rec.addr, why);
    if (d->adding)
        bt_fmt(s->result, sizeof(s->result), "Could not add %s: %s", dev_name(d), why);
    close_link(s, d);
}

/* ------------------------------------------------------------- the link */

int mgr_conn_request(struct bt_stack *s, const u8 addr[6])
{
    struct bt_dev *d = mgr_find(s, addr);
    return d && d->state == DS_IDLE && d->rec.has_key && !d->removing && !d->adding;
}

void mgr_conn_up(struct bt_stack *s, unsigned ci)
{
    struct bt_conn *c = &s->conn[ci];
    struct bt_dev *d = mgr_find(s, c->addr);

    if (d && d->state == DS_CLOSING && d->conn == ci) {
        host_disconnect(s, ci, 0x13);       /* given up while the link was being made */
        return;
    }
    if (!d || (c->incoming ? d->state != DS_IDLE || !d->rec.has_key : d->state != DS_PAGING || d->conn != ci)) {
        host_disconnect(s, ci, 0x13);
        return;
    }
    if (c->incoming) {
        d->conn = (u8)ci;
        d->opener = 0;
    }
    bt_logf(s, "%a: link up (%s)", c->addr, c->incoming ? "it connected to us" : "we connected to it");
    d->state = DS_AUTH;
    d->deadline = bt_after(s, T_AUTH);
    if (d->adding)
        bt_set_status(s, BS_ADDING, "Pairing with %s...", dev_name(d));
    host_auth(s, ci);
    bt_notify(s, BT_N_DEVICES);
}

void mgr_conn_failed(struct bt_stack *s, unsigned ci, unsigned status)
{
    struct bt_dev *d = mgr_by_conn(s, ci);
    if (!d)
        return;                             /* a device that tried to connect to us and did not get through */
    if (d->adding && !d->failed) {
        if (status == 0x04)
            bt_fmt(s->result, sizeof(s->result), "Could not add %s: it did not answer. "
                   "Put it in pairing mode and try again.", dev_name(d));
        else
            bt_fmt(s->result, sizeof(s->result), "Could not add %s: no connection (%s).",
                   dev_name(d), hci_status_text(status));
    }
    d->conn = BT_NO_CONN;
    dev_reset(s, d);
}

void mgr_conn_down(struct bt_stack *s, unsigned ci, unsigned reason)
{
    struct bt_dev *d = mgr_by_conn(s, ci);
    if (!d)
        return;
    bt_logf(s, "%a: link down (%s)", d->rec.addr, hci_status_text(reason));
    if (d->adding && !d->failed)
        bt_fmt(s->result, sizeof(s->result), "Could not add %s: the connection was lost (%s).",
               dev_name(d), hci_status_text(reason));
    d->conn = BT_NO_CONN;
    dev_reset(s, d);
}

/* ---------------------------------------------------------- HID channels */

static void connected(struct bt_stack *s, struct bt_dev *d)
{
    d->state = DS_CONNECTED;
    d->deadline = 0;
    bt_zero(&d->in, sizeof(d->in));
    bt_logf(s, "%a: ready, %s protocol%s%s", d->rec.addr, d->boot ? "boot" : "report",
            d->hid.has_mouse ? ", mouse" : "", d->hid.has_keyboard ? ", keyboard" : "");
    if (d->adding) {
        d->adding = 0;
        d->is_new = 0;
        s->ops.store_save(s->ops.ctx, &d->rec);
        bt_set_status(s, BS_READY, "%s is added and connected.", dev_name(d));
    } else if (d->by_user)
        say(s, 0, "%s is connected.", dev_name(d));
    d->by_user = 0;
    input_leds(s, d);
    bt_notify(s, BT_N_DEVICES);
}

/* Both channels are open. The device sends reports as its descriptor says
 * (report protocol, what a device starts in). Only when the descriptor is
 * missing or does not describe a mouse or keyboard is it switched to boot
 * protocol, whose reports are fixed. */
static void setup(struct bt_stack *s, struct bt_dev *d)
{
    int kb = hci_cod_is_keyboard(d->rec.cod), ptr = hci_cod_is_pointer(d->rec.cod);

    d->boot = 0;
    if (d->rec.desc_len && hid_parse(&d->hid, d->rec.desc, d->rec.desc_len) == 0 &&
        ((kb && d->hid.has_keyboard) || (ptr && d->hid.has_mouse))) {
        connected(s, d);
        return;
    }
    bt_logf(s, "%a: no usable HID descriptor (%u bytes)", d->rec.addr, (unsigned)d->rec.desc_len);
    if ((d->rec.flags & BT_RF_SDP) && !(d->rec.flags & BT_RF_BOOT)) {
        mgr_fail(s, d, "its HID descriptor cannot be used and it has no boot protocol.");
        return;
    }
    d->state = DS_SETUP;
    d->deadline = bt_after(s, T_SETUP);
    hidp_set_protocol(s, d, 0);
}

void mgr_hid_handshake(struct bt_stack *s, struct bt_dev *d, unsigned result)
{
    if (d->state != DS_SETUP)
        return;
    if (result != 0) {
        mgr_fail(s, d, "it refused boot protocol.");
        return;
    }
    hid_parse(&d->hid, hid_boot_desc, hid_boot_desc_len);
    d->boot = 1;
    connected(s, d);
}

/* The device ends the pairing (its user reset it, or paired it elsewhere):
 * both sides forget each other (HID profile 1.0, 7.4.2). */
void mgr_hid_unplugged(struct bt_stack *s, struct bt_dev *d)
{
    say(s, 1, "%s has ended its pairing with this computer. Add it again to use it.", dev_name(d));
    d->removing = 1;
    d->failed = 1;
    s->ops.store_delete(s->ops.ctx, d->rec.addr);
    close_link(s, d);
}

static void channels_step(struct bt_stack *s, struct bt_dev *d)
{
    if (d->state != DS_CHANNELS)
        return;
    if (d->ctrl != BT_NO_CHAN && d->intr != BT_NO_CHAN) {
        setup(s, d);
        return;
    }
    if (!d->opener)
        return;
    /* control first, then interrupt (HID profile 1.0, 7.2.2) */
    if (l2cap_find(s, d->conn, PSM_HID_CTRL) < 0) {
        if (l2cap_connect(s, d->conn, PSM_HID_CTRL) < 0)
            mgr_fail(s, d, "no free channel.");
    } else if (d->ctrl != BT_NO_CHAN && l2cap_find(s, d->conn, PSM_HID_INTR) < 0) {
        if (l2cap_connect(s, d->conn, PSM_HID_INTR) < 0)
            mgr_fail(s, d, "no free channel.");
    }
}

static void channels_begin(struct bt_stack *s, struct bt_dev *d)
{
    d->state = DS_CHANNELS;
    d->deadline = bt_after(s, d->opener ? T_CHANNELS : T_GRACE);
    if (d->adding)
        bt_set_status(s, BS_ADDING, "Connecting to %s...", dev_name(d));
    channels_step(s, d);
}

/* SDP is over, with or without a record: on to the HID channels */
static int is_other(const struct bt_dev *d)
{
    return (d->rec.flags & BT_RF_OTHER) != 0;
}

/* A device that is no mouse or keyboard is paired and its link is up and
 * encrypted: that is all there is for it. The link stays until the device
 * or the user ends it; whatever the device tries to open on it is refused
 * (mgr_l2cap_incoming). */
static void other_ready(struct bt_stack *s, struct bt_dev *d)
{
    d->state = DS_CONNECTED;
    d->deadline = 0;
    bt_logf(s, "%a: paired and connected; not a mouse or keyboard, nothing more is done with it", d->rec.addr);
    if (d->adding) {
        const struct bt_sdp_result *r = &s->sdp.res;
        char list[200];
        unsigned i, n = 0;

        list[0] = 0;
        for (i = 0; i < r->nsvc; i++) {
            const char *name = sdp_service_name(r->svc[i]);
            bt_logf(s, "%a: service %04x %s", d->rec.addr, (unsigned)r->svc[i], name ? name : "");
            if (name && n + 2 < sizeof(list) - 40) {
                bt_fmt(list + n, sizeof(list) - n, "%s%s", n ? ", " : "", name);
                while (list[n])
                    n++;
            }
        }
        d->adding = 0;
        d->is_new = 0;
        s->ops.store_save(s->ops.ctx, &d->rec);
        if (list[0])
            bt_set_status(s, BS_READY, "%s is paired. It offers: %s. This version can only use mice and keyboards.",
                          dev_name(d), list);
        else
            bt_set_status(s, BS_READY, "%s is paired. This version can only use mice and keyboards.", dev_name(d));
        bt_notify(s, BT_N_ALERT);
    } else if (d->by_user)
        say(s, 0, "%s is connected. This version cannot use it.", dev_name(d));
    d->by_user = 0;
    bt_notify(s, BT_N_DEVICES);
}

static void sdp_over(struct bt_stack *s, struct bt_dev *d, int ok)
{
    int ch = l2cap_find(s, d->conn, PSM_SDP);
    if (is_other(d)) {
        if (!ok)
            bt_logf(s, "%a: it did not say which services it has", d->rec.addr);
        sdp_abort(s);
        if (ch >= 0)
            l2cap_disconnect(s, (unsigned)ch);
        other_ready(s, d);
        return;
    }
    if (ok) {
        const struct bt_sdp_result *r = &s->sdp.res;
        d->rec.flags = r->flags;
        d->rec.vendor = r->vendor;
        d->rec.product = r->product;
        d->rec.version = r->version;
        d->rec.desc_len = r->desc_len;
        bt_copy(d->rec.desc, r->desc, r->desc_len);
        if (!d->rec.name[0])
            bt_copy(d->rec.name, r->name, BT_NAME_MAX);
        bt_logf(s, "%a: HID record: descriptor %u bytes, flags %02x, vendor %04x product %04x",
                d->rec.addr, (unsigned)r->desc_len, (unsigned)r->flags, (unsigned)r->vendor, (unsigned)r->product);
    } else {
        d->rec.flags = 0;
        d->rec.desc_len = 0;
        bt_logf(s, "%a: no HID record read", d->rec.addr);
    }
    sdp_abort(s);
    if (ch >= 0)
        l2cap_disconnect(s, (unsigned)ch);
    channels_begin(s, d);
}

void mgr_sdp_done(struct bt_stack *s, int ok)
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (s->dev[i].used && s->dev[i].state == DS_SDP) {
            sdp_over(s, &s->dev[i], ok);
            return;
        }
}

/* the link is authenticated and encrypted */
static void secure(struct bt_stack *s, struct bt_dev *d)
{
    l2cap_security(s, d->conn, 1);
    if (!d->adding) {
        if (is_other(d))
            other_ready(s, d);
        else
            channels_begin(s, d);           /* what SDP would say is stored */
        return;
    }
    bt_set_status(s, BS_ADDING, "Reading what %s can do...", dev_name(d));
    d->state = DS_SDP;
    d->deadline = bt_after(s, T_SDP);
    if (l2cap_connect(s, d->conn, PSM_SDP) < 0)
        sdp_over(s, d, 0);
}

void mgr_auth_done(struct bt_stack *s, unsigned ci, unsigned status)
{
    struct bt_dev *d = mgr_by_conn(s, ci);
    if (!d || d->state != DS_AUTH)
        return;
    pair_prompt_clear(s, d->rec.addr);
    if (status == 0) {
        if (!d->rec.has_key) {
            mgr_fail(s, d, "pairing gave no link key.");
            return;
        }
        d->state = DS_ENCRYPT;
        d->deadline = bt_after(s, T_ENCRYPT);
        if (s->conn[ci].encrypted)
            secure(s, d);                   /* the device switched it on already */
        else
            host_encrypt(s, ci);
        return;
    }
    if (d->adding) {
        if (status == 0x05 && d->auto_pin) {
            bt_copy(s->no_auto_pin, d->rec.addr, 6);
            mgr_fail(s, d, "its PIN is not 0000. Add it again and type the PIN from its manual.");
        } else if (status == 0x05)
            mgr_fail(s, d, "pairing failed (a wrong PIN or passkey, or refused on the device).");
        else if (status == 0x06)
            mgr_fail(s, d, "pairing was refused or stopped.");
        else
            mgr_fail(s, d, hci_status_text(status));
        return;
    }
    if (status == 0x05 || status == 0x06) {
        /* The device does not have our key any more: it was reset, or
         * paired with another computer. The key is of no use; with it gone
         * the device can be added again. */
        d->rec.has_key = 0;
        bt_zero(d->rec.key, 16);
        s->ops.store_save(s->ops.ctx, &d->rec);
        d->failed = 1;
        say(s, 1, "%s no longer accepts this computer (it was reset or paired elsewhere). "
            "Put it in pairing mode, search, and add it again.", dev_name(d));
        close_link(s, d);
        return;
    }
    mgr_fail(s, d, hci_status_text(status));
}

void mgr_enc_done(struct bt_stack *s, unsigned ci, unsigned status, int on)
{
    struct bt_dev *d = mgr_by_conn(s, ci);
    int kb;
    if (!d)
        return;
    kb = hci_cod_is_keyboard(d->rec.cod);
    if (d->state == DS_ENCRYPT) {
        if (!status && on)
            secure(s, d);
        else if (!kb) {
            /* The HID profile lets a mouse do without encryption, and old
             * ones cannot do it. What a keyboard sends must be encrypted. */
            bt_logf(s, "%a: no encryption (status %02x); carrying on, it is not a keyboard", d->rec.addr, status);
            secure(s, d);
        } else
            mgr_fail(s, d, "the link could not be encrypted.");
    } else if (!status && !on && kb && d->state > DS_ENCRYPT && d->state != DS_CLOSING)
        mgr_fail(s, d, "encryption was switched off.");
    /* Encryption that the device switched on before we asked is noted in
     * the link (host.c) and found there by mgr_auth_done. */
}

void mgr_key(struct bt_stack *s, const u8 addr[6], const u8 key[16], unsigned type)
{
    struct bt_dev *d = mgr_find(s, addr);
    if (!d || (!d->adding && !d->rec.has_key))
        return;
    bt_copy(d->rec.key, key, 16);
    d->rec.key_type = (u8)type;
    d->rec.has_key = 1;
    if (!d->adding)                         /* a new key for a device we have: keep it */
        s->ops.store_save(s->ops.ctx, &d->rec);
}

int mgr_l2cap_incoming(struct bt_stack *s, unsigned ci, unsigned psm)
{
    struct bt_dev *d = mgr_by_conn(s, ci);
    if (!d || (psm != PSM_HID_CTRL && psm != PSM_HID_INTR) || is_other(d))
        return L2CAP_REFUSE_PSM;            /* we offer no services, not even SDP */
    if (l2cap_find(s, ci, psm) >= 0)
        return L2CAP_REFUSE_RES;
    switch (d->state) {
    case DS_AUTH:
    case DS_ENCRYPT:
        return L2CAP_PENDING;               /* answered when the link is encrypted */
    case DS_SDP:
    case DS_CHANNELS:
        return L2CAP_ACCEPT;
    }
    return L2CAP_REFUSE_RES;
}

void mgr_l2cap_open(struct bt_stack *s, unsigned ch)
{
    struct bt_chan *c = &s->chan[ch];
    struct bt_dev *d = mgr_by_conn(s, c->conn);

    if (!d || d->state == DS_CLOSING) {
        l2cap_disconnect(s, ch);
        return;
    }
    if (c->psm == PSM_SDP) {
        if (d->state == DS_SDP && is_other(d))
            sdp_start_services(s, ch);
        else if (d->state == DS_SDP)
            sdp_start(s, ch);
        else
            l2cap_disconnect(s, ch);
        return;
    }
    if (c->psm == PSM_HID_CTRL)
        d->ctrl = (u8)ch;
    else
        d->intr = (u8)ch;
    channels_step(s, d);
}

void mgr_l2cap_closed(struct bt_stack *s, unsigned ci, unsigned psm, unsigned ch)
{
    struct bt_dev *d = mgr_by_conn(s, ci);
    if (!d)
        return;
    if (psm == PSM_SDP) {
        if (d->state == DS_SDP)
            sdp_over(s, d, 0);              /* refused or lost: go on without the record */
        return;
    }
    if (d->ctrl == ch)
        d->ctrl = BT_NO_CHAN;
    if (d->intr == ch)
        d->intr = BT_NO_CHAN;
    switch (d->state) {
    case DS_CHANNELS:
    case DS_SETUP:
        mgr_fail(s, d, "it refused or closed a HID channel.");
        break;
    case DS_CONNECTED:
        /* A device that goes to sleep closes its channels and then the
         * link. We close the link ourselves and wait for it to come back. */
        bt_logf(s, "%a: the device closed a HID channel", d->rec.addr);
        input_release(s, d);
        close_link(s, d);
        break;
    }
}

void mgr_l2cap_data(struct bt_stack *s, unsigned ch, const u8 *data, unsigned len)
{
    struct bt_chan *c = &s->chan[ch];
    struct bt_dev *d = mgr_by_conn(s, c->conn);
    if (c->psm == PSM_SDP)
        sdp_rx(s, ch, data, len);
    else if (d && (d->ctrl == ch || d->intr == ch))
        hidp_rx(s, d, c->psm, data, len);
}

void mgr_tick(struct bt_stack *s)
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++) {
        struct bt_dev *d = &s->dev[i];
        if (!d->used || !bt_due(s, d->deadline))
            continue;
        d->deadline = 0;
        switch (d->state) {
        case DS_AUTH:
            mgr_fail(s, d, d->adding ? "pairing took too long." : "authentication took too long.");
            break;
        case DS_ENCRYPT:
            mgr_fail(s, d, "the link could not be encrypted.");
            break;
        case DS_SDP:
            bt_logf(s, "%a: SDP took too long", d->rec.addr);
            sdp_over(s, d, 0);
            break;
        case DS_CHANNELS:
            if (!d->opener) {
                d->opener = 1;
                d->deadline = bt_after(s, T_CHANNELS);
                channels_step(s, d);
            } else
                mgr_fail(s, d, "it did not open its HID channels.");
            break;
        case DS_SETUP:
            mgr_fail(s, d, "it did not answer SET_PROTOCOL.");
            break;
        }
    }
}

void mgr_ready(struct bt_stack *s)
{
    bt_notify(s, BT_N_DEVICES);
}

/* ---------------------------------------------------------- for the owner */

void bts_load(struct bt_stack *s, const struct bt_record *r)
{
    unsigned i;
    if (mgr_find(s, r->addr))
        return;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (!s->dev[i].used) {
            dev_clear(&s->dev[i]);
            s->dev[i].used = 1;
            s->dev[i].rec = *r;
            if (s->dev[i].rec.desc_len > HID_DESC_MAX)
                s->dev[i].rec.desc_len = 0;
            s->dev[i].rec.name[BT_NAME_MAX - 1] = 0;
            return;
        }
}

int bts_add(struct bt_stack *s, const struct bt_found *f)
{
    struct bt_dev *d = mgr_find(s, f->addr);
    unsigned i;
    int ci;

    if (s->state != BS_READY && s->state != BS_SEARCHING && s->state != BS_NAMING)
        return -1;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (s->dev[i].used && s->dev[i].adding)
            return -1;
    if (d && d->state != DS_IDLE) {
        say(s, 0, "%s is connected already. Remove it first to pair it again.", dev_name(d));
        return -1;
    }
    if (!d) {
        for (i = 0; i < BT_MAX_DEV && s->dev[i].used; i++)
            ;
        if (i == BT_MAX_DEV) {
            say(s, 0, "There is room for %d devices. Remove one first.", BT_MAX_DEV);
            return -1;
        }
        d = &s->dev[i];
        dev_clear(d);
        d->used = 1;
        d->is_new = 1;
        bt_copy(d->rec.addr, f->addr, 6);
    } else if (d->rec.has_key) {
        /* paired before: the old key is no good for pairing afresh */
        d->rec.has_key = 0;
        bt_zero(d->rec.key, 16);
        s->ops.store_save(s->ops.ctx, &d->rec);
    }
    if (f->name[0])
        bt_fmt(d->rec.name, sizeof(d->rec.name), "%s", f->name);
    d->rec.cod = (u32)f->cod;
    /* Anything can be paired. Only a mouse or a keyboard (the class of
     * device says which a device is) is then set up for use; the rest is
     * marked, asked what it is, and left connected. */
    if (!hci_cod_is_keyboard(f->cod) && !hci_cod_is_pointer(f->cod))
        d->rec.flags = BT_RF_OTHER;
    else
        d->rec.flags = 0;
    search_stop(s);
    ci = host_connect(s, f->addr, f->psrm, f->clock);
    if (ci < 0) {
        if (d->is_new)
            dev_clear(d);
        say(s, 0, "Too many connections. Try again in a moment.");
        return -1;
    }
    s->result[0] = 0;
    d->adding = 1;
    d->opener = 1;
    d->failed = 0;
    d->conn = (u8)ci;
    d->state = DS_PAGING;
    bt_set_status(s, BS_ADDING, "Connecting to %s...", dev_name(d));
    bt_notify(s, BT_N_DEVICES);
    return 0;
}

void bts_add_cancel(struct bt_stack *s)
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++) {
        struct bt_dev *d = &s->dev[i];
        if (!d->used || !d->adding || d->failed)
            continue;
        d->failed = 1;
        bt_fmt(s->result, sizeof(s->result), "Adding %s was stopped.", dev_name(d));
        bt_logf(s, "%a: adding stopped by the user", d->rec.addr);
        close_link(s, d);
    }
}

int bts_connect(struct bt_stack *s, const u8 addr[6])
{
    struct bt_dev *d = mgr_find(s, addr);
    int ci;
    if (s->state != BS_READY || !d || d->state != DS_IDLE || !d->rec.has_key || d->removing)
        return -1;
    ci = host_connect(s, addr, 1, 0);       /* page scan mode R1: what a device uses when we know no better */
    if (ci < 0)
        return -1;
    d->conn = (u8)ci;
    d->state = DS_PAGING;
    d->opener = 1;
    d->by_user = 1;
    d->failed = 0;
    say(s, 0, "Connecting to %s...", dev_name(d));
    bt_notify(s, BT_N_DEVICES);
    return 0;
}

int bts_remove(struct bt_stack *s, const u8 addr[6])
{
    struct bt_dev *d = mgr_find(s, addr);
    if (!d || d->removing)
        return -1;
    bt_logf(s, "%a: removed by the user", addr);
    say(s, 0, "%s is removed.", dev_name(d));
    d->removing = 1;
    d->failed = 1;
    s->ops.store_delete(s->ops.ctx, addr);
    /* tell a connected device that the pairing is over, so that it stops
     * trying to come back */
    if (d->state == DS_CONNECTED)
        hidp_unplug(s, d);
    close_link(s, d);
    return 0;
}

int bts_dev_listed(const struct bt_dev *d)
{
    return d->used && !d->removing && !(d->adding && d->is_new);
}

const char *bts_dev_state_text(const struct bt_dev *d)
{
    switch (d->state) {
    case DS_IDLE: return !d->rec.has_key ? "Pair again" : is_other(d) ? "Paired, not usable" : "Not connected";
    case DS_CONNECTED: return is_other(d) ? "Connected, not used" : "Connected";
    case DS_CLOSING: return "Disconnecting";
    }
    return "Connecting";
}

int bts_connected_count(const struct bt_stack *s)
{
    int i, n = 0;
    for (i = 0; i < BT_MAX_DEV; i++)
        n += s->dev[i].used && s->dev[i].state == DS_CONNECTED && !is_other(&s->dev[i]);
    return n;
}
