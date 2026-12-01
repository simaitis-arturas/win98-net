/* w98alc.c - W98ALC.SYS, the open Ethernet driver for the AR8132 on Windows
 * 98 SE: an NDIS 5.0 miniport around the driver (../drv: FreeBSD's alc on
 * the stand-in for FreeBSD's kernel). This file is only the Windows side:
 * the card's resources, its PCI configuration space, memory for DMA, the
 * interrupt, a timer, packets in and out. The model is the Wi-Fi driver's
 * ../../wifi/win98/w98ath.c, and most of this is the same.
 *
 * How the start went is written to the adapter's registry key as "Look..."
 * values (ALCLOOK.EXE shows them) and, stage by stage, to the text screen
 * (press Esc on the Windows 98 logo); the link's changes go to the text
 * screen too.
 *
 * Standby is the driver's business (../drv/eth.c: the power requests of
 * NDIS, and a look of its own once a second). This side only counts its
 * starts, in memory that a halt leaves alone: with the driver's own counts
 * the report then says what Windows 98 did at the last standby.
 *
 * What Windows 98's NDIS wants, learned with the Atheros XP drivers and
 * their shims: version 5.0 exactly; Send and
 * TransferData present; strings in Unicode; no error log, no NdisMSleep;
 * its own layout of buffers and packets (ndis98.h). */
#include "ndis98.h"
#include "port.h"
#include "look.h"
#include "eth.h"

void *memcpy(void *d, const void *s, size_t n);         /* ../../bsd/bsd_libc.c */

#define TAG 0x434C4157u                 /* "WALC" */
#define FRAME_MAX 1514
#define NRXPK 8                         /* packets to hand frames to Windows in */
#define NDMA 64                         /* pieces of memory for the card */
#define NBACKLOG 48                     /* frames from Windows the driver had no room for yet */
#define LINK_GRACE_MS 5000              /* after the start: how long the first link may take */

static struct adapter {
    NDIS_HANDLE handle;
    void *regs;                         /* the card's registers, mapped */
    ULONG regs_len;
    struct look look;
    struct eth *e;
    int irq_on, timer_on, maps_on, shutdown_on, halting;
    int link_now, link_told;            /* the link as the driver has it, and as Windows was told */
    ULONG up_ms;                        /* since the start, up to LINK_GRACE_MS */
    struct { void *va; ULONG pa, len; } dma[NDMA];
    int n_dma;
    NDIS_HANDLE packet_pool, buffer_pool;
    struct { void *packet, *buffer; UCHAR *data; int busy; } rx[NRXPK];
    UCHAR *rx_mem;
    UCHAR tx_copy[FRAME_MAX];
    UCHAR *backlog;                     /* NBACKLOG frames of FRAME_MAX bytes */
    USHORT backlog_len[NBACKLOG];
    int backlog_head, backlog_count;
    ULONG rx_dropped;
    /* what NDIS keeps its interrupt and timer state in (opaque, zeroed) */
    ULONG interrupt[64], timer[64];
} ad;

/* not in ad, which every start clears: how many times the adapter was
 * started since the driver was loaded */
static ULONG starts;

/* ------------------------------------------------------- a stack of our own */
/* Windows 98 gives a driver only a few kilobytes of stack, and FreeBSD's
 * code calls deep. So the driver runs on a stack of our own. Only the
 * outermost entry switches: an entry that arrives while another is inside
 * (or while one is blocked in Windows on our stack) stays on the stack it
 * came with. The interrupt handler itself never switches; it does very
 * little. */
#define OWN_STACK 1                     /* 0: stay on Windows' stack (to rule this out when testing) */
#define STACK_SIZE 0x10000
static UCHAR *stack_mem;
static volatile int stack_depth;

ULONG __cdecl call_on(ULONG (*fn)(void *), void *arg, void *top);
__asm__(".text\n"
        ".globl _call_on\n"
        "_call_on:\n"
        "\tpushl %ebp\n"
        "\tmovl %esp, %ebp\n"
        "\tmovl 8(%ebp), %ecx\n"      /* fn */
        "\tmovl 12(%ebp), %edx\n"     /* arg */
        "\tmovl 16(%ebp), %esp\n"     /* the new stack */
        "\tpushl %edx\n"
        "\tcall *%ecx\n"
        "\tmovl %ebp, %esp\n"         /* back: ebp is kept by every function */
        "\tpopl %ebp\n"
        "\tret\n");

