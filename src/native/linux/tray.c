/* The icon in the panel, notifications, and bringing the window back. Speaks the protocol that KDE
   started and most panels understand (StatusNotifierItem). GNOME needs an extension for it. */
#include "base.h"
#include <dbus/dbus.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum { OPEN = 1, QUIT = 2, SIDE = 32 };
#define WATCHER "org.kde.StatusNotifierWatcher"
#define ITEM "org.kde.StatusNotifierItem"
#define MENU_FACE "com.canonical.dbusmenu"
#define PROPERTIES "org.freedesktop.DBus.Properties"

/* 32 by 32 dots of alpha, red, green and blue. */
static const unsigned char picture[] = {
#embed "../../../assets/tray.argb"
};
_Static_assert(sizeof picture == SIDE * SIDE * 4, "the picture has the wrong size");

static atomic_int asked; /* what the user wants, until the window picks it up */
static atomic_int there, stop;
static atomic_uint last_note;
static DBusConnection *bus;
static char own_name[64];
static int ear = -1;

static void text_of(DBusMessageIter *to, const char *text) { dbus_message_iter_append_basic(to, DBUS_TYPE_STRING, &text); }

static void boxed(DBusMessageIter *to, int type, const void *value) {
    char kind[2] = { (char)type, 0 };
    DBusMessageIter v;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, kind, &v);
    dbus_message_iter_append_basic(&v, type, value);
    dbus_message_iter_close_container(to, &v);
}

static void pair(DBusMessageIter *dict, const char *key, int type, const void *value) {
    DBusMessageIter e;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
    text_of(&e, key);
    boxed(&e, type, value);
    dbus_message_iter_close_container(dict, &e);
}

static void pixels(DBusMessageIter *to, int some) {
    DBusMessageIter v, list, one, bytes;
    const unsigned char *data = picture;
    int side = SIDE;
    dbus_message_iter_open_container(to, DBUS_TYPE_VARIANT, "a(iiay)", &v);
    dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "(iiay)", &list);
    if (some) {
        dbus_message_iter_open_container(&list, DBUS_TYPE_STRUCT, NULL, &one);
        dbus_message_iter_append_basic(&one, DBUS_TYPE_INT32, &side);
        dbus_message_iter_append_basic(&one, DBUS_TYPE_INT32, &side);
        dbus_message_iter_open_container(&one, DBUS_TYPE_ARRAY, "y", &bytes);
        dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &data, sizeof picture);
        dbus_message_iter_close_container(&one, &bytes);
        dbus_message_iter_close_container(&list, &one);
    }
    dbus_message_iter_close_container(&v, &list);
    dbus_message_iter_close_container(to, &v);
}

/* Each of these returns 0 when there is no such property. */
static int item_value(DBusMessageIter *to, const char *name) {
    static const char *const texts[][2] = { { "Category", "ApplicationStatus" }, { "Id", "snifang" }, { "Title", "Snifang" }, { "Status", "Active" }, { "IconName", "" }, { "OverlayIconName", "" }, { "AttentionIconName", "" } };
    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) if (!strcmp(name, texts[i][0])) { boxed(to, DBUS_TYPE_STRING, &texts[i][1]); return 1; }
    dbus_bool_t no = FALSE;
    const char *menu = "/MenuBar";
    if (!strcmp(name, "ItemIsMenu")) boxed(to, DBUS_TYPE_BOOLEAN, &no);
    else if (!strcmp(name, "Menu")) boxed(to, DBUS_TYPE_OBJECT_PATH, &menu);
    else if (!strcmp(name, "IconPixmap")) pixels(to, 1);
    else return 0;
    return 1;
}

static int menu_value(DBusMessageIter *to, const char *name) {
    unsigned version = 3;
    const char *way = "ltr", *status = "normal";
    if (!strcmp(name, "Version")) boxed(to, DBUS_TYPE_UINT32, &version);
    else if (!strcmp(name, "TextDirection")) boxed(to, DBUS_TYPE_STRING, &way);
    else if (!strcmp(name, "Status")) boxed(to, DBUS_TYPE_STRING, &status);
    else return 0;
    return 1;
}

static void entry_values(DBusMessageIter *to, int id) {
    DBusMessageIter dict;
    const char *label = id == OPEN ? "Open Snifang" : "Quit", *kind = "submenu", *line = "separator";
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (id == 0) pair(&dict, "children-display", DBUS_TYPE_STRING, &kind);
    else if (id == 3) pair(&dict, "type", DBUS_TYPE_STRING, &line);
    else pair(&dict, "label", DBUS_TYPE_STRING, &label);
    dbus_message_iter_close_container(to, &dict);
}

