/* test_stack.c - host tests of the Bluetooth stack (../src/bt.h) against the
 * simulated controller and devices of sim.c. Time is simulated: the tests
 * step a clock, 5 ms at a time. Input for the system lands in a recorder,
 * stored devices in a table that stands in for the registry.
 *
 *   test_stack            run everything, print one line per scenario
 *   test_stack -v         also print the log the stack writes */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bt.h"
#include "sim.h"
#include "w98bt_api.h"

static struct bt_stack S;
static struct sim M;
static u32 now;
static int fails, verbose, scenarios;
static const char *scenario = "";

#define CHECK(c) do { if (!(c)) { printf("FAIL %s: %s:%d: %s\n", scenario, __FILE__, __LINE__, #c); fails++; } } while (0)

/* ------------------------------------------------------------ the outside */

static char logbuf[1 << 22];
static unsigned loglen;
static unsigned notified;
static int alerts;

static void op_log(void *ctx, const char *line)
{
    unsigned n = (unsigned)strlen(line);
    (void)ctx;
    if (verbose)
        printf("%8u  %s\n", now, line);
    if (loglen + n + 2 < sizeof(logbuf)) {
        memcpy(logbuf + loglen, line, n);
        loglen += n;
        logbuf[loglen++] = '\n';
        logbuf[loglen] = 0;
    }
}

static int logged(const char *text)
{
    return strstr(logbuf, text) != 0;
}

static int log_count(const char *text)
{
    int n = 0;
    const char *p = logbuf;
    while ((p = strstr(p, text)) != 0) {
        n++;
        p++;
    }
    return n;
}

static void op_notify(void *ctx, unsigned what)
{
    (void)ctx;
    notified |= what;
    if (what & BT_N_ALERT)
        alerts++;
}

static int op_cmd(void *ctx, const u8 *p, unsigned n)
{
    (void)ctx;
    return sim_host_cmd(&M, p, n);
}

static int op_acl(void *ctx, const u8 *p, unsigned n)
{
    (void)ctx;
    return sim_host_acl(&M, p, n);
}

/* the registry */
static struct bt_record store[8];
static int store_used[8], saves, deletes;

static void op_save(void *ctx, const struct bt_record *r)
{
    int i, free_slot = -1;
    (void)ctx;
    saves++;
    for (i = 0; i < 8; i++) {
        if (store_used[i] && memcmp(store[i].addr, r->addr, 6) == 0) {
            store[i] = *r;
            return;
        }
        if (!store_used[i] && free_slot < 0)
            free_slot = i;
    }
    if (free_slot >= 0) {
        store[free_slot] = *r;
        store_used[free_slot] = 1;
    }
}

static void op_delete(void *ctx, const u8 addr[6])
{
    int i;
    (void)ctx;
    deletes++;
    for (i = 0; i < 8; i++)
        if (store_used[i] && memcmp(store[i].addr, addr, 6) == 0)
            store_used[i] = 0;
}

static const struct bt_record *stored(const struct sim_dev *d)
{
    int i;
    for (i = 0; i < 8; i++)
        if (store_used[i] && memcmp(store[i].addr, d->addr, 6) == 0)
            return &store[i];
    return 0;
}

static int store_count(void)
{
    int i, n = 0;
    for (i = 0; i < 8; i++)
        n += store_used[i];
    return n;
}

/* the system's input */
struct rec {
    u32 t;
    int key;                        /* 1 key, 0 mouse */
    int dx, dy, wheel;
    unsigned down, up;
    unsigned vk, scan, flags;
    int keyup;
};
static struct rec recs[8192];
static int nrec;
static unsigned sys_locks;

static void op_mouse(void *ctx, int dx, int dy, int wheel, unsigned down, unsigned up)
{
    struct rec *r = &recs[nrec < 8191 ? nrec++ : 8191];
    (void)ctx;
    memset(r, 0, sizeof(*r));
    r->t = now;
    r->dx = dx;
    r->dy = dy;
    r->wheel = wheel;
    r->down = down;
    r->up = up;
}

static void op_key(void *ctx, const struct bt_key *k, unsigned vk, int up)
{
    struct rec *r = &recs[nrec < 8191 ? nrec++ : 8191];
    (void)ctx;
    memset(r, 0, sizeof(*r));
    r->t = now;
    r->key = 1;
    r->vk = vk;
    r->scan = k->scan;
    r->flags = k->flags;
    r->keyup = up;
}

static unsigned op_locks(void *ctx)
{
    (void)ctx;
    return sys_locks;
}

static int is_key(int i, unsigned vk, unsigned scan, int ext, int up)
{
    return i < nrec && recs[i].key && recs[i].vk == vk && recs[i].scan == scan &&
           !!(recs[i].flags & KF_EXT) == ext && recs[i].keyup == up;
}

static int is_mouse(int i, int dx, int dy, int wheel, unsigned down, unsigned up)
{
    return i < nrec && !recs[i].key && recs[i].dx == dx && recs[i].dy == dy && recs[i].wheel == wheel &&
           recs[i].down == down && recs[i].up == up;
}

static const struct bt_ops ops = {
    0, op_cmd, op_acl, op_log, op_notify, op_save, op_delete, op_mouse, op_key, op_locks
};

/* ------------------------------------------------------------- the clock */

static void run(u32 ms)
{
    u32 end = now + ms;
    while ((int)(end - now) > 0) {
        now += 5;
        sim_step(&M, now);
        bts_tick(&S, now);
    }
}

/* runs until cond or for ms at most */
#define RUN_UNTIL(cond, ms) do { u32 end_ = now + (ms); while (!(cond) && (int)(end_ - now) > 0) run(5); } while (0)

/* a new simulator with nothing in it and nothing stored */
static void fresh0(const char *name)
{
    scenario = name;
    scenarios++;
    now = 1000;
    sim_init(&M, &S);
    M.now = now;
    memset(store_used, 0, sizeof(store_used));
    saves = deletes = 0;
    nrec = 0;
    sys_locks = 0;
    loglen = 0;
    logbuf[0] = 0;
    notified = 0;
    alerts = 0;
    if (verbose)
        printf("---- %s\n", name);
}

/* BtTray starts: stored devices are loaded and the radio is brought up */
static void boot(void)
{
    int i;
    bts_init(&S, &ops, "VAIO");
    for (i = 0; i < 8; i++)
        if (store_used[i])
            bts_load(&S, &store[i]);
    bts_start(&S, now);
    run(1000);
}

static void fresh(const char *name)
{
    fresh0(name);
    boot();
}

static struct bt_found found_of(const struct sim_dev *d, int with_name)
{
    struct bt_found f;
    memset(&f, 0, sizeof(f));
    memcpy(f.addr, d->addr, 6);
    f.psrm = 1;
    f.cod = d->cod;
    f.clock = 0x1234;
    if (with_name)
        strcpy(f.name, d->name);
    return f;
}

static struct bt_dev *dev_of(const struct sim_dev *d)
{
    return mgr_find(&S, d->addr);
}

static int dev_state(const struct sim_dev *d)
{
    struct bt_dev *b = dev_of(d);
    return b ? b->state : -1;
}

static int used_devs(void)
{
    int i, n = 0;
    for (i = 0; i < BT_MAX_DEV; i++)
        n += S.dev[i].used;
    return n;
}

/* nothing half-open anywhere */
static void check_clean_at(int line)
{
    int i, bad = 0;
    for (i = 0; i < BT_MAX_CONN; i++)
        bad |= S.conn[i].state != CS_FREE;
    for (i = 0; i < BT_MAX_CHAN; i++)
        bad |= (S.chan[i].state != LC_FREE) << 1;
    bad |= (S.tx_count != 0) << 2;
    bad |= (S.acl_free != S.acl_total) << 3;
    bad |= (S.cq_count != 0 || S.cmd_out) << 4;
    bad |= (S.prompt.kind != BT_PROMPT_NONE) << 5;
    bad |= (S.sdp.active != 0) << 6;
    bad |= (M.acl_out != 0) << 7;
    for (i = 0; i < M.ndev; i++)
        bad |= (M.dev[i].connected != 0) << 8;
    for (i = 0; i < BT_MAX_DEV; i++)
        bad |= (S.dev[i].used && (S.dev[i].state != DS_IDLE || S.dev[i].conn != BT_NO_CONN ||
                                  S.dev[i].ctrl != BT_NO_CHAN || S.dev[i].intr != BT_NO_CHAN ||
                                  S.dev[i].adding)) << 9;
    if (bad) {
        printf("FAIL %s: line %d: not clean (bits %03x)\n", scenario, line, bad);
        fails++;
    }
}
#define check_clean() check_clean_at(__LINE__)

static void check_sim_at(int line)
{
    if (M.errors) {
        printf("FAIL %s: line %d: the controller saw %d violation(s), first: %s\n", scenario, line, M.errors, M.error);
        fails++;
        M.errors = 0;
    }
}
#define check_sim() check_sim_at(__LINE__)

/* adds a device and answers the pairing questions as a user would.
 * Returns 1 when it ends connected. */
static int add_dev(struct sim_dev *d, const char *pin)
{
    struct bt_found f = found_of(d, 1);
    if (bts_add(&S, &f) != 0)
        return 0;
    RUN_UNTIL(S.state != BS_ADDING || S.prompt.kind == BT_PROMPT_PIN || S.prompt.kind == BT_PROMPT_CONFIRM, 150000);
    if (S.prompt.kind == BT_PROMPT_PIN)
        bts_pin(&S, pin);
    else if (S.prompt.kind == BT_PROMPT_CONFIRM)
        bts_confirm(&S, 1);
    RUN_UNTIL(S.state != BS_ADDING, 150000);
    run(200);
    return dev_state(d) == DS_CONNECTED;
}

static void mouse_report(struct sim_dev *d, unsigned buttons, int dx, int dy, int wheel)
{
    u8 r[6];
    r[0] = 2;
    r[1] = (u8)buttons;
    r[2] = (u8)dx;
    r[3] = (u8)(((dx >> 8) & 0x0F) | ((dy & 0x0F) << 4));
    r[4] = (u8)(dy >> 4);
    r[5] = (u8)wheel;
    sim_dev_input(&M, d, r, 6);
    run(20);
}

static void kbd_report(struct sim_dev *d, unsigned mods, unsigned k0, unsigned k1, unsigned k2)
{
    u8 r[9] = { 1, 0, 0, 0, 0, 0, 0, 0, 0 };
    r[1] = (u8)mods;
    r[3] = (u8)k0;
    r[4] = (u8)k1;
    r[5] = (u8)k2;
    sim_dev_input(&M, d, r, 9);
    run(20);
}

static void consumer_report(struct sim_dev *d, unsigned usage)
{
    u8 r[3];
    r[0] = 3;
    r[1] = (u8)usage;
    r[2] = (u8)(usage >> 8);
    sim_dev_input(&M, d, r, 3);
    run(20);
}

static int ops_sent(unsigned op)
{
    int i, n = 0;
    for (i = 0; i < M.ncmds; i++)
        n += M.cmds[i] == op;
    return n;
}

/* ------------------------------------------------------------- scenarios */

static void test_bringup(void)
{
    fresh("bring-up");
    CHECK(S.state == BS_READY && strcmp(S.status, "Ready.") == 0);
    CHECK(strcmp(S.local_addr, "00:11:22:33:44:55") == 0);
    CHECK(M.cmds[0] == HCI_RESET);
    CHECK(M.scan_enable == 0x02);           /* devices can page us; nobody finds us */
    CHECK(M.ssp_mode == 1 && S.ssp);
    CHECK(M.inq_mode == 2);
    CHECK(M.policy == 0x0005);
    CHECK(strcmp(M.name, "VAIO") == 0);
    CHECK(memcmp(M.cod, "\x0C\x01\x00", 3) == 0);
    CHECK(memcmp(M.event_mask, "\xFF\xFF\xFF\xFF\xFF\xFF\xFF\x1F", 8) == 0);
    CHECK(S.acl_mtu == 20 && S.acl_total == 4 && S.acl_free == 4);
    CHECK(logged("radio: Bluetooth 2.1, Broadcom") && logged("cmd 0c03 Reset"));
    check_sim();
    check_clean();

    fresh0("bring-up, controller without simple pairing");
    M.no_ssp = 1;
    boot();
    CHECK(S.state == BS_READY && !S.ssp && ops_sent(HCI_WRITE_SIMPLE_PAIRING) == 0);
    check_sim();

    fresh0("bring-up, event mask refused");
    M.refuse_event_mask = 1;
    boot();
    CHECK(S.state == BS_READY && M.inq_mode == 1);
    check_sim();

    fresh0("bring-up, silent radio");
    M.dead = 1;
    boot();
    CHECK(!S.dead);
    run(5000);
    CHECK(S.dead && S.state == BS_STARTING);
}

