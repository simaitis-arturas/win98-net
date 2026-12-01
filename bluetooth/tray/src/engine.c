/* engine.c - see engine.h.
 *
 * One thread reads packets from the driver and feeds them to the stack. A
 * read waits 20 ms at most, so the stack's clock (timeouts, key repeat)
 * ticks at least that often. Everything the stack does - sending packets,
 * the registry, injecting input - happens in this thread, inside one lock
 * that the window's snapshots take too. */
#include <windows.h>
#include <stdarg.h>
#include "engine.h"
#include "btio.h"
#include "btlog.h"
#include "store.h"
#include "inject.h"

#define READ_MS     20
#define MAX_REQ     8

enum { RQ_SEARCH, RQ_CANCEL, RQ_ADD, RQ_ADD_CANCEL, RQ_PIN, RQ_CONFIRM, RQ_CONNECT, RQ_REMOVE };

struct request {
    int kind;
    int yes;
    unsigned char addr[6];
    char pin[17];
    struct bt_found found;
};

static CRITICAL_SECTION lock;
static HWND notify;
static HANDLE thread;
static volatile LONG quit;
static struct bt_stack stack;
static int live;                    /* the stack is running: its status is the status */
static bt_status own;               /* the status while it is not */
static struct request req[MAX_REQ];
static int nreq;
static unsigned char pkt[W98BT_MAX_PKT];

/* ------------------------------------------------------------ shared state */

/* the status while there is no radio to run the stack on */
static void set_status(int state, const char *fmt, ...)
{
    va_list ap;
    EnterCriticalSection(&lock);
    live = 0;
    own.state = state;
    va_start(ap, fmt);
    wvsprintfA(own.msg, fmt, ap);
    va_end(ap);
    LeaveCriticalSection(&lock);
    bt_log("status %d: %s", state, own.msg);
    PostMessageA(notify, WM_BT_STATUS, 0, 0);
    PostMessageA(notify, WM_BT_PAIRED, 0, 0);
}

void bte_get_status(bt_status *out)
{
    EnterCriticalSection(&lock);
    if (live) {
        ZeroMemory(out, sizeof(*out));
        out->state = stack.state;
        lstrcpynA(out->msg, stack.status, sizeof(out->msg));
        lstrcpynA(out->local_addr, stack.local_addr, sizeof(out->local_addr));
        lstrcpynA(out->local_name, stack.local_name, sizeof(out->local_name));
        out->searches = stack.searches;
        out->connected = bts_connected_count(&stack);
    } else
        *out = own;
    LeaveCriticalSection(&lock);
}

int bte_get_devices(struct bt_found *out, int max)
{
    int i, n = 0;
    EnterCriticalSection(&lock);
    if (live) {
        n = stack.found.count < max ? stack.found.count : max;
        for (i = 0; i < n; i++)
            out[i] = stack.found.dev[i];
    }
    LeaveCriticalSection(&lock);
    return n;
}

int bte_get_paired(bt_paired *out, int max)
{
    int i, n = 0;
    EnterCriticalSection(&lock);
    for (i = 0; live && i < BT_MAX_DEV && n < max; i++) {
        const struct bt_dev *d = &stack.dev[i];
        if (!bts_dev_listed(d))
            continue;
        memcpy(out[n].addr, d->rec.addr, 6);
        lstrcpynA(out[n].name, d->rec.name[0] ? d->rec.name : devlist_type_text(d->rec.cod), BT_NAME_MAX);
        out[n].cod = d->rec.cod;
        out[n].state = bts_dev_state_text(d);
        out[n].idle = d->state == DS_IDLE && d->rec.has_key;
        n++;
    }
    LeaveCriticalSection(&lock);
    return n;
}

void bte_get_prompt(struct bt_prompt *p)
{
    EnterCriticalSection(&lock);
    if (live)
        *p = stack.prompt;
    else
        ZeroMemory(p, sizeof(*p));
    LeaveCriticalSection(&lock);
}

