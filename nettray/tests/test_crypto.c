/* Host unit test for nettray/src/crypto.c.
 *   test_crypto              -> run published test vectors
 *   test_crypto prf K L D N  -> print PRF output (hex) for cross-checks
 *   test_crypto pbkdf2 P S   -> print PBKDF2-SHA1(P, S(hex), 4096, 32)
 *   test_crypto wrap K P / unwrap K C -> RFC 3394
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../src/crypto.h"

static int fails;

static int unhex(const char *h, u8 *out)
{
    int n = 0;
    while (h[0] && h[1]) {
        unsigned v;
        sscanf(h, "%2x", &v);
        out[n++] = (u8)v;
        h += 2;
    }
    return n;
}

static void hexout(const u8 *p, int n)
{
    int i;
    for (i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\n");
}

static void check(const char *name, const u8 *got, int n, const char *want_hex)
{
    u8 want[256];
    int wn = unhex(want_hex, want), i;
    if (wn != n || memcmp(got, want, n)) {
        fails++;
        printf("FAIL %s\n  got  ", name);
        for (i = 0; i < n; i++) printf("%02x", got[i]);
        printf("\n  want %s\n", want_hex);
    } else {
        printf("ok   %s\n", name);
    }
}

int main(int argc, char **argv)
{
    u8 out[512], k[256], d[512];
    if (argc > 1 && !strcmp(argv[1], "prf")) {
        int kl = unhex(argv[2], k), dl = unhex(argv[4], d), n = atoi(argv[5]);
        wt_prf_sha1(k, kl, argv[3], d, dl, out, n);
        hexout(out, n);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "pbkdf2")) {
        int sl = unhex(argv[3], d);
        wt_pbkdf2_sha1(argv[2], d, sl, 4096, out, 32);
        hexout(out, 32);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "wrap")) {
        int pl;
        unhex(argv[2], k); pl = unhex(argv[3], d);
        wt_aes_wrap(k, d, pl, out);
        hexout(out, pl + 8);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "unwrap")) {
        int cl;
        unhex(argv[2], k); cl = unhex(argv[3], d);
        if (wt_aes_unwrap(k, d, cl, out)) { printf("ERR\n"); return 1; }
        hexout(out, cl - 8);
        return 0;
    }

    {
        wt_sha1 c;
        wt_sha1_init(&c); wt_sha1_update(&c, (const u8 *)"abc", 3); wt_sha1_final(&c, out);
        check("SHA1(abc)", out, 20, "a9993e364706816aba3e25717850c26c9cd0d89d");
        wt_sha1_init(&c);
        wt_sha1_update(&c, (const u8 *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56);
        wt_sha1_final(&c, out);
        check("SHA1(448-bit msg)", out, 20, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    }
    memset(k, 0x0b, 20);
    wt_hmac_sha1(k, 20, (const u8 *)"Hi There", 8, out);
    check("HMAC-SHA1 RFC2202 #1", out, 20, "b617318655057264e28bc0b6fb378c8ef146be00");
    wt_hmac_sha1((const u8 *)"Jefe", 4, (const u8 *)"what do ya want for nothing?", 28, out);
    check("HMAC-SHA1 RFC2202 #2", out, 20, "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");

    wt_pbkdf2_sha1("password", (const u8 *)"IEEE", 4, 4096, out, 32);
    check("PSK password/IEEE", out, 32, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e");
    wt_pbkdf2_sha1("ThisIsAPassword", (const u8 *)"ThisIsASSID", 11, 4096, out, 32);
    check("PSK ThisIsAPassword/ThisIsASSID", out, 32, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af");

    {
        wt_aes a;
        unhex("000102030405060708090a0b0c0d0e0f", k);
        unhex("00112233445566778899aabbccddeeff", d);
        wt_aes_setkey(&a, k);
        wt_aes_encrypt(&a, d, out);
        check("AES-128 FIPS-197 C.1 encrypt", out, 16, "69c4e0d86a7b0430d8cdb78070b4c55a");
        wt_aes_decrypt(&a, out, out);
        check("AES-128 FIPS-197 C.1 decrypt", out, 16, "00112233445566778899aabbccddeeff");
    }
    unhex("000102030405060708090a0b0c0d0e0f", k);
    unhex("00112233445566778899aabbccddeeff", d);
    wt_aes_wrap(k, d, 16, out);
    check("RFC3394 4.1 wrap", out, 24, "1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5");
    unhex("1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5", d);
    if (wt_aes_unwrap(k, d, 24, out)) { fails++; printf("FAIL RFC3394 unwrap integrity\n"); }
    check("RFC3394 4.1 unwrap", out, 16, "00112233445566778899aabbccddeeff");
    d[5] ^= 1;
    if (!wt_aes_unwrap(k, d, 24, out)) { fails++; printf("FAIL tampered unwrap accepted\n"); }
    else printf("ok   RFC3394 tampered input rejected\n");

    printf("%s (%d failures)\n", fails ? "CRYPTO TESTS FAILED" : "ALL CRYPTO TESTS PASSED", fails);
    return fails != 0;
}