static void test_search(void)
{
    struct sim_dev *ms, *kb;

    fresh0("search");
    ms = sim_add_mouse(&M, 0);
    kb = sim_add_keyboard(&M, 0);
    boot();
    bts_search(&S);
    CHECK(S.state == BS_SEARCHING);
    run(1500);
    CHECK(S.found.count == 2 && strstr(S.status, "s left, 2 found so far.") != 0);
    run(27000);
    CHECK(S.state == BS_SEARCHING);         /* a search lasts its 30 seconds */
    run(3000);
    CHECK(S.state == BS_READY && strcmp(S.status, "Found 2 devices.") == 0 && S.searches == 1);
    CHECK(ops_sent(HCI_INQUIRY) == 1 && ops_sent(HCI_REMOTE_NAME_REQUEST) == 1);
    CHECK(strcmp(S.found.dev[0].name, "Test Mouse") == 0);      /* by name request */
    CHECK(strcmp(S.found.dev[1].name, "Test Keyboard") == 0);   /* from the inquiry result */
    CHECK(S.found.dev[0].cod == 0x002580 && S.found.dev[0].has_rssi && S.found.dev[0].rssi == -50);
    CHECK(memcmp(S.found.dev[1].addr, kb->addr, 6) == 0 && memcmp(S.found.dev[0].addr, ms->addr, 6) == 0);
    CHECK(notified & BT_N_FOUND);
    check_sim();

    scenario = "search, stopped by the user";
    scenarios++;
    bts_search(&S);
    run(2000);
    bts_search_cancel(&S);
    run(100);
    CHECK(S.state == BS_READY && !M.inquiring && S.searches == 2 && strcmp(S.status, "Found 2 devices.") == 0);
    CHECK(logged("search stopped by the user"));
    check_sim();

    fresh0("search, radio ends inquiries early");
    sim_add_mouse(&M, 0);
    M.inquiry_early = 3;
    boot();
    bts_search(&S);
    run(32000);
    CHECK(S.state == BS_READY && S.found.count == 1 && log_count("inquiry ended early") == 3);
    CHECK(ops_sent(HCI_INQUIRY) == 4);
    check_sim();

    fresh0("search, radio never searches for long");
    M.inquiry_early = 1000;
    boot();
    bts_search(&S);
    run(32000);
    CHECK(S.state == BS_READY && strstr(S.status, "No devices found. The radio kept stopping its search early (20 times") != 0);
    check_sim();

    fresh0("search, nothing there");
    boot();
    bts_search(&S);
    run(32000);
    CHECK(S.state == BS_READY && strcmp(S.status, "No devices found. Put the device in pairing mode and search again.") == 0);

    fresh0("search, radio never reports the end");
    sim_add_keyboard(&M, 0);
    M.inquiry_never_ends = 1;
    boot();
    bts_search(&S);
    run(40000);
    CHECK(S.state == BS_READY && logged("no end-of-search from the radio") && S.found.count == 1);
    CHECK(!M.inquiring);
    check_sim();
    check_clean();
}

static void check_mouse_input(struct sim_dev *ms)
{
    nrec = 0;
    mouse_report(ms, 0, 5, -3, 0);
    CHECK(nrec == 1 && is_mouse(0, 5, -3, 0, 0, 0));
    mouse_report(ms, 0, -2047, 2047, 0);    /* the ends of 12 bits */
    CHECK(nrec == 2 && is_mouse(1, -2047, 2047, 0, 0, 0));
    mouse_report(ms, 0, 300, -300, 0);      /* beyond 8 bits */
    CHECK(nrec == 3 && is_mouse(2, 300, -300, 0, 0, 0));
    mouse_report(ms, 0, 0, 0, 1);
    mouse_report(ms, 0, 0, 0, -2);
    CHECK(nrec == 5 && is_mouse(3, 0, 0, 1, 0, 0) && is_mouse(4, 0, 0, -2, 0, 0));
    mouse_report(ms, 0x01, 0, 0, 0);        /* left down */
    mouse_report(ms, 0x03, 1, 0, 0);        /* right down while moving */
    mouse_report(ms, 0x02, 0, 0, 0);        /* left up */
    mouse_report(ms, 0x02, 0, 0, 0);        /* nothing new: nothing injected */
    mouse_report(ms, 0x1C, 0, 0, 0);        /* right up; middle, fourth and fifth down */
    mouse_report(ms, 0, 0, 0, 0);
    CHECK(nrec == 10);
    CHECK(is_mouse(5, 0, 0, 0, 1, 0) && is_mouse(6, 1, 0, 0, 2, 0) && is_mouse(7, 0, 0, 0, 0, 1));
    CHECK(is_mouse(8, 0, 0, 0, 0x1C, 2) && is_mouse(9, 0, 0, 0, 0, 0x1C));
}

static void test_add_mouse(void)
{
    struct sim_dev *ms;
    const struct bt_record *r;
    struct bt_found f;

    fresh0("add a mouse (Just Works), from a search");
    ms = sim_add_mouse(&M, 0);
    boot();
    bts_search(&S);
    run(3000);
    CHECK(S.found.count == 1);
    f = S.found.dev[0];                     /* no name yet: the search is still running */
    CHECK(bts_add(&S, &f) == 0 && S.state == BS_ADDING);
    RUN_UNTIL(S.state != BS_ADDING, 30000);
    run(200);
    CHECK(S.state == BS_READY && strcmp(S.status, "Test Mouse is added and connected.") == 0);
    CHECK(ops_sent(HCI_INQUIRY_CANCEL) == 1);       /* the search was stopped first */
    CHECK(dev_state(ms) == DS_CONNECTED && bts_connected_count(&S) == 1);
    CHECK(ms->connected && ms->encrypted && sim_dev_open(ms, PSM_HID_CTRL) && sim_dev_open(ms, PSM_HID_INTR));
    CHECK(!sim_dev_open(ms, PSM_SDP));              /* the SDP channel was closed again */
    CHECK(ms->mtu_seen == BT_L2CAP_MTU);
    CHECK(S.prompt.kind == BT_PROMPT_NONE && !(notified & BT_N_PROMPT));    /* Just Works asks nothing */
    CHECK(ms->sdp_requests > 4);                    /* the record came in pieces */
    CHECK(M.acl_fragments > 0);                     /* and our frames went out in pieces */
    r = stored(ms);
    CHECK(r && r->has_key && r->key_type == 4 && memcmp(r->key, ms->key, 16) == 0);
    CHECK(r && r->cod == 0x002580 && strcmp(r->name, "Test Mouse") == 0);  /* the name came from SDP */
    CHECK(r && r->desc_len == sim_mouse_desc_len && memcmp(r->desc, sim_mouse_desc, r->desc_len) == 0);
    CHECK(r && r->flags == (BT_RF_SDP | BT_RF_BOOT | BT_RF_RECONNECT | BT_RF_VCABLE | BT_RF_PNP));
    CHECK(r && r->vendor == 0x046D && r->product == 0xB001 && r->version == 0x0123);
    CHECK(!dev_of(ms)->boot && !ms->boot);          /* report protocol: no SET_PROTOCOL */
    CHECK(ms->last_ctrl_len == 0);
    check_mouse_input(ms);
    CHECK(S.acl_free == S.acl_total && M.acl_max <= (int)M.host_pkts);
    /* the log tells the story, and keeps the key to itself */
    CHECK(logged("cmd 0405 Create Connection") && logged("evt 03 Connection Complete"));
    CHECK(logged("evt 31 IO Capability Request") && logged("evt 18 Link Key Notification"));
    CHECK(logged("l2cap -> Connection Request") && logged("l2cap <- Configure Request"));
    CHECK(logged("sdp -> search 1124") && logged("ready, report protocol, mouse"));
    {
        char hex[16];
        snprintf(hex, sizeof(hex), "%02x %02x %02x", ms->key[0], ms->key[1], ms->key[2]);
        CHECK(!logged(hex));
    }
    check_sim();

    fresh0("add a mouse (legacy PIN 0000)");
    ms = sim_add_mouse(&M, 0);
    ms->ssp = 0;
    boot();
    CHECK(add_dev(ms, 0));
    CHECK(!(notified & BT_N_PROMPT));               /* 0000 was tried without asking */
    r = stored(ms);
    CHECK(r && r->has_key && r->key_type == 0 && memcmp(r->key, ms->key, 16) == 0);
    CHECK(ops_sent(HCI_PIN_CODE_REPLY) == 1 && ops_sent(HCI_IO_CAPABILITY_REPLY) == 0);
    CHECK(!logged("30 30 30 30"));                  /* the PIN is not in the log */
    check_mouse_input(ms);
    check_sim();

    fresh0("add a mouse, controller without simple pairing");
    ms = sim_add_mouse(&M, 0);
    M.no_ssp = 1;
    boot();
    CHECK(add_dev(ms, 0) && stored(ms) && stored(ms)->key_type == 0);
    check_mouse_input(ms);
    check_sim();

    fresh0("add a mouse whose PIN is not 0000");
    ms = sim_add_mouse(&M, 0);
    ms->ssp = 0;
    ms->pin = "1234";
    boot();
    CHECK(!add_dev(ms, 0));
    CHECK(S.state == BS_READY && strstr(S.status, "Could not add Test Mouse: its PIN is not 0000") != 0);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && store_count() == 0);
    CHECK(add_dev(ms, "1234"));                     /* the second time the user is asked */
    CHECK((notified & BT_N_PROMPT) && ops_sent(HCI_PIN_CODE_REPLY) == 2);
    check_mouse_input(ms);
    check_sim();

    fresh0("add a mouse with the BCM2046's buffers (1021 bytes x 8)");
    ms = sim_add_mouse(&M, 0);
    M.host_mtu = 1021;
    M.host_pkts = 8;
    M.air_mtu = 310;
    boot();
    CHECK(S.acl_mtu == BT_TX_MAX && S.acl_total == 8);
    CHECK(add_dev(ms, 0) && M.acl_fragments == 0);
    check_mouse_input(ms);
    check_sim();

    fresh0("add a mouse, one ACL buffer of 5 bytes at a time");
    ms = sim_add_mouse(&M, 0);
    M.host_mtu = 5;
    M.host_pkts = 1;
    M.air_mtu = 3;                                  /* the L2CAP header itself arrives in two pieces */
    boot();
    CHECK(add_dev(ms, 0) && M.acl_max == 1);
    check_mouse_input(ms);
    check_sim();

    fresh0("add a mouse that cannot encrypt");
    ms = sim_add_mouse(&M, 0);
    ms->ssp = 0;
    ms->no_encryption = 1;
    boot();
    CHECK(add_dev(ms, 0) && !ms->encrypted && logged("no encryption"));
    check_mouse_input(ms);
    check_sim();

    fresh0("add a mouse that answers pending, and refuses the first configuration");
    ms = sim_add_mouse(&M, 0);
    ms->conn_pending = 1;
    ms->cfg_refuse_first = 1;
    boot();
    CHECK(add_dev(ms, 0));
    check_mouse_input(ms);
    check_sim();
}