static ULONG run(ULONG (*fn)(void *), void *arg)
{
    ULONG r;
    if (!stack_mem || stack_depth)
        return fn(arg);
    stack_depth++;
    r = call_on(fn, arg, stack_mem + STACK_SIZE - 16);
    stack_depth--;
    return r;
}

/* ------------------------------------------------------------ the screen */
/* The physical text screen, mapped with VMM's _MapPhysToLinear (VMMCall
 * 0001006Ch) as the Wi-Fi driver does: memory writes only. Rows 14 to 23. */
static volatile USHORT *vga;
static ULONG row;

static void screen(const char *a, const char *b)
{
    ULONG c = 0, lin;
    if (!vga) {
        __asm__ volatile("pushl $0\n\tpushl $4000\n\tpushl $0xB8000\n\t"
                         "int $0x20\n\t.long 0x0001006C\n\taddl $12, %%esp"
                         : "=a"(lin) : : "ecx", "edx", "memory", "cc");
        if (!lin || lin == 0xFFFFFFFFu)
            return;
        vga = (volatile USHORT *)lin;
    }
    for (; *a && c < 80; c++)
        vga[(14 + row) * 80 + c] = (USHORT)(0x1F00 | (UCHAR)*a++);
    for (; b && *b && c < 80; c++)
        vga[(14 + row) * 80 + c] = (USHORT)(0x1F00 | (UCHAR)*b++);
    for (; c < 80; c++)
        vga[(14 + row) * 80 + c] = 0x1F00 | ' ';
    row = (row + 1) % 10;
}

/* ------------------------------------------------- what the driver asks */
void *port_alloc(size_t size)
{
    ULONG *p = NULL;
    if (NdisAllocateMemoryWithTag((void **)&p, (UINT)size + 8, TAG) != NDIS_STATUS_SUCCESS || !p)
        return NULL;
    p[0] = (ULONG)size + 8;             /* NdisFreeMemory wants the length back */
    return p + 2;
}

void port_free(void *v)
{
    ULONG *p = (ULONG *)v - 2;
    if (v)
        NdisFreeMemory(p, p[0], 0);
}

void port_delay(unsigned usec)
{
    for (; usec > 50; usec -= 50)
        KeStallExecutionProcessor(50);
    if (usec)
        KeStallExecutionProcessor(usec);
}

void port_log(const char *fmt, va_list ap)
{
    (void)fmt;
    (void)ap;
}

/* a check inside the driver failed: going on would run on bad data, so stop
 * here with the reason on the text screen */
void port_panic(const char *why)
{
    screen("W98ALC stopped: ", why);
    for (;;)
        KeStallExecutionProcessor(50);
}

uint32_t port_reg_read(void *regs, unsigned reg)
{
    return *(volatile uint32_t *)((char *)regs + reg);
}

void port_reg_write(void *regs, unsigned reg, uint32_t val)
{
    *(volatile uint32_t *)((char *)regs + reg) = val;
}

uint16_t port_reg_read16(void *regs, unsigned reg)
{
    return *(volatile uint16_t *)((char *)regs + reg);
}

void port_reg_write16(void *regs, unsigned reg, uint16_t val)
{
    *(volatile uint16_t *)((char *)regs + reg) = val;
}

/* The card's PCI configuration space. The driver asks while it attaches,
 * which is inside MiniportInitialize; when it is woken from standby, which
 * is inside a request or the timer; and once a second from the timer, to
 * see whether the card lost power (six bytes read). */
int port_pci_read(void *os, unsigned off, void *buf, unsigned len)
{
    (void)os;
    return (int)NdisReadPciSlotInformation(ad.handle, 0, off, buf, len);
}

int port_pci_write(void *os, unsigned off, const void *buf, unsigned len)
{
    static UCHAR tmp[4];

    (void)os;
    if (len > sizeof(tmp))
        return 0;
    memcpy(tmp, buf, len);              /* NDIS takes a buffer it may write to */
    return (int)NdisWritePciSlotInformation(ad.handle, 0, off, tmp, len);
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    while (n--)
        *p++ = (unsigned char)c;
    return d;
}

