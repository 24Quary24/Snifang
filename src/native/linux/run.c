/* Starting programs, what happens after a crash, and what the desktop is told about Snifang. */
#include "base.h"
#include <arpa/inet.h>
#include <dbus/dbus.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

enum { LOOK = 0, MAKE = 1, DROP = 2, REPAIR = 3, MENU = 1 };
extern char **environ;

int snifang_exe(char *out, size_t cap) {
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n <= 0 || (size_t)n >= cap - 1) return 0;
    out[n] = 0;
    /* After an update the running file has another name. */
    static const char *const ends[] = { " (deleted)", ".old", ".gone" };
    for (int i = 0; i < 3; i++) { size_t k = strlen(ends[i]); if ((size_t)n > k && !strcmp(out + n - k, ends[i])) { n -= (ssize_t)k; out[n] = 0; } }
    return 1;
}

/* Other programs get the desktop as it really is, not as `snifang_prepare` arranged it for us. */
static void restore_desktop(void) {
    const char *was = getenv("SNIFANG_WAYLAND_DISPLAY");
    if (was) { setenv("WAYLAND_DISPLAY", was, 1); unsetenv("SNIFANG_WAYLAND_DISPLAY"); }
}

static void close_others(int keep) {
    if (keep > 3) { syscall(SYS_close_range, 3u, (unsigned)keep - 1, 0u); syscall(SYS_close_range, (unsigned)keep + 1, ~0u, 0u); }
    else if (keep == 3) syscall(SYS_close_range, 4u, ~0u, 0u);
    else syscall(SYS_close_range, 3u, ~0u, 0u);
}

static void fresh_signals(void) {
    sigset_t none;
    sigemptyset(&none);
    for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
    sigprocmask(SIG_SETMASK, &none, NULL);
}

static int launch(char *const args[], int keep) {
    int told[2];
    char error = 0;
    if (pipe2(told, O_CLOEXEC)) return 0;
    pid_t first = fork();
    if (first == 0) {
        setsid();
        if (fork() != 0) _Exit(0); /* the second one belongs to nobody, so it outlives the browser */
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
        int out = told[1];
        if (keep >= 0) { /* lands on 3, and the note of failure on 4 */
            int a = fcntl(keep, F_DUPFD, 10), b = fcntl(out, F_DUPFD_CLOEXEC, 10);
            dup2(a, 3); dup3(b, 4, O_CLOEXEC); out = 4;
            syscall(SYS_close_range, 5u, ~0u, 0u);
        }
        else { int b = fcntl(out, F_DUPFD_CLOEXEC, 10); dup3(b, 3, O_CLOEXEC); out = 3; close_others(3); }
        fresh_signals();
        restore_desktop();
        execvp(args[0], args);
        ssize_t n = write(out, "x", 1);
        (void)n;
        _Exit(127);
    }
    close(told[1]);
    if (first > 0) waitpid(first, NULL, 0);
    ssize_t n = first > 0 ? read(told[0], &error, 1) : 1;
    close(told[0]);
    return n == 0;
}

int snifang_detach(char *const args[]) { return launch(args, -1); }

