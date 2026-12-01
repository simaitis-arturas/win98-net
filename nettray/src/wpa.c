/* wpa.c - WPA2-PSK (RSN, CCMP pairwise) supplicant handshake logic.
 * Implements IEEE 802.11i 4-way handshake and group key handshake with key
 * descriptor version 2 (HMAC-SHA1-128 MIC, AES key wrap). */
#include "wpa.h"

static u16 be16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }
static void put_be16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }

void wpa_psk_to_pmk(const char *passphrase, const u8 *ssid, u32 ssid_len, u8 pmk[32])
{
    wt_pbkdf2_sha1(passphrase, ssid, ssid_len, 4096, pmk, 32);
}

void wpa_init(wpa_sm *sm, const u8 pmk[32], const u8 spa[6], const u8 *rsn_ie, u32 rsn_ie_len,
              wt_random_fn random)
{
    wt_memset(sm, 0, sizeof(*sm));
    wt_memcpy(sm->pmk, pmk, 32);
    wt_memcpy(sm->spa, spa, 6);
    if (rsn_ie_len > sizeof(sm->rsn_ie))
        rsn_ie_len = sizeof(sm->rsn_ie);
    wt_memcpy(sm->rsn_ie, rsn_ie, rsn_ie_len);
    sm->rsn_ie_len = rsn_ie_len;
    sm->random = random;
}

static void derive_ptk(wpa_sm *sm)
{
    u8 data[76];
    int aa_first = wt_memcmp(sm->aa, sm->spa, 6) < 0;
    int an_first = wt_memcmp(sm->anonce, sm->snonce, 32) < 0;
    wt_memcpy(data, aa_first ? sm->aa : sm->spa, 6);
    wt_memcpy(data + 6, aa_first ? sm->spa : sm->aa, 6);
    wt_memcpy(data + 12, an_first ? sm->anonce : sm->snonce, 32);
    wt_memcpy(data + 44, an_first ? sm->snonce : sm->anonce, 32);
    wt_prf_sha1(sm->pmk, 32, "Pairwise key expansion", data, sizeof(data), sm->ptk, 48);
    sm->ptk_valid = 1;
}

/* MIC over the whole EAPOL frame with the MIC field zeroed */
static void calc_mic(const u8 kck[16], const u8 *frame, u32 len, u8 mic[16])
{
    static u8 tmp[2048];
    u8 full[20];
    if (len > sizeof(tmp)) len = sizeof(tmp);
    wt_memcpy(tmp, frame, len);
    wt_memset(tmp + EK_MIC, 0, 16);
    wt_hmac_sha1(kck, 16, tmp, len, full);
    wt_memcpy(mic, full, 16);
}

static int replay_newer(const wpa_sm *sm, const u8 *rc)
{
    if (!sm->replay_valid)
        return 1;
    return wt_memcmp(rc, sm->replay, 8) > 0;
}

/* Build an EAPOL-Key reply into res->frame; returns its length. */
static u32 build_reply(wpa_sm *sm, const u8 *req, u16 info, const u8 *nonce,
                       const u8 *data, u32 data_len, wpa_result *res)
{
    u8 *f = res->frame;
    u32 body = 95 + data_len, len = 4 + body;
    wt_memset(f, 0, len);
    f[0] = req[0];                  /* same EAPOL version as the AP used */
    f[1] = 3;                       /* EAPOL-Key */
    put_be16(f + 2, (u16)body);
    f[EK_DESC] = req[EK_DESC];
    put_be16(f + EK_INFO, info);
    put_be16(f + EK_KEYLEN, 0);
    wt_memcpy(f + EK_REPLAY, req + EK_REPLAY, 8);
    if (nonce)
        wt_memcpy(f + EK_NONCE, nonce, 32);
    put_be16(f + EK_DATALEN, (u16)data_len);
    if (data_len)
        wt_memcpy(f + EK_DATA, data, data_len);
    calc_mic(sm->ptk, f, len, f + EK_MIC);
    res->send = 1;
    res->frame_len = len;
    return len;
}

/* Find the GTK KDE in decrypted key data. */
static int find_gtk(const u8 *kd, u32 len, wpa_result *res)
{
    u32 pos = 0;
    while (pos + 2 <= len) {
        u8 type = kd[pos], elen = kd[pos + 1];
        if (type == 0xdd && elen == 0)
            break;                              /* padding */
        if (pos + 2 + elen > len)
            break;
        if (type == 0xdd && elen >= 6 + 16 && kd[pos + 2] == 0x00 && kd[pos + 3] == 0x0f &&
            kd[pos + 4] == 0xac && kd[pos + 5] == 0x01) {
            u32 glen = elen - 6;
            if (glen > 32)
                return 0;
            res->gtk_keyid = kd[pos + 6] & 3;
            res->gtk_len = glen;
            wt_memcpy(res->gtk, kd + pos + 8, glen);
            return 1;
        }
        pos += 2 + elen;
    }
    return 0;
}

