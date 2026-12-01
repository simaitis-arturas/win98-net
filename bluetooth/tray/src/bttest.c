/*
 * bttest.c - BTTEST.EXE: first light for the Bluetooth radio on Windows 98.
 *
 * Talks to W98BT.SYS and:
 *   1. shows what the driver sees (USB ids, endpoints, start status)
 *   2. resets the radio and reads its version, address, name, buffers
 *   3. searches for nearby devices for ~10 seconds and asks each for its name
 * Everything shown is also written to BTTEST.LOG next to the program.
 */
#include <windows.h>
#include "btio.h"
#include "hci.h"

#define MAX_FOUND 32

static HANDLE logf = INVALID_HANDLE_VALUE;
static struct bt_found found[MAX_FOUND];
static int nfound;
static unsigned char pkt[W98BT_MAX_PKT];

static void out(const char *fmt, ...)
{
    char buf[1100];
    DWORD n;
    va_list ap;
    va_start(ap, fmt);
    n = (DWORD)wvsprintfA(buf, fmt, ap);
    va_end(ap);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buf, n, &n, 0);
    if (logf != INVALID_HANDLE_VALUE)
        WriteFile(logf, buf, lstrlenA(buf), &n, 0);
}

static void open_log(void)
{
    char path[MAX_PATH];
    int i = (int)GetModuleFileNameA(0, path, MAX_PATH);
    while (i > 0 && path[i - 1] != '\\')
        i--;
    lstrcpyA(path + i, "BTTEST.LOG");
    logf = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, 0, 0);
}

static void dump(const char *what, const unsigned char *p, unsigned n)
{
    char line[80];
    unsigned i, o;
    static const char hx[] = "0123456789abcdef";
    out("%s (%u bytes):\r\n", what, n);
    for (i = 0; i < n; i += 16) {
        unsigned j;
        o = 0;
        line[o++] = ' ';
        line[o++] = ' ';
        for (j = i; j < n && j < i + 16; j++) {
            line[o++] = hx[p[j] >> 4];
            line[o++] = hx[p[j] & 15];
            line[o++] = ' ';
        }
        line[o] = 0;
        out("%s\r\n", line);
    }
}

static void remember(const struct bt_found *f)
{
    int i;
    for (i = 0; i < nfound; i++)
        if (memcmp(found[i].addr, f->addr, 6) == 0) {
            if (f->name[0])
                lstrcpyA(found[i].name, f->name);
            if (f->has_rssi) {
                found[i].has_rssi = 1;
                found[i].rssi = f->rssi;
            }
            return;
        }
    if (nfound < MAX_FOUND) {
        char a[20], c[80];
        found[nfound++] = *f;
        hci_addr_text(f->addr, a);
        hci_cod_text(f->cod, c);
        out("  found %s  %s%s\r\n", a, c, hci_cod_is_pointer(f->cod) ? "  <-- mouse" : "");
    }
}

/* events that are not the answer we are waiting for */
static void other_event(const unsigned char *ev, unsigned len)
{
    struct bt_found f[8];
    int i, n = hci_parse_inquiry(ev, len, f, 8);
    for (i = 0; i < n; i++)
        remember(&f[i]);
    if (ev[0] == HCI_EV_HW_ERROR)
        out("  radio reports a hardware error (code %u)\r\n", len > 2 ? ev[2] : 0);
}

/* send a command, wait for its Command Complete / Command Status.
 * Returns the HCI status, or -1 when nothing came back. */
static int command(unsigned short op, const void *params, unsigned n,
                   const unsigned char **ret, unsigned *ret_len, DWORD timeout)
{
    DWORD start = GetTickCount();
    int r = bt_cmd(op, params, n);
    if (r != 0) {
        out("  sending command %04x failed (error %d)\r\n", op, r);
        return -1;
    }
    while (GetTickCount() - start < timeout) {
        unsigned st;
        int len = bt_read(pkt, 500);
        if (len < 0) {
            out("  reading from the driver failed (error %lu)\r\n", GetLastError());
            return -1;
        }
        if (len < 3 || pkt[0] != W98BT_PKT_EVENT)
            continue;
        if (hci_cmd_result(pkt + 1, (unsigned)len - 1, op, &st, ret, ret_len))
            return (int)st;
        other_event(pkt + 1, (unsigned)len - 1);
    }
    out("  no answer to command %04x within %lu ms\r\n", op, timeout);
    return -1;
}

/* wait for one event code; inquiry results seen meanwhile are collected */
static int wait_event(unsigned char code, DWORD timeout)
{
    DWORD start = GetTickCount();
    while (GetTickCount() - start < timeout) {
        int len = bt_read(pkt, 500);
        if (len < 0)
            return -1;
        if (len < 3 || pkt[0] != W98BT_PKT_EVENT)
            continue;
        if (pkt[1] == code)
            return len - 1;
        other_event(pkt + 1, (unsigned)len - 1);
    }
    return 0;
}