static void entry_in(DBusMessageIter *to, int id, int deep) {
    static const int order[] = { OPEN, 3, QUIT };
    DBusMessageIter s, children;
    dbus_message_iter_open_container(to, DBUS_TYPE_STRUCT, NULL, &s);
    dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &id);
    entry_values(&s, id);
    dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "v", &children);
    for (int i = 0; id == 0 && deep && i < 3; i++) {
        DBusMessageIter v;
        dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
        entry_in(&v, order[i], 0);
        dbus_message_iter_close_container(&children, &v);
    }
    dbus_message_iter_close_container(&s, &children);
    dbus_message_iter_close_container(to, &s);
}

static void picked(int id) { if (id == OPEN || id == QUIT) atomic_store(&asked, id); }

static DBusMessage *menu_call(DBusMessage *m, const char *what) {
    DBusMessage *r = dbus_message_new_method_return(m);
    DBusMessageIter in, out, list;
    if (!r) return NULL;
    int some = dbus_message_iter_init(m, &in);
    dbus_message_iter_init_append(r, &out);
    if (!strcmp(what, "GetLayout")) {
        int id = 0;
        unsigned revision = 1;
        if (some && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32) dbus_message_iter_get_basic(&in, &id);
        dbus_message_iter_append_basic(&out, DBUS_TYPE_UINT32, &revision);
        entry_in(&out, id >= 0 && id <= 3 ? id : 0, 1);
    } else if (!strcmp(what, "GetGroupProperties")) {
        dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "(ia{sv})", &list);
        for (int id = 0; id <= 3; id++) {
            DBusMessageIter s;
            dbus_message_iter_open_container(&list, DBUS_TYPE_STRUCT, NULL, &s);
            dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &id);
            entry_values(&s, id);
            dbus_message_iter_close_container(&list, &s);
        }
        dbus_message_iter_close_container(&out, &list);
    } else if (!strcmp(what, "Event")) {
        int id = 0;
        const char *kind = "";
        if (some && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&in, &id);
            if (dbus_message_iter_next(&in) && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&in, &kind);
        }
        if (!strcmp(kind, "clicked")) picked(id);
    } else if (!strcmp(what, "EventGroup") || !strcmp(what, "AboutToShowGroup")) {
        if (some && *what == 'E' && dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&in, &list);
            for (; dbus_message_iter_get_arg_type(&list) == DBUS_TYPE_STRUCT; dbus_message_iter_next(&list)) {
                DBusMessageIter s;
                int id = 0;
                const char *kind = "";
                dbus_message_iter_recurse(&list, &s);
                if (dbus_message_iter_get_arg_type(&s) == DBUS_TYPE_INT32) dbus_message_iter_get_basic(&s, &id);
                if (dbus_message_iter_next(&s) && dbus_message_iter_get_arg_type(&s) == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&s, &kind);
                if (!strcmp(kind, "clicked")) picked(id);
            }
        }
        for (int i = *what == 'E'; i < 2; i++) { dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &list); dbus_message_iter_close_container(&out, &list); }
    } else if (!strcmp(what, "AboutToShow")) {
        dbus_bool_t no = FALSE;
        dbus_message_iter_append_basic(&out, DBUS_TYPE_BOOLEAN, &no);
    } else { dbus_message_unref(r); return dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_METHOD, what); }
    return r;
}

static DBusMessage *property_call(DBusMessage *m, const char *what) {
    static const char *const item[] = { "Category", "Id", "Title", "Status", "IconName", "OverlayIconName", "AttentionIconName", "ItemIsMenu", "Menu", "IconPixmap" }, *const menu[] = { "Version", "TextDirection", "Status" };
    const char *face = "", *name = "";
    DBusMessageIter out, dict;
    dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &face, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
    DBusMessage *r = dbus_message_new_method_return(m);
    if (!r) return NULL;
    dbus_message_iter_init_append(r, &out);
    if (!strcmp(what, "Get")) {
        if (!strcmp(face, MENU_FACE) ? menu_value(&out, name) : item_value(&out, name)) return r;
        dbus_message_unref(r);
        return dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_PROPERTY, name);
    }
    if (!strcmp(what, "GetAll")) {
        int of_menu = strcmp(dbus_message_get_path(m), "/MenuBar") == 0;
        size_t count = of_menu ? sizeof menu / sizeof *menu : sizeof item / sizeof *item;
        dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &dict);
        for (size_t i = 0; i < count; i++) {
            DBusMessageIter e;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
            text_of(&e, of_menu ? menu[i] : item[i]);
            if (of_menu) menu_value(&e, menu[i]); else item_value(&e, item[i]);
            dbus_message_iter_close_container(&dict, &e);
        }
        dbus_message_iter_close_container(&out, &dict);
    }
    return r;
}

