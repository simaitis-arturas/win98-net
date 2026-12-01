/* host.c - the HCI host (Bluetooth Core 2.1, volume 2 part E): bringing the
 * controller up, sending it commands one at a time, links, ACL data with
 * its flow control, and the device search. Written from the specification.
 * See bt.h for how the layers fit together. */
#include "bt.h"
#include "w98bt_api.h"

#define SEARCH_MS       30000       /* a search lasts this long, unless stopped */
#define MAX_EARLY       20          /* give up after this many cut-short inquiries */
#define NAME_TIMEOUT    8000
#define T_CONNECTING    60000       /* the controller reports a new link, or that there is none */
#define T_CLOSING       5000        /* it reports a link closed */

enum {
    UP_RESET, UP_VERSION, UP_ADDR, UP_FEATURES, UP_BUFFERS, UP_EVENT_MASK, UP_SSP,
    UP_INQ_MODE, UP_NAME, UP_COD, UP_POLICY, UP_SCAN, UP_DONE
};

static void up_send(struct bt_stack *s);
static void cmd_finish(struct bt_stack *s, unsigned op, unsigned status, const u8 *r, unsigned rl);
static void tx_pump(struct bt_stack *s);

/* --------------------------------------------------------------- commands */

/* The controller takes one command and answers it before the next goes
 * out. That is slower than its credit count would allow, and never wrong. */
static void cmd_pump(struct bt_stack *s)
{
    while (!s->cmd_out && s->cq_count && !s->dead) {
        struct bt_cmd *c = &s->cq[s->cq_head];
        u8 pkt[3 + 255];
        unsigned len = hci_build_cmd(pkt, c->op, c->p, c->len);

        /* link keys and PINs stay out of the log */
        if (c->op == HCI_LINK_KEY_REPLY || c->op == HCI_PIN_CODE_REPLY)
            bt_logf(s, "cmd %04x %s: %a", c->op, hci_cmd_name(c->op), c->p);
        else
            bt_logf(s, "cmd %04x %s: %h", c->op, hci_cmd_name(c->op), c->p, (unsigned)c->len);
        s->cmd_out = 1;
        s->cmd_op = c->op;
        s->cmd_tag = c->tag;
        s->cmd_deadline = bt_after(s, c->op == HCI_RESET ? 5000 : 4000);
        s->cq_head = (u8)((s->cq_head + 1) % BT_CMD_QUEUE);
        s->cq_count--;
        if (s->ops.send_cmd(s->ops.ctx, pkt, len) != 0) {
            bt_logf(s, "sending command %04x failed", s->cmd_op);
            s->dead = 1;
        }
    }
}

void host_cmd(struct bt_stack *s, unsigned op, const void *params, unsigned n, unsigned tag)
{
    struct bt_cmd *c;
    if (s->cq_count == BT_CMD_QUEUE || n > 255) {
        bt_logf(s, "command queue full: %04x dropped", op);
        return;
    }
    c = &s->cq[(s->cq_head + s->cq_count) % BT_CMD_QUEUE];
    c->op = (u16)op;
    c->len = (u8)n;
    c->tag = (u8)tag;
    bt_copy(c->p, params, n);
    s->cq_count++;
    cmd_pump(s);
}

/* ---------------------------------------------------------------- bring-up */

