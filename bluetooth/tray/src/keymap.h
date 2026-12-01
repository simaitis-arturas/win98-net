/* keymap.h - from HID usages to the keys of a PC keyboard: the scan code
 * (set 1, as Windows passes it on), whether it is an extended key, and the
 * virtual-key code. From the keyboard page of the HID Usage Tables and the
 * scan codes every PC keyboard sends. No OS calls. */
#ifndef KEYMAP_H
#define KEYMAP_H

#define KF_EXT      0x01    /* extended key (E0 prefix on a PC keyboard) */
#define KF_LAYOUT   0x02    /* the virtual key depends on the keyboard layout: the
                               system should work it out from the scan code; vk
                               is what the US layout gives */
#define KF_NOREPEAT 0x04    /* does not repeat while held */
#define KF_KEYPAD   0x08    /* number pad: vk with Num Lock on, vk2 with it off */
#define KF_MODIFIER 0x10

struct bt_key {
    unsigned char vk;
    unsigned char scan;
    unsigned char flags;
    unsigned char vk2;
};

/* bits of the lock state, as in the keyboard's LED report */
#define LOCK_NUM    1
#define LOCK_CAPS   2
#define LOCK_SCROLL 4

/* the key for a usage of the keyboard page (0x07); 0 if there is none */
const struct bt_key *keymap_key(unsigned usage);
/* the key for a usage of the consumer page (0x0C): volume, media, browser */
const struct bt_key *keymap_consumer(unsigned usage);
/* LOCK_* if the usage of the keyboard page is a lock key, else 0 */
unsigned keymap_lock(unsigned usage);

#endif