static const char about_item[] = "<node><interface name=\"" ITEM "\"><property name=\"Category\" type=\"s\" access=\"read\"/><property name=\"Id\" type=\"s\" access=\"read\"/>"
    "<property name=\"Title\" type=\"s\" access=\"read\"/><property name=\"Status\" type=\"s\" access=\"read\"/><property name=\"IconName\" type=\"s\" access=\"read\"/>"
    "<property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/><property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/><property name=\"Menu\" type=\"o\" access=\"read\"/>"
    "<method name=\"Activate\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/></method><method name=\"SecondaryActivate\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/></method>"
    "</interface></node>";
static const char about_menu[] = "<node><interface name=\"" MENU_FACE "\"><property name=\"Version\" type=\"u\" access=\"read\"/><property name=\"Status\" type=\"s\" access=\"read\"/>"
    "<method name=\"GetLayout\"><arg type=\"i\" direction=\"in\"/><arg type=\"i\" direction=\"in\"/><arg type=\"as\" direction=\"in\"/><arg type=\"u\" direction=\"out\"/><arg type=\"(ia{sv}av)\" direction=\"out\"/></method>"
    "<method name=\"GetGroupProperties\"><arg type=\"ai\" direction=\"in\"/><arg type=\"as\" direction=\"in\"/><arg type=\"a(ia{sv})\" direction=\"out\"/></method>"
    "<method name=\"Event\"><arg type=\"i\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/><arg type=\"v\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/></method>"
    "<method name=\"AboutToShow\"><arg type=\"i\" direction=\"in\"/><arg type=\"b\" direction=\"out\"/></method></interface></node>";

static DBusHandlerResult answer(DBusConnection *c, DBusMessage *m, void *unused) {
    (void)unused;
    const char *face = dbus_message_get_interface(m), *what = dbus_message_get_member(m), *path = dbus_message_get_path(m);
    if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL || !what || !path) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    int of_menu = strcmp(path, "/MenuBar") == 0;
    DBusMessage *r;
    if (!strcmp(what, "Introspect")) {
        const char *about = of_menu ? about_menu : about_item;
        if ((r = dbus_message_new_method_return(m))) dbus_message_append_args(r, DBUS_TYPE_STRING, &about, DBUS_TYPE_INVALID);
    } else if (face && !strcmp(face, PROPERTIES)) r = property_call(m, what);
    else if (of_menu) r = menu_call(m, what);
    else {
        if (!strcmp(what, "Activate") || !strcmp(what, "SecondaryActivate")) picked(OPEN);
        r = dbus_message_new_method_return(m);
    }
    if (r) { dbus_connection_send(c, r, NULL); dbus_message_unref(r); }
    return DBUS_HANDLER_RESULT_HANDLED;
}

