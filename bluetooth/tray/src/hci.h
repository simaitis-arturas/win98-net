/* hci.h - building HCI commands and reading HCI events (Bluetooth core spec,
 * volume 2 part E). Plain C, no OS calls: shared by BTTEST/BtTray and the
 * host tests. */
#ifndef HCI_H
#define HCI_H

#define HCI_OP(ogf, ocf)            ((unsigned short)(((ogf) << 10) | (ocf)))
/* link control */
#define HCI_INQUIRY                 HCI_OP(0x01, 0x0001)
#define HCI_INQUIRY_CANCEL          HCI_OP(0x01, 0x0002)
#define HCI_CREATE_CONNECTION       HCI_OP(0x01, 0x0005)
#define HCI_DISCONNECT              HCI_OP(0x01, 0x0006)
#define HCI_ACCEPT_CONN_REQUEST     HCI_OP(0x01, 0x0009)
#define HCI_REJECT_CONN_REQUEST     HCI_OP(0x01, 0x000A)
#define HCI_LINK_KEY_REPLY          HCI_OP(0x01, 0x000B)
#define HCI_LINK_KEY_NEG_REPLY      HCI_OP(0x01, 0x000C)
#define HCI_PIN_CODE_REPLY          HCI_OP(0x01, 0x000D)
#define HCI_PIN_CODE_NEG_REPLY      HCI_OP(0x01, 0x000E)
#define HCI_AUTH_REQUESTED          HCI_OP(0x01, 0x0011)
#define HCI_SET_CONN_ENCRYPTION     HCI_OP(0x01, 0x0013)
#define HCI_REMOTE_NAME_REQUEST     HCI_OP(0x01, 0x0019)
#define HCI_IO_CAPABILITY_REPLY     HCI_OP(0x01, 0x002B)
#define HCI_USER_CONFIRM_REPLY      HCI_OP(0x01, 0x002C)
#define HCI_USER_CONFIRM_NEG_REPLY  HCI_OP(0x01, 0x002D)
#define HCI_USER_PASSKEY_NEG_REPLY  HCI_OP(0x01, 0x002F)
#define HCI_REMOTE_OOB_NEG_REPLY    HCI_OP(0x01, 0x0033)
#define HCI_IO_CAPABILITY_NEG_REPLY HCI_OP(0x01, 0x0034)
/* link policy */
#define HCI_WRITE_DEFAULT_LINK_POLICY HCI_OP(0x02, 0x000F)
/* controller and baseband */
#define HCI_SET_EVENT_MASK          HCI_OP(0x03, 0x0001)
#define HCI_RESET                   HCI_OP(0x03, 0x0003)
#define HCI_WRITE_LOCAL_NAME        HCI_OP(0x03, 0x0013)
#define HCI_READ_LOCAL_NAME         HCI_OP(0x03, 0x0014)
#define HCI_WRITE_SCAN_ENABLE       HCI_OP(0x03, 0x001A)
#define HCI_WRITE_CLASS_OF_DEVICE   HCI_OP(0x03, 0x0024)
#define HCI_WRITE_INQUIRY_MODE      HCI_OP(0x03, 0x0045)
#define HCI_WRITE_SIMPLE_PAIRING    HCI_OP(0x03, 0x0056)
/* information */
#define HCI_READ_LOCAL_VERSION      HCI_OP(0x04, 0x0001)
#define HCI_READ_LOCAL_FEATURES     HCI_OP(0x04, 0x0003)
#define HCI_READ_BUFFER_SIZE        HCI_OP(0x04, 0x0005)
#define HCI_READ_BD_ADDR            HCI_OP(0x04, 0x0009)

#define HCI_EV_INQUIRY_COMPLETE     0x01
#define HCI_EV_INQUIRY_RESULT       0x02
#define HCI_EV_CONN_COMPLETE        0x03
#define HCI_EV_CONN_REQUEST         0x04
#define HCI_EV_DISCONN_COMPLETE     0x05
#define HCI_EV_AUTH_COMPLETE        0x06
#define HCI_EV_REMOTE_NAME          0x07
#define HCI_EV_ENCRYPTION_CHANGE    0x08
#define HCI_EV_CMD_COMPLETE         0x0E
#define HCI_EV_CMD_STATUS           0x0F
#define HCI_EV_HW_ERROR             0x10
#define HCI_EV_ROLE_CHANGE          0x12
#define HCI_EV_NUM_COMPLETED        0x13
#define HCI_EV_MODE_CHANGE          0x14
#define HCI_EV_PIN_CODE_REQUEST     0x16
#define HCI_EV_LINK_KEY_REQUEST     0x17
#define HCI_EV_LINK_KEY_NOTIFY      0x18
#define HCI_EV_INQUIRY_RESULT_RSSI  0x22
#define HCI_EV_EXT_INQUIRY_RESULT   0x2F
#define HCI_EV_IO_CAP_REQUEST       0x31
#define HCI_EV_IO_CAP_RESPONSE      0x32
#define HCI_EV_USER_CONFIRM_REQUEST 0x33
#define HCI_EV_USER_PASSKEY_REQUEST 0x34
#define HCI_EV_REMOTE_OOB_REQUEST   0x35
#define HCI_EV_SIMPLE_PAIRING_DONE  0x36
#define HCI_EV_PASSKEY_NOTIFY       0x3B
#define HCI_EV_KEYPRESS_NOTIFY      0x3C

/* a device found by an inquiry */
struct bt_found {
    unsigned char addr[6];          /* as on the air: least significant byte first */
    unsigned char psrm;             /* page scan repetition mode */
    unsigned long cod;              /* class of device */
    unsigned short clock;           /* clock offset */
    int has_rssi;
    int rssi;                       /* dBm */
    char name[249];                 /* from the extended inquiry response or a name request */
};

/* HCI command packet: opcode, parameter length, parameters. Returns its length. */
unsigned hci_build_cmd(unsigned char *out, unsigned short op, const void *params, unsigned n);

/* Command Complete / Command Status for a given command: returns 1 and fills
 * status (and the return parameters after the status byte), 0 if the event
 * is something else */
int hci_cmd_result(const unsigned char *ev, unsigned len, unsigned short op,
                   unsigned *status, const unsigned char **ret, unsigned *ret_len);

/* inquiry result events (0x02, 0x22, 0x2F): up to max devices into out[] */
int hci_parse_inquiry(const unsigned char *ev, unsigned len, struct bt_found *out, int max);

/* "00:11:22:33:44:55" (most significant byte first, as people write it) */
void hci_addr_text(const unsigned char addr[6], char *out);
/* "Peripheral: mouse", "Phone: smartphone", ... */
void hci_cod_text(unsigned long cod, char *out);
/* 1 if the class of device says mouse / pointing device */
int hci_cod_is_pointer(unsigned long cod);
/* 1 if the class of device says keyboard (a keyboard with a pointer is both) */
int hci_cod_is_keyboard(unsigned long cod);
const char *hci_version_text(unsigned v);
const char *hci_manufacturer(unsigned id);
const char *hci_status_text(unsigned st);
/* names for the log: "Create Connection", "Link Key Request"; "?" when unknown */
const char *hci_cmd_name(unsigned short op);
const char *hci_event_name(unsigned code);

#endif
