/* What Blood's windows cannot do by themselves: come to the front, change their size, and copy text.
   Finds them as any other program would, over a connection of its own. */
#include "base.h"
#include <poll.h>
#include <pthread.h>
#include <unistd.h>
#include <xcb/xcb.h>

static xcb_connection_t *x;
static xcb_window_t root;
static xcb_atom_t clients, pid, name, utf8, active, clipboard, targets, resources;

static xcb_atom_t atom(xcb_connection_t *c, const char *text) {
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(text), text), NULL);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

static int join(void) {
    if (x && !xcb_connection_has_error(x)) return 1;
    if (x) xcb_disconnect(x);
    int number = 0;
    x = xcb_connect(NULL, &number);
    if (xcb_connection_has_error(x)) { xcb_disconnect(x); x = NULL; return 0; }
    xcb_screen_iterator_t at = xcb_setup_roots_iterator(xcb_get_setup(x));
    while (number-- > 0 && at.rem > 1) xcb_screen_next(&at);
    root = at.data->root;
    clients = atom(x, "_NET_CLIENT_LIST"); pid = atom(x, "_NET_WM_PID"); name = atom(x, "_NET_WM_NAME"); utf8 = atom(x, "UTF8_STRING");
    active = atom(x, "_NET_ACTIVE_WINDOW"); resources = XCB_ATOM_RESOURCE_MANAGER;
    return 1;
}

static xcb_get_property_reply_t *read_property(xcb_window_t w, xcb_atom_t what, uint32_t units) {
    return xcb_get_property_reply(x, xcb_get_property(x, 0, w, what, XCB_ATOM_ANY, 0, units), NULL);
}

/* This program's visible window with that title, or 0. */
static xcb_window_t find(const uint16_t *title) {
    char want[1024];
    xcb_window_t found = 0;
    if (!narrow(title, want, sizeof want) || !join()) return 0;
    xcb_get_property_reply_t *list = read_property(root, clients, 4096);
    if (!list) return 0;
    xcb_window_t *all = xcb_get_property_value(list);
    int count = list->format == 32 ? xcb_get_property_value_length(list) / 4 : 0;
    for (int i = 0; i < count && !found; i++) {
        xcb_get_property_reply_t *p = read_property(all[i], pid, 1), *n = read_property(all[i], name, 256);
        int ours = p && p->format == 32 && xcb_get_property_value_length(p) == 4 && *(uint32_t *)xcb_get_property_value(p) == (uint32_t)getpid();
        size_t len = n ? (size_t)xcb_get_property_value_length(n) : 0;
        if (ours && len == strlen(want) && !memcmp(xcb_get_property_value(n), want, len)) found = all[i];
        free(p); free(n);
    }
    free(list);
    return found;
}

static int activate(xcb_window_t w) {
    /* 2 says that the user asked for it, as a program in the background may otherwise be refused. */
    xcb_client_message_event_t e = { .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = w, .type = active, .data.data32 = { 2, XCB_CURRENT_TIME, 0, 0, 0 } };
    xcb_send_event(x, 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char *)&e);
    return xcb_flush(x) > 0;
}

/* Without X11 nothing can be done about the order of windows. Then the answer is "done", so that
   the program does not ask forever. */
static int on_wayland(void) { return !getenv("DISPLAY") || !*getenv("DISPLAY") || getenv("WAYLAND_DISPLAY"); }

/* Puts this program's window with that title in front. Returns 0 while it is not visible yet. */
int snifang_raise(const uint16_t *title) {
    if (on_wayland()) return 1;
    xcb_window_t w = find(title);
    return w && activate(w);
}

/* Puts it above the others, but leaves the keyboard where it is. */
int snifang_float(const uint16_t *title) {
    if (on_wayland()) return 1;
    xcb_window_t w = find(title);
    if (!w) return 0;
    const uint32_t above = XCB_STACK_MODE_ABOVE;
    xcb_configure_window(x, w, XCB_CONFIG_WINDOW_STACK_MODE, &above);
    return xcb_flush(x) > 0;
}

/* The same scale as Blood uses for its windows. */
static double scale(void) {
    double s = 1;
    const char *set = getenv("GDK_SCALE");
    if (!set || atof(set) <= 0) set = getenv("QT_SCALE_FACTOR");
    if (set && atof(set) > 0) s = atof(set);
    xcb_get_property_reply_t *r = read_property(root, resources, 65536);
    if (r) {
        char *text = strndup(xcb_get_property_value(r), (size_t)xcb_get_property_value_length(r));
        for (char *at = text; at && (at = strstr(at, "Xft.dpi:")); at += 8) if ((at == text || at[-1] == '\n') && atof(at + 8) > 0) s = atof(at + 8) / 96;
        free(text);
        free(r);
    }
    return s < 1 ? 1 : s > 4 ? 4 : s;
}

