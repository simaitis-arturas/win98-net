/* btlog.h - BTTRAY.LOG in the program directory (thread-safe) */
#ifndef BTLOG_H
#define BTLOG_H
void bt_log_init(void);
/* 1 if the program was started with this switch: bt_switch("debug") for /debug */
int bt_switch(const char *name);
void bt_log(const char *fmt, ...);
#endif
