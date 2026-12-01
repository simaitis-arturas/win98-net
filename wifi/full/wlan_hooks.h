/* wlan_hooks.h - the Wi-Fi driver's own two additions to the hooks of the
 * FreeBSD layer (../../bsd/bsd_hooks.h). Plain C types only. */
#ifndef WLAN_HOOKS_H
#define WLAN_HOOKS_H
#include "bsd_hooks.h"

/* ---- supplied by the system's side (wifi_full.c; a test has its own) */
/* a message net80211 would send to the routing socket: what is one of
 * RTM_IEEE80211_* (net80211/ieee80211_freebsd.h), data its structure (or
 * NULL). Scan done, associated, Michael MIC failure, replay ... */
void bsd_wlan_event(void *os, int what, const void *data, size_t len);

/* ---- called by the system's side */
/* once, before anything else: registers the ciphers, the scanner, the rate
 * control and authenticator modules, as the kernel's loader would have
 * (bsd/bsd_init.c) */
void bsd_net80211_init(void);

#endif
