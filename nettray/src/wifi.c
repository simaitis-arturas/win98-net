/* wifi.c - Wi-Fi manager running in a worker thread.
 *
 * Talks to the 802.11 miniport (any NDIS 5.1 Wi-Fi driver) through W98WIFI.VXD (transport.h / vxdio.c)
 * and acts as the WPA2-PSK supplicant: EAPOL-Key frames queued by the VxD are
 * fed to wpa.c, replies are sent as raw Ethernet frames and the resulting
 * keys are installed with OID_802_11_ADD_KEY.
 */
#include <windows.h>
#include "wifi.h"
#include "wpa.h"
#include "transport.h"
#include "ndis80211.h"
#include "log.h"
#include "iphlp.h"

#define REG_PROFILES "Software\\NetTray\\Profiles"

/* ------------------------------------------------------------------ state */

static HWND notify_wnd;
static CRITICAL_SECTION lock;          /* protects nets[], status, cmd */
static HANDLE cmd_event, eapol_event;

static wifi_net nets[MAX_NETS];
static int net_count;
static wifi_status status;

enum { CMD_NONE, CMD_SCAN, CMD_CONNECT, CMD_DISCONNECT };
static struct {
    int type;
    char ssid[33];
    int sec;
    char secret[80];
    int has_secret;
    int remember;
} cmd;

/* worker-only */
static tr_handle *req_h, *cap_h;
static unsigned char our_mac[6];
static char adapter_name[256];

static struct {
    int active;                 /* a connection is wanted */
    char ssid[33];
    int sec;
    unsigned char pmk[32];
    DWORD started;
    int msg1_count;
    int ie_variant;             /* which RSN IE form we send in message 2 */
    int assoc_ie;               /* 0 = not asked yet, 1 = driver's IE in use, -1 = unavailable */
    int keys_installed;         /* PTK/GTK of this handshake are in the driver */
    int keys_pending;           /* message 4 sent, keys waiting for the AP to go quiet */
    DWORD keys_due;             /* GetTickCount() when the pending keys get installed */
    int msg4_sent;
    unsigned char pend_aa[6], pend_tk[16], pend_gtk[32], pend_gtk_rsc[8];
    u32 pend_gtk_len, pend_gtk_keyid;
    int pend_has_gtk;
    unsigned char key_anonce[32];
    unsigned char gtk_installed[32];
    u32 gtk_installed_len;
    unsigned char last_anonce[32];
    int sent_msg2;
    DWORD connected_at;
    DWORD last_media_ok;
    int dhcp_done;
} conn;

static wpa_sm sm;

/* EAPOL receive queue (filled by the capture thread) */
#define RXQ 8
static struct { unsigned char src[6]; unsigned char data[1600]; DWORD len; } rxq[RXQ];
static int rxq_head, rxq_tail;
static CRITICAL_SECTION rxq_lock;

/* ---------------------------------------------------------------- helpers */

/* Windows 95/98/Me: CreateThread fails if lpThreadId is NULL (NT allows it). */
static HANDLE start_thread(LPTHREAD_START_ROUTINE fn, const char *name)
{
    DWORD tid = 0;
    HANDLE h = CreateThread(0, 0, fn, 0, 0, &tid);
    if (!h)
        wt_log("CreateThread(%s) failed, error %lu", name, GetLastError());
    return h;
}

const char *wifi_sec_name(int sec)
{
    switch (sec) {
    case SEC_OPEN: return "Open";
    case SEC_WEP: return "WEP";
    case SEC_WPA2: return "WPA2";
    case SEC_WPA2_ENT: return "WPA2-Ent";
    case SEC_WPA1: return "WPA";
    }
    return "?";
}

int wifi_rssi_percent(int rssi)
{
    int p = (rssi + 95) * 2;        /* -95 dBm -> 0 %, -45 dBm -> 100 % */
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    return p;
}

static void set_status(int state, const char *msg)
{
    EnterCriticalSection(&lock);
    status.state = state;
    if (msg)
        lstrcpynA(status.msg, msg, sizeof(status.msg));
    LeaveCriticalSection(&lock);
    wt_log("status %d: %s", state, msg ? msg : "");
    PostMessageA(notify_wnd, WM_WIFI_STATUS, 0, 0);
}

static void put_le32(unsigned char *p, DWORD v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

static DWORD get_le32(const unsigned char *p)
{
    return (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16) | ((DWORD)p[3] << 24);
}

static int set_u32(DWORD oid, DWORD v)
{
    unsigned char b[4];
    put_le32(b, v);
    return tr_oid_set(req_h, oid, b, 4);
}

/* random bytes for the SNonce: SHA-1 over timers, MAC and a running pool */
static void wt_random(u8 *buf, u32 len)
{
    static u8 pool[20];
    static DWORD counter;
    while (len) {
        wt_sha1 c;
        LARGE_INTEGER pc;
        DWORD t = GetTickCount();
        u32 take = len < 20 ? len : 20;
        QueryPerformanceCounter(&pc);
        counter++;
        wt_sha1_init(&c);
        wt_sha1_update(&c, pool, 20);
        wt_sha1_update(&c, (u8 *)&pc, sizeof(pc));
        wt_sha1_update(&c, (u8 *)&t, 4);
        wt_sha1_update(&c, (u8 *)&counter, 4);
        wt_sha1_update(&c, our_mac, 6);
        wt_sha1_final(&c, pool);
        wt_memcpy(buf, pool, take);
        buf += take; len -= take;
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex(const char *s, unsigned char *out, int max)
{
    int n = 0;
    while (s[0] && s[1] && n < max) {
        int a = hexval(s[0]), b = hexval(s[1]);
        if (a < 0 || b < 0) return -1;
        out[n++] = (unsigned char)(a * 16 + b);
        s += 2;
    }
    return s[0] ? -1 : n;
}

static void to_hex(const unsigned char *p, int n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) { out[2 * i] = hx[p[i] >> 4]; out[2 * i + 1] = hx[p[i] & 15]; }
    out[2 * n] = 0;
}

/* --------------------------------------------------------------- profiles */
/* value name = SSID, data = "OPEN" | "WEP:<hex key>" | "WPA2:<64 hex PMK>" */

static int profile_load(const char *ssid, char *out, DWORD size)
{
    HKEY k;
    DWORD type, sz = size;
    int ok = 0;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_PROFILES, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExA(k, ssid, 0, &type, (LPBYTE)out, &sz) == ERROR_SUCCESS && type == REG_SZ;
        RegCloseKey(k);
    }
    return ok;
}

static void profile_save(const char *ssid, const char *data)
{
    HKEY k;
    DWORD disp;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, REG_PROFILES, 0, 0, 0, KEY_WRITE, 0, &k, &disp) == ERROR_SUCCESS) {
        RegSetValueExA(k, ssid, 0, REG_SZ, (const BYTE *)data, (DWORD)lstrlenA(data) + 1);
        RegCloseKey(k);
    }
}

int wifi_has_profile(const char *ssid)
{
    char buf[160];
    return profile_load(ssid, buf, sizeof(buf));
}

void wifi_forget(const char *ssid)
{
    HKEY k;
    int i;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_PROFILES, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        RegDeleteValueA(k, ssid);
        RegCloseKey(k);
    }
    EnterCriticalSection(&lock);
    for (i = 0; i < net_count; i++)
        if (!lstrcmpA(nets[i].ssid, ssid))
            nets[i].saved = 0;
    LeaveCriticalSection(&lock);
    wt_log("forgot network %s", ssid);
}

/* ---------------------------------------------------------------- scanning */

