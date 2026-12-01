/* Host harness for nettray/src/wpa.c, driven by tests/sim_ap.py.
 *   test_wpa <passphrase> <ssid> <spa_hex> <rsn_ie_hex>
 * stdin : one line per received frame: "<aa_hex> <eapol_hex>"
 * stdout: one line per result:
 *         "send <hex>" / "ptk <tk>" / "gtk <id> <gtk> <rsc>" / "done" / "err <text>" / "end"
 */
#include <stdio.h>
#include <string.h>
#include "../src/wpa.h"

static unsigned seed = 12345;
static void test_random(u8 *buf, u32 len)
{
    while (len--) {
        seed = seed * 1103515245u + 12345u;
        *buf++ = (u8)(seed >> 16);
    }
}

static int unhex(const char *h, u8 *out, int max)
{
    int n = 0;
    while (h[0] && h[1] && h[0] != '\n' && n < max) {
        unsigned v;
        sscanf(h, "%2x", &v);
        out[n++] = (u8)v;
        h += 2;
    }
    return n;
}

static void hex(const char *tag, const u8 *p, int n)
{
    int i;
    printf("%s ", tag);
    for (i = 0; i < n; i++) printf("%02x", p[i]);
}

int main(int argc, char **argv)
{
    static char line[8192];
    wpa_sm sm;
    u8 pmk[32], spa[6], ie[64];
    int ielen;
    if (argc != 5) return 2;
    wpa_psk_to_pmk(argv[1], (const u8 *)argv[2], (u32)strlen(argv[2]), pmk);
    unhex(argv[3], spa, 6);
    ielen = unhex(argv[4], ie, 64);
    wpa_init(&sm, pmk, spa, ie, (u32)ielen, test_random);
    while (fgets(line, sizeof(line), stdin)) {
        static u8 frame[4096];
        u8 aa[6];
        char *sp = strchr(line, ' ');
        wpa_result r;
        int flen;
        if (!sp) continue;
        unhex(line, aa, 6);
        flen = unhex(sp + 1, frame, sizeof(frame));
        wpa_rx_eapol(&sm, aa, frame, (u32)flen, &r);
        if (r.error) printf("err %s\n", r.error);
        if (r.send) { hex("send", r.frame, (int)r.frame_len); printf("\n"); }
        if (r.install_ptk) { hex("ptk", r.tk, 16); printf("\n"); }
        if (r.install_gtk) {
            printf("gtk %d ", r.gtk_keyid);
            hex("", r.gtk, (int)r.gtk_len);
            hex("", r.gtk_rsc, 8);
            printf("\n");
        }
        if (r.handshake_done) printf("done\n");
        printf("end\n");
        fflush(stdout);
    }
    return 0;
}
