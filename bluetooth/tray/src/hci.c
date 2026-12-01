/* hci.c - see hci.h */
#include "hci.h"

static void copy(unsigned char *d, const unsigned char *s, unsigned n)
{
    while (n--)
        *d++ = *s++;
}

unsigned hci_build_cmd(unsigned char *out, unsigned short op, const void *params, unsigned n)
{
    out[0] = (unsigned char)op;
    out[1] = (unsigned char)(op >> 8);
    out[2] = (unsigned char)n;
    if (n)
        copy(out + 3, params, n);
    return 3 + n;
}

int hci_cmd_result(const unsigned char *ev, unsigned len, unsigned short op,
                   unsigned *status, const unsigned char **ret, unsigned *ret_len)
{
    if (len < 2 || ev[1] + 2u > len)
        return 0;
    if (ev[0] == HCI_EV_CMD_COMPLETE && ev[1] >= 3 && (ev[3] | (ev[4] << 8)) == op) {
        /* event, len, num packets, opcode(2), return parameters (status first) */
        *status = ev[1] >= 4 ? ev[5] : 0;
        if (ret) {
            *ret = ev + 6;
            *ret_len = ev[1] >= 4 ? ev[1] - 4u : 0;
        }
        return 1;
    }
    if (ev[0] == HCI_EV_CMD_STATUS && ev[1] >= 4 && (ev[4] | (ev[5] << 8)) == op) {
        *status = ev[2];
        if (ret) {
            *ret = ev + 6;
            *ret_len = 0;
        }
        return 1;
    }
    return 0;
}

static unsigned long le24(const unsigned char *p)
{
    return p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16);
}

static void clear(struct bt_found *f)
{
    unsigned char *p = (unsigned char *)f;
    unsigned i;
    for (i = 0; i < sizeof(*f); i++)
        p[i] = 0;
}

/* name from extended inquiry response data: [len][type][data]... */
static void eir_name(const unsigned char *eir, unsigned n, char *out)
{
    unsigned i = 0;
    while (i < n && eir[i]) {
        unsigned l = eir[i], t;
        if (i + 1 + l > n)
            break;
        t = eir[i + 1];
        if ((t == 0x09 || (t == 0x08 && !out[0])) && l >= 1) {
            unsigned k, m = l - 1 < 248 ? l - 1 : 248;
            for (k = 0; k < m; k++)
                out[k] = (char)eir[i + 2 + k];
            out[m] = 0;
        }
        i += 1 + l;
    }
}

int hci_parse_inquiry(const unsigned char *ev, unsigned len, struct bt_found *out, int max)
{
    const unsigned char *p = ev + 2;
    unsigned plen, num, i;

    if (len < 3 || ev[1] + 2u > len)
        return 0;
    plen = ev[1];
    num = p[0];
    p++;
    switch (ev[0]) {
    case HCI_EV_INQUIRY_RESULT:     /* arrays: addr, psrm, reserved x2, cod, clock */
        if (plen < 1 + num * 14u)
            return 0;
        for (i = 0; i < num && (int)i < max; i++) {
            clear(&out[i]);
            copy(out[i].addr, p + 6 * i, 6);
            out[i].psrm = p[6 * num + i];
            out[i].cod = le24(p + 9 * num + 3 * i);
            out[i].clock = (unsigned short)(p[12 * num + 2 * i] | (p[12 * num + 2 * i + 1] << 8));
        }
        return (int)i;
    case HCI_EV_INQUIRY_RESULT_RSSI: /* arrays: addr, psrm, reserved, cod, clock, rssi */
        if (plen < 1 + num * 14u)
            return 0;
        for (i = 0; i < num && (int)i < max; i++) {
            clear(&out[i]);
            copy(out[i].addr, p + 6 * i, 6);
            out[i].psrm = p[6 * num + i];
            out[i].cod = le24(p + 8 * num + 3 * i);
            out[i].clock = (unsigned short)(p[11 * num + 2 * i] | (p[11 * num + 2 * i + 1] << 8));
            out[i].has_rssi = 1;
            out[i].rssi = (signed char)p[13 * num + i];
        }
        return (int)i;
    case HCI_EV_EXT_INQUIRY_RESULT: /* always one device, then 240 bytes of EIR */
        if (plen < 15 || max < 1)
            return 0;
        clear(&out[0]);
        copy(out[0].addr, p, 6);
        out[0].psrm = p[6];
        out[0].cod = le24(p + 8);
        out[0].clock = (unsigned short)(p[11] | (p[12] << 8));
        out[0].has_rssi = 1;
        out[0].rssi = (signed char)p[13];
        eir_name(p + 14, plen - 15, out[0].name);
        return 1;
    }
    return 0;
}

static const char hex[] = "0123456789ABCDEF";

void hci_addr_text(const unsigned char addr[6], char *out)
{
    int i;
    for (i = 5; i >= 0; i--) {
        *out++ = hex[addr[i] >> 4];
        *out++ = hex[addr[i] & 15];
        if (i)
            *out++ = ':';
    }
    *out = 0;
}

static void cat(char *d, const char *s)
{
    while (*d)
        d++;
    while ((*d++ = *s++) != 0)
        ;
}

