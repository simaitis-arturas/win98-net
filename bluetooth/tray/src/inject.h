/* inject.h - mouse and keyboard input into Windows (Win32): the three
 * input functions of struct bt_ops */
#ifndef INJECT_H
#define INJECT_H
#include "bt.h"

void inject_mouse(void *ctx, int dx, int dy, int wheel, unsigned down, unsigned up);
void inject_key(void *ctx, const struct bt_key *k, unsigned vk, int up);
unsigned inject_locks(void *ctx);
/* the keyboard repeat delay and rate set in Control Panel, in ms */
void inject_repeat(u32 *delay, u32 *interval);

#endif
