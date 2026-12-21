// Exercise the real publication path without timing two processes or adding
// fault-injection options to the installed CLI.
#ifdef __linux__
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#include <unistd.h>
#include <dirent.h>
// glibc expands this definition while including unistd.h.
#undef _DEFAULT_SOURCE
static int stage_fsync(int fd);
#ifdef __linux__
#include <sys/stat.h>
static int stage_chmod(int fd, mode_t mode);
#define fchmod stage_chmod
#endif
#define fsync stage_fsync
#include "../src/overwrite.c"
#undef fsync
#ifdef __linux__
#undef fchmod
#endif
#include "test_assert.h"
#include <sys/mman.h>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

// Intercept staging fsync after all bytes have been written. Mutating the
// directory in-process avoids scheduling races and works without LD_PRELOAD.
static int attack_dir = -1;
static char substitute[32];
static const char *redirect_link, *redirect_target;
enum MetadataAttack { NONE, CHANGE_MODE, CHANGE_XATTR, CHANGE_FLAGS };
static enum MetadataAttack metadata_attack;
#ifdef __APPLE__
#define ATTACK_ATTR "com.charless.conflict"
static int add_attack_attr(int fd) {
    return fsetxattr(fd, ATTACK_ATTR, "injected", 8, 0, 0);
}
#else
#define ATTACK_ATTR "user.charless-conflict"
static int add_attack_attr(int fd) {
    return fsetxattr(fd, ATTACK_ATTR, "injected", 8, 0);
}
#endif
#ifdef __linux__
static int stage_chmod(int fd, mode_t mode) {
    int rc = fchmod(fd, mode);
    // An external process changes a promised inode flag just before the
    // pre-flush revision is recorded. The original flags are authoritative.
    if (!rc && metadata_attack == CHANGE_FLAGS) {
        int flags;
        assert(ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0);
        flags ^= FS_NODUMP_FL;
        assert(ioctl(fd, FS_IOC_SETFLAGS, &flags) == 0);
        metadata_attack = NONE;
    }
    return rc;
}
#endif
static int stage_fsync(int fd) {
    int result = fsync(fd);
    if (result != 0) return result;
    if (attack_dir >= 0) {
        DIR *listing = fdopendir(dup(attack_dir));
        assert(listing);
        rewinddir(listing);
        struct dirent *entry;
        while ((entry = readdir(listing))) {
            if (!strncmp(entry->d_name, ".63-", 4)) {
                assert(strlen(entry->d_name) < sizeof substitute);
                strcpy(substitute, entry->d_name);
                break;
            }
        }
        assert(closedir(listing) == 0 && *substitute);
        assert(renameat(attack_dir, substitute, attack_dir, "moved") == 0);
        int foreign = openat(attack_dir, substitute, O_WRONLY | O_CREAT | O_EXCL, 0600);
        assert(foreign >= 0 && write(foreign, "foreign", 7) == 7 && close(foreign) == 0);
        attack_dir = -1;
    }
    if (redirect_link) {
        assert(unlink(redirect_link) == 0 && symlink(redirect_target, redirect_link) == 0);
        redirect_link = NULL;
    }
    if (metadata_attack == CHANGE_MODE) assert(fchmod(fd, 0644) == 0);
    if (metadata_attack == CHANGE_XATTR) assert(add_attack_attr(fd) == 0);
    metadata_attack = NONE;
    return result;
}

static void check_edit(int dir, const char *parent, size_t offset) {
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
    assert(publish(dir, parent, name, fd, &current, snapshot, output) == ERR_UNSAFE_REPLACE);
    assert(fstatat(dir, name, &after, 0) == 0 && after.st_ino == current.st_ino);
    raw[offset] = '0';
    assert(!memcmp(view, raw, sizeof raw));
    free(snapshot);
    free(output);
    assert(munmap(view, sizeof raw) == 0);
    assert(close(fd) == 0);
    assert(unlinkat(dir, name, 0) == 0);
}

static void check_replaced_stage(int dir, const char *parent) {
    const char *name = "input.63";
    int fd = openat(dir, name, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "210200000", 9) == 9);
    struct stat original;
    assert(fstat(fd, &original) == 0);
    char *snapshot, *output = format_source(fdopen(dup(fd), "rb"), &snapshot);
    assert(output && snapshot);
    attack_dir = dir;
    *substitute = 0;
    assert(publish(dir, parent, name, fd, &original, snapshot, output) == ERR_UNSAFE_REPLACE);
    assert(attack_dir < 0 && *substitute);
    int foreign = openat(dir, substitute, O_RDONLY);
    char data[8];
    assert(foreign >= 0 && read(foreign, data, sizeof data) == 7 && !memcmp(data, "foreign", 7));
    assert(close(foreign) == 0);
    struct stat now;
    assert(fstatat(dir, name, &now, AT_SYMLINK_NOFOLLOW) == 0 &&
           now.st_dev == original.st_dev && now.st_ino == original.st_ino);
    assert(lseek(fd, 0, SEEK_SET) == 0);
    FILE *source = fdopen(dup(fd), "rb");
    assert(source && source_matches(source, snapshot) && fclose(source) == 0);
    free(snapshot);
    free(output);
    assert(close(fd) == 0);
    assert(unlinkat(dir, substitute, 0) == 0 && unlinkat(dir, "moved", 0) == 0);
    assert(unlinkat(dir, name, 0) == 0);
}