static void up_send(struct bt_stack *s)
{
    u8 p[248];
    switch (s->up) {
    case UP_RESET:
        host_cmd(s, HCI_RESET, 0, 0, 0);
        break;
    case UP_VERSION:
        host_cmd(s, HCI_READ_LOCAL_VERSION, 0, 0, 0);
        break;
    case UP_ADDR:
        host_cmd(s, HCI_READ_BD_ADDR, 0, 0, 0);
        break;
    case UP_FEATURES:
        host_cmd(s, HCI_READ_LOCAL_FEATURES, 0, 0, 0);
        break;
    case UP_BUFFERS:
        host_cmd(s, HCI_READ_BUFFER_SIZE, 0, 0, 0);
        break;
    case UP_EVENT_MASK:
        /* Extended inquiry results and the simple pairing events are not in
         * the default event mask: enable all events of Bluetooth 2.1. */
        bt_copy(p, "\xFF\xFF\xFF\xFF\xFF\xFF\xFF\x1F", 8);
        host_cmd(s, HCI_SET_EVENT_MASK, p, 8, 0);
        break;
    case UP_SSP:
        /* Simple pairing must be switched on by the host. A controller
         * older than 2.1 does not have it (features, byte 6 bit 3). */
        if (!(s->features[6] & 0x08)) {
            s->up++;
            up_send(s);
            break;
        }
        p[0] = 1;
        host_cmd(s, HCI_WRITE_SIMPLE_PAIRING, p, 1, 0);
        break;
    case UP_INQ_MODE:
        /* search results with names (extended), else with signal strength */
        p[0] = s->inq_mode;
        host_cmd(s, HCI_WRITE_INQUIRY_MODE, p, 1, 0);
        break;
    case UP_NAME: {
        unsigned i;
        bt_zero(p, 248);
        for (i = 0; s->local_name[i]; i++)
            p[i] = (u8)s->local_name[i];
        host_cmd(s, HCI_WRITE_LOCAL_NAME, p, 248, 0);
        break;
    }
    case UP_COD:
        bt_copy(p, "\x0C\x01\x00", 3);          /* computer: laptop */
        host_cmd(s, HCI_WRITE_CLASS_OF_DEVICE, p, 3, 0);
        break;
    case UP_POLICY:
        /* What a new link may do: change roles, and sniff. Mice and
         * keyboards go to sniff mode by themselves to save their battery;
         * the controller must be allowed to agree. */
        put16(p, 0x0005);
        host_cmd(s, HCI_WRITE_DEFAULT_LINK_POLICY, p, 2, 0);
        break;
    case UP_SCAN:
        host_scan_enable(s);
        break;
    case UP_DONE:
        bt_set_status(s, BS_READY, "Ready.");
        mgr_ready(s);
        break;
    }
}

/* Page scan only: paired devices can connect to us, and nobody finds this
 * computer in a search. We do the searching. */
void host_scan_enable(struct bt_stack *s)
{
    u8 scan = 0x02;
    host_cmd(s, HCI_WRITE_SCAN_ENABLE, &scan, 1, 0);
}

static void up_done(struct bt_stack *s, unsigned status, const u8 *r, unsigned rl)
{
    switch (s->up) {
    case UP_RESET:
        if (status) {
            s->dead = 1;
            return;
        }
        break;
    case UP_VERSION:
        if (!status && rl >= 8)
            bt_logf(s, "radio: Bluetooth %s, %s, LMP subversion %04x", hci_version_text(r[0]),
                    hci_manufacturer(get16(r + 4)), get16(r + 6));
        break;
    case UP_ADDR:
        if (!status && rl >= 6) {
            hci_addr_text(r, s->local_addr);
            bt_logf(s, "radio address %s", s->local_addr);
        }
        break;
    case UP_FEATURES:
        if (!status && rl >= 8)
            bt_copy(s->features, r, 8);
        break;
    case UP_BUFFERS:
        if (!status && rl >= 7) {
            s->acl_mtu = get16(r);
            s->acl_total = get16(r + 3);
        }
        /* without an answer: the smallest a controller may have */
        if (s->acl_mtu == 0)
            s->acl_mtu = 27;
        if (s->acl_total == 0)
            s->acl_total = 1;
        bt_logf(s, "radio buffers: %u x %u bytes ACL", s->acl_total, s->acl_mtu);
        if (s->acl_mtu > BT_TX_MAX)
            s->acl_mtu = BT_TX_MAX;
        s->acl_free = s->acl_total;
        break;
    case UP_EVENT_MASK:
        if (status)
            s->inq_mode = 1;
        break;
    case UP_SSP:
        s->ssp = !status;
        bt_logf(s, "simple pairing %s", s->ssp ? "on" : "refused by the radio");
        break;
    case UP_INQ_MODE:
        if (status && s->inq_mode > 0) {
            s->inq_mode--;
            up_send(s);
            return;
        }
        bt_logf(s, "inquiry mode %u", s->inq_mode);
        break;
    }
    s->up++;
    up_send(s);
}

/* ------------------------------------------------------------------ links */

static struct bt_conn *conn_by_handle(struct bt_stack *s, unsigned handle, unsigned *ci)
{
    unsigned i;
    for (i = 0; i < BT_MAX_CONN; i++)
        if ((s->conn[i].state == CS_OPEN || s->conn[i].state == CS_CLOSING) && s->conn[i].handle == handle) {
            *ci = i;
            return &s->conn[i];
        }
    return 0;
}

int host_conn_by_addr(struct bt_stack *s, const u8 addr[6])
{
    int i;
    for (i = 0; i < BT_MAX_CONN; i++)
        if (s->conn[i].state != CS_FREE && bt_same(s->conn[i].addr, addr, 6))
            return i;
    return -1;
}

