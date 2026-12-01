/* wifi_full.c - the interface of drv/wifi.h, made from FreeBSD's 802.11
 * stack (freebsd/net80211) and its driver for the card: what the Windows 98
 * miniport and the tests call. Which card and which driver is chip.h's
 * business: nothing here depends on it.
 *
 * net80211 is driven the way wpa_supplicant's FreeBSD driver
 * (src/drivers/driver_bsd.c) drives it: roaming is "manual", every setting
 * is an ioctl with a struct ieee80211req (IEEE80211_IOC_*), a join is
 * IEEE80211_IOC_MLME / IEEE80211_MLME_ASSOC on an access point from the
 * scan results, keys are IEEE80211_IOC_WPAKEY. What wpa_supplicant decides
 * there, this file decides here ("the policy" below): which access point,
 * when to scan again, what to do when the link is lost. The WPA handshake
 * itself is Network Tray's.
 *
 * The requests (wifi_query, wifi_set) have the layouts of Windows XP's
 * 802.11 OIDs. */
#include "opt_wlan.h"

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/errno.h>
#include <sys/bus.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/mbuf.h>
#include <machine/bus.h>

#include <net/if.h>
#include <net/if_var.h>
#include <net/if_media.h>
#include <net/ethernet.h>

#include <net80211/ieee80211_var.h>
#include <net80211/ieee80211_ioctl.h>

#include "port.h"
#include "bsd_hooks.h"
#include "look.h"
#include "chip.h"
#include "wlan.h"
#include "wifi.h"

#define ST_SUCCESS              0x00000000u
#define ST_NOT_SUPPORTED        0xC00000BBu
#define ST_MULTICAST_FULL       0xC0010009u
#define ST_ADAPTER_NOT_READY    0xC0010011u
#define ST_INVALID_LENGTH       0xC0010014u
#define ST_INVALID_DATA         0xC0010015u
#define ST_BUFFER_TOO_SHORT     0xC0010016u
#define ST_INVALID_OID          0xC0010017u

#define OID_GEN_SUPPORTED_LIST          0x00010101
#define OID_GEN_HARDWARE_STATUS         0x00010102
#define OID_GEN_MEDIA_SUPPORTED         0x00010103
#define OID_GEN_MEDIA_IN_USE            0x00010104
#define OID_GEN_MAXIMUM_LOOKAHEAD       0x00010105
#define OID_GEN_MAXIMUM_FRAME_SIZE      0x00010106
#define OID_GEN_LINK_SPEED              0x00010107
#define OID_GEN_TRANSMIT_BUFFER_SPACE   0x00010108
#define OID_GEN_RECEIVE_BUFFER_SPACE    0x00010109
#define OID_GEN_TRANSMIT_BLOCK_SIZE     0x0001010A
#define OID_GEN_RECEIVE_BLOCK_SIZE      0x0001010B
#define OID_GEN_VENDOR_ID               0x0001010C
#define OID_GEN_VENDOR_DESCRIPTION      0x0001010D
#define OID_GEN_CURRENT_PACKET_FILTER   0x0001010E
#define OID_GEN_CURRENT_LOOKAHEAD       0x0001010F
#define OID_GEN_DRIVER_VERSION          0x00010110
#define OID_GEN_MAXIMUM_TOTAL_SIZE      0x00010111
#define OID_GEN_MAC_OPTIONS             0x00010113
#define OID_GEN_MEDIA_CONNECT_STATUS    0x00010114
#define OID_GEN_MAXIMUM_SEND_PACKETS    0x00010115
#define OID_GEN_VENDOR_DRIVER_VERSION   0x00010116
#define OID_GEN_XMIT_OK                 0x00020101
#define OID_GEN_RCV_OK                  0x00020102
#define OID_GEN_XMIT_ERROR              0x00020103
#define OID_GEN_RCV_ERROR               0x00020104
#define OID_GEN_RCV_NO_BUFFER           0x00020105
#define OID_802_3_PERMANENT_ADDRESS     0x01010101
#define OID_802_3_CURRENT_ADDRESS       0x01010102
#define OID_802_3_MULTICAST_LIST        0x01010103
#define OID_802_3_MAXIMUM_LIST_SIZE     0x01010104
#define OID_802_3_RCV_ERROR_ALIGNMENT   0x01020101
#define OID_802_3_XMIT_ONE_COLLISION    0x01020102
#define OID_802_3_XMIT_MORE_COLLISIONS  0x01020103

#define OID_802_11_BSSID                    0x0D010101
#define OID_802_11_SSID                     0x0D010102
#define OID_802_11_INFRASTRUCTURE_MODE      0x0D010108
#define OID_802_11_ADD_WEP                  0x0D010113
#define OID_802_11_REMOVE_WEP               0x0D010114
#define OID_802_11_DISASSOCIATE             0x0D010115
#define OID_802_11_AUTHENTICATION_MODE      0x0D010118
#define OID_802_11_BSSID_LIST_SCAN          0x0D01011A
#define OID_802_11_ENCRYPTION_STATUS        0x0D01011B
#define OID_802_11_RELOAD_DEFAULTS          0x0D01011C
#define OID_802_11_ADD_KEY                  0x0D01011D
#define OID_802_11_REMOVE_KEY               0x0D01011E
#define OID_802_11_ASSOCIATION_INFORMATION  0x0D01011F
#define OID_802_11_PMKID                    0x0D010123
#define OID_802_11_NETWORK_TYPES_SUPPORTED  0x0D010203
#define OID_802_11_NETWORK_TYPE_IN_USE      0x0D010204
#define OID_802_11_RSSI                     0x0D010206
#define OID_802_11_SUPPORTED_RATES          0x0D01020E
#define OID_802_11_CONFIGURATION            0x0D010211
#define OID_802_11_POWER_MODE               0x0D010216
#define OID_802_11_BSSID_LIST               0x0D010217
#define OID_802_11_STATISTICS               0x0D020212

#define OID_PNP_CAPABILITIES            0xFD010100
#define OID_PNP_SET_POWER               0xFD010101
#define OID_PNP_QUERY_POWER             0xFD010102
#define OID_PNP_ENABLE_WAKE_UP          0xFD010106
/* NDIS_DEVICE_POWER_STATE: D0 is "working", D1 to D3 are asleep */
#define POWER_D0                1
#define POWER_D3                4

/* NDIS_802_11_AUTHENTICATION_MODE, NDIS_802_11_ENCRYPTION_STATUS */
#define AUTH_OPEN       0
#define AUTH_AUTO       2
#define AUTH_WPAPSK     4
#define AUTH_WPA2PSK    7
#define ENC_WEP         0
#define ENC_DISABLED    1
#define ENC_WEP_NO_KEY  3
#define ENC_TKIP        4
#define ENC_TKIP_NO_KEY 5
#define ENC_AES         6
#define ENC_AES_NO_KEY  7
#define TYPE_OFDM24     3       /* NDIS_802_11_NETWORK_TYPE: 802.11g */
#define FRAME_MAX       1514
#define NMCAST          32
#define IE_MAX          512

/* the states wifi_get_stats() reports */
enum { ST_OFF, ST_IDLE, ST_AUTH, ST_ASSOC, ST_RUN };
/* the policy: what is being done about the network Windows asked for */
enum {
    J_NONE,             /* nothing asked, or "parked" */
    J_SCAN,             /* a scan runs; when it ends, look for the network */
    J_JOIN,             /* an access point was chosen, the join is on its way */
    J_UP,               /* associated */
    J_WAIT              /* not found or lost: try again at retry_at */
};
#define JOIN_MS         3000    /* an access point that has not taken us by then is given up */
#define SCAN_MS         8000    /* a scan that has not ended by then is not waited for */
#define BACKOFF_FIRST   1000    /* between two tries for a network that is not there ... */
#define BACKOFF_MAX     16000   /* ... doubling up to this */
#define NFAILED         4
/* how often wifi_tick() looks whether the card has lost power unnoticed,
 * and how often it asks a card that did not answer whether it is back.
 * 0: never (to rule this out when testing: the look reads the card's PCI
 * configuration from the timer, which this driver did not do before) */
#define LOSS_CHECK_MS   1000

static const uint8_t ouis_rsn[3] = { 0x00, 0x0f, 0xac }, ouis_wpa[3] = { 0x00, 0x50, 0xf2 };

struct wifi {
    void *os, *regs;
    struct look *look;
    struct chip *chip;
    struct ieee80211com *ic;
    struct ieee80211vap *vap;
    uint8_t mac[6];
    int running, quiet, use_irq;
    uint32_t now;               /* ms since wifi_create(), by wifi_tick() */
    uint32_t nticks;
    int link;                   /* as net80211 said last */

    /* standby */
    int asleep;                 /* hands off the card: it may be without power */
    int suspended;              /* ... and the driver's own suspend has run */
    int lost;                   /* asleep, and to be woken as soon as the card answers */
    int recovering;             /* the card lost power without anybody having said so */
    int up_before;              /* "running" as it was when the sleep came */
    uint32_t check_ms;          /* since the last look (LOSS_CHECK_MS) */
    struct bsd_pcicfg pci;      /* the card's PCI configuration header after the attach */

    /* what Windows asked for */
    uint8_t want_ssid[32];
    uint8_t want_len;
    int want;
    uint32_t auth_mode, enc_status, infra_mode;
    struct { uint8_t len, key[13]; } wep[4];
    uint8_t wep_tx;
    uint32_t filter, lookahead;
    uint8_t mcast[NMCAST][6];
    uint32_t n_mcast;

    /* the policy */
    int jstate;
    uint32_t jdeadline, retry_at, backoff;
    uint8_t jbssid[6];
    struct { uint8_t bssid[6]; uint32_t until; } failed[NFAILED];
    int leaving;                /* a link-down that we caused ourselves */
    volatile int ev_scan_done, ev_link_down, ev_link_up;
    int have_pairwise;
    /* what net80211 was last told, so that it is told only what changes */
    int cfg_wpa, cfg_privacy;

