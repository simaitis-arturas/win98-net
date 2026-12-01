/* athlook.c - ATHLOOK.EXE: shows how the start of W98ATH.SYS went (how far
 * it got with the card and what it read from it), and saves the same text as
 * ATHLOOK.TXT next to itself. The driver leaves it as "Look..." values in
 * its adapter key, HKLM\System\CurrentControlSet\Services\Class\Net\nnnn. */
#include <windows.h>

static char text[4096];
static int used;

static void add(const char *s)
{
    while (*s && used < (int)sizeof(text) - 1)
        text[used++] = *s++;
    text[used] = 0;
}

static const char *const names[] = {
    "Driver", "Result", "Card", "Resources", "Interrupt", "Revision", "Chip", "Address", "Channels", "Supports", "Security", "Radio",
    "Starts", "Power"
};

int WINAPI WinMainCRTStartup(void)
{
    static const char net[] = "System\\CurrentControlSet\\Services\\Class\\Net";
    char sub[16], path[MAX_PATH], val[128], name[32], *p;
    HKEY cls, k;
    DWORD i, j, n, type, w;
    int found = 0;
    HANDLE f;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, net, 0, KEY_READ, &cls) == ERROR_SUCCESS) {
        for (i = 0; RegEnumKeyA(cls, i, sub, sizeof(sub)) == ERROR_SUCCESS; i++) {
            if (RegOpenKeyExA(cls, sub, 0, KEY_READ, &k) != ERROR_SUCCESS)
                continue;
            /* the Ethernet driver (W98ALC.SYS) leaves values of the same
             * names in its own key: ALCLOOK.EXE shows those */
            n = sizeof(val) - 1;
            val[0] = 0;
            if (RegQueryValueExA(k, "LookDriver", NULL, &type, (BYTE *)val, &n) == ERROR_SUCCESS && type == REG_SZ &&
                val[0] == 'W' && val[1] == '9' && val[2] == '8' && val[3] == 'A' && val[4] == 'L' && val[5] == 'C') {
                RegCloseKey(k);
                continue;
            }
            n = sizeof(val);
            if (RegQueryValueExA(k, "LookResult", NULL, &type, (BYTE *)val, &n) == ERROR_SUCCESS && type == REG_SZ) {
                found = 1;
                add("Open AR9285 driver, adapter ");
                add(sub);
                add("\r\n\r\n");
                for (j = 0; j < sizeof(names) / sizeof(names[0]); j++) {
                    lstrcpyA(name, "Look");
                    lstrcatA(name, names[j]);
                    n = sizeof(val) - 1;
                    if (RegQueryValueExA(k, name, NULL, &type, (BYTE *)val, &n) != ERROR_SUCCESS || type != REG_SZ)
                        continue;
                    val[sizeof(val) - 1] = 0;
                    add(names[j]);
                    add(":  ");
                    add(val);
                    add("\r\n");
                }
            }
            RegCloseKey(k);
        }
        RegCloseKey(cls);
    }
    if (!found)
        add("Nothing found: W98ATH.SYS has not started on this computer\r\n"
            "(or it stopped before it could write its result).\r\n");

    n = GetModuleFileNameA(NULL, path, sizeof(path));
    for (p = path + n; p > path && p[-1] != '\\'; p--)
        ;
    if (p - path + 12 < (int)sizeof(path)) {
        lstrcpyA(p, "ATHLOOK.TXT");
        f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            WriteFile(f, text, (DWORD)used, &w, NULL);
            CloseHandle(f);
            add("\r\nSaved as ");
            add(path);
        }
    }
    MessageBoxA(NULL, text, "AR9285 open driver: how its start went", MB_OK | (found ? MB_ICONINFORMATION : MB_ICONWARNING));
    ExitProcess(0);
}