static int conn_alloc(struct bt_stack *s, const u8 addr[6], unsigned state)
{
    int i;
    for (i = 0; i < BT_MAX_CONN; i++)
        if (s->conn[i].state == CS_FREE) {
            bt_zero(&s->conn[i], sizeof(s->conn[i]));
            s->conn[i].state = (u8)state;
            bt_copy(s->conn[i].addr, addr, 6);
            return i;
        }
    return -1;
}

int host_connect(struct bt_stack *s, const u8 addr[6], unsigned psrm, unsigned clock)
{
    u8 p[13];
    int ci;
    if (host_conn_by_addr(s, addr) >= 0)
        return -1;
    ci = conn_alloc(s, addr, CS_PAGING);
    if (ci < 0)
        return -1;
    bt_copy(p, addr, 6);
    put16(p + 6, 0xCC18);                   /* DM1, DH1, DM3, DH3, DM5, DH5 */
    p[8] = (u8)psrm;
    p[9] = 0;
    put16(p + 10, clock ? (clock | 0x8000) : 0);    /* the clock offset a search gave, if any */
    p[12] = 1;                              /* the device may ask to become master */
    s->conn[ci].deadline = bt_after(s, T_CONNECTING);
    host_cmd(s, HCI_CREATE_CONNECTION, p, 13, (unsigned)ci + 1);
    return ci;
}

void host_disconnect(struct bt_stack *s, unsigned ci, unsigned reason)
{
    struct bt_conn *c = &s->conn[ci];
    u8 p[3];
    if (c->state != CS_OPEN)
        return;
    put16(p, c->handle);
    p[2] = (u8)reason;
    c->state = CS_CLOSING;
    c->deadline = bt_after(s, T_CLOSING);
    host_cmd(s, HCI_DISCONNECT, p, 3, ci + 1);
}

void host_auth(struct bt_stack *s, unsigned ci)
{
    u8 p[2];
    put16(p, s->conn[ci].handle);
    host_cmd(s, HCI_AUTH_REQUESTED, p, 2, ci + 1);
}

void host_encrypt(struct bt_stack *s, unsigned ci)
{
    u8 p[3];
    put16(p, s->conn[ci].handle);
    p[2] = 1;
    host_cmd(s, HCI_SET_CONN_ENCRYPTION, p, 3, ci + 1);
}

/* a link is gone: the layers above let go of it, its queued data too */
static void conn_closed(struct bt_stack *s, unsigned ci, unsigned reason)
{
    struct bt_conn *c = &s->conn[ci];
    unsigned i, kept = 0;

    /* The controller drops what it still held for the link and does not
     * report those packets as completed (volume 2 part E, 4.3): its
     * buffers are free again. */
    s->acl_free = (u16)(s->acl_free + c->tx_pending);
    if (s->acl_free > s->acl_total)
        s->acl_free = s->acl_total;
    for (i = 0; i < s->tx_count; i++) {
        unsigned from = (s->tx_head + i) % BT_TX_FRAMES, to = (s->tx_head + kept) % BT_TX_FRAMES;
        if (s->txq[from].conn == ci)
            continue;
        if (from != to)
            s->txq[to] = s->txq[from];
        kept++;
    }
    s->tx_count = (u8)kept;
    /* The device's owner lets go first, so that the channels can go
     * without anybody trying to open new ones on a dead link. */
    c->state = CS_CLOSING;
    mgr_conn_down(s, ci, reason);
    l2cap_conn_closed(s, ci);
    c->state = CS_FREE;
    tx_pump(s);
}

static void ev_conn_complete(struct bt_stack *s, const u8 *ev, unsigned len)
{
    unsigned status, handle;
    int ci;
    if (len < 13)
        return;
    status = ev[2];
    handle = get16(ev + 3) & 0x0FFF;
    ci = host_conn_by_addr(s, ev + 5);
    if (ev[11] != 1 || ci < 0 || (s->conn[ci].state != CS_PAGING && s->conn[ci].state != CS_ACCEPTING)) {
        /* not a link we asked for or accepted: nothing may stay open */
        if (!status) {
            u8 p[3];
            put16(p, handle);
            p[2] = 0x13;
            host_cmd(s, HCI_DISCONNECT, p, 3, 0);
        }
        return;
    }
    if (status) {
        mgr_conn_failed(s, (unsigned)ci, status);
        s->conn[ci].state = CS_FREE;
        return;
    }
    s->conn[ci].state = CS_OPEN;
    s->conn[ci].deadline = 0;
    s->conn[ci].handle = (u16)handle;
    mgr_conn_up(s, (unsigned)ci);
}