    /* the last association, for OID_802_11_ASSOCIATION_INFORMATION */
    uint8_t req_ies[IE_MAX], resp_ies[IE_MAX];
    uint16_t req_ie_len, resp_ie_len, req_cap, req_lintval, resp_cap, resp_status, resp_aid;
    int (*raw_xmit)(struct ieee80211_node *, struct mbuf *, const struct ieee80211_bpf_params *);
    void (*recv_mgmt)(struct ieee80211_node *, struct mbuf *, int, const struct ieee80211_rx_stats *, int, int);

    struct wifi_stats st;
};

const unsigned wifi_tick_ms = 10;
static struct wifi *the_wifi;           /* one card: for the hooks, which are given os only */
/* not in struct wifi: it is to outlive wifi_destroy() */
static struct wifi_power power;

static __inline uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static __inline uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static __inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static __inline void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }

/* ------------------------------------------------------------ requests to net80211 */

static struct ieee80211req ireq;        /* not on the stack; one request at a time */

static int set80211(struct wifi *w, int type, int val, const void *data, unsigned len)
{
    memset(&ireq, 0, sizeof(ireq));
    strlcpy(ireq.i_name, "wlan0", sizeof(ireq.i_name));
    ireq.i_type = (uint16_t)type;
    ireq.i_val = (int16_t)val;
    ireq.i_data = __DECONST(void *, data);
    ireq.i_len = (uint16_t)len;
    return wlan_ioctl(w->vap, SIOCS80211, &ireq);
}

/* returns the length written, or -1 */
static int get80211(struct wifi *w, int type, void *data, unsigned len)
{
    memset(&ireq, 0, sizeof(ireq));
    strlcpy(ireq.i_name, "wlan0", sizeof(ireq.i_name));
    ireq.i_type = (uint16_t)type;
    ireq.i_data = data;
    ireq.i_len = (uint16_t)len;
    if (wlan_ioctl(w->vap, SIOCG80211, &ireq) != 0)
        return -1;
    return ireq.i_len;
}

static int mlme(struct wifi *w, int op, const uint8_t *bssid, int reason)
{
    static struct ieee80211req_mlme m;

    memset(&m, 0, sizeof(m));
    m.im_op = (uint8_t)op;
    m.im_reason = (uint16_t)reason;
    if (bssid != NULL)
        memcpy(m.im_macaddr, bssid, 6);
    return set80211(w, IEEE80211_IOC_MLME, 0, &m, sizeof(m));
}

static int is_up(struct wifi *w)
{
    return w->running && w->vap->iv_state == IEEE80211_S_RUN;
}

/* ------------------------------------------------------------ the scan results */

/* (64 KB is the most a request can carry: i_len has 16 bits.) Allocated
 * by wifi_create(): a variable of this size would be 32 KB of zeros in the
 * driver's file */
#define SCANBUF_SIZE (32 * 1024)
static uint8_t *scanbuf;
static int scanlen;

static int scan_read(struct wifi *w)
{
    scanlen = get80211(w, IEEE80211_IOC_SCAN_RESULTS, scanbuf, SCANBUF_SIZE);
    if (scanlen < 0)
        scanlen = 0;
    return scanlen;
}

/* the next result after sr (NULL: the first); NULL at the end */
static const struct ieee80211req_scan_result *scan_next(const struct ieee80211req_scan_result *sr)
{
    const uint8_t *p = sr == NULL ? scanbuf : (const uint8_t *)sr + sr->isr_len;

    if (p + sizeof(*sr) > scanbuf + scanlen)
        return NULL;
    sr = (const struct ieee80211req_scan_result *)p;
    if (sr->isr_len < sizeof(*sr) || p + sr->isr_len > scanbuf + scanlen)
        return NULL;
    return sr;
}

static const uint8_t *sr_ssid(const struct ieee80211req_scan_result *sr)
{
    return (const uint8_t *)sr + sr->isr_ie_off;
}

static const uint8_t *sr_ies(const struct ieee80211req_scan_result *sr)
{
    return sr_ssid(sr) + sr->isr_ssid_len + sr->isr_meshid_len;
}

/* the RSN element (wpa1 = 0) or the WPA one of an access point; NULL if none */
static const uint8_t *find_sec_ie(const uint8_t *ies, unsigned len, int wpa1)
{
    unsigned pos = 0;

    while (pos + 2 <= len && pos + 2 + ies[pos + 1] <= len) {
        const uint8_t *e = ies + pos;

        if (!wpa1 && e[0] == IEEE80211_ELEMID_RSN && e[1] >= 2)
            return e;
        if (wpa1 && e[0] == IEEE80211_ELEMID_VENDOR && e[1] >= 6 && !memcmp(e + 2, ouis_wpa, 3) && e[5] == 1)
            return e;
        pos += 2u + e[1];
    }
    return NULL;
}

/* What an access point's RSN or WPA element offers, and what we take from
 * it: the group cipher it uses, and for our own frames CCMP if it can and
 * we may, else TKIP. Ciphers are the suite types: 2 TKIP, 4 CCMP.
 * 0: nothing we can do (no pre-shared key, no cipher of ours). */
static int sec_choose(struct wifi *w, const uint8_t *e, int wpa1, uint8_t *group, uint8_t *pairwise)
{
    const uint8_t *oui = wpa1 ? ouis_wpa : ouis_rsn;
    const uint8_t *p = e + (wpa1 ? 6 : 2), *end = e + 2 + e[1];
    unsigned n, i;
    int ccmp = 0, tkip = 0, psk = 0;

    if (p + 2 > end)
        return 0;
    p += 2;                                     /* version */
    /* what is left out has its default: the standard's cipher, and 802.1X */
    *group = wpa1 ? 2 : 4;
    if (p + 4 <= end) {
        if (memcmp(p, oui, 3))
            return 0;
        *group = p[3];
        p += 4;
    }
    if (p + 2 <= end) {
        n = get16(p);
        p += 2;
        for (i = 0; i < n && p + 4 <= end; i++, p += 4)
            if (!memcmp(p, oui, 3)) {
                ccmp |= p[3] == 4;
                tkip |= p[3] == 2;
            }
    } else if (wpa1)
        tkip = 1;
    else
        ccmp = 1;
    if (p + 2 <= end) {
        n = get16(p);
        p += 2;
        for (i = 0; i < n && p + 4 <= end; i++, p += 4)
            if (!memcmp(p, oui, 3) && p[3] == 2)
                psk = 1;
    }
    if (!psk || (*group != 2 && *group != 4))
        return 0;
    /* Windows' "AES" allows TKIP too; its "TKIP" does not allow AES */
    if (ccmp && w->enc_status == ENC_AES)
        *pairwise = 4;
    else if (tkip)
        *pairwise = 2;
    else
        return 0;
    return 1;
}

/* does this access point fit what Windows set (authentication mode,
 * encryption status)? */
static int sec_fits(struct wifi *w, const struct ieee80211req_scan_result *sr)
{
    const uint8_t *ies = sr_ies(sr), *e;
    unsigned len = sr->isr_ie_len;
    int privacy = (sr->isr_capinfo & IEEE80211_CAPINFO_PRIVACY) != 0;
    uint8_t g, p;

    if (!(sr->isr_capinfo & IEEE80211_CAPINFO_ESS))
        return 0;
    switch (w->auth_mode) {
    case AUTH_WPA2PSK:
        e = find_sec_ie(ies, len, 0);
        return privacy && e != NULL && sec_choose(w, e, 0, &g, &p);
    case AUTH_WPAPSK:
        e = find_sec_ie(ies, len, 1);
        return privacy && e != NULL && sec_choose(w, e, 1, &g, &p);
    default:
        if (w->enc_status == ENC_DISABLED)
            return !privacy;
        /* WEP: privacy, and not a network that wants WPA */
        return privacy && find_sec_ie(ies, len, 0) == NULL && find_sec_ie(ies, len, 1) == NULL;
    }
}

/* ------------------------------------------------------------ the policy */

static void policy_wait(struct wifi *w, uint32_t ms)
{
    w->jstate = J_WAIT;
    w->retry_at = w->now + ms;
}

static int is_failed(struct wifi *w, const uint8_t *bssid)
{
    int i;

    for (i = 0; i < NFAILED; i++)
        if ((int32_t)(w->failed[i].until - w->now) > 0 && !memcmp(w->failed[i].bssid, bssid, 6))
            return 1;
    return 0;
}

static void set_failed(struct wifi *w, const uint8_t *bssid)
{
    int i, at = 0;

    for (i = 0; i < NFAILED; i++)
        if ((int32_t)(w->failed[i].until - w->now) <= 0)
            at = i;
    memcpy(w->failed[at].bssid, bssid, 6);
    w->failed[at].until = w->now + 30000;
}

/* scans all channels, sending probe requests. While associated, net80211
 * first tells the access point "asleep" (a null frame with the power-save
 * bit, which it waits to see acknowledged), scans, comes back and says
 * "awake"; what Windows sends meanwhile ends the scan early. (FreeBSD's
 * driver has no scan in small pieces, IEEE80211_C_BGSCAN, when it is built
 * for 802.11n.) 0 if a scan was started or runs already */
