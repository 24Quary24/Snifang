/* Running again after a crash, copying text, and what happens to the computer when all downloads are done. */
#include <windows.h>
#include <powrprof.h>
#include <stdio.h>
#include <wchar.h>

/* Starts another copy of this program. Nothing that belongs to this copy is passed on. */
int snifang_run_self(const wchar_t *args) {
    wchar_t exe[1024], cmd[1200];
    DWORD n = GetModuleFileNameW(NULL, exe, 1024);
    if (!n || n >= 1024 || swprintf(cmd, 1200, L"\"%ls\" %ls", exe, args) < 0) return 0;
    STARTUPINFOW s = { .cb = sizeof s };
    PROCESS_INFORMATION p;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &s, &p)) return 0;
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
    return 1;
}

unsigned snifang_own_id(void) { return GetCurrentProcessId(); }

/* Waits for a program to end and returns its exit code, or 0 when there is no such program. */
unsigned snifang_wait_exit(unsigned id) {
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    DWORD code = 0;
    if (!h) return 0;
    WaitForSingleObject(h, INFINITE);
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    /* Everything is closed by force while Windows shuts down. That is no crash. */
    return GetSystemMetrics(SM_SHUTTINGDOWN) ? 0 : code;
}

/* Keeps Windows from falling asleep by itself while there is work. Belongs to the calling thread. */
int snifang_awake(int on) { return SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED : 0)) != 0; }

/* Puts the computer to sleep (1) or shuts it down (2). Programs with unsaved work may still object. */
int snifang_power(int how) {
    HANDLE token;
    TOKEN_PRIVILEGES want = { .PrivilegeCount = 1 };
    if (GetEnvironmentVariableW(L"SNIFANG_TEST", NULL, 0)) return 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return 0;
    want.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &want.Privileges[0].Luid)
        && AdjustTokenPrivileges(token, FALSE, &want, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    if (!ok) return 0;
    if (how == 1) return SetSuspendState(FALSE, FALSE, FALSE) ? 1 : 0;
    return ExitWindowsEx(EWX_POWEROFF, SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED) ? 1 : 0;
}

/* Puts text on the clipboard. */
int snifang_copy(const wchar_t *text) {
    size_t size = (wcslen(text) + 1) * sizeof *text;
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, size);
    void *to = m ? GlobalLock(m) : NULL;
    if (!to) { if (m) GlobalFree(m); return 0; }
    memcpy(to, text, size);
    GlobalUnlock(m);
    int ok = 0;
    if (OpenClipboard(NULL)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, m) != NULL;
        CloseClipboard();
    }
    if (!ok) GlobalFree(m); /* otherwise it belongs to Windows now */
    return ok;
}

/* Which Windows this is, for reports of problems. GetVersionEx would name an older one. */
unsigned snifang_system(unsigned char *out, unsigned cap) {
    typedef LONG(WINAPI * Ask)(OSVERSIONINFOW *);
    OSVERSIONINFOW v = {.dwOSVersionInfoSize = sizeof v};
    HMODULE m = GetModuleHandleW(L"ntdll.dll");
    Ask ask = m ? (Ask)(void *)GetProcAddress(m, "RtlGetVersion") : NULL;
    if (!ask || ask(&v)) return 0;
    int n = snprintf((char *)out, cap, "Windows %s, build %lu", v.dwBuildNumber >= 22000 ? "11" : "10", v.dwBuildNumber);
    return n > 0 && (unsigned)n < cap ? (unsigned)n : 0;
}