static void ev_conn_request(struct bt_stack *s, const u8 *ev, unsigned len)
{
    u8 p[7];
    int ci = -1;
    unsigned reason = 0x0F;                 /* refused: unacceptable address */
    if (len < 12)
        return;
    bt_copy(p, ev + 2, 6);
    if (ev[11] == 1 && host_conn_by_addr(s, ev + 2) < 0 && mgr_conn_request(s, ev + 2)) {
        ci = conn_alloc(s, ev + 2, CS_ACCEPTING);
        reason = 0x0D;                      /* refused: no room */
    }
    if (ci < 0) {
        bt_logf(s, "refusing a connection request from %a", ev + 2);
        p[6] = (u8)reason;
        host_cmd(s, HCI_REJECT_CONN_REQUEST, p, 7, 0);
        return;
    }
    s->conn[ci].incoming = 1;
    s->conn[ci].deadline = bt_after(s, T_CONNECTING);
    /* Role 0: we ask to be master of the link, as a HID host should be
     * (it may have several devices; a master of each needs no scatternet).
     * FreeBSD's ng_hci accepts the same way. */
    p[6] = 0x00;
    host_cmd(s, HCI_ACCEPT_CONN_REQUEST, p, 7, (unsigned)ci + 1);
}

/* ------------------------------------------------------------- ACL, sending */

int host_send(struct bt_stack *s, unsigned ci, const u8 *frame, unsigned len)
{
    unsigned at;
    if (ci >= BT_MAX_CONN || s->conn[ci].state != CS_OPEN)
        return -1;
    if (len > BT_TX_MAX || s->tx_count == BT_TX_FRAMES) {
        bt_logf(s, "send queue full: a frame of %u bytes dropped", len);
        return -1;
    }
    at = (s->tx_head + s->tx_count) % BT_TX_FRAMES;
    s->txq[at].conn = (u8)ci;
    s->txq[at].len = (u16)len;
    s->txq[at].off = 0;
    bt_copy(s->txq[at].d, frame, len);
    s->tx_count++;
    tx_pump(s);
    return 0;
}

/* Hands the controller as many packets as it has buffers free. A frame
 * longer than its ACL size goes in pieces: the first marked as a start, the
 * rest as continuations. The buffers come back with Number Of Completed
 * Packets. */
static void tx_pump(struct bt_stack *s)
{
    while (s->tx_count && s->acl_free && !s->dead) {
        u8 pkt[4 + BT_TX_MAX];
        unsigned at = s->tx_head, n = s->txq[at].len - s->txq[at].off;
        struct bt_conn *c = &s->conn[s->txq[at].conn];

        if (n > s->acl_mtu)
            n = s->acl_mtu;
        put16(pkt, c->handle | (s->txq[at].off ? 0x1000 : 0x2000));
        put16(pkt + 2, n);
        bt_copy(pkt + 4, s->txq[at].d + s->txq[at].off, n);
        if (s->debug)
            bt_logf(s, "acl -> %h", pkt, 4 + n);
        s->acl_free--;
        c->tx_pending++;
        s->txq[at].off = (u16)(s->txq[at].off + n);
        if (s->txq[at].off == s->txq[at].len) {
            s->tx_head = (u8)((s->tx_head + 1) % BT_TX_FRAMES);
            s->tx_count--;
        }
        if (s->ops.send_acl(s->ops.ctx, pkt, 4 + n) != 0) {
            bt_logf(s, "sending data failed");
            s->dead = 1;
        }
    }
}

static void ev_num_completed(struct bt_stack *s, const u8 *ev, unsigned len)
{
    unsigned i, n = len >= 3 ? ev[2] : 0;
    for (i = 0; i < n && 3 + 4 * i + 4 <= len; i++) {
        unsigned ci, done = get16(ev + 3 + 4 * i + 2);
        struct bt_conn *c = conn_by_handle(s, get16(ev + 3 + 4 * i) & 0x0FFF, &ci);
        if (!c)
            continue;
        if (done > c->tx_pending)
            done = c->tx_pending;           /* never more than we sent */
        c->tx_pending = (u8)(c->tx_pending - done);
        s->acl_free = (u16)(s->acl_free + done);
    }
    tx_pump(s);
}

/* ----------------------------------------------------------- ACL, receiving */

/* One ACL packet. L2CAP frames arrive cut to the controller's ACL size; the
 * length at the start of the frame says when it is whole. Anything that
 * does not fit is thrown away up to the next start. */