/* Resizes this program's window with that title. Sizes are for 100% scaling. */
int snifang_resize(const uint16_t *title, int w, int h) {
    if (on_wayland()) return 1;
    xcb_window_t at = find(title);
    if (!at) return 0;
    double s = scale();
    const uint32_t size[] = { (uint32_t)(w * s + 0.5), (uint32_t)(h * s + 0.5) };
    xcb_configure_window(x, at, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
    return xcb_flush(x) > 0;
}

/* The clipboard. In X11 the program that copied something hands it out itself, when asked. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char *copied;

static void *hand_out(void *ready) {
    int number = 0, *ok = ready;
    xcb_connection_t *c = xcb_connect(NULL, &number);
    if (xcb_connection_has_error(c)) { xcb_disconnect(c); *ok = -1; return NULL; }
    xcb_screen_iterator_t s = xcb_setup_roots_iterator(xcb_get_setup(c));
    while (number-- > 0 && s.rem > 1) xcb_screen_next(&s);
    xcb_window_t w = xcb_generate_id(c);
    xcb_create_window(c, 0, w, s.data->root, -1, -1, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, NULL);
    clipboard = atom(c, "CLIPBOARD"); targets = atom(c, "TARGETS");
    xcb_atom_t text = atom(c, "UTF8_STRING"), plain = atom(c, "text/plain;charset=utf-8"), atom_type = XCB_ATOM_ATOM;
    xcb_set_selection_owner(c, w, clipboard, XCB_CURRENT_TIME);
    xcb_get_selection_owner_reply_t *owner = xcb_get_selection_owner_reply(c, xcb_get_selection_owner(c, clipboard), NULL);
    int ours = owner && owner->owner == w;
    free(owner);
    __atomic_store_n(ok, ours ? 1 : -1, __ATOMIC_RELEASE);
    for (xcb_generic_event_t *e; ours && (e = xcb_wait_for_event(c)); free(e)) {
        int type = e->response_type & 0x7f;
        if (type == XCB_SELECTION_CLEAR) { free(e); break; } /* something else was copied */
        if (type != XCB_SELECTION_REQUEST) continue;
        xcb_selection_request_event_t *q = (void *)e;
        xcb_atom_t property = q->property ? q->property : q->target;
        pthread_mutex_lock(&lock);
        if (q->target == targets) {
            const xcb_atom_t offers[] = { targets, text, plain, XCB_ATOM_STRING };
            xcb_change_property(c, XCB_PROP_MODE_REPLACE, q->requestor, property, atom_type, 32, 4, offers);
        } else if (copied && (q->target == text || q->target == plain || q->target == XCB_ATOM_STRING)) xcb_change_property(c, XCB_PROP_MODE_REPLACE, q->requestor, property, q->target, 8, (uint32_t)strlen(copied), copied);
        else property = XCB_ATOM_NONE;
        pthread_mutex_unlock(&lock);
        xcb_selection_notify_event_t done = { .response_type = XCB_SELECTION_NOTIFY, .time = q->time, .requestor = q->requestor, .selection = q->selection, .target = q->target, .property = property };
        xcb_send_event(c, 0, q->requestor, 0, (const char *)&done);
        xcb_flush(c);
    }
    xcb_disconnect(c);
    return NULL;
}

/* Puts text on the clipboard. */
int snifang_copy(const uint16_t *text) {
    size_t units = 0;
    while (text[units]) units++;
    char *fresh = malloc(units * 3 + 1);
    if (!fresh) return 0;
    narrow(text, fresh, units * 3 + 1);
    pthread_mutex_lock(&lock);
    free(copied);
    copied = fresh;
    pthread_mutex_unlock(&lock);
    static int ready; /* one click at a time, from the window's thread */
    pthread_t t;
    __atomic_store_n(&ready, 0, __ATOMIC_RELEASE);
    if (pthread_create(&t, NULL, hand_out, &ready)) return 0;
    pthread_detach(t);
    for (int i = 0; i < 200 && !__atomic_load_n(&ready, __ATOMIC_ACQUIRE); i++) usleep(5000);
    return __atomic_load_n(&ready, __ATOMIC_ACQUIRE) == 1;
}
