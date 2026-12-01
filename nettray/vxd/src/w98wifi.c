/*
 * w98wifi.c - W98WIFI.VXD, a minimal dynamically loaded NDIS 3.1 protocol VxD
 * for Windows 98 that gives NETTRAY.EXE access to the wireless adapter:
 * OID query/set, sending raw frames and receiving EAPOL (0x888E) frames.
 *
 * The app loads it with CreateFile("\\\\.\\<path>\\W98WIFI.VXD") - no
 * installation. Everything is non-blocking: requests that NDIS completes
 * asynchronously are polled by the app.
 *
 * NDIS is called through VxD services of device 0x0028 (NDIS.VXD). The
 * service numbers were recovered from WinPcap 3.1's npf.vxd (see
 * docs/VXD.md); all callbacks/services use stdcall.
 *
 * Build: clang -target i686-pc-windows-msvc, linked to LE by tools/mkvxd.py.
 */
#include "w98wifi_api.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

#define NDIS_STATUS_SUCCESS       0x00000000
#define NDIS_STATUS_PENDING       0x00000103
#define NDIS_STATUS_NOT_ACCEPTED  0x00010003
#define NDIS_STATUS_FAILURE       0xC0000001
#define NDIS_STATUS_RESOURCES     0xC000009A

/* ------------------------------------------------------- NDIS services */
/* VxDJmp NDIS service: int 20h + dword (0x0028 << 16 | 0x8000 | service) */
#define NDIS_STUB(sym, svc) \
    __asm__(".text\n.globl " sym "\n" sym ":\n\tint $0x20\n\t.long 0x00288000+" svc "\n")

NDIS_STUB("_NdisAllocateMemory@16", "0x0a");
NDIS_STUB("_NdisAllocatePacketPool@16", "0x16");
NDIS_STUB("_NdisAllocatePacket@12", "0x18");
NDIS_STUB("_NdisAllocateBufferPool@12", "0x1c");
NDIS_STUB("_NdisAllocateBuffer@20", "0x1e");
NDIS_STUB("_NdisFreeBuffer@4", "0x20");
NDIS_STUB("_NdisChainBufferAtFront@8", "0x23");
NDIS_STUB("_NdisUnchainBufferAtFront@8", "0x25");
NDIS_STUB("_NdisRegisterProtocol@16", "0x29");
NDIS_STUB("_NdisOpenAdapter@44", "0x2b");
NDIS_STUB("_NdisCloseAdapter@8", "0x2c");
NDIS_STUB("_NdisSend@12", "0x2d");
NDIS_STUB("_NdisRequest@12", "0x30");

void __stdcall NdisAllocateMemory(void **va, u32 len, u32 flags, u32 highest);
void __stdcall NdisAllocatePacketPool(u32 *st, void **pool, u32 count, u32 reserved);
void __stdcall NdisAllocatePacket(u32 *st, void **pkt, void *pool);
void __stdcall NdisAllocateBufferPool(u32 *st, void **pool, u32 count);
void __stdcall NdisAllocateBuffer(u32 *st, void **buf, void *pool, void *va, u32 len);
void __stdcall NdisFreeBuffer(void *buf);
void __stdcall NdisChainBufferAtFront(void *pkt, void *buf);
void __stdcall NdisUnchainBufferAtFront(void *pkt, void **buf);
void __stdcall NdisRegisterProtocol(u32 *st, void **handle, void *chars, u32 len);
void __stdcall NdisOpenAdapter(u32 *st, u32 *open_err, void **binding, u32 *medium_index,
                               u32 *media, u32 media_count, void *proto, void *ctx,
                               void *name, u32 options, void *addressing);
void __stdcall NdisCloseAdapter(u32 *st, void *binding);
void __stdcall NdisSend(u32 *st, void *binding, void *pkt);
void __stdcall NdisRequest(u32 *st, void *binding, void *req);

/* ----------------------------------------------------------- runtime */

void *memcpy(void *d, const void *s, unsigned int n)
{
    u8 *dd = (u8 *)d;
    const u8 *ss = (const u8 *)s;
    while (n--) *dd++ = *ss++;
    return d;
}

void *memset(void *d, int c, unsigned int n)
{
    u8 *dd = (u8 *)d;
    while (n--) *dd++ = (u8)c;
    return d;
}

static u32 irq_save(void)
{
    u32 f;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(f) : : "memory");
    return f;
}

static void irq_restore(u32 f)
{
    __asm__ volatile("pushl %0; popfl" : : "r"(f) : "memory", "cc");
}

