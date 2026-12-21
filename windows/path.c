// Installer helper: edit the unexpanded user PATH directly and preflight
// existing files using Windows sharing semantics before modifying an edition.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static BOOL not_found(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// Checking only the leaf with FILE_FLAG_OPEN_REPARSE_POINT still traverses
// junctions and symbolic links in its parents. Inspect every existing
// directory component, starting at the drive root, before performing any
// operation by name. Missing components are allowed for a new installation.
// Only ordinary absolute local drive paths are supported; do not normalize
// away ambiguous components (e.g. ".." or terminal spaces/dots).
static BOOL safe_directory(const wchar_t *directory) {
    wchar_t path[1024];
    size_t size = wcslen(directory);
    if (size < 3 || size >= sizeof(path) / sizeof(path[0]) ||
        !((directory[0] >= L'A' && directory[0] <= L'Z') ||
          (directory[0] >= L'a' && directory[0] <= L'z')) ||
        directory[1] != L':' || directory[2] != L'\\' ||
        wcspbrk(directory + 3, L"/:*?\"<>|")) return FALSE;
    wcscpy(path, directory);
    wchar_t root[] = { path[0], L':', L'\\', 0 };
    UINT type = GetDriveTypeW(root);
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK)
        return FALSE;
    DWORD attributes = GetFileAttributesW(root);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return FALSE;
    if (size == 3) return TRUE;
    wchar_t *start = path + 3;
    for (wchar_t *end = start; ; ++end) {
        if (*end && *end != L'\\') continue;
        if (end == start || end[-1] == L'.' || end[-1] == L' ') return FALSE;
        wchar_t next = *end;
        *end = 0;
        attributes = GetFileAttributesW(path);
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            if (!not_found(GetLastError())) return FALSE;
        } else if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
                   (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return FALSE;
        if (!next) return TRUE;
        *end = next;
        start = end + 1;
    }
}

static BOOL safe_parent(const wchar_t *name) {
    wchar_t parent[1024];
    if (wcslen(name) >= sizeof(parent) / sizeof(parent[0])) return FALSE;
    wcscpy(parent, name);
    wchar_t *end = wcsrchr(parent, L'\\');
    if (!end || end - parent < 2 || !end[1]) return FALSE;
    if (end == parent + 2) end[1] = 0; // Preserve the drive-root separator.
    else *end = 0;
    return safe_directory(parent);
}

// The uninstall key is the evidence that a directory belongs to Charless.
// A partially missing or unreadable key is not equivalent to a clean install.
#define INSTALL_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Charless"
static int ownership(const wchar_t *directory, BOOL uninstall) {
    // PATH may be REG_EXPAND_SZ: a literal %NAME% in an installed path
    // can resolve to another directory. Reject it before creating a new
    // payload, while still permitting removal of a historic installation.
    if (!*directory || wcschr(directory, L';') ||
        (!uninstall && wcschr(directory, L'%')) || !safe_directory(directory)) return 1;
    HKEY key;
    LONG status = RegOpenKeyExW(HKEY_CURRENT_USER, INSTALL_KEY, 0,
                                KEY_QUERY_VALUE | KEY_WOW64_32KEY, &key);
    if (status == ERROR_FILE_NOT_FOUND) return 0; // New install
    if (status) return 1;
    wchar_t location[1024], command[1024], expected[1024];
    DWORD bytes = sizeof(location);
    BOOL ok = RegGetValueW(key, NULL, L"InstallLocation", RRF_RT_REG_SZ,
                           NULL, location, &bytes) == ERROR_SUCCESS &&
              *location && !_wcsicmp(location, directory);
    bytes = sizeof(command);
    ok = ok && RegGetValueW(key, NULL, L"UninstallString", RRF_RT_REG_SZ,
                            NULL, command, &bytes) == ERROR_SUCCESS;
    RegCloseKey(key);
    if (!ok || wcslen(directory) + 1 + sizeof(L"\\Uninstall.exe\"") / sizeof(wchar_t) > 1024)
        return 1;
    wcscpy(expected, L"\"");
    wcscat(expected, directory);
    wcscat(expected, L"\\Uninstall.exe\"");
    if (_wcsicmp(command, expected)) return 1;
    return 2; // Matching registered installation
}

// A fresh install may share a directory with unrelated files, but not
// with any existing reserved name (including directories or reparse points).
static int require_absent(const wchar_t *name) {
    return !safe_parent(name) || GetFileAttributesW(name) != INVALID_FILE_ATTRIBUTES ||
           !not_found(GetLastError());
}