static void classify(wifi_net *n, const unsigned char *ies, DWORD ielen, DWORD privacy)
{
    DWORD pos = 12;                 /* skip timestamp, beacon interval, capability */
    int rsn = 0, rsn_psk = 0, wpa1 = 0;
    while (pos + 2 <= ielen) {
        unsigned char id = ies[pos], l = ies[pos + 1];
        const unsigned char *v = ies + pos + 2;
        if (pos + 2 + l > ielen)
            break;
        if (id == 48 && l >= 8) {
            /* version(2) group(4) pairwise count(2) pairwise list, AKM count(2) AKM list */
            DWORD p = 2, cnt, i;
            rsn = 1;
            wt_memcpy(n->group_cipher, v + p, 4);
            p += 4;
            if (p + 2 <= l) {
                cnt = v[p] | (v[p + 1] << 8);
                p += 2 + 4 * cnt;
                if (p + 2 <= l) {
                    cnt = v[p] | (v[p + 1] << 8);
                    p += 2;
                    for (i = 0; i < cnt && p + 4 <= l; i++, p += 4)
                        if (v[p] == 0x00 && v[p + 1] == 0x0f && v[p + 2] == 0xac && v[p + 3] == 2)
                            rsn_psk = 1;
                }
            } else {
                rsn_psk = 1;
            }
        } else if (id == 221 && l >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xf2 && v[3] == 1) {
            wpa1 = 1;
        }
        pos += 2 + l;
    }
    if (rsn)
        n->sec = rsn_psk ? SEC_WPA2 : SEC_WPA2_ENT;
    else if (wpa1)
        n->sec = SEC_WPA1;
    else
        n->sec = privacy ? SEC_WEP : SEC_OPEN;
}

/* ---- driver trace: the ATHW.SYS shim keeps a ring of the driver's recent
 * NDIS calls; it is read through the VxD's PEEK (no NDIS involved), and each
 * line is committed to disk so the log survives a freeze ---- */
static volatile DWORD trace_addr, trace_slots, drv_base, trace_seen, trace_until, trace_esz = 24;

static const char *drv_addr(DWORD a, char *buf)
{
    if (drv_base && a >= drv_base && a < drv_base + 0x190000)
        wsprintfA(buf, "athw+%05lx", a - drv_base + 0x10000);
    else
        wsprintfA(buf, "%08lx", a);
    return buf;
}

static void trace_log_entry(const DWORD *e)
{
    char x[24], y[24];
    switch (e[1]) {
    case 1: wt_log("T %lu tinit  %08lx fn %s ctx %08lx from %s", e[0], e[2], drv_addr(e[3], x), e[4], drv_addr(e[5], y)); break;
    case 2: wt_log("T %lu tset   %08lx %lu ms from %s", e[0], e[2], e[3], drv_addr(e[5], x)); break;
    case 3: wt_log("T %lu tcancel %08lx armed %lu ok %lu from %s", e[0], e[2], e[3], e[4], drv_addr(e[5], x)); break;
    case 4: wt_log("T %lu fire   %08lx fn %s%s", e[0], e[2], drv_addr(e[3], x), e[4] ? "" : " (blocked)"); break;
    case 5: wt_log("T %lu fire done %s", e[0], drv_addr(e[2], x)); break;
    case 6: wt_log("T %lu free   %08lx len %lu%s from %s", e[0], e[2], e[3], e[4] ? " KEPT (timer queued)" : "", drv_addr(e[5], x)); break;
    case 7: wt_log("T %lu alloc  %08lx len %lu st %08lx from %s", e[0], e[2], e[3], e[4], drv_addr(e[5], x)); break;
    case 8: wt_log("T %lu STATUS %08lx size %lu data %08lx from %s", e[0], e[2], e[3], e[4], drv_addr(e[5], x)); break;
    case 9: wt_log("T %lu status complete from %s", e[0], drv_addr(e[5], x)); break;
    case 10: wt_log("T %lu query  %08lx len %lu -> %08lx", e[0], e[2], e[3], e[4]); break;
    case 11:
        if (e[4] == 0xFFFFFFFF) wt_log("T %lu set    %08lx len %lu ...", e[0], e[2], e[3]);
        else wt_log("T %lu set    %08lx len %lu -> %08lx", e[0], e[2], e[3], e[4]);
        break;
    case 12: wt_log("T %lu interrupt DPCs: %lu started, %lu finished%s", e[0], e[2], e[3], e[2] != e[3] ? "  <-- one running" : ""); break;
    case 13: wt_log("T %lu sends: %lu started, %lu finished%s", e[0], e[2], e[3], e[2] != e[3] ? "  <-- one running" : ""); break;
    case 14: wt_log("T %lu tset on pending timer %08lx: restarted (cancel %lu) from %s", e[0], e[2], e[3], drv_addr(e[5], x)); break;
    case 15: wt_log("T %lu SLEEP x%lu, %lu us asked%s, from %s, t=%lu..%lu ms", e[0], e[2], e[3],
                    e[4] ? " (in DPC: spun, capped)" : "", drv_addr(e[5], x), e[6], e[7]); break;
    case 16: wt_log("T %lu stall x%lu, %lu us asked, from %s, t=%lu..%lu ms (%lu ms real)", e[0], e[2], e[3],
                    drv_addr(e[5], x), e[6], e[7], e[7] - e[6]); break;
    case 17: wt_log("T %lu shared mem %lu bytes: %lu ok, %lu FAILED, from %s, t=%lu..%lu", e[0], e[4], e[2], e[3],
                    drv_addr(e[5], x), e[6], e[7]); break;
    case 18: wt_log("T %lu shared mem free %lu bytes x%lu from %s", e[0], e[4], e[2], drv_addr(e[5], x)); break;
    case 19: wt_log("T %lu send complete x%lu, status %08lx, t=%lu..%lu", e[0], e[2], e[4], e[6], e[7]); break;
    case 20: wt_log("T %lu received x%lu packets, t=%lu..%lu", e[0], e[2], e[6], e[7]); break;
    case 21: {
        DWORD k = e[4], et = k & 0xFFFF, proto = (k >> 16) & 0xFF;
        const char *what = et == 0x0806 ? "ARP" : et == 0x888E ? "EAPOL" : et == 0x0800 ?
            (proto == 17 ? "IP/UDP" : proto == 1 ? "IP/ICMP" : proto == 6 ? "IP/TCP" : "IP") : "other";
        wt_log("T %lu %s %s %s x%lu (type %04lx), t=%lu..%lu", e[0], (k >> 31) ? "SENT" : "RECV",
               (k >> 30) & 1 ? "broadcast" : "unicast ", what, e[2], et, e[6], e[7]);
        break;
    }
    default: wt_log("T %lu ev %lu %08lx %08lx %08lx", e[0], e[1], e[2], e[3], e[4]); break;
    }
}

int wifi_debug;                 /* /debug: driver trace, counters, verbose scans */
static DWORD last_scan_done;

static void trace_start(DWORD ms, DWORD backlog)
{
    DWORD hdr[2];
    if (!wifi_debug || !trace_addr || tr_peek(trace_addr, hdr, 8) != 0)
        return;
    trace_seen = hdr[1] > backlog ? hdr[1] - backlog : 0;
    trace_until = GetTickCount() + ms;
    wt_log_sync(1);
    wt_log("driver trace on for %lu s (seq %lu)", ms / 1000, hdr[1]);
}

/* called by the capture thread every ~20 ms */
static void trace_poll(void)
{
    static DWORD ents[1024];
    DWORD hdr[2], seq, s;
    if (!trace_addr || !trace_until)
        return;
    if (GetTickCount() > trace_until) {
        trace_until = 0;
        wt_log("driver trace off");
        wt_log_sync(0);
        return;
    }
    if (tr_peek(trace_addr, hdr, 8) != 0 || hdr[0] != 0x45435254) {
        wt_log("driver trace: cannot read the ring at %08lx", trace_addr);
        trace_addr = 0;
        return;
    }
    seq = hdr[1];
    if (seq == trace_seen)
        return;
    s = trace_seen + 1;
    if (seq - trace_seen > trace_slots) {
        wt_log("driver trace: %lu entries lost", seq - trace_seen - trace_slots);
        s = seq - trace_slots + 1;
    }
    while (s <= seq) {
        DWORD idx = s % trace_slots, n = seq - s + 1, i, w = trace_esz / 4;
        if (n > trace_slots - idx) n = trace_slots - idx;
        if (n > 4096 / trace_esz) n = 4096 / trace_esz;
        if (tr_peek(trace_addr + 8 + idx * trace_esz, ents, n * trace_esz) != 0)
            break;
        for (i = 0; i < n; i++, s++)
            if (ents[i * w] == s)
                trace_log_entry(ents + i * w);
            else
                wt_log("T %lu (overwritten while reading)", s);
    }
    trace_seen = seq;
}