/* memory the card reads and writes by itself: whole pages, in one piece */
void *port_dma_alloc(void *os, unsigned size, uint32_t *phys)
{
    NDIS_PHYSICAL_ADDRESS pa;
    void *va = NULL;

    (void)os;
    if (!size || ad.n_dma == NDMA)
        return NULL;
    size = (size + 4095) & ~4095u;
    pa.Low = pa.High = 0;
    NdisMAllocateSharedMemory(ad.handle, size, TRUE, &va, &pa);
    if (!va || pa.High)
        return NULL;
    ad.dma[ad.n_dma].va = va;
    ad.dma[ad.n_dma].pa = pa.Low;
    ad.dma[ad.n_dma].len = size;
    ad.n_dma++;
    *phys = pa.Low;
    return va;
}

/* The link changed. Windows is told from the timer or after an interrupt,
 * not from inside the call that noticed it. */
void port_link(void *os, int up)
{
    (void)os;
    ad.link_now = up;
}

static char *put_u(char *p, ULONG v)
{
    char t[10];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        *p++ = t[--n];
    *p = 0;
    return p;
}

/* Windows takes a new adapter for connected. The PHY needs a few seconds
 * for its first negotiation: only if there is still no link after that is
 * Windows told "disconnected". Later changes are told at once. */
static void tell_link(void)
{
    static char text[40];
    unsigned mbps = 0;
    int fdx = 0;
    char *p;

    if (ad.link_now == ad.link_told || ad.halting)
        return;
    if (!ad.link_now && ad.up_ms < LINK_GRACE_MS)
        return;
    ad.link_told = ad.link_now;
    if (ad.link_now && eth_link(ad.e, &mbps, &fdx)) {
        p = put_u(text, mbps);
        for (const char *s = fdx ? " Mbit/s, full duplex" : " Mbit/s, half duplex"; *s; )
            *p++ = *s++;
        *p = 0;
        screen("W98ALC: link up, ", text);
    } else
        screen("W98ALC: link down", NULL);
    NdisMIndicateStatus(ad.handle, ad.link_now ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT, NULL, 0);
    NdisMIndicateStatusComplete(ad.handle);
}

/* an Ethernet frame for Windows: copied into one of our packets. Windows is
 * asked to take its copy at once; a packet it keeps anyway comes back
 * through mp_return_packet. */
void port_rx(void *os, const uint8_t *frame, unsigned len)
{
    void *pk;
    UCHAR *nb;
    int i;

    (void)os;
    if (ad.halting || len < 14 || len > FRAME_MAX)
        return;
    for (i = 0; i < NRXPK && (ad.rx[i].busy || !ad.rx[i].packet); i++)
        ;
    if (i == NRXPK) {
        ad.rx_dropped++;
        return;
    }
    pk = ad.rx[i].packet;
    nb = ad.rx[i].buffer;
    memcpy(ad.rx[i].data, frame, len);
    NB_NEXT(nb) = NULL;
    NB_VA(nb) = ad.rx[i].data;
    NB_LEN(nb) = len;
    PK_HEAD(pk) = nb;
    PK_TAIL(pk) = nb;
    PK_PHYS(pk) = ((((ULONG)ad.rx[i].data) & 0xFFF) + len + 0xFFF) >> 12;
    PK_TOTAL(pk) = len;
    PK_COUNT(pk) = 1;
    PK_VALID(pk) = 1;
    PK_HDRSIZE(pk) = 14;
    PK_STATUS(pk) = NDIS_STATUS_RESOURCES;
    ad.rx[i].busy = 1;
    MB_PACKET_INDICATE(ad.handle)(ad.handle, &pk, 1);
    if (PK_STATUS(pk) != NDIS_STATUS_PENDING)
        ad.rx[i].busy = 0;
}

static void NTAPI mp_return_packet(NDIS_HANDLE ctx, void *packet)
{
    int i;
    (void)ctx;
    for (i = 0; i < NRXPK; i++)
        if (ad.rx[i].packet == packet)
            ad.rx[i].busy = 0;
}

/* ----------------------------------------------------------- the report */
static void at_stage(const char *what)
{
    screen("W98ALC: ", what);
}

