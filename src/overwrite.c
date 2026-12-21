#ifdef __linux__
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "run.h"
#include "diagnostic.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <copyfile.h>
#include <sys/acl.h>
#include <sys/xattr.h>
#endif

static int safe_target(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_nlink == 1 &&
           (st->st_mode & 0222) && !(st->st_mode & (S_ISUID | S_ISGID));
}

// Detect replacements and edits made while formatting, including same-size edits.
static int same_target(int dir, const char *name, const struct stat *original,
                       const char *snapshot) {
    struct stat candidate;
    if (fstatat(dir, name, &candidate, AT_SYMLINK_NOFOLLOW) || !S_ISREG(candidate.st_mode) ||
        candidate.st_dev != original->st_dev || candidate.st_ino != original->st_ino) return 0;
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) return 0;
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        return 0;
    }
    struct stat now;
    int error = fstat(fd, &now) || !S_ISREG(now.st_mode) ||
                now.st_dev != original->st_dev || now.st_ino != original->st_ino ||
                !source_matches(file, snapshot);
    if (fclose(file)) return 0;
    if (error || fstatat(dir, name, &now, AT_SYMLINK_NOFOLLOW) ||
        !safe_target(&now) || now.st_dev != original->st_dev ||
        now.st_ino != original->st_ino || now.st_size != original->st_size) return 0;
#ifdef __APPLE__
    return now.st_ctimespec.tv_sec == original->st_ctimespec.tv_sec &&
           now.st_ctimespec.tv_nsec == original->st_ctimespec.tv_nsec;
#else
    return now.st_ctim.tv_sec == original->st_ctim.tv_sec &&
           now.st_ctim.tv_nsec == original->st_ctim.tv_nsec;
#endif
}

#ifdef __linux__
#define ACCESS_ACL "system.posix_acl_access"
#define PRESERVED_INODE_FLAGS (FS_NODUMP_FL | FS_NOATIME_FL | FS_SYNC_FL)

// Only transfer user settings. Keep the new inode's own filesystem flags.
static int copy_inode_flags(int source, int dest) {
    const int mask = PRESERVED_INODE_FLAGS;
    int original, current;
    if (ioctl(source, FS_IOC_GETFLAGS, &original) < 0) {
        if (errno != ENOTTY && errno != EOPNOTSUPP) return 0;
        // Some filesystems implement neither ioctl. Never ignore a mismatch.
        return ioctl(dest, FS_IOC_GETFLAGS, &current) < 0 &&
               (errno == ENOTTY || errno == EOPNOTSUPP);
    }
    if (ioctl(dest, FS_IOC_GETFLAGS, &current) < 0) return 0;
    int wanted = (current & ~mask) | (original & mask);
    if (wanted == current) return 1;
    if (ioctl(dest, FS_IOC_SETFLAGS, &wanted) < 0 ||
        ioctl(dest, FS_IOC_GETFLAGS, &current) < 0) return 0;
    return (current & mask) == (original & mask);
}

// Verify after the final flush, not merely after copying the flags. A
// change before recording the pre-flush revision must not become baseline.
static int same_inode_flags(int source, int dest) {
    int original, current;
    if (ioctl(source, FS_IOC_GETFLAGS, &original) < 0) {
        if (errno != ENOTTY && errno != EOPNOTSUPP) return 0;
        return ioctl(dest, FS_IOC_GETFLAGS, &current) < 0 &&
               (errno == ENOTTY || errno == EOPNOTSUPP);
    }
    return ioctl(dest, FS_IOC_GETFLAGS, &current) == 0 &&
           (original & PRESERVED_INODE_FLAGS) == (current & PRESERVED_INODE_FLAGS);
}

static int copy_attribute(int source, int dest, const char *name) {
    ssize_t size = fgetxattr(source, name, NULL, 0);
    if (size < 0) return 0;
    size_t capacity = size ? (size_t)size : 1;
    void *value = malloc(capacity);
    if (!value) return 0;
    int ok = fgetxattr(source, name, value, capacity) == size;
    if (ok && (!strncmp(name, "user.", 5) || !strcmp(name, ACCESS_ACL))) {
        ok = fsetxattr(dest, name, value, (size_t)size, 0) == 0;
    } else if (ok) {
        // Never transplant privileged attributes. Accept a matching filesystem
        // label on the new inode, otherwise leave the source untouched.
        void *other = malloc(capacity);
        ok = other && fgetxattr(dest, name, other, capacity) == size &&
             !memcmp(value, other, (size_t)size);
        free(other);
    }
    free(value);
    return ok;
}

