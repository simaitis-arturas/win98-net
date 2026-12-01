/* test_bt.c - host tests: HCI packet reassembly (driver) and HCI parsing */
#include <stdio.h>
#include <string.h>
#include "w98bt_api.h"
#include "bt_reasm.h"
#include "hci.h"
#include "devlist.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static unsigned char got[16][1200];
static unsigned got_len[16], ngot;

static void emit(void *ctx, unsigned char type, const unsigned char *p, unsigned n)
{
    (void)ctx;
    (void)type;
    if (ngot < 16) {
        memcpy(got[ngot], p, n);
        got_len[ngot++] = n;
    }
}

/* feed a stream in chunks of a given size */
static void feed_chunked(struct bt_reasm *r, const unsigned char *s, unsigned n, unsigned chunk)
{
    unsigned i;
    for (i = 0; i < n; i += chunk)
        bt_reasm_feed(r, s + i, n - i < chunk ? n - i : chunk, emit, 0);
}

static void test_reasm(void)
{
    struct bt_reasm r;
    unsigned char s[600];
    unsigned n = 0, chunk, i;

    /* event 1: Command Complete for Reset (6 bytes); event 2: 64 bytes total
     * (an exact multiple of a 16/64-byte endpoint); event 3: no parameters */
    unsigned char e1[] = { 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00 };
    memcpy(s + n, e1, sizeof(e1));
    n += sizeof(e1);
    s[n] = 0x2F;
    s[n + 1] = 62;
    for (i = 0; i < 62; i++)
        s[n + 2 + i] = (unsigned char)i;
    n += 64;
    s[n++] = 0x10;
    s[n++] = 0x00;

    for (chunk = 1; chunk <= 70; chunk++) {
        ngot = 0;
        bt_reasm_init(&r, W98BT_PKT_EVENT);
        feed_chunked(&r, s, n, chunk);
        CHECK(ngot == 3);
        CHECK(got_len[0] == 6 && memcmp(got[0], e1, 6) == 0);
        CHECK(got_len[1] == 64 && got[1][0] == 0x2F && got[1][63] == 61);
        CHECK(got_len[2] == 2 && got[2][0] == 0x10);
        CHECK(r.len == 0 && r.bad == 0);
    }

    /* ACL: handle 0x002A, 300 bytes, then a 4-byte one, fed in 64-byte USB packets */
    n = 0;
    s[n++] = 0x2A;
    s[n++] = 0x20;
    s[n++] = 300 & 0xFF;
    s[n++] = 300 >> 8;
    for (i = 0; i < 300; i++)
        s[n++] = (unsigned char)(i * 7);
    s[n++] = 0x2A;
    s[n++] = 0x10;
    s[n++] = 4;
    s[n++] = 0;
    s[n++] = 0xA1;
    s[n++] = 0x02;
    s[n++] = 0x05;
    s[n++] = 0xFB;
    ngot = 0;
    bt_reasm_init(&r, W98BT_PKT_ACL);
    feed_chunked(&r, s, n, 64);
    CHECK(ngot == 2);
    CHECK(got_len[0] == 304 && got[0][303] == (unsigned char)(299 * 7));
    CHECK(got_len[1] == 8 && got[1][4] == 0xA1 && got[1][7] == 0xFB);

    /* impossible ACL length: dropped, next transfer starts fresh */
    ngot = 0;
    bt_reasm_init(&r, W98BT_PKT_ACL);
    {
        unsigned char bad[] = { 0x2A, 0x20, 0xFF, 0xFF, 1, 2, 3 };
        unsigned char good[] = { 0x2A, 0x20, 0x01, 0x00, 0x55 };
        bt_reasm_feed(&r, bad, sizeof(bad), emit, 0);
        bt_reasm_feed(&r, good, sizeof(good), emit, 0);
    }
    CHECK(r.bad == 1);
    CHECK(ngot == 1 && got_len[0] == 5 && got[0][4] == 0x55);
}

