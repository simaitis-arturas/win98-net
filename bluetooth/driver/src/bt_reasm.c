/* bt_reasm.c - see bt_reasm.h */
#include "bt_reasm.h"
#include "w98bt_api.h"

void bt_reasm_init(struct bt_reasm *r, unsigned char type)
{
    r->type = type;
    r->len = 0;
    r->bad = 0;
}

void bt_reasm_reset(struct bt_reasm *r)
{
    r->len = 0;
}

static unsigned header_len(const struct bt_reasm *r)
{
    return r->type == W98BT_PKT_EVENT ? 2 : 4;
}

/* total packet length once the header is in, 0 before */
static unsigned packet_len(const struct bt_reasm *r)
{
    if (r->len < header_len(r))
        return 0;
    if (r->type == W98BT_PKT_EVENT)
        return 2 + r->buf[1];
    return 4 + (r->buf[2] | (r->buf[3] << 8));
}

void bt_reasm_feed(struct bt_reasm *r, const unsigned char *data, unsigned n, bt_emit_fn emit, void *ctx)
{
    while (n) {
        unsigned want = packet_len(r), take;
        if (want == 0)
            want = header_len(r);              /* still reading the header */
        else if (want > BT_REASM_MAX) {
            /* impossible length: the stream is out of step. Drop what we
             * have and what is left of this transfer; the next transfer
             * starts at a packet boundary again in practice. */
            r->bad++;
            r->len = 0;
            return;
        }
        take = want - r->len;
        if (take > n)
            take = n;
        {
            unsigned i;
            for (i = 0; i < take; i++)
                r->buf[r->len + i] = data[i];
        }
        r->len += take;
        data += take;
        n -= take;
        if (r->len >= header_len(r) && r->len == packet_len(r)) {
            emit(ctx, r->type, r->buf, r->len);
            r->len = 0;
        }
    }
}