/* Tells the panel about the icon. */
static int show_up(void) {
    DBusError e = DBUS_ERROR_INIT;
    const char *name = own_name;
    DBusMessage *m = dbus_message_new_method_call(WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem");
    if (!m) return 0;
    dbus_message_append_args(m, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
    DBusMessage *r = dbus_connection_send_with_reply_and_block(bus, m, 2000, &e);
    dbus_message_unref(m);
    dbus_error_free(&e);
    if (r) dbus_message_unref(r);
    return r != NULL;
}

static DBusHandlerResult hear(DBusConnection *c, DBusMessage *m, void *unused) {
    (void)c; (void)unused;
    if (dbus_message_is_signal(m, "org.freedesktop.Notifications", "ActionInvoked")) {
        unsigned id = 0;
        if (dbus_message_get_args(m, NULL, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID) && id && id == atomic_load(&last_note)) atomic_store(&asked, OPEN);
    }
    if (dbus_message_is_signal(m, DBUS_INTERFACE_DBUS, "NameOwnerChanged")) {
        const char *name = "", *old = "", *fresh = "";
        /* The panel restarted, or the session has one only now. */
        if (dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old, DBUS_TYPE_STRING, &fresh, DBUS_TYPE_INVALID) && !strcmp(name, WATCHER) && *fresh) atomic_store(&there, 2);
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static void *serve(void *unused) {
    (void)unused;
    while (!atomic_load(&stop) && dbus_connection_read_write_dispatch(bus, 200))
        if (atomic_load(&there) == 2) atomic_store(&there, show_up());
    return NULL;
}

/* A second copy of the program knocks here. */
static int knock_address(struct sockaddr_un *a) {
    char folder[PATHS];
    *a = (struct sockaddr_un){ .sun_family = AF_UNIX };
    return app_folder(folder, sizeof folder) && snprintf(a->sun_path, sizeof a->sun_path, "%s/open.socket", folder) < (int)sizeof a->sun_path;
}

static int started_hidden(void) {
    char text[512];
    FILE *f = fopen("/proc/self/cmdline", "re");
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    if (f) fclose(f);
    text[n] = 0;
    return n && memmem(text, n, "--tray", 6) != NULL;
}

/* Shows the icon. Returns 1 when there is one, so the window can safely be hidden. */
int snifang_tray_start(void) {
    struct sockaddr_un a;
    if (testing()) return 1;
    if (knock_address(&a) && (ear = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) >= 0) {
        unlink(a.sun_path);
        if (bind(ear, (struct sockaddr *)&a, sizeof a)) { close(ear); ear = -1; }
    }
    DBusError e = DBUS_ERROR_INIT;
    dbus_threads_init_default();
    bus = dbus_bus_get_private(DBUS_BUS_SESSION, &e);
    dbus_error_free(&e);
    if (!bus) return 0;
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    snprintf(own_name, sizeof own_name, ITEM "-%d-1", (int)getpid());
    dbus_bus_request_name(bus, own_name, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL);
    static const DBusObjectPathVTable table = { .message_function = answer };
    dbus_connection_register_object_path(bus, "/StatusNotifierItem", &table, NULL);
    dbus_connection_register_object_path(bus, "/MenuBar", &table, NULL);
    dbus_connection_add_filter(bus, hear, NULL, NULL);
    dbus_bus_add_match(bus, "type='signal',interface='org.freedesktop.Notifications',member='ActionInvoked'", NULL);
    dbus_bus_add_match(bus, "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='" WATCHER "'", NULL);
    /* At the start of a session the panel may take a moment. */
    int shown = show_up();
    for (int i = 0; !shown && started_hidden() && i < 20; i++) { usleep(500000); shown = show_up(); }
    atomic_store(&there, shown);
    pthread_t t;
    if (pthread_create(&t, NULL, serve, NULL)) return 0;
    pthread_detach(t);
    return shown;
}

void snifang_tray_stop(void) {
    struct sockaddr_un a;
    atomic_store(&stop, 1);
    if (ear >= 0) { close(ear); ear = -1; if (knock_address(&a)) unlink(a.sun_path); }
}

static void note_sent(DBusPendingCall *p, void *unused) {
    (void)unused;
    DBusMessage *r = dbus_pending_call_steal_reply(p);
    unsigned id = 0;
    if (r && dbus_message_get_args(r, NULL, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID)) atomic_store(&last_note, id);
    if (r) dbus_message_unref(r);
    dbus_pending_call_unref(p);
}

/* Shows a notification. A click on it opens the window. */
int snifang_notify(const uint16_t *title, const uint16_t *text) {
    char head[256], body[1024];
    if (!bus || testing() || !narrow(title, head, sizeof head) || !narrow(text, body, sizeof body)) return 0;
    DBusMessage *m = dbus_message_new_method_call("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify");
    if (!m) return 0;
    /* "&" and "<" have a meaning in the text of a notification. */
    char safe[sizeof body * 5];
    size_t n = 0;
    for (const char *p = body; *p; p++) {
        const char *with = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : NULL;
        if (with) n += (size_t)sprintf(safe + n, "%s", with); else safe[n++] = *p;
    }
    safe[n] = 0;
    const char *app = "Snifang", *icon = "snifang", *h = head, *b = safe, *actions[] = { "default", "Open" }, **list = actions;
    unsigned old = 0;
    int wait = -1;
    DBusMessageIter i, dict;
    dbus_message_append_args(m, DBUS_TYPE_STRING, &app, DBUS_TYPE_UINT32, &old, DBUS_TYPE_STRING, &icon, DBUS_TYPE_STRING, &h, DBUS_TYPE_STRING, &b, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &list, 2, DBUS_TYPE_INVALID);
    dbus_message_iter_init_append(m, &i);
    dbus_message_iter_open_container(&i, DBUS_TYPE_ARRAY, "{sv}", &dict);
    dbus_message_iter_close_container(&i, &dict);
    dbus_message_iter_append_basic(&i, DBUS_TYPE_INT32, &wait);
    DBusPendingCall *p = NULL;
    int ok = dbus_connection_send_with_reply(bus, m, &p, 5000) && p;
    if (ok && !dbus_pending_call_set_notify(p, note_sent, NULL, NULL)) ok = 0;
    dbus_message_unref(m);
    return ok;
}

/* What was picked since the last call: 0 nothing, 1 open, 2 quit. */
int snifang_tray_asked(void) {
    char c;
    while (ear >= 0 && recv(ear, &c, 1, 0) >= 0) atomic_store(&asked, OPEN);
    return atomic_exchange(&asked, 0);
}

/* Asks the copy that is already running to show its window. */
int snifang_call_first(void) {
    struct sockaddr_un a;
    if (testing() || !knock_address(&a)) return 0;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return 0;
    int ok = sendto(s, "o", 1, 0, (struct sockaddr *)&a, sizeof a) == 1;
    close(s);
    return ok;
}
