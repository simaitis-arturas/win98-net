/* iphlp.h - the few Windows 98 iphlpapi.dll calls NetTray needs, loaded at
 * run time (the DLL is optional on Win98) */
#ifndef WT_IPHLP_H
#define WT_IPHLP_H

#include <windows.h>

/* once, before any thread uses the others */
void iph_init(void);

/* The adapter with this MAC (or, when mac is all zero, whose description
 * contains desc_part): fills ip ("" when it has none) and returns its
 * index, or -1. */
long iph_find(const unsigned char mac[6], const char *desc_part, char ip[16]);

/* DHCP for one adapter: release and/or renew; returns the last result
 * (0 = success, -1 = iphlpapi missing / adapter not found) */
long iph_dhcp(long index, int release, int renew);

#endif