static void test_add_keyboard(void)
{
    struct sim_dev *kb;
    const struct bt_record *r;
    struct bt_found f;
    int i, n;

    fresh0("add a keyboard (Passkey Entry)");
    kb = sim_add_keyboard(&M, 0);
    sys_locks = LOCK_NUM;                           /* Num Lock is on when BtTray starts */
    boot();
    f = found_of(kb, 1);
    CHECK(bts_add(&S, &f) == 0);
    RUN_UNTIL(S.prompt.kind != BT_PROMPT_NONE, 5000);
    CHECK(S.prompt.kind == BT_PROMPT_PASSKEY && S.prompt.number == kb->passkey && S.prompt.number < 1000000);
    CHECK(S.prompt.keyboard && strcmp(S.prompt.name, "Test Keyboard") == 0 && (notified & BT_N_PROMPT));
    CHECK(S.state == BS_ADDING && kb->host_io == 1 && kb->host_auth == 0x05);
    RUN_UNTIL(S.state != BS_ADDING, 30000);         /* the "user" types it on the keyboard */
    run(200);
    CHECK(S.prompt.kind == BT_PROMPT_NONE);
    CHECK(dev_state(kb) == DS_CONNECTED && kb->encrypted);
    r = stored(kb);
    CHECK(r && r->has_key && r->key_type == 5 && r->desc_len == sim_kbd_desc_len);
    CHECK(r && (r->flags & BT_RF_CONNECTABLE) && r->vendor == 0x05AC);
    CHECK(dev_of(kb)->hid.has_keyboard && dev_of(kb)->hid.has_leds && !dev_of(kb)->hid.has_mouse);
    /* the keyboard learns the lock state at once */
    CHECK(kb->led_reports == 1 && kb->leds == LOCK_NUM);

    /* a letter: down and up, layout-dependent virtual key */
    nrec = 0;
    kbd_report(kb, 0, 0x04, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 'A', 0x1E, 0, 0) && is_key(1, 'A', 0x1E, 0, 1));
    CHECK(recs[0].flags & KF_LAYOUT);
    /* Shift and a letter in one report: Shift first; both gone: letter first */
    nrec = 0;
    kbd_report(kb, 0x02, 0x1D, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 4 && is_key(0, 0x10, 0x2A, 0, 0) && is_key(1, 'Z', 0x2C, 0, 0));
    CHECK(is_key(2, 'Z', 0x2C, 0, 1) && is_key(3, 0x10, 0x2A, 0, 1));
    /* extended keys: right arrow, Delete, right Alt, right Ctrl, keypad Enter, left Windows */
    nrec = 0;
    kbd_report(kb, 0x40 | 0x10 | 0x08, 0x4F, 0x4C, 0x58);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 12);
    CHECK(is_key(0, 0x5B, 0x5B, 1, 0) && is_key(1, 0x11, 0x1D, 1, 0) && is_key(2, 0x12, 0x38, 1, 0));
    CHECK(is_key(3, 0x2E, 0x53, 1, 0) && is_key(4, 0x27, 0x4D, 1, 0) && is_key(5, 0x0D, 0x1C, 1, 0));
    /* left Ctrl and right Shift are not extended */
    nrec = 0;
    kbd_report(kb, 0x01 | 0x20, 0, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 4 && is_key(0, 0x11, 0x1D, 0, 0) && is_key(1, 0x10, 0x36, 0, 0));
    /* rollover error: all key bytes 01. The keys stay as they were. */
    nrec = 0;
    kbd_report(kb, 0, 0x04, 0x05, 0);
    CHECK(nrec == 2);
    {
        u8 e[9] = { 1, 0, 0, 1, 1, 1, 1, 1, 1 };
        sim_dev_input(&M, kb, e, 9);
        run(20);
    }
    CHECK(nrec == 2);
    kbd_report(kb, 0, 0x05, 0, 0);                  /* A released, B still down */
    CHECK(nrec == 3 && is_key(2, 'A', 0x1E, 0, 1));
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 4 && is_key(3, 'B', 0x30, 0, 1));

    /* typematic: a held key repeats after 500 ms, every 33 ms; we generate it */
    nrec = 0;
    kbd_report(kb, 0, 0x1B, 0, 0);                  /* X down, at about t0 */
    run(460);
    CHECK(nrec == 1);                               /* nothing yet before the delay */
    run(60 + 990);                                  /* to 1.5 s after the press: 1 s of repeats */
    n = nrec - 1;
    CHECK(n >= 29 && n <= 32);
    for (i = 1; i < nrec; i++)
        CHECK(is_key(i, 'X', 0x2D, 0, 0));
    CHECK(recs[1].t - recs[0].t >= 495 && recs[1].t - recs[0].t <= 510);
    CHECK(recs[11].t - recs[1].t >= 320 && recs[11].t - recs[1].t <= 340);  /* ten repeats in a third of a second */
    kbd_report(kb, 0x02, 0x1B, 0, 0);               /* Shift joins: the repeat stops, as on a PC keyboard */
    n = nrec;
    run(700);
    CHECK(nrec == n);
    kbd_report(kb, 0, 0, 0, 0);
    n = nrec;
    run(1000);
    CHECK(nrec == n && is_key(n - 2, 'X', 0x2D, 0, 1) && is_key(n - 1, 0x10, 0x2A, 0, 1));
    /* a modifier alone does not repeat; the newest key is the one that does */
    nrec = 0;
    kbd_report(kb, 0x01, 0, 0, 0);
    run(1000);
    CHECK(nrec == 1);
    kbd_report(kb, 0x01, 0x06, 0, 0);
    kbd_report(kb, 0x01, 0x06, 0x19, 0);
    run(700);
    CHECK(nrec > 6 && is_key(nrec - 1, 'V', 0x2F, 0, 0) && is_key(4, 'V', 0x2F, 0, 0));
    kbd_report(kb, 0x01, 0x06, 0, 0);               /* V up: C does not start again */
    n = nrec;
    run(700);
    CHECK(nrec == n);
    kbd_report(kb, 0, 0, 0, 0);

    /* lock keys: the key is injected and the LED report follows */
    nrec = 0;
    kbd_report(kb, 0, 0x39, 0, 0);
    CHECK(nrec == 1 && is_key(0, 0x14, 0x3A, 0, 0));
    CHECK(kb->led_reports == 2 && kb->leds == (LOCK_NUM | LOCK_CAPS));
    sys_locks = LOCK_NUM | LOCK_CAPS;               /* Windows has toggled it too */
    run(1500);
    CHECK(nrec == 1 && kb->led_reports == 2);       /* held: no repeat, no second toggle */
    kbd_report(kb, 0, 0, 0, 0);
    /* keypad follows Num Lock: digits while on, arrows after it goes off */
    nrec = 0;
    kbd_report(kb, 0, 0x59, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 0x61, 0x4F, 0, 0) && is_key(1, 0x61, 0x4F, 0, 1));
    kbd_report(kb, 0, 0x53, 0, 0);                  /* Num Lock: scan 45, extended */
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(is_key(2, 0x90, 0x45, 1, 0) && kb->leds == LOCK_CAPS && kb->led_reports == 3);
    sys_locks = LOCK_CAPS;
    run(300);
    nrec = 0;
    kbd_report(kb, 0, 0x59, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 0x23, 0x4F, 0, 0) && is_key(1, 0x23, 0x4F, 0, 1));
    /* the lock state changes elsewhere (the computer's own keyboard): the LEDs follow */
    sys_locks = LOCK_SCROLL;
    run(300);
    CHECK(kb->leds == LOCK_SCROLL && kb->led_reports == 4);
    /* Pause is not extended and does not repeat */
    nrec = 0;
    kbd_report(kb, 0, 0x48, 0, 0);
    run(800);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 0x13, 0x45, 0, 0));

    /* the consumer-control report: volume up; it leaves the keys alone */
    nrec = 0;
    kbd_report(kb, 0, 0x04, 0, 0);
    consumer_report(kb, 0xE9);
    consumer_report(kb, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 4 && is_key(0, 'A', 0x1E, 0, 0) && is_key(1, 0xAF, 0x30, 1, 0));
    CHECK(is_key(2, 0xAF, 0x30, 1, 1) && is_key(3, 'A', 0x1E, 0, 1));
    consumer_report(kb, 0x3FF);                     /* a usage no key stands for */
    consumer_report(kb, 0);
    CHECK(nrec == 4);
    CHECK(logged("hid -> output report 01 03") && logged("evt 3b User Passkey Notification"));
    check_sim();

    fresh0("add a keyboard (legacy PIN)");
    kb = sim_add_keyboard(&M, 0);
    kb->ssp = 0;
    boot();
    f = found_of(kb, 1);
    CHECK(bts_add(&S, &f) == 0);
    RUN_UNTIL(S.prompt.kind != BT_PROMPT_NONE, 5000);
    CHECK(S.prompt.kind == BT_PROMPT_PIN && S.prompt.keyboard);
    run(8000);                                      /* the user takes a while */
    bts_pin(&S, "4821");
    CHECK(S.prompt.kind == BT_PROMPT_NONE);
    RUN_UNTIL(S.state != BS_ADDING, 30000);
    run(200);
    CHECK(dev_state(kb) == DS_CONNECTED && stored(kb) && stored(kb)->key_type == 0 && kb->encrypted);
    nrec = 0;
    kbd_report(kb, 0, 0x28, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 0x0D, 0x1C, 0, 0));
    CHECK(!logged("34 38 32 31"));
    check_sim();

    fresh0("add a keyboard (Numeric Comparison)");
    kb = sim_add_keyboard(&M, 0);
    kb->io_cap = 1;                                 /* it has a display and a yes key */
    boot();
    f = found_of(kb, 1);
    CHECK(bts_add(&S, &f) == 0);
    RUN_UNTIL(S.prompt.kind != BT_PROMPT_NONE, 5000);
    CHECK(S.prompt.kind == BT_PROMPT_CONFIRM && S.prompt.number == kb->passkey);
    bts_confirm(&S, 1);
    RUN_UNTIL(S.state != BS_ADDING, 30000);
    run(200);
    CHECK(dev_state(kb) == DS_CONNECTED && stored(kb) && stored(kb)->key_type == 5);
    check_sim();
}

/* Boot protocol is the fallback when the descriptor is missing or useless. */
static void test_boot(void)
{
    static const u8 useless[] = { 0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00,
                                  0x75, 0x08, 0x95, 0x10, 0x09, 0x02, 0x81, 0x02, 0xC0 };  /* vendor data only */
    static const u8 absurd[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x75, 0x20, 0x96, 0xFF, 0xFF,
                                 0x09, 0x30, 0x81, 0x06, 0xC0 };                           /* 65535 x 32 bits */
    struct sim_dev *ms, *kb;

    fresh0("boot protocol: a mouse whose descriptor says nothing useful");
    ms = sim_add_mouse(&M, 0);
    ms->desc = useless;
    ms->desc_len = sizeof(useless);
    boot();
    CHECK(add_dev(ms, 0) && ms->boot && dev_of(ms)->boot && ms->last_ctrl[0] == 0x70);
    CHECK(logged("hid -> SET_PROTOCOL boot") && logged("hid <- handshake 0 (successful)"));
    nrec = 0;
    {
        u8 r[4] = { 2, 0x01, 0xFB, 0x07 };          /* boot mouse: buttons, X, Y */
        u8 w[5] = { 2, 0x00, 0x00, 0x00, 0xFF };    /* with the wheel byte some mice add */
        sim_dev_input(&M, ms, r, 4);
        run(20);
        sim_dev_input(&M, ms, w, 5);
        run(20);
    }
    CHECK(nrec == 2 && is_mouse(0, -5, 7, 0, 1, 0) && is_mouse(1, 0, 0, -1, 0, 1));
    check_sim();

    fresh0("boot protocol: a keyboard with an absurd descriptor");
    kb = sim_add_keyboard(&M, 0);
    kb->desc = absurd;
    kb->desc_len = sizeof(absurd);
    boot();
    CHECK(add_dev(kb, 0) && kb->boot && dev_of(kb)->boot);
    nrec = 0;
    kbd_report(kb, 0x02, 0x04, 0, 0);
    kbd_report(kb, 0, 0x39, 0, 0);
    CHECK(nrec == 5 && is_key(0, 0x10, 0x2A, 0, 0) && is_key(1, 'A', 0x1E, 0, 0) && is_key(4, 0x14, 0x3A, 0, 0));
    CHECK(kb->leds == LOCK_CAPS);                   /* LEDs work in boot protocol too */
    kbd_report(kb, 0, 0, 0, 0);
    /* reconnection sets boot protocol again: a device starts in report protocol */
    sim_dev_sleep(&M, kb);
    run(1000);
    CHECK(dev_state(kb) == DS_IDLE && !kb->boot);
    sim_dev_connect(&M, kb);
    run(3000);
    CHECK(dev_state(kb) == DS_CONNECTED && kb->boot);
    nrec = 0;
    kbd_report(kb, 0, 0x05, 0, 0);
    CHECK(nrec == 1 && is_key(0, 'B', 0x30, 0, 0));
    check_sim();

    fresh0("boot protocol: a device without an SDP server");
    ms = sim_add_mouse(&M, 0);
    ms->no_sdp = 1;
    boot();
    CHECK(add_dev(ms, 0) && ms->boot && stored(ms) && stored(ms)->desc_len == 0 && stored(ms)->flags == 0);
    check_sim();

    fresh0("boot protocol: a device without a HID record");
    ms = sim_add_mouse(&M, 0);
    ms->no_hid_record = 1;
    boot();
    CHECK(add_dev(ms, 0) && ms->boot);
    check_sim();

    fresh0("no descriptor and no boot protocol: refused cleanly");
    ms = sim_add_mouse(&M, 0);
    ms->desc = useless;
    ms->desc_len = sizeof(useless);
    ms->has_boot = 0;
    boot();
    CHECK(!add_dev(ms, 0) && strstr(S.status, "cannot be used and it has no boot protocol") != 0);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && store_count() == 0);
    check_sim();

    fresh0("a record without the Device ID");
    ms = sim_add_mouse(&M, 0);
    ms->no_pnp = 1;
    boot();
    CHECK(add_dev(ms, 0) && !ms->boot && stored(ms) && !(stored(ms)->flags & BT_RF_PNP) && stored(ms)->vendor == 0);
    check_sim();
}

static void test_reconnect(void)
{
    struct sim_dev *ms, *kb;

    fresh0("sleep and reconnect: the device closes its channels, then pages us");
    kb = sim_add_keyboard(&M, 0);
    boot();
    CHECK(add_dev(kb, 0));
    nrec = 0;
    kbd_report(kb, 0x02, 0x04, 0, 0);               /* Shift+A held while it goes */
    CHECK(nrec == 2);
    sim_dev_sleep(&M, kb);
    run(1000);
    CHECK(nrec == 4 && is_key(2, 'A', 0x1E, 0, 1) && is_key(3, 0x10, 0x2A, 0, 1));  /* nothing stays down */
    CHECK(dev_state(kb) == DS_IDLE && bts_connected_count(&S) == 0 && used_devs() == 1);
    check_clean();
    run(60000);
    kb->sdp_requests = 0;
    saves = 0;
    sim_dev_connect(&M, kb);
    run(3000);
    CHECK(dev_state(kb) == DS_CONNECTED && kb->encrypted && kb->connect_refused == 0);
    CHECK(M.accept_role == 0);
    CHECK(kb->sdp_requests == 0 && saves == 0);     /* everything needed was stored */
    CHECK(ops_sent(HCI_LINK_KEY_REPLY) == 1);
    CHECK(sim_dev_open(kb, PSM_HID_CTRL) && sim_dev_open(kb, PSM_HID_INTR));
    CHECK(logged("Connection Response id") && logged("01 00 01 00"));   /* it was told "pending" first */
    CHECK(S.state == BS_READY && S.prompt.kind == BT_PROMPT_NONE);      /* the user did nothing */
    nrec = 0;
    kbd_report(kb, 0, 0x2C, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 0x20, 0x39, 0, 0));
    CHECK(kb->led_reports == 2);                    /* LEDs again after the reconnection */
    check_sim();

    scenario = "reconnect: the link just drops, three times";
    scenarios++;
    {
        int i;
        for (i = 0; i < 3; i++) {
            sim_dev_drop(&M, kb, 0x08);
            run(500);
            CHECK(dev_state(kb) == DS_IDLE);
            check_clean();
            sim_dev_connect(&M, kb);
            run(3000);
            CHECK(dev_state(kb) == DS_CONNECTED);
        }
        CHECK(kb->links == 5);
    }
    check_sim();

    fresh0("reconnect: a device that secures the link itself");
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(ms, 0));
    sim_dev_sleep(&M, ms);
    run(1000);
    ms->self_secure = 1;
    sim_dev_connect(&M, ms);
    run(3000);
    CHECK(dev_state(ms) == DS_CONNECTED && ms->encrypted);
    check_mouse_input(ms);
    check_sim();

    fresh0("reconnect: a device that waits for the host to open the channels");
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(ms, 0));
    sim_dev_sleep(&M, ms);
    run(1000);
    ms->lazy = 1;
    sim_dev_connect(&M, ms);
    run(2000);
    CHECK(dev_state(ms) == DS_CHANNELS);            /* we give it time first */
    run(4000);
    CHECK(dev_state(ms) == DS_CONNECTED);
    check_mouse_input(ms);
    check_sim();

    fresh0("reconnect: the user connects to a keyboard that waits for us");
    kb = sim_add_keyboard(&M, 0);
    boot();
    CHECK(add_dev(kb, 0));
    sim_dev_sleep(&M, kb);
    run(1000);
    kb->sdp_requests = 0;
    CHECK(bts_connect(&S, kb->addr) == 0);
    run(3000);
    CHECK(dev_state(kb) == DS_CONNECTED && kb->sdp_requests == 0 && strcmp(S.status, "Test Keyboard is connected.") == 0);
    sim_dev_sleep(&M, kb);
    run(1000);
    kb->in_range = 0;
    CHECK(bts_connect(&S, kb->addr) == 0);
    run(7000);
    CHECK(dev_state(kb) == DS_IDLE && strstr(S.status, "Test Keyboard did not answer.") != 0);
    check_clean();
    check_sim();

    fresh0("reconnect: a stranger pages us");
    kb = sim_add_keyboard(&M, 0);
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(kb, 0));
    sim_dev_connect(&M, ms);                        /* never paired */
    run(1000);
    CHECK(!ms->connected && ms->connect_refused == 0x0F && M.rejected == 1);
    CHECK(dev_state(kb) == DS_CONNECTED);
    check_sim();
}

