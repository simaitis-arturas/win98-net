/* ui.c - system tray icon + network list popup (Win98-compatible Win32, ANSI). */
#include <windows.h>
#include <commctrl.h>
#include "eth.h"
#include "wifi.h"
#include "log.h"
#include "transport.h"

#define APP_NAME        "Network"
#ifndef WT_BUILD
#define WT_BUILD        "1.0"
#endif
#define WM_TRAY         (WM_APP + 10)
#define TRAY_ID         1

#define IDC_LIST        100
#define IDC_STATUS      101
#define IDC_CONNECT     102
#define IDC_DISCONNECT  103
#define IDC_REFRESH     104
#define IDC_FORGET      105
#define IDC_PASS        110
#define IDC_REMEMBER    111
#define IDC_OK          112
#define IDC_CANCEL      113

#define IDM_OPEN        200
#define IDM_STARTUP     201
#define IDM_FORGET      202
#define IDM_EXIT        203
#define IDM_CONNECT     204
#define IDM_CHANGEPW    205
#define IDM_FORGETSEL   206
#define IDM_ADAPTER     207

#define IDC_ADLIST      120
#define IDC_ADINFO      121
#define WM_ASK_ADAPTER  (WM_APP + 20)

#define POP_W 300
#define POP_H 330

#define REG_RUN "Software\\Microsoft\\Windows\\CurrentVersion\\Run"

/* Win95/98 NOTIFYICONDATA (version 1, 88 bytes) */
typedef struct {
    DWORD cbSize;
    HWND hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    HICON hIcon;
    CHAR szTip[64];
} NID98;

static HINSTANCE hinst;
static HWND main_wnd, pop_wnd, list_wnd, status_wnd, btn_connect, btn_disconnect, btn_forget;
static void popup_connect_selected(void);
static HFONT ui_font;
static HICON cur_icon;
static UINT taskbar_created_msg;
static wifi_net shown[MAX_NETS];
static int shown_count;
static int restart_requested;       /* relaunch NetTray after the message loop ends */
static int adapter_prompted;        /* the "no adapter" chooser was shown this run */

/* ------------------------------------------------------------- tray icon */

/* 16x16 icon: four signal bars, `lit` of them filled in `color` */
static HICON make_icon(int lit, COLORREF color)
{
    HDC screen = GetDC(0), dc = CreateCompatibleDC(screen);
    HBITMAP color_bm = CreateCompatibleBitmap(screen, 16, 16);
    HBITMAP mask_bm = CreateBitmap(16, 16, 1, 1, 0);
    HBRUSH on = CreateSolidBrush(color), off = CreateSolidBrush(RGB(128, 128, 128));
    HGDIOBJ old_bm;
    ICONINFO ii;
    HICON icon;
    int i;
    RECT r;

    /* mask: white = transparent */
    old_bm = SelectObject(dc, mask_bm);
    PatBlt(dc, 0, 0, 16, 16, WHITENESS);
    for (i = 0; i < 4; i++) {
        int h = 4 + i * 3;
        SetRect(&r, 1 + i * 4, 15 - h, 4 + i * 4, 15);
        FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    }
    /* colour: black background (masked out), bars */
    SelectObject(dc, color_bm);
    PatBlt(dc, 0, 0, 16, 16, BLACKNESS);
    for (i = 0; i < 4; i++) {
        int h = 4 + i * 3;
        SetRect(&r, 1 + i * 4, 15 - h, 4 + i * 4, 15);
        FillRect(dc, &r, i < lit ? on : off);
    }
    /* Windows 98 will not delete a bitmap still selected into a DC: without
       this, every icon leaked one bitmap from the 64 KB GDI heap (one a second
       while connected, so System Resources ran out in about 20 minutes) */
    SelectObject(dc, old_bm);
    ii.fIcon = TRUE;
    ii.xHotspot = ii.yHotspot = 0;
    ii.hbmMask = mask_bm;
    ii.hbmColor = color_bm;
    icon = CreateIconIndirect(&ii);
    DeleteObject(on);
    DeleteObject(off);
    DeleteObject(color_bm);
    DeleteObject(mask_bm);
    DeleteDC(dc);
    ReleaseDC(0, screen);
    return icon;
}

