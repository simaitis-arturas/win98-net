/* pair.c - pairing and link keys (Bluetooth Core 2.1, volume 2 part E,
 * 7.1.10-7.1.14 and 7.1.29-7.1.36; the choice between Just Works, Numeric
 * Comparison and Passkey Entry is volume 3 part C, 5.2.2.6). Written from
 * the specification.
 *
 * The controller does the cryptography. The host answers its questions: is
 * there a key for this device; what is the PIN; what can this computer show
 * and ask; does the user agree. Pairing is only allowed with the device the
 * user is adding at that moment; everybody else is refused. */
#include "bt.h"

#define IO_DISPLAY_YESNO    0x01
#define IO_NO_INPUT_OUTPUT  0x03

static void prompt(struct bt_stack *s, struct bt_dev *d, int kind, u32 number)
{
    bt_zero(&s->prompt, sizeof(s->prompt));
    s->prompt.kind = kind;
    bt_copy(s->prompt.addr, d->rec.addr, 6);
    bt_fmt(s->prompt.name, sizeof(s->prompt.name), "%s", d->rec.name[0] ? d->rec.name : devlist_type_text(d->rec.cod));
    s->prompt.keyboard = hci_cod_is_keyboard(d->rec.cod);
    s->prompt.number = number;
    bt_notify(s, BT_N_PROMPT);
}

void pair_prompt_clear(struct bt_stack *s, const u8 addr[6])
{
    if (s->prompt.kind == BT_PROMPT_NONE || !bt_same(s->prompt.addr, addr, 6))
        return;
    s->prompt.kind = BT_PROMPT_NONE;
    bt_notify(s, BT_N_PROMPT);
}

/* what we ask of the pairing: bonding, and for a keyboard protection
 * against a man in the middle, which makes it Passkey Entry */
static unsigned auth_requirements(const struct bt_dev *d)
{
    return hci_cod_is_keyboard(d->rec.cod) ? 0x05 : 0x04;
}

static void pin_reply(struct bt_stack *s, const u8 addr[6], const char *pin)
{
    u8 p[23];
    unsigned n;
    bt_zero(p, sizeof(p));
    bt_copy(p, addr, 6);
    for (n = 0; n < 16 && pin[n]; n++)
        p[7 + n] = (u8)pin[n];
    p[6] = (u8)n;
    host_cmd(s, HCI_PIN_CODE_REPLY, p, 23, 0);
}

void bts_pin(struct bt_stack *s, const char *pin)
{
    if (s->prompt.kind != BT_PROMPT_PIN)
        return;
    if (pin && pin[0])
        pin_reply(s, s->prompt.addr, pin);
    else
        host_cmd(s, HCI_PIN_CODE_NEG_REPLY, s->prompt.addr, 6, 0);
    pair_prompt_clear(s, s->prompt.addr);
}

void bts_confirm(struct bt_stack *s, int yes)
{
    if (s->prompt.kind != BT_PROMPT_CONFIRM)
        return;
    host_cmd(s, yes ? HCI_USER_CONFIRM_REPLY : HCI_USER_CONFIRM_NEG_REPLY, s->prompt.addr, 6, 0);
    pair_prompt_clear(s, s->prompt.addr);
}