int hci_cod_is_pointer(unsigned long cod)
{
    return ((cod >> 8) & 0x1F) == 0x05 && (((cod >> 6) & 3) & 2);
}

int hci_cod_is_keyboard(unsigned long cod)
{
    return ((cod >> 8) & 0x1F) == 0x05 && (((cod >> 6) & 3) & 1);
}

void hci_cod_text(unsigned long cod, char *out)
{
    static const char *major[] = { "Miscellaneous", "Computer", "Phone", "Network access point",
                                   "Audio/video", "Peripheral", "Imaging", "Wearable", "Toy", "Health" };
    unsigned maj = (cod >> 8) & 0x1F, minor = (cod >> 2) & 0x3F;
    out[0] = 0;
    cat(out, maj < 10 ? major[maj] : maj == 0x1F ? "Uncategorized" : "Unknown");
    if (maj == 5) {
        static const char *kind[] = { "", "keyboard", "mouse", "keyboard + mouse" };
        static const char *sub[] = { "", "joystick", "gamepad", "remote control", "sensor",
                                     "digitizer tablet", "card reader", "digital pen", "scanner", "gesture input" };
        unsigned k = (cod >> 6) & 3, s = (cod >> 2) & 0x0F;
        if (k || s)
            cat(out, ":");
        if (k) {
            cat(out, " ");
            cat(out, kind[k]);
        }
        if (s) {
            cat(out, " ");
            cat(out, s < 10 ? sub[s] : "other");
        }
    } else if (maj == 1) {
        static const char *c[] = { "", "desktop", "server", "laptop", "handheld", "palm", "wearable", "tablet" };
        if (minor && minor < 8) {
            cat(out, ": ");
            cat(out, c[minor]);
        }
    } else if (maj == 2) {
        static const char *c[] = { "", "cellular", "cordless", "smartphone", "modem", "ISDN" };
        if (minor && minor < 6) {
            cat(out, ": ");
            cat(out, c[minor]);
        }
    } else if (maj == 4) {
        static const char *c[] = { "", "headset", "hands-free", "", "microphone", "loudspeaker",
                                   "headphones", "portable audio", "car audio" };
        if (minor && minor < 9 && c[minor][0]) {
            cat(out, ": ");
            cat(out, c[minor]);
        }
    }
}

const char *hci_version_text(unsigned v)
{
    static const char *t[] = { "1.0b", "1.1", "1.2", "2.0", "2.1", "3.0", "4.0", "4.1", "4.2",
                               "5.0", "5.1", "5.2", "5.3", "5.4" };
    return v < sizeof(t) / sizeof(t[0]) ? t[v] : "?";
}

const char *hci_manufacturer(unsigned id)
{
    switch (id) {
    case 0: return "Ericsson";
    case 1: return "Nokia";
    case 2: return "Intel";
    case 3: return "IBM";
    case 4: return "Toshiba";
    case 6: return "Microsoft";
    case 9: return "Infineon";
    case 10: return "CSR";
    case 13: return "Texas Instruments";
    case 15: return "Broadcom";
    case 18: return "Zeevo";
    case 29: return "Qualcomm";
    case 69: return "Atheros";
    case 93: return "Realtek";
    }
    return "other";
}

const char *hci_status_text(unsigned st)
{
    switch (st) {
    case 0x00: return "ok";
    case 0x01: return "unknown command";
    case 0x02: return "unknown connection";
    case 0x04: return "page timeout";
    case 0x05: return "authentication failure";
    case 0x06: return "PIN or key missing";
    case 0x08: return "connection timeout";
    case 0x09: return "connection limit";
    case 0x0B: return "connection exists";
    case 0x0C: return "command disallowed";
    case 0x0D: return "refused: no resources";
    case 0x0E: return "refused: security";
    case 0x0F: return "refused: address";
    case 0x10: return "accept timeout";
    case 0x11: return "unsupported feature";
    case 0x12: return "invalid parameters";
    case 0x13: return "remote user ended connection";
    case 0x16: return "connection ended by local host";
    case 0x15: return "remote device powering off";
    case 0x18: return "pairing not allowed";
    case 0x1A: return "unsupported remote feature";
    case 0x1F: return "unspecified error";
    case 0x22: return "LMP response timeout";
    case 0x25: return "encryption mode not acceptable";
    case 0x37: return "simple pairing not supported by host";
    }
    return "error";
}

