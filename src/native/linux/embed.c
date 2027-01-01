/* The files the program carries: the extension for Chromium browsers and two helpers, one for
   torrents and one that opens archives. `python3 scripts/linux.py` builds the helpers. */
#include "base.h"
#define NAME_CHAR char
#define NAME(text) text
#include "../addon_files.h"

/* Puts the extension in `folder`. Only writes what differs. */
int snifang_write_addon(const uint16_t *folder) {
    char to[PATHS], path[PATHS + 64];
    if (!narrow(folder, to, sizeof to)) return 0;
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        snprintf(path, sizeof path, "%s/%s", to, files[i].name);
        if (!snifang_put(path, files[i].data, files[i].size, 0644)) return 0;
    }
    return 1;
}

#if __has_embed("../../../build/torrent/snifang-torrent") && __has_embed("../../../build/torrent/snifang-unpack")
static const unsigned char torrent[] = {
#embed "../../../build/torrent/snifang-torrent"
};
static const unsigned char unpack[] = {
#embed "../../../build/torrent/snifang-unpack"
};
/* Their licences ask for their text to come along. */
static const unsigned char licenses[] = {
#embed "../../../build/torrent/snifang-helpers-licenses.txt"
};

/* Puts a helper at `path`, and the licences next to it. Its name says which one. */
int snifang_write_helper(const uint16_t *path) {
    char to[PATHS], text[PATHS + 64];
    if (!narrow(path, to, sizeof to - 8) || *to != '/') return 0;
    char *name = strrchr(to, '/') + 1;
    int other = strcmp(name, "snifang-unpack") == 0;
    snprintf(text, sizeof text, "%.*ssnifang-helpers-licenses.txt", (int)(name - to), to);
    return snifang_put(text, licenses, sizeof licenses, 0644) && (other ? snifang_put(to, unpack, sizeof unpack, 0755) : snifang_put(to, torrent, sizeof torrent, 0755));
}
#else
int snifang_write_helper(const uint16_t *path) { (void)path; return -1; }
#endif