static void eth_query(W98WIFI_ETH *out);     /* wired link, below */
static void eth_regs_query(W98WIFI_ETH_REGS *out);

static void put32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

/* --------------------------------------------------------------- trace */
/* Appends lines to C:\W98WIFI.LOG through IFSMgr_Ring0_FileIO. Only called
 * from thread context (dynamic init and DeviceIoControl), never from NDIS
 * callbacks. The same call sequence is proven on this machine by the
 * athw.sys diagnostic builds. */

static int r0_fileio(u32 *eax, u32 ebx, u32 ecx, u32 edx, const void *esi)
{
    u32 a = *eax, b = ebx, c = ecx, d = edx, s = (u32)esi;
    u8 cf;
    __asm__ volatile("int $0x20\n\t.long 0x00400032\n\tsetc %[cf]"
                     : "+a"(a), "+b"(b), "+c"(c), "+d"(d), "+S"(s), [cf] "=m"(cf)
                     : : "edi", "memory", "cc");
    *eax = a;
    return cf;
}

static int trace_on = 1;

static void trace(const char *msg, u32 val)
{
    static char line[96];
    static const char hx[] = "0123456789abcdef";
    u32 n = 0, eax, h, size, i;
    if (!trace_on)
        return;
    while (*msg && n < 70) line[n++] = *msg++;
    line[n++] = ' ';
    for (i = 0; i < 8; i++) line[n++] = hx[(val >> (28 - 4 * i)) & 15];
    line[n++] = '\r';
    line[n++] = '\n';
    eax = 0xD500;                                   /* R0_OPENCREATFILE */
    if (r0_fileio(&eax, 0x6042, 0, 0x11, "C:\\W98WIFI.LOG") || !eax) {
        trace_on = 0;                               /* give up quietly */
        return;
    }
    h = eax;
    size = 0xD800;                                  /* R0_GETFILESIZE */
    if (r0_fileio(&size, h, 0, 0, 0))
        size = 0;
    eax = 0xD601;                                   /* R0_WRITEFILE */
    r0_fileio(&eax, h, n, size, line);
    eax = 0xD700;                                   /* R0_CLOSEFILE */
    r0_fileio(&eax, h, 0, 0, 0);
}

/* -------------------------------------------------------------- state */

#define RXQ_SLOTS   16
#define RX_MAX      1600
#define TX_SLOTS    4

static void *proto_handle;
static u32 proto_status = 0xFFFFFFFF;
static void *binding;
static u32 adapter_state;
static u32 open_status;
static u32 open_err;
static u32 medium_index;
static u32 media[1];                  /* NdisMedium802_3 = 0 */
static char adapter_name[64];
static struct { u16 len, max; char *buf; } adapter_str;
static void *packet_pool, *buffer_pool;

static W98WIFI_INFO info;

/* OID requests: independent slots, so one request that NDIS never completes
 * does not block the others */
static struct {
    u8 ndis_req[64];                  /* NDIS_REQUEST (Win9x layout, 40 bytes used) */
    u8 *buf;                          /* W98WIFI_OID_MAX bytes */
    u32 state, status, len;
} rq[W98WIFI_REQ_SLOTS];

/* receive queue */
static u8 *rxq_mem;                   /* RXQ_SLOTS * RX_MAX */
static u32 rxq_len[RXQ_SLOTS];
static u32 rxq_head, rxq_tail;

/* send slots */
static u8 *tx_mem;                    /* TX_SLOTS * RX_MAX */
static void *tx_pkt[TX_SLOTS];
static u32 tx_busy[TX_SLOTS];

/* NDIS_REQUEST field offsets (Win9x) */
#define RQ_TYPE     16
#define RQ_OID      20
#define RQ_BUF      24
#define RQ_LEN      28
#define RQ_DONE     32
#define RQ_NEEDED   36

/* ---------------------------------------------------------- callbacks */

static void __stdcall cb_open_complete(void *ctx, u32 status, u32 err)
{
    (void)ctx; (void)err;
    open_status = status;
    adapter_state = status == NDIS_STATUS_SUCCESS ? W98WIFI_OPEN : W98WIFI_FAILED;
}

static void __stdcall cb_close_complete(void *ctx, u32 status)
{
    (void)ctx; (void)status;
    adapter_state = W98WIFI_CLOSED;
}

static void tx_release(void *pkt)
{
    int i;
    void *buf = 0;
    for (i = 0; i < TX_SLOTS; i++)
        if (tx_pkt[i] == pkt && tx_busy[i]) {
            NdisUnchainBufferAtFront(pkt, &buf);
            if (buf)
                NdisFreeBuffer(buf);
            tx_busy[i] = 0;
            return;
        }
}