static int check_file(const wchar_t *name) {
    if (!safe_parent(name)) return 1;
    // Require both replacement and removal access. In particular, a running
    // executable's image mapping denies write access, and a handle that does
    // not share deletion denies DELETE access. Missing files are harmless.
    HANDLE file = CreateFileW(name, GENERIC_WRITE | DELETE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return !not_found(error);
    }
    BY_HANDLE_FILE_INFORMATION info;
    BOOL ok = GetFileInformationByHandle(file, &info) &&
              info.nNumberOfLinks == 1 &&
              !(info.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY |
                                         FILE_ATTRIBUTE_REPARSE_POINT));
    CloseHandle(file);
    return !ok;
}

// Never resolve or execute the shared Start Menu link. Inspect its stored
// target, accepting a long/short-path equivalence when both names exist.
static BOOL same_target(const wchar_t *a, const wchar_t *b) {
    if (!_wcsicmp(a, b)) return TRUE;
    wchar_t long_a[1024], long_b[1024];
    DWORD na = GetLongPathNameW(a, long_a, 1024);
    DWORD nb = GetLongPathNameW(b, long_b, 1024);
    return na && na < 1024 && nb && nb < 1024 && !_wcsicmp(long_a, long_b);
}

static int check_shortcut(const wchar_t *name, const wchar_t *expected) {
    if (!safe_parent(name)) return 1;
    if (GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES)
        return !not_found(GetLastError());
    if (check_file(name)) return 1;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return 1;
    IShellLinkW *link = NULL;
    IPersistFile *persist = NULL;
    BOOL ok = FALSE;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IShellLinkW, (void **)&link)) &&
        SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&persist)) &&
        SUCCEEDED(IPersistFile_Load(persist, name, STGM_READ))) {
        wchar_t target[1024] = L"";
        if (IShellLinkW_GetPath(link, target, 1024, NULL, SLGP_RAWPATH) == S_OK &&
            *target) {
            // The shell may store a direct target using an environment
            // variable (for instance %USERPROFILE%) rather than a literal.
            wchar_t expanded[1024];
            DWORD size = ExpandEnvironmentStringsW(target, expanded, 1024);
            ok = same_target(target, expected) ||
                 (size && size <= 1024 && same_target(expanded, expected));
        }
    }
    if (persist) IPersistFile_Release(persist);
    if (link) IShellLinkW_Release(link);
    CoUninitialize();
    return !ok;
}

// Name the installer lock by the actual token user, not a username or
// session ID. SID text is ASCII, so it survives nsExec's output encoding.
static int user_sid(void) {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 1;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &size);
    TOKEN_USER *user = size ? malloc(size) : NULL;
    LPWSTR sid = NULL;
    BOOL ok = user && GetTokenInformation(token, TokenUser, user, size, &size) &&
              ConvertSidToStringSidW(user->User.Sid, &sid);
    int result = ok && printf("%ls", sid) >= 0 && fflush(stdout) == 0 ? 0 : 1;
    if (sid) LocalFree(sid);
    free(user);
    CloseHandle(token);
    return result;
}

int wmain(int argc, wchar_t **argv) {
    if (argc == 2 && !wcscmp(argv[1], L"user-sid")) return user_sid();
    if (argc == 3 && !wcscmp(argv[1], L"ownership"))
        return ownership(argv[2], FALSE);
    if (argc == 3 && !wcscmp(argv[1], L"uninstall-ownership"))
        return ownership(argv[2], TRUE);
    if (argc >= 3 && !wcscmp(argv[1], L"absent")) {
        for (int i = 2; i < argc; ++i)
            if (require_absent(argv[i])) return 1;
        return 0;
    }
    if (argc == 4 && !wcscmp(argv[1], L"shortcut"))
        return check_shortcut(argv[2], argv[3]);
    if (argc >= 3 && !wcscmp(argv[1], L"check")) {
        for (int i = 2; i < argc; ++i)
            if (check_file(argv[i])) return 1;
        return 0;
    }
    // Keep a private copy of the uninstaller until PATH and registration
    // cleanup succeeds; do not overwrite a pre-existing backup or restore.
    if (argc == 4 && !wcscmp(argv[1], L"copy"))
        return safe_parent(argv[3]) && CopyFileW(argv[2], argv[3], TRUE) ? 0 : 1;
    if (argc != 3 || !*argv[2] || wcschr(argv[2], L';')) return 1;
    BOOL add = !wcscmp(argv[1], L"add");
    if ((add && wcschr(argv[2], L'%')) ||
        (!add && wcscmp(argv[1], L"remove"))) return 1;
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
