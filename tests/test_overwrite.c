// Exercise the real publication path without timing two processes or adding
// fault-injection options to the installed CLI.
#include "../src/overwrite.c"
#include "test_assert.h"
#include <sys/mman.h>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

static void check_edit(int dir, size_t offset) {
    const char *name = "input.63";
    int fd = openat(dir, name, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    char raw[16385];
    memset(raw, 'x', sizeof raw);
    memcpy(raw, "210200000900200", 15);
    assert(write(fd, raw, sizeof raw) == (ssize_t)sizeof raw);
    char *view = mmap(NULL, sizeof raw, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(view != MAP_FAILED);
    char *snapshot;
    char *output = format_source(fdopen(dup(fd), "rb"), &snapshot);
    assert(output && snapshot && !memcmp(snapshot, raw, sizeof raw));
    view[offset] = '0';

    // Supply matching metadata even on filesystems that update ctime on every
    // mapped write. Only the comparison with the parsed bytes can catch this.
    struct stat current, after;
    assert(fstat(fd, &current) == 0);
    assert(publish(dir, name, fd, &current, snapshot, output) == ERR_UNSAFE_REPLACE);
    assert(fstatat(dir, name, &after, 0) == 0 && after.st_ino == current.st_ino);
    raw[offset] = '0';
    assert(!memcmp(view, raw, sizeof raw));
    free(snapshot);
    free(output);
    assert(munmap(view, sizeof raw) == 0);
    assert(close(fd) == 0);
    assert(unlinkat(dir, name, 0) == 0);
}

#ifdef __linux__
static void check_flags(const char *directory, int bits) {
    char path[128];
    int n = snprintf(path, sizeof path, "%s/flags.63", directory);
    assert(n > 0 && (size_t)n < sizeof path);
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "210200000", 9) == 9);
    const int mask = FS_NODUMP_FL | FS_NOATIME_FL | FS_SYNC_FL;
    int flags;
    int supported = ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0;
    if (supported) {
        int wanted = (flags & ~mask) | bits;
        if (wanted != flags) supported = ioctl(fd, FS_IOC_SETFLAGS, &wanted) == 0;
    }
    if (!supported) {
        assert(errno == ENOTTY || errno == EOPNOTSUPP || errno == EINVAL ||
               errno == EPERM || errno == EACCES);
        printf("Skipping unsupported inode flags 0x%x\n", bits);
    } else {
        assert(ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0);
        assert((flags & mask) == bits);
        assert(format_in_place(path) == 0);
        int saved = open(path, O_RDONLY);
        assert(saved >= 0);
        char data[12];
        assert(read(saved, data, sizeof data) == 11 && !memcmp(data, "210200\n000\n", 11));
        int after;
        assert(ioctl(saved, FS_IOC_GETFLAGS, &after) == 0);
        assert((after & mask) == bits);
        assert(close(saved) == 0);
    }
    assert(close(fd) == 0);
    assert(unlink(path) == 0);
}
#endif

int main(void) {
    char path[] = ".test-overwrite-XXXXXX";
    assert(mkdtemp(path));
    int dir = open(path, O_RDONLY | O_DIRECTORY);
    assert(dir >= 0);
    check_edit(dir, 0);
    check_edit(dir, 8192);
    check_edit(dir, 16384);
#ifdef __linux__
    for (int i = 0; i < 8; ++i) {
        int bits = (i & 1 ? FS_NODUMP_FL : 0) | (i & 2 ? FS_NOATIME_FL : 0) |
                   (i & 4 ? FS_SYNC_FL : 0);
        check_flags(path, bits);
    }
#endif
    assert(close(dir) == 0);
    assert(rmdir(path) == 0); // no staged files left behind
    puts("Overwrite checks passed");
    return 0;
}