static int scan_start(struct wifi *w)
{
    static struct ieee80211_scan_req sr;
    int error;

    if (!w->running)
        return ENETDOWN;
    if (w->ic->ic_flags & IEEE80211_F_SCAN)
        return 0;
    if (w->vap->iv_state == IEEE80211_S_AUTH || w->vap->iv_state == IEEE80211_S_ASSOC)
        return EBUSY;
    memset(&sr, 0, sizeof(sr));
    sr.sr_flags = IEEE80211_IOC_SCAN_ACTIVE | IEEE80211_IOC_SCAN_NOPICK | IEEE80211_IOC_SCAN_ONCE |
        IEEE80211_IOC_SCAN_NOJOIN;
    sr.sr_duration = IEEE80211_IOC_SCAN_FOREVER;
    /* a hidden network answers only when asked by name */
    if (w->want && w->want_len) {
        sr.sr_nssid = 1;
        sr.sr_ssid[0].len = w->want_len;
        memcpy(sr.sr_ssid[0].ssid, w->want_ssid, w->want_len);
    }
    error = set80211(w, IEEE80211_IOC_SCAN_REQ, 0, &sr, sizeof(sr));
    /* After leaving a network net80211 is in its first state again and has
     * forgotten what it heard (it flushes the scan results there), but not
     * that it scanned a moment ago: the request then only takes it to the
     * scan state, where it calls the old scan good enough and done. Asked
     * again there, it scans */
    if (error == 0 && !(w->ic->ic_flags & IEEE80211_F_SCAN) && w->vap->iv_state == IEEE80211_S_SCAN) {
        if (w->st.scans)
            w->st.scans--;              /* the scan that was none */
        error = set80211(w, IEEE80211_IOC_SCAN_REQ, 0, &sr, sizeof(sr));
    }
    return error == EINPROGRESS ? 0 : error;
}

/* net80211's settings for the network that is wanted; what an access
 * point's own element decides is done in join_ap() */
static void apply_security(struct wifi *w)
{
    int wpa = w->auth_mode == AUTH_WPA2PSK ? 2 : w->auth_mode == AUTH_WPAPSK ? 1 : 0;
    int privacy = wpa || w->enc_status != ENC_DISABLED;
    int i;

    /* As wpa_supplicant does it: 802.11's own authentication stays "open"
     * also for WPA (net80211's "WPA" there would be an authenticator of its
     * own, which is Network Tray's part). What keeps data back until the
     * handshake has made keys is "privacy" (nothing is sent without a key
     * but the handshake's frames) and "drop unencrypted" (nothing received
     * in clear is passed on but those). */
    if (wpa != w->cfg_wpa) {
        set80211(w, IEEE80211_IOC_WPA, wpa, NULL, 0);
        w->cfg_wpa = wpa;
    }
    if (privacy != w->cfg_privacy) {
        set80211(w, IEEE80211_IOC_PRIVACY, privacy, NULL, 0);
        set80211(w, IEEE80211_IOC_DROPUNENCRYPTED, privacy, NULL, 0);
        w->cfg_privacy = privacy;
    }
    if (!wpa) {
        set80211(w, IEEE80211_IOC_APPIE, IEEE80211_APPIE_WPA, NULL, 0);
        /* the WEP keys Windows gave, whenever that was */
        for (i = 0; i < 4; i++)
            if (w->enc_status != ENC_DISABLED && w->wep[i].len)
                set80211(w, IEEE80211_IOC_WEPKEY, i, w->wep[i].key, w->wep[i].len);
        if (w->enc_status != ENC_DISABLED && w->wep[w->wep_tx].len)
            set80211(w, IEEE80211_IOC_WEPTXKEY, w->wep_tx, NULL, 0);
    }
}

/* leaves the access point (it is told, if we were associated) */
static void leave(struct wifi *w)
{
    struct ieee80211vap *vap = w->vap;
    int i;

    if (!w->running)
        return;
    if (w->ic->ic_flags & IEEE80211_F_SCAN)
        set80211(w, IEEE80211_IOC_SCAN_CANCEL, 0, NULL, 0);
    if (vap->iv_state != IEEE80211_S_INIT && vap->iv_state != IEEE80211_S_SCAN) {
        w->leaving = 1;
        mlme(w, IEEE80211_MLME_DEAUTH, vap->iv_bss->ni_bssid, IEEE80211_REASON_AUTH_LEAVE);
        w->leaving = 0;
    }
    /* group keys are the interface's, not the access point's: they would stay */
    if (w->cfg_wpa > 0)
        for (i = 0; i < 4; i++) {
            static struct ieee80211req_del_key dk;
            memset(&dk, 0, sizeof(dk));
            dk.idk_keyix = (uint8_t)i;
            set80211(w, IEEE80211_IOC_DELKEY, 0, &dk, sizeof(dk));
        }
    w->have_pairwise = 0;
    w->ev_link_down = w->ev_link_up = 0;
}

/* the join itself: the element that says which ciphers we take goes into
 * the association request as it is given here (and is what Network Tray
 * must repeat in the handshake: OID_802_11_ASSOCIATION_INFORMATION) */
static int join_ap(struct wifi *w, const struct ieee80211req_scan_result *sr)
{
    static uint8_t ie[32];
    uint8_t group = 0, pairwise = 0;
    const uint8_t *e;
    unsigned n = 0;

    if (w->auth_mode == AUTH_WPA2PSK || w->auth_mode == AUTH_WPAPSK) {
        int wpa1 = w->auth_mode == AUTH_WPAPSK;
        const uint8_t *oui = wpa1 ? ouis_wpa : ouis_rsn;

        e = find_sec_ie(sr_ies(sr), sr->isr_ie_len, wpa1);
        if (e == NULL || !sec_choose(w, e, wpa1, &group, &pairwise))
            return EINVAL;
        if (wpa1) {
            ie[n++] = IEEE80211_ELEMID_VENDOR;
            ie[n++] = 22;
            memcpy(ie + n, oui, 3); n += 3;
            ie[n++] = 1;
        } else {
            ie[n++] = IEEE80211_ELEMID_RSN;
            ie[n++] = 20;
        }
        ie[n++] = 1; ie[n++] = 0;                               /* version */
        memcpy(ie + n, oui, 3); n += 3; ie[n++] = group;
        ie[n++] = 1; ie[n++] = 0;
        memcpy(ie + n, oui, 3); n += 3; ie[n++] = pairwise;
        ie[n++] = 1; ie[n++] = 0;
        memcpy(ie + n, oui, 3); n += 3; ie[n++] = 2;            /* a pre-shared key */
        if (!wpa1) {
            ie[n++] = 0; ie[n++] = 0;                           /* capabilities */
        }
        set80211(w, IEEE80211_IOC_APPIE, IEEE80211_APPIE_WPA, ie, n);
    }
    w->req_ie_len = w->resp_ie_len = 0;
    w->resp_status = w->resp_aid = 0;
    memcpy(w->jbssid, sr->isr_bssid, 6);
    return mlme(w, IEEE80211_MLME_ASSOC, sr->isr_bssid, 0);
}

/* looks for the wanted network in what the scans found, and joins the
 * access point that is heard best; one that just refused us only if there
 * is no other. Nothing found: scans (may_scan), or waits */
static void join_try(struct wifi *w, int may_scan)
{
    const struct ieee80211req_scan_result *sr, *best = NULL;
    int best_failed = 0;

    if (!w->want || !w->running)
        return;
    scan_read(w);
    for (sr = scan_next(NULL); sr != NULL; sr = scan_next(sr)) {
        int failed;

        if (sr->isr_ssid_len != w->want_len || memcmp(sr_ssid(sr), w->want_ssid, w->want_len) || !sec_fits(w, sr))
            continue;
        failed = is_failed(w, sr->isr_bssid);
        if (best == NULL || (best_failed && !failed) || (best_failed == failed && sr->isr_rssi > best->isr_rssi)) {
            best = sr;
            best_failed = failed;
        }
    }
    if (best != NULL && join_ap(w, best) == 0) {
        w->jstate = J_JOIN;
        w->jdeadline = w->now + JOIN_MS;
        return;
    }
    if (may_scan && scan_start(w) == 0) {
        w->jstate = J_SCAN;
        w->jdeadline = w->now + SCAN_MS;
        w->ev_scan_done = 0;
        return;
    }
    policy_wait(w, w->backoff);
    if (w->backoff < BACKOFF_MAX)
        w->backoff *= 2;
}

static int parked(const uint8_t *ssid, unsigned len)
{
    unsigned i;

    for (i = 0; i < len; i++)
        if (ssid[i] >= 0x20)
            return 0;
    return 1;
}

/* Windows named a network. One made of control characters is its way to
 * say "none": leave, and do not look for one */
static void connect(struct wifi *w, const uint8_t *ssid, unsigned len)
{
    leave(w);
    memset(w->failed, 0, sizeof(w->failed));
    memcpy(w->want_ssid, ssid, len);
    w->want_len = (uint8_t)len;
    w->want = len > 0 && !parked(ssid, len);
    w->jstate = J_NONE;
    w->backoff = BACKOFF_FIRST;
    if (!w->want || !w->running)
        return;
    set80211(w, IEEE80211_IOC_SSID, 0, w->want_ssid, w->want_len);
    apply_security(w);
    join_try(w, 1);
}

static void policy_tick(struct wifi *w)
{
    if (w->ev_link_up) {
        w->ev_link_up = 0;
        w->st.joins++;
        if (w->want) {
            w->jstate = J_UP;
            w->backoff = BACKOFF_FIRST;
        }
    }
    if (w->ev_link_down) {
        /* the access point is gone or threw us out: soon, look again */
        w->ev_link_down = 0;
        w->have_pairwise = 0;
        if (w->want && w->jstate == J_UP)
            policy_wait(w, 100);
    }
    if (!w->want)
        return;
    switch (w->jstate) {
    case J_SCAN:
        if (w->ev_scan_done || (int32_t)(w->now - w->jdeadline) >= 0) {
            w->ev_scan_done = 0;
            join_try(w, 0);
        }
        break;
    case J_JOIN:
        if (w->vap->iv_state == IEEE80211_S_RUN)
            w->jstate = J_UP;
        else if ((int32_t)(w->now - w->jdeadline) >= 0) {
            /* no answer, or refused: another access point of the network, or later */
            set_failed(w, w->jbssid);
            leave(w);
            join_try(w, 0);
        }
        break;
    case J_UP:
        if (w->vap->iv_state != IEEE80211_S_RUN && !w->ev_link_down && !w->ev_link_up)
            policy_wait(w, 100);
        break;
    case J_WAIT:
        if ((int32_t)(w->now - w->retry_at) >= 0)
            join_try(w, 1);
        break;
    }
}