int snifang_run(char *const args[]) {
    pid_t p = fork();
    if (p < 0) return -1;
    if (p == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
        close_others(-1);
        fresh_signals();
        restore_desktop();
        execvp(args[0], args);
        _Exit(127);
    }
    int status = 0;
    while (waitpid(p, &status, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* The program beside this one learns through a pipe how this one ended. It hears nothing when
   somebody killed it, which is not a crash either. */
static int ending_to = -1;
static pid_t self;

static void tell_end(int code) {
    unsigned char c = (unsigned char)code;
    if (ending_to >= 0 && getpid() == self) { ssize_t n = write(ending_to, &c, 1); (void)n; }
}

static void at_exit(int code, void *unused) { (void)unused; tell_end(code); }

/* Blood ends this way after a failed check. This one is used instead of the C library's. */
__attribute__((noreturn)) void _exit(int code) {
    if (code == 101) tell_end(code);
    for (;;) syscall(SYS_exit_group, code);
}

static void on_signal(int s) {
    tell_end(s == SIGTERM || s == SIGINT || s == SIGHUP ? 0 : 3);
    signal(s, SIG_DFL);
    raise(s);
}

/* Starts another copy of this program. */
int snifang_run_self(const uint16_t *args) {
    char exe[PATHS], text[1024], *list[16] = { exe };
    int n = 1, ends[2];
    if (!snifang_exe(exe, sizeof exe) || !narrow(args, text, sizeof text)) return 0;
    for (char *more, *p = strtok_r(text, " ", &more); p && n < 15; p = strtok_r(NULL, " ", &more)) list[n++] = p;
    if (n < 2 || strcmp(list[1], "--watch")) return launch(list, -1);
    if (pipe2(ends, O_CLOEXEC)) return 0;
    int ok = launch(list, ends[0]);
    close(ends[0]);
    if (!ok) { close(ends[1]); return 0; }
    self = getpid();
    ending_to = ends[1];
    on_exit(at_exit, NULL);
    struct sigaction a = { .sa_handler = on_signal, .sa_flags = SA_RESETHAND };
    static const int all[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTERM, SIGINT, SIGHUP };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) sigaction(all[i], &a, NULL);
    return 1;
}

unsigned snifang_own_id(void) { return (unsigned)getpid(); }

/* Waits for the program that started this one to end. Returns its exit code, or 0 without one. */
unsigned snifang_wait_exit(unsigned id) {
    unsigned char code = 0;
    struct stat s;
    (void)id;
    if (fstat(3, &s) || !S_ISFIFO(s.st_mode)) return 0;
    for (;;) {
        unsigned char c;
        ssize_t n = read(3, &c, 1);
        if (n == 1) { code = c; continue; }
        if (n < 0 && errno == EINTR) continue;
        return code;
    }
}

static DBusMessage *ask(DBusBusType bus, const char *to, const char *path, const char *face, const char *what, int first, ...) {
    DBusError e = DBUS_ERROR_INIT;
    DBusConnection *c = dbus_bus_get(bus, &e);
    dbus_error_free(&e);
    if (!c) return NULL;
    dbus_connection_set_exit_on_disconnect(c, FALSE);
    DBusMessage *m = dbus_message_new_method_call(to, path, face, what), *answer = NULL;
    va_list more;
    va_start(more, first);
    if (m && dbus_message_append_args_valist(m, first, more)) answer = dbus_connection_send_with_reply_and_block(c, m, 3000, &e);
    va_end(more);
    if (m) dbus_message_unref(m);
    dbus_error_free(&e);
    return answer;
}

/* Keeps the computer from falling asleep by itself while there is work. */
int snifang_awake(int on) {
    static int inhibitor = -1;
    static unsigned gnome, other;
    const char *who = "Snifang", *why = "Downloading", *what = "idle", *how = "block";
    DBusMessage *m;
    if (testing()) return 1;
    if (on && inhibitor < 0 && !gnome && !other) {
        unsigned window = 0, flags = 4;
        if ((m = ask(DBUS_BUS_SESSION, "org.gnome.SessionManager", "/org/gnome/SessionManager", "org.gnome.SessionManager", "Inhibit",
                     DBUS_TYPE_STRING, &who, DBUS_TYPE_UINT32, &window, DBUS_TYPE_STRING, &why, DBUS_TYPE_UINT32, &flags, DBUS_TYPE_INVALID))) {
            dbus_message_get_args(m, NULL, DBUS_TYPE_UINT32, &gnome, DBUS_TYPE_INVALID); dbus_message_unref(m);
        } else if ((m = ask(DBUS_BUS_SESSION, "org.freedesktop.PowerManagement", "/org/freedesktop/PowerManagement/Inhibit", "org.freedesktop.PowerManagement.Inhibit", "Inhibit",
                            DBUS_TYPE_STRING, &who, DBUS_TYPE_STRING, &why, DBUS_TYPE_INVALID))) {
            dbus_message_get_args(m, NULL, DBUS_TYPE_UINT32, &other, DBUS_TYPE_INVALID); dbus_message_unref(m);
        }
        if ((m = ask(DBUS_BUS_SYSTEM, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "Inhibit",
                     DBUS_TYPE_STRING, &what, DBUS_TYPE_STRING, &who, DBUS_TYPE_STRING, &why, DBUS_TYPE_STRING, &how, DBUS_TYPE_INVALID))) {
            dbus_message_get_args(m, NULL, DBUS_TYPE_UNIX_FD, &inhibitor, DBUS_TYPE_INVALID); dbus_message_unref(m);
            if (inhibitor >= 0) fcntl(inhibitor, F_SETFD, FD_CLOEXEC);
        }
        return inhibitor >= 0 || gnome || other;
    }
    if (!on) {
        if (inhibitor >= 0) close(inhibitor);
        if (gnome && (m = ask(DBUS_BUS_SESSION, "org.gnome.SessionManager", "/org/gnome/SessionManager", "org.gnome.SessionManager", "Uninhibit", DBUS_TYPE_UINT32, &gnome, DBUS_TYPE_INVALID))) dbus_message_unref(m);
        if (other && (m = ask(DBUS_BUS_SESSION, "org.freedesktop.PowerManagement", "/org/freedesktop/PowerManagement/Inhibit", "org.freedesktop.PowerManagement.Inhibit", "UnInhibit", DBUS_TYPE_UINT32, &other, DBUS_TYPE_INVALID))) dbus_message_unref(m);
        inhibitor = -1; gnome = other = 0;
    }
    return 1;
}

/* Puts the computer to sleep (1) or shuts it down (2), if the system lets this user do so. */
int snifang_power(int how) {
    if (testing()) return 0;
    dbus_bool_t may_ask = TRUE;
    DBusMessage *m = ask(DBUS_BUS_SYSTEM, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", how == 1 ? "Suspend" : "PowerOff",
                         DBUS_TYPE_BOOLEAN, &may_ask, DBUS_TYPE_INVALID);
    if (m) dbus_message_unref(m);
    return m != NULL;
}

/* Shows a file in its folder. Most file managers understand the first way. */
static int reveal(const char *path) {
    char link[PATHS * 3 + 8] = "file://", folder[PATHS];
    size_t n = 7;
    struct stat s;
    if (*path != '/' || lstat(path, &s)) return 0;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/-_.~", *p)) link[n++] = (char)*p;
        else n += (size_t)sprintf(link + n, "%%%02X", *p);
    }
    link[n] = 0;
    const char *list[] = { link }, **links = list, *id = "";
    DBusMessage *m = ask(DBUS_BUS_SESSION, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems",
                         DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &links, 1, DBUS_TYPE_STRING, &id, DBUS_TYPE_INVALID);
    if (m) { dbus_message_unref(m); return 1; }
    snprintf(folder, sizeof folder, "%s", path);
    if (!S_ISDIR(s.st_mode)) { char *end = strrchr(folder, '/'); end[end == folder] = 0; }
    return snifang_detach((char *[]){ "xdg-open", folder, NULL });
}

/* Opens a file or link as a double click would, or this program with arguments. "--show" as the
   argument shows the file in its folder. */
int snifang_open(const uint16_t *name, const uint16_t *more) {
    char path[PATHS], args[256], exe[PATHS], note[PATHS];
    struct stat s;
    if (!narrow(name, path, sizeof path) || !narrow(more, args, sizeof args)) return 0;
    int web = !strncmp(path, "https://", 8);
    /* Tests must not open the browser. They look for this file instead. */
    if (testing() && web) return app_folder(note, sizeof note - 16) && snifang_put(strcat(note, "/opened.txt"), path, strlen(path), 0644);
    if (!strcmp(args, "--show")) return !testing() && reveal(path);
    if (snifang_exe(exe, sizeof exe) && !strcmp(exe, path)) return snifang_detach((char *[]){ path, *args ? args : NULL, NULL });
    if (!web && (*path != '/' || stat(path, &s))) return 0;
    return !testing() && snifang_detach((char *[]){ "xdg-open", path, NULL });
}

/* The names of the connected network adapters, one per line. */
unsigned snifang_adapters(unsigned char *out, unsigned cap) {
    struct ifaddrs *all = NULL;
    unsigned at = 0;
    if (getifaddrs(&all)) return 0;
    for (struct ifaddrs *a = all; a; a = a->ifa_next) {
        if (!a->ifa_addr || (a->ifa_addr->sa_family != AF_INET && a->ifa_addr->sa_family != AF_INET6) || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        int known = 0;
        for (struct ifaddrs *b = all; b != a; b = b->ifa_next)
            known |= b->ifa_addr && (b->ifa_addr->sa_family == AF_INET || b->ifa_addr->sa_family == AF_INET6) && !strcmp(a->ifa_name, b->ifa_name);
        unsigned n = (unsigned)strlen(a->ifa_name);
        if (known || at + n + 1 > cap) continue;
        memcpy(out + at, a->ifa_name, n);
        at += n;
        out[at++] = '\n';
    }
    freeifaddrs(all);
    return at;
}

/* Which Linux and desktop this is, for reports of problems. */
unsigned snifang_system(unsigned char *out, unsigned cap) {
    char line[256], name[128] = "Linux";
    FILE *f = fopen("/etc/os-release", "r");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "PRETTY_NAME=\"%127[^\"]", name) == 1) break;
    if (f) fclose(f);
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    int n = snprintf((char *)out, cap, "%s, desktop %.60s", name, desktop && *desktop ? desktop : "unknown");
    return n > 0 && (unsigned)n < cap ? (unsigned)n : 0;
}
