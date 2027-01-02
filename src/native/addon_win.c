#include <windows.h>
#include <string.h>

#define NAME_CHAR wchar_t
#define NAME(text) L##text
#include "addon_files.h"

static int same(const wchar_t *path, const unsigned char *data, DWORD size) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    unsigned char part[4096];
    DWORD at = 0, got = 0;
    int ok = GetFileSize(h, NULL) == size;
    while (ok && at < size) {
        ok = ReadFile(h, part, sizeof part, &got, NULL) && got && !memcmp(part, data + at, got);
        at += got;
    }
    CloseHandle(h);
    return ok;
}

/* Writes a file beside its place and moves it there, so nobody ever reads half of it. The window and
   the browser may do this at the same time, and a browser may be reading, so it takes a few tries. */
static int put(const wchar_t *path, const wchar_t *beside, const unsigned char *data, DWORD size) {
    for (int tries = 0; tries < 40; tries++) {
        if (tries) Sleep(50);
        if (same(path, data, size)) return 1;
        HANDLE h = CreateFileW(beside, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD got = 0;
        BOOL ok = WriteFile(h, data, size, &got, NULL) && got == size;
        CloseHandle(h);
        if (ok && MoveFileExW(beside, path, MOVEFILE_REPLACE_EXISTING)) return 1;
        DeleteFileW(beside);
    }
    return 0;
}

/* Puts the extension in `folder`, which must exist. Only writes what differs. The manifest comes last,
   as it says which version the others are. */
int snifang_write_addon(const wchar_t *folder) {
    for (int last = 0; last < 2; last++) {
        for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
            if (!wcscmp(files[i].name, L"manifest.json") != last) continue;
            wchar_t path[1024], beside[1024];
            if (wcslen(folder) + wcslen(files[i].name) + 32 > 1024) return 0;
            wsprintfW(path, L"%s\\%s", folder, files[i].name);
            wsprintfW(beside, L"%s\\snifang-%lu.tmp", folder, GetCurrentProcessId());
            if (!put(path, beside, files[i].data, files[i].size)) return 0;
        }
    }
    return 1;
}