static void rx_acl(struct bt_stack *s, const u8 *pkt, unsigned len)
{
    unsigned ci, flags, n, want;
    struct bt_conn *c;

    if (len < 4)
        return;
    n = get16(pkt + 2);
    flags = pkt[1] >> 4;
    c = conn_by_handle(s, get16(pkt) & 0x0FFF, &ci);
    if (s->debug)
        bt_logf(s, "acl <- %h", pkt, len);
    if (n != len - 4 || !c || (flags & 0x0C)) {     /* wrong length, unknown link, broadcast */
        bt_logf(s, "acl packet dropped (%u bytes, header %h)", len, pkt, 4u);
        return;
    }
    pkt += 4;
    if ((flags & 3) != 1) {                 /* start of a frame (10, or 00 as newer controllers mark it) */
        if (c->rx_len)
            bt_logf(s, "l2cap: frame cut short, %u bytes dropped", (unsigned)c->rx_len);
        c->rx_len = 0;
        c->rx_drop = 0;
    } else if (c->rx_drop || c->rx_len == 0) {
        return;                             /* continuation of nothing */
    }
    if (c->rx_len + n > BT_RX_MAX) {
        bt_logf(s, "l2cap: frame too long, dropped");
        c->rx_len = 0;
        c->rx_drop = 1;
        return;
    }
    bt_copy(c->rx + c->rx_len, pkt, n);
    c->rx_len = (u16)(c->rx_len + n);
    if (c->rx_len < 4)
        return;                             /* the frame's own length is not in yet */
    want = 4u + get16(c->rx);
    if (want > BT_RX_MAX || c->rx_len > want) {
        bt_logf(s, "l2cap: bad frame length %u (have %u), dropped", want - 4, (unsigned)c->rx_len);
        c->rx_len = 0;
        c->rx_drop = 1;
        return;
    }
    if (c->rx_len == want) {
        c->rx_len = 0;
        l2cap_rx(s, ci, c->rx, want);
    }
}

/* ----------------------------------------------------------------- search */

static void names_next(struct bt_stack *s, int i);

static void search_finish(struct bt_stack *s)
{
    int n = s->found.count;
    s->sr.state = SR_IDLE;
    s->searches++;
    if (s->state != BS_SEARCHING && s->state != BS_NAMING)
        return;                             /* stopped to add a device: that has the status line */
    if (n)
        bt_set_status(s, BS_READY, "Found %d device%s.", n, n == 1 ? "" : "s");
    else if (s->sr.early)
        bt_set_status(s, BS_READY, "No devices found. The radio kept stopping its search early "
                  "(%d times, status %u: %s); see BTTRAY.LOG.",
                  s->sr.early, s->sr.early_status, hci_status_text(s->sr.early_status));
    else
        bt_set_status(s, BS_READY, "No devices found. Put the device in pairing mode and search again.");
}

/* Runs inquiries until SEARCH_MS have passed. The radio should search for
 * the whole length asked; when it reports the end early (a sign of trouble)
 * the search is started again for the time left, and each early end is
 * logged with the radio's status. */
static void inquiry_start(struct bt_stack *s)
{
    u8 q[5] = { 0x33, 0x8B, 0x9E, 0, 0 };   /* general inquiry, no result limit */
    u32 elapsed = s->now - s->sr.t0, units;

    if (s->sr.cancel || elapsed + 1500 >= SEARCH_MS || s->sr.early >= MAX_EARLY) {
        if (s->sr.cancel)
            search_finish(s);
        else
            names_next(s, 0);
        return;
    }
    units = (SEARCH_MS - elapsed) / 1280;
    q[3] = (u8)(units < 1 ? 1 : units > 0x30 ? 0x30 : units);
    s->sr.asked = q[3] * 1280u;
    s->sr.state = SR_INQ_SENT;
    host_cmd(s, HCI_INQUIRY, q, 5, 0);
}

static void search_pause(struct bt_stack *s, u32 ms)
{
    s->sr.state = SR_PAUSE;
    s->sr.until = bt_after(s, ms);
}

/* names the search results did not carry */
static void names_next(struct bt_stack *s, int i)
{
    for (; i < s->found.count && !s->sr.cancel; i++) {
        const struct bt_found *f = &s->found.dev[i];
        u8 p[10];
        if (f->name[0])
            continue;
        bt_set_status(s, BS_NAMING, "Asking device %d of %d for its name...", i + 1, s->found.count);
        bt_copy(p, f->addr, 6);
        p[6] = f->psrm;
        p[7] = 0;
        put16(p + 8, f->clock | 0x8000u);
        s->sr.name_i = i;
        s->sr.state = SR_NAME_SENT;
        host_cmd(s, HCI_REMOTE_NAME_REQUEST, p, 10, 0);
        return;
    }
    search_finish(s);
}

