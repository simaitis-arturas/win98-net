/* engine.h - BtTray's radio thread: owns W98BT.SYS and runs the Bluetooth
 * stack (bt.h) on it. The window only reads snapshots and sends requests. */
#ifndef ENGINE_H
#define ENGINE_H
#include <windows.h>
#include "bt.h"

#define WM_BT_STATUS    (WM_APP + 30)   /* state or message changed */
#define WM_BT_DEVICES   (WM_APP + 31)   /* the list of found devices changed */
#define WM_BT_PAIRED    (WM_APP + 32)   /* the paired devices or their states changed */
#define WM_BT_PROMPT    (WM_APP + 33)   /* a pairing question appeared or went away */
#define WM_BT_ALERT     (WM_APP + 34)   /* the message is one the user must see */

typedef struct {
    int state;              /* BS_* (bt.h) */
    char msg[200];
    char local_addr[20];    /* "00:11:22:33:44:55", empty until the radio answered */
    char local_name[64];
    int searches;           /* searches finished since start */
    int connected;          /* devices in use */
} bt_status;

typedef struct {
    unsigned char addr[6];
    char name[BT_NAME_MAX];
    unsigned long cod;
    const char *state;      /* "Connected", "Not connected", ... */
    int idle;               /* paired and not connected: Connect makes sense */
} bt_paired;

void bte_start(HWND notify);
void bte_stop(void);                /* at exit: waits for the thread (a few seconds at most) */
void bte_get_status(bt_status *st);
int bte_get_devices(struct bt_found *out, int max);
int bte_get_paired(bt_paired *out, int max);
void bte_get_prompt(struct bt_prompt *p);

/* requests: the thread carries them out within a few milliseconds */
void bte_search(void);              /* start a search (ignored while one runs) */
void bte_cancel(void);              /* stop the running search */
void bte_add(const struct bt_found *f);
void bte_add_cancel(void);
void bte_pin(const char *pin);      /* 0 = the user gave up */
void bte_confirm(int yes);
void bte_connect(const unsigned char addr[6]);
void bte_remove(const unsigned char addr[6]);

#endif
