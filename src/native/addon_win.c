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

/* Puts the extension in `folder`, which must exist. Only writes what differs. */
int snifang_write_addon(const wchar_t *folder) {
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        wchar_t path[1024];
        if (wcslen(folder) + wcslen(files[i].name) + 2 > 1024) return 0;
        wcscpy(path, folder);
        wcscat(path, L"\\");
        wcscat(path, files[i].name);
        if (same(path, files[i].data, files[i].size)) continue;
        HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) return 0;
        DWORD got = 0;
        BOOL ok = WriteFile(h, files[i].data, files[i].size, &got, NULL) && got == files[i].size;
        CloseHandle(h);
        if (!ok) return 0;
    }
    return 1;
}
