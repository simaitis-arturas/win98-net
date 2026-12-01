/* w98bt_api.h - interface between W98BT.SYS (USB Bluetooth HCI transport for
 * Windows 98) and the programs that use it (BTTEST.EXE, BtTray).
 *
 * The driver is a dumb pipe: programs send HCI command and ACL packets and
 * read back HCI event and ACL packets. Everything Bluetooth (HCI, L2CAP, HID,
 * pairing) lives in user mode.
 *
 * Open with CreateFile(W98BT_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, 0,
 * OPEN_EXISTING, 0, 0) and talk with DeviceIoControl. */
#ifndef W98BT_API_H
#define W98BT_API_H

#define W98BT_DEVICE "\\\\.\\W98BT"
#define W98BT_VERSION 1

/* CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900 + n, METHOD_BUFFERED, FILE_ANY_ACCESS) */
#define W98BT_CTL(n) ((0x22u << 16) | ((0x900u + (n)) << 2))

/* out: W98BT_INFO */
#define IOCTL_W98BT_INFO   W98BT_CTL(0)
/* in: HCI command packet: opcode (LE16), parameter length, parameters */
#define IOCTL_W98BT_CMD    W98BT_CTL(1)
/* in: HCI ACL packet: handle+flags (LE16), data length (LE16), data */
#define IOCTL_W98BT_ACL    W98BT_CTL(2)
/* in: DWORD timeout in ms (max 5000). out: one packet, first byte is its
 * type (W98BT_PKT_EVENT or W98BT_PKT_ACL), then the HCI packet itself.
 * Returns 0 bytes when nothing arrived before the timeout. Out buffer must
 * hold W98BT_MAX_PKT bytes. */
#define IOCTL_W98BT_READ   W98BT_CTL(3)
/* drop everything queued for reading */
#define IOCTL_W98BT_FLUSH  W98BT_CTL(4)
/* out: device descriptor (18 bytes) followed by the configuration descriptor */
#define IOCTL_W98BT_DESC   W98BT_CTL(5)

#define W98BT_PKT_ACL   0x02    /* same numbers as the H4 UART packet types */
#define W98BT_PKT_EVENT 0x04
#define W98BT_MAX_PKT   (1 + 4 + 1100)

enum {
    W98BT_STATE_ADDED,          /* driver loaded, device not started */
    W98BT_STATE_RUNNING,        /* configured, reading events and ACL */
    W98BT_STATE_FAILED,         /* start failed: see start_status */
    W98BT_STATE_STOPPED,        /* stopped or being removed */
};

typedef struct {
    unsigned long version;          /* W98BT_VERSION */
    unsigned long state;            /* W98BT_STATE_* */
    unsigned short vid, pid, rev;
    unsigned char ep_event, ep_acl_in, ep_acl_out, num_ifaces;
    unsigned short mps_event, mps_acl_in, mps_acl_out;
    unsigned long start_status;     /* NTSTATUS of the last start */
    unsigned long start_step;       /* where start stopped (0 = ok) */
    unsigned long rx_events, rx_acl, tx_cmds, tx_acl;
    unsigned long dropped;          /* packets lost because nobody read them */
    unsigned long bad_packets;      /* reassembly errors */
    unsigned long usb_errors;       /* failed USB transfers */
    unsigned long last_usb_status;  /* USBD status of the last failed transfer */
    unsigned long last_nt_status;   /* NTSTATUS of the last failed transfer */
    unsigned long readers;          /* USB reads currently outstanding */
    unsigned long queued;           /* packets waiting to be read */
} W98BT_INFO;

#endif