static void __stdcall cb_send_complete(void *ctx, void *pkt, u32 status)
{
    (void)ctx;
    if (status != NDIS_STATUS_SUCCESS)
        info.tx_failed++;
    tx_release(pkt);
}

static void __stdcall cb_transfer_complete(void *ctx, void *pkt, u32 status, u32 bytes)
{
    (void)ctx; (void)pkt; (void)status; (void)bytes;
}

static void __stdcall cb_reset_complete(void *ctx, u32 status)
{
    (void)ctx; (void)status;
}

static void __stdcall cb_request_complete(void *ctx, void *req, u32 status)
{
    int i;
    (void)ctx;
    info.req_completed++;
    for (i = 0; i < W98WIFI_REQ_SLOTS; i++)
        if ((void *)rq[i].ndis_req == req) {
            if (rq[i].state == W98WIFI_REQ_ORPHAN) {
                rq[i].state = W98WIFI_REQ_IDLE;     /* nobody waits for it any more */
            } else {
                rq[i].status = status;
                rq[i].state = W98WIFI_REQ_DONE;
            }
            return;
        }
}

static u32 __stdcall cb_receive(void *ctx, void *mac_ctx, void *hdr, u32 hdr_size,
                                void *la, u32 la_size, u32 pkt_size)
{
    const u8 *h = (const u8 *)hdr;
    u32 next, total;
    u8 *slot;
    (void)ctx; (void)mac_ctx;
    if (hdr_size < 14 || h[12] != 0x88 || h[13] != 0x8e)
        return NDIS_STATUS_NOT_ACCEPTED;
    if (la_size < pkt_size) {
        info.rx_truncated++;
        return NDIS_STATUS_NOT_ACCEPTED;
    }
    total = hdr_size + pkt_size;
    if (total > RX_MAX) {
        info.rx_truncated++;
        return NDIS_STATUS_NOT_ACCEPTED;
    }
    next = (rxq_head + 1) % RXQ_SLOTS;
    if (next == rxq_tail) {
        info.rx_dropped++;
        return NDIS_STATUS_NOT_ACCEPTED;
    }
    slot = rxq_mem + rxq_head * RX_MAX;
    memcpy(slot, hdr, hdr_size);
    memcpy(slot + hdr_size, la, pkt_size);
    rxq_len[rxq_head] = total;
    rxq_head = next;
    info.rx_eapol++;
    return NDIS_STATUS_SUCCESS;
}

static void __stdcall cb_receive_complete(void *ctx) { (void)ctx; }

static void __stdcall cb_status(void *ctx, u32 status, void *buf, u32 size)
{
    (void)ctx; (void)buf; (void)size;
    info.last_indication = status;
}

static void __stdcall cb_status_complete(void *ctx) { (void)ctx; }

static void __stdcall cb_bind(u32 *status, void *bind_ctx, void *name, void *s1, void *s2)
{
    (void)bind_ctx; (void)name; (void)s1; (void)s2;
    *status = NDIS_STATUS_FAILURE;      /* we only open adapters on request */
}

static void __stdcall cb_unbind(u32 *status, void *ctx, void *unbind_ctx)
{
    u32 st = NDIS_STATUS_SUCCESS;
    (void)ctx; (void)unbind_ctx;
    if (binding && adapter_state == W98WIFI_OPEN) {
        NdisCloseAdapter(&st, binding);
        adapter_state = W98WIFI_CLOSED;
    }
    *status = st == NDIS_STATUS_PENDING ? NDIS_STATUS_SUCCESS : st;
}

static void __stdcall cb_unload(void) { }

/* ------------------------------------------------------------- init */

static const char proto_name[] = "W98WIFI";

/* Win9x NDIS_PROTOCOL_CHARACTERISTICS (NDIS 3.10, byte packed, 0x42 bytes) */
static u8 chars[0x42];

static void set_handler(int off, void *fn) { put32(chars + off, (u32)fn); }