/* ------------------------------------------------------------ hooks of the FreeBSD layer */

static uint8_t up_frame[FRAME_MAX];     /* a received frame, flat, for Windows */

void bsd_ether_input(void *os, struct mbuf *m)
{
    struct wifi *w = the_wifi;
    unsigned len = (unsigned)m->m_pkthdr.len;

    if (w == NULL || len < ETHER_HDR_LEN || len > FRAME_MAX) {
        if (w != NULL)
            w->st.rx_dropped++;
        m_freem(m);
        return;
    }
    m_copydata(m, 0, (int)len, (caddr_t)up_frame);
    m_freem(m);
    w->st.rx_data++;
    port_rx(os, up_frame, len);
}

void bsd_link_state(void *os, int up)
{
    struct wifi *w = the_wifi;

    if (w != NULL) {
        if (w->link == up)
            return;                     /* said already (a card that lost power) */
        w->link = up;
        if (up)
            w->st.link_ups++;
        else
            w->st.link_downs++;
    }
    port_link(os, up);
}

/* what net80211 would tell wpa_supplicant through the routing socket. This
 * is called from deep inside net80211: only notes are taken, policy_tick()
 * acts on them */
void bsd_wlan_event(void *os, int what, const void *data, size_t len)
{
    struct wifi *w = the_wifi;

    if (w == NULL)
        return;
    switch (what) {
    case RTM_IEEE80211_SCAN:
        w->st.scans++;
        w->ev_scan_done = 1;
        break;
    case RTM_IEEE80211_ASSOC:
    case RTM_IEEE80211_REASSOC:
        w->ev_link_up = 1;
        w->ev_link_down = 0;
        break;
    case RTM_IEEE80211_DISASSOC:
        if (!w->leaving)
            w->ev_link_down = 1;
        w->ev_link_up = 0;
        break;
    }
}

/* our association request on its way out, and the answer on its way in:
 * their elements are kept for OID_802_11_ASSOCIATION_INFORMATION */
static int tap_raw_xmit(struct ieee80211_node *ni, struct mbuf *m, const struct ieee80211_bpf_params *params)
{
    struct wifi *w = the_wifi;
    const struct ieee80211_frame *wh = mtod(m, const struct ieee80211_frame *);
    int subtype = wh->i_fc[0] & (IEEE80211_FC0_TYPE_MASK | IEEE80211_FC0_SUBTYPE_MASK);
    int fixed = subtype == IEEE80211_FC0_SUBTYPE_ASSOC_REQ ? 4 : subtype == IEEE80211_FC0_SUBTYPE_REASSOC_REQ ? 10 : 0;

    if (fixed && m->m_len >= (int)sizeof(*wh) + fixed) {
        const uint8_t *body = (const uint8_t *)(wh + 1);
        int n = m->m_pkthdr.len - (int)sizeof(*wh) - fixed;

        w->req_cap = get16(body);
        w->req_lintval = get16(body + 2);
        if (n > IE_MAX)
            n = IE_MAX;
        m_copydata(m, (int)sizeof(*wh) + fixed, n, (caddr_t)w->req_ies);
        w->req_ie_len = (uint16_t)n;
    }
    return w->raw_xmit(ni, m, params);
}

static void tap_recv_mgmt(struct ieee80211_node *ni, struct mbuf *m, int subtype,
    const struct ieee80211_rx_stats *rxs, int rssi, int nf)
{
    struct wifi *w = the_wifi;

    if ((subtype == IEEE80211_FC0_SUBTYPE_ASSOC_RESP || subtype == IEEE80211_FC0_SUBTYPE_REASSOC_RESP) &&
        m->m_len >= (int)sizeof(struct ieee80211_frame) + 6) {
        const uint8_t *body = mtod(m, const uint8_t *) + sizeof(struct ieee80211_frame);
        int n = m->m_pkthdr.len - (int)sizeof(struct ieee80211_frame) - 6;

        w->resp_cap = get16(body);
        w->resp_status = get16(body + 2);
        w->resp_aid = get16(body + 4) & 0x3fff;
        if (n > IE_MAX)
            n = IE_MAX;
        m_copydata(m, (int)sizeof(struct ieee80211_frame) + 6, n, (caddr_t)w->resp_ies);
        w->resp_ie_len = (uint16_t)n;
    }
    w->recv_mgmt(ni, m, subtype, rxs, rssi, nf);
}

/* ------------------------------------------------------------ create, start, stop */

/* What the card and the driver can do together, for the report: from the
 * driver's own channel list and capabilities, not from what the chip is
 * called. */
static void describe(const struct ieee80211com *ic, struct look *k)
{
    int b = 0, g = 0, a = 0, n = 0, ht40 = 0, two = 0, five = 0, i;
    unsigned streams = ic->ic_txstream ? ic->ic_txstream : 1, rate;
    char *p = k->supports;
    size_t size = sizeof(k->supports);

    for (i = 0; i < ic->ic_nchans; i++) {
        const struct ieee80211_channel *c = &ic->ic_channels[i];

        if (IEEE80211_IS_CHAN_2GHZ(c)) two = 1; else five = 1;
        if (IEEE80211_IS_CHAN_HT(c)) n = 1;
        if (IEEE80211_IS_CHAN_HT40(c)) ht40 = 1;
        if (IEEE80211_IS_CHAN_B(c)) b = 1;
        if (IEEE80211_IS_CHAN_ANYG(c)) g = 1;
        if (IEEE80211_IS_CHAN_A(c)) a = 1;
    }
    p[0] = 0;
    strlcat(p, "802.11", size);
    if (a) strlcat(p, "a", size);
    if (b) strlcat(p, a ? "/b" : "b", size);
    if (g) strlcat(p, a || b ? "/g" : "g", size);
    if (n) strlcat(p, a || b || g ? "/n" : "n", size);
    strlcat(p, two && five ? ", 2.4 and 5 GHz" : five ? ", 5 GHz" : ", 2.4 GHz", size);
    if (n) {
        /* one stream at the long guard interval: 65 Mbit/s in 20 MHz, 135
         * in 40; the short one adds a ninth */
        if (ht40)
            rate = (ic->ic_htcaps & IEEE80211_HTCAP_SHORTGI40) ? 150 : 135;
        else
            rate = (ic->ic_htcaps & IEEE80211_HTCAP_SHORTGI20) ? 72 : 65;
        rate *= streams;
        snprintf(p + strlen(p), size - strlen(p), ", %u stream%s, %s MHz, up to %u Mbit/s", streams,
                 streams > 1 ? "s" : "", ht40 ? "20/40" : "20", rate);
    } else
        strlcat(p, g || a ? ", up to 54 Mbit/s" : ", up to 11 Mbit/s", size);

    p = k->security;
    size = sizeof(k->security);
    strlcpy(p, "open", size);
    if (ic->ic_cryptocaps & IEEE80211_CRYPTO_WEP) strlcat(p, ", WEP", size);
    if (ic->ic_cryptocaps & IEEE80211_CRYPTO_TKIP) strlcat(p, ", WPA (TKIP)", size);
    if (ic->ic_cryptocaps & IEEE80211_CRYPTO_AES_CCM) strlcat(p, ", WPA2 (AES)", size);
}

struct wifi *wifi_create(void *os, void *regs, struct look *k)
{
    struct wifi *w;
    int i;

    w = port_alloc(sizeof(*w));
    if (w == NULL)
        return NULL;
    memset(w, 0, sizeof(*w));
    if (scanbuf == NULL && (scanbuf = port_alloc(SCANBUF_SIZE)) == NULL) {
        port_free(w);
        return NULL;
    }
    w->os = os;
    w->regs = regs;
    w->look = k;
    /* the card's driver: the chip, its channels, its buffers and queues */
    w->chip = chip_attach(os, regs, k);
    if (w->chip == NULL) {
        port_free(scanbuf);
        scanbuf = NULL;
        port_free(w);
        (void)bsd_mem_release();
        return NULL;
    }
    bsd_pcicfg_save(os, &w->pci);
    w->ic = chip_ic(w->chip);
    memcpy(w->mac, w->ic->ic_macaddr, 6);
    memcpy(k->mac, w->mac, 6);
    describe(w->ic, k);
    k->nchans = w->ic->ic_nchans;
    k->first_mhz = k->last_mhz = 0;
    for (i = 0; i < w->ic->ic_nchans; i++) {
        uint16_t f = w->ic->ic_channels[i].ic_freq;
        if (k->first_mhz == 0 || f < k->first_mhz)
            k->first_mhz = f;
        if (f > k->last_mhz)
            k->last_mhz = f;
    }
    k->stage = LOOK_CHANNELS;

    /* the station interface */
    k->failed = LOOK_MEMORY;
    the_wifi = w;
    w->vap = wlan_create(w->ic);
    if (w->vap == NULL) {
        the_wifi = NULL;
        chip_detach(w->chip);
        (void)bsd_mem_release();
        port_free(scanbuf);
        scanbuf = NULL;
        port_free(w);
        return NULL;
    }
    w->raw_xmit = w->ic->ic_raw_xmit;
    w->ic->ic_raw_xmit = tap_raw_xmit;
    w->recv_mgmt = w->vap->iv_recv_mgmt;
    w->vap->iv_recv_mgmt = tap_recv_mgmt;
    /* we say which access point and when (as wpa_supplicant does) */
    set80211(w, IEEE80211_IOC_ROAMING, IEEE80211_ROAMING_MANUAL, NULL, 0);
    w->cfg_wpa = 0;
    w->cfg_privacy = 0;
    w->infra_mode = 1;
    w->auth_mode = AUTH_OPEN;
    w->enc_status = ENC_DISABLED;
    w->lookahead = 1500;
    k->stage = LOOK_MEMORY;
    k->failed = 0;
    return w;
}

const uint8_t *wifi_mac(struct wifi *w)
{
    return w->mac;
}

