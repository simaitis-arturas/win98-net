/* input.c - from HID input reports to mouse movement and key presses.
 *
 * A report is taken apart with the device's descriptor (hidparse.c). What
 * changed since the report before goes to the system through bt_ops: mouse
 * movement, wheel and buttons; key presses and releases with the scan code
 * and virtual key of a PC keyboard (keymap.c). Two things a PC keyboard
 * does by itself are done here, because a Bluetooth keyboard does neither:
 * a held key repeats, and the lock keys' state is sent back for the LEDs. */
#include "bt.h"

#define LOCK_POLL_MS    250
#define PAGE7(u)        HID_USAGE(HID_PAGE_KEYBOARD, u)

static int bit(const u8 *m, unsigned i)
{
    return (m[i >> 3] >> (i & 7)) & 1;
}

static void leds_all(struct bt_stack *s)
{
    unsigned i;
    for (i = 0; i < BT_MAX_DEV; i++)
        if (s->dev[i].used)
            input_leds(s, &s->dev[i]);
}

/* one key goes down or up */
static void key_event(struct bt_stack *s, struct bt_dev *d, u32 usage, const struct bt_key *k, int down)
{
    unsigned di = (unsigned)(d - s->dev), vk = k->vk;

    if (k->flags & KF_KEYPAD) {
        /* The number pad gives digits with Num Lock on and arrows with it
         * off. The key goes up as what it went down as. */
        unsigned pad = 1u << (usage - PAGE7(0x59));
        if (down) {
            if (s->locks & LOCK_NUM)
                d->in.pad_nav &= (u16)~pad;
            else
                d->in.pad_nav |= (u16)pad;
        }
        if (d->in.pad_nav & pad)
            vk = k->vk2;
    }
    s->ops.key(s->ops.ctx, k, vk, !down);
    if (!down) {
        if (s->rep_key && s->rep_dev == di && s->rep_usage == usage)
            s->rep_key = 0;
        return;
    }
    /* the last key pressed is the one that repeats, as on a PC keyboard */
    if (k->flags & KF_NOREPEAT)
        s->rep_key = 0;
    else {
        s->rep_key = k;
        s->rep_vk = vk;
        s->rep_dev = (u8)di;
        s->rep_usage = usage;
        s->rep_at = bt_after(s, s->repeat_delay);
    }
    if (HID_PAGE(usage) == HID_PAGE_KEYBOARD && keymap_lock(usage & 0xFFFF)) {
        /* Windows toggles the lock when it sees the key; so do we, and the
         * keyboards hear of it. */
        s->locks ^= keymap_lock(usage & 0xFFFF);
        leds_all(s);
    }
}

static void kbd_key(struct bt_stack *s, struct bt_dev *d, unsigned usage, int down)
{
    const struct bt_key *k = keymap_key(usage);
    if (k)
        key_event(s, d, PAGE7(usage), k, down);
}

static void consumer_key(struct bt_stack *s, struct bt_dev *d, unsigned usage, int down)
{
    const struct bt_key *k = keymap_consumer(usage);
    if (k)
        key_event(s, d, HID_USAGE(HID_PAGE_CONSUMER, usage), k, down);
}

/* The keyboard state changed from d->in.keys to now[]. Releases go first
 * and modifiers frame the keys: Shift is down before the letter it came
 * with, and up before a letter that came as it went. */
static void keys_changed(struct bt_stack *s, struct bt_dev *d, const u8 *now)
{
    unsigned u;
    for (u = 4; u < 0xE0; u++)
        if (bit(d->in.keys, u) && !bit(now, u))
            kbd_key(s, d, u, 0);
    for (u = 0xE0; u < 0xE8; u++)
        if (bit(d->in.keys, u) && !bit(now, u))
            kbd_key(s, d, u, 0);
    for (u = 0xE0; u < 0xE8; u++)
        if (!bit(d->in.keys, u) && bit(now, u))
            kbd_key(s, d, u, 1);
    for (u = 4; u < 0xE0; u++)
        if (!bit(d->in.keys, u) && bit(now, u))
            kbd_key(s, d, u, 1);
    bt_copy(d->in.keys, now, 32);
}