static void test_restart(void)
{
    struct sim_dev *ms, *kb;

    fresh0("restart: paired devices come back from the store");
    ms = sim_add_mouse(&M, 0);
    kb = sim_add_keyboard(&M, 0);
    boot();
    CHECK(add_dev(ms, 0) && add_dev(kb, 0) && store_count() == 2);
    /* Windows restarts: the radio is reset, BtTray starts with what is stored */
    loglen = 0;
    logbuf[0] = 0;
    M.ncmds = 0;
    boot();
    CHECK(S.state == BS_READY && used_devs() == 2 && !ms->connected && !kb->connected);
    CHECK(dev_state(ms) == DS_IDLE && dev_state(kb) == DS_IDLE && M.scan_enable == 2);
    check_clean();
    ms->sdp_requests = kb->sdp_requests = 0;
    sim_dev_connect(&M, kb);
    sim_dev_connect(&M, ms);
    run(3000);
    CHECK(dev_state(ms) == DS_CONNECTED && dev_state(kb) == DS_CONNECTED);
    CHECK(ms->sdp_requests == 0 && kb->sdp_requests == 0 && ops_sent(HCI_PIN_CODE_REPLY) == 0);
    CHECK(ops_sent(HCI_IO_CAPABILITY_REPLY) == 0 && S.prompt.kind == BT_PROMPT_NONE);
    check_mouse_input(ms);
    nrec = 0;
    kbd_report(kb, 0, 0x04, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 'A', 0x1E, 0, 0));
    check_sim();

    scenario = "restart: the radio stops answering and is brought up again";
    scenarios++;
    M.dead = 1;
    bts_search(&S);
    run(10000);
    CHECK(S.dead);
    M.dead = 0;
    boot();                                         /* what engine.c does when the stack reports the radio dead */
    CHECK(S.state == BS_READY && used_devs() == 2);
    sim_dev_connect(&M, ms);
    run(3000);
    CHECK(dev_state(ms) == DS_CONNECTED);
    check_sim();
}

/* The device vanishes at every stage of being added, in two ways: the link
 * drops, or the link stays up and the device says nothing more. Each time
 * the attempt must end by itself with nothing left open, and a second
 * attempt with the device back must work. */
static void test_vanish(void)
{
    static const char *const stage_name[] = { "paging", "authentication", "pairing", "encryption", "SDP connect",
        "SDP query", "SDP continuation", "HID control", "HID configuration", "HID interrupt", "SET_PROTOCOL" };
    static const u8 useless[] = { 0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x09, 0x02, 0x75, 0x08, 0x95, 0x01,
                                  0x81, 0x02, 0xC0 };
    int kind, st, mute;
    static char name[100];

    for (kind = 0; kind < 2; kind++)
        for (st = ST_NONE; st < ST_COUNT; st++)
            for (mute = 0; mute < 2; mute++) {
                struct sim_dev *d;
                if (st == ST_NONE && mute)
                    continue;
                snprintf(name, sizeof(name), "%s vanishes during %s (%s)", kind ? "keyboard, legacy PIN," : "mouse",
                         stage_name[st], mute ? "goes silent" : "link drops");
                fresh0(name);
                scenarios--;
                d = kind ? sim_add_keyboard(&M, 0) : sim_add_mouse(&M, 0);
                if (kind)
                    d->ssp = 0;
                if (st == ST_SET_PROTOCOL) {
                    d->desc = useless;
                    d->desc_len = sizeof(useless);
                }
                if (st == ST_NONE)
                    d->in_range = 0;                /* it is not there at all */
                d->vanish_at = st;
                d->vanish_mute = mute;
                boot();
                CHECK(!add_dev(d, "4821"));
                CHECK(d->vanish_at == ST_NONE);     /* it did get that far */
                CHECK(S.state == BS_READY && strncmp(S.status, "Could not add", 13) == 0);
                run(6000);
                check_clean();
                CHECK(used_devs() == 0 && store_count() == 0);
                check_sim();
                /* it is back */
                d->in_range = 1;
                d->mute = 0;
                d->pairable = 1;
                d->has_key = 0;
                CHECK(add_dev(d, "4821"));
                CHECK(dev_state(d) == DS_CONNECTED && store_count() == 1);
                check_sim();
            }
    scenario = "a device vanishes at each of 11 stages of being added, 2 ways, mouse and keyboard";
    scenarios++;
}

static void test_pairing_failures(void)
{
    struct sim_dev *kb, *ms;
    struct bt_found f;

    fresh0("pairing: wrong PIN, then the right one");
    kb = sim_add_keyboard(&M, 0);
    kb->ssp = 0;
    boot();
    CHECK(!add_dev(kb, "1111"));
    CHECK(S.state == BS_READY && strstr(S.status, "Could not add Test Keyboard: pairing failed (a wrong PIN") != 0);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && store_count() == 0 && !kb->has_key);
    CHECK(add_dev(kb, "4821") && store_count() == 1);
    check_sim();

    fresh0("pairing: the user gives up at the PIN question");
    kb = sim_add_keyboard(&M, 0);
    kb->ssp = 0;
    boot();
    CHECK(!add_dev(kb, 0));
    CHECK(strstr(S.status, "pairing was refused or stopped") != 0 && ops_sent(HCI_PIN_CODE_NEG_REPLY) == 1);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && add_dev(kb, "4821"));
    check_sim();

    fresh0("pairing: wrong passkey typed on the keyboard");
    kb = sim_add_keyboard(&M, 0);
    kb->passkey_mode = 1;
    boot();
    CHECK(!add_dev(kb, 0) && strstr(S.status, "pairing failed") != 0);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && S.prompt.kind == BT_PROMPT_NONE);
    kb->passkey_mode = 0;
    CHECK(add_dev(kb, 0));
    check_sim();

    fresh0("pairing: the passkey is never typed");
    kb = sim_add_keyboard(&M, 0);
    kb->passkey_mode = 2;
    boot();
    CHECK(!add_dev(kb, 0) && strstr(S.status, "LMP response timeout") != 0);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && S.prompt.kind == BT_PROMPT_NONE);
    check_sim();

    fresh0("pairing: the user stops while the passkey is shown");
    kb = sim_add_keyboard(&M, 0);
    kb->passkey_mode = 2;
    boot();
    f = found_of(kb, 1);
    CHECK(bts_add(&S, &f) == 0);
    RUN_UNTIL(S.prompt.kind == BT_PROMPT_PASSKEY, 5000);
    bts_add_cancel(&S);
    CHECK(S.prompt.kind == BT_PROMPT_NONE);
    run(1000);
    CHECK(S.state == BS_READY && strcmp(S.status, "Adding Test Keyboard was stopped.") == 0);
    check_clean();
    CHECK(used_devs() == 0);
    kb->passkey_mode = 0;
    CHECK(add_dev(kb, 0));
    check_sim();

    fresh0("pairing: the user stops while the device is being paged");
    kb = sim_add_keyboard(&M, 0);
    boot();
    f = found_of(kb, 1);
    CHECK(bts_add(&S, &f) == 0);
    run(20);
    bts_add_cancel(&S);
    run(2000);
    CHECK(S.state == BS_READY && !kb->connected && kb->links == 1);     /* the link came up and was closed */
    check_clean();
    CHECK(used_devs() == 0 && add_dev(kb, 0));
    check_sim();

    fresh0("pairing: Numeric Comparison refused by the user, then on the device");
    kb = sim_add_keyboard(&M, 0);
    kb->io_cap = 1;
    boot();
    f = found_of(kb, 1);
    CHECK(bts_add(&S, &f) == 0);
    RUN_UNTIL(S.prompt.kind == BT_PROMPT_CONFIRM, 5000);
    bts_confirm(&S, 0);
    RUN_UNTIL(S.state != BS_ADDING, 30000);
    CHECK(strncmp(S.status, "Could not add", 13) == 0 && ops_sent(HCI_USER_CONFIRM_NEG_REPLY) == 1);
    run(1000);
    check_clean();
    kb->refuse_confirm = 1;
    CHECK(!add_dev(kb, 0));
    run(1000);
    check_clean();
    CHECK(used_devs() == 0);
    kb->refuse_confirm = 0;
    CHECK(add_dev(kb, 0));
    check_sim();

    fresh0("pairing: Just Works refused by the device");
    ms = sim_add_mouse(&M, 0);
    ms->refuse_confirm = 1;
    boot();
    CHECK(!add_dev(ms, 0));
    run(1000);
    check_clean();
    CHECK(used_devs() == 0);
    check_sim();

    fresh0("pairing: the device is not in pairing mode");
    ms = sim_add_mouse(&M, 0);
    boot();
    ms->pairable = 0;
    CHECK(!add_dev(ms, 0) && strncmp(S.status, "Could not add", 13) == 0);
    run(1000);
    check_clean();
    check_sim();

    fresh0("pairing: a keyboard that cannot encrypt is refused");
    kb = sim_add_keyboard(&M, 0);
    kb->ssp = 0;
    kb->no_encryption = 1;
    boot();
    CHECK(!add_dev(kb, "4821") && strstr(S.status, "could not be encrypted") != 0);
    run(1000);
    check_clean();
    CHECK(used_devs() == 0 && store_count() == 0);
    check_sim();

    fresh0("pairing: nobody may pair unasked");
    ms = sim_add_mouse(&M, 0);
    kb = sim_add_keyboard(&M, 0);
    boot();
    CHECK(add_dev(ms, 0));
    /* A paired device reconnects without its key and wants to pair anew. */
    sim_dev_sleep(&M, ms);
    run(1000);
    sim_dev_factory_reset(ms);
    ms->self_secure = 1;                            /* it starts the authentication */
    sim_dev_connect(&M, ms);
    run(3000);
    CHECK(ops_sent(HCI_IO_CAPABILITY_REPLY) == 1);  /* only the one from adding it */
    CHECK(ops_sent(HCI_IO_CAPABILITY_NEG_REPLY) + ops_sent(HCI_LINK_KEY_REPLY) >= 1);
    CHECK(dev_state(ms) == DS_IDLE && !ms->connected);
    check_clean();
    check_sim();
}

static void test_key_rejected(void)
{
    struct sim_dev *ms;

    fresh0("stored key rejected: the device was reset");
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(ms, 0) && stored(ms)->has_key);
    sim_dev_sleep(&M, ms);
    run(1000);
    sim_dev_factory_reset(ms);
    alerts = 0;
    sim_dev_connect(&M, ms);
    run(3000);
    CHECK(!ms->connected && dev_state(ms) == DS_IDLE);
    CHECK(stored(ms) && !stored(ms)->has_key);                      /* the key is gone from the store */
    CHECK(!dev_of(ms)->rec.has_key && strcmp(bts_dev_state_text(dev_of(ms)), "Pair again") == 0);
    CHECK(alerts == 1 && strstr(S.status, "Test Mouse no longer accepts this computer") != 0);
    check_clean();
    /* without a key it is a stranger */
    sim_dev_connect(&M, ms);
    run(1000);
    CHECK(!ms->connected && ms->connect_refused == 0x0F);
    /* pairing again works, in the same slot */
    CHECK(add_dev(ms, 0) && used_devs() == 1 && stored(ms)->has_key && memcmp(stored(ms)->key, ms->key, 16) == 0);
    check_mouse_input(ms);
    check_sim();

    fresh0("stored key rejected: the device has another key");
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(ms, 0));
    sim_dev_sleep(&M, ms);
    run(1000);
    ms->key[5] ^= 0x55;
    alerts = 0;
    sim_dev_connect(&M, ms);
    run(3000);
    CHECK(!ms->connected && alerts == 1 && !stored(ms)->has_key);
    check_clean();
    check_sim();

    fresh0("adding a paired device again forgets the old key first");
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(ms, 0));
    sim_dev_sleep(&M, ms);
    run(1000);
    sim_dev_factory_reset(ms);
    ms->in_range = 0;
    CHECK(!add_dev(ms, 0));                         /* it is not there: the attempt fails */
    run(1000);
    CHECK(used_devs() == 1 && stored(ms) && !stored(ms)->has_key);  /* still listed, without a key */
    ms->in_range = 1;
    CHECK(add_dev(ms, 0) && used_devs() == 1);
    check_sim();
}

