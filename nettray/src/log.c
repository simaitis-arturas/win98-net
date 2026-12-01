/* log.c - thread-safe log file "nettray.log" in the program directory.
 * Only written when Network Tray is started with /log. */
#include <windows.h>
#include <stdarg.h>
#include "log.h"

static CRITICAL_SECTION lock;
static char path[MAX_PATH];
static int ready;
static volatile int sync_writes;

void wt_log_sync(int on)
{
    sync_writes = on;
}

int wt_log_on(void) { return ready; }

/* a log is only kept when the program is started with /log (troubleshooting) */
static int log_wanted(void)
{
    const char *c = GetCommandLineA();
    for (; *c; c++)
        if (c[0] == '/' && (c[1] | 32) == 'l' && (c[2] | 32) == 'o' && (c[3] | 32) == 'g')
            return 1;
    return 0;
}

void wt_log_init(void)
{
    int i;
    HANDLE f;
    InitializeCriticalSection(&lock);
    if (!log_wanted())
        return;                     /* ready stays 0: wt_log does nothing */
    GetModuleFileNameA(0, path, MAX_PATH);
    for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
        ;
    lstrcpyA(path + i, "nettray.log");
    /* start fresh when the log grows past 256 KB */
    f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD sz = GetFileSize(f, 0);
        CloseHandle(f);
        if (sz != 0xFFFFFFFF && sz > 256 * 1024)
            DeleteFileA(path);
    }
    ready = 1;
}

void wt_log(const char *fmt, ...)
{
    char line[600];
    SYSTEMTIME t;
    va_list ap;
    int n;
    HANDLE f;
    DWORD w;
    if (!ready)
        return;
    GetLocalTime(&t);
    n = wsprintfA(line, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_start(ap, fmt);
    n += wvsprintfA(line + n, fmt, ap);
    va_end(ap);
    line[n++] = '\r';
    line[n++] = '\n';
    EnterCriticalSection(&lock);
    f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f != INVALID_HANDLE_VALUE) {
        SetFilePointer(f, 0, 0, FILE_END);
        WriteFile(f, line, (DWORD)n, &w, 0);
        if (sync_writes) {
            static DWORD last;
            DWORD now = GetTickCount();
            if (now - last >= 200) {    /* commit at most 5x per second */
                FlushFileBuffers(f);
                last = now;
            }
        }
        CloseHandle(f);
    }
    LeaveCriticalSection(&lock);
}