/* --------------------------------------------------------------- requests */

static void post(const struct request *r)
{
    EnterCriticalSection(&lock);
    if (nreq < MAX_REQ)
        req[nreq++] = *r;
    LeaveCriticalSection(&lock);
}

static void post_kind(int kind)
{
    struct request r;
    ZeroMemory(&r, sizeof(r));
    r.kind = kind;
    post(&r);
}

static void post_addr(int kind, const unsigned char addr[6])
{
    struct request r;
    ZeroMemory(&r, sizeof(r));
    r.kind = kind;
    memcpy(r.addr, addr, 6);
    post(&r);
}

void bte_search(void)
{
    post_kind(RQ_SEARCH);
}

void bte_cancel(void)
{
    post_kind(RQ_CANCEL);
}

void bte_add(const struct bt_found *f)
{
    struct request r;
    ZeroMemory(&r, sizeof(r));
    r.kind = RQ_ADD;
    r.found = *f;
    post(&r);
}

void bte_add_cancel(void)
{
    post_kind(RQ_ADD_CANCEL);
}

void bte_pin(const char *pin)
{
    struct request r;
    ZeroMemory(&r, sizeof(r));
    r.kind = RQ_PIN;
    r.yes = pin != 0;
    if (pin)
        lstrcpynA(r.pin, pin, sizeof(r.pin));
    post(&r);
}

void bte_confirm(int yes)
{
    struct request r;
    ZeroMemory(&r, sizeof(r));
    r.kind = RQ_CONFIRM;
    r.yes = yes;
    post(&r);
}

void bte_connect(const unsigned char addr[6])
{
    post_addr(RQ_CONNECT, addr);
}

void bte_remove(const unsigned char addr[6])
{
    post_addr(RQ_REMOVE, addr);
}

/* with the lock held */
static void run_requests(void)
{
    int i;
    for (i = 0; i < nreq; i++) {
        const struct request *r = &req[i];
        switch (r->kind) {
        case RQ_SEARCH: bts_search(&stack); break;
        case RQ_CANCEL: bts_search_cancel(&stack); break;
        case RQ_ADD: bts_add(&stack, &r->found); break;
        case RQ_ADD_CANCEL: bts_add_cancel(&stack); break;
        case RQ_PIN: bts_pin(&stack, r->yes ? r->pin : 0); break;
        case RQ_CONFIRM: bts_confirm(&stack, r->yes); break;
        case RQ_CONNECT: bts_connect(&stack, r->addr); break;
        case RQ_REMOVE: bts_remove(&stack, r->addr); break;
        }
    }
    nreq = 0;
}

/* ------------------------------------------------- what the stack asks for */

static int op_send_cmd(void *ctx, const u8 *p, unsigned len)
{
    (void)ctx;
    return bt_send(0, p, len);
}

static int op_send_acl(void *ctx, const u8 *p, unsigned len)
{
    (void)ctx;
    return bt_send(1, p, len);
}

static void op_log(void *ctx, const char *line)
{
    (void)ctx;
    bt_log("%s", line);
}

static void op_notify(void *ctx, unsigned what)
{
    (void)ctx;
    if (what & BT_N_STATUS)
        PostMessageA(notify, WM_BT_STATUS, 0, 0);
    if (what & BT_N_FOUND)
        PostMessageA(notify, WM_BT_DEVICES, 0, 0);
    if (what & BT_N_DEVICES)
        PostMessageA(notify, WM_BT_PAIRED, 0, 0);
    if (what & BT_N_PROMPT)
        PostMessageA(notify, WM_BT_PROMPT, 0, 0);
    if (what & BT_N_ALERT)
        PostMessageA(notify, WM_BT_ALERT, 0, 0);
}

static const struct bt_ops ops = {
    0, op_send_cmd, op_send_acl, op_log, op_notify, store_save, store_delete,
    inject_mouse, inject_key, inject_locks
};

/* ------------------------------------------------------------ the thread */

