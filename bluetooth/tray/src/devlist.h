/* devlist.h - the list of devices a search found (no Win32: host-tested) */
#ifndef DEVLIST_H
#define DEVLIST_H
#include "hci.h"

#define DEVLIST_MAX 32

struct devlist {
    struct bt_found dev[DEVLIST_MAX];
    int count;
};

void devlist_clear(struct devlist *l);
/* add a search result, or refresh the entry with the same address
 * (keeps a known name; takes a newer signal, class and clock).
 * Returns its index, or -1 when the list is full. *added is set to 1 for a new one. */
int devlist_merge(struct devlist *l, const struct bt_found *f, int *added);
/* store a name from a remote name request; returns the index or -1 */
int devlist_set_name(struct devlist *l, const unsigned char addr[6], const char *name);
/* index of the device with this address, or -1 */
int devlist_find(const struct devlist *l, const unsigned char addr[6]);

/* short type for a list column: "Mouse", "Keyboard", "Phone", ... */
const char *devlist_type_text(unsigned long cod);
/* "Strong" / "Good" / "Weak", or "" when the radio gave no signal strength */
const char *devlist_signal_text(const struct bt_found *f);

#endif
