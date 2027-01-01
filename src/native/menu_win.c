/* Shortcuts in the Start menu and on the desktop, and the version shown under installed apps. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <wchar.h>

enum { MENU = 1, LOOK = 0, MAKE = 1, DROP = 2, REPAIR = 3 };

static int own_path(wchar_t *out) {
    DWORD n = GetModuleFileNameW(NULL, out, MAX_PATH);
    return n > 0 && n < MAX_PATH;
}

/* Where the shortcut is. Tests get folders of their own, away from the real Start menu. */
static int place(int where, wchar_t *out) {
    wchar_t home[MAX_PATH];
    if (GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0)) {
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", home, MAX_PATH);
        return n > 0 && n < MAX_PATH && swprintf(out, MAX_PATH, L"%ls\\Snifang\\%ls.lnk", home, where == MENU ? L"menu" : L"desktop") > 0;
    }
    PWSTR dir = NULL;
    int ok = SUCCEEDED(SHGetKnownFolderPath(where == MENU ? &FOLDERID_Programs : &FOLDERID_Desktop, 0, NULL, &dir))
        && swprintf(out, MAX_PATH, L"%ls\\Snifang.lnk", dir) > 0;
    CoTaskMemFree(dir);
    return ok;
}

/* Writes the shortcut to this program, or reads where an existing one leads to. */
static int link_file(const wchar_t *file, const wchar_t *exe, wchar_t *target) {
    IShellLinkW *l = NULL;
    IPersistFile *p = NULL;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int ok = 0;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&l))
        && SUCCEEDED(IShellLinkW_QueryInterface(l, &IID_IPersistFile, (void **)&p))) {
        if (target) {
            ok = SUCCEEDED(IPersistFile_Load(p, file, STGM_READ)) && IShellLinkW_GetPath(l, target, MAX_PATH, NULL, 0) == S_OK;
        } else {
            wchar_t dir[MAX_PATH];
            wcscpy_s(dir, MAX_PATH, exe);
            wchar_t *end = wcsrchr(dir, L'\\');
            if (end) *end = 0;
            ok = SUCCEEDED(IShellLinkW_SetPath(l, exe)) && SUCCEEDED(IShellLinkW_SetWorkingDirectory(l, dir))
                && SUCCEEDED(IShellLinkW_SetDescription(l, L"Download manager")) && SUCCEEDED(IPersistFile_Save(p, file, TRUE));
        }
    }
    if (p) IPersistFile_Release(p);
    if (l) IShellLinkW_Release(l);
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

/* Looks for, makes or removes the shortcut in the Start menu (1) or on the desktop (2).
   Repairing points an existing one here if the program it leads to is gone. */
int snifang_shortcut(int where, int what) {
    wchar_t file[MAX_PATH], exe[MAX_PATH], target[MAX_PATH] = L"";
    if (!place(where, file) || !own_path(exe)) return 0;
    int there = GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES;
    if (what == LOOK) return there;
    if (what == DROP) return !there || DeleteFileW(file);
    if (what == REPAIR && (!there || !link_file(file, NULL, target) || !*target || GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES)) return 0;
    return link_file(file, exe, NULL);
}

/* The program updates itself, so it also tells Windows the new version, if it was installed here. */
int snifang_note_version(const wchar_t *version) {
    const wchar_t *key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Snifang_is1";
    wchar_t exe[MAX_PATH], dir[MAX_PATH] = L"";
    DWORD size = sizeof dir;
    if (GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0) || !own_path(exe)) return 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"InstallLocation", RRF_RT_REG_SZ, NULL, dir, &size) != ERROR_SUCCESS) return 0;
    size_t n = wcslen(dir);
    if (!n || _wcsnicmp(exe, dir, n) != 0) return 0;
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, L"DisplayVersion", REG_SZ, version, (DWORD)((wcslen(version) + 1) * sizeof *version)) == ERROR_SUCCESS;
}
