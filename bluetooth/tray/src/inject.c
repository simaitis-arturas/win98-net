/* inject.c - mouse and keyboard input into Windows.
 *
 * The input goes in through mouse_event and keybd_event, at the place where
 * USER takes input from the mouse and keyboard drivers. Windows and
 * programs that get their input from USER see it as if it came from a real
 * mouse and keyboard. A program that reads the hardware below USER does
 * not: a DOS program in a full-screen DOS box, or DirectInput in exclusive
 * mode, may see nothing. That is the price of having no kernel driver.
 *
 * This is the only file of the stack that calls Windows for input; all
 * decisions (which key, which scan code, when to repeat) are made in
 * input.c and keymap.c, where the tests can see them. */
#include <windows.h>
#include "inject.h"

#ifndef MOUSEEVENTF_WHEEL
#define MOUSEEVENTF_WHEEL 0x0800
#endif
#ifndef WHEEL_DELTA
#define WHEEL_DELTA 120
#endif

void inject_mouse(void *ctx, int dx, int dy, int wheel, unsigned down, unsigned up)
{
    /* Windows 98 knows three buttons; a fourth and fifth are dropped */
    static const DWORD on[3] = { MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN };
    static const DWORD off[3] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP };
    int i;
    (void)ctx;
    if (dx || dy)
        mouse_event(MOUSEEVENTF_MOVE, (DWORD)dx, (DWORD)dy, 0, 0);   /* relative: Windows applies its own speed setting */
    for (i = 0; i < 3; i++) {
        if (up & (1u << i))
            mouse_event(off[i], 0, 0, 0, 0);
        if (down & (1u << i))
            mouse_event(on[i], 0, 0, 0, 0);
    }
    /* HID and Windows agree on the direction: positive is away from the user */
    if (wheel)
        mouse_event(MOUSEEVENTF_WHEEL, 0, 0, (DWORD)(wheel * WHEEL_DELTA), 0);
}

void inject_key(void *ctx, const struct bt_key *k, unsigned vk, int up)
{
    (void)ctx;
    /* For the keys whose meaning depends on the keyboard layout (letters,
     * digits, punctuation) the layout says which virtual key the scan code
     * is: on a German Windows the key at scan code 15 is Z, not Y. */
    if (k->flags & KF_LAYOUT) {
        UINT v = MapVirtualKeyA(k->scan, 1);
        if (v)
            vk = v;
    }
    keybd_event((BYTE)vk, k->scan, ((k->flags & KF_EXT) ? KEYEVENTF_EXTENDEDKEY : 0) | (up ? KEYEVENTF_KEYUP : 0), 0);
}

unsigned inject_locks(void *ctx)
{
    (void)ctx;
    return ((GetKeyState(VK_NUMLOCK) & 1) ? LOCK_NUM : 0) | ((GetKeyState(VK_CAPITAL) & 1) ? LOCK_CAPS : 0) |
           ((GetKeyState(VK_SCROLL) & 1) ? LOCK_SCROLL : 0);
}

void inject_repeat(u32 *delay, u32 *interval)
{
    int d = 1;
    DWORD speed = 31;
    /* delay 0..3 means 250..1000 ms; speed 0..31 means about 2.5..30 repeats a second */
    SystemParametersInfoA(SPI_GETKEYBOARDDELAY, 0, &d, 0);
    SystemParametersInfoA(SPI_GETKEYBOARDSPEED, 0, &speed, 0);
    if (d < 0 || d > 3)
        d = 1;
    if (speed > 31)
        speed = 31;
    *delay = 250u * (unsigned)(d + 1);
    *interval = 10000u / (25u + speed * 275u / 31u);
}