static void test_many(void)
{
    struct sim_dev *d[6];
    struct bt_found f;
    int i;

    fresh0("two devices at once, then four, then one too many");
    d[0] = sim_add_mouse(&M, 0);
    d[1] = sim_add_keyboard(&M, 0);
    d[2] = sim_add_mouse(&M, 1);
    d[3] = sim_add_keyboard(&M, 1);
    d[4] = sim_add_mouse(&M, 2);
    d[5] = sim_add_keyboard(&M, 2);
    d[3]->ssp = 0;
    boot();
    CHECK(add_dev(d[0], 0) && add_dev(d[1], 0));
    /* both at work, reports interleaved */
    nrec = 0;
    for (i = 0; i < 20; i++) {
        u8 m[6] = { 2, 0, 1, 0, 0, 0 }, k[9] = { 1, 0, 0, 0, 0, 0, 0, 0, 0 };
        k[3] = (u8)(i & 1 ? 0x04 : 0);
        sim_dev_input(&M, d[0], m, 6);
        sim_dev_input(&M, d[1], k, 9);
        run(10);
    }
    {
        int moves = 0, keys = 0;
        for (i = 0; i < nrec; i++) {
            moves += !recs[i].key && recs[i].dx == 1;
            keys += recs[i].key && recs[i].vk == 'A';
        }
        CHECK(moves == 20 && keys == 19);
    }
    /* a mouse drags while a key repeats: the key's device goes, the repeat stops, the mouse stays */
    kbd_report(d[1], 0, 0x07, 0, 0);
    mouse_report(d[0], 1, 0, 0, 0);
    run(800);
    sim_dev_drop(&M, d[1], 0x08);
    run(100);
    nrec = 0;
    run(500);
    CHECK(nrec == 0 && dev_state(d[0]) == DS_CONNECTED && dev_state(d[1]) == DS_IDLE);
    mouse_report(d[0], 0, 0, 0, 0);
    CHECK(nrec == 1 && is_mouse(0, 0, 0, 0, 0, 1));
    sim_dev_connect(&M, d[1]);
    run(3000);
    CHECK(dev_state(d[1]) == DS_CONNECTED);

    CHECK(add_dev(d[2], 0) && add_dev(d[3], "4821"));
    CHECK(bts_connected_count(&S) == 4 && used_devs() == 4 && store_count() == 4);
    for (i = 0; i < BT_MAX_CHAN; i++)
        CHECK((S.chan[i].state == LC_OPEN) == (i < 8) || S.chan[i].state == LC_FREE);
    check_mouse_input(d[0]);
    check_mouse_input(d[2]);
    nrec = 0;
    kbd_report(d[1], 0, 0x04, 0, 0);
    kbd_report(d[3], 0, 0x05, 0, 0);
    kbd_report(d[1], 0, 0, 0, 0);
    kbd_report(d[3], 0, 0, 0, 0);
    CHECK(nrec == 4 && is_key(0, 'A', 0x1E, 0, 0) && is_key(1, 'B', 0x30, 0, 0) && is_key(2, 'A', 0x1E, 0, 1));
    /* a lock key on one keyboard lights the LED on both */
    i = d[3]->led_reports;
    kbd_report(d[1], 0, 0x39, 0, 0);
    kbd_report(d[1], 0, 0, 0, 0);
    CHECK(d[1]->leds == LOCK_CAPS && d[3]->leds == LOCK_CAPS && d[3]->led_reports == i + 1);

    /* the fifth: no room, said at once, nothing sent */
    f = found_of(d[4], 1);
    i = M.ncmds;
    CHECK(bts_add(&S, &f) == -1 && S.state == BS_READY && M.ncmds == i);
    CHECK(strcmp(S.status, "There is room for 4 devices. Remove one first.") == 0);
    sim_dev_connect(&M, d[4]);
    run(1000);
    CHECK(!d[4]->connected && d[4]->connect_refused == 0x0F);
    CHECK(bts_connected_count(&S) == 4);
    /* one is removed: there is room again, for the sixth too */
    CHECK(bts_remove(&S, d[0]->addr) == 0);
    run(1000);
    CHECK(used_devs() == 3 && store_count() == 3 && d[0]->unplugged && !d[0]->connected);
    CHECK(add_dev(d[5], 0) && bts_connected_count(&S) == 4);
    f = found_of(d[4], 1);
    CHECK(bts_add(&S, &f) == -1);
    /* all four go and come back */
    for (i = 1; i < 6; i++)
        if (d[i]->connected)
            sim_dev_sleep(&M, d[i]);
    run(1000);
    check_clean();
    for (i = 1; i < 6; i++)
        sim_dev_connect(&M, d[i]);
    run(4000);
    CHECK(bts_connected_count(&S) == 4 && !d[4]->connected);
    check_sim();
}

/* A device that is no mouse or keyboard (headphones) can be paired: the
 * link, the pairing, the key, the encryption and a look at its services are
 * the same for every kind of device, and that is what it is good for here.
 * Nothing is done with it after that. */
static void test_other(void)
{
    struct sim_dev *hp, *ms;
    struct bt_dev *b;

    fresh0("headphones: paired, asked what they offer, connected and not used");
    hp = sim_add_headphones(&M, 0);
    ms = sim_add_mouse(&M, 1);
    boot();
    saves = 0;
    CHECK(add_dev(hp, 0));
    b = dev_of(hp);
    CHECK(b && b->state == DS_CONNECTED && (b->rec.flags & BT_RF_OTHER) && b->rec.has_key && hp->encrypted);
    CHECK(b && b->ctrl == BT_NO_CHAN && b->intr == BT_NO_CHAN);
    CHECK(saves == 1 && store_count() == 1 && S.state == BS_READY && S.prompt.kind == BT_PROMPT_NONE);
    CHECK(hp->sdp_requests >= 1 && !sim_dev_open(hp, PSM_SDP));
    CHECK(logged("sdp -> search 0100") && !logged("sdp -> search 1124"));
    CHECK(logged("service 110b Audio Sink (music)") && logged("service 111e Hands-Free") &&
          logged("service 1203 Generic Audio") && logged("service 110e Remote Control"));
    CHECK(log_count("service 110b") == 1);          /* listed twice by the device, kept once */
    CHECK(strstr(S.status, "is paired. It offers: Audio Sink (music), Hands-Free") != 0 &&
          strstr(S.status, "can only use mice and keyboards") != 0);
    CHECK(strcmp(bts_dev_state_text(b), "Connected, not used") == 0);
    CHECK(bts_connected_count(&S) == 0);            /* the tray counts what can be used */
    /* its reports, if it sent any, would have nowhere to go; a mouse beside it works */
    CHECK(add_dev(ms, 0) && bts_connected_count(&S) == 1);
    nrec = 0;
    mouse_report(ms, 1, 3, -2, 0);
    CHECK(nrec >= 1);
    check_sim();

    scenario = "headphones: switched off and on, they come back by themselves";
    scenarios++;
    sim_dev_drop(&M, hp, 0x13);
    run(1000);
    CHECK(dev_state(hp) == DS_IDLE && strcmp(bts_dev_state_text(dev_of(hp)), "Paired, not usable") == 0);
    hp->sdp_requests = 0;
    hp->refused = 0;
    sim_dev_connect(&M, hp);
    run(3000);
    CHECK(dev_state(hp) == DS_CONNECTED && hp->encrypted && hp->connect_refused == 0);
    CHECK(hp->sdp_requests == 0);
    CHECK(hp->refused == 2);                        /* its audio channel: "no such service here" */
    CHECK(hp->connected);                           /* and the link stays all the same */
    CHECK(S.state == BS_READY && S.prompt.kind == BT_PROMPT_NONE);
    check_sim();

    scenario = "headphones: the user connects, then removes them";
    scenarios++;
    sim_dev_drop(&M, hp, 0x13);
    run(500);
    CHECK(bts_connect(&S, hp->addr) == 0);
    run(5000);
    CHECK(dev_state(hp) == DS_CONNECTED && strstr(S.status, "This version cannot use it") != 0);
    CHECK(bts_remove(&S, hp->addr) == 0);
    run(1000);
    CHECK(!hp->connected && dev_of(hp) == 0 && store_count() == 1);
    sim_dev_connect(&M, hp);
    run(2000);
    CHECK(!hp->connected);                          /* removed: not let in again */
    sim_dev_sleep(&M, ms);
    run(1000);
    check_clean();
    check_sim();

    fresh0("headphones that do not answer the question about their services");
    hp = sim_add_headphones(&M, 0);
    hp->no_sdp = 1;
    boot();
    CHECK(add_dev(hp, 0));
    CHECK(strstr(S.status, "is paired. This version can only use mice and keyboards") != 0);
    CHECK(logged("did not say which services"));
    sim_dev_drop(&M, hp, 0x13);
    run(500);
    check_clean();
    check_sim();
}

static void test_remove(void)
{
    struct sim_dev *ms, *kb;

    fresh0("remove a connected device");
    ms = sim_add_mouse(&M, 0);
    kb = sim_add_keyboard(&M, 0);
    boot();
    CHECK(add_dev(ms, 0) && add_dev(kb, 0));
    kbd_report(kb, 0, 0x04, 0, 0);
    nrec = 0;
    CHECK(bts_remove(&S, kb->addr) == 0);
    CHECK(deletes == 1 && !stored(kb) && store_count() == 1);       /* the key is gone at once */
    CHECK(nrec == 1 && is_key(0, 'A', 0x1E, 0, 1));                 /* its held key is released */
    CHECK(dev_of(kb) && !bts_dev_listed(dev_of(kb)));               /* and it is off the list */
    run(1000);
    CHECK(!kb->connected && kb->unplugged && !dev_of(kb) && used_devs() == 1);
    CHECK(strcmp(S.status, "Test Keyboard is removed.") == 0);
    /* it cannot come back */
    kb->has_key = 1;                                /* even if it kept its key */
    sim_dev_connect(&M, kb);
    run(1000);
    CHECK(!kb->connected && kb->connect_refused == 0x0F);
    CHECK(dev_state(ms) == DS_CONNECTED);
    check_mouse_input(ms);
    CHECK(bts_remove(&S, kb->addr) == -1);
    check_sim();

    scenario = "remove a device that is not connected, and stay removed after a restart";
    scenarios++;
    sim_dev_sleep(&M, ms);
    run(1000);
    CHECK(bts_remove(&S, ms->addr) == 0 && used_devs() == 0 && store_count() == 0);
    check_clean();
    boot();
    CHECK(used_devs() == 0);
    sim_dev_connect(&M, ms);
    run(1000);
    CHECK(!ms->connected && ms->connect_refused == 0x0F);
    check_sim();

    fresh0("the device ends the pairing (virtual cable unplug)");
    ms = sim_add_mouse(&M, 0);
    boot();
    CHECK(add_dev(ms, 0));
    alerts = 0;
    sim_dev_unplug(&M, ms);
    run(1000);
    CHECK(!ms->connected && used_devs() == 0 && store_count() == 0 && alerts == 1);
    CHECK(strstr(S.status, "has ended its pairing") != 0);
    check_clean();
    check_sim();
}

/* --------------------------------------------- broken and hostile input */

static u32 fuzz_seed = 1;
static unsigned fz(void)
{
    fuzz_seed = fuzz_seed * 1664525u + 1013904223u;
    return fuzz_seed >> 10;
}