/* timer statistics from the ATHW.SYS shim (private OID 0xFF980001) */
static void log_shim_stats(void)
{
    DWORD b[44], len = sizeof(b);
    if (tr_oid_get(req_h, 0xFF980001, b, &len) != 0 || len < 14 * 4 || b[0] != 0x53383957) {
        wt_log("driver shim stats: not available (old ATHW.SYS?)");
        return;
    }
    if (b[1] >= 2 && len >= 17 * 4 && !trace_addr) {
        trace_slots = b[15];
        drv_base = b[16];
        if (b[1] >= 3 && len >= 18 * 4 && b[17] >= 24 && b[17] <= 64)
            trace_esz = b[17];
        trace_addr = b[14];
        wt_log("driver trace ring at %08lx (%lu slots), ATHW.SYS loaded at %08lx", b[14], b[15], b[16]);
    }
    wt_log("driver shim: timers %lu (overflow %lu), inits %lu, re-inits %lu, sets %lu, fires %lu, "
           "cancel ok %lu late %lu, fires blocked %lu, frees checked %lu deferred %lu",
           b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12]);
    if (b[1] >= 3 && len >= 20 * 4)
        wt_log("driver shim: sleeps capped in DPC %lu, shared-memory allocations failed %lu", b[18], b[19]);
    if (b[1] >= 4 && len >= 27 * 4)
        wt_log("driver shim: buffers: shadows in use %lu (exhausted %lu, map full %lu), rx packets converted %lu "
               "(pended %lu), tx packets converted %lu, tx shadows freed by driver %lu",
               b[20], b[21], b[22], b[23], b[25], b[24], b[26]);
}

/* Every 30 s: how much of the CPU the Wi-Fi driver used (shim version 5
 * counts calls and TSC/1024 per handler). Always on: one line per 30 s. */
/* kilocycles -> ms, using the measured span (span_kc kilocycles took span_ms) */
static unsigned long kc_ms(DWORD kc, unsigned long span_kc, DWORD span_ms)
{
    return span_kc ? (unsigned long)((unsigned __int64)kc * span_ms / span_kc) : 0;
}

static unsigned __int64 rdtsc64(void)
{
    unsigned long lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned __int64)hi << 32) | lo;
}

static void log_driver_cpu(void)
{
    static DWORD prev[44], have;
    static unsigned __int64 prev_tsc;
    static DWORD prev_ms;
    DWORD b[44], len = sizeof(b), d[44], kc_total, ms, i;
    unsigned __int64 tsc = rdtsc64();
    unsigned long span_kc, pct10;
    if (tr_oid_get(req_h, 0xFF980001, b, &len) != 0 || len < 44 * 4 || b[0] != 0x53383957 || b[1] < 5)
        return;
    ms = GetTickCount();
    if (have) {
        for (i = 27; i < 44; i++)
            d[i] = b[i] - prev[i];
        span_kc = (unsigned long)((tsc - prev_tsc) >> 10);
        /* ISR + outermost handlers (spin and stall are inside them) */
        kc_total = d[29] + d[31] + d[33] + d[35] + d[37] + d[43];
        pct10 = span_kc ? (unsigned long)((unsigned __int64)kc_total * 1000 / span_kc) : 0;
        wt_log("driver CPU %lu.%lu%% over %lu s: interrupts %lu (ours %lu) %lu ms, DPCs %lu %lu ms, "
               "timers %lu %lu ms, OIDs %lu %lu ms, sends %lu %lu ms, hang checks %lu %lu ms; "
               "inside them: spins %lu %lu ms, stalls %lu %lu ms",
               pct10 / 10, pct10 % 10, (ms - prev_ms) / 1000,
               d[27], d[28], kc_ms(d[29], span_kc, ms - prev_ms),
               d[30], kc_ms(d[31], span_kc, ms - prev_ms),
               d[32], kc_ms(d[33], span_kc, ms - prev_ms),
               d[34], kc_ms(d[35], span_kc, ms - prev_ms),
               d[36], kc_ms(d[37], span_kc, ms - prev_ms),
               d[42], kc_ms(d[43], span_kc, ms - prev_ms),
               d[38], kc_ms(d[39], span_kc, ms - prev_ms),
               d[40], kc_ms(d[41], span_kc, ms - prev_ms));
    }
    for (i = 0; i < 44; i++)
        prev[i] = b[i];
    prev_tsc = tsc;
    prev_ms = ms;
    have = 1;
}

static void do_scan(void)
{
    static unsigned char buf[64 * 1024];
    static wifi_net found[MAX_NETS];
    DWORD len = sizeof(buf), count, i, off = 4;
    int n = 0;
    unsigned char dummy[4] = { 0, 0, 0, 0 };

    if (status.state != WS_CONNECTED && status.state != WS_CONNECTING)
        set_status(WS_SCANNING, "Searching for networks...");
    if (tr_oid_set(req_h, OID_802_11_BSSID_LIST_SCAN, dummy, 4) != 0)
        tr_oid_set(req_h, OID_802_11_BSSID_LIST_SCAN, dummy, 0);
    Sleep(3000);
    if (tr_oid_get(req_h, OID_802_11_BSSID_LIST, buf, &len) != 0 || len < 4) {
        wt_log("scan: BSSID list query failed");
        if (status.state == WS_SCANNING)
            set_status(WS_IDLE, "Scan failed");
        return;
    }
    count = get_le32(buf);
    wt_log("scan: %lu entries, %lu bytes", count, len);
    last_scan_done = GetTickCount();
    if (wifi_debug || !trace_addr)
        log_shim_stats();
    for (i = 0; i < count && off + 104 <= len; i++) {
        const unsigned char *e = buf + off;
        DWORD elen = get_le32(e + BSS_LENGTH), slen = get_le32(e + BSS_SSID_LEN);
        wifi_net w;
        int j, dup = -1;
        if (elen < 104 || off + elen > len)
            break;
        wt_memset(&w, 0, sizeof(w));
        if (slen > 32) slen = 32;
        wt_memcpy(w.ssid, e + BSS_SSID, slen);
        w.ssid[slen] = 0;
        wt_memcpy(w.bssid, e + BSS_MAC, 6);
        w.rssi = (int)get_le32(e + BSS_RSSI);
        {
            DWORD khz = get_le32(e + BSS_DSCONFIG);
            w.channel = khz >= 2412000 && khz <= 2484000 ? (int)((khz / 1000 - 2407) / 5) : 0;
            if (khz == 2484000) w.channel = 14;
        }
        if (elen >= BSS_IES && get_le32(e + BSS_IELENGTH) <= elen - BSS_IES)
            classify(&w, e + BSS_IES, get_le32(e + BSS_IELENGTH), get_le32(e + BSS_PRIVACY));
        else
            w.sec = get_le32(e + BSS_PRIVACY) ? SEC_WEP : SEC_OPEN;
        off += elen;
        if (!w.ssid[0] || get_le32(e + BSS_INFRA) != INFRA_BSS)
            continue;                       /* hidden or ad-hoc */
        if (wifi_debug)
            wt_log("  %-32s ch%2d %4d dBm %s", w.ssid, w.channel, w.rssi, wifi_sec_name(w.sec));
        for (j = 0; j < n; j++)
            if (!lstrcmpA(found[j].ssid, w.ssid))
                dup = j;
        if (dup >= 0) {
            if (w.rssi > found[dup].rssi)
                found[dup] = w;
        } else if (n < MAX_NETS) {
            found[n++] = w;
        }
    }
    /* strongest first */
    for (i = 0; i < (DWORD)n; i++) {
        DWORD k;
        for (k = i + 1; k < (DWORD)n; k++)
            if (found[k].rssi > found[i].rssi) {
                wifi_net t = found[i]; found[i] = found[k]; found[k] = t;
            }
        found[i].saved = wifi_has_profile(found[i].ssid);
    }
    EnterCriticalSection(&lock);
    wt_memcpy(nets, found, sizeof(wifi_net) * n);
    net_count = n;
    LeaveCriticalSection(&lock);
    PostMessageA(notify_wnd, WM_WIFI_SCAN, 0, 0);
    if (status.state == WS_SCANNING)
        set_status(WS_IDLE, n ? "Not connected" : "No networks found");
}