int wifi_start(struct wifi *w, int use_irq)
{
    struct look *k = w->look;

    k->failed = LOOK_START;
    w->use_irq = use_irq;
    chip_set_polled(w->chip, !use_irq);
    /* "ifconfig wlan0 up": the driver resets the chip onto a channel and
     * starts the receiver. Nothing is joined or scanned for yet */
    if (wlan_updown(w->vap, 1) != 0 || !chip_running(w->chip))
        return 0;
    w->running = 1;
    k->reset_mhz = w->ic->ic_curchan->ic_freq;
    k->stage = LOOK_START;
    k->failed = 0;
    return 1;
}

void wifi_stop(struct wifi *w)
{
    if (!w->running)
        return;
    leave(w);
    w->want = 0;
    w->jstate = J_NONE;
    wlan_updown(w->vap, 0);
    w->running = 0;
}

void wifi_quiet(struct wifi *w)
{
    if (w->quiet)
        return;
    w->quiet = 1;               /* also asleep: no waking from now on */
    if (!w->running)
        return;
    w->running = 0;
    chip_quiet(w->chip);
}

void wifi_destroy(struct wifi *w)
{
    wifi_stop(w);
    w->ic->ic_raw_xmit = w->raw_xmit;
    wlan_destroy(w->vap);
    chip_detach(w->chip);               /* leaves the chip asleep */
    if (the_wifi == w)
        the_wifi = NULL;
    port_free(scanbuf);
    scanbuf = NULL;
    port_free(w);
    /* The memory taken for the card (port_dma_alloc()) is the caller's
     * again: it frees it when the driver is halted, and Windows may start
     * the driver once more without loading it anew. So the layer forgets
     * its packet buffers and every piece it had, and a next wifi_create()
     * asks for new ones. */
    (void)bsd_mem_release();
}

/* ------------------------------------------------------------ interrupt, time, send */

int wifi_isr(struct wifi *w)
{
    if (!w->running)
        return 0;
    return chip_isr(w->chip);
}

void wifi_dpc(struct wifi *w)
{
    if (!w->running)
        return;
    w->st.interrupts++;
    chip_dpc(w->chip);
}

/* ------------------------------------------------------------ standby
 * FreeBSD: the PCI bus code keeps every card's configuration header, calls
 * the driver's suspend, and on the way back puts the header in again and
 * calls the driver's resume; the interface comes up again and
 * wpa_supplicant, which was told that the network is gone, joins it anew.
 * Here that is chip_suspend(), bsd_pcicfg_restore() and chip_resume(), and
 * the policy. What Windows 98 does around them is not known. */

static void apply_filter(struct wifi *w);
static void apply_mcast(struct wifi *w);

/* The driver's suspend. It takes the interface down, which leaves the
 * network: a link-down of our own making, not one for the policy to act on.
 * No key is kept for the wake. Ours goes with the access point's entry, and
 * Windows is no longer told there is one (as when an access point is lost):
 * Network Tray then runs its handshake again when it sees the new
 * association. The group keys go where leave() takes them away; after a
 * loss of power nobody told us of they stay until the new ones come, as
 * they do after a lost access point. */
static void suspend(struct wifi *w)
{
    /* told to sleep, with a chip that works: leave the network first, so
     * that the access point hears of it (as wifi_stop() does) */
    leave(w);
    w->leaving = 1;
    chip_suspend(w->chip);
    w->leaving = 0;
    w->suspended = 1;
    w->have_pairwise = 0;
    w->ev_link_down = w->ev_link_up = w->ev_scan_done = 0;
    w->jstate = J_NONE;
}

/* The card is to work again. Its PCI configuration first: without it the
 * registers are not there. Then: does it answer? If not (it has no power
 * yet, or is gone) nothing is done to it, and wifi_tick() asks again. */
static void wake_try(struct wifi *w)
{
    if (w->quiet)
        return;
    w->check_ms = 0;
    if (bsd_pcicfg_restore(w->os, &w->pci) < 0 || !chip_present(w->chip)) {
        w->lost = 1;
        return;
    }
    /* power was lost without notice: the driver still believes the chip
     * is running. Its suspend takes back what it had there, on a card that
     * answers again */
    if (!w->suspended)
        suspend(w);
    chip_resume(w->chip);
    if (w->up_before && !chip_running(w->chip)) {
        /* the chip did not come up: asleep again, and asked again later */
        suspend(w);
        w->lost = 1;
        return;
    }
    w->asleep = w->suspended = w->lost = 0;
    w->running = w->up_before;
    if (w->recovering) {
        w->recovering = 0;
        power.recoveries++;
    }
    if (!w->running)
        return;
    /* what Windows set while the driver slept, and the network it wants:
     * as in connect(), but the join is the next tick's */
    apply_filter(w);
    apply_mcast(w);
    memset(w->failed, 0, sizeof(w->failed));
    w->backoff = BACKOFF_FIRST;
    if (w->want) {
        set80211(w, IEEE80211_IOC_SSID, 0, w->want_ssid, w->want_len);
        apply_security(w);
        policy_wait(w, 0);
    }
}

static void sleep_now(struct wifi *w)
{
    if (w->asleep && !w->lost)
        return;                         /* asleep already */
    power.sleeps++;
    /* told so while waiting for a card that does not answer: no more asking */
    w->lost = 0;
    if (w->asleep || w->quiet)
        return;
    w->asleep = 1;
    w->up_before = w->running;
    suspend(w);
    w->running = 0;
}

static void wake_now(struct wifi *w)
{
    if (!w->asleep)
        return;                         /* awake already */
    if (!w->lost)
        power.wakes++;
    wake_try(w);
}

/* The card has been without power and nobody said so: the same as sleep
 * and wake. From now on the driver keeps off the card and the link counts
 * as gone; the rest is done when the card answers, which is at once if it
 * has power again */
static void power_lost(struct wifi *w)
{
    w->asleep = 1;
    w->lost = 1;
    w->recovering = 1;
    w->up_before = w->running;
    w->running = 0;
    bsd_link_state(w->os, 0);
    wake_try(w);
}

void wifi_power_counts(struct wifi_power *p)
{
    *p = power;
}

void wifi_tick(struct wifi *w)
{
    int look = 0;

    w->now += wifi_tick_ms;
    w->nticks++;
    if (LOSS_CHECK_MS != 0 && (w->check_ms += wifi_tick_ms) >= LOSS_CHECK_MS) {
        w->check_ms = 0;
        look = 1;
    }
    if (w->asleep) {
        /* no time passes for the driver and nothing looks at the card,
         * except to ask one that did not answer whether it is back */
        if (w->lost && look)
            wake_try(w);
        return;
    }
    if (!w->running)
        return;
    wlan_tick(wifi_tick_ms);
    /* without an interrupt line this is where the card is looked at; with
     * one, ten times a second in case an interrupt was lost */
    if (!w->use_irq || w->nticks % 10 == 0)
        chip_poll(w->chip);
    policy_tick(w);
    /* Did the card lose power while the driver believes it is running?
     * Asked of the chip itself (chip_lost()), through its registers, which costs
     * nothing. The PCI configuration is not read here: with "memory" off or
     * the address gone the registers read as all ones, which the chip's
     * check takes for lost too, and Windows 98's call for reading the
     * configuration has only ever been used at the start, never from a
     * timer once a second. It is read when a loss has been found. */
    if (look && chip_lost(w->chip))
        power_lost(w);
}

int wifi_send(struct wifi *w, const uint8_t *eth, unsigned len)
{
    if (len < ETHER_HDR_LEN || len > FRAME_MAX)
        return 1;
    if (!is_up(w)) {
        w->st.tx_dropped++;
        return 1;
    }
    /* the driver drops what it has no buffer for, and what is more than may
     * wait for one station: Windows shall keep it instead */
    if (!chip_tx_room(w->chip, w->vap->iv_bss))
        return 0;
    /* an error: the frame was dropped (no key yet, for example) */
    wlan_send(w->vap, eth, len);
    return 1;
}

void wifi_get_stats(struct wifi *w, struct wifi_stats *s)
{
    struct ieee80211vap *vap = w->vap;
    struct chip_stats cs;
    const struct ieee80211_stats *is = &vap->iv_stats;
    struct ifnet *ifp = vap->iv_ifp;
    int8_t rssi = 0, noise = 0;

    chip_get_stats(w->chip, &cs);
    w->st.rx_frames = cs.rx_frames;
    w->st.rx_crypt_err = is->is_rx_ccmpreplay + is->is_rx_ccmpmic + is->is_rx_tkipreplay + is->is_rx_tkipmic +
        is->is_rx_tkipicv + is->is_rx_wepfail + is->is_rx_noprivacy + is->is_rx_unencrypted +
        is->is_rx_nocipherctx + is->is_rx_badkeyid + cs.rx_bad_crypt + cs.rx_bad_mic;
    w->st.rx_restarts = cs.rx_restarts;
    w->st.tx_frames = cs.tx_frames;
    w->st.tx_ok = (uint32_t)ifp->if_get_counter(ifp, IFCOUNTER_OPACKETS);
    w->st.tx_failed = cs.tx_failed;
    w->st.tx_retries = cs.tx_retries;
    w->st.tx_timeouts = cs.tx_timeouts;
    w->st.resets = cs.resets;
    w->st.beacons = is->is_rx_beacon;
    w->st.channel_mhz = w->ic->ic_curchan != NULL ? w->ic->ic_curchan->ic_freq : 0;
    if (vap->iv_bss != NULL)
        w->ic->ic_node_getsignal(vap->iv_bss, &rssi, &noise);
    w->st.noise_dbm = noise;
    w->st.rssi_dbm = noise + rssi;
    w->st.rate_kbps = is_up(w) ? (uint32_t)ieee80211_node_get_txrate_kbit(vap->iv_bss) : 0;
    switch (vap->iv_state) {
    case IEEE80211_S_INIT:
    case IEEE80211_S_SCAN:  w->st.state = w->running ? ST_IDLE : ST_OFF; break;
    case IEEE80211_S_AUTH:  w->st.state = ST_AUTH; break;
    case IEEE80211_S_ASSOC: w->st.state = ST_ASSOC; break;
    default:                w->st.state = ST_RUN; break;
    }
    w->st.asleep = (uint8_t)w->asleep;
    *s = w->st;
}

