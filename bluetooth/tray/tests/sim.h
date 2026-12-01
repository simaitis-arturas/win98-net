/* sim.h - a simulated Bluetooth controller with simulated devices behind it,
 * for the host tests of the stack (../src/bt.h).
 *
 * The controller speaks HCI at the packet level: it takes command and ACL
 * packets and gives events and ACL packets, with command and ACL flow
 * control and with L2CAP frames cut to a small ACL size in both directions.
 * It checks what the host sends (lengths, one command at a time, no more
 * ACL packets than it has buffers) and counts every violation in `errors`.
 *
 * The devices are a mouse and a keyboard seen from the air: they are paged
 * and page, pair (legacy PIN, or simple pairing as Just Works, Passkey
 * Entry or Numeric Comparison), and speak L2CAP, SDP and HID from the
 * device side. What the radio does between two controllers (LMP) is not
 * simulated; its results are. */
#ifndef SIM_H
#define SIM_H
#include "bt.h"

#define SIM_MAX_DEV     6
#define SIM_MAX_CHAN    4

enum { SIM_MOUSE, SIM_KEYBOARD, SIM_OTHER };     /* SIM_OTHER: headphones; no HID, audio services */

/* places where a device can be told to vanish (vanish_at) */
enum {
    ST_NONE, ST_AUTH, ST_PAIR, ST_ENCRYPT, ST_SDP_CONNECT, ST_SDP_QUERY, ST_SDP_MORE,
    ST_HID_CTRL, ST_HID_CONFIG, ST_HID_INTR, ST_SET_PROTOCOL, ST_COUNT
};

struct sim_chan {
    int used, open, ours;           /* ours: the device asked for it */
    unsigned psm, lcid, rcid;
    int cfg_in, cfg_out;
};

struct sim_dev {
    /* what it is */
    int kind;
    u8 addr[6];
    u32 cod;
    const char *name;
    int eir_name;                   /* its name is in the inquiry result */
    const u8 *desc;                 /* HID report descriptor in its SDP record */
    unsigned desc_len;
    u16 vendor, product;

    /* how it behaves */
    int ssp;                        /* knows simple pairing */
    int io_cap, auth_req;           /* 1 DisplayYesNo, 2 KeyboardOnly, 3 NoInputNoOutput */
    const char *pin;                /* legacy PIN */
    int pairable;                   /* in pairing mode */
    int in_range;                   /* answers pages and inquiries */
    int no_encryption;
    int has_boot;                   /* supports boot protocol */
    int no_sdp;                     /* refuses the SDP channel */
    int no_hid_record;
    int no_pnp;
    int sdp_chunk;                  /* attribute bytes per SDP answer */
    int self_secure;                /* authenticates and encrypts by itself when it connects */
    int lazy;                       /* connects the link and waits for the host to open channels */
    int passkey_mode;               /* 0 types the passkey right, 1 wrong, 2 not at all */
    int refuse_confirm;
    int conn_pending;               /* answers "pending" before it accepts a channel */
    int cfg_refuse_first;           /* refuses the host's first configuration */
    int vanish_at;                  /* ST_* */
    int vanish_mute;                /* 1: goes silent with the link up; 0: the link drops */

    /* state */
    int connected, encrypted, authenticated, mute;
    unsigned handle;
    int has_key;
    u8 key[16];
    int auth_by_host, auth_by_dev, pair_stage;
    u32 passkey;
    unsigned host_io, host_auth;
    struct sim_chan ch[SIM_MAX_CHAN];
    unsigned ident;
    int boot;                       /* in boot protocol */
    int out_pending;                /* host ACL packets not yet reported complete */
    unsigned rx_len;
    u8 rx[1200];

    /* what it saw */
    int leds, led_reports;
    int unplugged;
    int sdp_requests;
    int refused;                    /* a channel request of its own was refused: the result */
    int connect_refused;            /* its page was refused, or the host was not listening */
    int links;                      /* times a link came up */
    unsigned seen;                  /* bit per signalling code received */
    unsigned last_sig_len;
    u8 last_sig[64];
    unsigned last_ctrl_len;
    u8 last_ctrl[16];
    unsigned mtu_seen;              /* MTU the host asked for in its configuration */
};