static void check_redirected_parent(int dir, const char *parent) {
    const char *name = "input.63";
    char alias[128], alternate[128];
    assert(snprintf(alias, sizeof alias, "%s/alias", parent) > 0);
    assert(snprintf(alternate, sizeof alternate, "%s/alternate", parent) > 0);
    // Relative symlink targets are evaluated from the alias location.
    assert(mkdir(alternate, 0700) == 0 && symlink(".", alias) == 0);
    int fd = openat(dir, name, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "210200000", 9) == 9);
    int other = openat(dir, "alternate/input.63", O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(other >= 0 && write(other, "210200000", 9) == 9);
    struct stat original;
    assert(fstat(fd, &original) == 0);
    char *snapshot, *output = format_source(fdopen(dup(fd), "rb"), &snapshot);
    assert(output && snapshot);
    redirect_link = alias;
    redirect_target = "alternate";
    assert(publish(dir, alias, name, fd, &original, snapshot, output) == ERR_UNSAFE_REPLACE);
    assert(!redirect_link);
    struct stat now, previous_other;
    assert(fstatat(dir, name, &now, AT_SYMLINK_NOFOLLOW) == 0 &&
           now.st_dev == original.st_dev && now.st_ino == original.st_ino);
    assert(fstat(other, &previous_other) == 0 &&
           fstatat(dir, "alternate/input.63", &now, AT_SYMLINK_NOFOLLOW) == 0 &&
           now.st_dev == previous_other.st_dev && now.st_ino == previous_other.st_ino);
    assert(lseek(fd, 0, SEEK_SET) == 0 && lseek(other, 0, SEEK_SET) == 0);
    FILE *a = fdopen(dup(fd), "rb"), *b = fdopen(dup(other), "rb");
    assert(a && b && source_matches(a, snapshot) && source_matches(b, snapshot));
    assert(fclose(a) == 0 && fclose(b) == 0);
    free(snapshot);
    free(output);
    assert(close(fd) == 0 && close(other) == 0);
    assert(unlinkat(dir, name, 0) == 0 && unlinkat(dir, "alternate/input.63", 0) == 0);
    assert(unlink(alias) == 0 && rmdir(alternate) == 0);
}

static void check_changed_metadata(int dir, const char *parent, enum MetadataAttack attack) {
    const char *name = "input.63";
    int fd = openat(dir, name, O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "210200000", 9) == 9);
    if (attack == CHANGE_XATTR) {
        // Check that this filesystem supports the test attribute.
        int probe = openat(dir, "probe", O_RDWR | O_CREAT | O_EXCL, 0600);
        assert(probe >= 0);
        int supported = add_attack_attr(probe) == 0;
        int err = errno;
        assert(close(probe) == 0 && unlinkat(dir, "probe", 0) == 0);
        if (!supported) {
            assert(err == ENOTSUP || err == EOPNOTSUPP);
            puts("Skipping unsupported extended attributes");
            assert(close(fd) == 0 && unlinkat(dir, name, 0) == 0);
            return;
        }
    }
#ifdef __linux__
    if (attack == CHANGE_FLAGS) {
        int flags;
        int supported = ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0;
        if (supported) {
            flags ^= FS_NODUMP_FL;
            supported = ioctl(fd, FS_IOC_SETFLAGS, &flags) == 0;
        }
        if (!supported) {
            assert(errno == ENOTTY || errno == EOPNOTSUPP || errno == EINVAL ||
                   errno == EPERM || errno == EACCES);
            puts("Skipping unsupported inode flag mutation");
            assert(close(fd) == 0 && unlinkat(dir, name, 0) == 0);
            return;
        }
    }
#endif
    struct stat original, now;
    assert(fstat(fd, &original) == 0);
    char *snapshot, *output = format_source(fdopen(dup(fd), "rb"), &snapshot);
    assert(output && snapshot);
    metadata_attack = attack;
    assert(publish(dir, parent, name, fd, &original, snapshot, output) == ERR_UNSAFE_REPLACE);
    assert(metadata_attack == NONE);
    assert(fstatat(dir, name, &now, AT_SYMLINK_NOFOLLOW) == 0 &&
           same_revision(&original, &now));
    assert(get_attribute(fd, ATTACK_ATTR, NULL, 0) < 0);
    assert(lseek(fd, 0, SEEK_SET) == 0);
    FILE *source = fdopen(dup(fd), "rb");
    assert(source && source_matches(source, snapshot) && fclose(source) == 0);
    free(snapshot);
    free(output);
    assert(close(fd) == 0 && unlinkat(dir, name, 0) == 0);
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
    check_edit(dir, path, 0);
    check_edit(dir, path, 8192);
    check_edit(dir, path, 16384);
    check_replaced_stage(dir, path);
    check_redirected_parent(dir, path);
    check_changed_metadata(dir, path, CHANGE_MODE);
    check_changed_metadata(dir, path, CHANGE_XATTR);
#ifdef __linux__
    check_changed_metadata(dir, path, CHANGE_FLAGS);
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
