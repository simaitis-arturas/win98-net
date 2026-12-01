/* bt_reasm.h - cut a USB byte stream into whole HCI packets.
 *
 * HCI events arrive on the interrupt pipe and ACL data on the bulk pipe in
 * USB-sized pieces: one packet may span several transfers, and a transfer
 * may end in the middle of the next packet (an event that is an exact
 * multiple of the endpoint size does not end with a short packet). The
 * length field in each HCI header says where a packet ends. No OS
 * dependencies: used by the driver and by the host tests. */
#ifndef BT_REASM_H
#define BT_REASM_H

#define BT_REASM_MAX 1100           /* largest ACL packet we accept (BCM2046: 1021 + 4) */

typedef void (*bt_emit_fn)(void *ctx, unsigned char type, const unsigned char *pkt, unsigned len);

struct bt_reasm {
    unsigned char type;             /* W98BT_PKT_EVENT or W98BT_PKT_ACL */
    unsigned len;                   /* bytes collected so far */
    unsigned bad;                   /* packets thrown away */
    unsigned char buf[BT_REASM_MAX];
};

void bt_reasm_init(struct bt_reasm *r, unsigned char type);
void bt_reasm_reset(struct bt_reasm *r);
void bt_reasm_feed(struct bt_reasm *r, const unsigned char *data, unsigned n, bt_emit_fn emit, void *ctx);

#endif
