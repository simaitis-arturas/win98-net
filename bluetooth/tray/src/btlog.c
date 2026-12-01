/* btlog.c - see btlog.h */
#include <windows.h>
#include <stdarg.h>
#include "btlog.h"

static CRITICAL_SECTION lock;
static char path[MAX_PATH];
static int ready;

int bt_switch(const char *name)
{
    const char *c = GetCommandLineA();
    for (; *c; c++) {
        int i;
        if (*c != '/')
            continue;
        for (i = 0; name[i] && (c[1 + i] | 32) == name[i]; i++)
            ;
        if (!name[i])
            return 1;
    }
    return 0;
}

void bt_log_init(void)
{
    int i;
    HANDLE f;
    InitializeCriticalSection(&lock);
    /* a log is only kept when the program is started with /log (troubleshooting) */
    if (!bt_switch("log"))
        return;                     /* ready stays 0: bt_log does nothing */
    GetModuleFileNameA(0, path, MAX_PATH);
    for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
        ;
    lstrcpyA(path + i, "BTTRAY.LOG");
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

void bt_log(const char *fmt, ...)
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
        CloseHandle(f);
    }
    LeaveCriticalSection(&lock);
}
