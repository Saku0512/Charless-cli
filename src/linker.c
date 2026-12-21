#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "diagnostic.h"
#include "linker.h"
#include "run.h"
#include "utils.h"

// Preserve an originally closed standard stream. In particular, the linker
// child redirects stdout/stderr, so neither can hold a stage descriptor.
static int nonstandard_fd(int fd) {
    if (fd < 0 || fd >= 3) return fd;
    int result = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    close(fd);
    return result;
}

static int same_inode(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           (a->st_mode & S_IFMT) == (b->st_mode & S_IFMT);
}

static int same_handle(int fd, const struct stat *info) {
    struct stat held;
    return fd >= 0 && !fstat(fd, &held) && same_inode(&held, info);
}

static int matches_entry(int fd, int parent, const char *name, int flags) {
    struct stat current;
    if (fstatat(parent, name, &current, flags))
        return fd < 0 && (errno == ENOENT || errno == ENOTDIR);
    return same_handle(fd, &current);
}

static int destination_matches(const CompileDestination *dest) {
    struct stat parent;
    // A changed ancestor or symlink must not turn an anchored rename into
    // a successful publication somewhere other than the requested path.
    return !stat(dest->parent_path, &parent) && same_handle(dest->parent, &parent) &&
           matches_entry(dest->leaf, dest->parent, dest->base, AT_SYMLINK_NOFOLLOW) &&
           matches_entry(dest->target, dest->parent, dest->base, 0);
}

void close_compile_destination(CompileDestination *dest) {
    if (dest->target >= 0 && dest->target != dest->leaf) close(dest->target);
    if (dest->leaf >= 0) close(dest->leaf);
    if (dest->source >= 0) close(dest->source);
    if (dest->parent >= 0) close(dest->parent);
    free(dest->parent_path);
    *dest = (CompileDestination)COMPILE_DESTINATION_INIT;
}

