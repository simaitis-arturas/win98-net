/* wpa.h - WPA2-PSK supplicant state machine (4-way + group key handshake).
 * Pure logic: no OS calls. The caller feeds received EAPOL frames and acts on
 * the result (send a frame, install keys). */
#ifndef WT_WPA_H
#define WT_WPA_H

#include "crypto.h"

typedef void (*wt_random_fn)(u8 *buf, u32 len);

typedef struct {
    u8 pmk[32];
    u8 spa[6];              /* our MAC */
    u8 aa[6];               /* authenticator (AP) MAC */
    u8 anonce[32], snonce[32];
    int have_snonce;
    u8 ptk[48];             /* KCK(16) | KEK(16) | TK(16) */
    int ptk_valid;
    u8 replay[8];
    int replay_valid;
    u8 rsn_ie[64];          /* RSN IE we sent in the association request */
    u32 rsn_ie_len;
    wt_random_fn random;
    int complete;           /* 4-way handshake finished */
} wpa_sm;

typedef struct {
    int send;               /* frame[] holds an EAPOL frame to send to aa */
    u8 frame[256];
    u32 frame_len;
    int install_ptk;        /* install tk as pairwise key for aa */
    u8 tk[16];
    int install_gtk;        /* install group key */
    u8 gtk[32];
    u32 gtk_len;            /* 16 = CCMP, 32 = TKIP */
    int gtk_keyid;
    u8 gtk_rsc[8];
    int handshake_done;     /* 4-way just completed */
    const char *error;      /* frame rejected / unsupported (not fatal) */
} wpa_result;

void wpa_init(wpa_sm *sm, const u8 pmk[32], const u8 spa[6], const u8 *rsn_ie, u32 rsn_ie_len,
              wt_random_fn random);

/* Feed one EAPOL frame (starting at the EAPOL version byte) received from aa. */
void wpa_rx_eapol(wpa_sm *sm, const u8 aa[6], const u8 *eapol, u32 len, wpa_result *res);

/* Compute the PMK for WPA/WPA2-PSK from passphrase (8..63 chars) and SSID. */
void wpa_psk_to_pmk(const char *passphrase, const u8 *ssid, u32 ssid_len, u8 pmk[32]);

/* EAPOL-Key field offsets (from the start of the EAPOL header) */
#define EK_DESC      4
#define EK_INFO      5
#define EK_KEYLEN    7
#define EK_REPLAY    9
#define EK_NONCE     17
#define EK_IV        49
#define EK_RSC       65
#define EK_ID        73
#define EK_MIC       81
#define EK_DATALEN   97
#define EK_DATA      99

#define KI_VERSION_MASK  0x0007
#define KI_PAIRWISE      0x0008
#define KI_INSTALL       0x0040
#define KI_ACK           0x0080
#define KI_MIC           0x0100
#define KI_SECURE        0x0200
#define KI_ERROR         0x0400
#define KI_REQUEST       0x0800
#define KI_ENCR_DATA     0x1000

#endif
