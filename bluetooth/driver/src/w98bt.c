/*
 * w98bt.c - W98BT.SYS: USB Bluetooth HCI transport for Windows 98 SE.
 *
 * A WDM function driver for a USB Bluetooth controller (the whole device, not
 * one interface: Windows 98 must not load its composite-device driver for it).
 * It configures the device and then only moves packets:
 *   HCI commands  -> control endpoint (class request, recipient device)
 *   HCI events    <- interrupt IN endpoint of interface 0
 *   ACL data     <-> bulk IN / bulk OUT endpoints of interface 0
 * Programs reach it through \\.\W98BT and the IOCTLs in w98bt_api.h.
 *
 * Only kernel functions that Widcomm's Windows 98 USB driver (BTWUSB.SYS,
 * 2003) also imports are used, so every one of them exists in Win98's NTKERN;
 * build.sh checks the import table against that list.
 */
#include <ntddk.h>
#include <usb.h>
#include <usbdlib.h>
#include <usbioctl.h>
#include "w98bt_api.h"
#include "bt_reasm.h"

#define TAG          0x74423839u    /* pool tag "98Bt" */
#define RING_SIZE    16384
#define CMD_TIMEOUT  2000           /* ms */
#define MAX_ERRORS   20             /* consecutive failed reads before a pipe gives up */
#define READ_LEN_EVT 64             /* interrupt read size (endpoint is 16 or 64) */
#define READ_LEN_ACL 1024

struct dev;

struct reader {
    struct dev *x;
    PIRP irp;
    PURB urb;
    unsigned char *buf;
    ULONG len;
    USBD_PIPE_HANDLE pipe;
    int busy;                       /* submitted and not yet finished */
    int errors;                     /* consecutive failures */
    struct bt_reasm ra;
    WORK_QUEUE_ITEM work;           /* reset the pipe and retry, at PASSIVE_LEVEL */
};

struct dev {
    PDEVICE_OBJECT self, lower, pdo;
    int link;                       /* symbolic link created */
    KSPIN_LOCK lock;
    int state;                      /* W98BT_STATE_* */
    int stopping;                   /* no new reads, no new requests */
    int active;                     /* IOCTLs in progress */
    KEVENT idle;                    /* readers == 0 (notification) */
    KEVENT rx;                      /* packet queued (synchronization) */
    KEVENT calls_done;              /* active == 0 (notification) */
    USBD_CONFIGURATION_HANDLE cfg;
    USBD_PIPE_HANDLE pipe_evt, pipe_in, pipe_out;
    struct reader evt, acl;
    unsigned char desc[18 + 512];
    ULONG desc_len;
    W98BT_INFO info;
    /* received packets: [type][len lo][len hi][bytes], oldest first */
    unsigned char ring[RING_SIZE];
    ULONG head, tail, used;
};

static UNICODE_STRING dev_name = { 0, 0, 0 }, link_name = { 0, 0, 0 };   /* .data, not .bss */

/* --------------------------------------------------------------- helpers */

static void *alloc(ULONG n)
{
    void *p = ExAllocatePoolWithTag(NonPagedPool, n, TAG);
    if (p)
        memset(p, 0, n);
    return p;
}