/* returns 1 on success (control dispatch: cmp eax,1 -> CF clear) */
u32 __stdcall vxd_init(void)
{
    static int done;
    u32 st;
    trace("init: enter, done flag", (u32)done);
    if (done)
        return 1;
    done = 1;
    info.version = W98WIFI_VERSION;

    {
        int i;
        for (i = 0; i < W98WIFI_REQ_SLOTS; i++) {
            NdisAllocateMemory((void **)&rq[i].buf, W98WIFI_OID_MAX, 0, 0xFFFFFFFF);
            trace("init: request buffer", (u32)rq[i].buf);
            if (!rq[i].buf)
                return 0;
        }
    }
    NdisAllocateMemory((void **)&rxq_mem, RXQ_SLOTS * RX_MAX, 0, 0xFFFFFFFF);
    trace("init:   rxq ptr", (u32)rxq_mem);
    NdisAllocateMemory((void **)&tx_mem, TX_SLOTS * RX_MAX, 0, 0xFFFFFFFF);
    trace("init:   tx ptr", (u32)tx_mem);
    if (!rxq_mem || !tx_mem)
        return 0;

    memset(chars, 0, sizeof(chars));
    chars[0] = 3;
    chars[1] = 0x0A;
    set_handler(0x06, (void *)cb_open_complete);
    set_handler(0x0A, (void *)cb_close_complete);
    set_handler(0x0E, (void *)cb_send_complete);
    set_handler(0x12, (void *)cb_transfer_complete);
    set_handler(0x16, (void *)cb_reset_complete);
    set_handler(0x1A, (void *)cb_request_complete);
    set_handler(0x1E, (void *)cb_receive);
    set_handler(0x22, (void *)cb_receive_complete);
    set_handler(0x26, (void *)cb_status);
    set_handler(0x2A, (void *)cb_status_complete);
    set_handler(0x2E, (void *)cb_bind);
    set_handler(0x32, (void *)cb_unbind);
    set_handler(0x36, (void *)cb_unload);
    chars[0x3A] = sizeof(proto_name) - 1;                   /* NDIS_STRING (ANSI) */
    chars[0x3C] = sizeof(proto_name);
    put32(chars + 0x3E, (u32)proto_name);

    st = NDIS_STATUS_FAILURE;
    trace("init: NdisRegisterProtocol", sizeof(chars));
    NdisRegisterProtocol(&st, &proto_handle, chars, sizeof(chars));
    trace("init:   -> status", st);
    trace("init:   -> handle", (u32)proto_handle);
    proto_status = st;
    info.protocol_status = st;
    return st == NDIS_STATUS_SUCCESS ? 1 : 0;
}

/* ------------------------------------------------------------ IOCTLs */

static u32 do_open(const char *name, u32 len)
{
    u32 st = NDIS_STATUS_FAILURE, i;
    if (adapter_state == W98WIFI_OPEN || adapter_state == W98WIFI_OPENING)
        return NDIS_STATUS_SUCCESS;
    if (!proto_handle || len == 0 || len >= sizeof(adapter_name))
        return NDIS_STATUS_FAILURE;
    memcpy(adapter_name, name, len);
    adapter_name[len] = 0;
    for (i = 0; i < len && adapter_name[i]; i++)
        ;
    adapter_str.len = (u16)i;
    adapter_str.max = (u16)sizeof(adapter_name);
    adapter_str.buf = adapter_name;

    if (!packet_pool) {
        NdisAllocatePacketPool(&st, &packet_pool, TX_SLOTS, 16);
        if (st != NDIS_STATUS_SUCCESS) { packet_pool = 0; return st; }
        NdisAllocateBufferPool(&st, &buffer_pool, TX_SLOTS);
        if (st != NDIS_STATUS_SUCCESS) { buffer_pool = 0; return st; }
        for (i = 0; i < TX_SLOTS; i++) {
            NdisAllocatePacket(&st, &tx_pkt[i], packet_pool);
            if (st != NDIS_STATUS_SUCCESS) tx_pkt[i] = 0;
        }
    }

    media[0] = 0;               /* NdisMedium802_3 */
    adapter_state = W98WIFI_OPENING;
    st = NDIS_STATUS_FAILURE;
    trace("open: NdisOpenAdapter", (u32)adapter_str.len);
    NdisOpenAdapter(&st, &open_err, &binding, &medium_index, media, 1, proto_handle,
                    (void *)&info, &adapter_str, 0, 0);
    trace("open:   -> status", st);
    if (st != NDIS_STATUS_PENDING)
        cb_open_complete(0, st, open_err);
    open_status = st;
    return st;
}

