/* btio.h - talking to W98BT.SYS (Win32) */
#ifndef BTIO_H
#define BTIO_H
#include "w98bt_api.h"

int bt_open(void);                  /* 0 ok, else GetLastError() */
void bt_close(void);
int bt_info(W98BT_INFO *info);      /* 0 ok */
int bt_desc(unsigned char *buf, unsigned len, unsigned *got);
int bt_flush(void);
/* send an HCI command: 0 ok, else GetLastError() */
int bt_cmd(unsigned short op, const void *params, unsigned n);
/* send a whole packet as it is: an HCI command (acl = 0) or an ACL packet */
int bt_send(int acl, const void *pkt, unsigned len);
/* one packet: buf[0] = W98BT_PKT_EVENT / W98BT_PKT_ACL, then the packet.
 * Returns its length, 0 on timeout, -1 on error. buf must hold W98BT_MAX_PKT. */
int bt_read(unsigned char *buf, unsigned timeout_ms);

#endif
