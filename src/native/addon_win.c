#include <windows.h>
#include <string.h>

/* The extension for Chromium browsers, which load it from a folder. Carrying it in the program
   keeps that folder as new as the app. scripts/pack.py takes the list of files from here. */
#pragma clang diagnostic ignored "-Wc23-extensions"

static const unsigned char shim_js[] = {
#embed "../../extension-chromium/shim.js"
};
static const unsigned char look_js[] = {
#embed "../../extension-chromium/look.js"
};
static const unsigned char edition_js[] = {
#embed "../../extension-chromium/edition.js"
};
static const unsigned char relay_js[] = {
#embed "../../extension-chromium/relay.js"
};
static const unsigned char peek_js[] = {
#embed "../../extension-chromium/peek.js"
};
static const unsigned char options_html[] = {
#embed "../../extension-chromium/options.html"
};
static const unsigned char background_js[] = {
#embed "../../extension-chromium/background.js"
};
static const unsigned char shared_look_js[] = {
#embed "../../extension/look.js"
};
static const unsigned char classify_js[] = {
#embed "../../extension/classify.js"
};
static const unsigned char posts_js[] = {
#embed "../../extension/posts.js"
};
static const unsigned char player_js[] = {
#embed "../../extension/player.js"
};
static const unsigned char options_js[] = {
#embed "../../extension/options.js"
};
static const unsigned char popup_js[] = {
#embed "../../extension/popup.js"
};
static const unsigned char popup_html[] = {
#embed "../../extension/popup.html"
};
static const unsigned char popup_css[] = {
#embed "../../extension/popup.css"
};
static const unsigned char welcome_js[] = {
#embed "../../extension/welcome.js"
};
static const unsigned char welcome_html[] = {
#embed "../../extension/welcome.html"
};
static const unsigned char icon16_png[] = {
#embed "../../extension/icon16.png"
};
static const unsigned char icon32_png[] = {
#embed "../../extension/icon32.png"
};
static const unsigned char icon48_png[] = {
#embed "../../extension/icon48.png"
};
static const unsigned char icon128_png[] = {
#embed "../../extension/icon128.png"
};
static const unsigned char manifest_json[] = {
#embed "../../extension-chromium/manifest.json"
};

static const struct { const wchar_t *name; const unsigned char *data; DWORD size; } files[] = {
    { L"shim.js", shim_js, sizeof shim_js },
    { L"look.js", look_js, sizeof look_js },
    { L"edition.js", edition_js, sizeof edition_js },
    { L"relay.js", relay_js, sizeof relay_js },
    { L"peek.js", peek_js, sizeof peek_js },
    { L"options.html", options_html, sizeof options_html },
    { L"background.js", background_js, sizeof background_js },
    { L"shared-look.js", shared_look_js, sizeof shared_look_js },
    { L"classify.js", classify_js, sizeof classify_js },
    { L"posts.js", posts_js, sizeof posts_js },
    { L"player.js", player_js, sizeof player_js },
    { L"options.js", options_js, sizeof options_js },
    { L"popup.js", popup_js, sizeof popup_js },
    { L"popup.html", popup_html, sizeof popup_html },
    { L"popup.css", popup_css, sizeof popup_css },
    { L"welcome.js", welcome_js, sizeof welcome_js },
    { L"welcome.html", welcome_html, sizeof welcome_html },
    { L"icon16.png", icon16_png, sizeof icon16_png },
    { L"icon32.png", icon32_png, sizeof icon32_png },
    { L"icon48.png", icon48_png, sizeof icon48_png },
    { L"icon128.png", icon128_png, sizeof icon128_png },
    { L"manifest.json", manifest_json, sizeof manifest_json },
};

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
