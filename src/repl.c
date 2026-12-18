#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#endif
#include "run.h"
#include "utils.h"
#include "vm.h"
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <string.h>

#define STEP_LIMIT 1000000

// Only the CLI owns stdin. Never let a VM read through a line boundary,
// including when the operand is malformed or the decoder skips whitespace.
static const unsigned char *operand;
static volatile sig_atomic_t interrupted;
#ifndef _WIN32
// Private to the single-threaded REPL. Never change the flags of the
// caller's stdout or close it when cancelling a write.
static volatile sig_atomic_t writer = -1;
#endif

static int read_operand(void) {
    return *operand ? *operand++ : EOF;
}

static void interrupt(int sig) {
    (void)sig;
    interrupted = 1;
#ifndef _WIN32
    // close is async-signal-safe. A signal just before write invalidates
    // its descriptor; a signal during a blocked write interrupts the call.
    // No other thread can reuse the descriptor before write returns.
    int saved = errno;
    if (writer >= 0) {
        close(writer);
        writer = -1;
    }
    errno = saved;
#endif
}

#ifndef _WIN32
// Block SIGINT only between checking the flag and entering the wait. A signal
// delivered in that window must wake the REPL even if no more data arrives.
static int wait_for_input(void) {
    sigset_t mask, previous;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    if (sigprocmask(SIG_BLOCK, &mask, &previous)) return ERR_READ;
    int ready = 0;
    while (!interrupted) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(STDIN_FILENO, &set);
        ready = pselect(STDIN_FILENO + 1, &set, NULL, NULL, NULL, &previous);
        if (ready >= 0 || errno != EINTR) break;
    }
    if (sigprocmask(SIG_SETMASK, &previous, NULL)) return ERR_READ;
    if (interrupted) return ERR_INTERRUPTED;
    return ready > 0 ? 0 : ERR_READ;
}
#endif

typedef struct {
    char *data;
    size_t size, capacity;
    int input_tty, prompt, discard;
    unsigned char bytes[4096];
    size_t next, end;
    int eof;
} Line;

// Own the read-ahead buffer so cancellation can discard just the current
// record without consuming any part of a following command.
static int read_byte(Line *line, int *c) {
    *c = EOF;
    if (interrupted) return ERR_INTERRUPTED;
    if (line->eof) return 0;
    while (line->next == line->end) {
#ifdef _WIN32
        int n = _read(_fileno(stdin), line->bytes, sizeof line->bytes);
        if (interrupted && n <= 0) return ERR_INTERRUPTED;
#else
        int error = wait_for_input();
        if (error) return error;
        ssize_t n = read(STDIN_FILENO, line->bytes, sizeof line->bytes);
#endif
        if (n < 0 && errno == EINTR && !interrupted) continue;
        if (n < 0) return interrupted ? ERR_INTERRUPTED : ERR_READ;
        if (!n) {
            line->eof = 1;
            return 0;
        }
        line->next = 0;
        line->end = (size_t)n;
    }
    *c = line->bytes[line->next++];
    return interrupted ? ERR_INTERRUPTED : 0;
}

static void cancel_line(Line *line, int c, int prompt) {
    if (c == '\n') {
        line->discard = 0;
        return;
    }
    if (!line->discard && !line->size && c == EOF) {
        // A complete value can be queued while the terminal read itself is
        // interrupted. Don't interpret that value as the next command.
        if (!line->input_tty || prompt == 69) return;
        if (line->next == line->end) {
#ifndef _WIN32
            int pending = 0;
            if (!ioctl(STDIN_FILENO, FIONREAD, &pending) && pending > 0)
                line->discard = 1;
#endif
            return;
        }
    }
    while (line->next < line->end) {
        if (line->bytes[line->next++] == '\n') {
            line->discard = 0;
            return;
        }
    }
    // The terminal may already have flushed the rest on Ctrl+C. Only
    // non-terminal streams need to drain future bytes up to a delimiter.
    line->discard = !line->input_tty;
}

// A line excludes its LF or CRLF. Keep the byte count to reject embedded NULs.
static int read_line(Line *line, int prompt) {
    line->size = 0;
    if (line->prompt && (fprintf(stderr, "%d> ", prompt) < 0 || fflush(stderr))) {
        if (!interrupted || errno != EINTR) return ERR_WRITE;
        clearerr(stderr);
        cancel_line(line, EOF, prompt);
        return ERR_INTERRUPTED;
    }
    for (;;) {
        int c;
        int error = read_byte(line, &c);
        if (error == ERR_INTERRUPTED) cancel_line(line, c, prompt);
        if (error) return error;
        if (line->discard) {
            if (c == EOF) return EOF;
            if (c == '\n') line->discard = 0;
            continue;
        }
        if (c == EOF && !line->size) return EOF;
        if (line->size == line->capacity) {
            if (line->capacity > SIZE_MAX / 2) return ERR_MEMORY;
            size_t capacity = line->capacity ? line->capacity * 2 : 256;
            char *data = realloc(line->data, capacity);
            if (!data) return ERR_MEMORY;
            line->data = data;
            line->capacity = capacity;
        }
        if (c == EOF || c == '\n') {
            if (c == '\n' && line->size && line->data[line->size - 1] == '\r')
                --line->size;
            line->data[line->size] = 0;
            return 0;
        }
        line->data[line->size++] = (char)c;
    }
}

// Inspect whitespace without changing the source offsets used for jumps.
static size_t trimmed(const Line *line, char **token) {
    char *begin = line->data, *end = begin + line->size;
    while (begin < end && isspace((unsigned char)*begin)) ++begin;
    while (begin < end && isspace((unsigned char)end[-1])) --end;
    *token = begin;
    return (size_t)(end - begin);
}

