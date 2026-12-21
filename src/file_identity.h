#ifndef CHARLESS_FILE_IDENTITY_H
#define CHARLESS_FILE_IDENTITY_H

#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

// Capture identities while input is open. The parser closes its stream.
typedef struct {
    int regular, identified;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info;
#else
    struct stat info;
#endif
} SourceFile;

static inline int inspect_file(FILE *stream, SourceFile *file) {
    file->regular = file->identified = 0;
#ifdef _WIN32
    int fd = _fileno(stream);
    if (fd < 0) return 0;
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    DWORD type = GetFileType(handle);
    if (type == FILE_TYPE_UNKNOWN) return 0;
    file->regular = type == FILE_TYPE_DISK;
    if (!file->regular) return 1;
    if (!GetFileInformationByHandle(handle, &file->info)) return 0;
    file->regular = !(file->info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    file->identified = 1;
    return 1;
#else
    if (fstat(fileno(stream), &file->info)) return 0;
    file->regular = S_ISREG(file->info.st_mode);
    file->identified = 1;
    return 1;
#endif
}

// A known disk file with an unavailable identity is a potential alias.
// Never assume two regular handles are distinct in that case.
static inline int same_file(const SourceFile *a, const SourceFile *b) {
    if (!a->regular || !b->regular) return 0;
    if (!a->identified || !b->identified) return 1;
#ifdef _WIN32
    return a->info.dwVolumeSerialNumber == b->info.dwVolumeSerialNumber &&
           a->info.nFileIndexHigh == b->info.nFileIndexHigh &&
           a->info.nFileIndexLow == b->info.nFileIndexLow;
#else
    return a->info.st_dev == b->info.st_dev && a->info.st_ino == b->info.st_ino;
#endif
}

#endif
