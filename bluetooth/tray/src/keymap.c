/* keymap.c - see keymap.h */
#include "keymap.h"

#define L KF_LAYOUT
#define E KF_EXT
#define N KF_NOREPEAT
#define P KF_KEYPAD
#define M (KF_MODIFIER | KF_NOREPEAT)

/* keyboard page, usages 0x04..0x73 */
static const struct bt_key keys[] = {
    /* 04 */ { 'A', 0x1E, L, 0 }, { 'B', 0x30, L, 0 }, { 'C', 0x2E, L, 0 }, { 'D', 0x20, L, 0 },
    /* 08 */ { 'E', 0x12, L, 0 }, { 'F', 0x21, L, 0 }, { 'G', 0x22, L, 0 }, { 'H', 0x23, L, 0 },
    /* 0C */ { 'I', 0x17, L, 0 }, { 'J', 0x24, L, 0 }, { 'K', 0x25, L, 0 }, { 'L', 0x26, L, 0 },
    /* 10 */ { 'M', 0x32, L, 0 }, { 'N', 0x31, L, 0 }, { 'O', 0x18, L, 0 }, { 'P', 0x19, L, 0 },
    /* 14 */ { 'Q', 0x10, L, 0 }, { 'R', 0x13, L, 0 }, { 'S', 0x1F, L, 0 }, { 'T', 0x14, L, 0 },
    /* 18 */ { 'U', 0x16, L, 0 }, { 'V', 0x2F, L, 0 }, { 'W', 0x11, L, 0 }, { 'X', 0x2D, L, 0 },
    /* 1C */ { 'Y', 0x15, L, 0 }, { 'Z', 0x2C, L, 0 },
    /* 1E */ { '1', 0x02, L, 0 }, { '2', 0x03, L, 0 }, { '3', 0x04, L, 0 }, { '4', 0x05, L, 0 },
    /* 22 */ { '5', 0x06, L, 0 }, { '6', 0x07, L, 0 }, { '7', 0x08, L, 0 }, { '8', 0x09, L, 0 },
    /* 26 */ { '9', 0x0A, L, 0 }, { '0', 0x0B, L, 0 },
    /* 28 */ { 0x0D, 0x1C, 0, 0 },      /* Enter */
    /* 29 */ { 0x1B, 0x01, 0, 0 },      /* Escape */
    /* 2A */ { 0x08, 0x0E, 0, 0 },      /* Backspace */
    /* 2B */ { 0x09, 0x0F, 0, 0 },      /* Tab */
    /* 2C */ { 0x20, 0x39, 0, 0 },      /* Space */
    /* 2D */ { 0xBD, 0x0C, L, 0 },      /* - */
    /* 2E */ { 0xBB, 0x0D, L, 0 },      /* = */
    /* 2F */ { 0xDB, 0x1A, L, 0 },      /* [ */
    /* 30 */ { 0xDD, 0x1B, L, 0 },      /* ] */
    /* 31 */ { 0xDC, 0x2B, L, 0 },      /* \ */
    /* 32 */ { 0xDC, 0x2B, L, 0 },      /* # on keyboards that are not US: the same key place */
    /* 33 */ { 0xBA, 0x27, L, 0 },      /* ; */
    /* 34 */ { 0xDE, 0x28, L, 0 },      /* ' */
    /* 35 */ { 0xC0, 0x29, L, 0 },      /* ` */
    /* 36 */ { 0xBC, 0x33, L, 0 },      /* , */
    /* 37 */ { 0xBE, 0x34, L, 0 },      /* . */
    /* 38 */ { 0xBF, 0x35, L, 0 },      /* / */
    /* 39 */ { 0x14, 0x3A, N, 0 },      /* Caps Lock */
    /* 3A */ { 0x70, 0x3B, 0, 0 }, { 0x71, 0x3C, 0, 0 }, { 0x72, 0x3D, 0, 0 }, { 0x73, 0x3E, 0, 0 },
    /* 3E */ { 0x74, 0x3F, 0, 0 }, { 0x75, 0x40, 0, 0 }, { 0x76, 0x41, 0, 0 }, { 0x77, 0x42, 0, 0 },
    /* 42 */ { 0x78, 0x43, 0, 0 }, { 0x79, 0x44, 0, 0 }, { 0x7A, 0x57, 0, 0 }, { 0x7B, 0x58, 0, 0 },
    /* 46 */ { 0x2C, 0x37, E, 0 },      /* Print Screen */
    /* 47 */ { 0x91, 0x46, N, 0 },      /* Scroll Lock */
    /* 48 */ { 0x13, 0x45, N, 0 },      /* Pause: to Windows scan code 45, not extended */
    /* 49 */ { 0x2D, 0x52, E, 0 },      /* Insert */
    /* 4A */ { 0x24, 0x47, E, 0 },      /* Home */
    /* 4B */ { 0x21, 0x49, E, 0 },      /* Page Up */
    /* 4C */ { 0x2E, 0x53, E, 0 },      /* Delete */
    /* 4D */ { 0x23, 0x4F, E, 0 },      /* End */
    /* 4E */ { 0x22, 0x51, E, 0 },      /* Page Down */
    /* 4F */ { 0x27, 0x4D, E, 0 },      /* Right */
    /* 50 */ { 0x25, 0x4B, E, 0 },      /* Left */
    /* 51 */ { 0x28, 0x50, E, 0 },      /* Down */
    /* 52 */ { 0x26, 0x48, E, 0 },      /* Up */
    /* 53 */ { 0x90, 0x45, E | N, 0 },  /* Num Lock: to Windows scan code 45, extended */
    /* 54 */ { 0x6F, 0x35, E, 0 },      /* keypad / */
    /* 55 */ { 0x6A, 0x37, 0, 0 },      /* keypad * */
    /* 56 */ { 0x6D, 0x4A, 0, 0 },      /* keypad - */
    /* 57 */ { 0x6B, 0x4E, 0, 0 },      /* keypad + */
    /* 58 */ { 0x0D, 0x1C, E, 0 },      /* keypad Enter */
    /* 59 */ { 0x61, 0x4F, P, 0x23 },   /* keypad 1 / End */
    /* 5A */ { 0x62, 0x50, P, 0x28 },   /* keypad 2 / Down */
    /* 5B */ { 0x63, 0x51, P, 0x22 },   /* keypad 3 / Page Down */
    /* 5C */ { 0x64, 0x4B, P, 0x25 },   /* keypad 4 / Left */
    /* 5D */ { 0x65, 0x4C, P, 0x0C },   /* keypad 5 / Clear */
    /* 5E */ { 0x66, 0x4D, P, 0x27 },   /* keypad 6 / Right */
    /* 5F */ { 0x67, 0x47, P, 0x24 },   /* keypad 7 / Home */
    /* 60 */ { 0x68, 0x48, P, 0x26 },   /* keypad 8 / Up */
    /* 61 */ { 0x69, 0x49, P, 0x21 },   /* keypad 9 / Page Up */
    /* 62 */ { 0x60, 0x52, P, 0x2D },   /* keypad 0 / Insert */
    /* 63 */ { 0x6E, 0x53, P, 0x2E },   /* keypad . / Delete */
    /* 64 */ { 0xE2, 0x56, L, 0 },      /* the key next to left Shift on keyboards that are not US */
    /* 65 */ { 0x5D, 0x5D, E, 0 },      /* Application (menu) */
    /* 66 */ { 0, 0, 0, 0 },            /* Power: Windows 98 has no key for it */
    /* 67 */ { 0, 0, 0, 0 },            /* keypad = : not on PC keyboards */
    /* 68 */ { 0x7C, 0x64, 0, 0 }, { 0x7D, 0x65, 0, 0 }, { 0x7E, 0x66, 0, 0 }, { 0x7F, 0x67, 0, 0 },
    /* 6C */ { 0x80, 0x68, 0, 0 }, { 0x81, 0x69, 0, 0 }, { 0x82, 0x6A, 0, 0 }, { 0x83, 0x6B, 0, 0 },
    /* 70 */ { 0x84, 0x6C, 0, 0 }, { 0x85, 0x6D, 0, 0 }, { 0x86, 0x6E, 0, 0 }, { 0x87, 0x76, 0, 0 },
};

