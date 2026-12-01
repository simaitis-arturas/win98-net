/* alclook.c - ALCLOOK.EXE: shows how the start of W98ALC.SYS went (how far
 * it got with the card and what it read from it), and saves the same text as
 * ALCLOOK.TXT next to itself. The driver leaves it as "Look..." values in
 * its adapter key, HKLM\System\CurrentControlSet\Services\Class\Net\nnnn.
 * (The Wi-Fi driver leaves values of the same names in its own key, which
 * ATHLOOK.EXE shows: the two are told apart by "LookDriver".) */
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
    "Driver", "Result", "Card", "Resources", "Interrupt", "Chip", "Revision", "Address", "PHY", "Supports", "Starts", "Power"
};

int WINAPI WinMainCRTStartup(void)
{
    static const char net[] = "System\\CurrentControlSet\\Services\\Class\\Net";
    static const char ours[] = "W98ALC";
    char sub[16], path[MAX_PATH], val[128], name[32], *p;
    HKEY cls, k;
    DWORD i, j, n, type, w;
    int found = 0;
    HANDLE f;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, net, 0, KEY_READ, &cls) == ERROR_SUCCESS) {
        for (i = 0; RegEnumKeyA(cls, i, sub, sizeof(sub)) == ERROR_SUCCESS; i++) {
            if (RegOpenKeyExA(cls, sub, 0, KEY_READ, &k) != ERROR_SUCCESS)
                continue;
            n = sizeof(val) - 1;
            val[0] = 0;
            if (RegQueryValueExA(k, "LookDriver", NULL, &type, (BYTE *)val, &n) == ERROR_SUCCESS && type == REG_SZ) {
                val[sizeof(val) - 1] = 0;
                for (j = 0; ours[j] && val[j] == ours[j]; j++)
                    ;
                if (!ours[j]) {
                    found = 1;
                    add("Open AR8132 Ethernet driver, adapter ");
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
            }
            RegCloseKey(k);
        }
        RegCloseKey(cls);
    }
    if (!found)
        add("Nothing found: W98ALC.SYS has not started on this computer\r\n"
            "(or it stopped before it could write its result).\r\n");

    n = GetModuleFileNameA(NULL, path, sizeof(path));
    for (p = path + n; p > path && p[-1] != '\\'; p--)
        ;
    if (p - path + 12 < (int)sizeof(path)) {
        lstrcpyA(p, "ALCLOOK.TXT");
        f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            WriteFile(f, text, (DWORD)used, &w, NULL);
            CloseHandle(f);
            add("\r\nSaved as ");
            add(path);
        }
    }
    MessageBoxA(NULL, text, "AR8132 open driver: how its start went", MB_OK | (found ? MB_ICONINFORMATION : MB_ICONWARNING));
    ExitProcess(0);
}
