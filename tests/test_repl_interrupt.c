// Force signals at the syscall boundaries without hooks in the installed CLI.
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

static const char *mode;
static int fired;

static ssize_t interrupt_read(int fd, void *buf, size_t size) {
    static unsigned calls;
    if (!strcmp(mode, "pending") && ++calls == 3) {
        // pselect reported a queued terminal value, but read was interrupted.
        fired = 1;
        raise(SIGINT);
        errno = EINTR;
        return -1;
    }
    ssize_t n = read(fd, buf, size);
    if (!fired && n == 4 && !memcmp(buf, "263\n", 4)) {
        // Optionally include the following line in the same read-ahead buffer.
        if (!strcmp(mode, "read-ahead")) {
            ssize_t more = read(fd, (char *)buf + n, size - (size_t)n);
            if (more <= 0) return -1;
            n += more;
        }
        fired = 1;
        raise(SIGINT);
    }
    return n;
}

static ssize_t interrupt_write(int fd, const void *buf, size_t size) {
    if (!fired && !strcmp(mode, "write")) {
        fired = 1;
        raise(SIGINT);
    }
    return write(fd, buf, size);
}

static int interrupt_prompt(FILE *stream, const char *format, ...) {
    va_list args;
    va_start(args, format);
    if (!fired && !strcmp(mode, "prompt") && !strcmp(format, "%d> ")) {
        va_end(args);
        fired = 1;
        raise(SIGINT);
        errno = EINTR;
        return -1;
    }
    int n = vfprintf(stream, format, args);
    va_end(args);
    return n;
}

#define fprintf interrupt_prompt
#define read interrupt_read
#define write interrupt_write
#include "../src/repl.c"

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    mode = argv[1];
    int result = run_interactive(2);
    return fired ? result : 2;
}
