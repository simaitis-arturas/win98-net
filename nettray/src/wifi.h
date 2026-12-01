/* wifi.h - background Wi-Fi manager (scan / connect / WPA2 / reconnect) */
#ifndef WT_WIFI_H
#define WT_WIFI_H

#include <windows.h>

#define WM_WIFI_STATUS  (WM_APP + 1)   /* status changed */
#define WM_WIFI_SCAN    (WM_APP + 2)   /* scan list updated */

enum { SEC_OPEN, SEC_WEP, SEC_WPA2, SEC_WPA2_ENT, SEC_WPA1 };

enum {
    WS_STARTING,
    WS_NO_HELPER,      /* W98WIFI.VXD could not be loaded */
    WS_NO_ADAPTER,      /* no wireless adapter found */
    WS_IDLE,            /* not connected */
    WS_SCANNING,
    WS_CONNECTING,
    WS_CONNECTED,
    WS_FAILED
};

#define MAX_NETS 48

typedef struct {
    char ssid[33];
    unsigned char bssid[6];
    int rssi;               /* dBm */
    int channel;
    int sec;
    unsigned char group_cipher[4];  /* from the AP's RSN IE */
    int saved;              /* a profile exists */
} wifi_net;

typedef struct {
    int state;
    char ssid[33];
    int rssi;
    char ip[16];
    char msg[160];
} wifi_status;

void wifi_start(HWND notify);
extern int wifi_no_autoconnect;   /* set by the /noauto switch */
void wifi_scan(void);            /* skipped while connected if the list is recent */
void wifi_scan_now(void);        /* always scans (Refresh button) */
extern int wifi_debug;
/* secret: WPA2 passphrase / WEP key, or NULL to use the saved profile */
void wifi_connect(const char *ssid, int sec, const char *secret, int remember);
void wifi_disconnect(void);
int wifi_get_networks(wifi_net *out, int max);
void wifi_get_status(wifi_status *st);
int wifi_has_profile(const char *ssid);
void wifi_forget(const char *ssid);

/* adapter choice (Class\Net key, "" = automatic), stored in the registry;
 * takes effect when NetTray starts */
void wifi_get_chosen_adapter(char *key, int len);
void wifi_set_chosen_adapter(const char *key);
/* adapter in use ("" before one is found); fallback = 1 when the chosen one
 * did not work and another was picked */
void wifi_get_adapter(char *key, int len, int *fallback);

/* the cable is plugged in (1) / out (0): Wi-Fi off / back on (eth.c) */
void wifi_set_wired(int on);
/* the kernel helper: 0 still loading, 1 loaded, -1 failed */
int wifi_transport_state(void);

const char *wifi_sec_name(int sec);
int wifi_rssi_percent(int rssi);

#endif