static void show_info(void)
{
    W98BT_INFO in;
    static const char *states[] = { "loaded, not started", "running", "start FAILED", "stopped" };
    if (bt_info(&in) != 0) {
        out("driver: cannot read its status\r\n");
        return;
    }
    out("driver: W98BT.SYS v%lu, %s\r\n", in.version, in.state < 4 ? states[in.state] : "?");
    out("  USB device %04x:%04x rev %04x, %u interfaces\r\n", in.vid, in.pid, in.rev, in.num_ifaces);
    out("  endpoints: events %02x (%u), ACL in %02x (%u), ACL out %02x (%u)\r\n",
        in.ep_event, in.mps_event, in.ep_acl_in, in.mps_acl_in, in.ep_acl_out, in.mps_acl_out);
    if (in.start_step)
        out("  start stopped at step %lu, status %08lx\r\n", in.start_step, in.start_status);
    out("  events in %lu, ACL in %lu, commands out %lu, ACL out %lu\r\n",
        in.rx_events, in.rx_acl, in.tx_cmds, in.tx_acl);
    out("  USB errors %lu (last %08lx / USBD %08lx), dropped %lu, bad %lu, reads running %lu\r\n",
        in.usb_errors, in.last_nt_status, in.last_usb_status, in.dropped, in.bad_packets, in.readers);
    if (in.state != W98BT_STATE_RUNNING) {
        unsigned char d[600];
        unsigned n;
        if (bt_desc(d, sizeof(d), &n) == 0 && n)
            dump("  USB descriptors", d, n);
    }
}

/* make this computer discoverable as "VAIO W98" for a minute, so a phone can
 * check that the radio really transmits; connection attempts are refused */
static void visible_test(void)
{
    static const char name[] = "VAIO W98";
    unsigned char nm[248], cod[3] = { 0x0C, 0x01, 0x00 };  /* computer: laptop */
    unsigned char scan = 3;                                 /* inquiry + page scan */
    DWORD t0, shown = 99;
    int requests = 0;

    memset(nm, 0, sizeof(nm));
    memcpy(nm, name, sizeof(name));
    out("Visibility test: for 60 seconds this computer shows up as \"%s\".\r\n"
        "Open Bluetooth settings on a phone and search; if \"%s\" appears,\r\n"
        "the radio transmits fine. (Do not pair; it is refused.)\r\n", name, name);
    if (command(HCI_WRITE_LOCAL_NAME, nm, sizeof(nm), 0, 0, 2000) != 0 ||
        command(HCI_WRITE_CLASS_OF_DEVICE, cod, 3, 0, 0, 2000) != 0 ||
        command(HCI_WRITE_SCAN_ENABLE, &scan, 1, 0, 0, 2000) != 0) {
        out("  the radio refused to become visible\r\n");
        return;
    }
    t0 = GetTickCount();
    while (GetTickCount() - t0 < 60000) {
        DWORD left = (60000 - (GetTickCount() - t0)) / 10000;
        int len;
        if (left != shown) {
            out("  %lu s left\r\n", (left + 1) * 10);
            shown = left;
        }
        len = bt_read(pkt, 500);
        if (len < 3 || pkt[0] != W98BT_PKT_EVENT)
            continue;
        if (pkt[1] == HCI_EV_CONN_REQUEST && len >= 1 + 2 + 10) {
            unsigned char rej[7];
            char a[20], c[80];
            hci_addr_text(pkt + 3, a);
            hci_cod_text(pkt[9] | (pkt[10] << 8) | ((unsigned long)pkt[11] << 16), c);
            out("  %s (%s) tried to connect: the radio works both ways\r\n", a, c);
            memcpy(rej, pkt + 3, 6);
            rej[6] = 0x0F;                  /* rejected: unacceptable address */
            bt_cmd(HCI_REJECT_CONN_REQUEST, rej, 7);
            requests++;
        } else if (pkt[1] != HCI_EV_CMD_STATUS && pkt[1] != HCI_EV_CMD_COMPLETE &&
                   pkt[1] != HCI_EV_CONN_COMPLETE) {
            dump("  event", pkt + 1, (unsigned)len - 1);
        }
    }
    scan = 0;
    command(HCI_WRITE_SCAN_ENABLE, &scan, 1, 0, 0, 2000);
    out("  visibility test over%s\r\n", requests ? "" : " (no connection attempts seen)");
}

static void pause(void)
{
    char c[8];
    DWORD n;
    out("\r\nPress Enter to close.\r\n");
    ReadFile(GetStdHandle(STD_INPUT_HANDLE), c, sizeof(c), &n, 0);
}

