/* crypto.h - minimal crypto for WPA2-PSK (no OS dependencies) */
#ifndef WT_CRYPTO_H
#define WT_CRYPTO_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

void wt_memcpy(void *d, const void *s, u32 n);
void wt_memset(void *d, int c, u32 n);
int wt_memcmp(const void *a, const void *b, u32 n);

/* SHA-1 */
typedef struct { u32 h[5]; u32 len_lo, len_hi; u8 buf[64]; u32 used; } wt_sha1;
void wt_sha1_init(wt_sha1 *c);
void wt_sha1_update(wt_sha1 *c, const u8 *p, u32 n);
void wt_sha1_final(wt_sha1 *c, u8 out[20]);

/* HMAC-SHA1 over a vector of buffers */
void wt_hmac_sha1_vec(const u8 *key, u32 key_len, int num, const u8 *const addr[],
                      const u32 len[], u8 mac[20]);
void wt_hmac_sha1(const u8 *key, u32 key_len, const u8 *data, u32 data_len, u8 mac[20]);

/* PBKDF2-HMAC-SHA1 (WPA passphrase -> PMK: 4096 iterations, 32 bytes) */
void wt_pbkdf2_sha1(const char *pass, const u8 *salt, u32 salt_len, u32 iterations,
                    u8 *out, u32 out_len);

/* IEEE 802.11 PRF (HMAC-SHA1 based), out_len bytes */
void wt_prf_sha1(const u8 *key, u32 key_len, const char *label, const u8 *data, u32 data_len,
                 u8 *out, u32 out_len);

/* AES-128 */
typedef struct { u32 rk[44]; } wt_aes;
void wt_aes_setkey(wt_aes *a, const u8 key[16]);
void wt_aes_encrypt(const wt_aes *a, const u8 in[16], u8 out[16]);
void wt_aes_decrypt(const wt_aes *a, const u8 in[16], u8 out[16]);

/* RFC 3394 AES key unwrap: cipher is (n+1)*8 bytes, plain is n*8. Returns 0 on success. */
int wt_aes_unwrap(const u8 kek[16], const u8 *cipher, u32 cipher_len, u8 *plain);
/* RFC 3394 AES key wrap (used by tests / simulator): plain n*8 -> cipher (n+1)*8 */
void wt_aes_wrap(const u8 kek[16], const u8 *plain, u32 plain_len, u8 *cipher);

#endif