static NTSTATUS complete(PIRP irp, NTSTATUS st, ULONG_PTR info)
{
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static void sleep_ms(ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * (LONGLONG)ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

/* send one URB down and wait for it (PASSIVE_LEVEL only) */
static NTSTATUS submit_urb(struct dev *x, PURB urb, ULONG timeout_ms)
{
    KEVENT ev;
    IO_STATUS_BLOCK iosb;
    PIRP irp;
    PIO_STACK_LOCATION sp;
    NTSTATUS st;

    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(IOCTL_INTERNAL_USB_SUBMIT_URB, x->lower, NULL, 0, NULL, 0,
                                        TRUE, &ev, &iosb);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    sp = IoGetNextIrpStackLocation(irp);
    sp->Parameters.Others.Argument1 = urb;
    st = IoCallDriver(x->lower, irp);
    if (st == STATUS_PENDING) {
        LARGE_INTEGER t, *tp = NULL;
        if (timeout_ms) {
            t.QuadPart = -10000LL * (LONGLONG)timeout_ms;
            tp = &t;
        }
        if (KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, tp) == STATUS_TIMEOUT) {
            IoCancelIrp(irp);
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        }
        st = iosb.Status;
    }
    return st;
}

static void note_usb_error(struct dev *x, NTSTATUS st, USBD_STATUS us)
{
    x->info.usb_errors++;
    x->info.last_nt_status = (ULONG)st;
    x->info.last_usb_status = (ULONG)us;
}

/* ------------------------------------------------------- receive queue */

static void ring_put(struct dev *x, const unsigned char *p, ULONG n)
{
    ULONG i;
    for (i = 0; i < n; i++) {
        x->ring[x->head] = p[i];
        x->head = (x->head + 1) % RING_SIZE;
    }
    x->used += n;
}

static void ring_get(struct dev *x, unsigned char *p, ULONG n)
{
    ULONG i;
    for (i = 0; i < n; i++) {
        if (p)
            p[i] = x->ring[x->tail];
        x->tail = (x->tail + 1) % RING_SIZE;
    }
    x->used -= n;
}

/* drop the oldest packet (lock held) */
static void ring_drop_one(struct dev *x)
{
    unsigned char h[3];
    ring_get(x, h, 3);
    ring_get(x, NULL, h[1] | (h[2] << 8));
    x->info.queued--;
    x->info.dropped++;
}

/* bt_reasm callback: a whole packet arrived (completion routine, DISPATCH_LEVEL) */
static void queue_packet(void *ctx, unsigned char type, const unsigned char *pkt, unsigned len)
{
    struct dev *x = ctx;
    unsigned char h[3];
    KIRQL irql;

    h[0] = type;
    h[1] = (unsigned char)len;
    h[2] = (unsigned char)(len >> 8);
    KeAcquireSpinLock(&x->lock, &irql);
    while (x->used + 3 + len > RING_SIZE && x->info.queued)
        ring_drop_one(x);
    ring_put(x, h, 3);
    ring_put(x, pkt, len);
    x->info.queued++;
    if (type == W98BT_PKT_EVENT)
        x->info.rx_events++;
    else
        x->info.rx_acl++;
    KeReleaseSpinLock(&x->lock, irql);
    KeSetEvent(&x->rx, IO_NO_INCREMENT, FALSE);
}

/* ------------------------------------------------- continuous USB reads */

static NTSTATUS NTAPI read_done(PDEVICE_OBJECT unused, PIRP irp, PVOID ctx);
static VOID NTAPI read_retry(PVOID ctx);

static void reader_submit(struct reader *r)
{
    struct dev *x = r->x;
    PIO_STACK_LOCATION sp;
    CCHAR stack = x->lower->StackSize;

    IoInitializeIrp(r->irp, IoSizeOfIrp(stack), stack);
    UsbBuildInterruptOrBulkTransferRequest(r->urb, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER),
                                           r->pipe, r->buf, NULL, r->len,
                                           USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK, NULL);
    sp = IoGetNextIrpStackLocation(r->irp);
    sp->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    sp->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    sp->Parameters.Others.Argument1 = r->urb;
    IoSetCompletionRoutine(r->irp, read_done, r, TRUE, TRUE, TRUE);
    IoCallDriver(x->lower, r->irp);
}

