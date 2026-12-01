/* transport.h - how wifi.c reaches the wireless adapter (implemented by vxdio.c
 * on top of W98WIFI.VXD): OID requests, raw frame send, EAPOL receive. */
#ifndef WT_TRANSPORT_H
#define WT_TRANSPORT_H

#include <windows.h>

/* returns 0 if the kernel helper (W98WIFI.VXD) is loaded */
int tr_load(void);
/* status text shown when tr_load fails */
extern const char *transport_missing_text;

/* find and open the wireless adapter (answers OID_802_11_SSID); fills its name
 * (the Class\Net key, e.g. "0003") and MAC. preferred: a Class\Net key to try
 * first, or NULL / "" to detect automatically; when it does not work the
 * others are tried, so compare name with preferred to see which was used. */
int tr_find_wireless(const char *preferred, char *name, int name_len, unsigned char mac[6]);

/* the network adapters Windows knows (HKLM\...\Class\Net) */
typedef struct {
    char key[16];           /* Class\Net key name */
    char desc[128];         /* DriverDesc */
    int looks_wireless;     /* the name suggests Wi-Fi */
} tr_adapter;
int tr_list_adapters(tr_adapter *out, int max);
/* DriverDesc of a Class\Net key ("" if unknown) */
void tr_adapter_desc(const char *key, char *desc, int len);

typedef struct tr_handle tr_handle;
tr_handle *tr_open(const char *name);
void tr_close(tr_handle *h);

/* OID request; len in/out. Returns 0 on success. */
int tr_oid_get(tr_handle *h, DWORD oid, void *buf, DWORD *len);
int tr_oid_set(tr_handle *h, DWORD oid, const void *buf, DWORD len);

int tr_send(tr_handle *h, const void *frame, DWORD len);

/* the wired adapter (Atheros AR813x, real-mode NDIS2 driver): its link, read
 * from the PHY by W98WIFI.VXD. Returns 0 on success. */
typedef struct {
    int found;              /* the chip was found and mapped */
    int link;               /* 1 cable connected, 0 not, -1 PHY did not answer */
    int speed;              /* 10 / 100 / 1000 Mbit/s, 0 unknown */
    int full;               /* full duplex */
    unsigned long id;       /* PCI vendor | device << 16 */
    unsigned char mac[6];   /* the address the driver uses (all zero if unknown) */
} tr_eth_state;
int tr_eth(tr_eth_state *s);

/* the same chip while L1C98.SYS drives it: registers read without touching
 * the PHY (v: 1480h, 1410h, 140Ch, 1418h). 0 = read, 1 = no chip, -1 = failed */
int tr_eth_regs(unsigned long v[4]);

/* diagnostics: read resident system memory (>= 0xC0000000) */
int tr_peek(DWORD addr, void *buf, DWORD len);

/* prepare a handle for receiving EAPOL (ethertype 0x888E) frames */
int tr_capture_eapol(tr_handle *h);
/* receive one waiting frame (polling): calls cb, returns 0; 1 = nothing waiting, -1 = error */
typedef void (*tr_frame_cb)(const unsigned char *frame, DWORD len, void *ctx);
int tr_receive(tr_handle *h, tr_frame_cb cb, void *ctx);

#endif
