/* bt.h - the Bluetooth host above W98BT.SYS: everything between HCI packets
 * and mouse and keyboard input.
 *
 * It runs in user mode, in one thread, and has no OS calls in it. Three
 * things drive it: a packet arrived (bts_rx), time passed (bts_tick), the
 * user asked for something (bts_search, bts_add, ...). What it wants done
 * goes out through struct bt_ops: packets to send, lines for the log, input
 * for the system, devices to store. BtTray's engine.c supplies those on
 * Windows; the tests supply a simulated controller.
 *
 * The layers, bottom to top, one file each:
 *   host.c    HCI: bring-up, commands, links, ACL data, the device search
 *   pair.c    pairing and link keys
 *   l2cap.c   L2CAP signalling and channels
 *   sdp.c     SDP client: the HID record of a device being added
 *   hidp.c    HID over Bluetooth: control and interrupt channel
 *   input.c   reports to mouse movement and key presses
 *   mgr.c     the devices: adding, reconnecting, removing
 *
 * Nothing here allocates memory. The tables are small and fixed. */
#ifndef BT_H
#define BT_H
#include <stdarg.h>
#include "btdefs.h"
#include "hci.h"
#include "devlist.h"
#include "hidparse.h"
#include "keymap.h"

#define BT_MAX_DEV      4           /* paired devices */
#define BT_MAX_CONN     4           /* links at one time */
#define BT_MAX_CHAN     16          /* L2CAP channels at one time */
#define BT_L2CAP_MTU    672         /* largest L2CAP payload we take (the default MTU) */
#define BT_RX_MAX       (4 + BT_L2CAP_MTU)
#define BT_TX_MAX       128         /* largest L2CAP frame we send, with its header */
#define BT_TX_FRAMES    16          /* frames waiting for the controller */
#define BT_CMD_QUEUE    16          /* HCI commands waiting for the controller */
#define BT_SDP_MAX      2048        /* attribute bytes of one SDP answer */
#define BT_SVC_MAX      16          /* service classes kept of a device that is not a HID device */
#define BT_NAME_MAX     64

/* ------------------------------------------------------------- outside */

/* what the window shows as the radio's state */
enum {
    BS_STARTING,
    BS_NO_DRIVER,       /* \\.\W98BT cannot be opened, or the driver did not start */
    BS_NOT_ANSWERING,   /* driver fine, radio silent */
    BS_READY,
    BS_SEARCHING,       /* inquiry running */
    BS_NAMING,          /* asking found devices for their names */
    BS_ADDING           /* pairing with a device and setting it up */
};

/* bt_ops.notify: what changed */
#define BT_N_STATUS     0x01        /* state or status line */
#define BT_N_FOUND      0x02        /* the list of found devices */
#define BT_N_DEVICES    0x04        /* the paired devices or their states */
#define BT_N_PROMPT     0x08        /* a pairing question appeared or went away */
#define BT_N_ALERT      0x10        /* the status line says something the user must see */

/* a paired device as it is stored (the registry on Windows) */
#define BT_RF_SDP           0x01    /* the HID record was read */
#define BT_RF_BOOT          0x02    /* supports boot protocol */
#define BT_RF_RECONNECT     0x04    /* connects to us by itself (HIDReconnectInitiate) */
#define BT_RF_CONNECTABLE   0x08    /* can be connected to (HIDNormallyConnectable) */
#define BT_RF_VCABLE        0x10    /* virtual cable */
#define BT_RF_PNP           0x20    /* vendor, product and version are known */
#define BT_RF_OTHER         0x40    /* not a mouse or keyboard: paired, and nothing here can use it */
struct bt_record {
    u8 addr[6];
    char name[BT_NAME_MAX];
    u32 cod;
    u8 has_key;
    u8 key_type;
    u8 key[16];
    u8 flags;                       /* BT_RF_* */
    u16 vendor, product, version;
    u16 desc_len;
    u8 desc[HID_DESC_MAX];          /* the HID report descriptor */
};

