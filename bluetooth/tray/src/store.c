/* store.c - the paired devices in the registry, one key per device:
 *
 *   HKEY_LOCAL_MACHINE\Software\NET98\Bluetooth\Devices\<address>
 *     Address        6 bytes, as on the air (least significant byte first)
 *     Name, Class
 *     LinkKey        16 bytes; absent when the device must be paired again
 *     LinkKeyType
 *     Flags          what SDP said (BT_RF_* in bt.h)
 *     Vendor, Product, Version
 *     HidDescriptor  the HID report descriptor
 *
 * With these a device that connects to us can be used without asking it
 * anything. The link key is what lets the device in: whoever can read this
 * key can pretend to be this computer to the device. On Windows 98 every
 * program can. */
#include <windows.h>
#include "store.h"

#define REG_DEVICES "Software\\NET98\\Bluetooth\\Devices"

static void key_name(const u8 addr[6], char *out)
{
    lstrcpyA(out, REG_DEVICES "\\");
    hci_addr_text(addr, out + lstrlenA(out));
}

static DWORD get_dword(HKEY k, const char *name)
{
    DWORD v = 0, n = sizeof(v), type;
    if (RegQueryValueExA(k, name, 0, &type, (BYTE *)&v, &n) != ERROR_SUCCESS || type != REG_DWORD)
        return 0;
    return v;
}

/* a binary value of at most max bytes; returns its length, 0 if absent or longer */
static DWORD get_bytes(HKEY k, const char *name, void *out, DWORD max)
{
    DWORD n = max, type;
    if (RegQueryValueExA(k, name, 0, &type, out, &n) != ERROR_SUCCESS || type != REG_BINARY)
        return 0;
    return n;
}

void store_load(struct bt_stack *s)
{
    static struct bt_record r;      /* 1 KB: not on the stack */
    HKEY root, k;
    DWORD i;
    char name[64];

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_DEVICES, 0, KEY_READ, &root) != ERROR_SUCCESS)
        return;
    for (i = 0; RegEnumKeyA(root, i, name, sizeof(name)) == ERROR_SUCCESS; i++) {
        DWORD n, type;
        if (RegOpenKeyExA(root, name, 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        ZeroMemory(&r, sizeof(r));
        if (get_bytes(k, "Address", r.addr, 6) == 6) {
            n = sizeof(r.name) - 1;
            if (RegQueryValueExA(k, "Name", 0, &type, (BYTE *)r.name, &n) != ERROR_SUCCESS || type != REG_SZ)
                r.name[0] = 0;
            r.name[sizeof(r.name) - 1] = 0;
            r.cod = get_dword(k, "Class");
            r.has_key = get_bytes(k, "LinkKey", r.key, 16) == 16;
            r.key_type = (u8)get_dword(k, "LinkKeyType");
            r.flags = (u8)get_dword(k, "Flags");
            r.vendor = (u16)get_dword(k, "Vendor");
            r.product = (u16)get_dword(k, "Product");
            r.version = (u16)get_dword(k, "Version");
            r.desc_len = (u16)get_bytes(k, "HidDescriptor", r.desc, HID_DESC_MAX);
            bts_load(s, &r);
        }
        RegCloseKey(k);
    }
    RegCloseKey(root);
}

static void set_dword(HKEY k, const char *name, DWORD v)
{
    RegSetValueExA(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
}

void store_save(void *ctx, const struct bt_record *r)
{
    char path[100];
    HKEY k;
    DWORD disp;
    (void)ctx;
    key_name(r->addr, path);
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0, 0, 0, KEY_WRITE, 0, &k, &disp) != ERROR_SUCCESS)
        return;
    RegSetValueExA(k, "Address", 0, REG_BINARY, r->addr, 6);
    RegSetValueExA(k, "Name", 0, REG_SZ, (const BYTE *)r->name, (DWORD)lstrlenA(r->name) + 1);
    set_dword(k, "Class", r->cod);
    if (r->has_key)
        RegSetValueExA(k, "LinkKey", 0, REG_BINARY, r->key, 16);
    else
        RegDeleteValueA(k, "LinkKey");
    set_dword(k, "LinkKeyType", r->key_type);
    set_dword(k, "Flags", r->flags);
    set_dword(k, "Vendor", r->vendor);
    set_dword(k, "Product", r->product);
    set_dword(k, "Version", r->version);
    RegSetValueExA(k, "HidDescriptor", 0, REG_BINARY, r->desc, r->desc_len);
    RegCloseKey(k);
}

void store_delete(void *ctx, const u8 addr[6])
{
    char path[100];
    (void)ctx;
    key_name(addr, path);
    RegDeleteKeyA(HKEY_LOCAL_MACHINE, path);
}
