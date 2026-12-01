/* iphlp.c - iphlpapi.dll helpers shared by the Wi-Fi and the cable code */
#include "iphlp.h"
#include "log.h"

typedef DWORD (WINAPI *GetAdaptersInfo_t)(void *, PULONG);
typedef DWORD (WINAPI *GetInterfaceInfo_t)(void *, PULONG);
typedef DWORD (WINAPI *IpRenewAddress_t)(void *);

static HMODULE iphlp;
static CRITICAL_SECTION lock;       /* the Wi-Fi worker and the cable thread share buf */

void iph_init(void)
{
    InitializeCriticalSection(&lock);
}

/* IP_ADAPTER_INFO (Win98 iphlpapi) - only the fields we need */
typedef struct ADAPTER_INFO {
    struct ADAPTER_INFO *Next;
    DWORD ComboIndex;
    char AdapterName[260];
    char Description[132];
    UINT AddressLength;
    BYTE Address[8];
    DWORD Index;
    UINT Type;
    UINT DhcpEnabled;
    void *CurrentIpAddress;
    struct { void *Next; char IpAddress[16]; char IpMask[16]; DWORD Context; } IpAddressList;
} ADAPTER_INFO;

static int has_text(const char *s, const char *part)
{
    int n = lstrlenA(part), i, j;
    for (i = 0; s[i]; i++) {
        for (j = 0; j < n && s[i + j]; j++) {
            char a = s[i + j], b = part[j];
            if (a >= 'a' && a <= 'z') a -= 32;
            if (b >= 'a' && b <= 'z') b -= 32;
            if (a != b)
                break;
        }
        if (j == n)
            return 1;
    }
    return 0;
}

long iph_find(const unsigned char mac[6], const char *desc_part, char ip[16])
{
    static unsigned char buf[16 * 1024];
    ULONG sz = sizeof(buf);
    GetAdaptersInfo_t gai;
    int i, by_mac = 0;
    long found = -1;
    ip[0] = 0;
    for (i = 0; i < 6; i++)
        if (mac[i])
            by_mac = 1;
    EnterCriticalSection(&lock);
    if (!iphlp) iphlp = LoadLibraryA("iphlpapi.dll");
    gai = iphlp ? (GetAdaptersInfo_t)GetProcAddress(iphlp, "GetAdaptersInfo") : 0;
    if (gai && gai(buf, &sz) == 0) {
        ADAPTER_INFO *a;
        for (a = (ADAPTER_INFO *)buf; a; a = a->Next) {
            int match;
            if (by_mac) {
                match = a->AddressLength == 6;
                for (i = 0; match && i < 6; i++)
                    match = a->Address[i] == mac[i];
            } else
                match = desc_part && has_text(a->Description, desc_part);
            if (match) {
                lstrcpynA(ip, a->IpAddressList.IpAddress, 16);
                if (!lstrcmpA(ip, "0.0.0.0")) ip[0] = 0;
                found = (long)a->Index;
                break;
            }
        }
    }
    LeaveCriticalSection(&lock);
    return found;
}

long iph_dhcp(long index, int release, int renew)
{
    static unsigned char buf[4096];
    ULONG sz = sizeof(buf);
    GetInterfaceInfo_t gii;
    IpRenewAddress_t ren, rel;
    unsigned char map[260];
    long rc = -1;
    LONG n, i;
    int found = 0;
    EnterCriticalSection(&lock);
    if (!iphlp) iphlp = LoadLibraryA("iphlpapi.dll");
    gii = iphlp ? (GetInterfaceInfo_t)GetProcAddress(iphlp, "GetInterfaceInfo") : 0;
    ren = iphlp ? (IpRenewAddress_t)GetProcAddress(iphlp, "IpRenewAddress") : 0;
    rel = iphlp ? (IpRenewAddress_t)GetProcAddress(iphlp, "IpReleaseAddress") : 0;
    if (gii && ren && rel && gii(buf, &sz) == 0) {
        /* IP_INTERFACE_INFO: LONG NumAdapters; IP_ADAPTER_INDEX_MAP Adapter[] (4 + 256 bytes each) */
        n = *(LONG *)buf;
        for (i = 0; i < n && !found; i++)
            if ((long)*(ULONG *)(buf + 4 + i * 260) == index) {
                CopyMemory(map, buf + 4 + i * 260, sizeof(map));
                found = 1;
            }
    }
    LeaveCriticalSection(&lock);
    if (found) {                    /* the slow part runs on the copy, unlocked */
        if (release) {
            rc = (long)rel(map);
            wt_log("DHCP: IpReleaseAddress(index %ld) -> %ld", index, rc);
        }
        if (renew) {
            rc = (long)ren(map);
            wt_log("DHCP: IpRenewAddress(index %ld) -> %ld", index, rc);
        }
    }
    return rc;
}