/* one "Look<name>" string value in the adapter's registry key */
static void reg_text(NDIS_HANDLE cfg, const char *name, const char *text)
{
    static WCHAR wn[24], wt[80];
    static const char pre[] = "Look";
    NDIS_STRING key;
    NDIS_CONFIGURATION_PARAMETER v;
    NDIS_STATUS st;
    USHORT n = 0, t = 0;

    for (; pre[n]; n++)
        wn[n] = (WCHAR)pre[n];
    for (; *name && n < 23; n++)
        wn[n] = (WCHAR)(UCHAR)*name++;
    wn[n] = 0;
    for (; *text && t < 79; t++)
        wt[t] = (WCHAR)(UCHAR)*text++;
    wt[t] = 0;
    key.Buffer = wn;
    key.Length = (USHORT)(n * 2);
    key.MaximumLength = (USHORT)(n * 2 + 2);
    v.ParameterType = NdisParameterString;
    v.ParameterData.StringData.Buffer = wt;
    v.ParameterData.StringData.Length = (USHORT)(t * 2);
    v.ParameterData.StringData.MaximumLength = (USHORT)(t * 2 + 2);
    NdisWriteConfiguration(&st, cfg, &key, &v);
}

static void report(NDIS_HANDLE wrapper_cfg, const char *interrupt)
{
    static struct look_line lines[16];
    NDIS_HANDLE cfg = NULL;
    NDIS_STATUS st;
    int n, i;

    n = look_report(&ad.look, lines, 16);
    for (i = 0; i < n; i++)
        screen("W98ALC ", lines[i].text);
    NdisOpenConfiguration(&st, &cfg, wrapper_cfg);
    if (st != NDIS_STATUS_SUCCESS || !cfg)
        return;
    for (i = 0; i < n; i++)
        reg_text(cfg, lines[i].name, lines[i].text);
    reg_text(cfg, "Interrupt", interrupt);
    reg_text(cfg, "Driver", eth_name);
    NdisCloseConfiguration(cfg);
}

/* ------------------------------------------------------------ the miniport */
/* frames that waited for room in the driver, oldest first */
static void drain_backlog(void)
{
    while (ad.backlog_count &&
           eth_send(ad.e, ad.backlog + ad.backlog_head * FRAME_MAX, ad.backlog_len[ad.backlog_head])) {
        ad.backlog_head = (ad.backlog_head + 1) % NBACKLOG;
        ad.backlog_count--;
    }
}

static ULONG do_tick(void *arg)
{
    (void)arg;
    eth_tick(ad.e);
    if (ad.up_ms < LINK_GRACE_MS)
        ad.up_ms += eth_tick_ms;
    drain_backlog();
    tell_link();
    return 0;
}

static ULONG do_dpc(void *arg)
{
    (void)arg;
    eth_dpc(ad.e);
    drain_backlog();
    tell_link();
    return 0;
}

static void NTAPI mp_timer(void *sys1, void *ctx, void *sys2, void *sys3)
{
    (void)sys1;
    (void)ctx;
    (void)sys2;
    (void)sys3;
    if (ad.halting || !ad.e)
        return;
    run(do_tick, NULL);
    NdisSetTimer(ad.timer, eth_tick_ms);
}

static void NTAPI mp_isr(BOOLEAN *recognized, BOOLEAN *queue_dpc, NDIS_HANDLE ctx)
{
    BOOLEAN mine = (BOOLEAN)(ad.e && !ad.halting && eth_isr(ad.e));
    (void)ctx;
    *recognized = mine;
    *queue_dpc = mine;
}

static void NTAPI mp_handle_interrupt(NDIS_HANDLE ctx)
{
    (void)ctx;
    if (ad.halting || !ad.e)
        return;
    run(do_dpc, NULL);
}

static void NTAPI mp_shutdown(void *ctx)
{
    (void)ctx;
    if (ad.e)
        eth_quiet(ad.e);
}

