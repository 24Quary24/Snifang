/* Magnet links and .torrent files that open with Snifang, and the names of the network adapters. */
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wchar.h>

enum { LOOK = 0, MAKE = 1, DROP = 2, REPAIR = 3 };
#define CLASSES L"Software\\Classes\\"
#define APP L"Software\\Snifang"

static int put(const wchar_t *key, const wchar_t *name, const wchar_t *value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, value, (DWORD)((wcslen(value) + 1) * sizeof *value)) == ERROR_SUCCESS;
}

static int get(const wchar_t *key, const wchar_t *name, wchar_t *out, DWORD chars) {
    DWORD size = chars * sizeof *out;
    *out = 0;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, NULL, out, &size) == ERROR_SUCCESS;
}

/* What Windows runs for a magnet link or a .torrent file now. */
static int runs(const wchar_t *what, wchar_t *out, DWORD chars) {
    *out = 0;
    return AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN | ASSOCF_NOTRUNCATE, ASSOCSTR_EXECUTABLE, what, L"open", out, &chars) == S_OK && *out;
}

static int kind(const wchar_t *name, const wchar_t *label, int link, const wchar_t *command, const wchar_t *icon) {
    wchar_t key[160], sub[200];
    swprintf(key, 160, CLASSES L"%ls", name);
    int ok = put(key, NULL, label) && (!link || put(key, L"URL Protocol", L""));
    swprintf(sub, 200, L"%ls\\DefaultIcon", key);
    ok = ok && put(sub, NULL, icon);
    swprintf(sub, 200, L"%ls\\shell\\open\\command", key);
    return ok && put(sub, NULL, command);
}

/* Lets Windows offer Snifang for both. Where nothing else is set, it is used at once. */
static int make(const wchar_t *exe) {
    wchar_t command[MAX_PATH + 16], icon[MAX_PATH + 8], other[MAX_PATH];
    swprintf(command, MAX_PATH + 16, L"\"%ls\" \"%%1\"", exe);
    swprintf(icon, MAX_PATH + 8, L"\"%ls\",0", exe);
    int free_link = !runs(L"magnet", other, MAX_PATH), free_file = !runs(L".torrent", other, MAX_PATH);
    int ok = kind(L"Snifang.Magnet", L"Magnet link", 1, command, icon) && kind(L"Snifang.Torrent", L"Torrent", 0, command, icon)
        && put(APP L"\\Capabilities", L"ApplicationName", L"Snifang") && put(APP L"\\Capabilities", L"ApplicationDescription", L"Download manager")
        && put(APP L"\\Capabilities\\URLAssociations", L"magnet", L"Snifang.Magnet")
        && put(APP L"\\Capabilities\\FileAssociations", L".torrent", L"Snifang.Torrent")
        && put(CLASSES L".torrent\\OpenWithProgids", L"Snifang.Torrent", L"")
        && put(L"Software\\RegisteredApplications", L"Snifang", APP L"\\Capabilities");
    if (ok && free_link) ok = kind(L"magnet", L"URL:Magnet link", 1, command, icon);
    if (ok && free_file) ok = put(CLASSES L".torrent", NULL, L"Snifang.Torrent");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return ok;
}

static int drop(void) {
    wchar_t now[MAX_PATH + 16], ours[MAX_PATH + 16];
    int known = get(CLASSES L"Snifang.Magnet\\shell\\open\\command", NULL, ours, MAX_PATH + 16);
    if (known && get(CLASSES L"magnet\\shell\\open\\command", NULL, now, MAX_PATH + 16) && !_wcsicmp(now, ours)) RegDeleteTreeW(HKEY_CURRENT_USER, CLASSES L"magnet");
    if (get(CLASSES L".torrent", NULL, now, MAX_PATH + 16) && !wcscmp(now, L"Snifang.Torrent")) RegDeleteKeyValueW(HKEY_CURRENT_USER, CLASSES L".torrent", NULL);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, CLASSES L".torrent\\OpenWithProgids", L"Snifang.Torrent");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"Snifang");
    RegDeleteTreeW(HKEY_CURRENT_USER, APP);
    RegDeleteTreeW(HKEY_CURRENT_USER, CLASSES L"Snifang.Magnet");
    RegDeleteTreeW(HKEY_CURRENT_USER, CLASSES L"Snifang.Torrent");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return 1;
}

/* Looks (0), sets this up (1), takes it back (2), or corrects it after the program has moved (3).
   Looking returns 0 when it is not set up, 1 when another program still opens magnet links, and 2
   when Snifang does. Setting it up then shows the page where Windows lets the user choose. */
int snifang_torrent_links(int what) {
    wchar_t exe[MAX_PATH], now[MAX_PATH], command[MAX_PATH + 16];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH || GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0)) return 0;
    int there = get(CLASSES L"Snifang.Magnet\\shell\\open\\command", NULL, command, MAX_PATH + 16);
    if (what == DROP) return drop();
    if (what == REPAIR) {
        wchar_t *end = *command ? wcschr(command + 1, L'"') : NULL;
        if (!there || !end) return 0;
        *end = 0;
        if (GetFileAttributesW(command + 1) != INVALID_FILE_ATTRIBUTES) return 1;
        *end = L'"';
        drop();
        return make(exe);
    }
    if (what == MAKE && !make(exe)) return 0;
    if (what == LOOK && !there) return 0;
    int ours = runs(L"magnet", now, MAX_PATH) && !_wcsicmp(now, exe);
    if (what == MAKE && !ours) ShellExecuteW(NULL, L"open", L"ms-settings:defaultapps?registeredAppUser=Snifang", NULL, NULL, SW_SHOWNORMAL);
    return ours ? 2 : 1;
}

/* The names of the connected network adapters, one per line, as Windows shows them. */
unsigned snifang_adapters(unsigned char *out, unsigned cap) {
    ULONG size = 65536;
    IP_ADAPTER_ADDRESSES *all = HeapAlloc(GetProcessHeap(), 0, size);
    unsigned at = 0;
    if (!all) return 0;
    if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, all, &size) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = all; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL || !a->FirstUnicastAddress) continue;
            int n = WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, NULL, 0, NULL, NULL);
            if (n < 2 || at + (unsigned)n > cap) continue;
            WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, (char *)out + at, n, NULL, NULL);
            at += (unsigned)n;
            out[at - 1] = '\n';
        }
    }
    HeapFree(GetProcessHeap(), 0, all);
    return at;
}