/* copy a slot's result to the app; a finished slot is released */
static void oid_result(u32 slot, u8 *out, u32 out_len, u32 *returned)
{
    W98WIFI_OID_OUT r;
    u32 n = 0, f;
    *returned = 0;
    if (slot >= W98WIFI_REQ_SLOTS || out_len < sizeof(r))
        return;
    f = irq_save();
    r.slot = slot;
    r.state = rq[slot].state;
    r.status = rq[slot].status;
    r.written = *(u32 *)(rq[slot].ndis_req + RQ_DONE);
    r.needed = *(u32 *)(rq[slot].ndis_req + RQ_NEEDED);
    irq_restore(f);
    memcpy(out, &r, sizeof(r));
    if (r.state == W98WIFI_REQ_DONE) {
        if (*(u32 *)(rq[slot].ndis_req + RQ_TYPE) == 0) {
            n = r.written < rq[slot].len ? r.written : rq[slot].len;
            if (n > out_len - sizeof(r))
                n = out_len - sizeof(r);
            memcpy(out + sizeof(r), rq[slot].buf, n);
        }
        rq[slot].state = W98WIFI_REQ_IDLE;
    }
    *returned = sizeof(r) + n;
}

static u32 do_oid(const u8 *in, u32 in_len, u8 *out, u32 out_len, u32 *returned)
{
    W98WIFI_OID_IN q;
    u32 st = NDIS_STATUS_FAILURE, f;
    int i, slot = -1;
    if (adapter_state != W98WIFI_OPEN || in_len < sizeof(q))
        return NDIS_STATUS_FAILURE;
    memcpy(&q, in, sizeof(q));
    if (q.length > W98WIFI_OID_MAX)
        q.length = W98WIFI_OID_MAX;
    if (q.set && in_len < sizeof(q) + q.length)
        return NDIS_STATUS_FAILURE;
    f = irq_save();
    for (i = 0; i < W98WIFI_REQ_SLOTS; i++)
        if (rq[i].state == W98WIFI_REQ_IDLE) {
            rq[i].state = W98WIFI_REQ_PENDING;
            slot = i;
            break;
        }
    irq_restore(f);
    if (slot < 0) {
        info.req_busy++;
        return NDIS_STATUS_RESOURCES;
    }
    if (q.set)
        memcpy(rq[slot].buf, in + sizeof(q), q.length);
    else
        memset(rq[slot].buf, 0, q.length);
    memset(rq[slot].ndis_req, 0, sizeof(rq[slot].ndis_req));
    put32(rq[slot].ndis_req + RQ_TYPE, q.set ? 1 : 0);
    put32(rq[slot].ndis_req + RQ_OID, q.oid);
    put32(rq[slot].ndis_req + RQ_BUF, (u32)rq[slot].buf);
    put32(rq[slot].ndis_req + RQ_LEN, q.length);
    rq[slot].len = q.length;
    info.req_total++;
    NdisRequest(&st, binding, rq[slot].ndis_req);
    if (st == NDIS_STATUS_PENDING) {
        info.req_pended++;
    } else {
        rq[slot].status = st;
        rq[slot].state = W98WIFI_REQ_DONE;
    }
    oid_result((u32)slot, out, out_len, returned);
    return NDIS_STATUS_SUCCESS;
}

static void oid_abandon(u32 slot)
{
    u32 f;
    if (slot >= W98WIFI_REQ_SLOTS)
        return;
    f = irq_save();
    if (rq[slot].state == W98WIFI_REQ_PENDING) {
        rq[slot].state = W98WIFI_REQ_ORPHAN;
        info.req_abandoned++;
    } else if (rq[slot].state == W98WIFI_REQ_DONE) {
        rq[slot].state = W98WIFI_REQ_IDLE;
    }
    irq_restore(f);
}

static u32 do_send(const u8 *frame, u32 len)
{
    u32 st = NDIS_STATUS_FAILURE, f;
    int i, slot = -1;
    void *buf = 0;
    if (adapter_state != W98WIFI_OPEN || len < 14 || len > RX_MAX)
        return NDIS_STATUS_FAILURE;
    f = irq_save();
    for (i = 0; i < TX_SLOTS; i++)
        if (!tx_busy[i] && tx_pkt[i]) {
            tx_busy[i] = 1;
            slot = i;
            break;
        }
    irq_restore(f);
    if (slot < 0)
        return NDIS_STATUS_RESOURCES;
    memcpy(tx_mem + slot * RX_MAX, frame, len);
    NdisAllocateBuffer(&st, &buf, buffer_pool, tx_mem + slot * RX_MAX, len);
    if (st != NDIS_STATUS_SUCCESS) {
        tx_busy[slot] = 0;
        info.tx_failed++;
        return st;
    }
    NdisChainBufferAtFront(tx_pkt[slot], buf);
    info.tx_frames++;
    st = NDIS_STATUS_FAILURE;
    NdisSend(&st, binding, tx_pkt[slot]);
    if (st != NDIS_STATUS_PENDING) {
        if (st != NDIS_STATUS_SUCCESS)
            info.tx_failed++;
        tx_release(tx_pkt[slot]);
    }
    return st == NDIS_STATUS_PENDING ? NDIS_STATUS_SUCCESS : st;
}

