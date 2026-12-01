/* bsd_init.c - what FreeBSD's loader does when the kernel starts: the
 * SYSINITs, the modules' load events and the linker sets of the imported
 * files. Each of those leaves a global (see bsd_compat.h); here they are
 * named, one by one, in the order a kernel with all of this compiled in
 * runs them: SI_SUB_DRIVERS/SI_ORDER_FIRST (net80211's own and its policy
 * modules), then SI_ORDER_MIDDLE (the driver's).
 *
 * full/build.sh compares this file's list with what the imported objects
 * really define: an import that adds a module or a set entry fails the
 * build until it is named here. */
#include "bsd_compat.h"
#include "wlan_hooks.h"

/* SYSINIT(uniq, ...) */
#define SYSINITS(X) \
    X(wlan_phy)     /* ieee80211_phy.c: the rate tables */ \
    X(wlan_ht)      /* ieee80211_ht.c: the A-MPDU timers in ticks */ \
    X(wlan_vht)     /* ieee80211_vht.c */ \
    X(wlan_auth)    /* ieee80211_proto.c: the open and shared-key authenticators */

/* TEXT_SET(set, function): the linker sets, in the order of their files */
#define SET_crypto_set(X)   X(crypto_set, wep_modevent) X(crypto_set, tkip_modevent) \
                            X(crypto_set, ccmp_modevent) X(crypto_set, ccmp_256_modevent)
#define SET_scanner_set(X)  X(scanner_set, sta_modevent) X(scanner_set, ibss_modevent) \
                            X(scanner_set, ahdemo_modevent) X(scanner_set, ap_modevent)
#define SET_ratectl_set(X)  X(ratectl_set, IEEE80211_RATECTL_NONE_modevent) \
                            X(ratectl_set, IEEE80211_RATECTL_AMRR_modevent)
#define SET_auth_set(X)     X(auth_set, x8021x_modevent) X(auth_set, wpa_modevent)
#define SET_getset(X)       X(ieee80211_ioctl_getset, dummy_ioctl_get)
#define SET_setset(X)       X(ieee80211_ioctl_setset, dummy_ioctl_set)

/* DECLARE_MODULE(name, ...): each one's handler walks its policy's set */
#define MODULES(X) \
    X(wlan_wep) X(wlan_tkip) X(wlan_ccmp)   /* ciphers (none is built into ieee80211_crypto.c) */ \
    X(wlan_xauth)                           /* 802.1X and WPA: the supplicant is outside */ \
    X(wlan_sta)                             /* the scanners */ \
    X(wlan_ratectl_none) X(wlan_amrr)       /* rate control for drivers without their own */ \
    X(ath_rate) X(ath_dfs) X(if_ath)        /* the driver's: they only say hello */

#define DECL_SYSINIT(u)     void bsd_sysinit_##u(void);
#define DECL_ENTRY(set, f)  extern const void * const bsd_set_##set##_sym_##f;
#define DECL_MODULE(m)      extern moduledata_t * const bsd_module_##m;
SYSINITS(DECL_SYSINIT)
SET_crypto_set(DECL_ENTRY)
SET_scanner_set(DECL_ENTRY)
SET_ratectl_set(DECL_ENTRY)
SET_auth_set(DECL_ENTRY)
SET_getset(DECL_ENTRY)
SET_setset(DECL_ENTRY)
MODULES(DECL_MODULE)

/* the sets as SET_FOREACH() walks them: NULL at the end */
#define COUNT_ENTRY(set, f) + 1
void *bsd_setlist_crypto_set[1 SET_crypto_set(COUNT_ENTRY)];
void *bsd_setlist_scanner_set[1 SET_scanner_set(COUNT_ENTRY)];
void *bsd_setlist_ratectl_set[1 SET_ratectl_set(COUNT_ENTRY)];
void *bsd_setlist_auth_set[1 SET_auth_set(COUNT_ENTRY)];
void *bsd_setlist_ieee80211_ioctl_getset[1 SET_getset(COUNT_ENTRY)];
void *bsd_setlist_ieee80211_ioctl_setset[1 SET_setset(COUNT_ENTRY)];

void bsd_net80211_init(void)
{
    static int done;
    int n;

    if (done)
        return;
    done = 1;

#define FILL_ENTRY(set, f)  bsd_setlist_##set[n++] = (void *)(uintptr_t)bsd_set_##set##_sym_##f;
    n = 0; SET_crypto_set(FILL_ENTRY)
    n = 0; SET_scanner_set(FILL_ENTRY)
    n = 0; SET_ratectl_set(FILL_ENTRY)
    n = 0; SET_auth_set(FILL_ENTRY)
    n = 0; SET_getset(FILL_ENTRY)
    n = 0; SET_setset(FILL_ENTRY)
    (void)n;

#define RUN_SYSINIT(u)      bsd_sysinit_##u();
    SYSINITS(RUN_SYSINIT)

#define LOAD_MODULE(m) \
    if (bsd_module_##m->evhand(NULL, MOD_LOAD, bsd_module_##m->priv) != 0) \
        bsd_panic("module %s did not load", bsd_module_##m->name);
    MODULES(LOAD_MODULE)
}
