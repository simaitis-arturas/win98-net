/* hidp.c - HID over Bluetooth (HID profile 1.0, section 7.4): the messages
 * on the control channel (PSM 0x11) and the interrupt channel (PSM 0x13).
 * Written from the specification.
 *
 * Every message starts with one byte: its type in the high four bits, a
 * parameter in the low four. Input reports come on the interrupt channel as
 * DATA; on the control channel the device answers our requests with a
 * HANDSHAKE and may tell us that it ends the pairing. */
#include "bt.h"

#define HIDP_HANDSHAKE      0x0
#define HIDP_CONTROL        0x1
#define HIDP_GET_REPORT     0x4
#define HIDP_SET_REPORT     0x5
#define HIDP_GET_PROTOCOL   0x6
#define HIDP_SET_PROTOCOL   0x7
#define HIDP_DATA           0xA

#define HIDP_DATA_INPUT     0xA1
#define HIDP_DATA_OUTPUT    0xA2
#define HIDP_UNPLUG         0x15    /* HID_CONTROL, virtual cable unplug */
#define HIDP_UNSUPPORTED    0x03    /* HANDSHAKE, unsupported request */

static const char *handshake_text(unsigned r)
{
    switch (r) {
    case 0x0: return "successful";
    case 0x1: return "not ready";
    case 0x2: return "invalid report ID";
    case 0x3: return "unsupported request";
    case 0x4: return "invalid parameter";
    case 0xE: return "unknown";
    case 0xF: return "fatal";
    }
    return "?";
}

void hidp_rx(struct bt_stack *s, struct bt_dev *d, unsigned psm, const u8 *data, unsigned len)
{
    unsigned type, param;

    if (len < 1)
        return;
    type = data[0] >> 4;
    param = data[0] & 0x0F;
    if (psm == PSM_HID_INTR) {
        if (s->debug)
            bt_logf(s, "hid <- %h", data, len);
        if (data[0] == HIDP_DATA_INPUT && d->state == DS_CONNECTED)
            input_report(s, d, data + 1, len - 1);
        return;
    }
    switch (type) {
    case HIDP_HANDSHAKE:
        bt_logf(s, "hid <- handshake %u (%s)", param, handshake_text(param));
        mgr_hid_handshake(s, d, param);
        break;
    case HIDP_CONTROL:
        bt_logf(s, "hid <- control %u%s", param, data[0] == HIDP_UNPLUG ? " (virtual cable unplug)" : "");
        if (data[0] == HIDP_UNPLUG)
            mgr_hid_unplugged(s, d);
        break;
    case HIDP_GET_REPORT:
    case HIDP_SET_REPORT:
    case HIDP_GET_PROTOCOL:
    case HIDP_SET_PROTOCOL: {
        /* requests are for devices to answer; a host has nothing to give */
        u8 r = HIDP_UNSUPPORTED;
        bt_logf(s, "hid <- request %02x from the device, refused", data[0]);
        if (d->ctrl != BT_NO_CHAN)
            l2cap_send(s, d->ctrl, &r, 1);
        break;
    }
    default:
        bt_logf(s, "hid <- %h on the control channel, ignored", data, len);
    }
}

void hidp_set_protocol(struct bt_stack *s, struct bt_dev *d, int report)
{
    u8 m = (u8)((HIDP_SET_PROTOCOL << 4) | (report ? 1 : 0));
    bt_logf(s, "hid -> SET_PROTOCOL %s", report ? "report" : "boot");
    l2cap_send(s, d->ctrl, &m, 1);
}

/* Output reports go on the interrupt channel, as input reports come.
 * (SET_REPORT on the control channel would be the other way; Linux and
 * FreeBSD's bthidd send keyboard LEDs this way too.) */
void hidp_send_output(struct bt_stack *s, struct bt_dev *d, const u8 *rep, unsigned len)
{
    u8 m[1 + 64];
    if (len > 64 || d->intr == BT_NO_CHAN)
        return;
    m[0] = HIDP_DATA_OUTPUT;
    bt_copy(m + 1, rep, len);
    bt_logf(s, "hid -> output report %h", rep, len);
    l2cap_send(s, d->intr, m, 1 + len);
}

void hidp_unplug(struct bt_stack *s, struct bt_dev *d)
{
    u8 m = HIDP_UNPLUG;
    if (d->ctrl == BT_NO_CHAN)
        return;
    bt_logf(s, "hid -> control 5 (virtual cable unplug)");
    l2cap_send(s, d->ctrl, &m, 1);
}
