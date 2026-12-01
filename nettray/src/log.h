/* log.h - append-only diagnostic log (nettray.log next to the exe) */
#ifndef WT_LOG_H
#define WT_LOG_H
void wt_log_init(void);
void wt_log(const char *fmt, ...);
int wt_log_on(void);                /* started with /log: the log is being written */
/* 1 = commit every line to disk (survives a hard freeze, slower) */
void wt_log_sync(int on);
#endif
