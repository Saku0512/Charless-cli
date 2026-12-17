#ifndef CHARLESS_WINDOWS_REPLACE_H
#define CHARLESS_WINDOWS_REPLACE_H

#include "../src/diagnostic.h"

// Keep the backup separate from the compiler outputs removed by atexit.
// With a backup, error 1176 leaves the original at its existing path.
static int replace_source(const wchar_t *path, const wchar_t *replacement, const wchar_t *dir) {
    wchar_t backup[MAX_PATH];
    int n = swprintf(backup, MAX_PATH, L"%ls\\original.63", dir);
    if (n < 0 || n >= MAX_PATH) return ERR_RENAME;
    if (ReplaceFileW(path, replacement, backup, 0, NULL, NULL)) {
        // The formatted file is already live. Never roll it back on cleanup failure.
        return DeleteFileW(backup) ? 0 : ERR_BACKUP_CLEANUP;
    }
    DWORD error = GetLastError();
    if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) {
        // 1177 moved the original to backup. Never overwrite a newly created
        // destination. On failure the backup remains in the staging directory.
        MoveFileW(backup, path);
    }
    return ERR_RENAME;
}

#endif