static const wifi_net *find_net(const char *ssid)
{
    int i;
    for (i = 0; i < net_count; i++)
        if (!lstrcmpA(nets[i].ssid, ssid))
            return &nets[i];
    return 0;
}

/* --------------------------------------------------------------- keys */

static void add_key(DWORD index, const unsigned char *bssid, const unsigned char *rsc,
                    const unsigned char *key, DWORD klen)
{
    unsigned char b[KEY_HDR_LEN + 32];
    wt_memset(b, 0, sizeof(b));
    put_le32(b, KEY_HDR_LEN + klen);
    put_le32(b + 4, index);
    put_le32(b + 8, klen);
    wt_memcpy(b + 12, bssid, 6);
    if (rsc)
        wt_memcpy(b + 24, rsc, 8);
    if (klen == 32) {
        /* TKIP: NDIS expects Rx/Tx MIC keys swapped relative to the EAPOL GTK */
        wt_memcpy(b + KEY_HDR_LEN, key, 16);
        wt_memcpy(b + KEY_HDR_LEN + 16, key + 24, 8);
        wt_memcpy(b + KEY_HDR_LEN + 24, key + 16, 8);
    } else {
        wt_memcpy(b + KEY_HDR_LEN, key, klen);
    }
    tr_oid_set(req_h, OID_802_11_ADD_KEY, b, KEY_HDR_LEN + klen);
}

/* ---------------------------------------------------------------- DHCP / IP */

typedef DWORD (WINAPI *GetInterfaceInfo_t)(void *, PULONG);
typedef DWORD (WINAPI *IpRenewAddress_t)(void *);

static HMODULE iphlp;

/* cable plugged in (eth.c): Wi-Fi stays off */
static volatile int wired_req = -1, wired;

/* finds our adapter by MAC; fills its IP (may be empty) and returns its index or -1 */
static long query_ip(char *ip)
{
    return iph_find(our_mac, 0, ip);
}

/* Which network the current DHCP lease came from. Win98's renew is a unicast
 * request to the server that granted the lease, so after moving to another
 * network it can only time out ("DHCP server unavailable"): release first,
 * then the renew broadcasts a fresh DISCOVER. */
#define REG_APP "Software\\NetTray"

static void lease_ssid(char *out, int set)
{
    HKEY k;
    DWORD t, sz = 33;
    if (set) {
        if (RegCreateKeyA(HKEY_CURRENT_USER, REG_APP, &k) == ERROR_SUCCESS) {
            RegSetValueExA(k, "LeaseSSID", 0, REG_SZ, (const BYTE *)out, (DWORD)lstrlenA(out) + 1);
            RegCloseKey(k);
        }
        return;
    }
    out[0] = 0;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_APP, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, "LeaseSSID", 0, &t, (BYTE *)out, &sz) != ERROR_SUCCESS || t != REG_SZ)
            out[0] = 0;
        out[32] = 0;
        RegCloseKey(k);
    }
}

static void dhcp_renew(void)
{
    static unsigned char buf[4096];
    ULONG sz = sizeof(buf);
    GetInterfaceInfo_t gii;
    IpRenewAddress_t renew, release;
    char prev[33];
    int moved;
    lease_ssid(prev, 0);
    moved = lstrcmpA(prev, conn.ssid) != 0;
    wt_log("DHCP: %s (lease is from \"%s\")", moved ? "new network - releasing the old lease first"
                                                      : "renewing address", prev);
    if (!iphlp) iphlp = LoadLibraryA("iphlpapi.dll");
    gii = iphlp ? (GetInterfaceInfo_t)GetProcAddress(iphlp, "GetInterfaceInfo") : 0;
    renew = iphlp ? (IpRenewAddress_t)GetProcAddress(iphlp, "IpRenewAddress") : 0;
    release = iphlp ? (IpRenewAddress_t)GetProcAddress(iphlp, "IpReleaseAddress") : 0;
    if (gii && renew && gii(buf, &sz) == 0) {
        /* IP_INTERFACE_INFO: LONG NumAdapters; IP_ADAPTER_INDEX_MAP Adapter[] (4 + 256 bytes each) */
        char ip[16];
        long ours = query_ip(ip);
        LONG n = *(LONG *)buf, i;
        for (i = 0; i < n; i++) {
            unsigned char *map = buf + 4 + i * 260;
            if (ours < 0 || (long)*(ULONG *)map == ours) {
                DWORD rc;
                if (moved && release)
                    wt_log("DHCP: IpReleaseAddress(index %lu) -> %lu", *(ULONG *)map, release(map));
                rc = renew(map);
                wt_log("DHCP: IpRenewAddress(index %lu) -> %lu", *(ULONG *)map, rc);
                if (rc != 0 && !moved && release) {
                    wt_log("DHCP: renew failed - releasing and asking again");
                    wt_log("DHCP: IpReleaseAddress -> %lu", release(map));
                    rc = renew(map);
                    wt_log("DHCP: IpRenewAddress -> %lu", rc);
                }
                if (rc == 0)
                    lease_ssid(conn.ssid, 1);
            }
        }
        return;
    }
    wt_log("DHCP: iphlpapi unavailable, using winipcfg");
    if (moved)
        WinExec("winipcfg.exe /release_all /batch", SW_HIDE);
    WinExec("winipcfg.exe /renew_all /batch", SW_HIDE);
}

/* ---------------------------------------------------------------- connect */

/* RSN IE for message 2. It must match the one the driver put in the
 * association request byte for byte; the common forms are tried in turn
 * when the AP keeps resending message 1 (= it rejected our message 2). */
static void build_rsn_ie(const wifi_net *n, int variant, unsigned char *ie, u32 *len)
{
    static const unsigned char tmpl[22] = {
        0x30, 0x14, 0x01, 0x00,
        0x00, 0x0f, 0xac, 0x04,         /* group cipher (patched below) */
        0x01, 0x00, 0x00, 0x0f, 0xac, 0x04,   /* pairwise: CCMP */
        0x01, 0x00, 0x00, 0x0f, 0xac, 0x02,   /* AKM: PSK */
        0x00, 0x00
    };
    wt_memcpy(ie, tmpl, 22);
    if (n && n->group_cipher[0] == 0x00 && n->group_cipher[1] == 0x0f && n->group_cipher[2] == 0xac)
        wt_memcpy(ie + 4, n->group_cipher, 4);
    *len = 22;
    switch (variant % 3) {
    case 1:                         /* capabilities: 4 PTKSA/GTKSA replay counters */
        ie[20] = 0x0c;
        break;
    case 2:                         /* explicit empty PMKID list */
        ie[1] = 0x16;
        ie[22] = 0; ie[23] = 0;
        *len = 24;
        break;
    }
}

/* Disconnect the way XP's Wireless Zero Configuration does: "park" the card
 * on a random SSID that no access point uses. OID_802_11_DISASSOCIATE would
 * also turn the radio off (NDIS 802.11 spec), after which this driver stops
 * scanning until Windows is restarted. */