/* ------------------------------------------------------------ requests of Windows */

static const uint32_t oids[] = {
    OID_GEN_SUPPORTED_LIST, OID_GEN_HARDWARE_STATUS, OID_GEN_MEDIA_SUPPORTED, OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD, OID_GEN_MAXIMUM_FRAME_SIZE, OID_GEN_LINK_SPEED, OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE, OID_GEN_TRANSMIT_BLOCK_SIZE, OID_GEN_RECEIVE_BLOCK_SIZE, OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION, OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_CURRENT_LOOKAHEAD, OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE, OID_GEN_MAC_OPTIONS, OID_GEN_MEDIA_CONNECT_STATUS, OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_VENDOR_DRIVER_VERSION, OID_GEN_XMIT_OK, OID_GEN_RCV_OK, OID_GEN_XMIT_ERROR, OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER, OID_802_3_PERMANENT_ADDRESS, OID_802_3_CURRENT_ADDRESS, OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE, OID_802_3_RCV_ERROR_ALIGNMENT, OID_802_3_XMIT_ONE_COLLISION,
    OID_802_3_XMIT_MORE_COLLISIONS,
    OID_802_11_BSSID, OID_802_11_SSID, OID_802_11_INFRASTRUCTURE_MODE, OID_802_11_ADD_WEP, OID_802_11_REMOVE_WEP,
    OID_802_11_DISASSOCIATE, OID_802_11_AUTHENTICATION_MODE, OID_802_11_BSSID_LIST_SCAN,
    OID_802_11_ENCRYPTION_STATUS, OID_802_11_RELOAD_DEFAULTS, OID_802_11_ADD_KEY, OID_802_11_REMOVE_KEY,
    OID_802_11_ASSOCIATION_INFORMATION, OID_802_11_PMKID, OID_802_11_NETWORK_TYPES_SUPPORTED,
    OID_802_11_NETWORK_TYPE_IN_USE, OID_802_11_RSSI, OID_802_11_SUPPORTED_RATES, OID_802_11_CONFIGURATION,
    OID_802_11_POWER_MODE, OID_802_11_BSSID_LIST, OID_802_11_STATISTICS,
    OID_PNP_CAPABILITIES, OID_PNP_SET_POWER, OID_PNP_QUERY_POWER, OID_PNP_ENABLE_WAKE_UP
};
/* NDIS_PNP_CAPABILITIES: flags, and the deepest sleep from which a magic
 * packet, a pattern or a change of the link can wake the computer. All 0
 * ("unspecified"): none can */
static const uint8_t no_wake_up[16];
static const char vendor_text[] = "Atheros AR9285 Wi-Fi NET98";

/* NDIS_802_11_CONFIGURATION, 32 bytes */
static void put_config(uint8_t *p, unsigned bintval, unsigned mhz)
{
    memset(p, 0, 32);
    put32(p, 32);
    put32(p + 4, bintval);
    put32(p + 12, mhz * 1000);          /* DSConfig, kHz */
    put32(p + 16, 16);                  /* FHConfig.Length */
}

/* NDIS_802_11_BSSID_LIST_EX from net80211's scan results
 * (IEEE80211_IOC_SCAN_RESULTS): what the last scans heard. net80211 drops
 * an access point that two scans in a row did not hear */
static uint32_t bssid_list(struct wifi *w, uint8_t *out, uint32_t len, uint32_t *written, uint32_t *needed)
{
    const struct ieee80211req_scan_result *sr;
    uint32_t total = 4, count = 0, off = 4;

    scan_read(w);
    for (sr = scan_next(NULL); sr != NULL; sr = scan_next(sr))
        total += (116 + 12 + sr->isr_ie_len + 3u) & ~3u;
    if (len < total) {
        *needed = total;
        return ST_BUFFER_TOO_SHORT;
    }
    for (sr = scan_next(NULL); sr != NULL; sr = scan_next(sr)) {
        uint8_t *e = out + off;
        uint32_t elen = (116 + 12 + sr->isr_ie_len + 3u) & ~3u;
        unsigned slen = sr->isr_ssid_len > 32 ? 32 : sr->isr_ssid_len;
        int k;

        memset(e, 0, elen);
        put32(e, elen);
        memcpy(e + 4, sr->isr_bssid, 6);
        put32(e + 12, slen);
        memcpy(e + 16, sr_ssid(sr), slen);
        put32(e + 48, (sr->isr_capinfo & IEEE80211_CAPINFO_PRIVACY) ? 1 : 0);
        put32(e + 52, (uint32_t)(sr->isr_noise + sr->isr_rssi));    /* Rssi, dBm */
        put32(e + 56, TYPE_OFDM24);
        put_config(e + 60, sr->isr_intval, sr->isr_freq);
        put32(e + 92, (sr->isr_capinfo & IEEE80211_CAPINFO_ESS) ? 1 : 0);   /* infrastructure, or ad hoc */
        for (k = 0; k < sr->isr_nrates && k < 16; k++)
            e[96 + k] = sr->isr_rates[k] & IEEE80211_RATE_VAL;
        put32(e + 112, 12u + sr->isr_ie_len);
        /* the fixed part of the beacon: its clock is not kept by net80211 */
        put16(e + 124, sr->isr_intval);
        put16(e + 126, sr->isr_capinfo);
        memcpy(e + 128, sr_ies(sr), sr->isr_ie_len);
        off += elen;
        count++;
    }
    put32(out, count);
    *written = off;
    return ST_SUCCESS;
}

