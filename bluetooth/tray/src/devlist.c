/* devlist.c - see devlist.h */
#include "devlist.h"

static int same(const unsigned char *a, const unsigned char *b)
{
    int i;
    for (i = 0; i < 6; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static void copy_name(char *d, const char *s)
{
    int i;
    for (i = 0; i < 248 && s[i]; i++)
        d[i] = s[i];
    d[i] = 0;
}

void devlist_clear(struct devlist *l)
{
    l->count = 0;
}

int devlist_find(const struct devlist *l, const unsigned char addr[6])
{
    int i;
    for (i = 0; i < l->count; i++)
        if (same(l->dev[i].addr, addr))
            return i;
    return -1;
}

int devlist_merge(struct devlist *l, const struct bt_found *f, int *added)
{
    int i = devlist_find(l, f->addr);
    *added = 0;
    if (i < 0) {
        if (l->count >= DEVLIST_MAX)
            return -1;
        i = l->count++;
        l->dev[i] = *f;
        *added = 1;
        return i;
    }
    if (f->name[0])
        copy_name(l->dev[i].name, f->name);
    if (f->has_rssi) {
        l->dev[i].has_rssi = 1;
        l->dev[i].rssi = f->rssi;
    }
    if (f->cod)
        l->dev[i].cod = f->cod;
    l->dev[i].psrm = f->psrm;
    l->dev[i].clock = f->clock;
    return i;
}

int devlist_set_name(struct devlist *l, const unsigned char addr[6], const char *name)
{
    int i = devlist_find(l, addr);
    if (i >= 0 && name[0])
        copy_name(l->dev[i].name, name);
    return i;
}

const char *devlist_type_text(unsigned long cod)
{
    unsigned maj = (cod >> 8) & 0x1F, minor = (cod >> 2) & 0x3F;
    switch (maj) {
    case 1: return "Computer";
    case 2: return "Phone";
    case 3: return "Network";
    case 4:
        switch (minor) {
        case 1: return "Headset";
        case 2: return "Hands-free";
        case 5: return "Speaker";
        case 6: return "Headphones";
        case 8: return "Car audio";
        }
        return "Audio";
    case 5:
        switch (minor >> 4) {
        case 1: return "Keyboard";
        case 2: return "Mouse";
        case 3: return "Keyboard+mouse";
        }
        switch (minor & 0x0F) {
        case 1: return "Joystick";
        case 2: return "Gamepad";
        case 3: return "Remote control";
        case 5: return "Tablet";
        }
        return "Input device";
    case 6: return (cod & 0x80) ? "Printer" : (cod & 0x20) ? "Camera" : "Imaging";
    case 7: return "Wearable";
    case 8: return "Toy";
    case 9: return "Health";
    }
    return "Device";
}

const char *devlist_signal_text(const struct bt_found *f)
{
    if (!f->has_rssi)
        return "";
    if (f->rssi >= -60)
        return "Strong";
    if (f->rssi >= -75)
        return "Good";
    return "Weak";
}
