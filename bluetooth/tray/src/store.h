/* store.h - the paired devices in the registry (Win32) */
#ifndef STORE_H
#define STORE_H
#include "bt.h"

/* gives every stored device to the stack (bts_load) */
void store_load(struct bt_stack *s);
/* for struct bt_ops */
void store_save(void *ctx, const struct bt_record *r);
void store_delete(void *ctx, const u8 addr[6]);

#endif
