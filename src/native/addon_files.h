/* The extension for Chromium browsers, which load it from a folder. Carrying it in the program
   keeps that folder as new as the app. scripts/pack.py takes the list of files from here.
   Needs NAME_CHAR, the type of a file name, and NAME(text), which makes one. */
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

static const struct { const NAME_CHAR *name; const unsigned char *data; unsigned size; } files[] = {
    { NAME("shim.js"), shim_js, sizeof shim_js },
    { NAME("look.js"), look_js, sizeof look_js },
    { NAME("edition.js"), edition_js, sizeof edition_js },
    { NAME("relay.js"), relay_js, sizeof relay_js },
    { NAME("peek.js"), peek_js, sizeof peek_js },
    { NAME("options.html"), options_html, sizeof options_html },
    { NAME("background.js"), background_js, sizeof background_js },
    { NAME("shared-look.js"), shared_look_js, sizeof shared_look_js },
    { NAME("classify.js"), classify_js, sizeof classify_js },
    { NAME("posts.js"), posts_js, sizeof posts_js },
    { NAME("player.js"), player_js, sizeof player_js },
    { NAME("options.js"), options_js, sizeof options_js },
    { NAME("popup.js"), popup_js, sizeof popup_js },
    { NAME("popup.html"), popup_html, sizeof popup_html },
    { NAME("popup.css"), popup_css, sizeof popup_css },
    { NAME("welcome.js"), welcome_js, sizeof welcome_js },
    { NAME("welcome.html"), welcome_html, sizeof welcome_html },
    { NAME("icon16.png"), icon16_png, sizeof icon16_png },
    { NAME("icon32.png"), icon32_png, sizeof icon32_png },
    { NAME("icon48.png"), icon48_png, sizeof icon48_png },
    { NAME("icon128.png"), icon128_png, sizeof icon128_png },
    { NAME("manifest.json"), manifest_json, sizeof manifest_json },
};