/* the packets and buffers received frames are handed to Windows in */
static void rx_packets(void)
{
    NDIS_STATUS st;
    int i;

    if (NdisAllocateMemoryWithTag((void **)&ad.backlog, NBACKLOG * FRAME_MAX, TAG) != NDIS_STATUS_SUCCESS)
        ad.backlog = NULL;
    if (NdisAllocateMemoryWithTag((void **)&ad.rx_mem, NRXPK * 2048, TAG) != NDIS_STATUS_SUCCESS || !ad.rx_mem)
        return;
    NdisAllocatePacketPool(&st, &ad.packet_pool, NRXPK, 16);
    if (st != NDIS_STATUS_SUCCESS)
        return;
    NdisAllocateBufferPool(&st, &ad.buffer_pool, NRXPK);
    if (st != NDIS_STATUS_SUCCESS)
        return;
    for (i = 0; i < NRXPK; i++) {
        void *pk = NULL, *nb = NULL;
        NdisAllocatePacket(&st, &pk, ad.packet_pool);
        if (st != NDIS_STATUS_SUCCESS || !pk)
            return;
        NdisAllocateBuffer(&st, &nb, ad.buffer_pool, ad.rx_mem + i * 2048, FRAME_MAX);
        if (st != NDIS_STATUS_SUCCESS || !nb) {
            NdisFreePacket(pk);
            return;
        }
        ad.rx[i].data = ad.rx_mem + i * 2048;
        ad.rx[i].buffer = nb;
        ad.rx[i].packet = pk;
    }
}

static ULONG do_release(void *arg)
{
    int i;

    (void)arg;
    ad.halting = 1;
    if (ad.timer_on) {
        BOOLEAN cancelled;
        NdisMCancelTimer(ad.timer, &cancelled);
        ad.timer_on = 0;
    }
    if (ad.shutdown_on) {
        NdisMDeregisterAdapterShutdownHandler(ad.handle);
        ad.shutdown_on = 0;
    }
    if (ad.e)
        eth_stop(ad.e);                 /* the card's interrupts are off after this */
    if (ad.irq_on) {
        NdisMDeregisterInterrupt(ad.interrupt);
        ad.irq_on = 0;
    }
    if (ad.e) {
        eth_destroy(ad.e);              /* nothing of the card's memory is in use after this */
        ad.e = NULL;
    }
    for (i = 0; i < NRXPK; i++)
        if (ad.rx[i].packet) {
            NdisFreePacket(ad.rx[i].packet);
            ad.rx[i].packet = NULL;
        }
    if (ad.buffer_pool)
        NdisFreeBufferPool(ad.buffer_pool);
    if (ad.packet_pool)
        NdisFreePacketPool(ad.packet_pool);
    ad.buffer_pool = ad.packet_pool = NULL;
    if (ad.rx_mem)
        NdisFreeMemory(ad.rx_mem, NRXPK * 2048, 0);
    ad.rx_mem = NULL;
    if (ad.backlog)
        NdisFreeMemory(ad.backlog, NBACKLOG * FRAME_MAX, 0);
    ad.backlog = NULL;
    ad.backlog_count = 0;
    for (i = 0; i < ad.n_dma; i++)
        NdisMFreeSharedMemory(ad.handle, ad.dma[i].len, TRUE, ad.dma[i].va, ad.dma[i].pa, 0);
    ad.n_dma = 0;
    if (ad.maps_on)
        NdisMFreeMapRegisters(ad.handle);
    ad.maps_on = 0;
    if (ad.regs)
        NdisMUnmapIoSpace(ad.handle, ad.regs, ad.regs_len);
    ad.regs = NULL;
    return 0;
}

static void release(void)
{
    run(do_release, NULL);
    if (stack_mem)
        NdisFreeMemory(stack_mem, STACK_SIZE, 0);
    stack_mem = NULL;
}

/* the card: the part of the start that runs in the driver */
static const char *start_interrupt;
static UINT start_vector, start_level, start_have_irq;