static void test_hci(void)
{
    unsigned char p[16], name[300];
    unsigned st, rl;
    const unsigned char *r;
    struct bt_found f[4];
    char t[100];
    int n;

    CHECK(hci_build_cmd(p, HCI_RESET, 0, 0) == 3 && p[0] == 0x03 && p[1] == 0x0C && p[2] == 0);
    {
        unsigned char q[5] = { 0x33, 0x8B, 0x9E, 8, 0 };
        CHECK(hci_build_cmd(p, HCI_INQUIRY, q, 5) == 8 && p[0] == 0x01 && p[1] == 0x04 && p[2] == 5 && p[5] == 0x9E);
    }

    {   /* Command Complete for Read_BD_ADDR */
        unsigned char ev[] = { 0x0E, 0x0A, 0x01, 0x09, 0x10, 0x00, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00 };
        CHECK(hci_cmd_result(ev, sizeof(ev), HCI_READ_BD_ADDR, &st, &r, &rl) == 1);
        CHECK(st == 0 && rl == 6);
        hci_addr_text(r, t);
        CHECK(strcmp(t, "00:11:22:33:44:55") == 0);
        CHECK(hci_cmd_result(ev, sizeof(ev), HCI_RESET, &st, &r, &rl) == 0);
    }
    {   /* Command Status for Inquiry, refused */
        unsigned char ev[] = { 0x0F, 0x04, 0x0C, 0x01, 0x01, 0x04 };
        CHECK(hci_cmd_result(ev, sizeof(ev), HCI_INQUIRY, &st, &r, &rl) == 1 && st == 0x0C);
    }
    {   /* Inquiry Result with RSSI, two devices (arrays layout) */
        unsigned char ev[2 + 1 + 28] = { 0x22, 29, 2 };
        unsigned char *q = ev + 3;
        memcpy(q, "\x01\x02\x03\x04\x05\x06", 6);
        memcpy(q + 6, "\x11\x12\x13\x14\x15\x16", 6);
        q[12] = 1; q[13] = 2;                           /* psrm */
        q[14] = 0; q[15] = 0;                           /* reserved */
        q[16] = 0x80; q[17] = 0x25; q[18] = 0x00;       /* cod 002580: mouse */
        q[19] = 0x0C; q[20] = 0x02; q[21] = 0x5A;       /* cod 5A020C: smartphone */
        q[22] = 0x34; q[23] = 0x12; q[24] = 0x78; q[25] = 0x56;
        q[26] = (unsigned char)-40; q[27] = (unsigned char)-70;
        n = hci_parse_inquiry(ev, sizeof(ev), f, 4);
        CHECK(n == 2);
        CHECK(f[0].addr[0] == 1 && f[1].addr[5] == 0x16);
        CHECK(f[0].psrm == 1 && f[1].psrm == 2);
        CHECK(f[0].cod == 0x002580 && f[1].cod == 0x5A020C);
        CHECK(f[0].clock == 0x1234 && f[1].clock == 0x5678);
        CHECK(f[0].rssi == -40 && f[1].rssi == -70);
        CHECK(hci_cod_is_pointer(f[0].cod) && !hci_cod_is_pointer(f[1].cod));
        hci_cod_text(f[0].cod, t);
        CHECK(strcmp(t, "Peripheral: mouse") == 0);
        hci_cod_text(f[1].cod, t);
        CHECK(strcmp(t, "Phone: smartphone") == 0);
    }
    {   /* plain Inquiry Result, one device */
        unsigned char ev[] = { 0x02, 15, 1, 1, 2, 3, 4, 5, 6, 1, 0, 0, 0xC0, 0x25, 0x00, 0x22, 0x11 };
        n = hci_parse_inquiry(ev, sizeof(ev), f, 4);
        CHECK(n == 1 && f[0].cod == 0x0025C0 && f[0].clock == 0x1122 && !f[0].has_rssi);
        hci_cod_text(f[0].cod, t);
        CHECK(strcmp(t, "Peripheral: keyboard + mouse") == 0);
    }
    {   /* Extended Inquiry Result with a complete name */
        unsigned char ev[257];
        memset(ev, 0, sizeof(ev));
        ev[0] = 0x2F;
        ev[1] = 255;
        ev[2] = 1;
        memcpy(ev + 3, "\xAA\xBB\xCC\xDD\xEE\xFF", 6);
        ev[9] = 1;
        ev[11] = 0x80; ev[12] = 0x25; ev[13] = 0;
        ev[16] = (unsigned char)-55;
        ev[17] = 1 + 9;                                 /* EIR: len, type 0x09, "BT Mouse!" */
        ev[18] = 0x09;
        memcpy(ev + 19, "BT Mouse!", 9);
        n = hci_parse_inquiry(ev, sizeof(ev), f, 4);
        CHECK(n == 1 && strcmp(f[0].name, "BT Mouse!") == 0 && f[0].rssi == -55 && f[0].cod == 0x002580);
    }
    (void)name;
    CHECK(strcmp(hci_version_text(4), "2.1") == 0);
    CHECK(strcmp(hci_manufacturer(15), "Broadcom") == 0);
}