struct bt_ops {
    void *ctx;
    /* an HCI command packet / an ACL packet for the controller; 0 = sent */
    int (*send_cmd)(void *ctx, const u8 *pkt, unsigned len);
    int (*send_acl)(void *ctx, const u8 *pkt, unsigned len);
    void (*log)(void *ctx, const char *line);
    void (*notify)(void *ctx, unsigned what);           /* BT_N_* */
    void (*store_save)(void *ctx, const struct bt_record *r);
    void (*store_delete)(void *ctx, const u8 addr[6]);
    /* input for the system: buttons are bit 0 left, 1 right, 2 middle, ... */
    void (*mouse)(void *ctx, int dx, int dy, int wheel, unsigned down, unsigned up);
    void (*key)(void *ctx, const struct bt_key *k, unsigned vk, int up);
    unsigned (*locks)(void *ctx);                       /* LOCK_* as the system has them */
};

/* a pairing question for the user */
enum {
    BT_PROMPT_NONE,
    BT_PROMPT_PIN,      /* type a PIN (answer with bts_pin) */
    BT_PROMPT_PASSKEY,  /* show `number`: the user types it on the device */
    BT_PROMPT_CONFIRM   /* show `number`: the same on the device? (bts_confirm) */
};
struct bt_prompt {
    int kind;
    u8 addr[6];
    char name[BT_NAME_MAX];
    int keyboard;       /* the device is a keyboard: the PIN is typed on it too */
    u32 number;         /* six digits */
};

/* ------------------------------------------------------------ inside */

/* a link (ACL connection) */
enum { CS_FREE, CS_PAGING, CS_ACCEPTING, CS_OPEN, CS_CLOSING };
struct bt_conn {
    u8 state;
    u8 addr[6];
    u16 handle;
    u8 incoming;
    u8 encrypted;
    u8 tx_pending;              /* ACL packets the controller has not reported done */
    u8 rx_drop;                 /* throwing away the rest of a frame */
    u16 rx_len;
    u32 deadline;               /* for the controller to finish connecting or disconnecting */
    u8 rx[BT_RX_MAX];           /* the L2CAP frame being put together */
};

/* an L2CAP channel */
enum { LC_FREE, LC_WAIT_CONNECT, LC_WAIT_SECURITY, LC_CONFIG, LC_OPEN, LC_WAIT_DISCONNECT };
struct bt_chan {
    u8 state;
    u8 conn;                    /* index of its link */
    u8 incoming;
    u8 ident;                   /* of our request that waits for an answer */
    u8 peer_ident;              /* of the connection request we have not answered */
    u8 cfg_out_done;            /* the peer accepted our configuration */
    u8 cfg_in_done;             /* we accepted the peer's */
    u8 cfg_tries;
    u16 psm;
    u16 lcid, rcid;
    u16 rmtu;                   /* largest payload the peer takes */
    u32 deadline;
};

#define PSM_SDP         0x0001
#define PSM_HID_CTRL    0x0011
#define PSM_HID_INTR    0x0013

/* answers of mgr_l2cap_incoming: the L2CAP connection response results */
#define L2CAP_ACCEPT        0
#define L2CAP_PENDING       1
#define L2CAP_REFUSE_PSM    2
#define L2CAP_REFUSE_SEC    3
#define L2CAP_REFUSE_RES    4

/* what SDP found */
struct bt_sdp_result {
    u8 have_hid;
    u8 flags;                   /* BT_RF_* */
    u16 vendor, product, version;
    char name[BT_NAME_MAX];
    u16 desc_len;
    u8 desc[HID_DESC_MAX];
    u8 nsvc;                    /* the service classes a device listed (a services question) */
    u16 svc[BT_SVC_MAX];
};

struct bt_sdp {
    u8 active;
    u8 chan;
    u8 query;                   /* 0 the HID record, 1 the Device ID record, 2 every service's class */
    u8 rounds;
    u8 cont_len;
    u8 cont[16];
    u16 tid;
    u16 len;
    u32 deadline;
    u8 buf[BT_SDP_MAX];
    struct bt_sdp_result res;
};