/* waits up to ms, returning early when asked to quit */
static void nap(DWORD ms)
{
    DWORD t0 = GetTickCount();
    while (!quit && GetTickCount() - t0 < ms)
        Sleep(100);
}

/* one packet from the driver into the stack, then the clock and the user's
 * requests. Returns 0, -1 when the radio stopped answering, -2 when the
 * driver failed. */
static int step(DWORD wait)
{
    int len = bt_read(pkt, wait), dead;
    if (len < 0)
        return -2;
    EnterCriticalSection(&lock);
    if (len >= 2)
        bts_rx(&stack, pkt[0], pkt + 1, (unsigned)len - 1);
    run_requests();
    bts_tick(&stack, GetTickCount());
    dead = stack.dead;
    LeaveCriticalSection(&lock);
    return dead ? -1 : 0;
}

/* the radio is there: run the stack on it until it fails or we quit */
static int run_stack(void)
{
    char name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD nl = sizeof(name);
    int r = 0;

    /* other devices see this computer under its Windows name */
    if (!GetComputerNameA(name, &nl) || !name[0])
        lstrcpyA(name, "VAIO");
    bt_flush();
    EnterCriticalSection(&lock);
    bts_init(&stack, &ops, name);
    stack.debug = bt_switch("debug");
    inject_repeat(&stack.repeat_delay, &stack.repeat_interval);
    store_load(&stack);
    nreq = 0;
    live = 1;
    bts_start(&stack, GetTickCount());
    LeaveCriticalSection(&lock);

    while (!quit && r == 0)
        r = step(READ_MS);

    /* Leaving: no key may stay down, and the devices are told that we go,
     * so that they do not wait for their link to time out. */
    EnterCriticalSection(&lock);
    bts_shutdown(&stack);
    LeaveCriticalSection(&lock);
    if (r == 0) {
        DWORD t0 = GetTickCount();
        while (GetTickCount() - t0 < 500 && step(READ_MS) == 0)
            ;
    }
    return r;
}

static DWORD WINAPI engine_thread(void *arg)
{
    int failures = 0;
    (void)arg;
    while (!quit) {
        W98BT_INFO in;
        int e = bt_open(), r, was_ready;
        if (e) {
            set_status(BS_NO_DRIVER, "The Bluetooth driver (W98BT.SYS) is not installed or not running.");
            nap(5000);
            continue;
        }
        if (bt_info(&in) != 0 || in.version != W98BT_VERSION) {
            set_status(BS_NO_DRIVER, "The Bluetooth driver does not match this BtTray (reinstall both).");
            bt_close();
            nap(10000);
            continue;
        }
        if (in.state != W98BT_STATE_RUNNING) {
            set_status(BS_NO_DRIVER, "The Bluetooth radio did not start (driver step %lu, status %08lx).",
                       in.start_step, in.start_status);
            bt_close();
            nap(5000);
            continue;
        }
        r = run_stack();
        EnterCriticalSection(&lock);
        was_ready = stack.state != BS_STARTING;
        LeaveCriticalSection(&lock);
        bt_close();
        if (quit)
            break;
        if (was_ready)
            failures = 0;
        if (r == -2) {
            set_status(BS_NO_DRIVER, "Lost contact with the Bluetooth driver; retrying...");
            nap(2000);
        } else {
            failures++;
            set_status(BS_NOT_ANSWERING, "The Bluetooth radio is not answering (try %d).", failures);
            nap(5000);
        }
    }
    return 0;
}

void bte_start(HWND wnd)
{
    DWORD id;
    InitializeCriticalSection(&lock);
    notify = wnd;
    own.state = BS_STARTING;
    lstrcpyA(own.msg, "Starting...");
    thread = CreateThread(0, 0, engine_thread, 0, 0, &id);
}

void bte_stop(void)
{
    InterlockedExchange((LONG *)&quit, 1);
    if (thread) {
        WaitForSingleObject(thread, 7000);   /* a driver call may block for a few seconds */
        CloseHandle(thread);
        thread = 0;
    }
}