uint32_t wifi_query(struct wifi *w, uint32_t oid, void *buf, uint32_t len, uint32_t *written, uint32_t *needed)
{
    static uint8_t tmp[112];
    static struct wifi_stats st;
    const void *src = tmp;
    uint32_t n = 4, v = 0;
    int up = is_up(w);
    struct ieee80211_node *bss = w->vap->iv_bss;

    *written = 0;
    *needed = 0;
    memset(tmp, 0, sizeof(tmp));
    switch (oid) {
    case OID_GEN_XMIT_OK: case OID_GEN_RCV_OK: case OID_GEN_XMIT_ERROR: case OID_GEN_RCV_ERROR:
    case OID_GEN_RCV_NO_BUFFER: case OID_GEN_LINK_SPEED: case OID_802_11_RSSI: case OID_802_11_STATISTICS:
        wifi_get_stats(w, &st);
        break;
    }
    switch (oid) {
    case OID_GEN_SUPPORTED_LIST:        src = oids; n = sizeof(oids); break;
    case OID_GEN_HARDWARE_STATUS:       v = 0; break;                   /* ready */
    case OID_GEN_MEDIA_SUPPORTED:
    case OID_GEN_MEDIA_IN_USE:          v = 0; break;                   /* 802.3 */
    case OID_GEN_MAXIMUM_LOOKAHEAD:
    case OID_GEN_MAXIMUM_FRAME_SIZE:    v = FRAME_MAX - 14; break;
    case OID_GEN_CURRENT_LOOKAHEAD:     v = w->lookahead; break;
    case OID_GEN_LINK_SPEED:            v = (up && st.rate_kbps ? st.rate_kbps : 54000) * 10; break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE: v = FRAME_MAX * 64; break;
    case OID_GEN_RECEIVE_BUFFER_SPACE:  v = FRAME_MAX * 80; break;
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
    case OID_GEN_MAXIMUM_TOTAL_SIZE:    v = FRAME_MAX; break;
    case OID_GEN_VENDOR_ID:             v = w->mac[0] | w->mac[1] << 8 | w->mac[2] << 16; break;
    case OID_GEN_VENDOR_DESCRIPTION:    src = vendor_text; n = sizeof(vendor_text); break;
    case OID_GEN_CURRENT_PACKET_FILTER: v = w->filter; break;
    case OID_GEN_DRIVER_VERSION:        put16(tmp, 0x0500); n = 2; break;
    case OID_GEN_VENDOR_DRIVER_VERSION: v = 0x00000003; break;
    case OID_GEN_MAC_OPTIONS:           v = 0x00000001 | 0x00000004 | 0x00000008; break;
                                        /* copy lookahead data, transfers do not pend, no loopback */
    case OID_GEN_MEDIA_CONNECT_STATUS:  v = up ? 0 : 1; break;
    case OID_GEN_MAXIMUM_SEND_PACKETS:  v = 1; break;
    case OID_GEN_XMIT_OK:               v = st.tx_ok; break;
    case OID_GEN_RCV_OK:                v = st.rx_data; break;
    case OID_GEN_XMIT_ERROR:            v = st.tx_failed; break;
    case OID_GEN_RCV_ERROR:             v = st.rx_crypt_err; break;
    case OID_GEN_RCV_NO_BUFFER:         v = st.rx_restarts; break;
    case OID_802_3_RCV_ERROR_ALIGNMENT:
    case OID_802_3_XMIT_ONE_COLLISION:
    case OID_802_3_XMIT_MORE_COLLISIONS: v = 0; break;
    case OID_802_3_PERMANENT_ADDRESS:
    case OID_802_3_CURRENT_ADDRESS:     src = w->mac; n = 6; break;
    case OID_802_3_MULTICAST_LIST:      src = w->mcast; n = w->n_mcast * 6; break;
    case OID_802_3_MAXIMUM_LIST_SIZE:   v = NMCAST; break;

    case OID_802_11_BSSID:
        if (!up)
            return ST_ADAPTER_NOT_READY;
        src = bss->ni_bssid;
        n = 6;
        break;
    case OID_802_11_SSID:               /* NDIS_802_11_SSID: length, 32 bytes */
        if (up) {
            put32(tmp, bss->ni_esslen);
            memcpy(tmp + 4, bss->ni_essid, bss->ni_esslen);
        }
        n = 36;
        break;
    case OID_802_11_RSSI:               v = (uint32_t)(up ? st.rssi_dbm : -100); break;
    case OID_802_11_INFRASTRUCTURE_MODE: v = w->infra_mode; break;
    case OID_802_11_AUTHENTICATION_MODE: v = w->auth_mode; break;
    case OID_802_11_ENCRYPTION_STATUS:
        v = w->enc_status;
        if ((v == ENC_AES || v == ENC_TKIP) && !w->have_pairwise)
            v++;                        /* ..._NO_KEY ("key absent") */
        else if (v == ENC_WEP && !w->wep[w->wep_tx].len)
            v = ENC_WEP_NO_KEY;
        break;
    case OID_802_11_NETWORK_TYPE_IN_USE: v = TYPE_OFDM24; break;
    case OID_802_11_NETWORK_TYPES_SUPPORTED:
        put32(tmp, 2);
        put32(tmp + 4, 1);              /* 802.11b */
        put32(tmp + 8, TYPE_OFDM24);
        n = 12;
        break;
    case OID_802_11_POWER_MODE:         v = 0; break;                   /* always awake */
    case OID_802_11_SUPPORTED_RATES: {
        static const uint8_t r[8] = { 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x18, 0x30, 0x6c };
        src = r;
        n = 8;
        break;
    }
    case OID_802_11_CONFIGURATION:
        put_config(tmp, up ? bss->ni_intval : 100, w->ic->ic_curchan != NULL ? w->ic->ic_curchan->ic_freq : 2412);
        n = 32;
        break;
    case OID_802_11_STATISTICS: {
        /* NDIS_802_11_STATISTICS as of XP SP2: the length, then 24 counters
         * of 64 bits. Network Tray logs the ones that change. */
        const struct ieee80211_stats *is = &w->vap->iv_stats;
        struct chip_stats cs;
        uint8_t *o = buf;

        chip_get_stats(w->chip, &cs);
        n = 8 + 24 * 8;
        if (len < n) {
            *needed = n;
            return ST_BUFFER_TOO_SHORT;
        }
        memset(o, 0, n);
        put32(o, n);
        put32(o + 8 + 8 * 0, st.tx_ok);                 /* TransmittedFragmentCount */
        put32(o + 8 + 8 * 2, st.tx_failed);             /* FailedCount */
        put32(o + 8 + 8 * 3, st.tx_retries);            /* RetryCount */
        put32(o + 8 + 8 * 7, st.tx_failed);             /* ACKFailureCount */
        put32(o + 8 + 8 * 9, st.rx_data);               /* ReceivedFragmentCount */
        put32(o + 8 + 8 * 11, cs.rx_crc_err);   /* FCSErrorCount */
        put32(o + 8 + 8 * 13, is->is_rx_tkipicv);       /* TKIPICVErrors */
        put32(o + 8 + 8 * 14, is->is_rx_tkipmic + cs.rx_bad_mic);   /* TKIPCounterMeasuresInvoked: here, Michael failures */
        put32(o + 8 + 8 * 15, is->is_rx_tkipreplay);    /* TKIPReplays */
        put32(o + 8 + 8 * 17, is->is_rx_ccmpreplay);    /* CCMPReplays */
        put32(o + 8 + 8 * 18, is->is_rx_ccmpmic + cs.rx_bad_crypt);   /* CCMPDecryptErrors */
        *written = n;
        return ST_SUCCESS;
    }
    case OID_802_11_ASSOCIATION_INFORMATION: {
        /* NDIS_802_11_ASSOCIATION_INFORMATION, then the elements of the
         * request and of the answer */
        uint8_t *o = buf;

        n = 40u + w->req_ie_len + w->resp_ie_len;
        if (len < n) {
            *needed = n;
            return ST_BUFFER_TOO_SHORT;
        }
        memset(o, 0, 40);
        put32(o, 40);
        put16(o + 4, 3);                /* request: capabilities and listen interval */
        put16(o + 6, w->req_cap);
        put16(o + 8, w->req_lintval);
        put32(o + 16, w->req_ie_len);
        put32(o + 20, 40);
        put16(o + 24, 7);               /* answer: capabilities, status, association id */
        put16(o + 26, w->resp_cap);
        put16(o + 28, w->resp_status);
        put16(o + 30, w->resp_aid);
        put32(o + 32, w->resp_ie_len);
        put32(o + 36, 40u + w->req_ie_len);
        memcpy(o + 40, w->req_ies, w->req_ie_len);
        memcpy(o + 40 + w->req_ie_len, w->resp_ies, w->resp_ie_len);
        *written = n;
        return ST_SUCCESS;
    }
    case OID_802_11_BSSID_LIST:
        return bssid_list(w, buf, len, written, needed);
    case OID_PNP_CAPABILITIES:          src = no_wake_up; n = sizeof(no_wake_up); break;
    case OID_PNP_QUERY_POWER:           n = 0; break;                   /* "may I be put to sleep?" Yes */
    case OID_PNP_ENABLE_WAKE_UP:        v = 0; break;
    default:
        return ST_NOT_SUPPORTED;
    }
    if (src == tmp && n == 4 && oid != OID_802_11_SSID)
        put32(tmp, v);
    if (len < n) {
        *needed = n;
        return ST_BUFFER_TOO_SHORT;
    }
    memcpy(buf, src, n);
    *written = n;
    return ST_SUCCESS;
}

/* the interface's flags follow Windows' packet filter (promiscuous, all
 * multicast), and the driver sets the chip's filter from them, as after
 * "ifconfig wlan0 promisc" */
static void apply_filter(struct wifi *w)
{
    static struct ifreq ifr;
    struct ifnet *ifp = w->vap->iv_ifp;
    int flags = ifp->if_flags & ~(IFF_PROMISC | IFF_ALLMULTI);

    /* Asleep the interface is stopped but still marked "up", and this
     * request would start it, behind the back of the driver's resume. The
     * filter is kept, and set when the driver wakes */
    if (w->asleep)
        return;
    if (w->filter & 0x00000020)             /* NDIS_PACKET_TYPE_PROMISCUOUS */
        flags |= IFF_PROMISC;
    if (w->filter & 0x00000004)             /* NDIS_PACKET_TYPE_ALL_MULTICAST */
        flags |= IFF_ALLMULTI;
    if (flags == ifp->if_flags)
        return;
    ifp->if_flags = flags;
    memset(&ifr, 0, sizeof(ifr));
    strlcpy(ifr.ifr_name, ifp->if_xname, sizeof(ifr.ifr_name));
    wlan_ioctl(w->vap, SIOCSIFFLAGS, &ifr);
}

/* the interface's list of multicast addresses, then what FreeBSD does after
 * a change of it: the driver works out the chip's filter again (not
 * asleep: that writes to the chip; the list is set when the driver wakes) */
static void apply_mcast(struct wifi *w)
{
    static struct ifreq ifr;

    if (w->asleep)
        return;
    bsd_if_setmulti(w->vap->iv_ifp, (const uint8_t (*)[6])w->mcast, (int)w->n_mcast);
    memset(&ifr, 0, sizeof(ifr));
    strlcpy(ifr.ifr_name, w->vap->iv_ifp->if_xname, sizeof(ifr.ifr_name));
    wlan_ioctl(w->vap, SIOCADDMULTI, &ifr);
}

/* A TKIP key cannot go through IEEE80211_IOC_WPAKEY as the others do: in
 * the imported FreeBSD (commit 493c847), net80211/ieee80211_crypto.h's
 * ieee80211_crypto_set_key_txmic_data() and ..._rxmic_data() clear the
 * first eight bytes of the key itself, not of the Michael key they are
 * about to set, and ieee80211_ioctl_setkey() calls them after it has put
 * the key in: every TKIP key set by ioctl has its first half zeroed. This
 * is that function's work for a TKIP key, with the same calls in the order
 * that survives: the Michael keys first, the key last. */
static int set_tkip_key(struct wifi *w, const struct ieee80211req_key *ik)
{
    struct ieee80211vap *vap = w->vap;
    struct ieee80211_node *ni = NULL;
    struct ieee80211_key *wk;
    uint8_t keydata[sizeof(ik->ik_keydata)];
    int error = 0, i;

    memcpy(keydata, ik->ik_keydata, sizeof(keydata));
    if (ik->ik_keyix == IEEE80211_KEYIX_NONE) {
        ni = ieee80211_ref_node(vap->iv_bss);
        if (!IEEE80211_ADDR_EQ(ik->ik_macaddr, ni->ni_bssid)) {
            ieee80211_free_node(ni);
            return EADDRNOTAVAIL;
        }
        wk = &ni->ni_ucastkey;
    } else {
        wk = &vap->iv_nw_keys[ik->ik_keyix];
        if (wk->wk_keyix == IEEE80211_KEYIX_NONE)
            wk->wk_keyix = ik->ik_keyix;
    }
    ieee80211_key_update_begin(vap);
    if (ieee80211_crypto_newkey(vap, IEEE80211_CIPHER_TKIP, ik->ik_flags, wk)) {
        for (i = 0; i < IEEE80211_TID_SIZE; i++)
            wk->wk_keyrsc[i] = ik->ik_keyrsc;
        wk->wk_keytsc = 0;
        memset(wk->wk_key, 0, sizeof(wk->wk_key));
        ieee80211_crypto_set_key_txmic_data(wk, keydata + 16, IEEE80211_IOCTL_TX_MICBUF_SIZE);
        ieee80211_crypto_set_key_rxmic_data(wk, keydata + 16 + IEEE80211_IOCTL_TX_MICBUF_SIZE,
            IEEE80211_IOCTL_RX_MICBUF_SIZE);
        ieee80211_crypto_set_key_data(wk, keydata, 16);
        IEEE80211_ADDR_COPY(wk->wk_macaddr, ni != NULL ? ni->ni_macaddr : ik->ik_macaddr);
        if (!ieee80211_crypto_setkey(vap, wk))
            error = EIO;
    } else
        error = ENXIO;
    ieee80211_key_update_end(vap);
    if (ni != NULL)
        ieee80211_free_node(ni);
    memset(keydata, 0, sizeof(keydata));
    bsd_run_pending();
    return error;
}