static void do_disconnect(int quiet)
{
    unsigned char park[36];
    int i;
    conn.active = 0;
    put_le32(park, 32);
    wt_random(park + 4, 32);
    for (i = 4; i < 36; i++)
        park[i] = (unsigned char)(1 + park[i] % 31);    /* control characters: never a real SSID */
    set_u32(OID_802_11_AUTHENTICATION_MODE, AUTH_OPEN);
    set_u32(OID_802_11_ENCRYPTION_STATUS, ENC_DISABLED);
    tr_oid_set(req_h, OID_802_11_SSID, park, sizeof(park));
    wt_log("disconnected (card parked on a random SSID, radio stays on)");
    if (!quiet)
        set_status(WS_IDLE, "Disconnected");
}

static void do_connect(const char *ssid, int sec, const char *secret, int has_secret, int remember)
{
    char prof[160];
    unsigned char ssidbuf[36], wep[16];
    const wifi_net *n;
    int weplen = 0;
    trace_start(120000, 30);
    u32 ielen;
    unsigned char ie[64];

    if (!find_net(ssid))
        do_scan();
    n = find_net(ssid);
    if (n)
        sec = n->sec;
    if (sec == SEC_WPA2_ENT || sec == SEC_WPA1) {
        set_status(WS_FAILED, sec == SEC_WPA1 ? "WPA (TKIP) networks are not supported - use WPA2"
                                              : "WPA2-Enterprise is not supported");
        return;
    }
    wt_memset(&conn, 0, sizeof(conn));
    lstrcpynA(conn.ssid, ssid, sizeof(conn.ssid));
    conn.sec = sec;

    if (!has_secret && sec != SEC_OPEN) {
        if (!profile_load(ssid, prof, sizeof(prof))) {
            set_status(WS_FAILED, "No saved password for this network");
            return;
        }
        if (sec == SEC_WPA2 && (prof[0] != 'W' || parse_hex(prof + 5, conn.pmk, 32) != 32)) {
            set_status(WS_FAILED, "Saved profile is not WPA2");
            return;
        }
        if (sec == SEC_WEP && (weplen = parse_hex(prof + 4, wep, 16)) <= 0) {
            set_status(WS_FAILED, "Saved profile is not WEP");
            return;
        }
    } else if (sec == SEC_WPA2) {
        int pl = lstrlenA(secret);
        if (pl < 8 || pl > 63) {
            set_status(WS_FAILED, "WPA2 password must be 8 to 63 characters");
            return;
        }
        set_status(WS_CONNECTING, "Computing key...");
        wpa_psk_to_pmk(secret, (const u8 *)ssid, (u32)lstrlenA(ssid), conn.pmk);
        if (remember) {
            lstrcpyA(prof, "WPA2:");
            to_hex(conn.pmk, 32, prof + 5);
            profile_save(ssid, prof);
        }
    } else if (sec == SEC_WEP) {
        int sl = lstrlenA(secret);
        if (sl == 10 || sl == 26)
            weplen = parse_hex(secret, wep, 16);
        else if (sl == 5 || sl == 13) {
            wt_memcpy(wep, secret, sl);
            weplen = sl;
        }
        if (weplen != 5 && weplen != 13) {
            set_status(WS_FAILED, "WEP key must be 5/13 characters or 10/26 hex digits");
            return;
        }
        if (remember) {
            lstrcpyA(prof, "WEP:");
            to_hex(wep, weplen, prof + 4);
            profile_save(ssid, prof);
        }
    } else if (remember) {
        profile_save(ssid, "OPEN");
    }

    wsprintfA(prof, "Connecting to %s...", ssid);
    set_status(WS_CONNECTING, prof);
    EnterCriticalSection(&lock);
    lstrcpynA(status.ssid, ssid, sizeof(status.ssid));
    status.ip[0] = 0;
    LeaveCriticalSection(&lock);

    conn.active = 0;                            /* setting the new SSID switches networks */
    set_u32(OID_802_11_INFRASTRUCTURE_MODE, INFRA_BSS);
    if (sec == SEC_WPA2) {
        unsigned char pmkid[8];
        set_u32(OID_802_11_AUTHENTICATION_MODE, AUTH_WPA2PSK);
        set_u32(OID_802_11_ENCRYPTION_STATUS, ENC_AES);
        put_le32(pmkid, 8);
        put_le32(pmkid + 4, 0);                 /* empty PMKID cache */
        tr_oid_set(req_h, OID_802_11_PMKID, pmkid, 8);
        build_rsn_ie(n, 0, ie, &ielen);
        wpa_init(&sm, conn.pmk, our_mac, ie, ielen, wt_random);
    } else if (sec == SEC_WEP) {
        unsigned char w[12 + 16];
        set_u32(OID_802_11_AUTHENTICATION_MODE, AUTH_OPEN);
        set_u32(OID_802_11_ENCRYPTION_STATUS, ENC_WEP);
        put_le32(w, 12 + weplen);
        put_le32(w + 4, KEYIDX_TRANSMIT);
        put_le32(w + 8, weplen);
        wt_memcpy(w + 12, wep, weplen);
        tr_oid_set(req_h, OID_802_11_ADD_WEP, w, 12 + weplen);
    } else {
        set_u32(OID_802_11_AUTHENTICATION_MODE, AUTH_OPEN);
        set_u32(OID_802_11_ENCRYPTION_STATUS, ENC_DISABLED);
    }
    wt_memset(ssidbuf, 0, sizeof(ssidbuf));
    put_le32(ssidbuf, (DWORD)lstrlenA(ssid));
    wt_memcpy(ssidbuf + 4, ssid, lstrlenA(ssid));
    /* drain stale EAPOL frames */
    EnterCriticalSection(&rxq_lock);
    rxq_head = rxq_tail = 0;
    LeaveCriticalSection(&rxq_lock);
    conn.active = 1;
    conn.started = GetTickCount();
    tr_oid_set(req_h, OID_802_11_SSID, ssidbuf, 36);
}

static void on_connected(void)
{
    char m[160];
    conn.connected_at = GetTickCount();
    conn.last_media_ok = conn.connected_at;
    conn.dhcp_done = 0;
    wsprintfA(m, "Connected to %s", conn.ssid);
    set_status(WS_CONNECTED, m);
}

/* Message 2 must carry the RSN IE of our association request byte for byte,
 * or the AP silently drops it. Ask the driver what it actually sent. */
static void use_driver_rsn_ie(void)
{
    static unsigned char ai[1024];
    DWORD len = sizeof(ai), off, ielen, p;
    char hex[3 * 40 + 1];
    if (tr_oid_get(req_h, OID_802_11_ASSOCIATION_INFORMATION, ai, &len) != 0 || len < 40) {
        wt_log("RSN IE: driver did not report the association request");
        conn.assoc_ie = -1;
        return;
    }
    ielen = ai[AI_REQ_IE_LEN] | (ai[AI_REQ_IE_LEN + 1] << 8) | (ai[AI_REQ_IE_LEN + 2] << 16) | (ai[AI_REQ_IE_LEN + 3] << 24);
    off = ai[AI_REQ_IE_OFF] | (ai[AI_REQ_IE_OFF + 1] << 8) | (ai[AI_REQ_IE_OFF + 2] << 16) | (ai[AI_REQ_IE_OFF + 3] << 24);
    if (off > len || ielen > len - off) {
        wt_log("RSN IE: bad association info (len %lu, IEs %lu at %lu)", len, ielen, off);
        conn.assoc_ie = -1;
        return;
    }
    for (p = off; p + 2 <= off + ielen; p += 2 + ai[p + 1]) {
        if (ai[p] == 0x30 && p + 2 + ai[p + 1] <= off + ielen && 2u + ai[p + 1] <= sizeof(sm.rsn_ie)) {
            DWORD k, n = 2 + ai[p + 1];
            for (k = 0; k < n && k < 40; k++)
                wsprintfA(hex + 3 * k, "%02x ", ai[p + k]);
            wt_log("RSN IE from the driver's association request: %s", hex);
            if (sm.rsn_ie_len != n || wt_memcmp(sm.rsn_ie, ai + p, n))
                wt_log("RSN IE: differs from NetTray's guess - using the driver's");
            wt_memcpy(sm.rsn_ie, ai + p, n);
            sm.rsn_ie_len = n;
            conn.assoc_ie = 1;
            return;
        }
    }
    wt_log("RSN IE: none in the association request (%lu IE bytes)", ielen);
    conn.assoc_ie = -1;
}

