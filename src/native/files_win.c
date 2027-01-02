#include <windows.h>
#include <winioctl.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_CHAR wchar_t
#define OPEN(path, mode) _wfopen(path, L##mode)
#include "unmask.h"

/* Lets parts be written anywhere in a file without Windows filling the gaps with zeros first. */
int snifang_mark_sparse(const wchar_t *path) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(h, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &got, NULL);
    CloseHandle(h);
    return ok ? 1 : 0;
}

/* Marks a file as coming from the internet, as browsers do, so Windows still checks programs. */
int snifang_mark_downloaded(const wchar_t *stream) {
    static const char text[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    HANDLE h = CreateFileW(stream, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD got = 0;
    BOOL ok = WriteFile(h, text, sizeof text - 1, &got, NULL);
    CloseHandle(h);
    return ok ? 1 : 0;
}

/* Runs before anything else. Connections mostly wait, so they need more threads than there are
   processors: 64 for each of 10 downloads, and some for the rest. Below-normal priority is passed on to yt-dlp, ffmpeg and tar, which keeps the
   computer responsive while they work. */
int snifang_prepare(void) {
    _putenv_s("BLOOD_THREADS", "700");
    SetEnvironmentVariableW(L"BLOOD_THREADS", L"700");
    return SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS) ? 1 : 0;
}

/* Encrypts (open = 0) or decrypts (open = 1) for the current Windows user. Returns the length, or 0. */
unsigned snifang_seal(const unsigned char *in, unsigned len, unsigned char *out, unsigned cap, int open) {
    DATA_BLOB a = { len, (BYTE *)in }, b = { 0, NULL };
    BOOL ok = open ? CryptUnprotectData(&a, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &b)
                   : CryptProtectData(&a, L"Snifang", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &b);
    if (!ok) return 0;
    unsigned n = b.cbData <= cap ? b.cbData : 0;
    if (n) memcpy(out, b.pbData, n);
    SecureZeroMemory(b.pbData, b.cbData);
    LocalFree(b.pbData);
    return n;
}

int snifang_unmask(const wchar_t *from, const wchar_t *to) { return unmask(from, to); }

/* Points a registry key of the current user at a file. Browsers look there for their helpers. */
int snifang_register(const wchar_t *key, const wchar_t *value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, NULL, REG_SZ, value, (DWORD)((wcslen(value) + 1) * sizeof *value)) == ERROR_SUCCESS;
}

/* Opens a file as a double click would. */
int snifang_open(const wchar_t *path, const wchar_t *args) {
    wchar_t note[MAX_PATH];
    /* Tests must not open the browser. They look for this file instead. */
    if (!wcsncmp(path, L"https://", 8) && GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0)) {
        DWORD n = ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Snifang\\opened.txt", note, MAX_PATH);
        FILE *f = n && n <= MAX_PATH ? _wfopen(note, L"w") : NULL;
        if (!f) return 0;
        fprintf(f, "%ls", path);
        fclose(f);
        return 1;
    }
    /* Tests must not put windows on the screen. */
    int show = GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0) ? SW_HIDE : SW_SHOWNORMAL;
    /* When a new version of this program cannot start, the old one comes back. No message has to say so. */
    wchar_t self[1024];
    DWORD n = GetModuleFileNameW(NULL, self, 1024);
    SHELLEXECUTEINFOW e = { .cbSize = sizeof e, .lpVerb = L"open", .lpFile = path, .lpParameters = *args ? args : NULL, .nShow = show };
    if (n && n < 1024 && !_wcsicmp(self, path)) e.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    return ShellExecuteExW(&e) ? 1 : 0;
}

/* Puts a new program in the place of the running one. The running one is kept as `old`. */
int snifang_swap(const wchar_t *exe, const wchar_t *fresh, const wchar_t *old) {
    /* None in its place: an earlier try could not put it back. */
    if (!MoveFileExW(exe, old, MOVEFILE_REPLACE_EXISTING) && GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) return 0;
    if (MoveFileExW(fresh, exe, 0)) return 1;
    for (int i = 0; i < 20 && !MoveFileExW(old, exe, 0); i++) Sleep(50);
    return 0;
}

/* Resizes this program's window with that title, keeping its place. Sizes are for 100% scaling. */
int snifang_resize(const wchar_t *title, int w, int h) {
    for (HWND at = NULL; (at = FindWindowExW(NULL, at, NULL, title)) != NULL;) {
        DWORD owner = 0;
        GetWindowThreadProcessId(at, &owner);
        if (owner != GetCurrentProcessId()) continue;
        int dpi = (int)GetDpiForWindow(at);
        RECT outer, inner;
        if (!GetWindowRect(at, &outer) || !GetClientRect(at, &inner)) return 0;
        int wide = MulDiv(w, dpi, 96) + (outer.right - outer.left) - inner.right;
        int tall = MulDiv(h, dpi, 96) + (outer.bottom - outer.top) - inner.bottom;
        return SetWindowPos(at, NULL, 0, 0, wide, tall, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) ? 1 : 0;
    }
    return 0;
}

/* The program runs at low priority, but its window must still react at once. */
int snifang_front(void) { return SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) ? 1 : 0; }

/* Moves a file or folder to the Recycle Bin. Where there is none, Windows asks before deleting it. */
int snifang_recycle(const wchar_t *path) {
    wchar_t list[2048] = L""; /* ends with two zeros, as Windows wants */
    size_t n = wcslen(path);
    if (!n || n > 2040) return 0;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return 1; /* already gone */
    memcpy(list, path, n * sizeof *path);
    SHFILEOPSTRUCTW op = { .wFunc = FO_DELETE, .pFrom = list, .fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING };
    /* Files of tests must not end up in the real Recycle Bin. */
    if (GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0)) op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

/* How much the user may still write to the disk of a folder, and what a file there takes up already.
   All ones when Windows does not say. */
unsigned long long snifang_room(const wchar_t *folder, const wchar_t *part) {
    ULARGE_INTEGER left, has;
    if (!GetDiskFreeSpaceExW(folder, &left, NULL, NULL)) return ~0ull;
    if (!*part) return left.QuadPart;
    SetLastError(0);
    has.LowPart = GetCompressedFileSizeW(part, &has.HighPart);
    return has.LowPart == INVALID_FILE_SIZE && GetLastError() ? left.QuadPart : left.QuadPart + has.QuadPart;
}

/* Gives a file another name, but never takes the place of one that is there: 1 done, 2 taken, 0 failed. */
int snifang_move_new(const wchar_t *from, const wchar_t *to) {
    if (MoveFileExW(from, to, 0)) return 1;
    DWORD e = GetLastError();
    return e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS ? 2 : 0;
}
