/* bttray.c - BTTRAY.EXE: the Bluetooth tray icon and its window: the paired
 * mice and keyboards, the device search, adding and removing a device and
 * the pairing questions (Windows 98, ANSI Win32, no C runtime). The radio
 * work happens in engine.c and the stack under it. */
#include <windows.h>
#include <commctrl.h>
#include "engine.h"
#include "devlist.h"
#include "btlog.h"

#define APP_NAME        "Bluetooth"
#define BT_BUILD        "2.0"
#define WM_TRAY         (WM_APP + 10)
#define TRAY_ID         1
#define BLINK_TIMER     1

#define IDC_LIST        100
#define IDC_STATUS      101
#define IDC_SEARCH      102
#define IDC_LOCAL       103
#define IDC_PAIRED      104
#define IDC_ADD         105
#define IDC_CONNECT     106
#define IDC_REMOVE      107
#define IDC_PTEXT       110
#define IDC_PEDIT       111

#define IDM_OPEN        200
#define IDM_SEARCH      201
#define IDM_STARTUP     202
#define IDM_EXIT        203
#define IDM_DETAILS     204
#define IDM_ADD         205

#define POP_W 330
#define POP_H 452
#define ASK_W 300
#define ASK_H 170

#define REG_RUN "Software\\Microsoft\\Windows\\CurrentVersion\\Run"

/* Win95/98 NOTIFYICONDATA (version 1) */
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
static HWND main_wnd, pop_wnd, list_wnd, status_wnd, local_wnd, btn_search;
static HWND paired_wnd, btn_add, btn_connect, btn_remove;
static HWND ask_wnd, ask_text, ask_edit, ask_ok, ask_cancel;
static struct bt_prompt asked;         /* the pairing question on the screen */
static bt_paired paired[BT_MAX_DEV];
static int paired_count;
static HFONT ui_font;
static HICON cur_icon;
static COLORREF cur_color;
static UINT taskbar_created_msg;
static struct bt_found shown[DEVLIST_MAX];
static int shown_count, blink;

/* ------------------------------------------------------------- tray icon */

/* 16x16 Bluetooth badge: an oval in `fill` with the white rune */
static HICON make_icon(COLORREF fill)
{
    static const POINT rune[] = { { 5, 5 }, { 11, 10 }, { 8, 13 }, { 8, 2 }, { 11, 5 }, { 5, 10 } };
    HDC screen = GetDC(0), dc = CreateCompatibleDC(screen);
    HBITMAP color_bm = CreateCompatibleBitmap(screen, 16, 16);
    HBITMAP mask_bm = CreateBitmap(16, 16, 1, 1, 0);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN white = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    HGDIOBJ old_bm;
    ICONINFO ii;
    HICON icon;

    /* mask: white = transparent, black oval = drawn */
    old_bm = SelectObject(dc, mask_bm);
    PatBlt(dc, 0, 0, 16, 16, WHITENESS);
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    SelectObject(dc, GetStockObject(BLACK_PEN));
    Ellipse(dc, 2, 0, 15, 16);
    /* colour: the oval, a darker rim, the rune */
    SelectObject(dc, color_bm);
    PatBlt(dc, 0, 0, 16, 16, BLACKNESS);
    SelectObject(dc, brush);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    Ellipse(dc, 2, 0, 15, 16);
    SelectObject(dc, white);
    Polyline(dc, rune, 6);
    SetPixel(dc, 5, 10, RGB(255, 255, 255));      /* Polyline leaves the last point out */
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    /* Windows 98 will not delete a bitmap still selected into a DC: without
       this, every icon leaked one bitmap from the 64 KB GDI heap (two a
       second while the icon blinks during a search) */
    SelectObject(dc, old_bm);

    ii.fIcon = TRUE;
    ii.xHotspot = ii.yHotspot = 0;
    ii.hbmMask = mask_bm;
    ii.hbmColor = color_bm;
    icon = CreateIconIndirect(&ii);
    DeleteObject(white);
    DeleteObject(brush);
    DeleteObject(color_bm);
    DeleteObject(mask_bm);
    DeleteDC(dc);
    ReleaseDC(0, screen);
    return icon;
}