static u32 do_recv(u8 *out, u32 out_len, u32 *returned)
{
    u32 f = irq_save(), n = 0;
    if (rxq_tail != rxq_head) {
        n = rxq_len[rxq_tail];
        if (n > out_len)
            n = out_len;
        memcpy(out, rxq_mem + rxq_tail * RX_MAX, n);
        rxq_tail = (rxq_tail + 1) % RXQ_SLOTS;
    }
    irq_restore(f);
    *returned = n;
    return 0;
}

/* DIOCPARAMETERS (vwin32.h) */
typedef struct {
    u32 Internal1, VMHandle, Internal2, dwIoControlCode;
    u8 *lpvInBuffer;
    u32 cbInBuffer;
    u8 *lpvOutBuffer;
    u32 cbOutBuffer;
    u32 *lpcbBytesReturned;
    void *lpoOverlapped;
    u32 hDevice, tagProcess;
} DIOCPARAMS;

/* returns 0 on success (Win32 error code otherwise) */
u32 __stdcall vxd_ioctl(u32 code, u32 ddb, u32 hdevice, DIOCPARAMS *p)
{
    u32 returned = 0, st;
    (void)ddb; (void)hdevice;
    if (code != W98WIFI_IOCTL_RECV && code != W98WIFI_IOCTL_OID_RESULT && code != W98WIFI_IOCTL_ETH &&
        code != W98WIFI_IOCTL_ETH_REGS)
        trace("ioctl", code);
    switch (code) {
    case 0:                     /* DIOC_GETVERSION / open */
    case 0xFFFFFFFF:            /* DIOC_CLOSEHANDLE */
        return 0;
    case W98WIFI_IOCTL_INFO:
        info.adapter_state = adapter_state;
        info.open_status = open_status;
        if (p->cbOutBuffer >= sizeof(info)) {
            memcpy(p->lpvOutBuffer, &info, sizeof(info));
            returned = sizeof(info);
        }
        break;
    case W98WIFI_IOCTL_OPEN:
        st = do_open((const char *)p->lpvInBuffer, p->cbInBuffer);
        if (p->cbOutBuffer >= 4) {
            *(u32 *)p->lpvOutBuffer = st;
            returned = 4;
        }
        break;
    case W98WIFI_IOCTL_OID:
        st = do_oid(p->lpvInBuffer, p->cbInBuffer, p->lpvOutBuffer, p->cbOutBuffer, &returned);
        if (st != NDIS_STATUS_SUCCESS)
            return 31;          /* ERROR_GEN_FAILURE */
        break;
    case W98WIFI_IOCTL_OID_RESULT:
        if (p->cbInBuffer >= 4)
            oid_result(*(u32 *)p->lpvInBuffer, p->lpvOutBuffer, p->cbOutBuffer, &returned);
        break;
    case W98WIFI_IOCTL_OID_ABANDON:
        if (p->cbInBuffer >= 4)
            oid_abandon(*(u32 *)p->lpvInBuffer);
        break;
    case W98WIFI_IOCTL_SEND:
        st = do_send(p->lpvInBuffer, p->cbInBuffer);
        if (p->cbOutBuffer >= 4) {
            *(u32 *)p->lpvOutBuffer = st;
            returned = 4;
        }
        break;
    case W98WIFI_IOCTL_RECV:
        do_recv(p->lpvOutBuffer, p->cbOutBuffer, &returned);
        break;
    case W98WIFI_IOCTL_PEEK:
        /* read-only dump of resident system memory, for crash analysis */
        if (p->cbInBuffer >= 8) {
            u32 addr = ((u32 *)p->lpvInBuffer)[0], len = ((u32 *)p->lpvInBuffer)[1];
            if (addr < 0xC0000000 || len > 4096 || len > p->cbOutBuffer || addr + len < addr)
                return 87;      /* ERROR_INVALID_PARAMETER */
            trace("peek", addr);
            memcpy(p->lpvOutBuffer, (const void *)addr, len);
            returned = len;
        }
        break;
    case W98WIFI_IOCTL_ETH:
        if (p->cbOutBuffer < sizeof(W98WIFI_ETH))
            return 122;         /* ERROR_INSUFFICIENT_BUFFER */
        eth_query((W98WIFI_ETH *)p->lpvOutBuffer);
        returned = sizeof(W98WIFI_ETH);
        break;
    case W98WIFI_IOCTL_ETH_REGS:
        if (p->cbOutBuffer < sizeof(W98WIFI_ETH_REGS))
            return 122;         /* ERROR_INSUFFICIENT_BUFFER */
        eth_regs_query((W98WIFI_ETH_REGS *)p->lpvOutBuffer);
        returned = sizeof(W98WIFI_ETH_REGS);
        break;
    case W98WIFI_IOCTL_CLOSE:
        if (binding && adapter_state == W98WIFI_OPEN) {
            st = NDIS_STATUS_FAILURE;
            NdisCloseAdapter(&st, binding);
            if (st != NDIS_STATUS_PENDING)
                adapter_state = W98WIFI_CLOSED;
        }
        break;
    default:
        return 1;               /* ERROR_INVALID_FUNCTION */
    }
    if (p->lpcbBytesReturned)
        *p->lpcbBytesReturned = returned;
    return 0;
}