struct sim_ev {
    u32 at, seq;
    int kind;                       /* 0 packet for the host, 1 something a device does */
    int tag;
    int type, dev, action, arg;
    unsigned len;
    u8 d[320];
};

struct sim {
    struct bt_stack *stack;
    u32 now, seq;

    /* the controller as configured by the test */
    int no_ssp;
    int dead;                       /* answers nothing */
    int refuse_event_mask;
    unsigned host_mtu, host_pkts;   /* what Read Buffer Size reports */
    unsigned air_mtu;               /* ACL size of packets to the host */
    int inquiry_early;              /* this many inquiries end after 300 ms */
    int inquiry_never_ends;

    /* as configured by the host */
    unsigned scan_enable, ssp_mode, inq_mode, policy;
    u8 event_mask[8], cod[3];
    char name[249];
    int inquiring;

    /* what the host did */
    int errors;
    char error[200];
    int cmd_outstanding;
    int ncmds;
    u16 cmds[4096];                 /* opcodes, in order */
    int acl_out;                    /* ACL packets held */
    int acl_max;                    /* most held at once */
    int acl_fragments;              /* continuation packets from the host */
    int rejected;                   /* connection requests the host rejected */
    unsigned accept_role;

    unsigned next_handle;
    int ndev;
    struct sim_dev dev[SIM_MAX_DEV];
    int nev;
    struct sim_ev ev[512];
    u32 rng;
};

extern const u8 sim_mouse_desc[], sim_kbd_desc[];
extern const unsigned sim_mouse_desc_len, sim_kbd_desc_len;

void sim_init(struct sim *m, struct bt_stack *stack);
struct sim_dev *sim_add_mouse(struct sim *m, unsigned n);       /* Just Works */
struct sim_dev *sim_add_keyboard(struct sim *m, unsigned n);    /* Passkey Entry */
struct sim_dev *sim_add_headphones(struct sim *m, unsigned n);  /* Just Works; audio services, no HID */
/* the controller was reset or lost power: no links, nothing configured */
void sim_power_cycle(struct sim *m);

/* from the host */
int sim_host_cmd(struct sim *m, const u8 *pkt, unsigned len);
int sim_host_acl(struct sim *m, const u8 *pkt, unsigned len);
/* delivers what is due at `now` to the host and lets the devices act */
void sim_step(struct sim *m, u32 now);

/* things a device does */
void sim_dev_connect(struct sim *m, struct sim_dev *d);     /* pages the host, opens its channels */
void sim_dev_sleep(struct sim *m, struct sim_dev *d);       /* closes its channels and the link */
void sim_dev_drop(struct sim *m, struct sim_dev *d, unsigned reason);   /* the link is gone */
void sim_dev_vanish(struct sim *m, struct sim_dev *d);      /* out of range: the link times out */
void sim_dev_factory_reset(struct sim_dev *d);              /* forgets the host, pairing mode */
void sim_dev_input(struct sim *m, struct sim_dev *d, const u8 *rep, unsigned n);    /* a report, without A1 */
void sim_dev_unplug(struct sim *m, struct sim_dev *d);      /* virtual cable unplug */
int sim_dev_open(const struct sim_dev *d, unsigned psm);    /* 1 if it has that channel open */
/* raw bytes towards the host, for the tests with broken input */
void sim_raw_l2cap(struct sim *m, struct sim_dev *d, unsigned cid, const u8 *data, unsigned n);
void sim_raw_acl(struct sim *m, const u8 *pkt, unsigned n);
void sim_raw_event(struct sim *m, const u8 *ev, unsigned n);
void sim_signal(struct sim *m, struct sim_dev *d, unsigned code, unsigned ident, const u8 *data, unsigned n);

#endif