static void tray_update(int add)
{
    NID98 nid;
    bt_status st;
    COLORREF c;
    bte_get_status(&st);
    if (st.state == BS_SEARCHING || st.state == BS_NAMING || st.state == BS_ADDING)
        c = blink ? RGB(0, 160, 255) : RGB(0, 0, 160);
    else if (st.state == BS_READY)
        c = RGB(0, 0, 200);
    else
        c = RGB(128, 128, 128);
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_TRAY;
    /* draw a new icon only when the colour changes */
    nid.hIcon = cur_icon && c == cur_color ? cur_icon : make_icon(c);
    cur_color = c;
    switch (st.state) {
    case BS_READY:
        if (st.connected)
            wsprintfA(nid.szTip, "Bluetooth: %d device%s connected", st.connected, st.connected == 1 ? "" : "s");
        else
            lstrcpyA(nid.szTip, "Bluetooth: ready");
        break;
    case BS_ADDING: lstrcpyA(nid.szTip, "Bluetooth: adding a device..."); break;
    case BS_SEARCHING: lstrcpyA(nid.szTip, "Bluetooth: searching..."); break;
    case BS_NAMING: lstrcpyA(nid.szTip, "Bluetooth: getting device names..."); break;
    default:
        lstrcpyA(nid.szTip, "Bluetooth: ");
        lstrcpynA(nid.szTip + 11, st.msg, sizeof(nid.szTip) - 11);
    }
    Shell_NotifyIconA(add ? NIM_ADD : NIM_MODIFY, (NOTIFYICONDATAA *)&nid);
    if (cur_icon && cur_icon != nid.hIcon)
        DestroyIcon(cur_icon);
    cur_icon = nid.hIcon;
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
        on = RegQueryValueExA(k, "BtTray", 0, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS;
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
        RegSetValueExA(k, "BtTray", 0, REG_SZ, (const BYTE *)path, (DWORD)lstrlenA(path) + 1);
    } else {
        RegDeleteValueA(k, "BtTray");
    }
    RegCloseKey(k);
}

/* ---------------------------------------------------------------- window */

static HWND child(HWND parent, const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                             parent, (HMENU)(INT_PTR)id, hinst, 0);
    SendMessageA(c, WM_SETFONT, (WPARAM)ui_font, 0);
    return c;
}

static int same_addr(const unsigned char *a, const unsigned char *b)
{
    return memcmp(a, b, 6) == 0;
}

static void popup_update_buttons(void);

