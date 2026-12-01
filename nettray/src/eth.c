/* eth.c - watches the VAIO's wired port (Atheros AR8132).
 *
 * Its real-mode NDIS2 driver never tells Windows about the cable, so Windows
 * 98 neither notices a plug nor asks for an address. Every 2 s the PHY's
 * link bit is read through W98WIFI.VXD (tr_eth). A change counts after two
 * readings in a row (so 2-4 s). The address is looked up every 5 s until
 * there is one, then every 30 s: GetAdaptersInfo is slow on Windows 98. Cable in: Wi-Fi off (wifi_set_wired) and a DHCP renew
 * on the wired adapter. Cable out: the wired address is released (so its
 * gateway goes away) and Wi-Fi comes back.
 *
 * With L1C98.SYS (the XP driver with its shim) the PHY is the driver's -
 * reads from here would race its own - so the link comes from a plain MAC
 * register instead (read_link). The rest is the same. */
#include "eth.h"
#include "wifi.h"
#include "transport.h"
#include "iphlp.h"
#include "log.h"

static HWND notify_wnd;
static CRITICAL_SECTION lock;
static eth_status status;

static void publish(int state, const tr_eth_state *e, const char *ip)
{
    int changed;
    EnterCriticalSection(&lock);
    changed = status.state != state || lstrcmpA(status.ip, ip) ||
              (e && (status.speed != e->speed || status.full != e->full));
    status.state = state;
    if (e) {
        status.speed = e->speed;
        status.full = e->full;
    }
    lstrcpynA(status.ip, ip, sizeof(status.ip));
    LeaveCriticalSection(&lock);
    if (changed)
        PostMessageA(notify_wnd, WM_WIFI_STATUS, 0, 0);
}

static int usable(const char *ip)
{
    /* nothing, or Windows' own fallback (169.254.x.x) after a DHCP timeout */
    return ip[0] && !(ip[0] == '1' && ip[1] == '6' && ip[2] == '9' && ip[3] == '.' &&
                      ip[4] == '2' && ip[5] == '5' && ip[6] == '4' && ip[7] == '.');
}

/* the wired adapter in Windows' list: by its name ("Atheros AR8131/AR8132
 * PCI-E ..."); the chip's address registers are only a fallback - the
 * NDIS2 driver does not keep them (on the VAIO they read 09-7B-08-.. and
 * 00-24-BE-04-09-7B while the adapter is 00-24-BE-04-09-78) */
static long find(const tr_eth_state *e, char *ip)
{
    static const unsigned char by_name[6];
    long idx = iph_find(by_name, "AR81", ip);
    return idx >= 0 ? idx : iph_find(e->mac, 0, ip);
}

static void cable_in(const tr_eth_state *e, int at_start)
{
    char ip[16];
    long idx;
    if (e->speed)
        wt_log("cable: connected (%d Mbit/s %s duplex)%s", e->speed, e->full ? "full" : "half",
               at_start ? " at start" : "");
    else
        wt_log("cable: connected%s", at_start ? " at start" : "");
    wifi_set_wired(1);
    idx = find(e, ip);
    publish(ETH_UP, e, usable(ip) ? ip : "");
    if (idx < 0) {
        wt_log("cable: the wired adapter is not in Windows' list");
        return;
    }
    /* at start Windows has asked for an address already; after a plug-in
       (released when unplugged) or without a usable one: ask now */
    if (!at_start || !usable(ip)) {
        if (iph_dhcp(idx, 0, 1) != 0)
            iph_dhcp(idx, 1, 1);
        find(e, ip);
        wt_log("cable: address %s", ip[0] ? ip : "(none)");
        publish(ETH_UP, e, usable(ip) ? ip : "");
    }
}

static void cable_out(const tr_eth_state *e, int at_start)
{
    char ip[16];
    long idx;
    wt_log("cable: not connected%s", at_start ? " at start" : "");
    idx = find(e, ip);
    if (idx >= 0 && ip[0])
        iph_dhcp(idx, 1, 0);        /* drop the wired gateway: Wi-Fi's is the one */
    publish(ETH_DOWN, e, "");
    wifi_set_wired(0);
}