static int copy_metadata(int source, int dest) {
    // A sibling can inherit a default ACL even when the source has none.
    if (fgetxattr(dest, ACCESS_ACL, NULL, 0) >= 0) {
        if (fremovexattr(dest, ACCESS_ACL)) return 0;
    } else if (errno != ENODATA && errno != ENOTSUP) return 0;

    ssize_t size = flistxattr(source, NULL, 0);
    if (size < 0) return errno == ENOTSUP;
    if (!size) return 1;
    char *names = malloc((size_t)size);
    if (!names) return 0;
    int ok = flistxattr(source, names, (size_t)size) == size;
    for (char *name = names; ok && name < names + size; name += strlen(name) + 1)
        ok = copy_attribute(source, dest, name);
    free(names);
    return ok;
}
#elif defined(__APPLE__)
// Darwin merges inherited entries from the destination with explicit entries
// from the source. Compare the ordered binary ACLs, including inheritance flags.
static int same_acl(int source, int dest) {
    errno = 0;
    acl_t a = acl_get_fd(source);
    if (!a && errno != ENOENT) return 0;
    errno = 0;
    acl_t b = acl_get_fd(dest);
    int match = !a && !b && errno == ENOENT;
    if (a && b) {
        ssize_t size = acl_size(a);
        if (size > 0 && size == acl_size(b)) {
            void *left = malloc((size_t)size);
            void *right = malloc((size_t)size);
            match = left && right && acl_copy_ext(left, a, size) == size &&
                    acl_copy_ext(right, b, size) == size && !memcmp(left, right, (size_t)size);
            free(left);
            free(right);
        }
    }
    if (a) acl_free(a);
    if (b) acl_free(b);
    return match;
}

static int copy_metadata(int source, int dest) {
    return fcopyfile(source, dest, NULL, COPYFILE_XATTR) == 0;
}
#endif

// A successful native copy is not proof that every attribute was kept:
// e.g. the new inode may have acquired an unexpected inherited attribute.
// Compare the complete name set and each value on both held descriptors.
static ssize_t list_attributes(int fd, char *names, size_t size) {
#ifdef __APPLE__
    return flistxattr(fd, names, size, 0);
#else
    return flistxattr(fd, names, size);
#endif
}

static ssize_t get_attribute(int fd, const char *name, void *value, size_t size) {
#ifdef __APPLE__
    return fgetxattr(fd, name, value, size, 0, 0);
#else
    return fgetxattr(fd, name, value, size);
#endif
}

static int same_attributes(int source, int dest) {
    ssize_t size = list_attributes(source, NULL, 0);
    int source_error = errno;
    ssize_t other_size = list_attributes(dest, NULL, 0);
    if (size < 0)
        return source_error == ENOTSUP && other_size < 0 && errno == ENOTSUP;
    if (size != other_size) return 0;
    if (!size) return 1;
    // Names are unique, so equal total name bytes plus the presence of
    // every source name proves there are no extra destination names.
    char *names = malloc((size_t)size);
    if (!names) return 0;
    int ok = list_attributes(source, names, (size_t)size) == size;
    for (char *name = names; ok && name < names + size; name += strlen(name) + 1) {
        ssize_t length = get_attribute(source, name, NULL, 0);
        if (length < 0 || length != get_attribute(dest, name, NULL, 0)) {
            ok = 0;
            break;
        }
        size_t capacity = length ? (size_t)length : 1;
        void *a = malloc(capacity), *b = malloc(capacity);
        ok = a && b && get_attribute(source, name, a, capacity) == length &&
             get_attribute(dest, name, b, capacity) == length &&
             !memcmp(a, b, (size_t)length);
        free(a);
        free(b);
    }
    free(names);
    return ok;
}

static int same_revision(const struct stat *a, const struct stat *b) {
    if (a->st_dev != b->st_dev || a->st_ino != b->st_ino ||
        a->st_mode != b->st_mode || a->st_uid != b->st_uid ||
        a->st_gid != b->st_gid || a->st_nlink != b->st_nlink ||
        a->st_size != b->st_size) return 0;
#ifdef __APPLE__
    return a->st_ctimespec.tv_sec == b->st_ctimespec.tv_sec &&
           a->st_ctimespec.tv_nsec == b->st_ctimespec.tv_nsec &&
           a->st_mtimespec.tv_sec == b->st_mtimespec.tv_sec &&
           a->st_mtimespec.tv_nsec == b->st_mtimespec.tv_nsec;
#else
    return a->st_ctim.tv_sec == b->st_ctim.tv_sec &&
           a->st_ctim.tv_nsec == b->st_ctim.tv_nsec &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
           a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
#endif
}