static void popup_fill_list(void)
{
    int i, sel = -1;
    unsigned char prev[6];
    int had_prev = 0;
    LVITEMA it;
    if (!list_wnd)
        return;
    i = (int)SendMessageA(list_wnd, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    if (i >= 0 && i < shown_count) {
        memcpy(prev, shown[i].addr, 6);
        had_prev = 1;
    }
    shown_count = bte_get_devices(shown, DEVLIST_MAX);
    SendMessageA(list_wnd, WM_SETREDRAW, FALSE, 0);
    SendMessageA(list_wnd, LVM_DELETEALLITEMS, 0, 0);
    for (i = 0; i < shown_count; i++) {
        char name[64], a[20];
        if (shown[i].name[0])
            lstrcpynA(name, shown[i].name, sizeof(name));
        else {
            hci_addr_text(shown[i].addr, a);
            lstrcpyA(name, a);
        }
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = name;
        SendMessageA(list_wnd, LVM_INSERTITEMA, 0, (LPARAM)&it);
        it.iSubItem = 1;
        it.pszText = (char *)devlist_type_text(shown[i].cod);
        SendMessageA(list_wnd, LVM_SETITEMTEXTA, i, (LPARAM)&it);
        it.iSubItem = 2;
        it.pszText = (char *)devlist_signal_text(&shown[i]);
        SendMessageA(list_wnd, LVM_SETITEMTEXTA, i, (LPARAM)&it);
        if (had_prev && same_addr(prev, shown[i].addr))
            sel = i;
    }
    if (sel >= 0) {
        ZeroMemory(&it, sizeof(it));
        it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        it.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageA(list_wnd, LVM_SETITEMSTATE, sel, (LPARAM)&it);
    }
    SendMessageA(list_wnd, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_wnd, 0, TRUE);
    popup_update_buttons();
}

/* the device selected in a list, or -1 */
static int selected(HWND list, int count)
{
    int i = list ? (int)SendMessageA(list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED) : -1;
    return i >= 0 && i < count ? i : -1;
}

/* mice and keyboards can be used: the class of device says which they are.
 * Anything else can be paired all the same, which shows that the radio and
 * the device get on, and what the device offers */
static int usable_kind(const struct bt_found *f)
{
    return hci_cod_is_pointer(f->cod) || hci_cod_is_keyboard(f->cod);
}

static int addable(const struct bt_found *f)
{
    (void)f;
    return 1;
}

static void popup_update_buttons(void)
{
    bt_status st;
    int f = selected(list_wnd, shown_count), p = selected(paired_wnd, paired_count);
    int searching, usable;
    bte_get_status(&st);
    searching = st.state == BS_SEARCHING || st.state == BS_NAMING;
    usable = st.state == BS_READY || searching;
    SetWindowTextA(btn_search, searching ? "Stop" : "Search");
    EnableWindow(btn_search, usable);
    /* while a device is being added the button stops that */
    SetWindowTextA(btn_add, st.state == BS_ADDING ? "Cancel" : "Add");
    EnableWindow(btn_add, st.state == BS_ADDING || (usable && f >= 0 && addable(&shown[f])));
    EnableWindow(btn_connect, st.state == BS_READY && p >= 0 && paired[p].idle);
    EnableWindow(btn_remove, st.state >= BS_READY && p >= 0);
}

static void popup_update_status(void)
{
    bt_status st;
    char text[120];
    if (!status_wnd)
        return;
    bte_get_status(&st);
    SetWindowTextA(status_wnd, st.msg);
    if (st.local_addr[0])
        wsprintfA(text, "This computer: %s (%s)", st.local_name, st.local_addr);
    else
        text[0] = 0;
    SetWindowTextA(local_wnd, text);
    popup_update_buttons();
}

static void popup_fill_paired(void)
{
    int i, sel = selected(paired_wnd, paired_count), keep = -1;
    unsigned char prev[6];
    LVITEMA it;
    if (!paired_wnd)
        return;
    if (sel >= 0)
        memcpy(prev, paired[sel].addr, 6);
    paired_count = bte_get_paired(paired, BT_MAX_DEV);
    SendMessageA(paired_wnd, WM_SETREDRAW, FALSE, 0);
    SendMessageA(paired_wnd, LVM_DELETEALLITEMS, 0, 0);
    for (i = 0; i < paired_count; i++) {
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = paired[i].name;
        SendMessageA(paired_wnd, LVM_INSERTITEMA, 0, (LPARAM)&it);
        it.iSubItem = 1;
        it.pszText = (char *)devlist_type_text(paired[i].cod);
        SendMessageA(paired_wnd, LVM_SETITEMTEXTA, i, (LPARAM)&it);
        it.iSubItem = 2;
        it.pszText = (char *)paired[i].state;
        SendMessageA(paired_wnd, LVM_SETITEMTEXTA, i, (LPARAM)&it);
        if (sel >= 0 && same_addr(prev, paired[i].addr))
            keep = i;
    }
    if (keep >= 0) {
        ZeroMemory(&it, sizeof(it));
        it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        it.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageA(paired_wnd, LVM_SETITEMSTATE, keep, (LPARAM)&it);
    }
    SendMessageA(paired_wnd, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(paired_wnd, 0, TRUE);
    popup_update_buttons();
}

static void popup_details(void)
{
    int i = selected(list_wnd, shown_count);
    char text[600], a[20], c[80], sig[40];
    const struct bt_found *f;
    if (i < 0)
        return;
    f = &shown[i];
    hci_addr_text(f->addr, a);
    hci_cod_text(f->cod, c);
    if (f->has_rssi)
        wsprintfA(sig, "%s (%d dBm)", devlist_signal_text(f), f->rssi);
    else
        lstrcpyA(sig, "not reported");
    wsprintfA(text, "Name:\t%s\r\nAddress:\t%s\r\nType:\t%s\r\nClass:\t%06lx\r\nSignal:\t%s\r\n\r\n%s",
              f->name[0] ? f->name : "(did not answer)", a, c, f->cod, sig,
              usable_kind(f) ? "Choose Add to pair with it and use it."
                             : "Choose Add to pair with it. This version can only use mice and keyboards: "
                               "it will be paired and connected, and nothing more.");
    MessageBoxA(pop_wnd, text, "Bluetooth device", MB_ICONINFORMATION);
}

static void popup_search_button(void)
{
    bt_status st;
    bte_get_status(&st);
    if (st.state == BS_SEARCHING || st.state == BS_NAMING)
        bte_cancel();
    else
        bte_search();
}

static void popup_add_button(void)
{
    bt_status st;
    int i = selected(list_wnd, shown_count);
    bte_get_status(&st);
    if (st.state == BS_ADDING)
        bte_add_cancel();
    else if (i >= 0 && addable(&shown[i]))
        bte_add(&shown[i]);
}

static void popup_remove_button(void)
{
    int i = selected(paired_wnd, paired_count);
    char text[200];
    if (i < 0)
        return;
    wsprintfA(text, "Remove %s?\r\n\r\nTo use it again it must be added again.", paired[i].name);
    if (MessageBoxA(pop_wnd, text, APP_NAME, MB_ICONQUESTION | MB_YESNO) == IDYES)
        bte_remove(paired[i].addr);
}

static LRESULT CALLBACK pop_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_ACTIVATE:
        /* hide when the user clicks elsewhere, not for our own message
         * boxes and pairing questions, and not while one is open */
        if (LOWORD(w) == WA_INACTIVE && !(l && GetWindow((HWND)l, GW_OWNER) == h) && !IsWindowVisible(ask_wnd))
            ShowWindow(h, SW_HIDE);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_SEARCH: popup_search_button(); break;
        case IDC_ADD: popup_add_button(); break;
        case IDC_REMOVE: popup_remove_button(); break;
        case IDC_CONNECT: {
            int i = selected(paired_wnd, paired_count);
            if (i >= 0)
                bte_connect(paired[i].addr);
            break;
        }
        }
        return 0;
    case WM_NOTIFY: {
        const NMHDR *n = (const NMHDR *)l;
        if (n->code == LVN_ITEMCHANGED)
            popup_update_buttons();
        else if (n->idFrom == IDC_LIST && n->code == NM_DBLCLK)
            popup_details();
        else if (n->idFrom == IDC_LIST && n->code == NM_RCLICK) {
            POINT pt;
            HMENU menu;
            int i = selected(list_wnd, shown_count), cmd;
            if (i < 0)
                return 0;
            menu = CreatePopupMenu();
            AppendMenuA(menu, MF_STRING, IDM_DETAILS, "&Details...");
            AppendMenuA(menu, MF_STRING | (IsWindowEnabled(btn_add) && addable(&shown[i]) ? 0 : MF_GRAYED),
                        IDM_ADD, "&Add");
            GetCursorPos(&pt);
            cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, 0);
            DestroyMenu(menu);
            if (cmd == IDM_DETAILS)
                popup_details();
            else if (cmd == IDM_ADD)
                popup_add_button();
        }
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static HWND list_view(int id, int y, int h, const char *third, int w1, int w2, int w3)
{
    LVCOLUMNA col;
    HWND v = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                             8, y, POP_W - 22, h, pop_wnd, (HMENU)(INT_PTR)id, hinst, 0);
    SendMessageA(v, WM_SETFONT, (WPARAM)ui_font, 0);
    SendMessageA(v, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = "Device"; col.cx = w1;
    SendMessageA(v, LVM_INSERTCOLUMNA, 0, (LPARAM)&col);
    col.pszText = "Type"; col.cx = w2;
    SendMessageA(v, LVM_INSERTCOLUMNA, 1, (LPARAM)&col);
    col.pszText = (char *)third; col.cx = w3;
    SendMessageA(v, LVM_INSERTCOLUMNA, 2, (LPARAM)&col);
    return v;
}

static void popup_create(void)
{
    pop_wnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, "BtTrayPopup", "Bluetooth Devices",
                              WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, POP_W, POP_H, 0, 0, hinst, 0);
    status_wnd = child(pop_wnd, "STATIC", "", SS_LEFT, 8, 6, POP_W - 22, 42, IDC_STATUS);
    child(pop_wnd, "STATIC", "My mice and keyboards:", SS_LEFT, 8, 52, POP_W - 22, 14, -1);
    paired_wnd = list_view(IDC_PAIRED, 68, 78, "State", 140, 70, 86);
    btn_connect = child(pop_wnd, "BUTTON", "Connect", WS_TABSTOP, POP_W - 180, 150, 80, 24, IDC_CONNECT);
    btn_remove = child(pop_wnd, "BUTTON", "Remove", WS_TABSTOP, POP_W - 94, 150, 80, 24, IDC_REMOVE);
    child(pop_wnd, "STATIC", "Devices nearby:", SS_LEFT, 8, 180, POP_W - 22, 14, -1);
    list_wnd = list_view(IDC_LIST, 196, 160, "Signal", 150, 90, 60);
    local_wnd = child(pop_wnd, "STATIC", "", SS_LEFT, 8, POP_H - 86, POP_W - 22, 16, IDC_LOCAL);
    btn_add = child(pop_wnd, "BUTTON", "Add", WS_TABSTOP, POP_W - 180, POP_H - 64, 80, 24, IDC_ADD);
    btn_search = child(pop_wnd, "BUTTON", "Search", BS_DEFPUSHBUTTON | WS_TABSTOP,
                       POP_W - 94, POP_H - 64, 80, 24, IDC_SEARCH);
}

