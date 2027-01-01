/* The icon next to the clock, starting with Windows, and bringing the window back. */
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>

#define CLASS L"SnifangTray"
enum { WM_ICON = WM_APP + 1, WM_ASK_OPEN, WM_ASK_QUIT, OPEN = 1, QUIT = 2 };

static volatile LONG asked; /* what the user wants, until the window picks it up */
static HWND tray;
static NOTIFYICONDATAW icon;
static UINT restarted;

static int testing(void) { return GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0) != 0; }

static void menu(HWND w) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING, OPEN, L"Open Snifang");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, QUIT, L"Quit");
    SetMenuDefaultItem(m, OPEN, FALSE);
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(w); /* or the menu would not close on a click elsewhere */
    int pick = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, p.x, p.y, 0, w, NULL);
    DestroyMenu(m);
    if (pick) InterlockedExchange(&asked, pick);
}

static LRESULT CALLBACK handle(HWND w, UINT msg, WPARAM a, LPARAM b) {
    if (msg == WM_ICON) {
        if (LOWORD(b) == WM_LBUTTONUP || LOWORD(b) == NIN_BALLOONUSERCLICK) InterlockedExchange(&asked, OPEN);
        if (LOWORD(b) == WM_RBUTTONUP) menu(w);
        return 0;
    }
    if (msg == WM_ASK_OPEN) { InterlockedExchange(&asked, OPEN); return 0; }
    if (msg == WM_ASK_QUIT) { InterlockedExchange(&asked, QUIT); return 0; }
    /* Explorer forgets all icons when it restarts. */
    if (msg == restarted && restarted && !testing()) Shell_NotifyIconW(NIM_ADD, &icon);
    return DefWindowProcW(w, msg, a, b);
}

static DWORD WINAPI run(void *ready) {
    WNDCLASSW c = { .lpfnWndProc = handle, .hInstance = GetModuleHandleW(NULL), .lpszClassName = CLASS };
    RegisterClassW(&c);
    restarted = RegisterWindowMessageW(L"TaskbarCreated");
    /* A normal window that is never shown: message-only windows do not hear about Explorer. */
    tray = CreateWindowExW(WS_EX_TOOLWINDOW, CLASS, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, c.hInstance, NULL);
    if (tray) {
        wchar_t exe[MAX_PATH] = L"";
        icon = (NOTIFYICONDATAW){ .cbSize = sizeof icon, .hWnd = tray, .uID = 1, .uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP, .uCallbackMessage = WM_ICON, .szTip = L"Snifang" };
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        ExtractIconExW(exe, 0, NULL, &icon.hIcon, 1);
        if (!testing()) Shell_NotifyIconW(NIM_ADD, &icon);
    }
    SetEvent(ready);
    MSG m;
    while (tray && GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

/* Shows the icon. Returns 1 when there is one, so the window can safely be hidden. */
int snifang_tray_start(void) {
    HANDLE ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE t = ready ? CreateThread(NULL, 0, run, ready, 0, NULL) : NULL;
    if (t) { WaitForSingleObject(ready, INFINITE); CloseHandle(t); }
    if (ready) CloseHandle(ready);
    return tray != NULL;
}

void snifang_tray_stop(void) { if (tray && !testing()) Shell_NotifyIconW(NIM_DELETE, &icon); }

/* Shows a Windows notification. A click on it opens the window. */
int snifang_notify(const wchar_t *title, const wchar_t *text) {
    if (!tray || testing()) return 0;
    NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = tray, .uID = 1, .uFlags = NIF_INFO, .dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME };
    wcsncpy(n.szInfoTitle, title, sizeof n.szInfoTitle / sizeof(wchar_t) - 1);
    wcsncpy(n.szInfo, text, sizeof n.szInfo / sizeof(wchar_t) - 1);
    return Shell_NotifyIconW(NIM_MODIFY, &n) ? 1 : 0;
}

/* What was picked since the last call: 0 nothing, 1 open, 2 quit. */
int snifang_tray_asked(void) { return (int)InterlockedExchange(&asked, 0); }

/* Asks the copy that is already running to show its window. */
int snifang_call_first(void) {
    HWND w = testing() ? NULL : FindWindowW(CLASS, NULL);
    DWORD pid = 0;
    if (!w) return 0;
    GetWindowThreadProcessId(w, &pid);
    AllowSetForegroundWindow(pid);
    return PostMessageW(w, WM_ASK_OPEN, 0, 0) ? 1 : 0;
}

/* Puts this program's window with that title in front. Returns 0 while it is not visible yet. */
int snifang_raise(const wchar_t *title) {
    for (HWND w = NULL; (w = FindWindowExW(NULL, w, NULL, title)) != NULL;) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) continue;
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        return 1;
    }
    return 0;
}

/* Puts this program's window with that title above all others, but leaves the keyboard where it is.
   Windows does not let a program in the background take the front in the usual way.
   Returns 0 while the window is not visible yet. */
int snifang_float(const wchar_t *title) {
    const UINT only_order = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    for (HWND w = NULL; (w = FindWindowExW(NULL, w, NULL, title)) != NULL;) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) continue;
        if (IsIconic(w)) ShowWindow(w, SW_SHOWNOACTIVATE);
        return SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, only_order) && SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, only_order);
    }
    return 0;
}

/* Starts the program with Windows, hidden in the tray, or stops doing so. Only for the current user. */
int snifang_autostart(const wchar_t *exe, int on) {
    const wchar_t *key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    const wchar_t *name = testing() ? L"Snifang test" : L"Snifang";
    if (!on) {
        LSTATUS r = RegDeleteKeyValueW(HKEY_CURRENT_USER, key, name);
        return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    }
    wchar_t cmd[1024];
    if (swprintf(cmd, 1024, L"\"%ls\" --tray", exe) < 0) return 0;
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, cmd, (DWORD)((wcslen(cmd) + 1) * sizeof *cmd)) == ERROR_SUCCESS;
}