static void test_hostile(void)
{
    struct sim_dev *ms, *kb;
    struct bt_dev *bm;
    u8 b[1300];
    unsigned i, ccid, icid;
    int n, repairs = 0;

    fresh0("hostile: broken ACL packets and L2CAP frames");
    ms = sim_add_mouse(&M, 0);
    kb = sim_add_keyboard(&M, 0);
    M.air_mtu = 300;
    boot();
    CHECK(add_dev(ms, 0) && add_dev(kb, 0));
    bm = dev_of(ms);
    ccid = S.chan[bm->ctrl].lcid;
    icid = S.chan[bm->intr].lcid;

    /* ACL: too short, wrong length field, unknown handle, broadcast, bad boundary flag */
    b[0] = (u8)ms->handle;
    b[1] = 0x20;
    sim_raw_acl(&M, b, 1);
    sim_raw_acl(&M, b, 3);
    put16(b + 2, 500);
    sim_raw_acl(&M, b, 10);
    put16(b + 2, 2);
    sim_raw_acl(&M, b, 10);
    put16(b, 0x2FFF);
    put16(b + 2, 6);
    sim_raw_acl(&M, b, 10);
    put16(b, ms->handle | 0x8000 | 0x2000);
    sim_raw_acl(&M, b, 10);
    put16(b, ms->handle | 0x3000);
    put16(b + 2, 0);
    sim_raw_acl(&M, b, 4);
    /* a continuation with no start; a start that announces 100 bytes and brings 10; then a new start */
    put16(b, ms->handle | 0x1000);
    put16(b + 2, 6);
    sim_raw_acl(&M, b, 10);
    put16(b, ms->handle | 0x2000);
    put16(b + 2, 14);
    put16(b + 4, 100);
    put16(b + 6, icid);
    sim_raw_acl(&M, b, 18);
    /* a frame longer than its own length field, in two packets */
    put16(b + 4, 8);
    sim_raw_acl(&M, b, 18);
    put16(b, ms->handle | 0x1000);
    sim_raw_acl(&M, b, 18);
    /* a frame of 2000 bytes, and its continuations */
    put16(b, ms->handle | 0x2000);
    put16(b + 2, 300);
    put16(b + 4, 2000);
    sim_raw_acl(&M, b, 304);
    put16(b, ms->handle | 0x1000);
    for (i = 0; i < 6; i++)
        sim_raw_acl(&M, b, 304);
    /* a frame that fits by its length field and then brings more than that */
    put16(b, ms->handle | 0x2000);
    put16(b + 2, 300);
    put16(b + 4, 672);
    put16(b + 6, icid);
    sim_raw_acl(&M, b, 304);
    put16(b, ms->handle | 0x1000);
    sim_raw_acl(&M, b, 304);
    sim_raw_acl(&M, b, 304);
    sim_raw_acl(&M, b, 304);
    /* one byte at a time: header split over four packets, zero-length packets between */
    {
        static const u8 frame[] = { 0x07, 0x00, 0x00, 0x00, 0xA1, 0x02, 0x00, 0x07, 0x00, 0x00, 0x00 };
        unsigned fl = sizeof(frame);
        u8 f[sizeof(frame)];
        memcpy(f, frame, fl);
        put16(f + 2, icid);
        nrec = 0;
        run(50);
        for (i = 0; i < fl; i++) {
            put16(b, ms->handle | (i ? 0x1000 : 0x2000));
            put16(b + 2, 1);
            b[4] = f[i];
            sim_raw_acl(&M, b, 5);
            put16(b, ms->handle | 0x1000);
            put16(b + 2, 0);
            sim_raw_acl(&M, b, 4);
        }
        run(50);
        CHECK(nrec == 1 && is_mouse(0, 7, 0, 0, 0, 0));    /* this one is whole, and is used */
    }
    run(100);
    CHECK(logged("frame too long") && logged("bad frame length") && logged("acl packet dropped"));
    /* unknown channels, the connectionless channel, a channel of the other device, empty frames */
    memset(b, 0xA1, 64);
    sim_raw_l2cap(&M, ms, 0x0002, b, 20);
    sim_raw_l2cap(&M, ms, 0x0040 + BT_MAX_CHAN, b, 20);
    sim_raw_l2cap(&M, ms, 0xFFFF, b, 20);
    sim_raw_l2cap(&M, ms, 0x0000, b, 20);
    sim_raw_l2cap(&M, ms, 0x0003, b, 0);
    sim_raw_l2cap(&M, ms, S.chan[dev_of(kb)->intr].lcid, b, 9);     /* the keyboard's channel, on the mouse's link */
    sim_raw_l2cap(&M, ms, icid, b, 0);
    sim_raw_l2cap(&M, ms, ccid, b, 0);
    nrec = 0;
    run(100);
    CHECK(nrec == 0);
    check_mouse_input(ms);
    check_sim();

    scenario = "hostile: L2CAP signalling";
    scenarios++;
    /* an unknown code is rejected as not understood */
    ms->seen = 0;
    sim_signal(&M, ms, 0x7E, 9, b, 5);
    run(50);
    CHECK((ms->seen & (1u << 0x01)) && get16(ms->last_sig) == 0);
    /* codes of later L2CAP versions (create channel, connection parameter update, credit-based) */
    ms->seen = 0;
    sim_signal(&M, ms, 0x0C, 10, b, 5);
    sim_signal(&M, ms, 0x12, 11, b, 8);
    sim_signal(&M, ms, 0x14, 12, b, 10);
    run(50);
    CHECK(ms->seen == (1u << 0x01));
    /* echo and information requests are answered */
    ms->seen = 0;
    sim_signal(&M, ms, 0x08, 13, (const u8 *)"ping", 4);
    run(50);
    CHECK((ms->seen & (1u << 0x09)) && ms->last_sig_len == 4 && memcmp(ms->last_sig, "ping", 4) == 0);
    memset(b, 0x55, 200);
    sim_signal(&M, ms, 0x08, 14, b, 200);           /* a long echo is answered shortened, not overrun */
    run(50);
    CHECK(ms->last_sig_len == 40);
    put16(b, 2);
    sim_signal(&M, ms, 0x0A, 15, b, 2);
    run(50);
    CHECK((ms->seen & (1u << 0x0B)) && ms->last_sig_len == 8 && get16(ms->last_sig + 2) == 0);
    put16(b, 3);
    sim_signal(&M, ms, 0x0A, 16, b, 2);
    run(50);
    CHECK(ms->last_sig_len == 12 && ms->last_sig[4] == 0x02);
    put16(b, 1);
    sim_signal(&M, ms, 0x0A, 17, b, 2);
    run(50);
    CHECK(ms->last_sig_len == 4 && get16(ms->last_sig + 2) == 1);
    /* a connection request for a service we do not have: refused, PSM not supported */
    put16(b, 0x0003);
    put16(b + 2, 0x0099);
    ms->seen = 0;
    sim_signal(&M, ms, 0x02, 18, b, 4);
    run(50);
    CHECK((ms->seen & (1u << 0x03)) && get16(ms->last_sig + 4) == 2 && get16(ms->last_sig) == 0);
    put16(b, PSM_SDP);                              /* we are not an SDP server either */
    sim_signal(&M, ms, 0x02, 19, b, 4);
    run(50);
    CHECK(get16(ms->last_sig + 4) == 2);
    put16(b, PSM_HID_CTRL);                         /* a second control channel: no */
    sim_signal(&M, ms, 0x02, 20, b, 4);
    run(50);
    CHECK(get16(ms->last_sig + 4) == 4);
    put16(b, PSM_HID_CTRL);
    put16(b + 2, 0x0001);                           /* a source channel that cannot be */
    sim_signal(&M, ms, 0x02, 21, b, 4);
    run(50);
    CHECK(get16(ms->last_sig + 4) == 4);
    /* requests for channels that do not exist */
    put16(b, 0x0123);
    put16(b + 2, 0x0456);
    ms->seen = 0;
    sim_signal(&M, ms, 0x06, 22, b, 4);             /* disconnect */
    run(50);
    CHECK(ms->seen == (1u << 0x01) && get16(ms->last_sig) == 2);
    sim_signal(&M, ms, 0x04, 23, b, 4);             /* configure */
    run(50);
    CHECK(get16(ms->last_sig) == 2);
    put16(b, ccid);
    put16(b + 2, 0x0456);                           /* our channel, but not its peer */
    sim_signal(&M, ms, 0x06, 24, b, 4);
    run(50);
    CHECK(get16(ms->last_sig) == 2 && S.chan[bm->ctrl].state == LC_OPEN);
    /* responses nobody asked for */
    sim_signal(&M, ms, 0x03, 25, b, 8);
    sim_signal(&M, ms, 0x05, 26, b, 6);
    sim_signal(&M, ms, 0x07, 27, b, 4);
    sim_signal(&M, ms, 0x09, 28, b, 0);
    sim_signal(&M, ms, 0x0B, 29, b, 4);
    sim_signal(&M, ms, 0x01, 30, b, 2);
    /* a connection response that accepts a channel we never asked for: we close it */
    put16(b, 0x0077);
    put16(b + 2, 0x0044);
    put16(b + 4, 0);
    put16(b + 6, 0);
    ms->seen = 0;
    sim_signal(&M, ms, 0x03, 31, b, 8);
    run(50);
    CHECK(ms->seen & (1u << 0x06));
    /* commands cut short, with lengths beyond the frame, with identifier 0 */
    for (i = 1; i <= 0x0B; i++) {
        sim_signal(&M, ms, i, 40 + i, b, 0);
        sim_signal(&M, ms, i, 60 + i, b, 1);
        sim_signal(&M, ms, i, 0, b, 8);
    }
    memcpy(b, "\x02\x21\xFF\x7F\x11\x00\x80\x00", 8);
    sim_raw_l2cap(&M, ms, 1, b, 8);
    sim_raw_l2cap(&M, ms, 1, b, 3);
    sim_raw_l2cap(&M, ms, 1, b, 1);
    /* reconfiguration of an open channel with every kind of option, good and bad */
    {
        static const u8 good[] = { 0, 0, 0, 0, 0x01, 2, 0x00, 0x01, 0x02, 2, 0xFF, 0xFF,
                                   0x04, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x85, 3, 1, 2, 3 };
        static const u8 small_mtu[] = { 0, 0, 0, 0, 0x01, 2, 0x10, 0x00 };
        static const u8 ertm[] = { 0, 0, 0, 0, 0x04, 9, 3, 0, 0, 0, 0, 0, 0, 0, 0 };
        static const u8 unknown[] = { 0, 0, 0, 0, 0x33, 2, 1, 2, 0x44, 0 };
        static const u8 cut[] = { 0, 0, 0, 0, 0x01, 2, 0x00 };
        static const u8 liar[] = { 0, 0, 0, 0, 0x03, 0xFF, 1, 2, 3 };
        u8 many[4 + 200];
        memcpy(b, good, sizeof(good));
        put16(b, icid);
        sim_signal(&M, ms, 0x04, 100, b, sizeof(good));
        run(50);
        CHECK(get16(ms->last_sig + 4) == 0 && S.chan[bm->intr].rmtu == 256);
        memcpy(b, small_mtu, sizeof(small_mtu));
        put16(b, icid);
        sim_signal(&M, ms, 0x04, 101, b, sizeof(small_mtu));
        run(50);
        CHECK(get16(ms->last_sig + 4) == 1 && get16(ms->last_sig + 8) == 48 && S.chan[bm->intr].rmtu == 256);
        memcpy(b, ertm, sizeof(ertm));
        put16(b, icid);
        sim_signal(&M, ms, 0x04, 102, b, sizeof(ertm));
        run(50);
        CHECK(get16(ms->last_sig + 4) == 1 && ms->last_sig[6] == 0x04 && ms->last_sig[8] == 0);
        memcpy(b, unknown, sizeof(unknown));
        put16(b, icid);
        sim_signal(&M, ms, 0x04, 103, b, sizeof(unknown));
        run(50);
        CHECK(get16(ms->last_sig + 4) == 3 && ms->last_sig[6] == 0x33 && ms->last_sig[7] == 0x44);
        memcpy(b, cut, sizeof(cut));
        put16(b, icid);
        sim_signal(&M, ms, 0x04, 104, b, sizeof(cut));
        run(50);
        CHECK(get16(ms->last_sig + 4) == 2);
        memcpy(b, liar, sizeof(liar));
        put16(b, icid);
        sim_signal(&M, ms, 0x04, 105, b, sizeof(liar));
        run(50);
        CHECK(get16(ms->last_sig + 4) == 2);
        /* fifty MTU options that are too small, fifty mode options we refuse, fifty unknown ones */
        put16(many, icid);
        put16(many + 2, 0);
        for (i = 0; i < 50; i++)
            memcpy(many + 4 + 4 * i, "\x01\x02\x05\x00", 4);
        sim_signal(&M, ms, 0x04, 106, many, 204);
        for (i = 0; i < 18; i++)
            memcpy(many + 4 + 11 * i, "\x04\x09\x03\x00\x00\x00\x00\x00\x00\x00\x00", 11);
        sim_signal(&M, ms, 0x04, 107, many, 4 + 198);
        for (i = 0; i < 100; i++)
            memcpy(many + 4 + 2 * i, "\x77\x00", 2);
        sim_signal(&M, ms, 0x04, 108, many, 204);
        run(50);
        CHECK(get16(ms->last_sig + 4) == 3);
    }
    /* several commands in one frame: an echo, an unknown one, an echo */
    memcpy(b, "\x08\x70\x01\x00" "a" "\x7D\x71\x00\x00" "\x08\x72\x02\x00" "bc", 15);
    ms->seen = 0;
    sim_raw_l2cap(&M, ms, 1, b, 15);
    run(50);
    CHECK(ms->seen == ((1u << 0x09) | (1u << 0x01)) && ms->last_sig_len == 2 && memcmp(ms->last_sig, "bc", 2) == 0);
    run(200);
    CHECK(dev_state(ms) == DS_CONNECTED && dev_state(kb) == DS_CONNECTED);
    check_mouse_input(ms);
    M.errors = 0;                                   /* the device model itself objects to some of the answers */

    scenario = "hostile: HID messages and reports";
    scenarios++;
    nrec = 0;
    for (i = 0; i < 256; i++) {                     /* every first byte, on both channels, short and long */
        memset(b, (int)i, 80);
        if (i != 0x15) {                            /* (unplug is a real request: tested elsewhere) */
            sim_raw_l2cap(&M, ms, ccid, b, 1);
            sim_raw_l2cap(&M, ms, ccid, b, 70);
        }
        b[0] = (u8)i;
        memset(b + 1, 0, 79);
        sim_raw_l2cap(&M, ms, icid, b, 1);
        if (i != 0xA1)
            sim_raw_l2cap(&M, ms, icid, b, 70);
        run(10);
    }
    CHECK(nrec == 0 && dev_state(ms) == DS_CONNECTED);
    CHECK(logged("request 41 from the device, refused"));
    /* input reports: no ID, unknown ID, cut short at every length, far too long */
    b[0] = 0xA1;
    sim_raw_l2cap(&M, ms, icid, b, 1);
    b[1] = 0x77;
    memset(b + 2, 0xFF, 600);
    sim_raw_l2cap(&M, ms, icid, b, 40);
    b[1] = 0x02;
    b[2] = 0;
    for (i = 2; i <= 7; i++)
        sim_raw_l2cap(&M, ms, icid, b, i);
    run(50);
    CHECK(nrec > 0);                                /* cut-short reports give what they hold, nothing more */
    for (n = 0; n < nrec; n++)
        CHECK(!recs[n].key && recs[n].dx >= -2048 && recs[n].dx <= 2047);
    sim_raw_l2cap(&M, ms, icid, b, 600);
    run(50);
    mouse_report(ms, 0, 0, 0, 0);                   /* buttons from the junk are released by a clean report */
    check_mouse_input(ms);
    /* the keyboard: every usage in every slot, reports with all bits set */
    b[0] = 0xA1;
    b[1] = 0x01;
    for (i = 0; i < 256; i++) {
        memset(b + 2, 0, 8);
        b[2] = (u8)i;
        b[4] = b[5] = b[9] = (u8)i;
        sim_raw_l2cap(&M, kb, S.chan[dev_of(kb)->intr].lcid, b, 10);
        b[1] = 0x03;
        b[2] = (u8)i;
        b[3] = (u8)(i >> 4);
        sim_raw_l2cap(&M, kb, S.chan[dev_of(kb)->intr].lcid, b, 4);
        b[1] = 0x01;
        run(10);
    }
    memset(b + 2, 0xFF, 8);
    sim_raw_l2cap(&M, kb, S.chan[dev_of(kb)->intr].lcid, b, 10);
    run(50);
    nrec = 0;
    kbd_report(kb, 0, 0, 0, 0);
    consumer_report(kb, 0);
    run(100);
    nrec = 0;
    kbd_report(kb, 0, 0x04, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 'A', 0x1E, 0, 0) && is_key(1, 'A', 0x1E, 0, 1));
    M.errors = 0;

    scenario = "hostile: HCI events cut short or about nothing we know";
    scenarios++;
    for (i = 0; i < 0x60; i++) {
        unsigned len;
        for (len = 0; len <= 14; len++) {
            unsigned k;
            /* (a Disconnection Complete for a live handle would be a real one) */
            b[0] = (u8)i;
            b[1] = (u8)len;
            for (k = 0; k < len; k++)
                b[2 + k] = (u8)(0xF0 + k);
            sim_raw_event(&M, b, 2 + len);
            b[1] = (u8)(len + 9);           /* says more than there is */
            sim_raw_event(&M, b, 2 + len);
        }
        sim_raw_event(&M, b, 1);
        run(20);
    }
    /* events that name links and devices that do not exist */
    memcpy(b, "\x03\x0B\x00\x55\x05\x99\x99\x99\x99\x99\x99\x01\x00", 13);  /* a link nobody asked for: closed */
    n = ops_sent(HCI_DISCONNECT);
    sim_raw_event(&M, b, 13);
    memcpy(b, "\x13\x09\x02\x55\x05\xFF\xFF\x0B\x00\xFF\xFF", 11);          /* 65535 packets completed */
    sim_raw_event(&M, b, 11);
    memcpy(b, "\x13\x01\x30", 3);                                            /* 48 handles, none there */
    sim_raw_event(&M, b, 3);
    memcpy(b, "\x17\x06\x99\x99\x99\x99\x99\x99", 8);                       /* a key for a stranger: no */
    sim_raw_event(&M, b, 8);
    memcpy(b, "\x16\x06\x99\x99\x99\x99\x99\x99", 8);                       /* a PIN for a stranger: no */
    sim_raw_event(&M, b, 8);
    memcpy(b, "\x31\x06\x99\x99\x99\x99\x99\x99", 8);
    sim_raw_event(&M, b, 8);
    memcpy(b, "\x33\x0A\x99\x99\x99\x99\x99\x99\x01\x02\x03\x00", 12);
    sim_raw_event(&M, b, 12);
    memcpy(b, "\x18\x17", 2);                                                /* a key for a paired device that did not pair */
    memcpy(b + 2, kb->addr, 6);
    memset(b + 8, 0xEE, 17);
    run(200);
    CHECK(ops_sent(HCI_DISCONNECT) == n + 1);
    CHECK(S.acl_free <= S.acl_total && S.prompt.kind == BT_PROMPT_NONE);
    CHECK(dev_state(ms) == DS_CONNECTED && dev_state(kb) == DS_CONNECTED);
    run(6000);
    M.errors = 0;
    M.cmd_outstanding = 0;
    check_mouse_input(ms);

    scenario = "hostile: 60,000 random frames, events and reports";
    scenarios++;
    for (i = 0; i < 60000; i++) {
        unsigned kind = fz() % 10, len = fz() % 48, k;
        struct sim_dev *d = fz() & 1 ? ms : kb;
        struct bt_dev *bd = dev_of(d);
        for (k = 0; k < len; k++)
            b[k] = (u8)fz();
        if (!d->connected || !bd || bd->state != DS_CONNECTED) {
            /* the junk made us drop it, or it "unplugged": pair again and go on */
            repairs++;
            run(8000);
            d->mute = 0;
            M.errors = 0;
            M.cmd_outstanding = 0;
            if (!d->connected && dev_of(d) && dev_of(d)->rec.has_key && d->has_key)
                sim_dev_connect(&M, d);
            else if (!d->connected) {
                sim_dev_factory_reset(d);
                add_dev(d, 0);
            }
            run(3000);
            continue;
        }
        switch (kind) {
        case 0:                             /* a signalling command with a sane header */
            sim_signal(&M, d, fz() % 14, 1 + fz() % 255, b, len);
            break;
        case 1:                             /* a signalling frame of noise */
            sim_raw_l2cap(&M, d, 1, b, len);
            break;
        case 2:                             /* a configure request for a real channel */
            put16(b, S.chan[fz() & 1 ? bd->ctrl : bd->intr].lcid);
            put16(b + 2, fz() & 1);
            sim_signal(&M, d, 0x04, 1 + fz() % 255, b, len < 4 ? 4 : len);
            break;
        case 3:                             /* an input report */
            b[0] = 0xA1;
            b[1] = (u8)(1 + fz() % 3);
            sim_raw_l2cap(&M, d, S.chan[bd->intr].lcid, b, len < 2 ? 2 : len);
            break;
        case 4:                             /* noise on the control channel, never the unplug */
            if (b[0] == 0x15)
                b[0] = 0x16;
            sim_raw_l2cap(&M, d, S.chan[bd->ctrl].lcid, b, len);
            break;
        case 5:                             /* noise on any channel number */
            sim_raw_l2cap(&M, d, fz() % 0x60, b, len);
            break;
        case 6:                             /* a raw ACL packet for the link */
            put16(b, d->handle | ((fz() % 4) << 12));
            if (fz() & 3)
                put16(b + 2, len < 4 ? 0 : len - 4);
            sim_raw_acl(&M, b, len < 4 ? 4 : len);
            break;
        case 7:                             /* an event with a true length; not one that ends a real link or command */
            b[0] = (u8)(fz() % 0x40);
            if (b[0] == 0x05 || b[0] == 0x0E || b[0] == 0x0F || b[0] == 0x08 || b[0] == 0x06)
                b[0] = 0x3E;
            b[1] = (u8)len;
            sim_raw_event(&M, b, 2 + len);
            break;
        case 8:                             /* a real pairing event with a random address or handle */
            {
                static const u8 codes[] = { 0x16, 0x17, 0x18, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x3B, 0x12, 0x14, 0x04 };
                b[0] = codes[fz() % sizeof(codes)];
                b[1] = (u8)len;
                if ((fz() & 3) == 0 && len >= 6)
                    memcpy(b + 2, d->addr, 6);
                if (b[0] == 0x04 && len >= 10)
                    b[11] = 1;
                sim_raw_event(&M, b, 2 + len);
            }
            break;
        default:                            /* a good report between the bad */
            if (d == ms)
                mouse_report(ms, 0, 1, 1, 0);
            else
                kbd_report(kb, 0, 0, 0, 0);
        }
        if ((i & 7) == 0)
            run(5);
    }
    run(10000);
    if (verbose)
        printf("random input: the devices had to be connected again %d times\n", repairs);
    CHECK(repairs < 600);                           /* most of it was taken with the devices in use */
    M.errors = 0;
    M.cmd_outstanding = 0;
    /* whatever state that left: the tables are whole, and both devices can be used again */
    for (i = 0; i < BT_MAX_CHAN; i++)
        CHECK(S.chan[i].state <= LC_WAIT_DISCONNECT && (S.chan[i].state == LC_FREE || S.chan[i].conn < BT_MAX_CONN));
    CHECK(S.tx_count <= BT_TX_FRAMES && S.acl_free <= S.acl_total && S.cq_count <= BT_CMD_QUEUE);
    CHECK(!S.dead);
    {
        struct sim_dev *both[2];
        both[0] = ms;
        both[1] = kb;
        for (i = 0; i < 2; i++) {
            struct sim_dev *d = both[i];
            if (dev_state(d) != DS_CONNECTED) {
                if (d->connected)
                    sim_dev_drop(&M, d, 0x13);
                run(8000);
                d->mute = 0;
                if (dev_of(d))
                    bts_remove(&S, d->addr);
                run(2000);
                sim_dev_factory_reset(d);
                M.errors = 0;
                CHECK(add_dev(d, 0));
            }
        }
    }
    run(500);
    kbd_report(kb, 0, 0, 0, 0);
    consumer_report(kb, 0);
    mouse_report(ms, 0, 0, 0, 0);
    run(2000);
    check_mouse_input(ms);
    nrec = 0;
    kbd_report(kb, 0, 0x04, 0, 0);
    kbd_report(kb, 0, 0, 0, 0);
    CHECK(nrec == 2 && is_key(0, 'A', 0x1E, 0, 0) && is_key(1, 'A', 0x1E, 0, 1));
}

