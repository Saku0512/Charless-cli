// Exercise the real publication path without timing two processes or adding
// fault-injection options to the installed CLI.
#include "../src/overwrite.c"
#include <assert.h>
#include <sys/mman.h>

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

int main(void) {
    char path[] = ".test-overwrite-XXXXXX";
    assert(mkdtemp(path));
    int dir = open(path, O_RDONLY | O_DIRECTORY);
    assert(dir >= 0);
    check_edit(dir, 0);
    check_edit(dir, 8192);
    check_edit(dir, 16384);
    assert(close(dir) == 0);
    assert(rmdir(path) == 0); // no staged files left behind
    puts("Mapped edit checks passed");
    return 0;
}
