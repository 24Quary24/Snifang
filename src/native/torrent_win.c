#include <windows.h>
#include <string.h>
#include <wchar.h>

/* The program that downloads torrents, src/torrent, which Snifang carries so that there is nothing
   more to install. `python scripts/torrent.py` builds it. Without it, Snifang has no torrents. */
#pragma clang diagnostic ignored "-Wc23-extensions"

#if __has_embed("../../build/torrent/snifang-torrent.exe")
static const unsigned char helper[] = {
#embed "../../build/torrent/snifang-torrent.exe"
};
/* The licences of libtorrent, Boost and OpenSSL ask for their text to come along. */
static const unsigned char licenses[] = {
#embed "../../build/torrent/snifang-torrent-licenses.txt"
};

/* Puts a file at `path`, unless the same one is there. */
static int put_file(const wchar_t *path, const unsigned char *data, DWORD length) {
    DWORD got = 0, size = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        unsigned char part[65536];
        int same = GetFileSize(h, NULL) == length;
        for (DWORD at = 0; same && at < length; at += got)
            same = ReadFile(h, part, sizeof part, &got, NULL) && got && !memcmp(part, data + at, got);
        CloseHandle(h);
        if (same) return 1;
    }
    /* One that is just ending still blocks its file. */
    for (int i = 0; i < 25; i++) {
        h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) break;
        Sleep(200);
    }
    if (h == INVALID_HANDLE_VALUE) return 0;
    int ok = WriteFile(h, data, length, &size, NULL) && size == length;
    CloseHandle(h);
    if (!ok) DeleteFileW(path);
    return ok;
}

/* Puts the helper at `path`, and the licences next to it. */
int snifang_write_helper(const wchar_t *path) {
    wchar_t text[MAX_PATH + 16];
    size_t n = wcslen(path);
    if (n < 4 || n >= MAX_PATH) return 0;
    swprintf(text, MAX_PATH + 16, L"%.*ls-licenses.txt", (int)(n - 4), path);
    return put_file(text, licenses, sizeof licenses) && put_file(path, helper, sizeof helper);
}
#else
int snifang_write_helper(const wchar_t *path) { (void)path; return -1; }
#endif
