// NSIS strings can be shorter than PATH. Edit the unexpanded user value directly.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

int wmain(int argc, wchar_t **argv) {
    if (argc != 3 || !*argv[2] || wcschr(argv[2], L';')) return 1;
    BOOL add = !wcscmp(argv[1], L"add");
    if (!add && wcscmp(argv[1], L"remove")) return 1;
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Environment", 0, NULL, 0,
                        KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL)) return 1;
    DWORD type = REG_EXPAND_SZ, bytes = 0;
    LONG status = RegQueryValueExW(key, L"Path", NULL, &type, NULL, &bytes);
    if (status == ERROR_FILE_NOT_FOUND) {
        type = REG_EXPAND_SZ;
        bytes = 0;
    } else if (status || (type != REG_SZ && type != REG_EXPAND_SZ)) return 1;
    size_t len = wcslen(argv[2]);
    wchar_t *path = calloc(bytes / sizeof(wchar_t) + len + 3, sizeof(wchar_t));
    if (!path || bytes > 65534 || bytes % sizeof(wchar_t)) return 1;
    if (bytes && RegQueryValueExW(key, L"Path", NULL, NULL, (BYTE *)path, &bytes)) return 1;
    wchar_t *p = path;
    for (;;) {
        wchar_t *end = wcschr(p, L';');
        size_t size = end ? (size_t)(end - p) : wcslen(p);
        if (size == len && !_wcsnicmp(p, argv[2], len)) {
            if (add) return 2; // Keep ownership of a pre-existing entry with its creator.
            if (end) memmove(p, end + 1, (wcslen(end + 1) + 1) * sizeof(wchar_t));
            else if (p != path) p[-1] = 0;
            else *p = 0;
            break;
        }
        if (!end) {
            if (!add) return 0;
            if (*path) wcscat(path, L";");
            wcscat(path, argv[2]);
            break;
        }
        p = end + 1;
    }
    if (wcslen(path) >= 32767) return 1;
    status = RegSetValueExW(key, L"Path", 0, type, (BYTE *)path,
                            (DWORD)((wcslen(path) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    free(path);
    if (status) return 1;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                        SMTO_ABORTIFHUNG, 2000, NULL);
    return 0;
}