/* is the wired port's adapter (Class\Net\nnnn) set up with L1C98.SYS? */
static int l1c98_drives_port(void)
{
    HKEY net, k;
    char key[16], v[64];
    DWORD i, sz, type;
    int found = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "System\\CurrentControlSet\\Services\\Class\\Net",
                      0, KEY_READ, &net) != ERROR_SUCCESS)
        return 0;
    for (i = 0; !found && RegEnumKeyA(net, i, key, sizeof(key)) == ERROR_SUCCESS; i++) {
        if (RegOpenKeyExA(net, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        sz = sizeof(v);
        if (RegQueryValueExA(k, "DeviceVxDs", 0, &type, (LPBYTE)v, &sz) == ERROR_SUCCESS &&
            type == REG_SZ) {
            v[sizeof(v) - 1] = 0;
            found = !lstrcmpiA(v, "l1c98.sys");
        }
        RegCloseKey(k);
    }
    RegCloseKey(net);
    return found;
}

/* The link, from whichever source fits the wired driver. 0 = read (e->link
 * is 1, 0 or -1), anything else = no reading.
 *
 * With L1C98.SYS the PHY belongs to the driver, so the MAC control register
 * (1480h) is read instead: the driver sets TX and RX enable (bits 0 and 1)
 * when the link comes up and clears them when it goes (seen on the VAIO:
 * 14105CEF with the cable, 14105CEC without). Bit 5 is full duplex; the
 * speed is not known this way (0). */
static int read_link(tr_eth_state *e, int l1c)
{
    unsigned long v[4];
    int r;
    if (!l1c)
        return tr_eth(e);
    ZeroMemory(e, sizeof(*e));
    r = tr_eth_regs(v);
    if (r < 0)
        return -1;
    if (r > 0)
        return 0;                   /* found stays 0 */
    e->found = 1;
    e->link = (v[0] & 3) == 3;
    e->full = (v[0] & 0x20) != 0;
    return 0;
}

static DWORD WINAPI eth_thread(LPVOID p)
{
    tr_eth_state e;
    int shown = -1, pending = -1;
    DWORD last_ip = 0;
    int l1c = l1c98_drives_port();
    (void)p;
    for (;;) {                      /* W98WIFI.VXD is loaded by the Wi-Fi worker */
        int t = wifi_transport_state();
        if (t > 0)
            break;
        if (t < 0)
            return 0;
        Sleep(500);
    }
    if (read_link(&e, l1c) != 0) {
        wt_log("cable: W98WIFI.VXD cannot read the wired port (restart Windows after an update)");
        return 0;
    }
    if (!e.found) {
        wt_log("cable: no Atheros wired chip found");
        return 0;
    }
    if (l1c)
        wt_log("cable: the wired port runs on L1C98.SYS - its link is read from the MAC register");
    else
        wt_log("cable: wired chip %04lX:%04lX", e.id & 0xFFFF, e.id >> 16);
    for (;;) {
        if (read_link(&e, l1c) == 0 && e.found && e.link >= 0) {
            if (e.link == shown) {
                pending = -1;
                if (shown == 1 && GetTickCount() - last_ip >= (status.ip[0] ? 30000u : 5000u)) {
                    char ip[16];
                    last_ip = GetTickCount();
                    find(&e, ip);
                    publish(ETH_UP, &e, usable(ip) ? ip : "");
                }
            } else if (shown < 0 || e.link == pending) {
                int at_start = shown < 0;
                shown = e.link;
                pending = -1;
                if (shown)
                    cable_in(&e, at_start);
                else
                    cable_out(&e, at_start);
                last_ip = GetTickCount();
            } else
                pending = e.link;   /* wait for a second reading */
        }
        Sleep(2000);
    }
    return 0;
}

void eth_start(HWND notify)
{
    DWORD id;
    HANDLE h;
    notify_wnd = notify;
    InitializeCriticalSection(&lock);
    status.state = ETH_NONE;
    h = CreateThread(0, 0, eth_thread, 0, 0, &id);
    if (h)
        CloseHandle(h);
}

void eth_get_status(eth_status *st)
{
    EnterCriticalSection(&lock);
    *st = status;
    LeaveCriticalSection(&lock);
}