int pair_event(struct bt_stack *s, const u8 *ev, unsigned len)
{
    const u8 *addr = ev + 2;
    struct bt_dev *d;
    u8 p[9];

    switch (ev[0]) {
    case HCI_EV_LINK_KEY_REQUEST:
        if (len < 8)
            return 1;
        d = mgr_find(s, addr);
        /* (A device being added has no key until this pairing gives it
         * one: bts_add forgets the old one.) */
        if (d && d->rec.has_key) {
            u8 k[22];
            bt_copy(k, addr, 6);
            bt_copy(k + 6, d->rec.key, 16);
            host_cmd(s, HCI_LINK_KEY_REPLY, k, 22, 0);
        } else
            host_cmd(s, HCI_LINK_KEY_NEG_REPLY, addr, 6, 0);
        return 1;

    case HCI_EV_PIN_CODE_REQUEST:
        if (len < 8)
            return 1;
        d = mgr_find(s, addr);
        if (!d || !d->adding) {
            host_cmd(s, HCI_PIN_CODE_NEG_REPLY, addr, 6, 0);
            return 1;
        }
        /* A mouse has no keys to type a PIN on: its PIN is fixed, and 0000
         * nearly always. Try that before asking the user. */
        if (!hci_cod_is_keyboard(d->rec.cod) && !bt_same(s->no_auto_pin, addr, 6)) {
            d->auto_pin = 1;
            pin_reply(s, addr, "0000");
        } else {
            d->auto_pin = 0;
            prompt(s, d, BT_PROMPT_PIN, 0);
        }
        return 1;

    case HCI_EV_IO_CAP_REQUEST:
        if (len < 8)
            return 1;
        d = mgr_find(s, addr);
        bt_copy(p, addr, 6);
        if (!d || !d->adding) {
            p[6] = 0x18;                    /* pairing not allowed */
            host_cmd(s, HCI_IO_CAPABILITY_NEG_REPLY, p, 7, 0);
            return 1;
        }
        p[6] = IO_DISPLAY_YESNO;            /* a screen, and a user who can say yes or no */
        p[7] = 0;                           /* no out-of-band data */
        p[8] = (u8)auth_requirements(d);
        host_cmd(s, HCI_IO_CAPABILITY_REPLY, p, 9, 0);
        return 1;

    case HCI_EV_IO_CAP_RESPONSE:
        if (len >= 11 && (d = mgr_find(s, addr)) != 0) {
            d->remote_io = ev[8];
            d->remote_auth = ev[10];
        }
        return 1;

    case HCI_EV_USER_CONFIRM_REQUEST:
        if (len < 12)
            return 1;
        d = mgr_find(s, addr);
        if (!d || !d->adding) {
            host_cmd(s, HCI_USER_CONFIRM_NEG_REPLY, addr, 6, 0);
            return 1;
        }
        /* Just Works: the device can show and ask nothing, or neither side
         * wants protection against a man in the middle. There is nothing
         * to compare; the user asked for this pairing a moment ago. */
        if (d->remote_io == IO_NO_INPUT_OUTPUT || !((d->remote_auth | auth_requirements(d)) & 1))
            host_cmd(s, HCI_USER_CONFIRM_REPLY, addr, 6, 0);
        else
            prompt(s, d, BT_PROMPT_CONFIRM, ev[8] | (ev[9] << 8) | ((u32)ev[10] << 16) | ((u32)ev[11] << 24));
        return 1;

    case HCI_EV_PASSKEY_NOTIFY:
        if (len >= 12 && (d = mgr_find(s, addr)) != 0 && d->adding)
            prompt(s, d, BT_PROMPT_PASSKEY, ev[8] | (ev[9] << 8) | ((u32)ev[10] << 16) | ((u32)ev[11] << 24));
        return 1;

    case HCI_EV_USER_PASSKEY_REQUEST:       /* we would have to type: never, with a display */
        if (len >= 8)
            host_cmd(s, HCI_USER_PASSKEY_NEG_REPLY, addr, 6, 0);
        return 1;

    case HCI_EV_REMOTE_OOB_REQUEST:
        if (len >= 8)
            host_cmd(s, HCI_REMOTE_OOB_NEG_REPLY, addr, 6, 0);
        return 1;

    case HCI_EV_SIMPLE_PAIRING_DONE:        /* status, address */
        if (len >= 9)
            pair_prompt_clear(s, ev + 3);
        return 1;

    case HCI_EV_LINK_KEY_NOTIFY:            /* address, key, type */
        if (len >= 25)
            mgr_key(s, addr, ev + 8, ev[24]);
        return 1;
    }
    return 0;
}
