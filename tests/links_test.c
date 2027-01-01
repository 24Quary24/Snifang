/* Checks how magnet links and .torrent files are set up and taken back. Everything happens in a key
   of its own, so the real settings of Windows stay as they are.
   clang tests/links_test.c -o build/links_test.exe -DUNICODE -ladvapi32 -lshell32 -lshlwapi -liphlpapi -lws2_32 */
#include "../src/native/links_win.c"
#include <stdio.h>

#define PLACE L"Software\\SnifangLinksTest"
static int bad;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); bad += !ok; }

int main(void) {
    HKEY place;
    wchar_t v[300];
    RegDeleteTreeW(HKEY_CURRENT_USER, PLACE);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, PLACE, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &place, NULL) || RegOverridePredefKey(HKEY_CURRENT_USER, place)) return 2;
    const wchar_t *exe = L"C:\\Some Folder\\snifang.exe", *command = L"\"C:\\Some Folder\\snifang.exe\" \"%1\"";
    check(make(exe), "everything is written");
    check(get(CLASSES L"Snifang.Magnet\\shell\\open\\command", NULL, v, 300) && !wcscmp(v, command), "the link is one quoted argument");
    check(get(CLASSES L"Snifang.Magnet", L"URL Protocol", v, 300), "magnet is a kind of link");
    check(get(APP L"\\Capabilities\\URLAssociations", L"magnet", v, 300) && get(L"Software\\RegisteredApplications", L"Snifang", v, 300), "Windows can offer Snifang");
    drop();
    check(!get(CLASSES L"Snifang.Magnet", NULL, v, 300) && !get(CLASSES L"magnet", NULL, v, 300) && !get(CLASSES L".torrent", NULL, v, 300)
        && !get(L"Software\\RegisteredApplications", L"Snifang", v, 300) && !get(APP L"\\Capabilities", L"ApplicationName", v, 300), "everything is taken back");
    make(exe);
    kind(L"magnet", L"URL:Other", 1, L"\"C:\\Other\\other.exe\" \"%1\"", L"x");
    put(CLASSES L".torrent", NULL, L"Other.Torrent");
    drop();
    check(get(CLASSES L"magnet\\shell\\open\\command", NULL, v, 300) && wcsstr(v, L"other.exe"), "another program keeps magnet links");
    check(get(CLASSES L".torrent", NULL, v, 300) && !wcscmp(v, L"Other.Torrent"), "another program keeps .torrent files");
    RegOverridePredefKey(HKEY_CURRENT_USER, NULL);
    RegCloseKey(place);
    check(RegDeleteTreeW(HKEY_CURRENT_USER, PLACE) == ERROR_SUCCESS, "the key of this test is gone");
    return bad != 0;
}