void bts_search(struct bt_stack *s)
{
    if (s->state != BS_READY || s->sr.state != SR_IDLE)
        return;
    devlist_clear(&s->found);
    bt_notify(s, BT_N_FOUND);
    bt_zero(&s->sr, sizeof(s->sr));
    s->sr.t0 = s->now;
    bt_set_status(s, BS_SEARCHING, "Searching for devices...");
    inquiry_start(s);
}

void bts_search_cancel(struct bt_stack *s)
{
    if (s->sr.state == SR_IDLE || s->sr.cancel)
        return;
    s->sr.cancel = 1;
    bt_logf(s, "search stopped by the user");
    switch (s->sr.state) {
    case SR_INQ_SENT:
        break;                              /* the answer to Inquiry ends it */
    case SR_INQ_RUNNING:
        host_cmd(s, HCI_INQUIRY_CANCEL, 0, 0, 0);
        search_finish(s);
        break;
    default:
        search_finish(s);
    }
}

/* ends a search at once and without a word, because a device is to be
 * added: a controller does not page while it inquires */
void search_stop(struct bt_stack *s)
{
    if (s->sr.state == SR_IDLE)
        return;
    if (s->sr.state == SR_INQ_SENT || s->sr.state == SR_INQ_RUNNING)
        host_cmd(s, HCI_INQUIRY_CANCEL, 0, 0, 0);
    s->sr.state = SR_IDLE;
    s->searches++;
}

void search_cmd_status(struct bt_stack *s, unsigned op, unsigned status)
{
    if (op == HCI_INQUIRY && s->sr.state == SR_INQ_SENT) {
        if (status) {
            bt_logf(s, "inquiry refused, status %u (%s)", status, hci_status_text(status));
            s->sr.early++;
            s->sr.early_status = status;
            search_pause(s, 500);
        } else if (s->sr.cancel) {
            host_cmd(s, HCI_INQUIRY_CANCEL, 0, 0, 0);
            search_finish(s);
        } else {
            s->sr.state = SR_INQ_RUNNING;
            s->sr.t1 = s->now;
        }
    } else if (op == HCI_REMOTE_NAME_REQUEST && s->sr.state == SR_NAME_SENT) {
        if (status)
            names_next(s, s->sr.name_i + 1);
        else {
            s->sr.state = SR_NAME_WAIT;
            s->sr.until = bt_after(s, NAME_TIMEOUT);
        }
    }
}

static void log_device(struct bt_stack *s, const struct bt_found *f, const char *what)
{
    char c[80];
    hci_cod_text(f->cod, c);
    if (f->has_rssi)
        bt_logf(s, "%s %a \"%s\" %s (class %06x) %d dBm", what, f->addr, f->name, c, (unsigned)f->cod, f->rssi);
    else
        bt_logf(s, "%s %a \"%s\" %s (class %06x)", what, f->addr, f->name, c, (unsigned)f->cod);
}

void search_event(struct bt_stack *s, const u8 *ev, unsigned len)
{
    struct bt_found f[8];
    int i, n = hci_parse_inquiry(ev, len, f, 8), changed = 0;

    for (i = 0; i < n; i++) {
        int added, k = devlist_merge(&s->found, &f[i], &added);
        if (added)
            log_device(s, &f[i], "found");
        changed |= k >= 0;
    }
    if (ev[0] == HCI_EV_REMOTE_NAME && len >= 9) {
        if (ev[2] == 0) {
            char name[249];
            unsigned k;
            for (k = 0; k < 248 && 9 + k < len && ev[9 + k]; k++)
                name[k] = (char)ev[9 + k];
            name[k] = 0;
            changed |= devlist_set_name(&s->found, ev + 3, name) >= 0;
            bt_logf(s, "name \"%s\"", name);
        }
        if (s->sr.state == SR_NAME_WAIT && s->sr.name_i < s->found.count &&
            bt_same(s->found.dev[s->sr.name_i].addr, ev + 3, 6))
            names_next(s, s->sr.name_i + 1);
    }
    if (ev[0] == HCI_EV_INQUIRY_COMPLETE && s->sr.state == SR_INQ_RUNNING) {
        u32 took = s->now - s->sr.t1;
        unsigned status = len >= 3 ? ev[2] : 0;
        if (took + 2000 < s->sr.asked) {
            s->sr.early++;
            s->sr.early_status = status;
            bt_logf(s, "inquiry ended early: after %u of %u ms, status %u (%s)",
                    took, s->sr.asked, status, hci_status_text(status));
            search_pause(s, 300);
        } else {
            bt_logf(s, "inquiry finished after %u ms, status %u", took, status);
            inquiry_start(s);
        }
    }
    if (changed)
        bt_notify(s, BT_N_FOUND);
}

