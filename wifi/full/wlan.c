/* wlan.c - see wlan.h */
#include "opt_wlan.h"

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/errno.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/mbuf.h>

#include <net/if.h>
#include <net/if_var.h>
#include <net/if_media.h>
#include <net/ethernet.h>

#include <net80211/ieee80211_var.h>

#include "ieee80211_port.h"
#include "wlan.h"

void wlan_tick(unsigned ms)
{
    bsd_tick(ms);
    bsd_run_pending();
}

struct ieee80211vap *wlan_create(struct ieee80211com *ic)
{
    struct ieee80211vap *vap = bsd_wlan_create(ic, IEEE80211_M_STA, 0, NULL);

    /* The lost access point is noticed by net80211 counting beacons
     * (IEEE80211_FEXT_SWBMISS), not by the chip's beacon-miss interrupt:
     * that works the same with and without an interrupt line. The driver
     * then leaves the chip's beacon timers alone; the chip stays a station
     * (FreeBSD's own way to this flag, IEEE80211_CLONE_NOBEACONS, would
     * make it an access point). */
    if (vap != NULL)
        vap->iv_flags_ext |= IEEE80211_FEXT_SWBMISS;
    bsd_run_pending();
    return vap;
}

void wlan_destroy(struct ieee80211vap *vap)
{
    ieee80211_vap_destroy(vap);
    bsd_run_pending();
}

int wlan_ioctl(struct ieee80211vap *vap, unsigned long cmd, void *data)
{
    struct ifnet *ifp = vap->iv_ifp;
    int error = ifp->if_ioctl(ifp, cmd, data);

    bsd_run_pending();
    return error;
}

/* FreeBSD's if.c changes the flag, then tells the interface (SIOCSIFFLAGS) */
int wlan_updown(struct ieee80211vap *vap, int up)
{
    static struct ifreq ifr;
    struct ifnet *ifp = vap->iv_ifp;

    if (up)
        ifp->if_flags |= IFF_UP;
    else
        ifp->if_flags &= ~IFF_UP;
    memset(&ifr, 0, sizeof(ifr));
    strlcpy(ifr.ifr_name, ifp->if_xname, sizeof(ifr.ifr_name));
    ifr.ifr_flags = (short)(ifp->if_flags & 0xffff);
    ifr.ifr_flagshigh = (short)(ifp->if_flags >> 16);
    return wlan_ioctl(vap, SIOCSIFFLAGS, &ifr);
}

int wlan_send(struct ieee80211vap *vap, const void *frame, unsigned len)
{
    struct mbuf *m;
    int error;

    if (len < ETHER_HDR_LEN || len > MCLBYTES)
        return EMSGSIZE;
    m = m_gethdr(M_NOWAIT, MT_DATA);
    if (m == NULL)
        return ENOBUFS;
    memcpy(mtod(m, void *), frame, len);
    m->m_len = m->m_pkthdr.len = (int)len;
    error = bsd_ether_output(vap->iv_ifp, m);
    bsd_run_pending();
    return error;
}