/* 16x16 icon: a network socket (RJ45) in `color` - the cable is in use */
static HICON make_eth_icon(COLORREF color)
{
    static const RECT parts[] = {
        { 2, 4, 14, 14 },           /* body */
    };
    static const RECT holes[] = {
        { 4, 8, 12, 12 },           /* the opening */
    };
    HDC screen = GetDC(0), dc = CreateCompatibleDC(screen);
    HBITMAP color_bm = CreateCompatibleBitmap(screen, 16, 16);
    HBITMAP mask_bm = CreateBitmap(16, 16, 1, 1, 0);
    HBRUSH fill = CreateSolidBrush(color), dark = CreateSolidBrush(RGB(64, 64, 64));
    HGDIOBJ old_bm;
    ICONINFO ii;
    HICON icon;
    RECT r;

    old_bm = SelectObject(dc, mask_bm);
    PatBlt(dc, 0, 0, 16, 16, WHITENESS);
    FillRect(dc, &parts[0], (HBRUSH)GetStockObject(BLACK_BRUSH));
    SetRect(&r, 6, 2, 10, 4);       /* the latch */
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SelectObject(dc, color_bm);
    PatBlt(dc, 0, 0, 16, 16, BLACKNESS);
    FillRect(dc, &parts[0], fill);
    FillRect(dc, &r, fill);
    FillRect(dc, &holes[0], dark);
    SetRect(&r, 5, 8, 11, 9);       /* contacts */
    FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SelectObject(dc, old_bm);       /* see make_icon: or the bitmap leaks */
    ii.fIcon = TRUE;
    ii.xHotspot = ii.yHotspot = 0;
    ii.hbmMask = mask_bm;
    ii.hbmColor = color_bm;
    icon = CreateIconIndirect(&ii);
    DeleteObject(fill);
    DeleteObject(dark);
    DeleteObject(color_bm);
    DeleteObject(mask_bm);
    DeleteDC(dc);
    ReleaseDC(0, screen);
    return icon;
}

static void tray_update(int add)
{
    static int cur_lit = -1, cur_eth = -1;
    static COLORREF cur_color;
    eth_status es;
    NID98 nid;
    wifi_status st;
    HICON icon;
    int lit;
    COLORREF color;
    wifi_get_status(&st);
    eth_get_status(&es);
    if (es.state == ETH_UP) {
        lit = 0;
        color = es.ip[0] ? RGB(0, 170, 0) : RGB(220, 180, 0);
    } else if (st.state == WS_CONNECTED) {
        int p = wifi_rssi_percent(st.rssi);
        lit = p > 75 ? 4 : p > 50 ? 3 : p > 25 ? 2 : 1;
        color = RGB(0, 170, 0);
    } else if (st.state == WS_CONNECTING) {
        lit = 2;
        color = RGB(220, 180, 0);
    } else {
        lit = 0;
        color = RGB(0, 0, 0);
    }
    /* the status comes once a second while connected: draw a new icon only
       when it looks different */
    if (cur_icon && lit == cur_lit && color == cur_color && (es.state == ETH_UP) == cur_eth) {
        icon = cur_icon;
    } else {
        icon = es.state == ETH_UP ? make_eth_icon(color) : make_icon(lit, color);
        cur_lit = lit;
        cur_color = color;
        cur_eth = es.state == ETH_UP;
    }
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = icon;
    if (es.state == ETH_UP && es.ip[0] && es.speed)
        wsprintfA(nid.szTip, "Cable: %s (%d Mbit/s)", es.ip, es.speed);
    else if (es.state == ETH_UP && es.ip[0])
        wsprintfA(nid.szTip, "Cable: %s", es.ip);
    else if (es.state == ETH_UP)
        lstrcpynA(nid.szTip, "Cable: getting an address...", sizeof(nid.szTip));
    else if (st.state == WS_CONNECTED)
        wsprintfA(nid.szTip, "Wi-Fi: %s (%d%%)", st.ssid, wifi_rssi_percent(st.rssi));
    else if (st.state == WS_IDLE || st.state == WS_FAILED || st.state == WS_SCANNING)
        wsprintfA(nid.szTip, "No connection - %.40s", st.msg);
    else
        lstrcpynA(nid.szTip, st.msg[0] ? st.msg : "Network", sizeof(nid.szTip));
    Shell_NotifyIconA(add ? NIM_ADD : NIM_MODIFY, (NOTIFYICONDATAA *)&nid);
    if (cur_icon && cur_icon != icon)
        DestroyIcon(cur_icon);
    cur_icon = icon;
}

static void tray_remove(void)
{
    NID98 nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = TRAY_ID;
    Shell_NotifyIconA(NIM_DELETE, (NOTIFYICONDATAA *)&nid);
}

/* ---------------------------------------------------------- startup entry */

