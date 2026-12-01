/* vxdio.c - transport for wifi.c using our own W98WIFI.VXD.
 * Implements transport.h. The VxD is loaded
 * dynamically from the program directory: CreateFile("\\.\<dir>\W98WIFI.VXD"). */
#include "transport.h"
#include "ndis80211.h"
#include "log.h"
#include "wifi.h"
#include "w98wifi_api.h"     /* vxd/src (build.sh adds the -I) */

const char *transport_missing_text = "W98WIFI.VXD could not be loaded";

static HANDLE vxd = INVALID_HANDLE_VALUE;
static unsigned char iobuf[sizeof(W98WIFI_OID_IN) + W98WIFI_OID_MAX];
static unsigned char outbuf[sizeof(W98WIFI_OID_OUT) + W98WIFI_OID_MAX];

struct tr_handle { int dummy; };
static struct tr_handle the_handle;

static int vioctl(DWORD code, const void *in, DWORD in_len, void *out, DWORD out_len, DWORD *ret)
{
    DWORD r = 0;
    BOOL ok = DeviceIoControl(vxd, code, (void *)in, in_len, out, out_len, &r, 0);
    if (ret)
        *ret = r;
    return ok ? 0 : -1;
}

static int get_info(W98WIFI_INFO *inf)
{
    DWORD r;
    ZeroMemory(inf, sizeof(*inf));
    return vioctl(W98WIFI_IOCTL_INFO, 0, 0, inf, sizeof(*inf), &r) == 0 && r == sizeof(*inf) ? 0 : -1;
}

int tr_load(void)
{
    char path[MAX_PATH + 8], dev[MAX_PATH + 16];
    int i;
    W98WIFI_INFO inf;
    if (vxd != INVALID_HANDLE_VALUE)
        return 0;
    /* installed location: the Windows SYSTEM folder; otherwise next to the exe */
    i = (int)GetSystemDirectoryA(path, MAX_PATH);
    if (i > 0 && i < MAX_PATH - 13) {
        lstrcpyA(path + i, path[i - 1] == '\\' ? "W98WIFI.VXD" : "\\W98WIFI.VXD");
        if (GetFileAttributesA(path) == 0xFFFFFFFF)
            i = 0;
    } else
        i = 0;
    if (!i) {
        GetModuleFileNameA(0, path, MAX_PATH);
        for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
            ;
        lstrcpyA(path + i, "W98WIFI.VXD");
    }
    wsprintfA(dev, "\\\\.\\%s", path);
    wt_log("loading VxD: CreateFile(%s)...", dev);
    vxd = CreateFileA(dev, 0, 0, 0, OPEN_EXISTING, 0, 0);
    wt_log("CreateFile returned %s", vxd == INVALID_HANDLE_VALUE ? "an error" : "a handle");
    if (vxd == INVALID_HANDLE_VALUE) {
        wt_log("CreateFile(%s) failed, error %lu; trying \\\\.\\W98WIFI.VXD", dev, GetLastError());
        vxd = CreateFileA("\\\\.\\W98WIFI.VXD", 0, 0, 0, OPEN_EXISTING, 0, 0);
    }
    if (vxd == INVALID_HANDLE_VALUE) {
        wt_log("W98WIFI.VXD could not be loaded, error %lu", GetLastError());
        return -1;
    }
    if (get_info(&inf) != 0) {
        wt_log("W98WIFI.VXD: INFO request failed");
        return -1;
    }
    wt_log("W98WIFI.VXD loaded: version %lu, protocol status %08lx, adapter state %lu",
           inf.version, inf.protocol_status, inf.adapter_state);
    if (inf.version != W98WIFI_VERSION) {
        /* a dynamic VxD stays loaded until Windows restarts */
        wt_log("W98WIFI.VXD in memory is version %lu, this program needs %d - restart Windows",
               inf.version, W98WIFI_VERSION);
        transport_missing_text = "Restart Windows to load the updated W98WIFI.VXD";
        return -1;
    }
    if (inf.protocol_status != 0) {
        wt_log("W98WIFI.VXD: NdisRegisterProtocol failed");
        return -1;
    }
    return 0;
}

