/* ndis80211.h - NDIS 5.1 802.11 OIDs and structures (layout as in XP ntddndis.h) */
#ifndef WT_NDIS80211_H
#define WT_NDIS80211_H

#define OID_GEN_MEDIA_CONNECT_STATUS        0x00010114
#define OID_802_3_CURRENT_ADDRESS           0x01010102

#define OID_802_11_BSSID                    0x0D010101
#define OID_802_11_SSID                     0x0D010102
#define OID_802_11_RSSI                     0x0D010206
#define OID_802_11_INFRASTRUCTURE_MODE      0x0D010108
#define OID_802_11_ADD_WEP                  0x0D010113
#define OID_802_11_DISASSOCIATE             0x0D010115
#define OID_802_11_AUTHENTICATION_MODE      0x0D010118
#define OID_802_11_BSSID_LIST_SCAN          0x0D01011A
#define OID_802_11_ENCRYPTION_STATUS        0x0D01011B
#define OID_802_11_ADD_KEY                  0x0D01011D
#define OID_802_11_ASSOCIATION_INFORMATION  0x0D01011F
#define OID_802_11_STATISTICS               0x0D020212
#define OID_802_11_PMKID                    0x0D010123
#define OID_802_11_BSSID_LIST               0x0D010217

/* NDIS_802_11_AUTHENTICATION_MODE */
#define AUTH_OPEN       0
#define AUTH_SHARED     1
#define AUTH_WPA2PSK    7

/* NDIS_802_11_ENCRYPTION_STATUS */
#define ENC_WEP         0   /* Ndis802_11Encryption1Enabled */
#define ENC_DISABLED    1
#define ENC_TKIP        4   /* Ndis802_11Encryption2Enabled */
#define ENC_AES         6   /* Ndis802_11Encryption3Enabled */

#define INFRA_BSS       1

#define MEDIA_CONNECTED     0
#define MEDIA_DISCONNECTED  1

/* NDIS_WLAN_BSSID_EX field offsets */
#define BSS_LENGTH      0
#define BSS_MAC         4
#define BSS_SSID_LEN    12
#define BSS_SSID        16
#define BSS_PRIVACY     48
#define BSS_RSSI        52
#define BSS_DSCONFIG    72      /* Configuration.DSConfig, kHz */
#define BSS_INFRA       92
#define BSS_IELENGTH    112     /* only in the _EX variant (Length >= 116) */
#define BSS_IES         116     /* 12 fixed bytes, then tagged IEs */

/* NDIS_802_11_KEY: KeyRSC is a ULONGLONG, so KeyMaterial starts at 32 */
#define KEY_HDR_LEN     32
#define KEYIDX_TRANSMIT 0x80000000u
#define KEYIDX_PAIRWISE 0x40000000u
#define KEYIDX_RSC      0x20000000u

/* NDIS_802_11_ASSOCIATION_INFORMATION offsets */
#define AI_REQ_IE_LEN   16
#define AI_REQ_IE_OFF   20

#endif