/* 0x87..0x91: the extra keys of Japanese and Korean keyboards. The virtual
 * key is always the layout's to say. */
static const struct bt_key intl[] = {
    /* 87 */ { 0xC1, 0x73, L, 0 },      /* international 1 (Ro) */
    /* 88 */ { 0x15, 0x70, L, 0 },      /* international 2 (Katakana/Hiragana) */
    /* 89 */ { 0xDC, 0x7D, L, 0 },      /* international 3 (Yen) */
    /* 8A */ { 0x1C, 0x79, L, 0 },      /* international 4 (Henkan) */
    /* 8B */ { 0x1D, 0x7B, L, 0 },      /* international 5 (Muhenkan) */
    /* 8C */ { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },
    /* 90 */ { 0x15, 0x72, L, 0 },      /* language 1 (Hangul) */
    /* 91 */ { 0x19, 0x71, L, 0 },      /* language 2 (Hanja) */
};

/* 0xE0..0xE7. Windows 98 knows Ctrl, Shift and Alt by one virtual key each;
 * left and right differ in the scan code and the extended bit. */
static const struct bt_key mods[] = {
    /* E0 */ { 0x11, 0x1D, M, 0 },      /* left Ctrl */
    /* E1 */ { 0x10, 0x2A, M, 0 },      /* left Shift */
    /* E2 */ { 0x12, 0x38, M, 0 },      /* left Alt */
    /* E3 */ { 0x5B, 0x5B, M | E, 0 },  /* left Windows */
    /* E4 */ { 0x11, 0x1D, M | E, 0 },  /* right Ctrl */
    /* E5 */ { 0x10, 0x36, M, 0 },      /* right Shift */
    /* E6 */ { 0x12, 0x38, M | E, 0 },  /* right Alt */
    /* E7 */ { 0x5C, 0x5C, M | E, 0 },  /* right Windows */
};