int tr_eth_regs(unsigned long v[4])
{
    W98WIFI_ETH_REGS e;
    DWORD r;
    if (vxd == INVALID_HANDLE_VALUE)
        return -1;
    ZeroMemory(&e, sizeof(e));
    if (vioctl(W98WIFI_IOCTL_ETH_REGS, 0, 0, &e, sizeof(e), &r) != 0 || r != sizeof(e))
        return -1;
    if (!e.found)
        return 1;
    v[0] = e.mac_ctrl;
    v[1] = e.idle;
    v[2] = e.gphy;
    v[3] = e.r1418;
    return 0;
}

int tr_eth(tr_eth_state *s)
{
    W98WIFI_ETH e;
    DWORD r;
    ZeroMemory(s, sizeof(*s));
    if (vxd == INVALID_HANDLE_VALUE)
        return -1;
    ZeroMemory(&e, sizeof(e));
    if (vioctl(W98WIFI_IOCTL_ETH, 0, 0, &e, sizeof(e), &r) != 0 || r != sizeof(e))
        return -1;
    s->found = (int)e.found;
    s->id = e.id;
    for (r = 0; r < 6; r++)
        s->mac[r] = e.mac[r];
    if (!e.found)
        return 0;
    if (e.bmsr == 0xFFFFFFFF || e.bmsr == 0xFFFF)
        s->link = -1;
    else
        s->link = (e.bmsr & 4) != 0;
    if (s->link == 1 && e.pssr != 0xFFFFFFFF && (e.pssr & 0x0800)) {
        DWORD sp = e.pssr & 0xC000;
        s->speed = sp == 0x8000 ? 1000 : sp == 0x4000 ? 100 : 10;
        s->full = (e.pssr & 0x2000) != 0;
    }
    return 0;
}

tr_handle *tr_open(const char *name)
{
    (void)name;
    return &the_handle;
}

void tr_close(tr_handle *h)
{
    (void)h;
}

static void log_counters(const char *why)
{
    W98WIFI_INFO inf;
    if (get_info(&inf) == 0)
        wt_log("VxD %s: requests %lu, pended %lu, completed %lu, abandoned %lu, busy %lu; "
               "rx eapol %lu dropped %lu truncated %lu; tx %lu failed %lu; last indication %08lx",
               why, inf.req_total, inf.req_pended, inf.req_completed, inf.req_abandoned, inf.req_busy,
               inf.rx_eapol, inf.rx_dropped, inf.rx_truncated, inf.tx_frames, inf.tx_failed,
               inf.last_indication);
}

/* Run one OID request through the VxD. Requests NDIS completes later are
 * polled for up to 2 s, then abandoned (the VxD keeps the slot until NDIS
 * completes it, so a stuck request never blocks the others). */
static int oid_request(int set, DWORD oid, void *buf, DWORD *len)
{
    W98WIFI_OID_IN q;
    W98WIFI_OID_OUT *r = (W98WIFI_OID_OUT *)outbuf;
    DWORD ret = 0, start = GetTickCount(), slot;
    if (*len > W98WIFI_OID_MAX)
        *len = W98WIFI_OID_MAX;
    q.set = set ? 1 : 0;
    q.oid = oid;
    q.length = *len;
    CopyMemory(iobuf, &q, sizeof(q));
    if (set)
        CopyMemory(iobuf + sizeof(q), buf, *len);
    if (vioctl(W98WIFI_IOCTL_OID, iobuf, sizeof(q) + (set ? *len : 0), outbuf, sizeof(outbuf), &ret) != 0
        || ret < sizeof(*r)) {
        log_counters("rejected request");
        return -1;
    }
    slot = r->slot;
    while (r->state == W98WIFI_REQ_PENDING) {
        if (GetTickCount() - start > 2000) {
            wt_log("OID %08lx: no completion after 2 s, abandoned (slot %lu)", oid, slot);
            vioctl(W98WIFI_IOCTL_OID_ABANDON, &slot, sizeof(slot), 0, 0, &ret);
            log_counters("after abandon");
            return -1;
        }
        Sleep(5);
        if (vioctl(W98WIFI_IOCTL_OID_RESULT, &slot, sizeof(slot), outbuf, sizeof(outbuf), &ret) != 0
            || ret < sizeof(*r))
            return -1;
    }
    if (r->state != W98WIFI_REQ_DONE || r->status != 0)
        return -1;
    if (!set) {
        DWORD n = ret > sizeof(*r) ? ret - sizeof(*r) : 0;
        if (n > *len) n = *len;
        CopyMemory(buf, outbuf + sizeof(*r), n);
        *len = n;
    }
    return 0;
}

