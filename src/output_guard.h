#ifndef CHARLESS_OUTPUT_GUARD_H
#define CHARLESS_OUTPUT_GUARD_H

#include <stdint.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "diagnostic.h"
#include "utils.h"

// Lock the entire file, including future appends. Process-owned POSIX locks
// also exclude siblings that inherited the same open file description.
static inline int source_output_lock(FILE *stream, int acquire) {
#ifdef _WIN32
    HANDLE out = (HANDLE)_get_osfhandle(_fileno(stream));
    OVERLAPPED range = {0};
    if (acquire)
        return LockFileEx(out, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                          0, MAXDWORD, MAXDWORD, &range);
    return UnlockFileEx(out, 0, MAXDWORD, MAXDWORD, &range);
#else
    struct flock range = {.l_type = acquire ? F_WRLCK : F_UNLCK, .l_whence = SEEK_SET};
    return fcntl(fileno(stream), F_SETLK, &range) == 0;
#endif
}

// Only query the offset and size of a locked regular file. The file may
// have grown between the identity check and acquisition of the lock.
static inline int output_budget(FILE *stream, uintmax_t *budget) {
    *budget = UINTMAX_MAX;
#ifdef _WIN32
    (void)stream;
#else
    struct rlimit limit;
    if (getrlimit(RLIMIT_FSIZE, &limit)) return 0;
    if (limit.rlim_cur == RLIM_INFINITY) return 1;
    int fd = fileno(stream);
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) return 0;
    off_t start;
    if (flags & O_APPEND) {
        struct stat st;
        if (fstat(fd, &st)) return 0;
        start = st.st_size;
    } else {
        start = lseek(fd, 0, SEEK_CUR);
    }
    if (start < 0) return 0;
    *budget = (uintmax_t)start >= limit.rlim_cur ? 0 : limit.rlim_cur - (uintmax_t)start;
#endif
    return 1;
}

// Inspect a stream without invoking CRT descriptor operations on a detached
// Windows standard stream.
static inline int output_stream_regular(FILE *stream, int *regular) {
#ifdef _WIN32
    int fd = _fileno(stream);
    if (fd < 0) return 0;
    DWORD type = GetFileType((HANDLE)_get_osfhandle(fd));
    if (type == FILE_TYPE_UNKNOWN) return 0;
    *regular = type == FILE_TYPE_DISK;
#else
    struct stat st;
    if (fstat(fileno(stream), &st)) return 0;
    *regular = S_ISREG(st.st_mode);
#endif
    return 1;
}

// Preflight and lock one complete output record. A successful caller must
// hold the lock until the record has been written and flushed.
static inline int begin_guarded_record(FILE *stream, uintmax_t length, int *regular) {
    if (!prepare_source_output(stream) || !output_stream_regular(stream, regular)) return 0;
    if (!*regular) return 1;
    if (!source_output_lock(stream, 1)) return 0;
    uintmax_t budget;
    if (output_budget(stream, &budget) && length <= budget) return 1;
    source_output_lock(stream, 0);
    return 0;
}

static inline int finish_guarded_record(FILE *stream, int regular, int ok) {
    if (regular && !source_output_lock(stream, 0)) ok = 0;
    return ok;
}

// Hold a regular diagnostic stream's whole-file lock until the process exits.
static inline int prepare_diagnostic_stream(enum ErrorCode code, int opcode, size_t position) {
    int regular;
    int length = snprintf(NULL, 0, CHARLESS_DIAGNOSTIC_FORMAT, (int)code, opcode, position);
    return length >= 0 && begin_guarded_record(stderr, (uintmax_t)length, &regular);
}

#endif