const char *hci_cmd_name(unsigned short op)
{
    switch (op) {
    case HCI_INQUIRY: return "Inquiry";
    case HCI_INQUIRY_CANCEL: return "Inquiry Cancel";
    case HCI_CREATE_CONNECTION: return "Create Connection";
    case HCI_DISCONNECT: return "Disconnect";
    case HCI_ACCEPT_CONN_REQUEST: return "Accept Connection Request";
    case HCI_REJECT_CONN_REQUEST: return "Reject Connection Request";
    case HCI_LINK_KEY_REPLY: return "Link Key Request Reply";
    case HCI_LINK_KEY_NEG_REPLY: return "Link Key Request Negative Reply";
    case HCI_PIN_CODE_REPLY: return "PIN Code Request Reply";
    case HCI_PIN_CODE_NEG_REPLY: return "PIN Code Request Negative Reply";
    case HCI_AUTH_REQUESTED: return "Authentication Requested";
    case HCI_SET_CONN_ENCRYPTION: return "Set Connection Encryption";
    case HCI_REMOTE_NAME_REQUEST: return "Remote Name Request";
    case HCI_IO_CAPABILITY_REPLY: return "IO Capability Request Reply";
    case HCI_USER_CONFIRM_REPLY: return "User Confirmation Request Reply";
    case HCI_USER_CONFIRM_NEG_REPLY: return "User Confirmation Request Negative Reply";
    case HCI_USER_PASSKEY_NEG_REPLY: return "User Passkey Request Negative Reply";
    case HCI_REMOTE_OOB_NEG_REPLY: return "Remote OOB Data Request Negative Reply";
    case HCI_IO_CAPABILITY_NEG_REPLY: return "IO Capability Request Negative Reply";
    case HCI_WRITE_DEFAULT_LINK_POLICY: return "Write Default Link Policy Settings";
    case HCI_SET_EVENT_MASK: return "Set Event Mask";
    case HCI_RESET: return "Reset";
    case HCI_WRITE_LOCAL_NAME: return "Write Local Name";
    case HCI_READ_LOCAL_NAME: return "Read Local Name";
    case HCI_WRITE_SCAN_ENABLE: return "Write Scan Enable";
    case HCI_WRITE_CLASS_OF_DEVICE: return "Write Class Of Device";
    case HCI_WRITE_INQUIRY_MODE: return "Write Inquiry Mode";
    case HCI_WRITE_SIMPLE_PAIRING: return "Write Simple Pairing Mode";
    case HCI_READ_LOCAL_VERSION: return "Read Local Version";
    case HCI_READ_LOCAL_FEATURES: return "Read Local Supported Features";
    case HCI_READ_BUFFER_SIZE: return "Read Buffer Size";
    case HCI_READ_BD_ADDR: return "Read BD_ADDR";
    }
    return "?";
}

const char *hci_event_name(unsigned code)
{
    switch (code) {
    case HCI_EV_INQUIRY_COMPLETE: return "Inquiry Complete";
    case HCI_EV_INQUIRY_RESULT: return "Inquiry Result";
    case HCI_EV_CONN_COMPLETE: return "Connection Complete";
    case HCI_EV_CONN_REQUEST: return "Connection Request";
    case HCI_EV_DISCONN_COMPLETE: return "Disconnection Complete";
    case HCI_EV_AUTH_COMPLETE: return "Authentication Complete";
    case HCI_EV_REMOTE_NAME: return "Remote Name Request Complete";
    case HCI_EV_ENCRYPTION_CHANGE: return "Encryption Change";
    case 0x0B: return "Read Remote Supported Features Complete";
    case 0x0C: return "Read Remote Version Complete";
    case HCI_EV_CMD_COMPLETE: return "Command Complete";
    case HCI_EV_CMD_STATUS: return "Command Status";
    case HCI_EV_HW_ERROR: return "Hardware Error";
    case HCI_EV_ROLE_CHANGE: return "Role Change";
    case HCI_EV_NUM_COMPLETED: return "Number Of Completed Packets";
    case HCI_EV_MODE_CHANGE: return "Mode Change";
    case HCI_EV_PIN_CODE_REQUEST: return "PIN Code Request";
    case HCI_EV_LINK_KEY_REQUEST: return "Link Key Request";
    case HCI_EV_LINK_KEY_NOTIFY: return "Link Key Notification";
    case 0x1A: return "Data Buffer Overflow";
    case 0x1B: return "Max Slots Change";
    case 0x1C: return "Read Clock Offset Complete";
    case 0x1D: return "Connection Packet Type Changed";
    case 0x20: return "Page Scan Repetition Mode Change";
    case HCI_EV_INQUIRY_RESULT_RSSI: return "Inquiry Result with RSSI";
    case 0x23: return "Read Remote Extended Features Complete";
    case 0x2E: return "Sniff Subrating";
    case HCI_EV_EXT_INQUIRY_RESULT: return "Extended Inquiry Result";
    case 0x30: return "Encryption Key Refresh Complete";
    case HCI_EV_IO_CAP_REQUEST: return "IO Capability Request";
    case HCI_EV_IO_CAP_RESPONSE: return "IO Capability Response";
    case HCI_EV_USER_CONFIRM_REQUEST: return "User Confirmation Request";
    case HCI_EV_USER_PASSKEY_REQUEST: return "User Passkey Request";
    case HCI_EV_REMOTE_OOB_REQUEST: return "Remote OOB Data Request";
    case HCI_EV_SIMPLE_PAIRING_DONE: return "Simple Pairing Complete";
    case 0x38: return "Link Supervision Timeout Changed";
    case HCI_EV_PASSKEY_NOTIFY: return "User Passkey Notification";
    case HCI_EV_KEYPRESS_NOTIFY: return "Keypress Notification";
    case 0x3D: return "Remote Host Supported Features Notification";
    }
    return "?";
}