int tr_oid_get(tr_handle *h, DWORD oid, void *buf, DWORD *len)
{
    static int logged;
    int r = oid_request(0, oid, buf, len);
    (void)h;
    if (r && logged < 50) {
        logged++;
        wt_log("OID query %08lx failed (status %08lx)", oid, ((W98WIFI_OID_OUT *)outbuf)->status);
    }
    return r;
}

int tr_oid_set(tr_handle *h, DWORD oid, const void *buf, DWORD len)
{
    int r = oid_request(1, oid, (void *)buf, &len);
    (void)h;
    if (r || wifi_debug)
        wt_log("OID set %08lx (%lu bytes) -> %s %08lx", oid, len, r ? "FAILED" : "ok",
           ((W98WIFI_OID_OUT *)outbuf)->status);
    return r;
}

int tr_send(tr_handle *h, const void *frame, DWORD len)
{
    DWORD st = 0xFFFFFFFF, ret;
    (void)h;
    if (vioctl(W98WIFI_IOCTL_SEND, frame, len, &st, sizeof(st), &ret) != 0)
        return -1;
    if (st != 0)
        wt_log("send: NDIS status %08lx", st);
    return st == 0 ? 0 : -1;
}

int tr_peek(DWORD addr, void *buf, DWORD len)
{
    DWORD in[2], ret = 0;
    in[0] = addr;
    in[1] = len;
    return vioctl(W98WIFI_IOCTL_PEEK, in, sizeof(in), buf, len, &ret) == 0 && ret == len ? 0 : -1;
}

int tr_capture_eapol(tr_handle *h)
{
    /* NDIS only indicates frames to a binding whose packet filter is set:
     * directed frames are enough for the EAPOL handshake (the VxD keeps only
     * ethertype 0x888E). */
    DWORD filter = 0x00000001 /* NDIS_PACKET_TYPE_DIRECTED */, len = 4;
    (void)h;
    if (oid_request(1, 0x0001010E /* OID_GEN_CURRENT_PACKET_FILTER */, &filter, &len) != 0) {
        wt_log("could not set the receive filter - EAPOL frames will not arrive");
        return -1;
    }
    wt_log("receive filter set (directed frames)");
    return 0;
}

int tr_receive(tr_handle *h, tr_frame_cb cb, void *ctx)
{
    static unsigned char frame[1600];
    DWORD n = 0;
    (void)h;
    if (vioctl(W98WIFI_IOCTL_RECV, 0, 0, frame, sizeof(frame), &n) != 0)
        return -1;
    if (n == 0)
        return 1;                   /* nothing waiting: the caller picks the pause */
    cb(frame, n, ctx);
    return 0;
}

/* open adapter by its Class\Net key name and wait for completion */
static int open_adapter(const char *key)
{
    DWORD st = 0xFFFFFFFF, ret, start = GetTickCount();
    W98WIFI_INFO inf;
    if (vioctl(W98WIFI_IOCTL_OPEN, key, (DWORD)lstrlenA(key) + 1, &st, sizeof(st), &ret) != 0)
        return -1;
    while (get_info(&inf) == 0 && inf.adapter_state == W98WIFI_OPENING) {
        if (GetTickCount() - start > 5000)
            return -1;
        Sleep(20);
    }
    wt_log("  open %s -> state %lu, status %08lx", key, inf.adapter_state, inf.open_status);
    return inf.adapter_state == W98WIFI_OPEN ? 0 : -1;
}

static int has_word(const char *d, const char *const *words)
{
    int i, j;
    for (i = 0; words[i]; i++) {
        int wl = lstrlenA(words[i]);
        for (j = 0; d[j]; j++) {
            int k = 0;
            while (k < wl && d[j + k] && ((d[j + k] | 32) == (words[i][k] | 32))) k++;
            if (k == wl) return 1;
        }
    }
    return 0;
}