static int in_list(const u16 *l, unsigned v)
{
    unsigned i;
    for (i = 0; i < 4; i++)
        if (l[i] == v)
            return 1;
    return 0;
}

static void consumer_changed(struct bt_stack *s, struct bt_dev *d, const u16 *now)
{
    unsigned i;
    for (i = 0; i < 4; i++)
        if (d->in.consumer[i] && !in_list(now, d->in.consumer[i]))
            consumer_key(s, d, d->in.consumer[i], 0);
    for (i = 0; i < 4; i++)
        if (now[i] && !in_list(d->in.consumer, now[i]))
            consumer_key(s, d, now[i], 1);
    bt_copy(d->in.consumer, now, sizeof(d->in.consumer));
}

/* one input report, starting with its ID if the device uses IDs */
void input_report(struct bt_stack *s, struct bt_dev *d, const u8 *rep, unsigned len)
{
    u8 keys[32];
    u16 consumer[4];
    unsigned id = 0, buttons = 0, ncons = 0;
    int have_keys = 0, have_buttons = 0, have_consumer = 0, rollover = 0;
    int dx = 0, dy = 0, wheel = 0, i;

    if (d->hid.uses_ids) {
        if (len < 1)
            return;
        id = rep[0];
        rep++;
        len--;
    }
    bt_zero(keys, sizeof(keys));
    bt_zero(consumer, sizeof(consumer));

    for (i = 0; i < d->hid.nfields; i++) {
        const struct hid_field *f = &d->hid.f[i];
        unsigned k;
        if (f->type != HID_INPUT || f->id != id)
            continue;
        for (k = 0; k < f->count; k++) {
            u32 u;
            int v;
            if (!hid_get(f, k, rep, len, &v))
                break;                      /* the report is shorter than the descriptor says */
            if (f->flags & HID_F_VARIABLE) {
                u = hid_var_usage(f, k);
            } else {
                u = hid_array_usage(f, v);  /* an array holds the usages that are on */
                if (HID_PAGE(u) == HID_PAGE_KEYBOARD || HID_PAGE(u) == HID_PAGE_CONSUMER)
                    v = 1;
                else if (!u && f->nranges)
                    u = f->r[0].lo & 0xFFFF0000u;   /* nothing on: still a report of that page */
            }
            switch (HID_PAGE(u)) {
            case HID_PAGE_DESKTOP:
                if (!(f->flags & HID_F_RELATIVE))
                    break;                  /* tablets and touch screens are not handled */
                if (u == HID_USAGE(HID_PAGE_DESKTOP, 0x30))
                    dx += v;
                else if (u == HID_USAGE(HID_PAGE_DESKTOP, 0x31))
                    dy += v;
                else if (u == HID_USAGE(HID_PAGE_DESKTOP, 0x38))
                    wheel += v;
                break;
            case HID_PAGE_BUTTON:
                have_buttons = 1;
                if (v && (u & 0xFFFF) >= 1 && (u & 0xFFFF) <= 8)
                    buttons |= 1u << ((u & 0xFFFF) - 1);
                break;
            case HID_PAGE_KEYBOARD:
                have_keys = 1;
                /* usages 1 to 3 are the keyboard's errors: 1 says that too
                 * many keys are down to tell which */
                if ((u & 0xFFFF) >= 1 && (u & 0xFFFF) <= 3)
                    rollover |= v != 0;
                else if (v && (u & 0xFFFF) >= 4 && (u & 0xFFFF) < 256)
                    keys[(u & 0xFFFF) >> 3] |= (u8)(1u << (u & 7));
                break;
            case HID_PAGE_CONSUMER:
                have_consumer = 1;
                if (v && (u & 0xFFFF) && ncons < 4)
                    consumer[ncons++] = (u16)u;
                break;
            }
        }
    }

    if (have_keys && !rollover)             /* on a rollover error the keys stay as they were */
        keys_changed(s, d, keys);
    if (have_consumer)
        consumer_changed(s, d, consumer);
    {
        unsigned down = have_buttons ? buttons & ~d->in.buttons : 0;
        unsigned up = have_buttons ? d->in.buttons & ~buttons : 0;
        if (have_buttons)
            d->in.buttons = (u8)buttons;
        if (dx || dy || wheel || down || up)
            s->ops.mouse(s->ops.ctx, dx, dy, wheel, down, up);
    }
}