/* ------------------------------------------------------ wired link */
/* The AR8132's registers are memory-mapped (BAR0). Map them once with VMM's
 * _MapPhysToLinear (VMMCall device 1, service 6Ch, C convention: physical,
 * bytes, flags; linear in EAX, FFFFFFFF on failure) - the call the Ricoh SD
 * driver uses on this machine. PHY registers are read through REG_MDIO_CTRL
 * (1414h) exactly as Linux atl1c_read_phy_core does; the real-mode driver
 * owns the chip, so the whole exchange runs with interrupts off and puts
 * back the driver's auto-poll setting if it had one. */
#define ETH_MDIO_CTRL   0x1414
#define MDIO_BUSY       0x08000000
#define MDIO_START      0x00800000
#define MDIO_PRMBL      0x00400000
#define MDIO_READ       0x00200000
#define MDIO_AUTOPOLL   0x10000000

static volatile u8 *eth_regs;
static W98WIFI_ETH eth;
static int eth_probed;

static u32 pci_read(u32 bdf, u32 reg)
{
    u32 v, f = irq_save();
    __asm__ volatile("outl %0, %w1" : : "a"(0x80000000 | bdf << 8 | reg), "Nd"(0xCF8));
    __asm__ volatile("inl %w1, %0" : "=a"(v) : "Nd"(0xCFC));
    irq_restore(f);
    return v;
}

static u32 map_phys(u32 pa, u32 len)
{
    u32 r;
    __asm__ volatile("pushl $0\n\t"
                     "pushl %2\n\t"
                     "pushl %1\n\t"
                     "int $0x20\n\t"
                     ".long 0x0001006C\n\t"
                     "addl $12, %%esp\n\t"
                     : "=a"(r) : "r"(pa), "r"(len) : "ecx", "edx", "memory", "cc");
    return r;
}

static void io_delay(void)          /* about 1 us */
{
    u8 v;
    __asm__ volatile("inb $0x80, %0" : "=a"(v));
}

static u32 eth_rd(u32 reg) { return *(volatile u32 *)(eth_regs + reg); }
static void eth_wr(u32 reg, u32 v) { *(volatile u32 *)(eth_regs + reg) = v; }

/* A read takes about 15 us (25 MHz / 4 MDIO clock); give up after ~300 us.
 * Waits run with interrupts on: only the write that starts a read is
 * protected. (Build 1 kept interrupts off through 2 ms waits, three reads a
 * second - Windows stuttered while the PHY slept without a cable.) */
static int mdio_idle(void)
{
    int i;
    for (i = 0; i < 300; i++) {
        if (!(eth_rd(ETH_MDIO_CTRL) & (MDIO_BUSY | MDIO_START)))
            return 1;
        io_delay();
    }
    return 0;
}

static u32 mdio_read(u32 reg)
{
    u32 v = 0xFFFFFFFF, saved, f;
    if (!mdio_idle())
        return v;
    f = irq_save();
    saved = eth_rd(ETH_MDIO_CTRL);
    eth_wr(ETH_MDIO_CTRL, MDIO_PRMBL | (reg & 0x1F) << 16 | MDIO_START | MDIO_READ);
    irq_restore(f);
    if (mdio_idle())
        v = eth_rd(ETH_MDIO_CTRL) & 0xFFFF;
    if (saved & MDIO_AUTOPOLL)
        eth_wr(ETH_MDIO_CTRL, saved);
    return v;
}