static void popup_show(void)
{
    RECT wa;
    bt_status st;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(pop_wnd, HWND_TOPMOST, wa.right - POP_W - 4, wa.bottom - POP_H - 4, POP_W, POP_H, 0);
    popup_fill_list();
    popup_fill_paired();
    popup_update_status();
    ShowWindow(pop_wnd, SW_SHOW);
    SetForegroundWindow(pop_wnd);
    SetFocus(list_wnd);
    bte_get_status(&st);
    if (st.state == BS_READY && st.searches == 0 && paired_count == 0)
        bte_search();               /* first time, nothing paired yet: search right away */
}

/* ----------------------------------------------------- pairing questions */

/* The stack has a question for the user, or the one on the screen is over.
 * The question window is ours and never modal: the answer goes to the
 * engine as a request, and the engine takes the question away. */
static void ask_update(void)
{
    struct bt_prompt p;
    char text[400];
    RECT r;

    bte_get_prompt(&p);
    if (p.kind == BT_PROMPT_NONE) {
        asked.kind = BT_PROMPT_NONE;
        ShowWindow(ask_wnd, SW_HIDE);
        return;
    }
    if (p.kind == asked.kind && same_addr(p.addr, asked.addr) && p.number == asked.number)
        return;
    asked = p;
    switch (p.kind) {
    case BT_PROMPT_PIN:
        if (p.keyboard)
            wsprintfA(text, "Pairing with %s.\r\n\r\nType a number of 4 to 8 digits here and choose OK. "
                      "Then type the same number on that keyboard and press Enter on it.", p.name);
        else
            wsprintfA(text, "Pairing with %s.\r\n\r\nType its PIN (it is in its manual; "
                      "often 0000 or 1234) and choose OK.", p.name);
        SetWindowTextA(ask_edit, "");
        SetWindowTextA(ask_ok, "OK");
        SetWindowTextA(ask_cancel, "Cancel");
        break;
    case BT_PROMPT_PASSKEY:
        wsprintfA(text, "Pairing with %s.\r\n\r\nType this number on that keyboard and press Enter on it:\r\n\r\n"
                  "            %06lu", p.name, (unsigned long)p.number);
        SetWindowTextA(ask_cancel, "Cancel");
        break;
    default:
        wsprintfA(text, "Pairing with %s.\r\n\r\nDoes it show this number?\r\n\r\n            %06lu",
                  p.name, (unsigned long)p.number);
        SetWindowTextA(ask_ok, "Yes");
        SetWindowTextA(ask_cancel, "No");
    }
    SetWindowTextA(ask_text, text);
    ShowWindow(ask_edit, p.kind == BT_PROMPT_PIN ? SW_SHOW : SW_HIDE);
    ShowWindow(ask_ok, p.kind == BT_PROMPT_PASSKEY ? SW_HIDE : SW_SHOW);
    if (!IsWindowVisible(pop_wnd))
        popup_show();
    GetWindowRect(pop_wnd, &r);
    SetWindowPos(ask_wnd, HWND_TOPMOST, r.left + (POP_W - ASK_W) / 2, r.top + 120, ASK_W, ASK_H, SWP_SHOWWINDOW);
    SetForegroundWindow(ask_wnd);
    SetFocus(p.kind == BT_PROMPT_PIN ? ask_edit : ask_cancel);
}

