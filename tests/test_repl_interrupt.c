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
#include <termios.h>
#include <unistd.h>
#include "../src/vm.h"

static const char *mode;
static int fired;

static Diagnostic interrupt_parse(Program *program, const char *source) {
    Diagnostic d = parse_program(program, source);
    if (!fired && ((!strcmp(mode, "before-diagnostic") && d.code) ||
                   (!strcmp(mode, "before-diagnostic-retry") && d.code) ||
                   (!strcmp(mode, "empty-source") && !d.code && program->count == 1))) {
        fired = 1;
        raise(SIGINT);
    }
    return d;
}

static VMStatus interrupt_step(VM *vm) {
    VMStatus status = vm_step(vm);
    if (!fired && !strcmp(mode, "after-step") && status == VM_RUNNING) {
        fired = 1;
        raise(SIGINT);
    }
    return status;
}

static ssize_t interrupt_read(int fd, void *buf, size_t size) {
    static unsigned calls;
    ++calls;
    if ((!strcmp(mode, "flush-source") && calls == 2) ||
        ((!strcmp(mode, "flush-value") || !strcmp(mode, "cleanup-error")) && calls == 3)) {
        // Model VINTR after readiness but before the kernel enters read.
        // Let the real read run: it must not wait for the next command.
        if (tcflush(fd, TCIFLUSH)) return -1;
        fired = 1;
        raise(SIGINT);
    }
    int retry = !strcmp(mode, "veof-retry");
    int fail_read = !strcmp(mode, "veof-error");
    // In veof-consumed the prefix has already moved into line->data.
    if ((calls == 3 && (!strcmp(mode, "pending") || retry || fail_read)) ||
        (calls == 4 && !strcmp(mode, "veof-consumed"))) {
        // pselect reported a queued terminal value, but read was interrupted.
        fired = 1;
        raise(SIGINT);
        errno = EINTR;
        return -1;
    }
    // The next read inspects the queued record during cancellation.
    if (calls == 4 && retry) raise(SIGINT);
    if (calls == 4 && fail_read) {
        errno = EIO;
        return -1;
    }
    ssize_t n = read(fd, buf, size);
    if (calls == 3 && n > 0 && !strcmp(mode, "veof-read")) {
        fired = 1;
        raise(SIGINT);
    }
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
    if (fd == STDERR_FILENO && !strcmp(mode, "before-diagnostic-retry")) {
        static int calls;
        if (++calls == 1 && size > 2) return write(fd, buf, 2);
        if (calls == 2) {
            errno = EINTR;
            return -1;
        }
    }
    if (fd == STDERR_FILENO && !strcmp(mode, "diagnostic")) {
        static int calls;
        ++calls;
        if ((calls == 1 || calls == 4) && size > 2) {
            ssize_t n = write(fd, buf, 2);
            raise(SIGINT);
            return n;
        }
        if (calls == 2 || calls == 3) {
            fired = 1;
            raise(SIGINT);
            errno = EINTR;
            return -1;
        }
    }
    if (fd != STDERR_FILENO && !fired && !strcmp(mode, "write")) {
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

#ifdef __linux__
// The read hook above drains the line to model an interrupted syscall.
// Only intercept the subsequent cleanup performed by the REPL.
static int interrupt_flush(int fd, int queue) {
    static int attempts;
    if (fired && !strcmp(mode, "flush-value") && !attempts++) {
        errno = EINTR;
        return -1;
    }
    if (fired && !strcmp(mode, "cleanup-error")) {
        errno = EIO;
        return -1;
    }
    return tcflush(fd, queue);
}
#define tcflush interrupt_flush
#endif

#define fprintf interrupt_prompt
#define read interrupt_read
#define write interrupt_write
#define parse_program interrupt_parse
#define vm_step interrupt_step
#include "../src/repl.c"

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    mode = argv[1];
    int result = run_interactive(2);
    return fired ? result : 2;
}