static void eth_probe(void)
{
    u32 bus, dev, id, bar, lin;
    eth_probed = 1;
    for (bus = 0; bus < 16; bus++)
        for (dev = 0; dev < 32; dev++) {
            id = pci_read(bus << 8 | dev << 3, 0);  /* function 0 */
            if ((id & 0xFFFF) != 0x1969)
                continue;
            bar = pci_read(bus << 8 | dev << 3, 0x10);
            if (bar & 1)                /* I/O BAR: not this chip */
                continue;
            bar &= 0xFFFFFFF0;
            if (!bar)
                continue;
            lin = map_phys(bar, 0x2000);
            trace("eth chip", id);
            trace("eth bar", bar);
            if (lin == 0xFFFFFFFF || !lin)
                return;
            eth_regs = (volatile u8 *)lin;
            eth.found = 1;
            eth.pci = bus << 8 | dev << 3;
            eth.id = id;
            eth.bar = bar;
            return;
        }
}

static void eth_query(W98WIFI_ETH *out)
{
    if (!eth_probed)
        eth_probe();
    if (eth.found) {
        u32 lo, hi;
        /* one read per call: BMSR's link bit latches low, so a short drop
           shows once - the app wants two readings in a row anyway */
        eth.bmsr = mdio_read(1);
        eth.pssr = eth.bmsr != 0xFFFFFFFF && (eth.bmsr & 4) ? mdio_read(0x11) : 0xFFFFFFFF;
        lo = eth_rd(0x1488);
        hi = eth_rd(0x148C);
        eth.mac[0] = (u8)(hi >> 8); eth.mac[1] = (u8)hi;
        eth.mac[2] = (u8)(lo >> 24); eth.mac[3] = (u8)(lo >> 16);
        eth.mac[4] = (u8)(lo >> 8); eth.mac[5] = (u8)lo;
    }
    memcpy(out, &eth, sizeof(eth));
}

/* reads only: safe next to the chip's own driver */
static void eth_regs_query(W98WIFI_ETH_REGS *out)
{
    W98WIFI_ETH_REGS r;
    memset(&r, 0, sizeof(r));
    if (!eth_probed)
        eth_probe();
    if (eth.found) {
        r.found = 1;
        r.id = eth.id;
        r.mac_ctrl = eth_rd(0x1480);
        r.idle = eth_rd(0x1410);
        r.gphy = eth_rd(0x140C);
        r.r1418 = eth_rd(0x1418);
    }
    memcpy(out, &r, sizeof(r));
}

/* ------------------------------------------------- control proc + DDB */

__asm__(
    ".text\n"
    ".globl _W98WIFI_Control\n"
    "_W98WIFI_Control:\n"
    "\tcmpl $0x23, %eax\n"          /* W32_DEVICEIOCONTROL */
    "\tjne 1f\n"
    "\tpushl %esi\n"
    "\tpushl %edx\n"
    "\tpushl %ebx\n"
    "\tpushl %ecx\n"
    "\tcall _vxd_ioctl@16\n"
    "\tcmpl $1, %eax\n"
    "\tret\n"
    "1:\tcmpl $0x1b, %eax\n"        /* Sys_Dynamic_Device_Init */
    "\tjne 2f\n"
    "\tcall _vxd_init@0\n"
    "\tcmpl $1, %eax\n"             /* 1 -> CF clear (success) */
    "\tret\n"
    "2:\tcmpl $0x1c, %eax\n"        /* Sys_Dynamic_Device_Exit: refuse (protocol stays registered) */
    "\tjne 3f\n"
    "\tstc\n"
    "\tret\n"
    "3:\tclc\n"
    "\tret\n"

    ".data\n"
    ".p2align 2\n"
    ".globl _W98WIFI_DDB\n"
    "_W98WIFI_DDB:\n"
    "\t.long 0\n"                   /* DDB_Next */
    "\t.short 0x0400\n"             /* DDB_SDK_Version */
    "\t.short 0\n"                  /* DDB_Req_Device_Number (undefined) */
    "\t.byte 1, 0\n"                /* version 1.0 */
    "\t.short 0\n"                  /* DDB_Flags */
    "\t.ascii \"W98WIFI \"\n"       /* DDB_Name (8) */
    "\t.long 0x80000000\n"          /* DDB_Init_Order: Undefined_Init_Order */
    "\t.long _W98WIFI_Control\n"    /* DDB_Control_Proc */
    "\t.long 0, 0, 0, 0, 0, 0, 0, 0\n"
    "\t.ascii \"verP\"\n"           /* DDB_Prev 'Prev' */
    "\t.long 0x50\n"                /* DDB_Size */
    "\t.ascii \"1vsR2vsR3vsR\"\n"   /* Rsv1..Rsv3 */
);