static LRESULT CALLBACK ask_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(w) != IDOK && LOWORD(w) != IDCANCEL)
            return 0;
        switch (asked.kind) {
        case BT_PROMPT_PIN: {
            char pin[17];
            GetWindowTextA(ask_edit, pin, sizeof(pin));
            if (LOWORD(w) == IDOK && !pin[0])
                return 0;                   /* nothing typed yet */
            bte_pin(LOWORD(w) == IDOK ? pin : 0);
            break;
        }
        case BT_PROMPT_PASSKEY:
            if (LOWORD(w) == IDCANCEL)
                bte_add_cancel();
            break;
        case BT_PROMPT_CONFIRM:
            bte_confirm(LOWORD(w) == IDOK);
            break;
        }
        return 0;
    case WM_CLOSE:
        SendMessageA(h, WM_COMMAND, IDCANCEL, 0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static void ask_create(void)
{
    ask_wnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, "BtTrayAsk", "Bluetooth pairing",
                              WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, ASK_W, ASK_H, pop_wnd, 0, hinst, 0);
    ask_text = child(ask_wnd, "STATIC", "", SS_LEFT, 10, 8, ASK_W - 26, 82, IDC_PTEXT);
    ask_edit = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                               10, 92, 110, 22, ask_wnd, (HMENU)IDC_PEDIT, hinst, 0);
    SendMessageA(ask_edit, WM_SETFONT, (WPARAM)ui_font, 0);
    SendMessageA(ask_edit, EM_LIMITTEXT, 16, 0);
    ask_ok = child(ask_wnd, "BUTTON", "OK", BS_DEFPUSHBUTTON | WS_TABSTOP, ASK_W - 184, 112, 80, 24, IDOK);
    ask_cancel = child(ask_wnd, "BUTTON", "Cancel", WS_TABSTOP, ASK_W - 98, 112, 80, 24, IDCANCEL);
    ShowWindow(ask_wnd, SW_HIDE);
}