int bt_main(void)
{
    const unsigned char *r;
    unsigned rl;
    int st, i, e;
    char a[20], c[80];

    open_log();
    out("BTTEST - Bluetooth radio test for Windows 98\r\n\r\n");
    e = bt_open();
    if (e) {
        out("Cannot open the Bluetooth driver (error %d).\r\n"
            "Is W98BT.SYS installed for the Bluetooth radio in Device Manager?\r\n", e);
        pause();
        return 1;
    }
    show_info();
    bt_flush();

    out("\r\nReset: ");
    st = command(HCI_RESET, 0, 0, 0, 0, 5000);
    if (st != 0) {
        out("the radio did not answer the reset (%d). Stopping here.\r\n\r\n", st);
        show_info();
        pause();
        return 1;
    }
    out("ok\r\n");

    if (command(HCI_READ_LOCAL_VERSION, 0, 0, &r, &rl, 2000) == 0 && rl >= 8)
        out("Version: Bluetooth %s (HCI rev %u), LMP subversion %04x, made by %s (%u)\r\n",
            hci_version_text(r[0]), r[1] | (r[2] << 8), r[6] | (r[7] << 8),
            hci_manufacturer(r[4] | (r[5] << 8)), r[4] | (r[5] << 8));
    if (command(HCI_READ_BD_ADDR, 0, 0, &r, &rl, 2000) == 0 && rl >= 6) {
        hci_addr_text(r, a);
        out("Address: %s\r\n", a);
    }
    if (command(HCI_READ_LOCAL_NAME, 0, 0, &r, &rl, 2000) == 0 && rl >= 1) {
        char name[249];
        unsigned k;
        for (k = 0; k < rl && k < 248 && r[k]; k++)
            name[k] = (char)r[k];
        name[k] = 0;
        out("Name: \"%s\"\r\n", name);
    }
    if (command(HCI_READ_BUFFER_SIZE, 0, 0, &r, &rl, 2000) == 0 && rl >= 7)
        out("Buffers: %u x %u bytes ACL, %u x %u bytes SCO\r\n",
            r[3] | (r[4] << 8), r[0] | (r[1] << 8), r[5] | (r[6] << 8), r[2]);

    {
        unsigned char mode = 1;             /* inquiry results with signal strength */
        st = command(HCI_WRITE_INQUIRY_MODE, &mode, 1, 0, 0, 2000);
        out("Inquiry mode with signal strength: %s\r\n", st == 0 ? "ok" : "not accepted");
    }

    out("\r\nSearching for 20 seconds. Put the mouse in pairing mode now\r\n"
        "(usually: hold its connect button until the light blinks).\r\n"
        "A phone also shows up if its Bluetooth settings screen is open.\r\n");
    {
        unsigned char q[5] = { 0x33, 0x8B, 0x9E, 16, 0 };  /* general inquiry, 16 x 1.28 s */
        DWORD t0 = GetTickCount();
        st = command(HCI_INQUIRY, q, 5, 0, 0, 2000);
        if (st != 0)
            out("  the radio refused to search (%d: %s)\r\n", st, st > 0 ? hci_status_text((unsigned)st) : "no answer");
        else if (wait_event(HCI_EV_INQUIRY_COMPLETE, 30000) <= 0)
            out("  the search did not finish in time\r\n");
        else
            out("  search finished after %lu.%lu s, status %u (%s)\r\n",
                (GetTickCount() - t0) / 1000, (GetTickCount() - t0) / 100 % 10,
                pkt[3], hci_status_text(pkt[3]));
    }

    for (i = 0; i < nfound; i++) {
        unsigned char q[10];
        if (found[i].name[0])
            continue;
        memcpy(q, found[i].addr, 6);
        q[6] = found[i].psrm;
        q[7] = 0;
        q[8] = (unsigned char)found[i].clock;
        q[9] = (unsigned char)((found[i].clock >> 8) | 0x80);
        if (command(HCI_REMOTE_NAME_REQUEST, q, 10, 0, 0, 2000) != 0)
            continue;
        for (;;) {
            int len = wait_event(HCI_EV_REMOTE_NAME, 10000);
            if (len < 9)
                break;
            if (memcmp(pkt + 4, found[i].addr, 6) != 0)
                continue;
            if (pkt[3] == 0) {
                unsigned k;
                for (k = 0; k < 248 && 10 + k < (unsigned)len && pkt[10 + k]; k++)
                    found[i].name[k] = (char)pkt[10 + k];
                found[i].name[k] = 0;
            }
            break;
        }
    }

    out("\r\n%d device(s) found:\r\n", nfound);
    for (i = 0; i < nfound; i++) {
        hci_addr_text(found[i].addr, a);
        hci_cod_text(found[i].cod, c);
        out("  %s  \"%s\"  %s (class %06lx)", a, found[i].name[0] ? found[i].name : "?", c, found[i].cod);
        if (found[i].has_rssi)
            out("  %d dBm", found[i].rssi);
        out("%s\r\n", hci_cod_is_pointer(found[i].cod) ? "  <-- mouse" : "");
    }
    if (nfound == 0)
        out("  none. A mouse must be in pairing mode, and it must support Bluetooth\r\n"
            "  Classic (BR/EDR); this radio cannot see Bluetooth Low Energy-only devices.\r\n");
    out("\r\n");
    visible_test();
    out("\r\n");
    show_info();
    bt_close();
    pause();
    return 0;
}