void search_tick(struct bt_stack *s)
{
    switch (s->sr.state) {
    case SR_INQ_SENT:
    case SR_INQ_RUNNING: {
        u32 left = SEARCH_MS - (s->now - s->sr.t0);
        if (left > SEARCH_MS)
            left = 0;
        if (left / 1000 != s->sr.shown && !s->sr.cancel) {
            int n = s->found.count;
            s->sr.shown = left / 1000;
            if (n)
                bt_set_status_quiet(s, BS_SEARCHING, "Searching for devices... %u s left, %d found so far.",
                                s->sr.shown + 1, n);
            else
                bt_set_status_quiet(s, BS_SEARCHING, "Searching for devices... %u s left.", s->sr.shown + 1);
        }
        if (s->sr.state == SR_INQ_RUNNING && s->now - s->sr.t1 >= s->sr.asked + 5000) {
            bt_logf(s, "no end-of-search from the radio");
            host_cmd(s, HCI_INQUIRY_CANCEL, 0, 0, 0);
            inquiry_start(s);
        }
        break;
    }
    case SR_PAUSE:
        if (bt_due(s, s->sr.until))
            inquiry_start(s);
        break;
    case SR_NAME_WAIT:
        if (bt_due(s, s->sr.until))
            names_next(s, s->sr.name_i + 1);
        break;
    }
}

/* ------------------------------------------------------------------ events */

/* the answer to the command that is out: Command Complete or Command Status */
static void cmd_finish(struct bt_stack *s, unsigned op, unsigned status, const u8 *r, unsigned rl)
{
    unsigned ci = s->cmd_tag ? s->cmd_tag - 1u : BT_NO_CONN;

    if (!s->cmd_out || s->cmd_op != op) {
        if (op)
            bt_logf(s, "answer to command %04x, which is not waiting for one", op);
        return;
    }
    s->cmd_out = 0;
    s->cmd_deadline = 0;
    if (status != 0xFF)
        s->up_timeouts = 0;
    if (status)
        bt_logf(s, "     %04x %s: status %02x (%s)", op, hci_cmd_name((u16)op), status, hci_status_text(status));
    if (s->up != UP_DONE) {
        up_done(s, status, r, rl);
    } else if (op == HCI_INQUIRY || op == HCI_REMOTE_NAME_REQUEST) {
        search_cmd_status(s, op, status);
    } else if (status && ci < BT_MAX_CONN && s->conn[ci].state != CS_FREE) {
        switch (op) {
        case HCI_CREATE_CONNECTION:
        case HCI_ACCEPT_CONN_REQUEST:
            if (s->conn[ci].state == CS_PAGING || s->conn[ci].state == CS_ACCEPTING) {
                mgr_conn_failed(s, ci, status);
                s->conn[ci].state = CS_FREE;
            }
            break;
        case HCI_AUTH_REQUESTED:
            mgr_auth_done(s, ci, status);
            break;
        case HCI_SET_CONN_ENCRYPTION:
            mgr_enc_done(s, ci, status, 0);
            break;
        case HCI_DISCONNECT:
            /* the controller does not know the link any more */
            if (s->conn[ci].state == CS_CLOSING)
                conn_closed(s, ci, 0x16);
            break;
        }
    }
    cmd_pump(s);
}