/* reader finished for good (lock held) */
static void reader_idle(struct dev *x, struct reader *r)
{
    r->busy = 0;
    x->info.readers--;
    if (x->info.readers == 0)
        KeSetEvent(&x->idle, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS NTAPI read_done(PDEVICE_OBJECT unused, PIRP irp, PVOID ctx)
{
    struct reader *r = ctx;
    struct dev *x = r->x;
    NTSTATUS st = irp->IoStatus.Status;
    USBD_STATUS us = r->urb->UrbHeader.Status;
    KIRQL irql;
    int again = 0, retry = 0;

    if (NT_SUCCESS(st) && USBD_SUCCESS(us)) {
        r->errors = 0;
        bt_reasm_feed(&r->ra, r->buf, r->urb->UrbBulkOrInterruptTransfer.TransferBufferLength,
                      queue_packet, x);
    } else {
        bt_reasm_reset(&r->ra);
        if (st != STATUS_CANCELLED)
            note_usb_error(x, st, us);
    }
    KeAcquireSpinLock(&x->lock, &irql);
    x->info.bad_packets = x->evt.ra.bad + x->acl.ra.bad;
    if (x->stopping || st == STATUS_CANCELLED || st == STATUS_DEVICE_NOT_CONNECTED)
        reader_idle(x, r);
    else if (NT_SUCCESS(st) && USBD_SUCCESS(us))
        again = 1;
    else if (++r->errors <= MAX_ERRORS)
        retry = 1;                  /* stays busy until read_retry resubmits */
    else
        reader_idle(x, r);
    KeReleaseSpinLock(&x->lock, irql);

    if (again)
        reader_submit(r);
    else if (retry)
        ExQueueWorkItem(&r->work, DelayedWorkQueue);
    return STATUS_MORE_PROCESSING_REQUIRED;     /* the IRP is ours, reused */
}

/* PASSIVE_LEVEL: clear a halted pipe, wait a moment, read again */
static VOID NTAPI read_retry(PVOID ctx)
{
    struct reader *r = ctx;
    struct dev *x = r->x;
    URB u;
    KIRQL irql;
    int go;

    memset(&u, 0, sizeof(u));
    u.UrbPipeRequest.Hdr.Length = sizeof(struct _URB_PIPE_REQUEST);
    u.UrbPipeRequest.Hdr.Function = URB_FUNCTION_RESET_PIPE;
    u.UrbPipeRequest.PipeHandle = r->pipe;
    submit_urb(x, &u, CMD_TIMEOUT);
    sleep_ms(20 * r->errors);
    KeAcquireSpinLock(&x->lock, &irql);
    go = !x->stopping;
    if (!go)
        reader_idle(x, r);
    KeReleaseSpinLock(&x->lock, irql);
    if (go)
        reader_submit(r);
}

static NTSTATUS reader_init(struct dev *x, struct reader *r, USBD_PIPE_HANDLE pipe, ULONG len, unsigned char type)
{
    r->x = x;
    r->pipe = pipe;
    r->len = len;
    r->irp = IoAllocateIrp(x->lower->StackSize, FALSE);
    r->urb = alloc(sizeof(URB));
    r->buf = alloc(len);
    if (!r->irp || !r->urb || !r->buf)
        return STATUS_INSUFFICIENT_RESOURCES;
    bt_reasm_init(&r->ra, type);
    ExInitializeWorkItem(&r->work, read_retry, r);
    return STATUS_SUCCESS;
}

static void reader_free(struct reader *r)
{
    if (r->irp)
        IoFreeIrp(r->irp);
    if (r->urb)
        ExFreePool(r->urb);
    if (r->buf)
        ExFreePool(r->buf);
    r->irp = NULL;
    r->urb = NULL;
    r->buf = NULL;
}

static void readers_start(struct dev *x)
{
    KIRQL irql;
    struct reader *rs[2];
    int i;
    rs[0] = &x->evt;
    rs[1] = &x->acl;
    KeAcquireSpinLock(&x->lock, &irql);
    KeClearEvent(&x->idle);
    for (i = 0; i < 2; i++) {
        rs[i]->busy = 1;
        rs[i]->errors = 0;
        x->info.readers++;
    }
    KeReleaseSpinLock(&x->lock, irql);
    for (i = 0; i < 2; i++)
        reader_submit(rs[i]);
}

/* PASSIVE_LEVEL: stop both reads and wait until they are back */
static void readers_stop(struct dev *x)
{
    KIRQL irql;
    LARGE_INTEGER t;
    int i;

    KeAcquireSpinLock(&x->lock, &irql);
    x->stopping = 1;
    KeReleaseSpinLock(&x->lock, irql);
    if (x->pipe_evt || x->pipe_in) {
        USBD_PIPE_HANDLE pipes[2];
        pipes[0] = x->pipe_evt;
        pipes[1] = x->pipe_in;
        for (i = 0; i < 2; i++) {
            URB u;
            if (!pipes[i])
                continue;
            memset(&u, 0, sizeof(u));
            u.UrbPipeRequest.Hdr.Length = sizeof(struct _URB_PIPE_REQUEST);
            u.UrbPipeRequest.Hdr.Function = URB_FUNCTION_ABORT_PIPE;
            u.UrbPipeRequest.PipeHandle = pipes[i];
            submit_urb(x, &u, CMD_TIMEOUT);
        }
    }
    /* abort normally completes them at once; keep cancelling in case one
     * was between completion and resubmission */
    t.QuadPart = -10000LL * 200;
    for (i = 0; i < 50 && x->info.readers; i++) {
        if (x->evt.busy && x->evt.irp)
            IoCancelIrp(x->evt.irp);
        if (x->acl.busy && x->acl.irp)
            IoCancelIrp(x->acl.irp);
        KeWaitForSingleObject(&x->idle, Executive, KernelMode, FALSE, &t);
    }
}

/* ------------------------------------------------------ configuration */

/* transfers use pool memory, never the stack */
static NTSTATUS get_descriptor(struct dev *x, UCHAR type, void *buf, ULONG len, ULONG *got)
{
    URB u;
    unsigned char *tmp = alloc(len);
    NTSTATUS st;
    *got = 0;
    if (!tmp)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(&u, 0, sizeof(u));
    UsbBuildGetDescriptorRequest(&u, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST), type, 0, 0, tmp, NULL, len, NULL);
    st = submit_urb(x, &u, CMD_TIMEOUT);
    if (NT_SUCCESS(st) && !USBD_SUCCESS(u.UrbHeader.Status))
        st = STATUS_UNSUCCESSFUL;
    if (NT_SUCCESS(st)) {
        ULONG n = u.UrbControlDescriptorRequest.TransferBufferLength;
        *got = n < len ? n : len;
        memcpy(buf, tmp, *got);
    }
    ExFreePool(tmp);
    return st;
}

static NTSTATUS start_device(struct dev *x)
{
    USB_DEVICE_DESCRIPTOR dd;
    PUSB_CONFIGURATION_DESCRIPTOR cd = NULL;
    PUSBD_INTERFACE_LIST_ENTRY list = NULL;
    PURB urb = NULL;
    NTSTATUS st;
    ULONG got, total, i, n;
    unsigned char hdr[9];

#define FAIL(step, status) do { x->info.start_step = (step); st = (status); goto out; } while (0)

    x->info.start_step = 0;
    st = get_descriptor(x, USB_DEVICE_DESCRIPTOR_TYPE, &dd, sizeof(dd), &got);
    if (!NT_SUCCESS(st) || got < sizeof(dd))
        FAIL(1, NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st);
    x->info.vid = dd.idVendor;
    x->info.pid = dd.idProduct;
    x->info.rev = dd.bcdDevice;
    memcpy(x->desc, &dd, sizeof(dd));
    x->desc_len = sizeof(dd);

    st = get_descriptor(x, USB_CONFIGURATION_DESCRIPTOR_TYPE, hdr, sizeof(hdr), &got);
    if (!NT_SUCCESS(st) || got < sizeof(hdr))
        FAIL(2, NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st);
    total = hdr[2] | (hdr[3] << 8);
    if (total < sizeof(hdr) || total > 4096)
        FAIL(3, STATUS_UNSUCCESSFUL);
    cd = alloc(total);
    if (!cd)
        FAIL(4, STATUS_INSUFFICIENT_RESOURCES);
    st = get_descriptor(x, USB_CONFIGURATION_DESCRIPTOR_TYPE, cd, total, &got);
    if (!NT_SUCCESS(st) || got < total)
        FAIL(5, NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st);
    n = total < sizeof(x->desc) - 18 ? total : sizeof(x->desc) - 18;
    memcpy(x->desc + 18, cd, n);
    x->desc_len = 18 + n;

    /* every interface in its first alternate setting: the SCO interface's
     * setting 0 reserves no bandwidth */
    x->info.num_ifaces = cd->bNumInterfaces;
    list = alloc(sizeof(*list) * (cd->bNumInterfaces + 1));
    if (!list)
        FAIL(6, STATUS_INSUFFICIENT_RESOURCES);
    for (i = 0, n = 0; i < cd->bNumInterfaces; i++) {
        PUSB_INTERFACE_DESCRIPTOR id = USBD_ParseConfigurationDescriptorEx(cd, cd, (LONG)i, 0, -1, -1, -1);
        if (id)
            list[n++].InterfaceDescriptor = id;
    }
    if (n == 0)
        FAIL(7, STATUS_UNSUCCESSFUL);
    urb = USBD_CreateConfigurationRequestEx(cd, list);
    if (!urb)
        FAIL(8, STATUS_INSUFFICIENT_RESOURCES);
    st = submit_urb(x, urb, CMD_TIMEOUT);
    if (!NT_SUCCESS(st) || !USBD_SUCCESS(urb->UrbHeader.Status)) {
        note_usb_error(x, st, urb->UrbHeader.Status);
        FAIL(9, NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st);
    }
    x->cfg = urb->UrbSelectConfiguration.ConfigurationHandle;

    /* the HCI endpoints are on interface 0 */
    for (i = 0; i < n; i++) {
        PUSBD_INTERFACE_INFORMATION ii = list[i].Interface;
        ULONG p;
        if (!ii || ii->InterfaceNumber != 0)
            continue;
        for (p = 0; p < ii->NumberOfPipes; p++) {
            PUSBD_PIPE_INFORMATION pi = &ii->Pipes[p];
            int in = (pi->EndpointAddress & 0x80) != 0;
            if (pi->PipeType == UsbdPipeTypeInterrupt && in && !x->pipe_evt) {
                x->pipe_evt = pi->PipeHandle;
                x->info.ep_event = pi->EndpointAddress;
                x->info.mps_event = pi->MaximumPacketSize;
            } else if (pi->PipeType == UsbdPipeTypeBulk && in && !x->pipe_in) {
                x->pipe_in = pi->PipeHandle;
                x->info.ep_acl_in = pi->EndpointAddress;
                x->info.mps_acl_in = pi->MaximumPacketSize;
            } else if (pi->PipeType == UsbdPipeTypeBulk && !in && !x->pipe_out) {
                x->pipe_out = pi->PipeHandle;
                x->info.ep_acl_out = pi->EndpointAddress;
                x->info.mps_acl_out = pi->MaximumPacketSize;
            }
        }
    }
    if (!x->pipe_evt || !x->pipe_in || !x->pipe_out)
        FAIL(10, STATUS_UNSUCCESSFUL);

    if (!x->evt.irp) {
        st = reader_init(x, &x->evt, x->pipe_evt, READ_LEN_EVT, W98BT_PKT_EVENT);
        if (NT_SUCCESS(st))
            st = reader_init(x, &x->acl, x->pipe_in, READ_LEN_ACL, W98BT_PKT_ACL);
        if (!NT_SUCCESS(st))
            FAIL(11, st);
    } else {
        x->evt.pipe = x->pipe_evt;
        x->acl.pipe = x->pipe_in;
        bt_reasm_reset(&x->evt.ra);
        bt_reasm_reset(&x->acl.ra);
    }
    x->stopping = 0;
    readers_start(x);
    st = STATUS_SUCCESS;
out:
    x->info.start_status = (ULONG)st;
    x->state = NT_SUCCESS(st) ? W98BT_STATE_RUNNING : W98BT_STATE_FAILED;
    if (urb)
        ExFreePool(urb);
    if (list)
        ExFreePool(list);
    if (cd)
        ExFreePool(cd);
    return st;
#undef FAIL
}

static void stop_device(struct dev *x)
{
    if (x->state == W98BT_STATE_RUNNING)
        readers_stop(x);
    x->stopping = 1;
    x->state = W98BT_STATE_STOPPED;
    x->pipe_evt = x->pipe_in = x->pipe_out = NULL;
    KeSetEvent(&x->rx, IO_NO_INCREMENT, FALSE);         /* wake a waiting READ */
}

/* ------------------------------------------------ requests from programs */

static NTSTATUS send_packet(struct dev *x, const unsigned char *p, ULONG n, int acl)
{
    unsigned char *buf;
    NTSTATUS st;
    URB u;

    if (acl ? (n < 4 || n != 4u + (p[2] | (p[3] << 8))) : (n < 3 || n != 3u + p[2]))
        return STATUS_INVALID_PARAMETER;
    buf = alloc(n);
    if (!buf)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(buf, p, n);
    memset(&u, 0, sizeof(u));
    if (acl) {
        UsbBuildInterruptOrBulkTransferRequest(&u, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER),
                                               x->pipe_out, buf, NULL, n, USBD_TRANSFER_DIRECTION_OUT, NULL);
    } else {    /* Bluetooth spec: bmRequestType 0x20 (class, to device), bRequest 0 */
        UsbBuildVendorRequest(&u, URB_FUNCTION_CLASS_DEVICE, sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST),
                              USBD_TRANSFER_DIRECTION_OUT, 0, 0, 0, 0, buf, NULL, n, NULL);
    }
    st = submit_urb(x, &u, CMD_TIMEOUT);
    if (NT_SUCCESS(st) && !USBD_SUCCESS(u.UrbHeader.Status))
        st = STATUS_UNSUCCESSFUL;
    if (!NT_SUCCESS(st))
        note_usb_error(x, st, u.UrbHeader.Status);
    else if (acl)
        x->info.tx_acl++;
    else
        x->info.tx_cmds++;
    ExFreePool(buf);
    return st;
}

