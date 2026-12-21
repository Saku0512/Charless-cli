// Installer helper: edit the unexpanded user PATH directly and preflight
// existing files using Windows sharing semantics before modifying an edition.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <wchar.h>

static int check_file(const wchar_t *name) {
    // Require both replacement and removal access. In particular, a running
    // executable's image mapping denies write access, and a handle that does
    // not share deletion denies DELETE access. Missing files are harmless.
    HANDLE file = CreateFileW(name, GENERIC_WRITE | DELETE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
    }
    BY_HANDLE_FILE_INFORMATION info;
    BOOL ok = GetFileInformationByHandle(file, &info) &&
              !(info.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY));
    CloseHandle(file);
    return !ok;
}

int wmain(int argc, wchar_t **argv) {
    if (argc >= 3 && !wcscmp(argv[1], L"check")) {
        for (int i = 2; i < argc; ++i)
            if (check_file(argv[i])) return 1;
        return 0;
    }
    // Keep a private copy of the uninstaller until PATH and registration
    // cleanup succeeds; do not overwrite a pre-existing backup or restore.
    if (argc == 4 && !wcscmp(argv[1], L"copy"))
        return CopyFileW(argv[2], argv[3], TRUE) ? 0 : 1;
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
