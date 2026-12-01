/* eth.h - the wired port: cable in/out, its address; Wi-Fi off while plugged in */
#ifndef WT_ETH_H
#define WT_ETH_H

#include <windows.h>

enum {
    ETH_NONE,       /* no wired chip found (or the kernel helper is missing) */
    ETH_DOWN,       /* no cable */
    ETH_UP          /* cable connected */
};

typedef struct {
    int state;
    int speed;      /* Mbit/s, 0 unknown */
    int full;       /* full duplex */
    char ip[16];    /* "" while there is none (yet) */
} eth_status;

/* starts the watcher thread; it posts WM_WIFI_STATUS to notify on changes */
void eth_start(HWND notify);
void eth_get_status(eth_status *st);

#endif