static NTSTATUS read_packet(struct dev *x, unsigned char *out, ULONG out_len, ULONG timeout_ms, ULONG *got)
{
    LARGE_INTEGER t;
    KIRQL irql;
    int tries;

    *got = 0;
    if (out_len < W98BT_MAX_PKT)
        return STATUS_BUFFER_TOO_SMALL;
    if (timeout_ms > 5000)
        timeout_ms = 5000;
    for (tries = 0; tries < 2; tries++) {
        KeAcquireSpinLock(&x->lock, &irql);
        if (x->info.queued) {
            unsigned char h[3];
            ULONG n;
            ring_get(x, h, 3);
            n = h[1] | (h[2] << 8);
            out[0] = h[0];
            ring_get(x, out + 1, n);
            x->info.queued--;
            *got = 1 + n;
        }
        KeReleaseSpinLock(&x->lock, irql);
        if (*got || tries || !timeout_ms || x->stopping)
            break;
        t.QuadPart = -10000LL * (LONGLONG)timeout_ms;
        KeWaitForSingleObject(&x->rx, Executive, KernelMode, FALSE, &t);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI dispatch_ioctl(PDEVICE_OBJECT d, PIRP irp)
{
    struct dev *x = d->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    unsigned char *buf = irp->AssociatedIrp.SystemBuffer;
    ULONG info = 0;
    NTSTATUS st = STATUS_SUCCESS;
    KIRQL irql;

    KeAcquireSpinLock(&x->lock, &irql);
    if (x->state == W98BT_STATE_STOPPED && x->stopping && code != IOCTL_W98BT_INFO) {
        KeReleaseSpinLock(&x->lock, irql);
        return complete(irp, STATUS_DEVICE_NOT_CONNECTED, 0);
    }
    if (x->active++ == 0)
        KeClearEvent(&x->calls_done);
    KeReleaseSpinLock(&x->lock, irql);

    switch (code) {
    case IOCTL_W98BT_INFO:
        if (out_len < sizeof(W98BT_INFO)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        x->info.version = W98BT_VERSION;
        x->info.state = (ULONG)x->state;
        memcpy(buf, &x->info, sizeof(W98BT_INFO));
        info = sizeof(W98BT_INFO);
        break;
    case IOCTL_W98BT_DESC:
        info = x->desc_len < out_len ? x->desc_len : out_len;
        memcpy(buf, x->desc, info);
        break;
    case IOCTL_W98BT_CMD:
    case IOCTL_W98BT_ACL:
        if (x->state != W98BT_STATE_RUNNING)
            st = STATUS_DEVICE_NOT_READY;
        else
            st = send_packet(x, buf, in_len, code == IOCTL_W98BT_ACL);
        break;
    case IOCTL_W98BT_READ: {
        ULONG timeout = 0;
        if (in_len >= 4)
            memcpy(&timeout, buf, 4);
        if (x->state != W98BT_STATE_RUNNING && x->info.queued == 0)
            st = STATUS_DEVICE_NOT_READY;
        else
            st = read_packet(x, buf, out_len, timeout, &info);
        break;
    }
    case IOCTL_W98BT_FLUSH:
        KeAcquireSpinLock(&x->lock, &irql);
        x->head = x->tail = x->used = 0;
        x->info.queued = 0;
        KeReleaseSpinLock(&x->lock, irql);
        break;
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
    }

    KeAcquireSpinLock(&x->lock, &irql);
    if (--x->active == 0)
        KeSetEvent(&x->calls_done, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&x->lock, irql);
    return complete(irp, st, NT_SUCCESS(st) ? info : 0);
}

static NTSTATUS NTAPI dispatch_open_close(PDEVICE_OBJECT d, PIRP irp)
{
    return complete(irp, STATUS_SUCCESS, 0);
}

/* ------------------------------------------------------------ PnP, power */

static NTSTATUS NTAPI signal_done(PDEVICE_OBJECT d, PIRP irp, PVOID ev)
{
    KeSetEvent((PKEVENT)ev, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* pass the IRP down, wait for the lower drivers, keep ownership */
static NTSTATUS forward_and_wait(struct dev *x, PIRP irp)
{
    KEVENT ev;
    NTSTATUS st;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(irp);
    IoSetCompletionRoutine(irp, signal_done, &ev, TRUE, TRUE, TRUE);
    st = IoCallDriver(x->lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static NTSTATUS pass_down(struct dev *x, PIRP irp)
{
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(x->lower, irp);
}

static void wait_for_calls(struct dev *x)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * 6000;                       /* a READ waits 5 s at most */
    KeSetEvent(&x->rx, IO_NO_INCREMENT, FALSE);
    if (x->active)
        KeWaitForSingleObject(&x->calls_done, Executive, KernelMode, FALSE, &t);
}

static NTSTATUS NTAPI dispatch_pnp(PDEVICE_OBJECT d, PIRP irp)
{
    struct dev *x = d->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = forward_and_wait(x, irp);
        if (NT_SUCCESS(st))
            st = start_device(x);
        return complete(irp, st, 0);

    case IRP_MN_STOP_DEVICE:
        stop_device(x);
        irp->IoStatus.Status = STATUS_SUCCESS;
        return pass_down(x, irp);

    case IRP_MN_SURPRISE_REMOVAL:
        stop_device(x);
        irp->IoStatus.Status = STATUS_SUCCESS;
        return pass_down(x, irp);

    case IRP_MN_REMOVE_DEVICE:
        stop_device(x);
        wait_for_calls(x);
        irp->IoStatus.Status = STATUS_SUCCESS;
        st = pass_down(x, irp);
        reader_free(&x->evt);
        reader_free(&x->acl);
        if (x->link)
            IoDeleteSymbolicLink(&link_name);
        IoDetachDevice(x->lower);
        IoDeleteDevice(d);
        return st;

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
        irp->IoStatus.Status = STATUS_SUCCESS;
        return pass_down(x, irp);

    default:
        return pass_down(x, irp);
    }
}

static NTSTATUS NTAPI dispatch_power(PDEVICE_OBJECT d, PIRP irp)
{
    struct dev *x = d->DeviceExtension;
    PoStartNextPowerIrp(irp);
    IoSkipCurrentIrpStackLocation(irp);
    return PoCallDriver(x->lower, irp);
}

static NTSTATUS NTAPI dispatch_other(PDEVICE_OBJECT d, PIRP irp)
{
    struct dev *x = d->DeviceExtension;
    return pass_down(x, irp);
}

static NTSTATUS NTAPI add_device(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo)
{
    PDEVICE_OBJECT d;
    struct dev *x;
    NTSTATUS st;

    st = IoCreateDevice(drv, sizeof(struct dev), &dev_name, FILE_DEVICE_UNKNOWN, 0, FALSE, &d);
    if (!NT_SUCCESS(st))        /* a second radio: no name, still drive it */
        st = IoCreateDevice(drv, sizeof(struct dev), NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &d);
    if (!NT_SUCCESS(st))
        return st;
    x = d->DeviceExtension;
    memset(x, 0, sizeof(*x));
    x->self = d;
    x->pdo = pdo;
    x->state = W98BT_STATE_ADDED;
    KeInitializeSpinLock(&x->lock);
    KeInitializeEvent(&x->idle, NotificationEvent, TRUE);
    KeInitializeEvent(&x->calls_done, NotificationEvent, TRUE);
    KeInitializeEvent(&x->rx, SynchronizationEvent, FALSE);
    x->lower = IoAttachDeviceToDeviceStack(d, pdo);
    if (!x->lower) {
        IoDeleteDevice(d);
        return STATUS_NO_SUCH_DEVICE;
    }
    x->link = NT_SUCCESS(IoCreateSymbolicLink(&link_name, &dev_name));
    d->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    d->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI unload(PDRIVER_OBJECT drv)
{
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    int i;
    RtlInitUnicodeString(&dev_name, L"\\Device\\W98BT0");
    RtlInitUnicodeString(&link_name, L"\\DosDevices\\W98BT");
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        drv->MajorFunction[i] = dispatch_other;
    drv->MajorFunction[IRP_MJ_CREATE] = dispatch_open_close;
    drv->MajorFunction[IRP_MJ_CLOSE] = dispatch_open_close;
    drv->MajorFunction[IRP_MJ_CLEANUP] = dispatch_open_close;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = dispatch_ioctl;
    drv->MajorFunction[IRP_MJ_PNP] = dispatch_pnp;
    drv->MajorFunction[IRP_MJ_POWER] = dispatch_power;
    drv->DriverExtension->AddDevice = add_device;
    drv->DriverUnload = unload;
    return STATUS_SUCCESS;
}
