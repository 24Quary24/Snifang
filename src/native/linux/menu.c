/* The files that put Snifang in the menu, on the desktop, among the programs that start with the
   session, and among those that open magnet links. */
#include "base.h"
#include <dirent.h>
#include <unistd.h>

enum { LOOK = 0, MAKE = 1, DROP = 2, REPAIR = 3, MENU = 1, DESKTOP = 2, START = 3, LINKS = 4 };

static const unsigned char icon[] = {
#embed "../../../extension/icon128.png"
};

static int home_file(const char *name, const char *usual, const char *rest, char *out, size_t cap) {
    return xdg(name, usual, out, cap - strlen(rest) - 1) && strcat(out, rest) != NULL;
}

/* Tests get a folder of their own, away from the real menu. */
static int place(int which, char *out, size_t cap) {
    static const char *const names[] = { "", "/menu.desktop", "/desktop.desktop", "/start.desktop", "/links.desktop" };
    if (testing()) return app_folder(out, cap - 20) && strcat(out, names[which]) != NULL;
    if (which == MENU) return home_file("XDG_DATA_HOME", ".local/share", "/applications/snifang.desktop", out, cap);
    if (which == LINKS) return home_file("XDG_DATA_HOME", ".local/share", "/applications/snifang-links.desktop", out, cap);
    if (which == START) return home_file("XDG_CONFIG_HOME", ".config", "/autostart/snifang.desktop", out, cap);
    /* The desktop folder has a translated name, which is noted here. */
    char list[PATHS], line[PATHS];
    const char *home = getenv("HOME");
    if (!home || !home_file("XDG_CONFIG_HOME", ".config", "/user-dirs.dirs", list, sizeof list)) return 0;
    snprintf(out, cap, "%s/Desktop", home);
    FILE *f = fopen(list, "re");
    while (f && fgets(line, sizeof line, f)) {
        if (strncmp(line, "XDG_DESKTOP_DIR=\"", 17)) continue;
        char *from = line + 17, *end = strrchr(from, '"');
        if (!end) break;
        *end = 0;
        if (!strncmp(from, "$HOME/", 6)) snprintf(out, cap, "%s/%s", home, from + 6);
        else if (*from == '/') snprintf(out, cap, "%s", from);
        break;
    }
    if (f) fclose(f);
    if (strlen(out) + 20 > cap || access(out, W_OK)) return 0;
    strcat(out, "/snifang.desktop");
    return 1;
}

static int write_icon(char *out, size_t cap) {
    return home_file("XDG_DATA_HOME", ".local/share", "/icons/hicolor/128x128/apps/snifang.png", out, cap) && snifang_put(out, icon, sizeof icon, 0644);
}

static int write_entry(int which, const char *exe, const char *file) {
    char text[PATHS * 4], command[PATHS * 3], picture[PATHS];
    size_t n = 0;
    /* Inside the quotes of a command these need a backslash, which the file itself doubles. */
    command[n++] = '"';
    for (const char *p = exe; *p && n < sizeof command - 8; p++) {
        if (*p == '\n') return 0;
        if (strchr("\"`$", *p)) { command[n++] = '\\'; command[n++] = '\\'; }
        else if (*p == '\\') { command[n++] = '\\'; command[n++] = '\\'; command[n++] = '\\'; }
        else if (*p == '%') command[n++] = '%';
        command[n++] = *p;
    }
    command[n++] = '"'; command[n] = 0;
    if (!write_icon(picture, sizeof picture)) return 0;
    int size = snprintf(text, sizeof text,
        "[Desktop Entry]\nType=Application\nName=Snifang\nGenericName=Download manager\nComment=Downloads files, videos and torrents\nExec=%s%s\nIcon=%s\n"
        "Terminal=false\nCategories=Network;FileTransfer;\nStartupWMClass=Snifang\n%s",
        command, which == START ? " --tray" : which == LINKS ? " %u" : "", picture,
        which == LINKS ? "NoDisplay=true\nMimeType=x-scheme-handler/magnet;application/x-bittorrent;\n" : which == START ? "X-GNOME-Autostart-enabled=true\n" : "");
    return size > 0 && size < (int)sizeof text && snifang_put(file, text, (size_t)size, which == DESKTOP ? 0755 : 0644);
}

/* Whether the program that an entry starts is gone. */
static int lost(const char *file) {
    char line[PATHS * 3], path[PATHS];
    int gone = 0;
    FILE *f = fopen(file, "re");
    while (f && fgets(line, sizeof line, f)) {
        if (strncmp(line, "Exec=\"", 6)) continue;
        size_t n = 0;
        for (char *p = line + 6; *p && *p != '"' && n < sizeof path - 1; p++) {
            while (*p == '\\' && p[1]) { p++; if (*p != '\\') break; if (p[1] != '\\') break; }
            if (*p == '%' && p[1] == '%') p++;
            path[n++] = *p;
        }
        path[n] = 0;
        gone = access(path, X_OK) != 0;
        break;
    }
    if (f) fclose(f);
    return gone;
}

static int entry(int which, int what) {
    char file[PATHS], exe[PATHS];
    if (!place(which, file, sizeof file) || !snifang_exe(exe, sizeof exe)) return 0;
    int there = access(file, F_OK) == 0;
    if (what == LOOK) return there;
    if (what == DROP) return !there || !unlink(file);
    if (what == REPAIR && (!there || !lost(file))) return 0;
    return write_entry(which, exe, file);
}

static void refresh_menu(void) {
    char folder[PATHS];
    if (!testing() && home_file("XDG_DATA_HOME", ".local/share", "/applications", folder, sizeof folder)) snifang_run((char *[]){ "update-desktop-database", "-q", folder, NULL });
}

/* Looks for, makes or removes the entry in the menu (1) or on the desktop (2).
   Repairing points an existing one here if the program it leads to is gone. */
int snifang_shortcut(int where, int what) { return where == MENU || where == DESKTOP ? entry(where, what) : 0; }

/* Starts the program with the session, hidden in the tray, or stops doing so. */
int snifang_autostart(const uint16_t *exe, int on) { (void)exe; return entry(START, on ? MAKE : DROP); }

/* There is no list of installed programs to keep up to date. */
int snifang_note_version(const uint16_t *version) { (void)version; return 0; }

static int links_ours(void) {
    char out[256] = "";
    FILE *f = popen("xdg-mime query default x-scheme-handler/magnet 2>/dev/null", "re");
    if (f) { if (!fgets(out, sizeof out, f)) *out = 0; pclose(f); }
    return !strncmp(out, "snifang-links.desktop", 21);
}

/* Looks (0), sets this up (1), takes it back (2), or corrects it after the program has moved (3).
   Returns 0 when it is not set up, 1 when another program still opens magnet links, and 2 when
   Snifang does. */
int snifang_torrent_links(int what) {
    if (testing()) return 0;
    if (what == REPAIR) return entry(LINKS, REPAIR);
    if (what == DROP) { int ok = entry(LINKS, DROP); refresh_menu(); return ok; }
    if (what == MAKE) {
        if (!entry(LINKS, MAKE)) return 0;
        refresh_menu();
        snifang_run((char *[]){ "xdg-mime", "default", "snifang-links.desktop", "x-scheme-handler/magnet", "application/x-bittorrent", NULL });
    }
    if (!entry(LINKS, LOOK)) return 0;
    return links_ours() ? 2 : 1;
}