static int read_value(Line *line, int op) {
    int status = read_line(line, op);
    if (status) return status == EOF ? ERR_INPUT : status;
    if (memchr(line->data, 0, line->size)) return ERR_INPUT;
    char *token;
    size_t n = trimmed(line, &token);
    token[n] = 0;
    // 100 and 102 use the VM's 1023-byte encoded token buffer.
    if (!n || (op != 101 && n > 1023)) return ERR_INPUT;
    for (size_t i = 0; i < n; ++i)
        if (isspace((unsigned char)token[i])) return ERR_INPUT;
    operand = (const unsigned char *)token;
    return 0;
}

// Keep pending bytes within one instruction. A VM output operation may call
// the callback again after a failure, so latch the first error until vm_step
// returns. Never flush an interrupted suffix on the next command.
static struct {
    unsigned char bytes[512];
    size_t used;
    int error;
} output;

static void flush_output(void) {
    size_t sent = 0;
#ifndef _WIN32
    if (writer < 0 && !interrupted) {
        writer = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
        if (writer < 0 && !interrupted) {
            output.error = ERR_WRITE;
            output.used = 0;
            return;
        }
    }
#endif
    while (sent < output.used) {
        if (interrupted) {
            output.error = ERR_INTERRUPTED;
            break;
        }
#ifdef _WIN32
        int n = _write(_fileno(stdout), output.bytes + sent, (unsigned)(output.used - sent));
#else
        ssize_t n = write(writer, output.bytes + sent, output.used - sent);
        if (n < 0 && errno == EBADF && interrupted) {
            output.error = ERR_INTERRUPTED;
            break;
        }
#endif
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            output.error = ERR_WRITE;
            break;
        }
        sent += (size_t)n;
    }
    output.used = 0;
}

static int write_output(int c) {
    if (output.error) return EOF;
    output.bytes[output.used++] = (unsigned char)c;
    if (output.used == sizeof output.bytes) flush_output();
    return output.error ? EOF : c;
}

// parse_program owns its copy, so runtime data can reuse the source buffer.
static Diagnostic execute_line(VM *vm, Line *line) {
    Program program;
    Diagnostic d = parse_program(&program, line->data);
    if (d.code) return d;
    vm_set_program(vm, &program);
    for (size_t steps = 0; ; ++steps) {
        const Instruction *ins = vm_instruction(vm);
        int error = 0;
        if (interrupted || (steps == STEP_LIMIT && ins->opcode))
            error = ERR_INTERRUPTED;
        else if (ins->opcode >= 100 && ins->opcode <= 102)
            error = read_value(line, ins->opcode);
        if (error) {
            d = (Diagnostic){error, ins->opcode, ins->position};
            break;
        }
        VMStatus status = vm_step(vm);
        operand = NULL;
        if (output.used) flush_output();
        if (output.error) {
            d = output.error == ERR_INTERRUPTED
                ? (Diagnostic){ERR_INTERRUPTED, ins->opcode, ins->position}
                : (Diagnostic){ERR_WRITE, 0, 0};
            output.error = 0;
            break;
        }
        if (status != VM_RUNNING) {
            d = vm_location(vm);
            break;
        }
    }
    vm_set_program(vm, NULL);
    free_program(&program);
    return d;
}

int run_interactive(int argc) {
    if (argc != 2) fail(ERR_RUN_MODE);
    Line line = {0};
#ifdef _WIN32
    line.input_tty = _isatty(_fileno(stdin));
    line.prompt = line.input_tty && _isatty(_fileno(stderr));
    if (!line.input_tty && _setmode(_fileno(stdin), _O_BINARY) == -1)
        fail(ERR_READ);
    if (signal(SIGINT, interrupt) == SIG_ERR) fail(ERR_READ);
#else
    line.input_tty = isatty(STDIN_FILENO);
    line.prompt = line.input_tty && isatty(STDERR_FILENO);
    struct sigaction action = {0};
    action.sa_handler = interrupt;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL)) fail(ERR_READ);
#endif
    if (!prepare_source_output(stdout)) fail(ERR_WRITE);

    VM *vm = vm_create(NULL, read_operand, write_output);
    int result = EXIT_SUCCESS;
    for (;;) {
        Diagnostic d = {0};
        int status = vm ? read_line(&line, 69) : ERR_MEMORY;
        if (status == EOF) break;
        if (status) {
            d.code = status;
        } else {
            char *token;
            char *nul = memchr(line.data, 0, line.size);
            if (nul) d = (Diagnostic){ERR_DIGIT, 0, (size_t)(nul - line.data) + 1};
            else if (trimmed(&line, &token) == 2 && !memcmp(token, "63", 2)) {
                vm_destroy(vm);
                vm = vm_create(NULL, read_operand, write_output);
            } else {
                d = execute_line(vm, &line);
            }
        }
        if (d.code == ERR_INTERRUPTED && interrupted) {
            interrupted = 0;
#ifdef _WIN32
            signal(SIGINT, interrupt);
#endif
        }
        if (d.code && (fprintf(stderr, CHARLESS_DIAGNOSTIC_FORMAT,
                              d.code, d.opcode, d.position) < 0 || fflush(stderr) ||
                       d.code == ERR_READ || d.code == ERR_WRITE || d.code == ERR_MEMORY)) {
            result = EXIT_FAILURE;
            break;
        }
    }
#ifndef _WIN32
    if (writer >= 0) close(writer);
    writer = -1;
#endif
    vm_destroy(vm);
    free(line.data);
    return result;
}