static ULONG do_start(void *arg)
{
    NDIS_HANDLE handle = ad.handle;
    struct look *k = &ad.look;

    (void)arg;
    at_stage("the card");
    ad.e = eth_create(&ad, ad.regs, k);
    if (!ad.e) {
        /* a failed attach may have taken memory for the card: nothing uses it now */
        while (ad.n_dma) {
            ad.n_dma--;
            NdisMFreeSharedMemory(handle, ad.dma[ad.n_dma].len, TRUE, ad.dma[ad.n_dma].va, ad.dma[ad.n_dma].pa, 0);
        }
        return 0;
    }
    rx_packets();
    at_stage("interrupt");
    /* the card's own line (INTx), level triggered and shared; no MSI */
    if (start_have_irq && NdisMRegisterInterrupt(ad.interrupt, handle, start_vector, start_level, TRUE, TRUE,
                                                 NdisInterruptLevelSensitive) == NDIS_STATUS_SUCCESS) {
        ad.irq_on = 1;
        start_interrupt = "connected";
    } else
        start_interrupt = "not available: the card is polled";
    at_stage("interface up");
    if (eth_start(ad.e, ad.irq_on)) {
        NdisMRegisterAdapterShutdownHandler(handle, &ad, mp_shutdown);
        ad.shutdown_on = 1;
        NdisMInitializeTimer(ad.timer, handle, mp_timer, &ad);
        ad.timer_on = 1;
        NdisSetTimer(ad.timer, eth_tick_ms);
    }
    return 0;
}

static NDIS_STATUS NTAPI mp_init(NDIS_STATUS *open_error, UINT *medium_index, UINT *media, UINT n_media,
                                 NDIS_HANDLE handle, NDIS_HANDLE wrapper_cfg)
{
    static ULONG res[(sizeof(NDIS_RESOURCE_LIST) + 15 * sizeof(NDIS_RESOURCE)) / 4];
    static UCHAR pci[64];
    NDIS_RESOURCE_LIST *list = (NDIS_RESOURCE_LIST *)res;
    NDIS_STATUS st;
    UINT i, len = sizeof(res), vector = 0, level = 0, have_irq = 0;
    struct look *k = &ad.look;
    const char *interrupt = "none";

    (void)open_error;
    for (i = 0; i < n_media && media[i] != NdisMedium802_3; i++)
        ;
    if (i == n_media)
        return NDIS_STATUS_UNSUPPORTED_MEDIA;
    *medium_index = i;

    memset(&ad, 0, sizeof(ad));
    ad.handle = handle;
    ad.link_told = 1;                   /* Windows takes a new adapter for connected */
    {
        struct eth_power pw;

        eth_power_counts(&pw);
        k->starts = ++starts;
        k->sleeps = pw.sleeps;
        k->wakes = pw.wakes;
        k->recoveries = pw.recoveries;
    }
    NdisMSetAttributesEx(handle, (NDIS_HANDLE)&ad, 0, NDIS_ATTRIBUTE_BUS_MASTER, NdisInterfacePci);
    at_stage("started");

    /* how Windows set the card up */
    if (NdisReadPciSlotInformation(handle, 0, 0, pci, sizeof(pci)) == sizeof(pci)) {
        k->pci_vendor = (uint16_t)(pci[0] | pci[1] << 8);
        k->pci_device = (uint16_t)(pci[2] | pci[3] << 8);
        k->pci_rev = pci[8];
        k->pci_subvendor = (uint16_t)(pci[0x2c] | pci[0x2d] << 8);
        k->pci_subsystem = (uint16_t)(pci[0x2e] | pci[0x2f] << 8);
    }
    NdisMQueryAdapterResources(&st, wrapper_cfg, list, &len);
    if (st == NDIS_STATUS_SUCCESS)
        for (i = 0; i < list->Count; i++) {
            NDIS_RESOURCE *d = &list->PartialDescriptors[i];
            if (d->Type == CmResourceTypeMemory && !k->mem_len) {
                k->mem_phys = d->u.Memory.StartLow;
                k->mem_len = d->u.Memory.Length;
            } else if (d->Type == CmResourceTypeInterrupt && !have_irq) {
                level = d->u.Interrupt.Level;
                vector = d->u.Interrupt.Vector;
                k->irq = (uint8_t)level;
                have_irq = 1;
            }
        }

    /* A card that cannot be brought up is left alone. The driver still
     * loads, as an adapter without a cable, so the report can say how far
     * it got. (The chip's registers end below 2000h.) */
    if (k->mem_len >= 0x2000 && k->mem_phys &&
        NdisMMapIoSpace(&ad.regs, handle, k->mem_phys, 0, k->mem_len) == NDIS_STATUS_SUCCESS && ad.regs) {
        ad.regs_len = k->mem_len;
        ad.maps_on = NdisMAllocateMapRegisters(handle, 0, TRUE, 1, 4096) == NDIS_STATUS_SUCCESS;
        if (!OWN_STACK || NdisAllocateMemoryWithTag((void **)&stack_mem, STACK_SIZE, TAG) != NDIS_STATUS_SUCCESS)
            stack_mem = NULL;           /* then on Windows' stack */
        start_interrupt = "none";
        start_vector = vector;
        start_level = level;
        start_have_irq = have_irq;
        run(do_start, NULL);
        interrupt = start_interrupt;
    }
    report(wrapper_cfg, interrupt);
    return NDIS_STATUS_SUCCESS;
}