static int decrypt_key_data(wpa_sm *sm, const u8 *frame, u8 *out, u32 *out_len)
{
    u32 dlen = be16(frame + EK_DATALEN);
    if (dlen < 24 || dlen % 8 || dlen > 512)
        return -1;
    if (wt_aes_unwrap(sm->ptk + 16, frame + EK_DATA, dlen, out))
        return -1;
    *out_len = dlen - 8;
    return 0;
}

void wpa_rx_eapol(wpa_sm *sm, const u8 aa[6], const u8 *f, u32 len, wpa_result *res)
{
    static u8 kd[512];
    u16 info, body;
    u32 kd_len;
    u8 mic[16];

    wt_memset(res, 0, sizeof(*res));
    if (len < EK_DATA || f[1] != 3) {
        res->error = "not an EAPOL-Key frame";
        return;
    }
    body = be16(f + 2);
    if ((u32)body + 4 > len || body < 95) {
        res->error = "truncated EAPOL-Key frame";
        return;
    }
    len = 4 + body;
    if (f[EK_DESC] != 2) {
        res->error = f[EK_DESC] == 254 ? "WPA1 (TKIP) network - only WPA2 is supported"
                                       : "unknown key descriptor";
        return;
    }
    info = be16(f + EK_INFO);
    if ((info & KI_VERSION_MASK) != 2) {
        res->error = (info & KI_VERSION_MASK) == 1
                         ? "router uses TKIP for pairwise keys - set it to WPA2-AES"
                         : "unsupported key descriptor version";
        return;
    }
    if (EK_DATA + (u32)be16(f + EK_DATALEN) > len) {
        res->error = "key data length exceeds frame";
        return;
    }

    if (info & KI_PAIRWISE) {
        if ((info & KI_ACK) && !(info & KI_MIC)) {
            /* ---- message 1/4 ---- */
            if (sm->complete || wt_memcmp(sm->aa, aa, 6) != 0 ||
                wt_memcmp(sm->anonce, f + EK_NONCE, 32) != 0) {
                /* new handshake (or rekey): fresh SNonce */
                sm->have_snonce = 0;
                sm->complete = 0;
            }
            wt_memcpy(sm->aa, aa, 6);
            wt_memcpy(sm->anonce, f + EK_NONCE, 32);
            if (!sm->have_snonce) {
                sm->random(sm->snonce, 32);
                sm->have_snonce = 1;
            }
            derive_ptk(sm);
            build_reply(sm, f, 2 | KI_PAIRWISE | KI_MIC, sm->snonce, sm->rsn_ie, sm->rsn_ie_len, res);
            return;
        }
        if ((info & KI_ACK) && (info & KI_MIC) && (info & KI_INSTALL)) {
            /* ---- message 3/4 ---- */
            if (!sm->ptk_valid || wt_memcmp(sm->aa, aa, 6) != 0) {
                res->error = "message 3 without message 1";
                return;
            }
            if (wt_memcmp(sm->anonce, f + EK_NONCE, 32) != 0) {
                res->error = "message 3 ANonce differs from message 1";
                return;
            }
            calc_mic(sm->ptk, f, len, mic);
            if (wt_memcmp(mic, f + EK_MIC, 16) != 0) {
                res->error = "message 3 MIC failure (wrong password?)";
                return;
            }
            if (!replay_newer(sm, f + EK_REPLAY)) {
                res->error = "message 3 replayed";
                return;
            }
            wt_memcpy(sm->replay, f + EK_REPLAY, 8);
            sm->replay_valid = 1;
            if ((info & KI_ENCR_DATA) && decrypt_key_data(sm, f, kd, &kd_len) == 0 &&
                find_gtk(kd, kd_len, res)) {
                res->install_gtk = 1;
                wt_memcpy(res->gtk_rsc, f + EK_RSC, 8);
            }
            build_reply(sm, f, 2 | KI_PAIRWISE | KI_MIC | KI_SECURE, 0, 0, 0, res);
            res->install_ptk = 1;
            wt_memcpy(res->tk, sm->ptk + 32, 16);
            sm->complete = 1;
            res->handshake_done = 1;
            return;
        }
        res->error = "unexpected pairwise EAPOL-Key frame";
        return;
    }

    /* ---- group key message 1/2 ---- */
    if ((info & KI_ACK) && (info & KI_MIC)) {
        if (!sm->complete) {
            res->error = "group key before 4-way handshake";
            return;
        }
        calc_mic(sm->ptk, f, len, mic);
        if (wt_memcmp(mic, f + EK_MIC, 16) != 0) {
            res->error = "group key MIC failure";
            return;
        }
        if (!replay_newer(sm, f + EK_REPLAY)) {
            res->error = "group key message replayed";
            return;
        }
        wt_memcpy(sm->replay, f + EK_REPLAY, 8);
        if (decrypt_key_data(sm, f, kd, &kd_len) != 0 || !find_gtk(kd, kd_len, res)) {
            res->error = "group key data invalid";
            return;
        }
        res->install_gtk = 1;
        wt_memcpy(res->gtk_rsc, f + EK_RSC, 8);
        build_reply(sm, f, 2 | KI_MIC | KI_SECURE, 0, 0, 0, res);
        return;
    }
    res->error = "unexpected group EAPOL-Key frame";
}