static int stage(int source, int fd, const char *output,
                 const struct stat *original, struct stat *saved) {
#ifdef __linux__
    if (!copy_inode_flags(source, fd)) {
        close(fd);
        return ERR_UNSAFE_REPLACE;
    }
#elif defined(__APPLE__)
    // Refuse unexpected inherited access before writing any source bytes.
    if (fcopyfile(source, fd, NULL, COPYFILE_ACL) || !same_acl(source, fd)) {
        close(fd);
        return ERR_UNSAFE_REPLACE;
    }
#endif
    FILE *stream = fdopen(fd, "wb");
    if (!stream) {
        close(fd);
        return ERR_OPEN_OUTPUT;
    }
    size_t size = strlen(output);
    struct stat temp;
    int error = 0;
    if (fwrite(output, 1, size, stream) != size || fflush(stream) || fstat(fd, &temp))
        error = ERR_WRITE;
    // Install the ACL before widening the mode: group bits may be an ACL mask.
    else if (((temp.st_uid != original->st_uid || temp.st_gid != original->st_gid) &&
              fchown(fd, original->st_uid, original->st_gid)) ||
             !copy_metadata(source, fd) || fchmod(fd, original->st_mode & 01777))
        error = ERR_UNSAFE_REPLACE;
    // Record the intended revision before the flush. A metadata edit by an
    // external writer while fsync is pending must not become the baseline.
    else if (fstat(fd, &temp) || fsync(fd) || fstat(fd, saved))
        error = ERR_WRITE;
    else if (!same_revision(&temp, saved) ||
             (saved->st_mode & 07777) != (original->st_mode & 07777) ||
             saved->st_uid != original->st_uid || saved->st_gid != original->st_gid ||
             !same_attributes(source, fd))
        error = ERR_UNSAFE_REPLACE;
#ifdef __linux__
    if (!error && !same_inode_flags(source, fd)) error = ERR_UNSAFE_REPLACE;
#elif defined(__APPLE__)
    if (!error && !same_acl(source, fd)) error = ERR_UNSAFE_REPLACE;
#endif
    if (fclose(stream) && !error) error = ERR_WRITE;
    return error;
}

// Resolve the parent once and keep its original spelling for the last
// comparison before publishing. File operations stay relative to the handle.
static int parent_directory(const char *path, const char **name, char **parent_path) {
    const char *slash = strrchr(path, '/');
    *name = slash ? slash + 1 : path;
    char *parent = slash ? strndup(path, (size_t)(*name - path)) : strdup(".");
    if (!parent) fail(ERR_MEMORY);
#ifdef O_PATH
    int dir = open(parent, O_PATH | O_DIRECTORY);
#elif defined(O_SEARCH)
    int dir = open(parent, O_SEARCH | O_DIRECTORY);
#else
    int dir = open(parent, O_RDONLY | O_DIRECTORY);
#endif
    if (dir < 0) fail(ERR_OPEN_INPUT);
    *parent_path = parent;
    return dir;
}

static int protected_parent(int dir) {
    struct stat st;
    if (fstat(dir, &st) || (st.st_uid != geteuid() && st.st_uid != 0) ||
        ((st.st_mode & 0022) && !(st.st_mode & S_ISVTX))) return 0;
#ifdef __APPLE__
    // Darwin's extended ACLs are not represented by the group/mode bits.
    // Reject grants that can permit namespace or security changes, including
    // inheritable grants on the staged child. Other ACLs still go through the
    // ordinary, exact ACL comparison in stage().
    errno = 0;
    acl_t acl = acl_get_fd(dir);
    if (!acl) return errno == ENOENT || errno == ENOTSUP;
    acl_entry_t entry, last;
    int ok = !acl_get_entry(acl, ACL_LAST_ENTRY, &last) &&
             !acl_get_entry(acl, ACL_FIRST_ENTRY, &entry);
    while (ok) {
        acl_tag_t tag;
        acl_permset_t perms;
        if (acl_get_tag_type(entry, &tag) || acl_get_permset(entry, &perms) ||
            (tag != ACL_EXTENDED_ALLOW && tag != ACL_EXTENDED_DENY)) {
            ok = 0;
            break;
        }
        if (tag == ACL_EXTENDED_ALLOW &&
            (acl_get_perm_np(perms, ACL_DELETE) || acl_get_perm_np(perms, ACL_DELETE_CHILD) ||
             acl_get_perm_np(perms, ACL_WRITE_SECURITY) || acl_get_perm_np(perms, ACL_CHANGE_OWNER))) {
            ok = 0;
            break;
        }
        if (entry == last) break;
        if (acl_get_entry(acl, ACL_NEXT_ENTRY, &entry)) ok = 0;
    }
    acl_free(acl);
    return ok;
#else
    return 1;
#endif
}

