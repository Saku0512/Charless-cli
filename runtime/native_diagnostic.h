#ifndef CHARLESS_NATIVE_DIAGNOSTIC_H
#define CHARLESS_NATIVE_DIAGNOSTIC_H

// The embedded native runtime cannot directly import host functions. Its
// diagnostic entry receives a separate OS-specific table from the emitter.
// Match the CLI's whole-file lock and file-size preflight before writing any
// part of a numeric diagnostic. The process exits immediately afterward, so
// any acquired lock remains held through the final write and is then released.

static char *diagnostic_decimal(char *out, size_t value, size_t width) {
    char reverse[3 * sizeof(size_t)];
    size_t n = 0;
    do {
        reverse[n++] = '0' + value % 10;
        value /= 10;
    } while (value);
    while (n < width) reverse[n++] = '0';
    while (n) *out++ = reverse[--n];
    return out;
}

#ifdef CHARLESS_PE64
// The CRT and kernel live in separate PE import tables. Each field points
// to the appropriate import address slot. x64 OVERLAPPED is four pointer-
// sized words, initialized to zero (offset 0; no event).
typedef struct {
    void *(CRT **standard_handle)(uint32_t);
    uint32_t (CRT **file_type)(void *);
    intptr_t (CRT **descriptor_handle)(int);
    int (CRT **lock)(void *, uint32_t, uint32_t, uint32_t, uint32_t, void *);
    int (CRT **write_bytes)(int, const void *, unsigned);
} NativeDiagnosticIO;

static void native_diagnostic_write(const NativeDiagnosticIO *io,
                                    const char *message, size_t length) {
    if (!(*io->file_type)((*io->standard_handle)((uint32_t)-12))) return;
    void *handle = (void *)(*io->descriptor_handle)(2);
    uint32_t type = (*io->file_type)(handle);
    if (!type) return;
    uintptr_t overlap[4] = {0};
    enum {FILE_TYPE_DISK = 1, LOCKFILE_FAIL_IMMEDIATELY = 1, LOCKFILE_EXCLUSIVE_LOCK = 2};
    if (type == FILE_TYPE_DISK &&
        !(*io->lock)(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                     0, UINT32_MAX, UINT32_MAX, overlap)) return;
    // The CRT preserves its ordinary diagnostic line ending (CRLF in text
    // mode), just like the direct Windows CLI.
    (*io->write_bytes)(2, message, (unsigned)length);
}
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>

typedef struct {
    int (*stat_fd)(int, struct stat *);
    int (*control_fd)(int, int, ...);
    int (*limit)(int, struct rlimit *);
    off_t (*seek)(int, off_t, int);
    ssize_t (*write_bytes)(int, const void *, size_t);
} NativeDiagnosticIO;

static void native_diagnostic_write(const NativeDiagnosticIO *io,
                                    const char *message, size_t length) {
    struct stat st;
    if (io->stat_fd(STDERR_FILENO, &st)) return;
    if (S_ISREG(st.st_mode)) {
        struct flock range = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
        if (io->control_fd(STDERR_FILENO, F_SETLK, &range)) return;
        struct rlimit limit;
        if (io->limit(RLIMIT_FSIZE, &limit)) return;
        if (limit.rlim_cur != RLIM_INFINITY) {
            int flags = io->control_fd(STDERR_FILENO, F_GETFL);
            if (flags < 0) return;
            off_t start;
            if (flags & O_APPEND) {
                if (io->stat_fd(STDERR_FILENO, &st)) return;
                start = st.st_size;
            } else {
                start = io->seek(STDERR_FILENO, 0, SEEK_CUR);
            }
            if (start < 0 || (uintmax_t)start >= limit.rlim_cur ||
                length > limit.rlim_cur - (uintmax_t)start) return;
        }
    }
    io->write_bytes(STDERR_FILENO, message, length);
}
#endif

static void native_diagnostic(const NativeDiagnosticIO *io, int code,
                              size_t opcode, size_t position) {
    char message[64];
    char *end = diagnostic_decimal(message, (size_t)code, 4);
    end = diagnostic_decimal(end, opcode, 3);
    end = diagnostic_decimal(end, position, 1);
    *end++ = '\n';
    native_diagnostic_write(io, message, (size_t)(end - message));
}
#endif