/* a device that sends junk while it is being added */
static void test_hostile_sdp(void)
{
    static u8 big[HID_DESC_MAX + 40];
    struct sim_dev *ms;
    unsigned i;

    fresh0("hostile: a descriptor too long to keep");
    ms = sim_add_mouse(&M, 0);
    for (i = 0; i < sizeof(big); i++)
        big[i] = 0x00;
    memcpy(big, sim_mouse_desc, sim_mouse_desc_len - 2);
    ms->desc = big;
    ms->desc_len = sizeof(big);
    ms->sdp_chunk = 300;
    M.air_mtu = 200;
    boot();
    CHECK(add_dev(ms, 0) && ms->boot && stored(ms)->desc_len == 0);     /* boot protocol instead */
    check_sim();

    fresh0("hostile: an SDP record cut into hundreds of answers");
    ms = sim_add_mouse(&M, 0);
    ms->sdp_chunk = 1;
    boot();
    CHECK(add_dev(ms, 0) && ms->boot);              /* given up after 64 answers; boot protocol */
    CHECK(ms->sdp_requests < 80);
    check_sim();
}

/* ------------------------------------------- the parser and the key map */

static void test_hidparse(void)
{
    static struct hid_desc d;
    static u8 buf[HID_DESC_MAX];
    int v, i;
    unsigned n;

    scenario = "HID descriptor parser";
    scenarios++;
    CHECK(hid_parse(&d, sim_mouse_desc, sim_mouse_desc_len) == 0);
    CHECK(d.has_mouse && !d.has_keyboard && !d.has_leds && d.uses_ids && d.nfields == 3);
    CHECK(d.f[0].id == 2 && d.f[0].count == 5 && d.f[0].size == 1 && d.f[0].bit == 0);
    CHECK(d.f[0].r[0].lo == HID_USAGE(9, 1) && d.f[0].r[0].hi == HID_USAGE(9, 5));
    CHECK(d.f[1].bit == 8 && d.f[1].size == 12 && d.f[1].count == 2 && d.f[1].lmin == -2047 && d.f[1].lmax == 2047);
    CHECK(d.f[1].app == HID_USAGE(1, 2) && (d.f[1].flags & HID_F_RELATIVE));
    CHECK(hid_var_usage(&d.f[1], 0) == HID_USAGE(1, 0x30) && hid_var_usage(&d.f[1], 1) == HID_USAGE(1, 0x31));
    CHECK(d.f[2].bit == 32 && hid_var_usage(&d.f[2], 0) == HID_USAGE(1, 0x38));
    CHECK(hid_report_len(&d, HID_INPUT, 2) == 5 && hid_report_len(&d, HID_INPUT, 1) == 0);
    {
        static const u8 rep[] = { 0x00, 0x01, 0xF8, 0x7F, 0xFF };  /* X = -2047 (0x801), Y = 2047 */
        CHECK(hid_get(&d.f[1], 0, rep, 5, &v) && v == -2047);
        CHECK(hid_get(&d.f[1], 1, rep, 5, &v) && v == 2047);
        CHECK(hid_get(&d.f[2], 0, rep, 5, &v) && v == -1);
        CHECK(!hid_get(&d.f[2], 0, rep, 4, &v) && !hid_get(&d.f[1], 2, rep, 5, &v));
    }

    CHECK(hid_parse(&d, sim_kbd_desc, sim_kbd_desc_len) == 0);
    CHECK(d.has_keyboard && d.has_leds && !d.has_mouse && d.nfields == 4);
    CHECK(d.f[0].type == HID_INPUT && (d.f[0].flags & HID_F_VARIABLE) && d.f[0].count == 8);
    CHECK(d.f[1].type == HID_OUTPUT && d.f[1].r[0].lo == HID_USAGE(8, 1) && d.f[1].bit == 0);
    CHECK(d.f[2].type == HID_INPUT && !(d.f[2].flags & HID_F_VARIABLE) && d.f[2].bit == 16 && d.f[2].count == 6);
    CHECK(d.f[3].id == 3 && d.f[3].size == 16 && d.f[3].app == HID_USAGE(0x0C, 1));
    CHECK(hid_report_len(&d, HID_INPUT, 1) == 8 && hid_report_len(&d, HID_OUTPUT, 1) == 1);
    CHECK(hid_array_usage(&d.f[2], 0x04) == HID_USAGE(7, 4) && hid_array_usage(&d.f[2], 300) == 0);
    CHECK(hid_array_usage(&d.f[3], 0xE9) == HID_USAGE(0x0C, 0xE9));

    CHECK(hid_parse(&d, hid_boot_desc, hid_boot_desc_len) == 0);
    CHECK(d.has_keyboard && d.has_mouse && d.has_leds && d.uses_ids);
    CHECK(hid_report_len(&d, HID_INPUT, 1) == 8 && hid_report_len(&d, HID_INPUT, 2) == 4);

    {   /* push and pop; usages of 4 bytes; a long item; a keyboard as a bitmap (n-key rollover), no report IDs */
        static const u8 t[] = {
            0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
            0x05, 0x07, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
            0xA4,                                       /* push */
            0x05, 0x09, 0x75, 0x08, 0x95, 0x02, 0x15, 0x80, 0x25, 0x7F,
            0x0B, 0x30, 0x00, 0x01, 0x00,               /* usage 0001:0030, page given in the item */
            0x0B, 0x31, 0x00, 0x01, 0x00,
            0x81, 0x06,
            0xB4,                                       /* pop: keyboard page, 1 bit, 0..1 again */
            0xFE, 0x03, 0x99, 0x01, 0x02, 0x03,         /* long item: skipped */
            0x19, 0x04, 0x29, 0x73, 0x95, 0x70, 0x81, 0x02,     /* 112 keys, one bit each */
            0x19, 0xE0, 0x29, 0xE7, 0x95, 0x08, 0x81, 0x02,
            0xC0
        };
        static const u8 rep[] = { 0xFB, 0x02, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x08, 0x02 };
        CHECK(hid_parse(&d, t, sizeof(t)) == 0 && d.nfields == 3 && !d.uses_ids);
        CHECK(d.has_mouse && d.has_keyboard);
        CHECK(d.f[0].size == 8 && d.f[0].count == 2 && d.f[0].lmin == -128 && hid_var_usage(&d.f[0], 1) == HID_USAGE(1, 0x31));
        CHECK(d.f[1].size == 1 && d.f[1].count == 112 && d.f[1].bit == 16 && d.f[1].lmin == 0);
        CHECK(hid_var_usage(&d.f[1], 0) == HID_USAGE(7, 4) && hid_var_usage(&d.f[1], 111) == HID_USAGE(7, 0x73));
        CHECK(d.f[2].bit == 128 && hid_report_len(&d, HID_INPUT, 0) == 17);
        CHECK(hid_get(&d.f[0], 0, rep, 17, &v) && v == -5 && hid_get(&d.f[0], 1, rep, 17, &v) && v == 2);
        CHECK(hid_get(&d.f[1], 0, rep, 17, &v) && v == 1 && hid_get(&d.f[1], 1, rep, 17, &v) && v == 0);
        CHECK(hid_get(&d.f[1], 107, rep, 17, &v) && v == 1);    /* bit 123: F16 */
        CHECK(hid_get(&d.f[2], 1, rep, 17, &v) && v == 1);      /* left Shift */
    }
    {   /* a list of usages shorter than the count: the last one serves the rest */
        static const u8 t[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F,
                                0x75, 0x08, 0x95, 0x04, 0x81, 0x06, 0xC0 };
        CHECK(hid_parse(&d, t, sizeof(t)) == 0 && hid_var_usage(&d.f[0], 3) == HID_USAGE(1, 0x31));
    }

    /* broken and absurd descriptors: refused, and the table left empty */
    {
        static const u8 open[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06 };
        static const u8 extra_end[] = { 0x05, 0x01, 0xC0 };
        static const u8 cut[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x26, 0xFF };
        static const u8 pop[] = { 0xB4 };
        static const u8 huge_count[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x75, 0x08,
                                         0x97, 0xFF, 0xFF, 0xFF, 0xFF, 0x81, 0x06, 0xC0 };
        static const u8 huge_size[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x30, 0x77, 0x00, 0x00, 0x01, 0x00,
                                        0x97, 0x00, 0x00, 0x01, 0x00, 0x81, 0x06, 0xC0 };  /* 65536 x 65536 wraps to 0 */
        static const u8 id0[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x00, 0xC0 };
        static const u8 long_cut[] = { 0xFE, 0x40, 0x01, 0x02 };
        CHECK(hid_parse(&d, open, sizeof(open)) == -1 && d.nfields == 0 && !d.has_mouse);
        CHECK(hid_parse(&d, extra_end, sizeof(extra_end)) == -1);
        CHECK(hid_parse(&d, cut, sizeof(cut)) == -1);
        CHECK(hid_parse(&d, pop, sizeof(pop)) == -1);
        CHECK(hid_parse(&d, huge_count, sizeof(huge_count)) == -1 && d.nfields == 0);
        CHECK(hid_parse(&d, huge_size, sizeof(huge_size)) == -1);
        CHECK(hid_parse(&d, id0, sizeof(id0)) == -1);
        CHECK(hid_parse(&d, long_cut, sizeof(long_cut)) == -1);
        CHECK(hid_parse(&d, open, 0) == 0 && d.nfields == 0);
    }
    /* nesting: 16 collections deep is taken, 17 is not; 5 pushes are not */
    for (i = 0; i < 40; i++) {
        buf[2 * i] = 0xA1;
        buf[2 * i + 1] = 0x00;
    }
    memset(buf + 32, 0xC0, 16);
    CHECK(hid_parse(&d, buf, 48) == 0);
    memset(buf + 34, 0xC0, 17);
    CHECK(hid_parse(&d, buf, 51) == -1);
    memset(buf, 0xA1, HID_DESC_MAX);                    /* a thousand collections */
    CHECK(hid_parse(&d, buf, HID_DESC_MAX) == -1);
    memset(buf, 0xA4, 5);
    CHECK(hid_parse(&d, buf, 5) == -1);
    /* more fields, usages and reports than the tables hold: cut off, not overrun */
    n = 0;
    memcpy(buf + n, "\x05\x07\x75\x01\x95\x01\x15\x00\x25\x01", 10);
    n += 10;
    for (i = 0; i < 100; i++) {
        memcpy(buf + n, "\x09\x04\x81\x02", 4);
        n += 4;
    }
    CHECK(hid_parse(&d, buf, n) == 0 && d.nfields == HID_MAX_FIELDS && d.truncated);
    CHECK(hid_report_len(&d, HID_INPUT, 0) == 13);
    n = 10;
    for (i = 0; i < 40; i++) {
        memcpy(buf + n, "\x09\x04", 2);
        n += 2;
    }
    memcpy(buf + n, "\x95\x28\x81\x02", 4);
    n += 4;
    CHECK(hid_parse(&d, buf, n) == 0 && d.nfields == 1 && d.f[0].nranges == HID_MAX_RANGES && d.truncated);
    CHECK(hid_var_usage(&d.f[0], 39) == HID_USAGE(7, 4));
    n = 10;
    for (i = 1; i <= 60; i++) {
        buf[n++] = 0x85;
        buf[n++] = (u8)i;
        memcpy(buf + n, "\x09\x04\x81\x02", 4);
        n += 4;
    }
    CHECK(hid_parse(&d, buf, n) == -1);             /* more report IDs than we keep: boot protocol will do */
    /* reports that grow past the limit across many fields */
    n = 0;
    memcpy(buf + n, "\x05\x07\x75\x20\x95\x20", 6);
    n += 6;
    for (i = 0; i < 4; i++) {
        memcpy(buf + n, "\x09\x04\x81\x02", 4);
        n += 4;
    }
    CHECK(hid_parse(&d, buf, n) == -1);
    /* 200,000 descriptors of random bytes, and of random items: no crash, and every field inside its report */
    for (i = 0; i < 200000; i++) {
        unsigned k, len = fz() % 96;
        static const u8 items[] = { 0x05, 0x09, 0x19, 0x29, 0x15, 0x25, 0x75, 0x95, 0x85, 0x81, 0x91, 0xA1, 0xC0,
                                    0xA4, 0xB4, 0x0B, 0x26, 0x16, 0x27, 0x17, 0x96, 0x97, 0x77, 0xFE, 0xB1 };
        for (k = 0; k < len; k++)
            buf[k] = (i & 1) && (fz() % 3) ? items[fz() % sizeof(items)] : (u8)fz();
        if (hid_parse(&d, buf, len) != 0) {
            CHECK(d.nfields == 0 && d.nreports == 0);
            continue;
        }
        CHECK(d.nfields <= HID_MAX_FIELDS && d.nreports <= HID_MAX_REPORTS);
        for (k = 0; k < (unsigned)d.nfields; k++) {
            const struct hid_field *f = &d.f[k];
            u8 rep[HID_MAX_BITS / 8];
            unsigned bytes = hid_report_len(&d, f->type, f->id);
            int val;
            memset(rep, 0xFF, sizeof(rep));
            CHECK(f->size >= 1 && f->size <= 32 && f->nranges <= HID_MAX_RANGES);
            CHECK(f->bit + (u32)f->size * f->count <= bytes * 8 && bytes <= HID_MAX_BITS / 8);
            hid_get(f, 0, rep, bytes, &val);
            hid_get(f, f->count - 1u, rep, bytes, &val);
            hid_get(f, f->count, rep, bytes, &val);
            hid_put(f, f->count - 1u, rep, bytes, 0);
            hid_var_usage(f, f->count - 1u);
            hid_array_usage(f, val);
            hid_array_usage(f, f->lmax);
            hid_array_usage(f, f->lmin);
        }
    }
}

