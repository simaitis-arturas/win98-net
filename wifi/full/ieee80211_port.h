/* ieee80211_port.h - what ieee80211_port.c offers besides
 * net80211/ieee80211_freebsd.h's functions (after net80211/ieee80211_var.h) */
#ifndef IEEE80211_PORT_H
#define IEEE80211_PORT_H
#include "wlan_hooks.h"    /* bsd_wlan_event(), which ieee80211_port.c calls */

/* makes an interface (a "vap") on the card, as FreeBSD's
 * "ifconfig wlan0 create wlandev ath0 wlanmode sta" does. flags:
 * IEEE80211_CLONE_*; macaddr NULL: the card's own. NULL if it cannot.
 * ieee80211_vap_destroy() removes it. */
struct ieee80211vap *bsd_wlan_create(struct ieee80211com *ic, enum ieee80211_opmode opmode,
    int flags, const uint8_t *macaddr);

#endif