/* ------------------------------------------------------------ main window */

static void tray_menu(void)
{
    HMENU m = CreatePopupMenu();
    POINT pt;
    bt_status st;
    int cmd;
    bte_get_status(&st);
    AppendMenuA(m, MF_STRING | MF_DEFAULT, IDM_OPEN, "&Show Bluetooth devices");
    AppendMenuA(m, MF_STRING | (st.state == BS_READY ? 0 : MF_GRAYED), IDM_SEARCH, "S&earch for devices");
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
    case IDM_SEARCH:
        bte_search();
        popup_show();
        break;
    case IDM_STARTUP: startup_set(!startup_enabled()); break;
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
    case WM_BT_STATUS: {
        bt_status st;
        bte_get_status(&st);
        if (st.state == BS_SEARCHING || st.state == BS_NAMING || st.state == BS_ADDING)
            SetTimer(h, BLINK_TIMER, 500, 0);
        else {
            KillTimer(h, BLINK_TIMER);
            blink = 0;
        }
        tray_update(0);
        if (IsWindowVisible(pop_wnd))
            popup_update_status();
        return 0;
    }
    case WM_BT_DEVICES:
        if (IsWindowVisible(pop_wnd))
            popup_fill_list();
        return 0;
    case WM_BT_PAIRED:
        tray_update(0);             /* the tip counts the connected devices */
        if (IsWindowVisible(pop_wnd))
            popup_fill_paired();
        return 0;
    case WM_BT_PROMPT:
        ask_update();
        return 0;
    case WM_BT_ALERT: {
        /* something the user must hear of though the window is closed: a
         * device that will not work until it is added again */
        bt_status st;
        bte_get_status(&st);
        MessageBoxA(0, st.msg, APP_NAME, MB_ICONEXCLAMATION | MB_SETFOREGROUND | MB_TOPMOST);
        return 0;
    }
    case WM_TIMER:
        blink = !blink;
        tray_update(0);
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
    wc.hIcon = LoadIconA(hinst, MAKEINTRESOURCEA(1));
    wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = bg;
    wc.lpszClassName = name;
    RegisterClassExA(&wc);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    MSG msg;
    HANDLE mutex;
    (void)prev; (void)cmdline; (void)show;
    hinst = inst;
    mutex = CreateMutexA(0, TRUE, "BtTray.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxA(0, "BtTray is already running: look for the Bluetooth icon next to the clock.",
                    APP_NAME, MB_ICONINFORMATION);
        return 0;
    }
    bt_log_init();
    bt_log("BtTray starting (build " BT_BUILD ")");
    InitCommonControls();
    ui_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    taskbar_created_msg = RegisterWindowMessageA("TaskbarCreated");

    register_class("BtTrayMain", main_proc, 0);
    register_class("BtTrayPopup", pop_proc, (HBRUSH)(COLOR_BTNFACE + 1));
    register_class("BtTrayAsk", ask_proc, (HBRUSH)(COLOR_BTNFACE + 1));
    main_wnd = CreateWindowExA(0, "BtTrayMain", APP_NAME, WS_OVERLAPPED, 0, 0, 0, 0, 0, 0, inst, 0);
    popup_create();
    ask_create();
    bte_start(main_wnd);
    tray_update(1);

    while (GetMessageA(&msg, 0, 0, 0)) {
        if (ask_wnd && IsWindowVisible(ask_wnd) && IsDialogMessageA(ask_wnd, &msg))
            continue;
        if (pop_wnd && IsDialogMessageA(pop_wnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    bt_log("BtTray exiting");
    bte_stop();
    if (mutex)
        CloseHandle(mutex);
    return 0;
}