static void test_keymap(void)
{
    static const struct {
        unsigned usage, vk, scan, ext;
    } t[] = {
        { 0x04, 'A', 0x1E, 0 }, { 0x1D, 'Z', 0x2C, 0 }, { 0x1E, '1', 0x02, 0 }, { 0x27, '0', 0x0B, 0 },
        { 0x28, 0x0D, 0x1C, 0 }, { 0x29, 0x1B, 0x01, 0 }, { 0x2A, 0x08, 0x0E, 0 }, { 0x2B, 0x09, 0x0F, 0 },
        { 0x2C, 0x20, 0x39, 0 }, { 0x38, 0xBF, 0x35, 0 }, { 0x39, 0x14, 0x3A, 0 }, { 0x3A, 0x70, 0x3B, 0 },
        { 0x43, 0x79, 0x44, 0 }, { 0x44, 0x7A, 0x57, 0 }, { 0x45, 0x7B, 0x58, 0 }, { 0x46, 0x2C, 0x37, 1 },
        { 0x47, 0x91, 0x46, 0 }, { 0x48, 0x13, 0x45, 0 }, { 0x49, 0x2D, 0x52, 1 }, { 0x4A, 0x24, 0x47, 1 },
        { 0x4B, 0x21, 0x49, 1 }, { 0x4C, 0x2E, 0x53, 1 }, { 0x4D, 0x23, 0x4F, 1 }, { 0x4E, 0x22, 0x51, 1 },
        { 0x4F, 0x27, 0x4D, 1 }, { 0x50, 0x25, 0x4B, 1 }, { 0x51, 0x28, 0x50, 1 }, { 0x52, 0x26, 0x48, 1 },
        { 0x53, 0x90, 0x45, 1 }, { 0x54, 0x6F, 0x35, 1 }, { 0x55, 0x6A, 0x37, 0 }, { 0x56, 0x6D, 0x4A, 0 },
        { 0x57, 0x6B, 0x4E, 0 }, { 0x58, 0x0D, 0x1C, 1 }, { 0x59, 0x61, 0x4F, 0 }, { 0x62, 0x60, 0x52, 0 },
        { 0x63, 0x6E, 0x53, 0 }, { 0x64, 0xE2, 0x56, 0 }, { 0x65, 0x5D, 0x5D, 1 }, { 0x68, 0x7C, 0x64, 0 },
        { 0xE0, 0x11, 0x1D, 0 }, { 0xE1, 0x10, 0x2A, 0 }, { 0xE2, 0x12, 0x38, 0 }, { 0xE3, 0x5B, 0x5B, 1 },
        { 0xE4, 0x11, 0x1D, 1 }, { 0xE5, 0x10, 0x36, 0 }, { 0xE6, 0x12, 0x38, 1 }, { 0xE7, 0x5C, 0x5C, 1 },
    };
    unsigned i, j, n = 0;

    scenario = "key map";
    scenarios++;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        const struct bt_key *k = keymap_key(t[i].usage);
        CHECK(k && k->vk == t[i].vk && k->scan == t[i].scan && !!(k->flags & KF_EXT) == (int)t[i].ext);
    }
    CHECK(!keymap_key(0) && !keymap_key(1) && !keymap_key(3) && !keymap_key(0x66) && !keymap_key(0x74));
    CHECK(!keymap_key(0x8C) && !keymap_key(0xDF) && !keymap_key(0xE8) && !keymap_key(0xFFFF));
    CHECK(keymap_key(0x87) && keymap_key(0x91) && keymap_key(0x73) && keymap_key(0x73)->vk == 0x87);
    /* every key has its own (scan code, extended) pair, but for the two that share a key place */
    for (i = 4; i < 256; i++) {
        const struct bt_key *a = keymap_key(i);
        if (!a)
            continue;
        n++;
        for (j = i + 1; j < 256; j++) {
            const struct bt_key *b = keymap_key(j);
            if (b && a->scan == b->scan && (a->flags & KF_EXT) == (b->flags & KF_EXT))
                CHECK((i == 0x31 && j == 0x32) || (i == 0x48 && j == 0x53 && 0));
        }
    }
    CHECK(n == 110 + 7 + 8);
    CHECK(keymap_lock(0x53) == LOCK_NUM && keymap_lock(0x39) == LOCK_CAPS && keymap_lock(0x47) == LOCK_SCROLL && !keymap_lock(4));
    CHECK(keymap_consumer(0xE2) && keymap_consumer(0xE2)->vk == 0xAD && keymap_consumer(0xCD)->scan == 0x22);
    CHECK(!keymap_consumer(0) && !keymap_consumer(0x3FF));
}

static void test_fmt(void)
{
    char t[40];
    static const u8 a[6] = { 0x55, 0x44, 0x33, 0x22, 0x11, 0x00 };

    scenario = "log text";
    scenarios++;
    bt_fmt(t, sizeof(t), "%s %d %u %x %04x %02x%% %a", "ab", -12, 34u, 0xBEEFu, 0x2Au, 7u, a);
    CHECK(strcmp(t, "ab -12 34 beef 002a 07% 00:11:22:33:44:") == 0);    /* cut at the buffer's end */
    bt_fmt(t, sizeof(t), "%h|%h", a, 3u, a, 0u);
    CHECK(strcmp(t, "55 44 33|") == 0);
    bt_fmt(t, 4, "%d", -2147483647 - 1);
    CHECK(strcmp(t, "-21") == 0);
    bt_fmt(t, 1, "abc");
    CHECK(t[0] == 0);
    bt_fmt(t, sizeof(t), "%6u|%s|%", 42u, (const char *)0);
    CHECK(strcmp(t, "    42||") == 0);
}

int main(int argc, char **argv)
{
    verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
    test_fmt();
    test_keymap();
    test_hidparse();
    test_bringup();
    test_search();
    test_add_mouse();
    test_add_keyboard();
    test_boot();
    test_reconnect();
    test_restart();
    test_pairing_failures();
    test_vanish();
    test_key_rejected();
    test_many();
    test_remove();
    test_other();
    test_hostile();
    test_hostile_sdp();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("bluetooth stack tests: ok (%d scenarios)\n", scenarios);
    return 0;
}