/* consumer page: the virtual keys and scan codes later Windows versions and
 * multimedia keyboards use. Windows 98 itself does nothing with them. */
static const struct {
    unsigned short usage;
    struct bt_key k;
} consumer[] = {
    { 0x0B5, { 0xB0, 0x19, E | N, 0 } },    /* next track */
    { 0x0B6, { 0xB1, 0x10, E | N, 0 } },    /* previous track */
    { 0x0B7, { 0xB2, 0x24, E | N, 0 } },    /* stop */
    { 0x0CD, { 0xB3, 0x22, E | N, 0 } },    /* play / pause */
    { 0x0E2, { 0xAD, 0x20, E | N, 0 } },    /* mute */
    { 0x0E9, { 0xAF, 0x30, E, 0 } },        /* volume up */
    { 0x0EA, { 0xAE, 0x2E, E, 0 } },        /* volume down */
    { 0x183, { 0xB5, 0x6D, E | N, 0 } },    /* media player */
    { 0x18A, { 0xB4, 0x6C, E | N, 0 } },    /* mail */
    { 0x192, { 0xB7, 0x21, E | N, 0 } },    /* calculator */
    { 0x194, { 0xB6, 0x6B, E | N, 0 } },    /* my computer */
    { 0x221, { 0xAA, 0x65, E | N, 0 } },    /* search */
    { 0x223, { 0xAC, 0x32, E | N, 0 } },    /* home page */
    { 0x224, { 0xA6, 0x6A, E | N, 0 } },    /* back */
    { 0x225, { 0xA7, 0x69, E | N, 0 } },    /* forward */
    { 0x226, { 0xA9, 0x68, E | N, 0 } },    /* stop loading */
    { 0x227, { 0xA8, 0x67, E | N, 0 } },    /* refresh */
    { 0x22A, { 0xAB, 0x66, E | N, 0 } },    /* favourites */
};

const struct bt_key *keymap_key(unsigned usage)
{
    const struct bt_key *k = 0;
    if (usage >= 0x04 && usage < 0x04 + sizeof(keys) / sizeof(keys[0]))
        k = &keys[usage - 0x04];
    else if (usage >= 0x87 && usage < 0x87 + sizeof(intl) / sizeof(intl[0]))
        k = &intl[usage - 0x87];
    else if (usage >= 0xE0 && usage <= 0xE7)
        k = &mods[usage - 0xE0];
    return k && k->scan ? k : 0;
}

const struct bt_key *keymap_consumer(unsigned usage)
{
    unsigned i;
    for (i = 0; i < sizeof(consumer) / sizeof(consumer[0]); i++)
        if (consumer[i].usage == usage)
            return &consumer[i].k;
    return 0;
}

unsigned keymap_lock(unsigned usage)
{
    return usage == 0x53 ? LOCK_NUM : usage == 0x39 ? LOCK_CAPS : usage == 0x47 ? LOCK_SCROLL : 0;
}