/* NDIS_802_11_KEY: length, index, key length, BSSID, RSC at 24, key at 32 */
static uint32_t add_key(struct wifi *w, const uint8_t *b, uint32_t len)
{
    static struct ieee80211req_key ik;
    uint32_t idx, klen;
    int i, error;

    if (len < 32)
        return ST_INVALID_LENGTH;
    idx = get32(b + 4);
    klen = get32(b + 8);
    if ((klen != 16 && klen != 32) || len < 32 + klen)
        return ST_INVALID_DATA;
    if (!w->running || w->vap->iv_bss == NULL)
        return ST_INVALID_DATA;
    memset(&ik, 0, sizeof(ik));
    ik.ik_keylen = (uint8_t)klen;
    memcpy(ik.ik_keydata, b + 32, 16);
    if (klen == 32) {
        /* TKIP. NDIS: the key, then the key of the Michael check for what
         * we send (16-23), then for what we receive (24-31); that is how
         * Network Tray and wpa_supplicant's NDIS driver fill it (both swap
         * the two halves of the handshake's key). net80211
         * (ieee80211_ioctl_setkey) has the same order. */
        ik.ik_type = IEEE80211_CIPHER_TKIP;
        memcpy(ik.ik_keydata + 16, b + 32 + 16, 8);
        memcpy(ik.ik_keydata + 24, b + 32 + 24, 8);
    } else
        ik.ik_type = IEEE80211_CIPHER_AES_CCM;
    if (idx & 0x20000000u)              /* the packet number the key is at: six bytes, lowest first */
        for (i = 5; i >= 0; i--)
            ik.ik_keyrsc = ik.ik_keyrsc << 8 | b[24 + i];
    if (idx & 0x40000000u) {            /* the pairwise key: for the access point's address */
        if (idx & 0xff)
            return ST_INVALID_DATA;
        ik.ik_keyix = IEEE80211_KEYIX_NONE;
        ik.ik_flags = IEEE80211_KEY_XMIT | IEEE80211_KEY_RECV;
        memcpy(ik.ik_macaddr, b + 12, 6);
    } else {                            /* a group key: by its number, to receive with */
        if ((idx & 0xff) > 3)
            return ST_INVALID_DATA;
        ik.ik_keyix = (uint16_t)(idx & 0xff);
        ik.ik_flags = IEEE80211_KEY_RECV | IEEE80211_KEY_GROUP;
        memcpy(ik.ik_macaddr, w->vap->iv_bss->ni_bssid, 6);
    }
    if (ik.ik_type == IEEE80211_CIPHER_TKIP)
        error = set_tkip_key(w, &ik);
    else
        error = set80211(w, IEEE80211_IOC_WPAKEY, 0, &ik, sizeof(ik));
    memset(&ik, 0, sizeof(ik));
    if (error != 0)
        return ST_INVALID_DATA;
    if (idx & 0x40000000u)
        w->have_pairwise = 1;
    return ST_SUCCESS;
}

uint32_t wifi_set(struct wifi *w, uint32_t oid, const void *buf, uint32_t len, uint32_t *read, uint32_t *needed)
{
    static struct ieee80211req_del_key dk;
    const uint8_t *b = buf;
    uint32_t v = len >= 4 ? get32(b) : 0, idx, klen;
    int i;

    *read = len;
    *needed = 0;
    switch (oid) {
    case OID_GEN_CURRENT_PACKET_FILTER:
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_802_11_INFRASTRUCTURE_MODE:
    case OID_802_11_AUTHENTICATION_MODE:
    case OID_802_11_ENCRYPTION_STATUS:
    case OID_802_11_REMOVE_WEP:
    case OID_PNP_SET_POWER:
    case OID_PNP_ENABLE_WAKE_UP:
        if (len < 4) {
            *needed = 4;
            return ST_INVALID_LENGTH;
        }
        break;
    }
    switch (oid) {
    case OID_PNP_ENABLE_WAKE_UP:
        return v == 0 ? ST_SUCCESS : ST_NOT_SUPPORTED;  /* nothing wakes the computer */
    case OID_PNP_SET_POWER:
        if (v < POWER_D0 || v > POWER_D3)
            return ST_INVALID_DATA;
        if (v == POWER_D0)
            wake_now(w);
        else
            sleep_now(w);
        return ST_SUCCESS;
    case OID_GEN_CURRENT_PACKET_FILTER:
        w->filter = v;
        apply_filter(w);
        return ST_SUCCESS;
    case OID_GEN_CURRENT_LOOKAHEAD:     w->lookahead = v; return ST_SUCCESS;
    case OID_802_3_MULTICAST_LIST:
        if (len % 6)
            return ST_INVALID_LENGTH;
        if (len > sizeof(w->mcast))
            return ST_MULTICAST_FULL;
        memcpy(w->mcast, b, len);
        w->n_mcast = len / 6;
        apply_mcast(w);
        return ST_SUCCESS;

    case OID_802_11_BSSID_LIST_SCAN:
        scan_start(w);
        return ST_SUCCESS;
    case OID_802_11_SSID:
        if (len < 4 || v > 32 || len < 4 + v)
            return ST_INVALID_DATA;
        connect(w, b + 4, v);
        return ST_SUCCESS;
    case OID_802_11_DISASSOCIATE:
        leave(w);
        w->want = 0;
        w->jstate = J_NONE;
        return ST_SUCCESS;
    case OID_802_11_INFRASTRUCTURE_MODE:
        if (v != 1)
            return ST_INVALID_DATA;     /* no ad hoc networks */
        w->infra_mode = v;
        /* as the 802.11 OIDs define it: all keys go */
        memset(w->wep, 0, sizeof(w->wep));
        if (w->running) {
            for (i = 0; i < 4; i++)
                set80211(w, IEEE80211_IOC_WEPKEY, i, NULL, 0);
            if (w->have_pairwise) {
                memset(&dk, 0, sizeof(dk));
                dk.idk_keyix = (uint8_t)IEEE80211_KEYIX_NONE;
                memcpy(dk.idk_macaddr, w->vap->iv_bss->ni_bssid, 6);
                set80211(w, IEEE80211_IOC_DELKEY, 0, &dk, sizeof(dk));
            }
        }
        w->have_pairwise = 0;
        return ST_SUCCESS;
    case OID_802_11_AUTHENTICATION_MODE:
        /* open, WPA and WPA2 with a pre-shared key. Not: shared-key WEP,
         * 802.1X (Network Tray has no supplicant for it) */
        if (v != AUTH_OPEN && v != AUTH_AUTO && v != AUTH_WPAPSK && v != AUTH_WPA2PSK)
            return ST_INVALID_DATA;
        w->auth_mode = v;
        return ST_SUCCESS;
    case OID_802_11_ENCRYPTION_STATUS:
        if (v != ENC_WEP && v != ENC_DISABLED && v != ENC_TKIP && v != ENC_AES)
            return ST_INVALID_DATA;
        w->enc_status = v;
        return ST_SUCCESS;
    case OID_802_11_ADD_WEP:            /* NDIS_802_11_WEP: length, index, key length, key */
        if (len < 12)
            return ST_INVALID_LENGTH;
        idx = get32(b + 4);
        klen = get32(b + 8);
        if ((idx & 0xff) > 3 || (klen != 5 && klen != 13) || len < 12 + klen)
            return ST_INVALID_DATA;
        w->wep[idx & 0xff].len = (uint8_t)klen;
        memcpy(w->wep[idx & 0xff].key, b + 12, klen);
        if (idx & 0x80000000u)
            w->wep_tx = (uint8_t)(idx & 0xff);
        /* to net80211 now if the network is in use, else when it is joined */
        if (w->running && w->cfg_wpa == 0 && w->cfg_privacy == 1) {
            set80211(w, IEEE80211_IOC_WEPKEY, (int)(idx & 0xff), b + 12, klen);
            if (idx & 0x80000000u)
                set80211(w, IEEE80211_IOC_WEPTXKEY, w->wep_tx, NULL, 0);
        }
        return ST_SUCCESS;
    case OID_802_11_REMOVE_WEP:
        if ((v & 0xff) > 3)
            return ST_INVALID_DATA;
        w->wep[v & 0xff].len = 0;
        if (w->running)
            set80211(w, IEEE80211_IOC_WEPKEY, (int)(v & 0xff), NULL, 0);
        return ST_SUCCESS;
    case OID_802_11_ADD_KEY:
        return add_key(w, b, len);
    case OID_802_11_REMOVE_KEY:         /* NDIS_802_11_REMOVE_KEY: length, index, BSSID */
        if (len < 8)
            return ST_INVALID_LENGTH;
        idx = get32(b + 4);
        if (!w->running)
            return ST_SUCCESS;
        memset(&dk, 0, sizeof(dk));
        if (idx & 0x40000000u) {
            dk.idk_keyix = (uint8_t)IEEE80211_KEYIX_NONE;
            memcpy(dk.idk_macaddr, w->vap->iv_bss->ni_bssid, 6);
            w->have_pairwise = 0;
        } else if ((idx & 0xff) <= 3)
            dk.idk_keyix = (uint8_t)(idx & 0xff);
        else
            return ST_INVALID_DATA;
        set80211(w, IEEE80211_IOC_DELKEY, 0, &dk, sizeof(dk));
        return ST_SUCCESS;
    case OID_802_11_PMKID:              /* no cache of earlier handshakes */
    case OID_802_11_POWER_MODE:         /* always awake */
    case OID_802_11_RELOAD_DEFAULTS:
        return ST_SUCCESS;
    }
    *read = 0;
    return ST_INVALID_OID;
}
