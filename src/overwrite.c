#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#include "run.h"
#include "diagnostic.h"
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int safe_target(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_nlink == 1 &&
           (st->st_mode & 0222) && !(st->st_mode & (S_ISUID | S_ISGID));
}

// Detect replacements and edits made while formatting, including same-size edits.
static int same_target(const char *path, const struct stat *original) {
    struct stat now;
    if (lstat(path, &now) || !safe_target(&now) || now.st_dev != original->st_dev ||
        now.st_ino != original->st_ino || now.st_size != original->st_size) return 0;
#ifdef __APPLE__
    return now.st_ctimespec.tv_sec == original->st_ctimespec.tv_sec &&
           now.st_ctimespec.tv_nsec == original->st_ctimespec.tv_nsec;
#else
    return now.st_ctim.tv_sec == original->st_ctim.tv_sec &&
           now.st_ctim.tv_nsec == original->st_ctim.tv_nsec;
#endif
}

static int stage(int fd, const char *output, const struct stat *original) {
    FILE *stream = fdopen(fd, "wb");
    if (!stream) {
        close(fd);
        return ERR_OPEN_OUTPUT;
    }
    size_t size = strlen(output);
    struct stat temp;
    int failed = fwrite(output, 1, size, stream) != size || fflush(stream) ||
                 fstat(fd, &temp) ||
                 ((temp.st_uid != original->st_uid || temp.st_gid != original->st_gid) &&
                  fchown(fd, original->st_uid, original->st_gid)) ||
                 fchmod(fd, original->st_mode & 0777) || fsync(fd);
    if (fclose(stream)) failed = 1;
    return failed ? ERR_WRITE : 0;
}

int format_in_place(const char *path) {
    struct stat original;
    if (lstat(path, &original)) fail(ERR_OPEN_INPUT);
    if (!safe_target(&original)) fail(ERR_UNSAFE_REPLACE);

    // Require write access without ever truncating the input.
    int fd = open(path, O_RDWR | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) fail(ERR_UNSAFE_REPLACE);
    if (fstat(fd, &original) || !safe_target(&original)) fail(ERR_UNSAFE_REPLACE);
    FILE *file = fdopen(fd, "rb");
    if (!file) fail(ERR_OPEN_INPUT);
    char *output = format_source(file, 1);
    if (!output) return 0;

    const char *slash = strrchr(path, '/');
    size_t dir = slash ? (size_t)(slash + 1 - path) : 0;
    const char pattern[] = ".63-XXXXXX";
    char *temp = malloc(dir + sizeof(pattern));
    if (!temp) fail(ERR_MEMORY);
    memcpy(temp, path, dir);
    memcpy(temp + dir, pattern, sizeof(pattern));

    int error = ERR_OPEN_OUTPUT;
    // Let the write report EFBIG so we can remove the staging file.
    if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR) fail(ERR_WRITE);
    int staged = mkstemp(temp);
    if (staged >= 0) {
        error = stage(staged, output, &original);
        if (!error && !same_target(path, &original)) error = ERR_UNSAFE_REPLACE;
        if (!error && rename(temp, path)) error = ERR_RENAME;
        if (error) unlink(temp);
    }
    free(temp);
    free(output);
    if (error) fail(error);
    return 0;
}