static int same_parent(int dir, const char *path) {
    struct stat held, named;
    return !fstat(dir, &held) && !stat(path, &named) &&
           S_ISDIR(named.st_mode) && held.st_dev == named.st_dev && held.st_ino == named.st_ino;
}

// Keep the original staged inode open even when stage() closes its stream.
// If another directory writer substituted the name, never unlink that file.
static void discard_staged(int dir, const char *name, int fd) {
    struct stat held, named;
    if (!fstat(fd, &held) && !fstatat(dir, name, &named, AT_SYMLINK_NOFOLLOW) &&
        S_ISREG(named.st_mode) && named.st_dev == held.st_dev && named.st_ino == held.st_ino)
        unlinkat(dir, name, 0);
}

static int publish(int dir, const char *parent, const char *name, int source,
                   const struct stat *original, const char *snapshot, const char *output) {
    // A nonsticky shared directory allows another user to remove a stage
    // even when the file is private. Do not expose that publication race.
    if (!protected_parent(dir) || !same_parent(dir, parent)) return ERR_UNSAFE_REPLACE;
    unsigned long long nonce;
    if (getentropy(&nonce, sizeof(nonce))) return ERR_OPEN_OUTPUT;
    char temp[32];
    snprintf(temp, sizeof(temp), ".63-%016llx", nonce);
    int fd = openat(dir, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return ERR_OPEN_OUTPUT;
    struct stat saved;
    int stream = dup(fd);
    int error = stream < 0 ? ERR_OPEN_OUTPUT : stage(source, stream, output, original, &saved);
    if (!error && (!same_target(dir, temp, &saved, output) ||
                   !same_target(dir, name, original, snapshot) ||
                   !protected_parent(dir) || !same_parent(dir, parent)))
        error = ERR_UNSAFE_REPLACE;
    if (!error && renameat(dir, temp, dir, name)) error = ERR_RENAME;
    if (error) discard_staged(dir, temp, fd);
    close(fd);
    return error;
}

int format_in_place(const char *path) {
    const char *name;
    char *parent;
    int dir = parent_directory(path, &name, &parent);
    struct stat original;
    // Reject known special files before opening. Keep the descriptor check
    // and nonblocking open to cover a path changed after this lookup.
    if (fstatat(dir, name, &original, AT_SYMLINK_NOFOLLOW))
        fail(errno == ENOENT ? ERR_OPEN_INPUT : ERR_UNSAFE_REPLACE);
    if (!safe_target(&original)) fail(ERR_UNSAFE_REPLACE);
    int fd = openat(dir, name, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) fail(errno == ENOENT ? ERR_OPEN_INPUT : ERR_UNSAFE_REPLACE);
    if (fstat(fd, &original) || !safe_target(&original) || flock(fd, LOCK_EX | LOCK_NB))
        fail(ERR_UNSAFE_REPLACE);

    // read_source closes its stream. Keep the locked descriptor until publication.
    FILE *file = fdopen(dup(fd), "rb");
    if (!file) fail(ERR_OPEN_INPUT);
    guard_input_streams(file, 0);
    char *snapshot;
    char *output = format_source(file, &snapshot);
    int error = 0;
    if (output) {
        // Let the write report EFBIG so we can remove the staging file.
        if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR) fail(ERR_WRITE);
        error = publish(dir, parent, name, fd, &original, snapshot, output);
        free(snapshot);
        free(output);
    }
    close(fd);
    close(dir);
    free(parent);
    if (error) {
        // A retargeted path might now name an inherited diagnostic stream.
        char *paths[] = {(char *)path, NULL};
        guard_diagnostic_paths(paths);
        fail(error);
    }
    return 0;
}