static void install_pending_keys(void)
{
    static const unsigned char bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    DWORD es = 0, esl = 4;
    if (!conn.keys_pending || (long)(GetTickCount() - conn.keys_due) < 0)
        return;
    conn.keys_pending = 0;
    wt_log("EAPOL: AP quiet after message 4 (sent %d time(s)) - installing keys", conn.msg4_sent);
    add_key(KEYIDX_TRANSMIT | KEYIDX_PAIRWISE, conn.pend_aa, 0, conn.pend_tk, 16);
    wt_memcpy(conn.key_anonce, conn.last_anonce, 32);
    conn.keys_installed = 1;
    if (conn.pend_has_gtk) {
        add_key(conn.pend_gtk_keyid | KEYIDX_RSC, bcast, conn.pend_gtk_rsc, conn.pend_gtk, conn.pend_gtk_len);
        wt_memcpy(conn.gtk_installed, conn.pend_gtk, conn.pend_gtk_len);
        conn.gtk_installed_len = conn.pend_gtk_len;
    }
    wt_memset(conn.pend_tk, 0, sizeof(conn.pend_tk));
    if (tr_oid_get(req_h, OID_802_11_ENCRYPTION_STATUS, &es, &esl) == 0)
        wt_log("driver encryption status: %lu (6 = AES key present, 7 = AES key absent)", es);
    wt_log("WPA2 handshake complete");
    on_connected();
}

static void handle_eapol(const unsigned char *src, const unsigned char *data, DWORD len)
{
    wpa_result r;
    if (!conn.active || conn.sec != SEC_WPA2)
        return;
    if (len >= EK_DATA) {
        unsigned info = (data[EK_INFO] << 8) | data[EK_INFO + 1];
        int is_msg1 = (info & KI_PAIRWISE) && (info & KI_ACK) && !(info & KI_MIC);
        wt_log("EAPOL in: %lu bytes, desc %u, key info %04x (%s), replay ..%02x%02x, nonce %02x%02x..",
               len, data[EK_DESC], info,
               is_msg1 ? "msg 1/4" : (info & KI_PAIRWISE) ? "msg 3/4" : "group 1/2",
               data[EK_REPLAY + 6], data[EK_REPLAY + 7], data[EK_NONCE], data[EK_NONCE + 1]);
        if (is_msg1) {
            if (!conn.assoc_ie)
                use_driver_rsn_ie();
            if (conn.assoc_ie < 0 && conn.sent_msg2 && (conn.msg1_count % 2) == 0) {
                /* no IE from the driver and the AP keeps restarting: try the other common forms */
                const wifi_net *n = find_net(conn.ssid);
                u32 ielen;
                conn.ie_variant++;
                build_rsn_ie(n, conn.ie_variant, sm.rsn_ie, &ielen);
                sm.rsn_ie_len = ielen;
                wt_log("EAPOL: AP restarted the handshake - trying RSN IE variant %d", conn.ie_variant % 3);
            }
            wt_memcpy(conn.last_anonce, data + EK_NONCE, 32);
        }
    }
    wpa_rx_eapol(&sm, src, data, len, &r);
    if (r.error)
        wt_log("EAPOL: %s", r.error);
    if (r.send) {
        unsigned char f[14 + 256];
        wt_memcpy(f, src, 6);
        wt_memcpy(f + 6, our_mac, 6);
        f[12] = 0x88; f[13] = 0x8e;
        wt_memcpy(f + 14, r.frame, r.frame_len);
        if (tr_send(req_h, f, 14 + r.frame_len) != 0)
            wt_log("EAPOL: send failed");
        else
            wt_log("EAPOL: sent %lu-byte reply", r.frame_len);
        if (!r.install_ptk && !r.install_gtk) {
            conn.msg1_count++;
            conn.sent_msg2 = 1;
        }
    }
    if (r.install_ptk) {
        if (conn.keys_installed && !wt_memcmp(conn.key_anonce, conn.last_anonce, 32)) {
            /* repeated message 3 after our keys are in: reinstalling would reset
             * the packet counters and the AP would drop our frames as replays */
            wt_log("EAPOL: message 3 repeated after keys were installed");
        } else {
            /* Message 4 must reach the AP unencrypted - the AP installs its key
             * only after receiving it. If the AP repeats message 3 (it did not get
             * message 4), we must answer again unencrypted, so the keys are held
             * back until the AP has been quiet for a while (install_pending_keys). */
            if (conn.keys_pending)
                wt_log("EAPOL: message 3 repeated - answered again unencrypted (%d)", ++conn.msg4_sent);
            else
                conn.msg4_sent = 1;
            conn.keys_pending = 1;
            conn.keys_due = GetTickCount() + 400;
            wt_memcpy(conn.pend_aa, src, 6);
            wt_memcpy(conn.pend_tk, r.tk, 16);
            conn.pend_has_gtk = r.install_gtk && r.gtk_len <= sizeof(conn.pend_gtk);
            if (conn.pend_has_gtk) {
                wt_memcpy(conn.pend_gtk, r.gtk, r.gtk_len);
                wt_memcpy(conn.pend_gtk_rsc, r.gtk_rsc, 8);
                conn.pend_gtk_len = r.gtk_len;
                conn.pend_gtk_keyid = r.gtk_keyid;
            }
            return;                             /* "handshake complete" once the keys are in */
        }
    } else if (r.install_gtk) {                 /* group rekey (group message 1) */
        static const unsigned char bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
        if (conn.gtk_installed_len == r.gtk_len && !wt_memcmp(conn.gtk_installed, r.gtk, r.gtk_len)) {
            wt_log("EAPOL: group key unchanged, not reinstalling");
        } else {
            add_key((DWORD)r.gtk_keyid | KEYIDX_RSC, bcast, r.gtk_rsc, r.gtk, r.gtk_len);
            if (r.gtk_len <= sizeof(conn.gtk_installed)) {
                wt_memcpy(conn.gtk_installed, r.gtk, r.gtk_len);
                conn.gtk_installed_len = r.gtk_len;
            }
        }
    }
    if (r.handshake_done && conn.keys_installed) {
        wt_log("WPA2 handshake complete");
        on_connected();
    }
}

/* periodic checks (every ~1 s) */
/* NDIS_802_11_STATISTICS: ULONG Length, then LARGE_INTEGER counters from
 * offset 8 (the second half exists only on XP SP2-era drivers) */
static void log_wifi_stats(void)
{
    static const char *names[] = {
        "tx fragments", "tx multicast", "tx FAILED", "tx retries", "tx multi-retries",
        "RTS ok", "RTS failed", "tx NOT ACKED", "rx duplicates", "rx fragments",
        "rx multicast", "rx FCS errors", "TKIP local MIC fail", "TKIP ICV err",
        "TKIP countermeasures", "TKIP replays", "CCMP format err", "CCMP replays",
        "CCMP DECRYPT ERR", "4-way failures", "WEP undecryptable", "WEP ICV err",
        "decrypt ok", "decrypt FAILED"
    };
    static DWORD prev[24];
    static int have_prev;
    static unsigned char b[8 + 24 * 8];
    DWORD len = sizeof(b), n, i;
    char line[600];
    int pos = 0;
    if (tr_oid_get(req_h, OID_802_11_STATISTICS, b, &len) != 0 || len < 16)
        return;
    n = (len - 8) / 8;
    if (n > 24)
        n = 24;
    pos = wsprintfA(line, "802.11 counters (change):");
    for (i = 0; i < n; i++) {
        DWORD v = get_le32(b + 8 + 8 * i);
        if (have_prev && v != prev[i] && pos < 520)
            pos += wsprintfA(line + pos, " %s +%lu,", names[i], v - prev[i]);
        else if (!have_prev && v && pos < 520)
            pos += wsprintfA(line + pos, " %s %lu,", names[i], v);
        prev[i] = v;
    }
    have_prev = 1;
    wt_log("%s", line);
}