static void rx_event(struct bt_stack *s, const u8 *ev, unsigned len)
{
    unsigned code, ci;
    struct bt_conn *c;

    if (len < 2 || 2u + ev[1] > len) {
        bt_logf(s, "event cut short (%u bytes), dropped", len);
        return;
    }
    len = 2u + ev[1];
    code = ev[0];

    switch (code) {
    case HCI_EV_CMD_COMPLETE:               /* packets allowed, opcode, return parameters */
        if (len >= 5)
            cmd_finish(s, get16(ev + 3), len >= 6 ? ev[5] : 0, ev + 6, len >= 6 ? len - 6 : 0);
        return;
    case HCI_EV_CMD_STATUS:                 /* status, packets allowed, opcode */
        if (len >= 6)
            cmd_finish(s, get16(ev + 4), ev[2], 0, 0);
        return;
    case HCI_EV_NUM_COMPLETED:
        ev_num_completed(s, ev, len);
        return;
    case HCI_EV_INQUIRY_RESULT:
    case HCI_EV_INQUIRY_RESULT_RSSI:
    case HCI_EV_EXT_INQUIRY_RESULT:
        search_event(s, ev, len);
        return;
    }

    if (code == HCI_EV_LINK_KEY_NOTIFY)
        bt_logf(s, "evt %02x %s: %a type %u", code, hci_event_name(code), ev + 2, len >= 25 ? ev[24] : 0u);
    else
        bt_logf(s, "evt %02x %s: %h", code, hci_event_name(code), ev + 2, len - 2);

    switch (code) {
    case HCI_EV_INQUIRY_COMPLETE:
    case HCI_EV_REMOTE_NAME:
        search_event(s, ev, len);
        break;
    case HCI_EV_CONN_COMPLETE:
        ev_conn_complete(s, ev, len);
        break;
    case HCI_EV_CONN_REQUEST:
        ev_conn_request(s, ev, len);
        break;
    case HCI_EV_DISCONN_COMPLETE:
        if (len >= 6 && ev[2] == 0 && (c = conn_by_handle(s, get16(ev + 3) & 0x0FFF, &ci)) != 0)
            conn_closed(s, ci, ev[5]);
        break;
    case HCI_EV_AUTH_COMPLETE:
        if (len >= 5 && conn_by_handle(s, get16(ev + 3) & 0x0FFF, &ci))
            mgr_auth_done(s, ci, ev[2]);
        break;
    case HCI_EV_ENCRYPTION_CHANGE:
        if (len >= 6 && (c = conn_by_handle(s, get16(ev + 3) & 0x0FFF, &ci)) != 0) {
            if (!ev[2])
                c->encrypted = ev[5] != 0;
            mgr_enc_done(s, ci, ev[2], ev[5] != 0);
        }
        break;
    case HCI_EV_HW_ERROR:
        bt_logf(s, "radio reports hardware error %u", len > 2 ? ev[2] : 0u);
        break;
    default:
        pair_event(s, ev, len);             /* the rest (role, mode, ...) is only logged */
    }
}

void bts_rx(struct bt_stack *s, unsigned type, const u8 *pkt, unsigned len)
{
    if (s->dead)
        return;
    if (type == W98BT_PKT_EVENT)
        rx_event(s, pkt, len);
    else if (type == W98BT_PKT_ACL)
        rx_acl(s, pkt, len);
}

/* ---------------------------------------------------------------- the rest */

void bts_init(struct bt_stack *s, const struct bt_ops *ops, const char *local_name)
{
    unsigned i;
    bt_zero(s, sizeof(*s));
    s->ops = *ops;
    for (i = 0; local_name[i] && i + 1 < sizeof(s->local_name); i++)
        s->local_name[i] = local_name[i];
    for (i = 0; i < BT_MAX_DEV; i++) {
        s->dev[i].conn = BT_NO_CONN;
        s->dev[i].ctrl = s->dev[i].intr = BT_NO_CHAN;
    }
    s->state = BS_STARTING;
    s->up = UP_DONE;                        /* until bts_start */
    input_init(s);
}

void bts_start(struct bt_stack *s, u32 now)
{
    s->now = now;
    s->inq_mode = 2;
    s->up = UP_RESET;
    bt_set_status(s, BS_STARTING, "Starting the Bluetooth radio...");
    up_send(s);
}

void bts_tick(struct bt_stack *s, u32 now)
{
    unsigned i;
    s->now = now;
    if (s->dead)
        return;
    if (s->cmd_out && bt_due(s, s->cmd_deadline)) {
        unsigned op = s->cmd_op;
        bt_logf(s, "no answer to command %04x", op);
        /* No answer to Reset, or to two commands in a row: the radio is
         * gone, and the owner starts over. */
        if (s->up == UP_RESET || ++s->up_timeouts >= 2) {
            s->dead = 1;
            return;
        }
        cmd_finish(s, op, 0xFF, 0, 0);
    }
    if (s->up != UP_DONE)
        return;
    /* a controller that never reports the end of a connection attempt or of
     * a disconnect must not hold a link slot for ever */
    for (i = 0; i < BT_MAX_CONN; i++) {
        struct bt_conn *c = &s->conn[i];
        if (c->state == CS_FREE || !bt_due(s, c->deadline))
            continue;
        c->deadline = 0;
        bt_logf(s, "%a: the radio did not report the link %s", c->addr,
                c->state == CS_CLOSING ? "closed; dropped" : "open; given up");
        if (c->state == CS_CLOSING)
            conn_closed(s, i, 0x16);
        else if (c->state != CS_OPEN) {
            mgr_conn_failed(s, i, 0xFF);
            c->state = CS_FREE;
        }
    }
    search_tick(s);
    l2cap_tick(s);
    sdp_tick(s);
    mgr_tick(s);
    input_tick(s);
}

void bts_shutdown(struct bt_stack *s)
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (s->dev[i].used)
            input_release(s, &s->dev[i]);
    for (i = 0; i < BT_MAX_CONN; i++)
        host_disconnect(s, i, 0x13);
}
