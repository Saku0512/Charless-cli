// Exercise the documented ReplaceFileW outcomes without depending on rare
// filesystem errors or shipping any fault-injection switches in the CLI.
#include "../src/diagnostic.h"
#include "test_assert.h"
#include <stdio.h>
#include <wchar.h>

#define MAX_PATH 260
#define ERROR_UNABLE_TO_MOVE_REPLACEMENT 1176
#define ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 1177
typedef unsigned long DWORD;

enum content { MISSING, ORIGINAL, FORMATTED, OTHER };
static enum content target, backup;
static DWORD failure;
static int block_restore, block_delete;
static const wchar_t dir[] = L".63-10-0";
static const wchar_t original[] = L"1.63";
static const wchar_t temp[] = L".63-10-0\\input.s";
static const wchar_t recovery[] = L".63-10-0\\original.63";

static int ReplaceFileW(const wchar_t *path, const wchar_t *replacement,
                        const wchar_t *save, DWORD flags, void *a, void *b) {
    assert(!wcscmp(path, original) && !wcscmp(replacement, temp));
    assert(save && !wcscmp(save, recovery));
    assert(!flags && !a && !b);
    if (!failure || failure == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) {
        backup = target;
        target = !failure ? FORMATTED : (block_restore ? OTHER : MISSING);
    }
    return !failure;
}

static DWORD GetLastError(void) { return failure; }

static int MoveFileW(const wchar_t *from, const wchar_t *to) {
    assert(!wcscmp(from, recovery) && !wcscmp(to, original));
    assert(backup == ORIGINAL);
    if (target != MISSING) return 0;
    target = backup;
    backup = MISSING;
    return 1;
}

static int DeleteFileW(const wchar_t *path) {
    assert(!wcscmp(path, recovery) && target == FORMATTED);
    if (block_delete) return 0;
    backup = MISSING;
    return 1;
}

#include "../windows/replace.h"

static void check(DWORD error, int conflict, enum content expected, enum content saved) {
    failure = error;
    block_restore = conflict;
    target = ORIGINAL;
    backup = MISSING;
    int result = replace_source(original, temp, dir);
    assert(result == (error ? ERR_RENAME : block_delete ? ERR_BACKUP_CLEANUP : 0));
    assert(target == expected && backup == saved);
}

int main(void) {
    check(0, 0, FORMATTED, MISSING);
    block_delete = 1;
    check(0, 0, FORMATTED, ORIGINAL); // published, backup still present
    block_delete = 0;
    check(32, 0, ORIGINAL, MISSING); // sharing violation
    check(1176, 0, ORIGINAL, MISSING);
    check(1177, 0, ORIGINAL, MISSING);
    check(1177, 1, OTHER, ORIGINAL);
    puts("Windows replacement recovery tests passed");
    return 0;
}