/* "Atheros" alone also names the wired port ("Atheros AR8131/AR8132 PCI-E
 * Fast Ethernet Controller"), an NDIS adapter of its own with L1C98.SYS */
static int is_wireless_desc(const char *d)
{
    static const char *const yes[] = { "Atheros", "Wireless", "WiFi", "Wi-Fi", "WLAN", "802.11", 0 };
    static const char *const no[] = { "Ethernet", 0 };
    return has_word(d, yes) && !has_word(d, no);
}

#define REG_NET "System\\CurrentControlSet\\Services\\Class\\Net"

void tr_adapter_desc(const char *key, char *desc, int len)
{
    HKEY net, k;
    DWORD sz = (DWORD)len, type;
    desc[0] = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_NET, 0, KEY_READ, &net) != ERROR_SUCCESS)
        return;
    if (RegOpenKeyExA(net, key, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, "DriverDesc", 0, &type, (LPBYTE)desc, &sz) != ERROR_SUCCESS || type != REG_SZ)
            desc[0] = 0;
        desc[len - 1] = 0;
        RegCloseKey(k);
    }
    RegCloseKey(net);
}

int tr_list_adapters(tr_adapter *out, int max)
{
    HKEY net;
    DWORD idx;
    int n = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, REG_NET, 0, KEY_READ, &net) != ERROR_SUCCESS)
        return 0;
    for (idx = 0; n < max && RegEnumKeyA(net, idx, out[n].key, sizeof(out[n].key)) == ERROR_SUCCESS; idx++) {
        tr_adapter_desc(out[n].key, out[n].desc, sizeof(out[n].desc));
        if (!out[n].desc[0])
            continue;
        out[n].looks_wireless = is_wireless_desc(out[n].desc);
        n++;
    }
    RegCloseKey(net);
    return n;
}

/* open one adapter and check that it is a wireless one */
static int try_adapter(const char *key, char *name, int name_len, unsigned char mac[6])
{
    char desc[128];
    tr_adapter_desc(key, desc, sizeof(desc));
    wt_log("adapter %s: %s", key, desc);
    if (open_adapter(key) == 0) {
        unsigned char ssid[36];
        DWORD len = sizeof(ssid), ml = 6;
        if (oid_request(0, OID_802_11_SSID, ssid, &len) == 0 &&
            oid_request(0, OID_802_3_CURRENT_ADDRESS, mac, &ml) == 0) {
            DWORD la = 1514, la_len = 4;
            lstrcpynA(name, key, name_len);
            wt_log("  -> wireless, MAC %02x:%02x:%02x:%02x:%02x:%02x",
                   mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
            /* make sure whole EAPOL frames fit in the receive lookahead */
            oid_request(1, 0x0001010F /* OID_GEN_CURRENT_LOOKAHEAD */, &la, &la_len);
            return 0;
        }
        wt_log("  -> not a wireless adapter");
        vioctl(W98WIFI_IOCTL_CLOSE, 0, 0, 0, 0, 0);
        Sleep(200);
    }
    return -1;
}

int tr_find_wireless(const char *preferred, char *name, int name_len, unsigned char mac[6])
{
    tr_adapter a[32];
    int n, i, pass;
    if (preferred && preferred[0]) {
        wt_log("trying the chosen adapter %s first", preferred);
        if (try_adapter(preferred, name, name_len, mac) == 0)
            return 0;
        wt_log("the chosen adapter %s did not work - detecting automatically", preferred);
    }
    n = tr_list_adapters(a, 32);
    if (n == 0)
        wt_log("no network adapters listed under Class\\Net");
    /* pass 0: adapters that look wireless, pass 1: everything else */
    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < n; i++) {
            if (a[i].looks_wireless != (pass == 0))
                continue;
            if (preferred && !lstrcmpA(a[i].key, preferred))
                continue;           /* already tried */
            if (try_adapter(a[i].key, name, name_len, mac) == 0)
                return 0;
        }
    return -1;
}