static int startup_enabled(void)
{
    HKEY k;
    char buf[MAX_PATH];
    DWORD sz = sizeof(buf), type;
    int on = 0;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_RUN, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        on = RegQueryValueExA(k, "NetTray", 0, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    return on;
}

static void startup_set(int on)
{
    HKEY k;
    DWORD disp;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, REG_RUN, 0, 0, 0, KEY_WRITE, 0, &k, &disp) != ERROR_SUCCESS)
        return;
    if (on) {
        char path[MAX_PATH];
        GetModuleFileNameA(0, path, MAX_PATH);
        RegSetValueExA(k, "NetTray", 0, REG_SZ, (const BYTE *)path, (DWORD)lstrlenA(path) + 1);
    } else {
        RegDeleteValueA(k, "NetTray");
    }
    RegCloseKey(k);
}

/* ------------------------------------------------------------ password box */

static char pw_result[80];
static int pw_done, pw_ok, pw_remember;
static HWND pw_wnd, pw_edit;

static LRESULT CALLBACK pw_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(w) == IDC_OK || LOWORD(w) == IDC_CANCEL) {
            pw_ok = LOWORD(w) == IDC_OK;
            GetWindowTextA(pw_edit, pw_result, sizeof(pw_result));
            pw_remember = SendMessageA(GetDlgItem(h, IDC_REMEMBER), BM_GETCHECK, 0, 0) == BST_CHECKED;
            pw_done = 1;
            DestroyWindow(h);
        }
        return 0;
    case WM_CLOSE:
        pw_ok = 0;
        pw_done = 1;
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static HWND child(HWND parent, const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(!lstrcmpA(cls, "EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text,
                             WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, hinst, 0);
    SendMessageA(c, WM_SETFONT, (WPARAM)ui_font, 0);
    return c;
}

/* modal prompt; returns 1 and fills pw_result if OK */
static int ask_password(const wifi_net *n)
{
    char title[80], label[120];
    MSG msg;
    RECT wa;
    int x, y;
    wsprintfA(title, "Connect to %s", n->ssid);
    wsprintfA(label, n->sec == SEC_WEP ? "WEP key (5/13 characters or 10/26 hex digits):"
                                      : "Network password (WPA2):");
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    x = (wa.right - 300) / 2;
    y = (wa.bottom - 140) / 2;
    pw_wnd = CreateWindowExA(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, "NetTrayPw", title,
                             WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, 300, 140, 0, 0, hinst, 0);
    child(pw_wnd, "STATIC", label, 0, 10, 10, 275, 16, -1);
    pw_edit = child(pw_wnd, "EDIT", "", ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, 10, 30, 275, 22, IDC_PASS);
    child(pw_wnd, "BUTTON", "Remember this network", BS_AUTOCHECKBOX | WS_TABSTOP, 10, 58, 200, 18, IDC_REMEMBER);
    CheckDlgButton(pw_wnd, IDC_REMEMBER, BST_CHECKED);
    child(pw_wnd, "BUTTON", "Connect", BS_DEFPUSHBUTTON | WS_TABSTOP, 120, 82, 80, 24, IDC_OK);
    child(pw_wnd, "BUTTON", "Cancel", WS_TABSTOP, 205, 82, 80, 24, IDC_CANCEL);
    ShowWindow(pw_wnd, SW_SHOW);
    SetForegroundWindow(pw_wnd);
    SetFocus(pw_edit);
    pw_done = 0;
    pw_ok = 0;
    while (!pw_done && GetMessageA(&msg, 0, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd == pw_edit) {
            SendMessageA(pw_wnd, WM_COMMAND, IDC_OK, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageA(pw_wnd, WM_COMMAND, IDC_CANCEL, 0);
            continue;
        }
        if (!IsDialogMessageA(pw_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    return pw_ok;
}

/* ------------------------------------------------------- adapter chooser */

static tr_adapter ad_list[32];
static int ad_count, ad_done, ad_ok, ad_sel;
static HWND ad_wnd;

static LRESULT CALLBACK ad_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(w) == IDC_ADLIST && HIWORD(w) == LBN_DBLCLK)
            w = IDC_OK;
        if (LOWORD(w) == IDC_OK || LOWORD(w) == IDC_CANCEL) {
            ad_ok = LOWORD(w) == IDC_OK;
            ad_sel = (int)SendMessageA(GetDlgItem(h, IDC_ADLIST), LB_GETCURSEL, 0, 0);
            ad_done = 1;
            DestroyWindow(h);
        }
        return 0;
    case WM_CLOSE:
        ad_ok = 0;
        ad_done = 1;
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

/* lets the user pick the adapter; restarts NetTray when that changes it */
static void choose_adapter(int not_found)
{
    char chosen[16], in_use[256], desc[128], line[200], info[300];
    HWND lb;
    MSG msg;
    RECT wa;
    int i, fallback, sel = 0;
    wifi_status st;

    if (ad_wnd) {
        SetForegroundWindow(ad_wnd);
        return;
    }
    wifi_get_status(&st);
    wifi_get_chosen_adapter(chosen, sizeof(chosen));
    wifi_get_adapter(in_use, sizeof(in_use), &fallback);
    ad_count = tr_list_adapters(ad_list, 32);
    if (ad_count == 0) {
        MessageBoxA(main_wnd, "Windows has no network adapters installed.\r\n\r\n"
                    "Install the Wi-Fi card's driver first (Control Panel, Add New Hardware), "
                    "then start Network Tray again.", APP_NAME, MB_ICONINFORMATION);
        return;
    }

    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    ad_wnd = CreateWindowExA(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, "NetTrayAd", "Wi-Fi Adapter",
                             WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (wa.right - 360) / 2, (wa.bottom - 280) / 2, 360, 280, 0, 0, hinst, 0);
    child(ad_wnd, "STATIC", not_found
          ? "Network Tray could not find a Wi-Fi adapter. Choose the network adapter it should use:"
          : "Choose the network adapter Network Tray uses for Wi-Fi:",
          0, 10, 10, 335, 30, -1);
    lb = child(ad_wnd, "LISTBOX", "", WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY,
               10, 44, 335, 120, IDC_ADLIST);
    SendMessageA(lb, LB_ADDSTRING, 0, (LPARAM)"Automatic (recommended)");
    for (i = 0; i < ad_count; i++) {
        lstrcpynA(line, ad_list[i].desc, 120);
        if (!lstrcmpA(ad_list[i].key, in_use))
            lstrcatA(line, "   [in use]");
        SendMessageA(lb, LB_ADDSTRING, 0, (LPARAM)line);
        if (!lstrcmpA(ad_list[i].key, chosen))
            sel = i + 1;
    }
    SendMessageA(lb, LB_SETCURSEL, (WPARAM)sel, 0);

    if (in_use[0]) {
        tr_adapter_desc(in_use, desc, sizeof(desc));
        wsprintfA(info, "In use: %s", desc[0] ? desc : in_use);
        if (fallback) {
            char cd[128];
            tr_adapter_desc(chosen, cd, sizeof(cd));
            wsprintfA(info + lstrlenA(info), "\r\n(the chosen adapter, %s, did not work)", cd[0] ? cd : chosen);
        }
    } else
        lstrcpyA(info, st.state == WS_STARTING ? "Still starting up." : "No adapter in use.");
    child(ad_wnd, "STATIC", info, 0, 10, 170, 335, 44, IDC_ADINFO);
    child(ad_wnd, "BUTTON", "OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 180, 220, 80, 24, IDC_OK);
    child(ad_wnd, "BUTTON", "Cancel", WS_TABSTOP, 265, 220, 80, 24, IDC_CANCEL);
    ShowWindow(ad_wnd, SW_SHOW);
    SetForegroundWindow(ad_wnd);
    SetFocus(lb);
    ad_done = 0;
    ad_ok = 0;
    while (!ad_done && GetMessageA(&msg, 0, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            SendMessageA(ad_wnd, WM_COMMAND, IDC_OK, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageA(ad_wnd, WM_COMMAND, IDC_CANCEL, 0);
            continue;
        }
        if (!IsDialogMessageA(ad_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    ad_wnd = 0;
    if (!ad_ok || ad_sel < 0)
        return;
    {
        const char *key = ad_sel == 0 ? "" : ad_list[ad_sel - 1].key;
        if (lstrcmpA(key, chosen) != 0)
            wifi_set_chosen_adapter(key);
        /* the adapter is picked when NetTray starts: restart to switch */
        if (st.state == WS_NO_ADAPTER || (key[0] && lstrcmpA(key, in_use) != 0) ||
            (!key[0] && fallback)) {
            wt_log("restarting to switch the adapter");
            restart_requested = 1;
            DestroyWindow(main_wnd);
        }
    }
}

/* ---------------------------------------------------------------- popup */

static void popup_fill_list(void)
{
    int i, sel = -1;
    wifi_status st;
    char prev[33] = "";
    LVITEMA it;
    if (!list_wnd)
        return;
    i = (int)SendMessageA(list_wnd, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    if (i >= 0 && i < shown_count)
        lstrcpynA(prev, shown[i].ssid, sizeof(prev));
    wifi_get_status(&st);
    shown_count = wifi_get_networks(shown, MAX_NETS);
    SendMessageA(list_wnd, LVM_DELETEALLITEMS, 0, 0);
    for (i = 0; i < shown_count; i++) {
        char name[48], sig[16];
        int connected = st.state == WS_CONNECTED && !lstrcmpA(st.ssid, shown[i].ssid);
        wsprintfA(name, "%s%s%s", connected ? "> " : "", shown[i].ssid, shown[i].saved ? " *" : "");
        wsprintfA(sig, "%d%%", wifi_rssi_percent(shown[i].rssi));
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = name;
        SendMessageA(list_wnd, LVM_INSERTITEMA, 0, (LPARAM)&it);
        it.iSubItem = 1;
        it.pszText = sig;
        SendMessageA(list_wnd, LVM_SETITEMTEXTA, i, (LPARAM)&it);
        it.iSubItem = 2;
        it.pszText = (char *)wifi_sec_name(shown[i].sec);
        SendMessageA(list_wnd, LVM_SETITEMTEXTA, i, (LPARAM)&it);
        if (!lstrcmpA(prev, shown[i].ssid))
            sel = i;
    }
    if (sel >= 0) {
        ZeroMemory(&it, sizeof(it));
        it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        it.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageA(list_wnd, LVM_SETITEMSTATE, sel, (LPARAM)&it);
    }
}

static void popup_update_status(void)
{
    wifi_status st;
    char text[220];
    if (!status_wnd)
        return;
    eth_status es;
    wifi_get_status(&st);
    eth_get_status(&es);
    if (es.state == ETH_UP && es.speed)
        wsprintfA(text, "Using the cable: %d Mbit/s   IP %s\r\nWi-Fi is off while the cable is plugged in",
                  es.speed, es.ip[0] ? es.ip : "(waiting for DHCP)");
    else if (es.state == ETH_UP)
        wsprintfA(text, "Using the cable: IP %s\r\nWi-Fi is off while the cable is plugged in",
                  es.ip[0] ? es.ip : "(waiting for DHCP)");
    else if (st.state == WS_CONNECTED)
        wsprintfA(text, "Connected to %s\r\nSignal %d%%   IP %s", st.ssid, wifi_rssi_percent(st.rssi),
                  st.ip[0] ? st.ip : "(waiting for DHCP)");
    else
        lstrcpynA(text, st.msg, sizeof(text));
    SetWindowTextA(status_wnd, text);
    EnableWindow(btn_disconnect, st.state == WS_CONNECTED || st.state == WS_CONNECTING);
}

static void popup_update_buttons(void)
{
    int i = (int)SendMessageA(list_wnd, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    EnableWindow(btn_forget, i >= 0 && i < shown_count && shown[i].saved);
}

/* ask for a (new) password for the selected secured network and connect */
static void popup_enter_password(int i)
{
    wifi_net copy = shown[i];
    ShowWindow(pop_wnd, SW_HIDE);
    if (ask_password(&copy))
        wifi_connect(copy.ssid, copy.sec, pw_result, pw_remember);
    ZeroMemory(pw_result, sizeof(pw_result));
}

static void popup_forget(int i)
{
    wifi_status st;
    char q[120];
    if (i < 0 || i >= shown_count || !shown[i].saved)
        return;
    wsprintfA(q, "Forget the saved password for \"%s\"?", shown[i].ssid);
    if (MessageBoxA(pop_wnd, q, APP_NAME, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    wifi_get_status(&st);
    wifi_forget(shown[i].ssid);
    if ((st.state == WS_CONNECTED || st.state == WS_CONNECTING) && !lstrcmpA(st.ssid, shown[i].ssid))
        wifi_disconnect();
    popup_fill_list();
    popup_update_buttons();
}

static void popup_context_menu(void)
{
    LVHITTESTINFO ht;
    HMENU m;
    int i, cmd;
    GetCursorPos(&ht.pt);
    ScreenToClient(list_wnd, &ht.pt);
    i = (int)SendMessageA(list_wnd, LVM_HITTEST, 0, (LPARAM)&ht);
    if (i < 0 || i >= shown_count)
        return;
    ListView_SetItemState(list_wnd, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, IDM_CONNECT, "&Connect");
    if (shown[i].sec == SEC_WPA2 || shown[i].sec == SEC_WEP)
        AppendMenuA(m, MF_STRING, IDM_CHANGEPW, shown[i].saved ? "Change &password..." : "Enter &password...");
    AppendMenuA(m, MF_STRING | (shown[i].saved ? 0 : MF_GRAYED), IDM_FORGETSEL, "&Forget");
    GetCursorPos(&ht.pt);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, ht.pt.x, ht.pt.y, 0, pop_wnd, 0);
    DestroyMenu(m);
    switch (cmd) {
    case IDM_CONNECT: popup_connect_selected(); break;
    case IDM_CHANGEPW: popup_enter_password(i); break;
    case IDM_FORGETSEL: popup_forget(i); break;
    }
}

static void popup_connect_selected(void)
{
    int i = (int)SendMessageA(list_wnd, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    const wifi_net *n;
    if (i < 0 || i >= shown_count) {
        MessageBoxA(pop_wnd, "Select a network first.", APP_NAME, MB_ICONINFORMATION);
        return;
    }
    n = &shown[i];
    if (n->sec == SEC_WPA2_ENT || n->sec == SEC_WPA1) {
        MessageBoxA(pop_wnd, n->sec == SEC_WPA1 ? "WPA (TKIP) networks are not supported.\r\nSet the router to WPA2 (AES)."
                                               : "WPA2-Enterprise networks are not supported.",
                    APP_NAME, MB_ICONWARNING);
        return;
    }
    if (n->sec == SEC_OPEN || n->saved) {
        wifi_connect(n->ssid, n->sec, 0, n->sec == SEC_OPEN);
        return;
    }
    popup_enter_password(i);
}

static LRESULT CALLBACK pop_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            ShowWindow(h, SW_HIDE);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_CONNECT: popup_connect_selected(); break;
        case IDC_DISCONNECT: wifi_disconnect(); break;
        case IDC_REFRESH: wifi_scan_now(); break;
        case IDC_FORGET:
            popup_forget((int)SendMessageA(list_wnd, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED));
            break;
        }
        return 0;
    case WM_NOTIFY:
        if (((NMHDR *)l)->idFrom == IDC_LIST) {
            UINT code = ((NMHDR *)l)->code;
            if (code == NM_DBLCLK)
                popup_connect_selected();
            else if (code == NM_RCLICK)
                popup_context_menu();
            else if (code == LVN_ITEMCHANGED)
                popup_update_buttons();
        }
        return 0;
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static void popup_create(void)
{
    LVCOLUMNA col;
    pop_wnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, "NetTrayPopup", "Wireless Networks",
                              WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, POP_W, POP_H, 0, 0, hinst, 0);
    status_wnd = child(pop_wnd, "STATIC", "", SS_LEFT, 8, 6, POP_W - 22, 30, IDC_STATUS);
    list_wnd = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                               8, 40, POP_W - 22, POP_H - 110, pop_wnd, (HMENU)IDC_LIST, hinst, 0);
    SendMessageA(list_wnd, WM_SETFONT, (WPARAM)ui_font, 0);
    SendMessageA(list_wnd, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = "Network"; col.cx = 150;
    SendMessageA(list_wnd, LVM_INSERTCOLUMNA, 0, (LPARAM)&col);
    col.pszText = "Signal"; col.cx = 50;
    SendMessageA(list_wnd, LVM_INSERTCOLUMNA, 1, (LPARAM)&col);
    col.pszText = "Security"; col.cx = 70;
    SendMessageA(list_wnd, LVM_INSERTCOLUMNA, 2, (LPARAM)&col);
    btn_connect = child(pop_wnd, "BUTTON", "Connect", BS_DEFPUSHBUTTON | WS_TABSTOP, 8, POP_H - 64, 66, 24, IDC_CONNECT);
    btn_disconnect = child(pop_wnd, "BUTTON", "Disconnect", WS_TABSTOP, 77, POP_H - 64, 70, 24, IDC_DISCONNECT);
    btn_forget = child(pop_wnd, "BUTTON", "Forget", WS_TABSTOP, 150, POP_H - 64, 62, 24, IDC_FORGET);
    child(pop_wnd, "BUTTON", "Refresh", WS_TABSTOP, 215, POP_H - 64, 62, 24, IDC_REFRESH);
    EnableWindow(btn_forget, FALSE);
}

static void popup_show(void)
{
    RECT wa;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(pop_wnd, HWND_TOPMOST, wa.right - POP_W - 4, wa.bottom - POP_H - 4, POP_W, POP_H, 0);
    popup_fill_list();
    popup_update_status();
    ShowWindow(pop_wnd, SW_SHOW);
    SetForegroundWindow(pop_wnd);
    SetFocus(list_wnd);
    wifi_scan();
}

/* ------------------------------------------------------------ main window */

static void tray_menu(void)
{
    HMENU m = CreatePopupMenu();
    POINT pt;
    wifi_status st;
    int cmd;
    wifi_get_status(&st);
    AppendMenuA(m, MF_STRING, IDM_OPEN, "&Show networks");
    if (st.state == WS_CONNECTED)
        AppendMenuA(m, MF_STRING, IDM_FORGET, "&Forget current network");
    AppendMenuA(m, MF_STRING, IDM_ADAPTER, "Wi-Fi &adapter...");
    AppendMenuA(m, MF_STRING | (startup_enabled() ? MF_CHECKED : 0), IDM_STARTUP, "Start with &Windows");
    AppendMenuA(m, MF_SEPARATOR, 0, 0);
    AppendMenuA(m, MF_STRING, IDM_EXIT, "E&xit");
    GetCursorPos(&pt);
    SetForegroundWindow(main_wnd);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, main_wnd, 0);
    PostMessageA(main_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
    case IDM_OPEN: popup_show(); break;
    case IDM_STARTUP: startup_set(!startup_enabled()); break;
    case IDM_ADAPTER: choose_adapter(0); break;
    case IDM_FORGET:
        wifi_forget(st.ssid);
        wifi_disconnect();
        break;
    case IDM_EXIT: DestroyWindow(main_wnd); break;
    }
}

static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == taskbar_created_msg && m != 0) {
        tray_update(1);             /* Explorer restarted */
        return 0;
    }
    switch (m) {
    case WM_TRAY:
        if (l == WM_LBUTTONUP)
            popup_show();
        else if (l == WM_RBUTTONUP)
            tray_menu();
        return 0;
    case WM_WIFI_STATUS:
        tray_update(0);
        {
            wifi_status st;
            wifi_get_status(&st);
            if (st.state == WS_NO_ADAPTER && !adapter_prompted) {
                adapter_prompted = 1;
                PostMessageA(h, WM_ASK_ADAPTER, 0, 0);
            }
        }
        if (IsWindowVisible(pop_wnd)) {
            popup_update_status();
            popup_fill_list();
        }
        return 0;
    case WM_WIFI_SCAN:
        if (IsWindowVisible(pop_wnd))
            popup_fill_list();
        return 0;
    case WM_ASK_ADAPTER:
        choose_adapter(1);
        return 0;
    case WM_DESTROY:
        tray_remove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static void register_class(const char *name, WNDPROC proc, HBRUSH bg)
{
    WNDCLASSEXA wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = bg;
    wc.lpszClassName = name;
    RegisterClassExA(&wc);
}

/* NETTRAY.EXE /peek [addr len]... : save resident kernel memory to PEEK.TXT
 * (hex values; without arguments a built-in list of ranges is dumped) */
static DWORD parse_hex(const char **pc)
{
    const char *c = *pc;
    DWORD v = 0;
    while (*c == ' ' || *c == '\t')
        c++;
    for (;; c++) {
        int d;
        if (*c >= '0' && *c <= '9') d = *c - '0';
        else if ((*c | 32) >= 'a' && (*c | 32) <= 'f') d = (*c | 32) - 'a' + 10;
        else break;
        v = (v << 4) | (DWORD)d;
    }
    *pc = c;
    return v;
}

static void peek_range(HANDLE f, DWORD base, DWORD len)
{
    static unsigned char buf[1024];
    char line[96];
    DWORD w, off;
    int n = wsprintfA(line, "== %08lx +%lx\r\n", base, len);
    WriteFile(f, line, n, &w, 0);
    for (off = 0; off < len; off += sizeof(buf)) {
        DWORD chunk = len - off < sizeof(buf) ? len - off : sizeof(buf), j;
        if (tr_peek(base + off, buf, chunk) != 0) {
            n = wsprintfA(line, "%08lx: peek failed\r\n", base + off);
            WriteFile(f, line, n, &w, 0);
            continue;
        }
        for (j = 0; j < chunk; j += 16) {
            int k;
            n = wsprintfA(line, "%08lx:", base + off + j);
            for (k = 0; k < 16 && j + k < chunk; k++)
                n += wsprintfA(line + n, " %02x", buf[j + k]);
            line[n++] = '\r'; line[n++] = '\n';
            WriteFile(f, line, n, &w, 0);
        }
    }
}

static int peek_mode(const char *args)
{
    static const DWORD defaults[][2] = {
        { 0xC0020E00, 0x1400 },     /* the routine KeInsertQueueDpc calls (C0021190) */
        { 0xC001B800, 0x0800 },     /* NTKERN DPC / timer helpers before C001C020 */
        { 0xC001C800, 0x0800 },
    };
    char path[MAX_PATH];
    HANDLE f;
    int i, ranges = 0;
    GetModuleFileNameA(0, path, MAX_PATH);
    for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
        ;
    lstrcpyA(path + i, "PEEK.TXT");
    if (tr_load() != 0) {
        MessageBoxA(0, "W98WIFI.VXD could not be loaded.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    f = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE)
        return 1;
    for (;;) {
        DWORD a = parse_hex(&args), l = parse_hex(&args);
        if (!a)
            break;
        peek_range(f, a, l ? l : 0x400);
        ranges++;
    }
    if (!ranges)
        for (i = 0; i < (int)(sizeof(defaults) / sizeof(defaults[0])); i++)
            peek_range(f, defaults[i][0], defaults[i][1]);
    CloseHandle(f);
    MessageBoxA(0, "Saved PEEK.TXT next to NETTRAY.EXE.", APP_NAME, MB_ICONINFORMATION);
    return 0;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    MSG msg;
    HANDLE mutex;
    int running;
    (void)prev; (void)cmdline; (void)show;
    hinst = inst;
    {
        /* "/restart": started by a NetTray that is exiting; wait for it to go */
        const char *c = GetCommandLineA();
        int restarted = 0, tries;
        for (; *c; c++)
            if (c[0] == '/' && (c[1] | 32) == 'r' && (c[2] | 32) == 'e' && (c[3] | 32) == 's' && (c[4] | 32) == 't')
                restarted = 1;
        for (tries = 0;; tries++) {
            mutex = CreateMutexA(0, TRUE, "NetTray.Instance");
            running = GetLastError() == ERROR_ALREADY_EXISTS;
            if (!running || !restarted || tries >= 50)
                break;
            CloseHandle(mutex);
            Sleep(100);
        }
        if (restarted)
            Sleep(1000);            /* let the old process close the adapter */
    }
    if (running) {
        MessageBoxA(0, "Network Tray is already running.\r\n\r\n"
                       "If it seems stuck, end it with Ctrl+Alt+Del (or restart Windows) "
                       "and start it again.", APP_NAME, MB_ICONINFORMATION);
        return 0;
    }
    wt_log_init();
    wt_log("Network Tray " WT_BUILD " starting");
    {
        const char *c = GetCommandLineA();
        for (; *c; c++)
        {
            if (c[0] == '/' && (c[1] | 32) == 'p' && (c[2] | 32) == 'e' && (c[3] | 32) == 'e' && (c[4] | 32) == 'k')
                return peek_mode(c + 5);
            if (c[0] == '/' && (c[1] | 32) == 'n' && (c[2] | 32) == 'o' && (c[3] | 32) == 'a' && (c[4] | 32) == 'u')
                wifi_no_autoconnect = 1;
            if (c[0] == '/' && (c[1] | 32) == 'd' && (c[2] | 32) == 'e' && (c[3] | 32) == 'b' && (c[4] | 32) == 'u')
                wifi_debug = 1;
        }
    }
    if (wifi_debug)
        wt_log("debug logging on (driver trace, 802.11 counters, scan details)");
    InitCommonControls();
    ui_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    taskbar_created_msg = RegisterWindowMessageA("TaskbarCreated");

    register_class("NetTrayMain", main_proc, 0);
    register_class("NetTrayPopup", pop_proc, (HBRUSH)(COLOR_BTNFACE + 1));
    register_class("NetTrayPw", pw_proc, (HBRUSH)(COLOR_BTNFACE + 1));
    register_class("NetTrayAd", ad_proc, (HBRUSH)(COLOR_BTNFACE + 1));

    main_wnd = CreateWindowExA(0, "NetTrayMain", APP_NAME, WS_OVERLAPPED, 0, 0, 0, 0, 0, 0, inst, 0);
    popup_create();
    wifi_start(main_wnd);
    eth_start(main_wnd);
    tray_update(1);

    while (GetMessageA(&msg, 0, 0, 0)) {
        if (pop_wnd && IsDialogMessageA(pop_wnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    wt_log("Network Tray exiting");
    if (mutex)
        CloseHandle(mutex);
    if (restart_requested) {
        /* same command line (keeps /debug, /noauto), plus /restart */
        static char cmd[MAX_PATH * 2];
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        const char *c = GetCommandLineA();
        lstrcpynA(cmd, c, MAX_PATH * 2 - 12);
        for (; *c; c++)
            if (c[0] == '/' && (c[1] | 32) == 'r' && (c[2] | 32) == 'e' && (c[3] | 32) == 's' && (c[4] | 32) == 't')
                break;
        if (!*c)
            lstrcatA(cmd, " /restart");
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        if (CreateProcessA(0, cmd, 0, 0, FALSE, 0, 0, 0, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else
            wt_log("restart failed, error %lu", GetLastError());
    }
    return 0;
}
