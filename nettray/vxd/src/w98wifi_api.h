/* w98wifi_api.h - DeviceIoControl interface of W98WIFI.VXD (shared with the app) */
#ifndef W98WIFI_API_H
#define W98WIFI_API_H

#define W98WIFI_VERSION         4

#define W98WIFI_IOCTL_INFO        0x101 /* out: W98WIFI_INFO */
#define W98WIFI_IOCTL_OPEN        0x102 /* in: adapter key name ("0002"), out: DWORD status */
#define W98WIFI_IOCTL_OID         0x103 /* in: W98WIFI_OID_IN + data, out: W98WIFI_OID_OUT + data */
#define W98WIFI_IOCTL_OID_RESULT  0x104 /* in: DWORD slot, out: W98WIFI_OID_OUT + data */
#define W98WIFI_IOCTL_SEND        0x105 /* in: Ethernet frame, out: DWORD status */
#define W98WIFI_IOCTL_RECV        0x106 /* out: next queued EAPOL frame (0 bytes = none) */
#define W98WIFI_IOCTL_CLOSE       0x107
#define W98WIFI_IOCTL_OID_ABANDON 0x108 /* in: DWORD slot - result no longer wanted */
#define W98WIFI_IOCTL_PEEK        0x109 /* in: DWORD addr, DWORD len; out: bytes (diagnostics, system arena only) */
#define W98WIFI_IOCTL_ETH         0x10A /* out: W98WIFI_ETH - the wired adapter's link (version 4) */
#define W98WIFI_IOCTL_ETH_REGS    0x10B /* out: W98WIFI_ETH_REGS - plain register reads, nothing written */

/* adapter state */
#define W98WIFI_CLOSED   0
#define W98WIFI_OPENING  1
#define W98WIFI_OPEN     2
#define W98WIFI_FAILED   3

/* OID request state (per slot) */
#define W98WIFI_REQ_IDLE     0
#define W98WIFI_REQ_PENDING  1
#define W98WIFI_REQ_DONE     2
#define W98WIFI_REQ_ORPHAN   3      /* abandoned by the app, still owned by NDIS */

#define W98WIFI_REQ_SLOTS    4
#define W98WIFI_OID_MAX      (32 * 1024)

typedef struct {
    unsigned long version;
    unsigned long adapter_state;
    unsigned long open_status;
    unsigned long rx_eapol;
    unsigned long rx_dropped;      /* queue full */
    unsigned long rx_truncated;    /* lookahead shorter than frame */
    unsigned long tx_frames;
    unsigned long tx_failed;
    unsigned long last_indication; /* last NDIS status indication */
    unsigned long protocol_status; /* NdisRegisterProtocol result */
    unsigned long req_total;       /* NdisRequest calls */
    unsigned long req_pended;      /* ... that returned NDIS_STATUS_PENDING */
    unsigned long req_completed;   /* RequestComplete callbacks received */
    unsigned long req_abandoned;   /* requests the app gave up on */
    unsigned long req_busy;        /* rejected: all slots in use */
} W98WIFI_INFO;

/* The VAIO's wired port is an Atheros AR8132 (PCI 1969:1062) driven by a
 * real-mode NDIS2 driver, which never reports cable changes to Windows.
 * W98WIFI_IOCTL_ETH reads the PHY itself (MDIO, as Linux atl1c does). */
typedef struct {
    unsigned long found;           /* 1 = an Atheros (vendor 1969) Ethernet chip, mapped */
    unsigned long pci;             /* bus << 8 | device << 3 | function */
    unsigned long id;              /* vendor | device << 16 */
    unsigned long bar;             /* register base (physical) */
    unsigned long bmsr;            /* PHY register 1; bit 2 = link up. FFFFFFFF = MDIO failed */
    unsigned long pssr;            /* PHY register 11h: 0800 resolved, C000 speed, 2000 full duplex */
    unsigned char mac[6];          /* station address the driver programmed (1488h/148Ch) */
    unsigned char pad[2];
} W98WIFI_ETH;

/* The same chip while its own driver runs (L1C98.SYS): the PHY is the
 * driver's, so only memory-mapped registers are read - no MDIO, no writes. */
typedef struct {
    unsigned long found;           /* as W98WIFI_ETH */
    unsigned long id;
    unsigned long mac_ctrl;        /* 1480h: the driver sets TX/RX enable (bits 0, 1) when the link is up */
    unsigned long idle;            /* 1410h */
    unsigned long gphy;            /* 140Ch */
    unsigned long r1418;           /* 1418h */
} W98WIFI_ETH_REGS;

typedef struct {
    unsigned long set;             /* 0 = query, 1 = set */
    unsigned long oid;
    unsigned long length;          /* data length (set) or buffer size (query) */
} W98WIFI_OID_IN;

typedef struct {
    unsigned long slot;            /* request slot (for OID_RESULT / OID_ABANDON) */
    unsigned long state;           /* W98WIFI_REQ_* */
    unsigned long status;          /* NDIS status when done */
    unsigned long written;         /* BytesWritten / BytesRead */
    unsigned long needed;          /* BytesNeeded */
} W98WIFI_OID_OUT;

#endif