static void NTAPI mp_halt(NDIS_HANDLE ctx)
{
    (void)ctx;
    release();
}

static BOOLEAN NTAPI mp_hang(NDIS_HANDLE ctx)
{
    (void)ctx;
    return FALSE;                       /* the driver has its own watchdog for a transmitter that hangs */
}

static NDIS_STATUS NTAPI mp_reset(BOOLEAN *addressing_reset, NDIS_HANDLE ctx)
{
    (void)ctx;
    *addressing_reset = FALSE;
    return NDIS_STATUS_SUCCESS;
}

/* in order: behind what is already waiting, else straight to the driver;
 * what the driver has no room for waits; when that is full too it is lost */
static ULONG do_send(void *arg)
{
    unsigned n = (unsigned)(ULONG)arg;
    int i;

    drain_backlog();
    if (!ad.backlog_count && eth_send(ad.e, ad.tx_copy, n))
        return 0;
    if (!ad.backlog || ad.backlog_count == NBACKLOG)
        return 0;
    i = (ad.backlog_head + ad.backlog_count++) % NBACKLOG;
    memcpy(ad.backlog + i * FRAME_MAX, ad.tx_copy, n);
    ad.backlog_len[i] = (USHORT)n;
    return 0;
}

/* A frame from Windows: its pieces are copied together and it is ours from
 * then on. */
