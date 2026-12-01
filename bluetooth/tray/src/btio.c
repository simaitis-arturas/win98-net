/* btio.c - talking to W98BT.SYS through \\.\W98BT */
#include <windows.h>
#include "btio.h"
#include "hci.h"

static HANDLE dev = INVALID_HANDLE_VALUE;

int bt_open(void)
{
    dev = CreateFileA(W98BT_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
    return dev == INVALID_HANDLE_VALUE ? (int)GetLastError() : 0;
}

void bt_close(void)
{
    if (dev != INVALID_HANDLE_VALUE)
        CloseHandle(dev);
    dev = INVALID_HANDLE_VALUE;
}

static int ioctl(DWORD code, const void *in, DWORD in_len, void *out, DWORD out_len, DWORD *got)
{
    DWORD n = 0;
    if (!DeviceIoControl(dev, code, (void *)in, in_len, out, out_len, &n, 0))
        return (int)GetLastError() ? (int)GetLastError() : -1;
    if (got)
        *got = n;
    return 0;
}

int bt_info(W98BT_INFO *info)
{
    DWORD n;
    if (ioctl(IOCTL_W98BT_INFO, 0, 0, info, sizeof(*info), &n) != 0 || n != sizeof(*info))
        return -1;
    return 0;
}

int bt_desc(unsigned char *buf, unsigned len, unsigned *got)
{
    DWORD n = 0;
    int r = ioctl(IOCTL_W98BT_DESC, 0, 0, buf, len, &n);
    *got = n;
    return r;
}

int bt_flush(void)
{
    return ioctl(IOCTL_W98BT_FLUSH, 0, 0, 0, 0, 0);
}

int bt_cmd(unsigned short op, const void *params, unsigned n)
{
    unsigned char pkt[3 + 255];
    unsigned len = hci_build_cmd(pkt, op, params, n);
    return ioctl(IOCTL_W98BT_CMD, pkt, len, 0, 0, 0);
}

int bt_send(int acl, const void *pkt, unsigned len)
{
    return ioctl(acl ? IOCTL_W98BT_ACL : IOCTL_W98BT_CMD, pkt, len, 0, 0, 0);
}

int bt_read(unsigned char *buf, unsigned timeout_ms)
{
    DWORD n = 0, t = timeout_ms;
    if (ioctl(IOCTL_W98BT_READ, &t, sizeof(t), buf, W98BT_MAX_PKT, &n) != 0)
        return -1;
    return (int)n;
}
