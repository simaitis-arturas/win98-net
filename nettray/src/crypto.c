/* crypto.c - SHA-1, HMAC-SHA1, PBKDF2, 802.11 PRF, AES-128, RFC 3394 key unwrap.
 * Self-contained (no CRT); verified against published test vectors in
 * tests/test_crypto.c. */
#include "crypto.h"

void wt_memcpy(void *d, const void *s, u32 n)
{
    u8 *dd = (u8 *)d;
    const u8 *ss = (const u8 *)s;
    while (n--) *dd++ = *ss++;
}

void wt_memset(void *d, int c, u32 n)
{
    u8 *dd = (u8 *)d;
    while (n--) *dd++ = (u8)c;
}

int wt_memcmp(const void *a, const void *b, u32 n)
{
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x < *y ? -1 : 1;
    return 0;
}

/* ------------------------------------------------------------------ SHA-1 */

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(u32 h[5], const u8 *p)
{
    u32 w[80], a, b, c, d, e, t;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((u32)p[4 * i] << 24) | ((u32)p[4 * i + 1] << 16) | ((u32)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (; i < 80; i++)
        w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4];
    for (i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                    k = 0xCA62C1D6; }
        t = ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ROL(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void wt_sha1_init(wt_sha1 *c)
{
    c->h[0] = 0x67452301; c->h[1] = 0xEFCDAB89; c->h[2] = 0x98BADCFE;
    c->h[3] = 0x10325476; c->h[4] = 0xC3D2E1F0;
    c->len_lo = c->len_hi = 0;
    c->used = 0;
}

void wt_sha1_update(wt_sha1 *c, const u8 *p, u32 n)
{
    u32 old = c->len_lo;
    c->len_lo += n << 3;
    if (c->len_lo < old) c->len_hi++;
    c->len_hi += n >> 29;
    while (n) {
        u32 take = 64 - c->used;
        if (take > n) take = n;
        wt_memcpy(c->buf + c->used, p, take);
        c->used += take; p += take; n -= take;
        if (c->used == 64) {
            sha1_block(c->h, c->buf);
            c->used = 0;
        }
    }
}

void wt_sha1_final(wt_sha1 *c, u8 out[20])
{
    u8 pad[72];
    u32 hi = c->len_hi, lo = c->len_lo, padlen;
    int i;
    padlen = (c->used < 56) ? 56 - c->used : 120 - c->used;
    wt_memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    pad[padlen + 0] = (u8)(hi >> 24); pad[padlen + 1] = (u8)(hi >> 16);
    pad[padlen + 2] = (u8)(hi >> 8);  pad[padlen + 3] = (u8)hi;
    pad[padlen + 4] = (u8)(lo >> 24); pad[padlen + 5] = (u8)(lo >> 16);
    pad[padlen + 6] = (u8)(lo >> 8);  pad[padlen + 7] = (u8)lo;
    /* update without touching the length counters */
    {
        u32 n = padlen + 8;
        const u8 *p = pad;
        while (n) {
            u32 take = 64 - c->used;
            if (take > n) take = n;
            wt_memcpy(c->buf + c->used, p, take);
            c->used += take; p += take; n -= take;
            if (c->used == 64) { sha1_block(c->h, c->buf); c->used = 0; }
        }
    }
    for (i = 0; i < 5; i++) {
        out[4 * i] = (u8)(c->h[i] >> 24); out[4 * i + 1] = (u8)(c->h[i] >> 16);
        out[4 * i + 2] = (u8)(c->h[i] >> 8); out[4 * i + 3] = (u8)c->h[i];
    }
}

/* -------------------------------------------------------------- HMAC-SHA1 */

void wt_hmac_sha1_vec(const u8 *key, u32 key_len, int num, const u8 *const addr[],
                      const u32 len[], u8 mac[20])
{
    u8 k[64], tk[20], inner[20];
    wt_sha1 c;
    int i;
    if (key_len > 64) {
        wt_sha1_init(&c); wt_sha1_update(&c, key, key_len); wt_sha1_final(&c, tk);
        key = tk; key_len = 20;
    }
    wt_memset(k, 0, 64);
    wt_memcpy(k, key, key_len);
    for (i = 0; i < 64; i++) k[i] ^= 0x36;
    wt_sha1_init(&c);
    wt_sha1_update(&c, k, 64);
    for (i = 0; i < num; i++) wt_sha1_update(&c, addr[i], len[i]);
    wt_sha1_final(&c, inner);
    for (i = 0; i < 64; i++) k[i] ^= 0x36 ^ 0x5c;
    wt_sha1_init(&c);
    wt_sha1_update(&c, k, 64);
    wt_sha1_update(&c, inner, 20);
    wt_sha1_final(&c, mac);
}

void wt_hmac_sha1(const u8 *key, u32 key_len, const u8 *data, u32 data_len, u8 mac[20])
{
    const u8 *a[1];
    u32 l[1];
    a[0] = data; l[0] = data_len;
    wt_hmac_sha1_vec(key, key_len, 1, a, l, mac);
}

/* ----------------------------------------------------------------- PBKDF2 */

void wt_pbkdf2_sha1(const char *pass, const u8 *salt, u32 salt_len, u32 iterations,
                    u8 *out, u32 out_len)
{
    u32 plen = 0, blk = 1;
    while (pass[plen]) plen++;
    while (out_len) {
        u8 cnt[4], u[20], t[20];
        const u8 *a[2];
        u32 l[2], i, j, take;
        cnt[0] = (u8)(blk >> 24); cnt[1] = (u8)(blk >> 16); cnt[2] = (u8)(blk >> 8); cnt[3] = (u8)blk;
        a[0] = salt; l[0] = salt_len; a[1] = cnt; l[1] = 4;
        wt_hmac_sha1_vec((const u8 *)pass, plen, 2, a, l, u);
        wt_memcpy(t, u, 20);
        for (i = 1; i < iterations; i++) {
            wt_hmac_sha1((const u8 *)pass, plen, u, 20, u);
            for (j = 0; j < 20; j++) t[j] ^= u[j];
        }
        take = out_len < 20 ? out_len : 20;
        wt_memcpy(out, t, take);
        out += take; out_len -= take; blk++;
    }
}

/* -------------------------------------------------------------- 802.11 PRF */

void wt_prf_sha1(const u8 *key, u32 key_len, const char *label, const u8 *data, u32 data_len,
                 u8 *out, u32 out_len)
{
    u8 zero = 0, counter = 0, hash[20];
    const u8 *a[4];
    u32 l[4], label_len = 0, pos = 0;
    while (label[label_len]) label_len++;
    a[0] = (const u8 *)label; l[0] = label_len;
    a[1] = &zero; l[1] = 1;
    a[2] = data; l[2] = data_len;
    a[3] = &counter; l[3] = 1;
    while (pos < out_len) {
        u32 take = out_len - pos;
        wt_hmac_sha1_vec(key, key_len, 4, a, l, hash);
        if (take > 20) take = 20;
        wt_memcpy(out + pos, hash, take);
        pos += take;
        counter++;
    }
}

/* -------------------------------------------------------------------- AES */

static u8 sbox[256], inv_sbox[256];
static int aes_tables_ready;

static u8 xtime(u8 x) { return (u8)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

static u8 gmul(u8 a, u8 b)
{
    u8 r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

static void aes_init_tables(void)
{
    /* generate S-box from the multiplicative inverse + affine transform */
    u8 p = 1, q = 1;
    int i;
    do {
        u8 x;
        p = (u8)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));      /* p *= 3 */
        q ^= (u8)(q << 1); q ^= (u8)(q << 2); q ^= (u8)(q << 4); /* q /= 3 */
        if (q & 0x80) q ^= 0x09;
        x = (u8)(q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4)));
        sbox[p] = (u8)(x ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    for (i = 0; i < 256; i++) inv_sbox[sbox[i]] = (u8)i;
    aes_tables_ready = 1;
}

void wt_aes_setkey(wt_aes *a, const u8 key[16])
{
    u32 *w = a->rk, rcon = 1;
    int i;
    if (!aes_tables_ready) aes_init_tables();
    for (i = 0; i < 4; i++)
        w[i] = ((u32)key[4 * i] << 24) | ((u32)key[4 * i + 1] << 16) | ((u32)key[4 * i + 2] << 8) | key[4 * i + 3];
    for (i = 4; i < 44; i++) {
        u32 t = w[i - 1];
        if (i % 4 == 0) {
            t = ((u32)sbox[(t >> 16) & 0xff] << 24) | ((u32)sbox[(t >> 8) & 0xff] << 16) |
                ((u32)sbox[t & 0xff] << 8) | sbox[t >> 24];
            t ^= rcon << 24;
            rcon = xtime((u8)rcon);
        }
        w[i] = w[i - 4] ^ t;
    }
}

static void add_round_key(u8 s[16], const u32 *rk)
{
    int c;
    for (c = 0; c < 4; c++) {
        s[4 * c] ^= (u8)(rk[c] >> 24); s[4 * c + 1] ^= (u8)(rk[c] >> 16);
        s[4 * c + 2] ^= (u8)(rk[c] >> 8); s[4 * c + 3] ^= (u8)rk[c];
    }
}

void wt_aes_encrypt(const wt_aes *a, const u8 in[16], u8 out[16])
{
    u8 s[16], t[16];
    int r, i, c;
    wt_memcpy(s, in, 16);
    add_round_key(s, a->rk);
    for (r = 1; r <= 10; r++) {
        for (i = 0; i < 16; i++) s[i] = sbox[s[i]];
        /* ShiftRows: state is column-major s[4*c + row] */
        for (c = 0; c < 4; c++)
            for (i = 0; i < 4; i++)
                t[4 * c + i] = s[4 * ((c + i) % 4) + i];
        if (r != 10) {
            for (c = 0; c < 4; c++) {
                u8 *col = t + 4 * c, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = (u8)(xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3);
                col[1] = (u8)(a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3);
                col[2] = (u8)(a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3);
                col[3] = (u8)(xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3));
            }
        }
        wt_memcpy(s, t, 16);
        add_round_key(s, a->rk + 4 * r);
    }
    wt_memcpy(out, s, 16);
}

void wt_aes_decrypt(const wt_aes *a, const u8 in[16], u8 out[16])
{
    u8 s[16], t[16];
    int r, i, c;
    wt_memcpy(s, in, 16);
    add_round_key(s, a->rk + 40);
    for (r = 9; r >= 0; r--) {
        /* InvShiftRows */
        for (c = 0; c < 4; c++)
            for (i = 0; i < 4; i++)
                t[4 * ((c + i) % 4) + i] = s[4 * c + i];
        for (i = 0; i < 16; i++) t[i] = inv_sbox[t[i]];
        add_round_key(t, a->rk + 4 * r);
        if (r != 0) {
            for (c = 0; c < 4; c++) {
                u8 *col = t + 4 * c, a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = (u8)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
                col[1] = (u8)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
                col[2] = (u8)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
                col[3] = (u8)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
            }
        }
        wt_memcpy(s, t, 16);
    }
    wt_memcpy(out, s, 16);
}

/* --------------------------------------------------------- RFC 3394 wrap */

int wt_aes_unwrap(const u8 kek[16], const u8 *cipher, u32 cipher_len, u8 *plain)
{
    wt_aes a;
    u8 A[8], b[16];
    u32 n, i;
    int j;
    if (cipher_len < 24 || cipher_len % 8)
        return -1;
    n = cipher_len / 8 - 1;
    wt_aes_setkey(&a, kek);
    wt_memcpy(A, cipher, 8);
    wt_memcpy(plain, cipher + 8, n * 8);
    for (j = 5; j >= 0; j--) {
        for (i = n; i >= 1; i--) {
            u32 t = n * (u32)j + i;
            wt_memcpy(b, A, 8);
            b[7] ^= (u8)t; b[6] ^= (u8)(t >> 8); b[5] ^= (u8)(t >> 16); b[4] ^= (u8)(t >> 24);
            wt_memcpy(b + 8, plain + (i - 1) * 8, 8);
            wt_aes_decrypt(&a, b, b);
            wt_memcpy(A, b, 8);
            wt_memcpy(plain + (i - 1) * 8, b + 8, 8);
        }
    }
    for (i = 0; i < 8; i++)
        if (A[i] != 0xA6)
            return -1;
    return 0;
}

void wt_aes_wrap(const u8 kek[16], const u8 *plain, u32 plain_len, u8 *cipher)
{
    wt_aes a;
    u8 *A = cipher, b[16];
    u32 n = plain_len / 8, i;
    int j;
    wt_aes_setkey(&a, kek);
    wt_memset(A, 0xA6, 8);
    wt_memcpy(cipher + 8, plain, plain_len);
    for (j = 0; j <= 5; j++) {
        for (i = 1; i <= n; i++) {
            u32 t = n * (u32)j + i;
            wt_memcpy(b, A, 8);
            wt_memcpy(b + 8, cipher + 8 * i, 8);
            wt_aes_encrypt(&a, b, b);
            wt_memcpy(A, b, 8);
            A[7] ^= (u8)t; A[6] ^= (u8)(t >> 8); A[5] ^= (u8)(t >> 16); A[4] ^= (u8)(t >> 24);
            wt_memcpy(cipher + 8 * i, b + 8, 8);
        }
    }
}