static NDIS_STATUS NTAPI mp_send(NDIS_HANDLE ctx, void *packet, UINT flags)
{
    UCHAR *b;
    ULONG n = 0;

    (void)ctx;
    (void)flags;
    if (!ad.e || ad.halting)
        return NDIS_STATUS_SUCCESS;
    for (b = PK_HEAD(packet); b; b = NB_NEXT(b)) {
        ULONG l = NB_LEN(b);
        if (l > FRAME_MAX - n)
            return NDIS_STATUS_SUCCESS;         /* longer than a frame: not sent */
        if (l && NB_VA(b))
            memcpy(ad.tx_copy + n, NB_VA(b), l);
        n += l;
    }
    run(do_send, (void *)n);
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI mp_transfer(void *packet, UINT *transferred, NDIS_HANDLE ctx, NDIS_HANDLE rx_ctx,
                                     UINT offset, UINT bytes)
{
    (void)packet;
    (void)ctx;
    (void)rx_ctx;
    (void)offset;
    (void)bytes;
    *transferred = 0;
    return NDIS_STATUS_FAILURE;
}

/* without the card: the few answers that let Windows finish its start */
static NDIS_STATUS no_card_query(NDIS_OID oid, void *buf, ULONG len, ULONG *written, ULONG *needed)
{
    static const UCHAR mac[6] = { 0x02, 0, 0, 0, 0, 0x02 };
    ULONG v = 0, n = 4;
    const void *src = &v;

    switch (oid) {
    case OID_GEN_MEDIA_SUPPORTED:
    case OID_GEN_MEDIA_IN_USE:          v = NdisMedium802_3; break;
    case OID_GEN_HARDWARE_STATUS:       v = NdisHardwareStatusReady; break;
    case OID_GEN_MAXIMUM_LOOKAHEAD:
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_GEN_MAXIMUM_FRAME_SIZE:    v = FRAME_MAX - 14; break;
    case OID_GEN_MAXIMUM_TOTAL_SIZE:
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
    case OID_GEN_TRANSMIT_BUFFER_SPACE:
    case OID_GEN_RECEIVE_BUFFER_SPACE:  v = FRAME_MAX; break;
    case OID_GEN_LINK_SPEED:            v = 100000; break;
    case OID_GEN_MAC_OPTIONS:
        v = NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_NO_LOOPBACK;
        break;
    case OID_GEN_MEDIA_CONNECT_STATUS:  v = NdisMediaStateDisconnected; break;
    case OID_GEN_MAXIMUM_SEND_PACKETS:  v = 1; break;
    case OID_GEN_CURRENT_PACKET_FILTER:
    case OID_GEN_XMIT_OK:
    case OID_GEN_RCV_OK:
    case OID_GEN_XMIT_ERROR:
    case OID_GEN_RCV_ERROR:
    case OID_GEN_RCV_NO_BUFFER:         v = 0; break;
    case OID_802_3_PERMANENT_ADDRESS:
    case OID_802_3_CURRENT_ADDRESS:     src = mac; n = 6; break;
    case OID_802_3_MAXIMUM_LIST_SIZE:   v = 32; break;
    default:
        return NDIS_STATUS_NOT_SUPPORTED;
    }
    if (len < n) {
        *needed = n;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    memcpy(buf, src, n);
    *written = n;
    return NDIS_STATUS_SUCCESS;
}

struct request { int set; NDIS_OID oid; void *buf; ULONG len, *done, *needed; };

static ULONG do_request(void *arg)
{
    struct request *r = arg;
    return r->set ? eth_set(ad.e, r->oid, r->buf, r->len, r->done, r->needed)
                  : eth_query(ad.e, r->oid, r->buf, r->len, r->done, r->needed);
}

static NDIS_STATUS NTAPI mp_query(NDIS_HANDLE ctx, NDIS_OID oid, void *buf, ULONG len, ULONG *written,
                                  ULONG *needed)
{
    struct request rq;

    (void)ctx;
    *written = 0;
    *needed = 0;
    if (!ad.e)
        return no_card_query(oid, buf, len, written, needed);
    rq.set = 0; rq.oid = oid; rq.buf = buf; rq.len = len; rq.done = written; rq.needed = needed;
    return run(do_request, &rq);
}

static NDIS_STATUS NTAPI mp_set(NDIS_HANDLE ctx, NDIS_OID oid, void *buf, ULONG len, ULONG *read, ULONG *needed)
{
    struct request rq;

    (void)ctx;
    *read = 0;
    *needed = 0;
    if (!ad.e) {
        if (oid == OID_GEN_CURRENT_PACKET_FILTER || oid == OID_GEN_CURRENT_LOOKAHEAD ||
            oid == OID_802_3_MULTICAST_LIST) {
            *read = len;
            return NDIS_STATUS_SUCCESS;
        }
        return NDIS_STATUS_INVALID_OID;
    }
    rq.set = 1; rq.oid = oid; rq.buf = buf; rq.len = len; rq.done = read; rq.needed = needed;
    return run(do_request, &rq);
}

NDIS_STATUS NTAPI DriverEntry(void *driver, void *registry_path)
{
    static NDIS_MINIPORT_CHARACTERISTICS ch;
    NDIS_HANDLE wrapper = NULL;
    NDIS_STATUS st;

    NdisInitializeWrapper(&wrapper, driver, registry_path, NULL);
    if (!wrapper)
        return NDIS_STATUS_FAILURE;
    memset(&ch, 0, sizeof(ch));
    ch.MajorNdisVersion = 5;
    ch.MinorNdisVersion = 0;
    ch.CheckForHangHandler = mp_hang;
    ch.HaltHandler = mp_halt;
    ch.HandleInterruptHandler = mp_handle_interrupt;
    ch.InitializeHandler = mp_init;
    ch.ISRHandler = mp_isr;
    ch.QueryInformationHandler = mp_query;
    ch.ResetHandler = mp_reset;
    ch.SendHandler = mp_send;
    ch.SetInformationHandler = mp_set;
    ch.TransferDataHandler = mp_transfer;
    ch.ReturnPacketHandler = mp_return_packet;
    st = NdisMRegisterMiniport(wrapper, &ch, sizeof(ch));
    if (st != NDIS_STATUS_SUCCESS) {
        NdisTerminateWrapper(wrapper, NULL);
        return NDIS_STATUS_FAILURE;
    }
    return NDIS_STATUS_SUCCESS;
}
