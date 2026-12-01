/* wlan.h - net80211's station interface on a card (FreeBSD: "ifconfig wlan0
 * create wlandev ath0", "ifconfig wlan0 up", ioctl(2)) and the time, the
 * same for every card's driver. The calls must come one at a time, with
 * chip.h's. */
#ifndef WLAN_H
#define WLAN_H

struct ieee80211com;
struct ieee80211vap;

/* The time: ms milliseconds have passed since the last call (10 to 100 is
 * a good interval). Runs the timers that are due and what they queue. */
void wlan_tick(unsigned ms);

/* ic: chip.h's chip_ic(). NULL: it cannot */
struct ieee80211vap *wlan_create(struct ieee80211com *ic);
void wlan_destroy(struct ieee80211vap *vap);
/* up 1: the interface starts (and scans, if it is told to roam by itself);
 * 0: it stops. Returns an errno */
int wlan_updown(struct ieee80211vap *vap, int up);
/* a request as FreeBSD's ioctl(2) on the interface takes it: cmd is
 * SIOCG80211/SIOCS80211 with a struct ieee80211req, and the others of
 * net80211/ieee80211_ioctl.c; pointers in the request are the caller's own
 * memory. Returns an errno */
int wlan_ioctl(struct ieee80211vap *vap, unsigned long cmd, void *data);
/* an Ethernet frame to send (copied). Returns an errno */
int wlan_send(struct ieee80211vap *vap, const void *frame, unsigned len);

#endif