/* what a device last reported */
struct hid_state {
    u8 keys[32];                /* keyboard page: one bit per usage */
    u8 buttons;
    u16 consumer[4];            /* consumer page: the usages that are on */
    u16 pad_nav;                /* number pad keys that went down as arrows */
};

/* a paired device, or the one being added */
enum {
    DS_IDLE,            /* not connected */
    DS_PAGING,          /* we are connecting to it */
    DS_AUTH,            /* authenticating (pairing, when it is being added) */
    DS_ENCRYPT,
    DS_SDP,             /* reading its HID record */
    DS_CHANNELS,        /* the two HID channels are being opened */
    DS_SETUP,           /* waiting for the answer to SET_PROTOCOL */
    DS_CONNECTED,
    DS_CLOSING
};
#define BT_NO_CHAN 0xFF
#define BT_NO_CONN 0xFF
struct bt_dev {
    u8 used;
    u8 state;
    u8 conn;                    /* BT_NO_CONN when there is none */
    u8 adding;                  /* the user is adding it: pairing is allowed */
    u8 is_new;                  /* it was not paired before this attempt */
    u8 removing;
    u8 opener;                  /* we open the HID channels */
    u8 ctrl, intr;              /* channels, BT_NO_CHAN when there are none */
    u8 boot;                    /* it runs in boot protocol */
    u8 failed;                  /* this attempt has failed and the user was told */
    u8 auto_pin;                /* we answered the PIN request with 0000 ourselves */
    u8 by_user;                 /* the user asked for this connection */
    u8 remote_io, remote_auth;  /* from the IO Capability Response */
    u8 psrm;
    u16 clock;
    u32 deadline;
    struct bt_record rec;
    struct hid_desc hid;
    struct hid_state in;
};

/* the device search */
enum { SR_IDLE, SR_INQ_SENT, SR_INQ_RUNNING, SR_PAUSE, SR_NAME_SENT, SR_NAME_WAIT };
struct bt_search {
    u8 state;
    u8 cancel;
    int early;                  /* inquiries the radio ended before their time */
    unsigned early_status;
    int name_i;
    u32 t0;                     /* start of the search */
    u32 t1;                     /* start of the running inquiry */
    u32 asked;                  /* its length in ms */
    u32 until;                  /* end of a pause or of a wait */
    u32 shown;                  /* seconds left, as last shown */
};

struct bt_cmd {
    u16 op;
    u8 len;
    u8 tag;                     /* link it is for + 1, or 0 */
    u8 p[255];
};

struct bt_stack {
    struct bt_ops ops;
    u32 now;
    int debug;                  /* log every packet */

    /* what the window shows */
    int state;                  /* BS_* */
    char status[200];
    char local_addr[20];        /* "00:11:22:33:44:55", empty until the radio answered */
    char local_name[BT_NAME_MAX];
    int searches;               /* searches finished since start */
    struct bt_prompt prompt;
    struct devlist found;
    char result[200];           /* how adding a device ended, shown when the link is down */

    /* the controller */
    u8 dead;                    /* it stopped answering: the owner must start over */
    u8 up;                      /* bring-up step */
    u8 up_timeouts;             /* commands in a row that got no answer */
    u8 ssp;                     /* simple pairing is on */
    u8 inq_mode;
    u8 features[8];
    u16 acl_mtu;                /* largest ACL payload it takes */
    u16 acl_total, acl_free;    /* its ACL buffers, and how many are free */

    /* commands: one at a time */
    struct bt_cmd cq[BT_CMD_QUEUE];
    u8 cq_head, cq_count;
    u8 cmd_out;                 /* one was sent and has not been answered */
    u8 cmd_tag;
    u16 cmd_op;
    u32 cmd_deadline;

    struct bt_conn conn[BT_MAX_CONN];

    /* L2CAP frames waiting to go out */
    struct {
        u8 conn;
        u16 len, off;
        u8 d[BT_TX_MAX];
    } txq[BT_TX_FRAMES];
    u8 tx_head, tx_count;

    struct bt_chan chan[BT_MAX_CHAN];
    u8 l2_ident;