int prepare_compile_destination(CompileDestination *dest, int source,
                                const char *output, int assembly) {
    const char *slash = strrchr(output, '/');
    dest->path = output;
    dest->base = slash ? slash + 1 : output;
    dest->parent_path = slash ? strndup(output, (size_t)(slash - output + 1)) : strdup(".");
    if (!dest->parent_path) return ERR_MEMORY;
    dest->source = fcntl(source, F_DUPFD_CLOEXEC, 3);
    if (dest->source < 0) return ERR_OPEN_INPUT;
    dest->parent = nonstandard_fd(open(dest->parent_path, O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (dest->parent < 0)
        return assembly && (errno == ENOENT || errno == ENOTDIR) ? ERR_RENAME : ERR_OPEN_OUTPUT;

    // Inspect relative to the held parent, not the mutable path used to
    // resolve it. O_PATH pins an inode without opening even a special file.
    dest->leaf = nonstandard_fd(openat(dest->parent, dest->base, O_PATH | O_NOFOLLOW | O_CLOEXEC));
    if (dest->leaf < 0) {
        if (errno != ENOENT && errno != ENOTDIR) return ERR_OPEN_OUTPUT;
    } else {
        struct stat leaf;
        if (fstat(dest->leaf, &leaf)) return ERR_OPEN_OUTPUT;
        dest->target = dest->leaf;
        if (S_ISLNK(leaf.st_mode)) {
            dest->target = nonstandard_fd(openat(dest->parent, dest->base, O_PATH | O_CLOEXEC));
            if (dest->target < 0 && errno != ENOENT && errno != ENOTDIR) return ERR_OPEN_OUTPUT;
        }
        if (dest->target >= 0) {
            struct stat target;
            if (fstat(dest->target, &target)) return ERR_OPEN_OUTPUT;
            if (!S_ISREG(target.st_mode)) return ERR_OPEN_OUTPUT;
            // The path-based guards ran earlier; protect these actually
            // opened identities too, in case an ancestor changed since then.
            if (same_handle(STDERR_FILENO, &target)) {
                suppress_diagnostic_output();
                if (assembly) return ERR_SAME_FILE;
            }
            if (same_handle(STDOUT_FILENO, &target) || same_handle(dest->source, &target))
                return ERR_SAME_FILE;
        }
    }
    return destination_matches(dest) ? 0 : ERR_RENAME;
}

static int stage_matches(const CompileStage *stage) {
    struct stat handle, path;
    return stage->fd >= 0 && !fstat(stage->fd, &handle) &&
           !fstatat(stage->parent, stage->name, &path, AT_SYMLINK_NOFOLLOW) &&
           handle.st_dev == path.st_dev && handle.st_ino == path.st_ino &&
           S_ISDIR(path.st_mode) && path.st_uid == geteuid() &&
           (path.st_mode & 0777) == 0700;
}

// Takes ownership of the parent descriptor, including on failure.
static int create_stage(CompileStage *stage, int parent) {
    stage->parent = parent;
    if (stage->parent < 0) return ERR_OPEN_OUTPUT;

    struct stat info;
    // A directory writer can remove/replace a just-created private child in
    // the mkdir/open gap. Require owner protection (including sticky /tmp)
    // before making a stage, and keep the parent descriptor throughout.
    if (fstat(stage->parent, &info) ||
        (info.st_uid != geteuid() && info.st_uid != 0) ||
        ((info.st_mode & 0022) && !(info.st_mode & S_ISVTX))) goto invalid;

    char name[64];
    int n = snprintf(name, sizeof name, "/proc/self/fd/%d/.63-XXXXXX", stage->parent);
    if (n < 0 || (size_t)n >= sizeof name) goto invalid;
    // mkdtemp requests mode 0700 but an unusually restrictive umask can
    // remove owner access. This single-threaded compiler owns its umask.
    mode_t mask = umask(077);
    char *created = mkdtemp(name);
    umask(mask);
    if (!created) goto invalid;
    strcpy(stage->name, strrchr(name, '/') + 1);
    // O_PATH also works when the caller lacks read access to the parent.
    stage->fd = nonstandard_fd(openat(stage->parent, stage->name,
                                     O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (stage_matches(stage)) return 0;
    // Never remove a name that no longer identifies our opened directory.
    if (stage->fd >= 0) close(stage->fd);
    else if (!fstatat(stage->parent, stage->name, &info, AT_SYMLINK_NOFOLLOW) &&
             S_ISDIR(info.st_mode) && info.st_uid == geteuid() &&
             (info.st_mode & 0777) == 0700)
        unlinkat(stage->parent, stage->name, AT_REMOVEDIR);
invalid:
    close(stage->parent);
    *stage = (CompileStage)COMPILE_STAGE_INIT;
    return ERR_OPEN_OUTPUT;
}

int create_compile_stage(CompileStage *stage, const char *parent) {
    return create_stage(stage, nonstandard_fd(open(parent, O_PATH | O_DIRECTORY | O_CLOEXEC)));
}

int create_output_stage(CompileStage *stage, const CompileDestination *dest) {
    return create_stage(stage, fcntl(dest->parent, F_DUPFD_CLOEXEC, 3));
}

void remove_compile_stage(CompileStage *stage, const char *file) {
    if (stage->fd < 0) return;
    // Only unlink the file within the originally opened private directory.
    if (file) unlinkat(stage->fd, file, 0);
    // If a same-user process renamed the directory, do not remove its
    // substitute. Untrusted directory writers cannot rename a protected child.
    if (stage_matches(stage)) unlinkat(stage->parent, stage->name, AT_REMOVEDIR);
    close(stage->fd);
    close(stage->parent);
    *stage = (CompileStage)COMPILE_STAGE_INIT;
}

int publish_compile_stage(CompileStage *stage, const char *file, const CompileDestination *dest) {
    struct stat data, parent;
    if (!stage_matches(stage) || fstat(stage->parent, &parent) ||
        !same_handle(dest->parent, &parent) ||
        fstatat(stage->fd, file, &data, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(data.st_mode) || data.st_uid != geteuid() || data.st_nlink != 1)
        return ERR_RENAME;
    // Avoid writing a failure diagnostic into a newly redirected destination.
    char *paths[] = {(char *)dest->path, NULL};
    guard_diagnostic_paths(paths);
    if (!destination_matches(dest)) return ERR_RENAME;
    // Both ends of rename are relative to held descriptors. As with source
    // formatting, a concurrent writer can still race the final validation;
    // Linux renameat cannot compare-and-swap an existing destination inode.
    return renameat(stage->fd, file, dest->parent, dest->base) ? ERR_RENAME : 0;
}

static int run_linker(const CompileStage *input, const CompileStage *output) {
    if (!stage_matches(input) || !stage_matches(output)) return 0;
    // Keep external tool messages out of the numeric diagnostic stream.
    pid_t child = fork();
    if (child < 0) return 0;
    if (child == 0) {
        int sink = open("/dev/null", O_WRONLY);
        if (sink < 0 || dup2(sink, STDERR_FILENO) < 0 || dup2(sink, STDOUT_FILENO) < 0)
            _exit(1);
        if (sink > STDERR_FILENO) close(sink);
        // GCC and its descendants reopen input, output and intermediate files.
        // The two private directory descriptors must survive exec; even GCC's
        // own temporary object files must not use the caller's shared TMPDIR.
        char assembly[64], binary[64], tmp[64];
        snprintf(assembly, sizeof assembly, "/proc/self/fd/%d/input.s", input->fd);
        snprintf(binary, sizeof binary, "/proc/self/fd/%d/output", output->fd);
        snprintf(tmp, sizeof tmp, "/proc/self/fd/%d", output->fd);
        if (fcntl(input->fd, F_SETFD, 0) || fcntl(output->fd, F_SETFD, 0) ||
            setenv("TMPDIR", tmp, 1)) _exit(1);
        execlp("gcc", "gcc", assembly, "-o", binary, (char *)NULL);
        _exit(1);
    }

    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void link_assembly(CompileStage *input, const CompileDestination *dest) {
    CompileStage stage = COMPILE_STAGE_INIT;
    int error = create_output_stage(&stage, dest);
    if (error) fail(error);
    if (!run_linker(input, &stage)) error = ERR_LINK;
    else if (!stage_matches(input)) error = ERR_RENAME;
    else error = publish_compile_stage(&stage, "output", dest);
    remove_compile_stage(&stage, "output");
    if (error) fail(error);
    report_compile_status("Linking successful. Executable created: ", dest->path);
}