static void test_devlist(void)
{
    static struct devlist l;
    struct bt_found f;
    int added, i;
    unsigned char a1[6] = { 1, 2, 3, 4, 5, 6 }, a2[6] = { 9, 9, 9, 9, 9, 9 };

    devlist_clear(&l);
    memset(&f, 0, sizeof(f));
    memcpy(f.addr, a1, 6);
    f.cod = 0x002580;
    f.clock = 0x1111;
    CHECK(devlist_merge(&l, &f, &added) == 0 && added && l.count == 1);
    CHECK(strcmp(devlist_signal_text(&l.dev[0]), "") == 0);

    /* the same device again: signal and clock refresh, no duplicate */
    f.has_rssi = 1;
    f.rssi = -58;
    f.clock = 0x2222;
    CHECK(devlist_merge(&l, &f, &added) == 0 && !added && l.count == 1);
    CHECK(l.dev[0].clock == 0x2222 && strcmp(devlist_signal_text(&l.dev[0]), "Strong") == 0);

    /* a name from a name request survives a later nameless result */
    CHECK(devlist_set_name(&l, a1, "Travel Mouse") == 0);
    f.rssi = -80;
    devlist_merge(&l, &f, &added);
    CHECK(strcmp(l.dev[0].name, "Travel Mouse") == 0 && strcmp(devlist_signal_text(&l.dev[0]), "Weak") == 0);
    CHECK(devlist_set_name(&l, a2, "nobody") == -1);

    /* full list */
    for (i = 1; i < DEVLIST_MAX + 3; i++) {
        f.addr[0] = (unsigned char)(100 + i);
        devlist_merge(&l, &f, &added);
    }
    CHECK(l.count == DEVLIST_MAX);
    f.addr[0] = 250;
    CHECK(devlist_merge(&l, &f, &added) == -1 && !added);

    CHECK(strcmp(devlist_type_text(0x002580), "Mouse") == 0);
    CHECK(strcmp(devlist_type_text(0x002540), "Keyboard") == 0);
    CHECK(strcmp(devlist_type_text(0x0025C0), "Keyboard+mouse") == 0);
    CHECK(strcmp(devlist_type_text(0x5A020C), "Phone") == 0);
    CHECK(strcmp(devlist_type_text(0x00010C), "Computer") == 0);
    CHECK(strcmp(devlist_type_text(0x240404), "Headset") == 0);
    CHECK(strcmp(devlist_type_text(0x000508), "Gamepad") == 0);
    CHECK(strcmp(devlist_type_text(0x001F00), "Device") == 0);
}

int main(void)
{
    test_reasm();
    test_hci();
    test_devlist();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("bluetooth tests: ok\n");
    return 0;
}