    struct bt_sdp sdp;
    struct bt_search sr;
    struct bt_dev dev[BT_MAX_DEV];
    u8 no_auto_pin[6];          /* the device that refused PIN 0000 */

    /* keyboard */
    unsigned locks;             /* LOCK_* as we believe them */
    unsigned locks_polled;      /* as the system last said */
    u32 locks_at;
    u32 repeat_delay, repeat_interval;  /* ms */
    const struct bt_key *rep_key;       /* the key that repeats while held */
    unsigned rep_vk;
    u8 rep_dev;
    u32 rep_usage;
    u32 rep_at;
};

/* ---------------------------------------------------- for the owner */

void bts_init(struct bt_stack *s, const struct bt_ops *ops, const char *local_name);
/* a stored device, before bts_start */
void bts_load(struct bt_stack *s, const struct bt_record *r);
void bts_start(struct bt_stack *s, u32 now);        /* resets the radio and brings it up */
/* one packet from the driver: type is W98BT_PKT_EVENT or W98BT_PKT_ACL */
void bts_rx(struct bt_stack *s, unsigned type, const u8 *pkt, unsigned len);
void bts_tick(struct bt_stack *s, u32 now);
/* at exit: closes the links. The owner keeps reading for a moment after it. */
void bts_shutdown(struct bt_stack *s);

void bts_search(struct bt_stack *s);
void bts_search_cancel(struct bt_stack *s);
/* pair with a found mouse or keyboard and set it up. 0 = started; the
 * result comes as a status line. */
int bts_add(struct bt_stack *s, const struct bt_found *f);
void bts_add_cancel(struct bt_stack *s);
void bts_pin(struct bt_stack *s, const char *pin);  /* 0 = the user gave up */
void bts_confirm(struct bt_stack *s, int yes);
int bts_connect(struct bt_stack *s, const u8 addr[6]);  /* a paired device that waits for us */
int bts_remove(struct bt_stack *s, const u8 addr[6]);

/* the state of a paired device, for a list column */
const char *bts_dev_state_text(const struct bt_dev *d);
/* 1 if the slot holds a paired device (not one that is still being added) */
int bts_dev_listed(const struct bt_dev *d);
int bts_connected_count(const struct bt_stack *s);

/* ------------------------------------------------- between the layers */

/* btfmt.c: a line for the log. %s %d %u %x (with 0 and a width), and
 * %a = address (const u8 *), %h = bytes in hex (const u8 *, unsigned). */
void bt_logf(struct bt_stack *s, const char *fmt, ...);
unsigned bt_vfmt(char *out, unsigned max, const char *fmt, va_list ap);
unsigned bt_fmt(char *out, unsigned max, const char *fmt, ...);
void bt_set_status(struct bt_stack *s, int state, const char *fmt, ...);        /* logged */
void bt_set_status_quiet(struct bt_stack *s, int state, const char *fmt, ...);  /* not logged */
void bt_notify(struct bt_stack *s, unsigned what);
/* deadlines: a time in ms, 0 when none is set */
u32 bt_after(const struct bt_stack *s, u32 ms);
int bt_due(const struct bt_stack *s, u32 deadline);     /* set and passed */

/* host.c */
void host_cmd(struct bt_stack *s, unsigned op, const void *params, unsigned n, unsigned tag);
int host_connect(struct bt_stack *s, const u8 addr[6], unsigned psrm, unsigned clock);
void host_disconnect(struct bt_stack *s, unsigned ci, unsigned reason);
void host_auth(struct bt_stack *s, unsigned ci);
void host_encrypt(struct bt_stack *s, unsigned ci);
int host_conn_by_addr(struct bt_stack *s, const u8 addr[6]);
/* queue an L2CAP frame (with its header) for a link. 0 = queued. */
int host_send(struct bt_stack *s, unsigned ci, const u8 *frame, unsigned len);
void host_scan_enable(struct bt_stack *s);
void search_event(struct bt_stack *s, const u8 *ev, unsigned len);
void search_cmd_status(struct bt_stack *s, unsigned op, unsigned status);
void search_tick(struct bt_stack *s);
void search_stop(struct bt_stack *s);