/* the device is gone or going: nothing may stay held down */
void input_release(struct bt_stack *s, struct bt_dev *d)
{
    static const u8 none[32];
    static const u16 no_consumer[4];
    keys_changed(s, d, none);
    consumer_changed(s, d, no_consumer);
    if (d->in.buttons)
        s->ops.mouse(s->ops.ctx, 0, 0, 0, 0, d->in.buttons);
    bt_zero(&d->in, sizeof(d->in));
    if (s->rep_key && s->rep_dev == (unsigned)(d - s->dev))
        s->rep_key = 0;
}

/* tells a keyboard which of its lock LEDs are on: an output report with
 * the LED usages Num Lock (1), Caps Lock (2), Scroll Lock (3) */
void input_leds(struct bt_stack *s, struct bt_dev *d)
{
    u8 rep[1 + 32];
    unsigned len = 0, at;
    int i, id = -1;

    if (d->state != DS_CONNECTED || !d->hid.has_leds)
        return;
    at = d->hid.uses_ids ? 1 : 0;
    bt_zero(rep, sizeof(rep));
    for (i = 0; i < d->hid.nfields; i++) {
        const struct hid_field *f = &d->hid.f[i];
        unsigned k;
        if (f->type != HID_OUTPUT || !(f->flags & HID_F_VARIABLE) || (id >= 0 && f->id != id))
            continue;
        for (k = 0; k < f->count; k++) {
            u32 u = hid_var_usage(f, k);
            if (u < HID_USAGE(HID_PAGE_LED, 1) || u > HID_USAGE(HID_PAGE_LED, 3))
                continue;
            if (id < 0) {
                id = f->id;
                len = hid_report_len(&d->hid, HID_OUTPUT, f->id);
                if (len == 0 || len > 32)
                    return;
            }
            hid_put(f, k, rep + at, len, (s->locks >> ((u & 0xFFFF) - 1)) & 1);
        }
    }
    if (id < 0)
        return;
    rep[0] = d->hid.uses_ids ? (u8)id : rep[0];
    hidp_send_output(s, d, rep, at + len);
}

void input_init(struct bt_stack *s)
{
    s->repeat_delay = 500;
    s->repeat_interval = 33;
    s->locks = s->locks_polled = s->ops.locks(s->ops.ctx);
}

void input_tick(struct bt_stack *s)
{
    if (s->rep_key && bt_due(s, s->rep_at)) {
        s->ops.key(s->ops.ctx, s->rep_key, s->rep_vk, 0);
        s->rep_at += s->repeat_interval;
        /* fallen behind (the thread was held up): do not fire a burst */
        if (s->rep_at == 0 || (int)(s->now - s->rep_at) > (int)(4 * s->repeat_interval))
            s->rep_at = bt_after(s, s->repeat_interval);
    }
    /* The lock state can change without us: the computer's own keyboard, or
     * a program. We follow the system when what it reports changes, and
     * trust our own count of the presses we injected otherwise (the system
     * may be slow to show those to this thread, or never show them). */
    if ((int)(s->now - s->locks_at) >= LOCK_POLL_MS) {
        unsigned v = s->ops.locks(s->ops.ctx);
        s->locks_at = s->now;
        if (v != s->locks_polled) {
            s->locks_polled = v;
            if (v != s->locks) {
                s->locks = v;
                leds_all(s);
            }
        }
    }
}