static void tick(void)
{
    unsigned char b[8];
    DWORD len = 4, now = GetTickCount();
    int media = MEDIA_DISCONNECTED;
    /* During the WPA2 handshake the driver may hold status queries until the
     * link is up; the handshake itself tells us when we are connected, so do
     * not ask (and do not keep the worker away from the EAPOL frames). */
    static DWORD last_stats, last_ip;
    static int shown_rssi = 1;
    static char shown_ip[16];
    if (!(conn.active && status.state == WS_CONNECTING && conn.sec == SEC_WPA2) &&
        tr_oid_get(req_h, OID_GEN_MEDIA_CONNECT_STATUS, b, &len) == 0)
        media = (int)get_le32(b);
    if (wifi_debug && status.state == WS_CONNECTED && now - last_stats >= 4000) {
        last_stats = now;
        log_wifi_stats();
    }

    if (conn.active && status.state == WS_CONNECTING) {
        if ((conn.sec != SEC_WPA2) && media == MEDIA_CONNECTED) {
            on_connected();
        } else if (conn.sec == SEC_WPA2 && conn.msg1_count >= 7) {
            conn.active = 0;
            set_status(WS_FAILED, "Wrong password? The network did not accept the key");
            do_disconnect(1);
        } else if (now - conn.started > 25000) {
            conn.active = 0;
            set_status(WS_FAILED, media == MEDIA_CONNECTED ? "No WPA2 response from the network"
                                                           : "Could not connect (out of range?)");
            do_disconnect(1);
        }
    } else if (conn.active && status.state == WS_CONNECTED) {
        if (media == MEDIA_CONNECTED)
            conn.last_media_ok = now;
        else if (now - conn.last_media_ok > 8000) {
            char ssid[33];
            wt_log("link lost, reconnecting");
            lstrcpynA(ssid, conn.ssid, sizeof(ssid));
            do_connect(ssid, conn.sec, 0, 0, 0);
            return;
        }
        if (!conn.dhcp_done && now - conn.connected_at > 1500) {
            conn.dhcp_done = 1;
            dhcp_renew();
        }
        len = 4;
        if (tr_oid_get(req_h, OID_802_11_RSSI, b, &len) == 0) {
            EnterCriticalSection(&lock);
            status.rssi = (int)get_le32(b);
            LeaveCriticalSection(&lock);
        }
        /* GetAdaptersInfo is slow on Windows 98: once a second until the
         * address is known, then every 10 s */
        if (!status.ip[0] || now - last_ip >= 10000) {
            char ip[16];
            last_ip = now;
            query_ip(ip);
            EnterCriticalSection(&lock);
            lstrcpynA(status.ip, ip, sizeof(status.ip));
            LeaveCriticalSection(&lock);
        }
        /* tell the window only when something it shows has changed */
        if (status.rssi != shown_rssi || lstrcmpA(status.ip, shown_ip)) {
            shown_rssi = status.rssi;
            lstrcpynA(shown_ip, status.ip, sizeof(shown_ip));
            PostMessageA(notify_wnd, WM_WIFI_STATUS, 0, 0);
        }
    }
}

/* ------------------------------------------------------------- threads */

static void on_frame(const unsigned char *f, DWORD len, void *ctx)
{
    (void)ctx;
    if (len < 14 + 4 || f[12] != 0x88 || f[13] != 0x8e)
        return;
    if (wt_memcmp(f, our_mac, 6) != 0)
        return;
    EnterCriticalSection(&rxq_lock);
    if ((rxq_head + 1) % RXQ != rxq_tail) {
        DWORD n = len - 14 > sizeof(rxq[0].data) ? sizeof(rxq[0].data) : len - 14;
        wt_memcpy(rxq[rxq_head].src, f + 6, 6);
        wt_memcpy(rxq[rxq_head].data, f + 14, n);
        rxq[rxq_head].len = n;
        rxq_head = (rxq_head + 1) % RXQ;
    }
    LeaveCriticalSection(&rxq_lock);
    SetEvent(eapol_event);
}

static DWORD WINAPI capture_thread(LPVOID p)
{
    (void)p;
    for (;;) {
        int r;
        trace_poll();
        r = tr_receive(cap_h, on_frame, 0);
        if (r < 0)
            Sleep(200);
        else if (r > 0)
            /* Only WPA handshake frames come this way. Look every 20 ms while
             * one is under way (or the debug trace runs); otherwise every
             * 250 ms, which is plenty for the occasional group-key update:
             * the VxD holds 16 frames. Polling 50 times a second all the
             * time cost CPU for nothing. */
            Sleep(status.state == WS_CONNECTING || conn.keys_pending || trace_until ? 20 : 250);
    }
    return 0;
}

int wifi_no_autoconnect;

static void autoconnect(void)
{
    int i;
    if (wired)
        return;
    for (i = 0; i < net_count; i++)
        if (nets[i].saved) {
            wt_log("auto-connect to saved network %s", nets[i].ssid);
            do_connect(nets[i].ssid, nets[i].sec, 0, 0, 0);
            return;
        }
}

static volatile int transport_ready;

/* ---- which adapter to use: HKCU\Software\NetTray, value "Adapter" = a
 * Class\Net key ("0003"); missing or empty = detect automatically */
static char chosen_adapter[16];
static int adapter_fallback;        /* the chosen one did not work, another is used */

void wifi_get_chosen_adapter(char *key, int len)
{
    HKEY k;
    DWORD t, sz = (DWORD)len;
    key[0] = 0;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_APP, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, "Adapter", 0, &t, (BYTE *)key, &sz) != ERROR_SUCCESS || t != REG_SZ)
            key[0] = 0;
        key[len - 1] = 0;
        RegCloseKey(k);
    }
}

void wifi_set_chosen_adapter(const char *key)
{
    HKEY k;
    if (RegCreateKeyA(HKEY_CURRENT_USER, REG_APP, &k) != ERROR_SUCCESS)
        return;
    if (key && key[0])
        RegSetValueExA(k, "Adapter", 0, REG_SZ, (const BYTE *)key, (DWORD)lstrlenA(key) + 1);
    else
        RegDeleteValueA(k, "Adapter");
    RegCloseKey(k);
    wt_log("adapter setting: %s", key && key[0] ? key : "automatic");
}

void wifi_get_adapter(char *key, int len, int *fallback)
{
    EnterCriticalSection(&lock);
    lstrcpynA(key, adapter_name, len);
    if (fallback)
        *fallback = adapter_fallback;
    LeaveCriticalSection(&lock);
}

/* reports a hang while the kernel helper loads */
static DWORD WINAPI load_watchdog(LPVOID p)
{
    (void)p;
    Sleep(15000);
    if (!transport_ready && status.state == WS_STARTING) {
        wt_log("watchdog: transport still loading after 15 s");
        set_status(WS_NO_HELPER, "Loading the Wi-Fi helper is taking too long");
    }
    return 0;
}

/* The cable came or went (eth.c). Plugged in: disconnect and give the Wi-Fi
 * address back, so Windows has only the wired default gateway. Unplugged:
 * Wi-Fi as usual (scan, connect to a saved network). */