/* pair.c */
int pair_event(struct bt_stack *s, const u8 *ev, unsigned len);     /* 1 = it was ours */
void pair_prompt_clear(struct bt_stack *s, const u8 addr[6]);

/* l2cap.c */
int l2cap_connect(struct bt_stack *s, unsigned ci, unsigned psm);   /* channel, or -1 */
/* a channel of this link for this PSM, open or on its way; -1 if none */
int l2cap_find(struct bt_stack *s, unsigned ci, unsigned psm);
void l2cap_disconnect(struct bt_stack *s, unsigned ch);
int l2cap_send(struct bt_stack *s, unsigned ch, const u8 *data, unsigned len);
void l2cap_rx(struct bt_stack *s, unsigned ci, const u8 *frame, unsigned len);
void l2cap_conn_closed(struct bt_stack *s, unsigned ci);
void l2cap_security(struct bt_stack *s, unsigned ci, int ok);   /* answers held requests */
void l2cap_tick(struct bt_stack *s);

/* sdp.c */
void sdp_start(struct bt_stack *s, unsigned ch);
/* the other question: which services does the device have at all? (svc, nsvc) */
void sdp_start_services(struct bt_stack *s, unsigned ch);
/* "Audio Sink" for 110Bh; 0 for a class without a name here */
const char *sdp_service_name(unsigned uuid);
void sdp_rx(struct bt_stack *s, unsigned ch, const u8 *data, unsigned len);
void sdp_tick(struct bt_stack *s);
void sdp_abort(struct bt_stack *s);

/* hidp.c */
void hidp_rx(struct bt_stack *s, struct bt_dev *d, unsigned psm, const u8 *data, unsigned len);
void hidp_set_protocol(struct bt_stack *s, struct bt_dev *d, int report);
void hidp_send_output(struct bt_stack *s, struct bt_dev *d, const u8 *rep, unsigned len);
void hidp_unplug(struct bt_stack *s, struct bt_dev *d);

/* input.c */
void input_init(struct bt_stack *s);
void input_report(struct bt_stack *s, struct bt_dev *d, const u8 *rep, unsigned len);
void input_release(struct bt_stack *s, struct bt_dev *d);   /* everything it holds down */
void input_leds(struct bt_stack *s, struct bt_dev *d);      /* send it the lock state */
void input_tick(struct bt_stack *s);

/* mgr.c: called from below */
struct bt_dev *mgr_find(struct bt_stack *s, const u8 addr[6]);
struct bt_dev *mgr_by_conn(struct bt_stack *s, unsigned ci);
int mgr_conn_request(struct bt_stack *s, const u8 addr[6]);     /* 1 = accept */
void mgr_conn_up(struct bt_stack *s, unsigned ci);
void mgr_conn_failed(struct bt_stack *s, unsigned ci, unsigned status);
void mgr_conn_down(struct bt_stack *s, unsigned ci, unsigned reason);
void mgr_auth_done(struct bt_stack *s, unsigned ci, unsigned status);
void mgr_enc_done(struct bt_stack *s, unsigned ci, unsigned status, int on);
void mgr_key(struct bt_stack *s, const u8 addr[6], const u8 key[16], unsigned type);
int mgr_l2cap_incoming(struct bt_stack *s, unsigned ci, unsigned psm);
void mgr_l2cap_open(struct bt_stack *s, unsigned ch);
/* a channel is gone that mgr.c did not close itself; ch is free already */
void mgr_l2cap_closed(struct bt_stack *s, unsigned ci, unsigned psm, unsigned ch);
void mgr_l2cap_data(struct bt_stack *s, unsigned ch, const u8 *data, unsigned len);
void mgr_sdp_done(struct bt_stack *s, int ok);
void mgr_hid_handshake(struct bt_stack *s, struct bt_dev *d, unsigned result);
void mgr_hid_unplugged(struct bt_stack *s, struct bt_dev *d);
void mgr_fail(struct bt_stack *s, struct bt_dev *d, const char *why);
void mgr_tick(struct bt_stack *s);
void mgr_ready(struct bt_stack *s);

#endif