static void apply_wired(void)
{
    int want = wired_req;
    if (want < 0 || want == wired)
        return;
    wired = want;
    if (wired) {
        char ip[16], none[1];
        long idx;
        wt_log("cable plugged in: Wi-Fi off");
        if (conn.active || status.state == WS_CONNECTED || status.state == WS_CONNECTING)
            do_disconnect(1);
        conn.active = 0;
        idx = query_ip(ip);
        if (idx >= 0 && ip[0])
            iph_dhcp(idx, 1, 0);
        none[0] = 0;
        lease_ssid(none, 1);    /* the next Wi-Fi connection takes a fresh lease */
        EnterCriticalSection(&lock);
        status.ip[0] = 0;
        status.ssid[0] = 0;
        LeaveCriticalSection(&lock);
        set_status(WS_IDLE, "Wi-Fi is off while the cable is plugged in");
    } else {
        wt_log("cable unplugged: Wi-Fi on");
        set_status(WS_IDLE, "Not connected");
        if (!wifi_no_autoconnect) {
            do_scan();
            if (status.state != WS_CONNECTING && status.state != WS_CONNECTED)
                autoconnect();
        }
    }
}

static DWORD WINAPI worker_thread(LPVOID p)
{
    HANDLE ev[2];
    DWORD last_tick = 0, last_cpu = GetTickCount();
    (void)p;
    start_thread(load_watchdog, "watchdog");
    wt_log("worker: loading transport");
    if (tr_load() != 0) {
        transport_ready = -1;
        set_status(WS_NO_HELPER, transport_missing_text);
        return 0;
    }
    transport_ready = 1;
    wifi_get_chosen_adapter(chosen_adapter, sizeof(chosen_adapter));
    {
        char found[sizeof(adapter_name)];
        if (tr_find_wireless(chosen_adapter, found, sizeof(found), our_mac) != 0) {
            set_status(WS_NO_ADAPTER, chosen_adapter[0]
                       ? "The chosen Wi-Fi adapter is not working, and no other was found"
                       : "No Wi-Fi adapter found (is the card enabled and its driver installed?)");
            return 0;
        }
        EnterCriticalSection(&lock);
        lstrcpynA(adapter_name, found, sizeof(adapter_name));
        adapter_fallback = chosen_adapter[0] && lstrcmpA(found, chosen_adapter) != 0;
        LeaveCriticalSection(&lock);
        if (adapter_fallback)
            wt_log("the chosen adapter %s is not available; using %s", chosen_adapter, found);
    }
    req_h = tr_open(adapter_name);
    cap_h = tr_open(adapter_name);
    if (!req_h || !cap_h || tr_capture_eapol(cap_h) != 0) {
        set_status(WS_NO_ADAPTER, "Could not open the wireless adapter");
        return 0;
    }
    start_thread(capture_thread, "receive");
    {   /* the cable watcher (eth.c) takes its first reading once the helper
           is loaded: give it a moment, so Wi-Fi does not search and connect
           only to be turned off again */
        int i;
        for (i = 0; i < 20 && wired_req < 0; i++)
            Sleep(100);
    }
    apply_wired();
    if (!wired) {
        do_scan();
        if (status.state != WS_CONNECTING && status.state != WS_CONNECTED)
            if (!wifi_no_autoconnect)
                autoconnect();
    }

    ev[0] = cmd_event;
    ev[1] = eapol_event;
    for (;;) {
        DWORD r = WaitForMultipleObjects(2, ev, FALSE, conn.keys_pending ? 50 : 500);
        if (r == WAIT_OBJECT_0) {
            int type;
            char ssid[33], secret[80];
            int sec, has_secret, remember;
            EnterCriticalSection(&lock);
            type = cmd.type;
            lstrcpynA(ssid, cmd.ssid, sizeof(ssid));
            lstrcpynA(secret, cmd.secret, sizeof(secret));
            sec = cmd.sec; has_secret = cmd.has_secret; remember = cmd.remember;
            cmd.type = CMD_NONE;
            wt_memset(cmd.secret, 0, sizeof(cmd.secret));
            LeaveCriticalSection(&lock);
            if (wired && (type == CMD_SCAN || type == CMD_CONNECT)) {
                /* no searching and no connecting while the cable is in */
                if (type == CMD_CONNECT)
                    wt_log("connect to %s ignored: the cable is plugged in", ssid);
                set_status(WS_IDLE, "Wi-Fi is off while the cable is plugged in");
            }
            else if (type == CMD_SCAN) {
                /* the driver holds scan requests while it associates, and NDIS
                 * serialises requests - a scan now would block the handshake */
                if (status.state == WS_CONNECTING)
                    wt_log("scan skipped: connecting");
                else if (status.state == WS_CONNECTED && !sec && last_scan_done &&
                         GetTickCount() - last_scan_done < 60000)
                    ;   /* connected: a scan takes the radio off-channel - reuse the recent list */
                else
                    do_scan();
            }
            else if (type == CMD_CONNECT)
                do_connect(ssid, sec, secret, has_secret, remember);
            else if (type == CMD_DISCONNECT)
                do_disconnect(0);
            wt_memset(secret, 0, sizeof(secret));
        }
        for (;;) {
            unsigned char src[6], data[1600];
            DWORD len;
            EnterCriticalSection(&rxq_lock);
            if (rxq_tail == rxq_head) {
                LeaveCriticalSection(&rxq_lock);
                break;
            }
            wt_memcpy(src, rxq[rxq_tail].src, 6);
            len = rxq[rxq_tail].len;
            wt_memcpy(data, rxq[rxq_tail].data, len);
            rxq_tail = (rxq_tail + 1) % RXQ;
            LeaveCriticalSection(&rxq_lock);
            handle_eapol(src, data, len);
        }
        install_pending_keys();
        apply_wired();
        if (GetTickCount() - last_tick >= 1000) {
            last_tick = GetTickCount();
            tick();
        }
        if (wt_log_on() && GetTickCount() - last_cpu >= 30000) {
            last_cpu = GetTickCount();
            log_driver_cpu();
        }
    }
    return 0;
}

/* ------------------------------------------------------------- public API */

void wifi_start(HWND notify)
{
    notify_wnd = notify;
    InitializeCriticalSection(&lock);
    InitializeCriticalSection(&rxq_lock);
    iph_init();
    cmd_event = CreateEventA(0, FALSE, FALSE, 0);
    eapol_event = CreateEventA(0, FALSE, FALSE, 0);
    status.state = WS_STARTING;
    lstrcpyA(status.msg, "Starting...");
    if (!start_thread(worker_thread, "worker"))
        lstrcpyA(status.msg, "Could not start the Wi-Fi worker thread");
}

static void post_cmd(int type, const char *ssid, int sec, const char *secret, int remember)
{
    EnterCriticalSection(&lock);
    cmd.type = type;
    lstrcpynA(cmd.ssid, ssid ? ssid : "", sizeof(cmd.ssid));
    cmd.sec = sec;
    cmd.has_secret = secret != 0;
    lstrcpynA(cmd.secret, secret ? secret : "", sizeof(cmd.secret));
    cmd.remember = remember;
    LeaveCriticalSection(&lock);
    SetEvent(cmd_event);
}

void wifi_set_wired(int on)
{
    wired_req = on ? 1 : 0;
    if (cmd_event)
        SetEvent(cmd_event);
}

int wifi_transport_state(void)
{
    return transport_ready;
}

void wifi_scan(void) { post_cmd(CMD_SCAN, 0, 0, 0, 0); }
void wifi_scan_now(void) { post_cmd(CMD_SCAN, 0, 1, 0, 0); }
void wifi_connect(const char *ssid, int sec, const char *secret, int remember)
{
    post_cmd(CMD_CONNECT, ssid, sec, secret, remember);
}
void wifi_disconnect(void) { post_cmd(CMD_DISCONNECT, 0, 0, 0, 0); }

int wifi_get_networks(wifi_net *out, int max)
{
    int n;
    EnterCriticalSection(&lock);
    n = net_count < max ? net_count : max;
    wt_memcpy(out, nets, sizeof(wifi_net) * n);
    LeaveCriticalSection(&lock);
    return n;
}

void wifi_get_status(wifi_status *st)
{
    EnterCriticalSection(&lock);
    *st = status;
    LeaveCriticalSection(&lock);
}
