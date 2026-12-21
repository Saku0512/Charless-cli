#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif
#include "run.h"
#include "utils.h"
#include "output_guard.h"
#include "vm.h"
#ifdef __linux__
#include "../runtime/linux_input.h"
#endif
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <string.h>

#define STEP_LIMIT 1000000

// Only the CLI owns stdin. Never let a VM read through a line boundary,
// including when the operand is malformed or the decoder skips whitespace.
static const unsigned char *operand;
#ifdef _WIN32
// Console control handlers run on a separate thread.
static volatile LONG interrupted;

static BOOL WINAPI interrupt_console(DWORD event) {
    if (event != CTRL_C_EVENT) return FALSE;
    InterlockedExchange(&interrupted, 1);
    return TRUE;
}

static int is_console(DWORD standard) {
    DWORD mode;
    return GetConsoleMode(GetStdHandle(standard), &mode);
}

static int standard_stream_available(DWORD standard, FILE *stream) {
    return GetFileType(GetStdHandle(standard)) != FILE_TYPE_UNKNOWN && _fileno(stream) >= 0;
}
#else
enum { SIGNAL_INTERRUPT = 1, TERMINAL_INTERRUPT };
static volatile sig_atomic_t interrupted;
// The single-threaded REPL needs at most one cancellable descriptor.
// Never close the caller's streams or change their shared status flags.
static volatile sig_atomic_t active_fd = -1;

static void release_io(void) {
    if (active_fd >= 0) {
        close(active_fd);
        active_fd = -1;
    }
}

// Publish the duplicate before checking interrupted. A subsequent SIGINT
// invalidates even an fd already passed as an argument to read or write.
static int prepare_io(int source) {
    static int owner = -1;
    if (owner != source) release_io();
    if (active_fd < 0) {
        owner = source;
        active_fd = fcntl(source, F_DUPFD_CLOEXEC, 3);
    }
    if (active_fd < 0 && !interrupted)
        return source == STDIN_FILENO ? ERR_READ : ERR_WRITE;
    return interrupted ? ERR_INTERRUPTED : 0;
}
#endif

static int interrupt_pending(void) {
#ifdef _WIN32
    return InterlockedCompareExchange(&interrupted, 0, 0) != 0;
#else
    return interrupted != 0;
#endif
}

static void clear_interrupt(void) {
#ifdef _WIN32
    InterlockedExchange(&interrupted, 0);
#else
    interrupted = 0;
#endif
}

static int read_operand(void) {
    return *operand ? *operand++ : EOF;
}

#ifndef _WIN32
static void interrupt(int sig) {
    (void)sig;
    interrupted = SIGNAL_INTERRUPT;
    // close is async-signal-safe. No other thread can reuse the descriptor
    // before the interrupted call returns.
    int saved = errno;
    release_io();
    errno = saved;
}

#ifdef __linux__
// VINTR is delivered by the kernel. kill/raise do not flush terminal input.
static void interrupt_with_origin(int sig, siginfo_t *info, void *context) {
    (void)context;
    interrupt(sig);
    if (info->si_code == SI_KERNEL) interrupted = TERMINAL_INTERRUPT;
}
#endif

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
#ifdef __linux__
    tcflag_t terminal_flags;
    int bad_record;
#endif
    unsigned char bytes[LINUX_CANONICAL_RECORD_LIMIT + 1];
    size_t next, end;
    int eof;
} Line;

// Own the read-ahead buffer so cancellation can discard just the current
// record without consuming any part of a following command.
static int read_byte(Line *line, int *c) {
    *c = EOF;
    if (interrupt_pending()) return ERR_INTERRUPTED;
    if (line->eof) return 0;
    while (line->next == line->end) {
#ifdef _WIN32
        int n = _read(_fileno(stdin), line->bytes, sizeof line->bytes);
        if (n <= 0 && interrupt_pending()) return ERR_INTERRUPTED;
#else
        int error = wait_for_input();
        if (error) return error;
        // VINTR can flush the terminal after pselect reports readiness.
        // A plain blocking read would then consume the next command.
        int fd = STDIN_FILENO;
        if (line->input_tty) {
            error = prepare_io(STDIN_FILENO);
            if (error) return error;
            fd = active_fd;
        }
        ssize_t n = read(fd, line->bytes, sizeof line->bytes);
#endif
        if (n < 0 && errno == EINTR && !interrupt_pending()) continue;
        if (n < 0) return interrupt_pending() ? ERR_INTERRUPTED : ERR_READ;
        if (!n) {
            line->eof = 1;
            return 0;
        }
        line->next = 0;
        line->end = (size_t)n;
#ifdef __linux__
        line->bad_record = linux_canonical_record_ambiguous(line->terminal_flags, line->end);
#endif
    }
#ifdef __linux__
    // Validate the whole kernel record, including one preserved by
    // cancellation, before a quoted LF can split it into apparent lines.
    if (line->bad_record) {
        if (interrupt_pending()) return ERR_INTERRUPTED;
        line->bad_record = 0;
        line->next = line->end;
        line->discard = 0;
        return ERR_TERMINAL_LINE;
    }
#endif
    *c = line->bytes[line->next++];
    return interrupt_pending() ? ERR_INTERRUPTED : 0;
}

#ifdef __linux__
static int terminal_flushed(const Line *line) {
    return interrupted == TERMINAL_INTERRUPT && (line->terminal_flags & ISIG) &&
           !(line->terminal_flags & NOFLSH);
}

// Linux canonical reads return at most one record. VEOF after text makes
// that text readable without LF; VEOF on an empty line returns zero bytes.
// Resolve the cancelled record here, never by skipping a future newline.
static int cancel_canonical_input(Line *line, int keep_complete_source) {
    line->discard = 0;
    for (;;) {
        // A second VINTR can also flush the queue between poll and read.
        // Use the same cancellable descriptor as ordinary terminal reads.
        if (terminal_flushed(line)) return ERR_INTERRUPTED;
        interrupted = 0;
        struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
        int ready = poll(&input, 1, 0);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (input.revents & POLLNVAL)) return ERR_READ;
        if (!ready) {
            // Only the unfinished edit buffer can remain. NOFLSH and an
            // external SIGINT leave it intact even when FIONREAD is zero.
            if (interrupted) continue;
            if (!tcflush(STDIN_FILENO, TCIFLUSH)) return ERR_INTERRUPTED;
            if (errno == EINTR) continue;
            return ERR_READ;
        }

        int error = prepare_io(STDIN_FILENO);
        if (error == ERR_INTERRUPTED) continue;
        if (error) return error;
        ssize_t n = read(active_fd, line->bytes, sizeof line->bytes);
        if (n < 0 && (errno == EINTR || (errno == EBADF && interrupted))) continue;
        if (n < 0) return ERR_READ;
        if (!n) {
            line->eof = 1;
            return ERR_INTERRUPTED;
        }
        int bad_record = linux_canonical_record_ambiguous(line->terminal_flags, (size_t)n);
        if (bad_record) {
            if (keep_complete_source) {
                // Never expose even a suffix of an ambiguous kernel record.
                // The next source read rejects the whole retained record.
                line->next = 0;
                line->end = (size_t)n;
                line->bad_record = 1;
            }
            return ERR_INTERRUPTED;
        }

        // A quoted LF is a REPL delimiter even though N_TTY can return
        // further logical lines in the same read. Apply the same first-LF
        // cancellation rule as for bytes already in the read-ahead buffer.
        unsigned char *lf = memchr(line->bytes, '\n', (size_t)n);
        if (lf) {
            line->next = keep_complete_source ? 0 : (size_t)(lf - line->bytes) + 1;
            line->end = (size_t)n;
            line->bad_record = 0;
            return ERR_INTERRUPTED;
        }
        // As in read_line, VEOF after text splits a read, not a line.
        // Without a terminal flush, VINTR leaves no marker in the queue.
        // The next available record can still be part of this same line.
        keep_complete_source = 0;
    }
}
#endif

static int discard_cancelled_input(Line *line, int c, int prompt) {
#ifdef __linux__
    if (line->bad_record) {
        // This record was already read in full. Don't consume another
        // record trying to find its newline after cancellation.
        line->bad_record = 0;
        line->next = line->end;
        line->discard = 0;
        return ERR_INTERRUPTED;
    }
#endif
    if (c == '\n') {
        line->discard = 0;
        return ERR_INTERRUPTED;
    }
#ifdef __linux__
    if (line->next == line->end) {
        if (terminal_flushed(line)) {
            line->discard = 0;
            return ERR_INTERRUPTED;
        }
        if (line->terminal_flags & ICANON) {
            // Only a fresh source prompt can retain a whole queued line.
            // A prefix may already be in line->data or in the current byte.
            int fresh_source = prompt == 69 && !line->size && c == EOF;
            return cancel_canonical_input(line, fresh_source);
        }
    }
#endif
    if (!line->discard && !line->size && c == EOF) {
        // A complete value can be queued while the terminal read itself is
        // interrupted. Don't interpret that value as the next command.
        if (!line->input_tty || prompt == 69) return ERR_INTERRUPTED;
        if (line->next == line->end) {
#ifndef _WIN32
            int pending = 0;
            if (!ioctl(STDIN_FILENO, FIONREAD, &pending) && pending > 0)
                line->discard = 1;
#endif
            return ERR_INTERRUPTED;
        }
    }
    while (line->next < line->end) {
        if (line->bytes[line->next++] == '\n') {
            line->discard = 0;
            return ERR_INTERRUPTED;
        }
    }
#ifdef __linux__
    // A read may have delivered a VEOF fragment just before SIGINT.
    if (line->terminal_flags & ICANON) return cancel_canonical_input(line, 0);
#endif
    // The terminal may already have flushed the rest on Ctrl+C. Only
    // non-terminal streams need to drain future bytes up to a delimiter.
    line->discard = !line->input_tty;
    return ERR_INTERRUPTED;
}

static int cancel_line(Line *line, int c, int prompt) {
    int status = discard_cancelled_input(line, c, prompt);
    clear_interrupt();
    return status;
}

// A line excludes its LF or CRLF. Keep the byte count to reject embedded NULs.
static int read_line(Line *line, int prompt) {
    line->size = 0;
#ifdef __linux__
    if (line->input_tty) {
        struct termios settings;
        while (tcgetattr(STDIN_FILENO, &settings))
            if (errno != EINTR) return ERR_READ;
        line->terminal_flags = settings.c_lflag;
    }
#endif
    if (line->prompt && (fprintf(stderr, "%d> ", prompt) < 0 || fflush(stderr))) {
        if (!interrupt_pending() || errno != EINTR) return ERR_WRITE;
        clearerr(stderr);
        return cancel_line(line, EOF, prompt);
    }
    for (;;) {
        int c;
        int error = read_byte(line, &c);
        if (error == ERR_INTERRUPTED) return cancel_line(line, c, prompt);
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
#ifdef __linux__
            // Check the raw line before stripping CR, trimming or executing 63.
            if ((line->terminal_flags & ICANON) && line->size >= LINUX_CANONICAL_RECORD_LIMIT)
                return ERR_TERMINAL_LINE;
#endif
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

// Keep pending bytes within one instruction and latch the first failure.
// For historical REPL interrupt semantics, a started but interrupted print
// still consumes its operand. A true sink failure leaves it on the stack.
static struct {
    unsigned char bytes[512];
    size_t used;
    int error;
} output;

static void flush_output(void) {
    size_t sent = 0;
#ifdef _WIN32
    static int binary_mode;
    if (!binary_mode) {
        if (!standard_stream_available(STD_OUTPUT_HANDLE, stdout) || !prepare_source_output(stdout)) {
            output.error = ERR_WRITE;
            output.used = 0;
            return;
        }
        binary_mode = 1;
    }
#else
    output.error = prepare_io(STDOUT_FILENO);
    if (output.error) {
        output.used = 0;
        return;
    }
#endif
    while (sent < output.used) {
        if (interrupt_pending()) {
            output.error = ERR_INTERRUPTED;
            break;
        }
#ifdef _WIN32
        int n = _write(_fileno(stdout), output.bytes + sent, (unsigned)(output.used - sent));
#else
        ssize_t n = write(active_fd, output.bytes + sent, output.used - sent);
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
    if (!output.error) {
        output.bytes[output.used++] = (unsigned char)c;
        if (output.used == sizeof output.bytes) flush_output();
    }
    return output.error && output.error != ERR_INTERRUPTED ? EOF : c;
}

static int finish_output(void *unused) {
    (void)unused;
    if (output.used && !output.error) flush_output();
    return output.error && output.error != ERR_INTERRUPTED ? EOF : 0;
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
        // Leave an interrupt at implicit EOF for the next source read.
        if (ins->position < ins->end_position && interrupt_pending()) {
            clear_interrupt();
            error = ERR_INTERRUPTED;
        } else if (steps == STEP_LIMIT && ins->opcode)
            error = ERR_INTERRUPTED;
        else if (ins->opcode >= 100 && ins->opcode <= 102)
            error = read_value(line, ins->opcode);
        if (error) {
            d = (Diagnostic){error, ins->opcode, ins->position};
            break;
        }
        VMStatus status = vm_step(vm);
        operand = NULL;
        if (output.error) {
            d = output.error == ERR_INTERRUPTED
                ? (Diagnostic){ERR_INTERRUPTED, ins->opcode, ins->position}
                : (Diagnostic){ERR_WRITE, 0, 0};
            if (d.code == ERR_INTERRUPTED) clear_interrupt();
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

// Finish reporting the current line before accepting another one. Unlike
// program output, a diagnostic must survive an interrupt without replaying
// any bytes already written. A broken sink is still fatal.
static int report_diagnostic(Diagnostic d) {
    char message[64];
    int len = snprintf(message, sizeof message, CHARLESS_DIAGNOSTIC_FORMAT,
                       d.code, d.opcode, d.position);
    if (len < 0 || (size_t)len >= sizeof message) return -1;
#ifndef _WIN32
    // The SIGINT handler closes a cancellable I/O duplicate. Release it
    // before locking stderr, in case stdout and stderr share a regular inode.
    release_io();
#endif
    int regular;
    if (!begin_guarded_record(stderr, (uintmax_t)len, &regular)) return -1;
    int ok = 1;
#ifdef _WIN32
    // Preserve the native diagnostic line endings.
    ok = fputs(message, stderr) >= 0 && !fflush(stderr);
#else
    size_t sent = 0;
    const int pending_interrupt = interrupt_pending();
    while (sent < (size_t)len) {
        ssize_t n = write(STDERR_FILENO, message + sent, (size_t)len - sent);
        if (n > 0) sent += (size_t)n;
        else if (n == 0 || errno != EINTR) { ok = 0; break; }
        // Consume interrupts during a write retry. An interrupt already
        // pending on entry still belongs to the next source read.
        if (sent < (size_t)len && !pending_interrupt) clear_interrupt();
    }
#endif
    return !finish_guarded_record(stderr, regular, ok);
}

int run_interactive(int argc) {
    if (!control_streams_safe()) return EXIT_FAILURE;
    if (argc != 2) fail(ERR_RUN_MODE);
    Line line = {0};
#ifdef _WIN32
    if (!standard_stream_available(STD_INPUT_HANDLE, stdin)) fail(ERR_READ);
    line.input_tty = is_console(STD_INPUT_HANDLE);
    line.prompt = line.input_tty && is_console(STD_ERROR_HANDLE);
    if (!line.input_tty && _setmode(_fileno(stdin), _O_BINARY) == -1)
        fail(ERR_READ);
    if (!SetConsoleCtrlHandler(interrupt_console, TRUE)) fail(ERR_READ);
#else
    line.input_tty = isatty(STDIN_FILENO);
    line.prompt = line.input_tty && isatty(STDERR_FILENO);
    struct sigaction action = {0};
#ifdef __linux__
    action.sa_sigaction = interrupt_with_origin;
    action.sa_flags = SA_SIGINFO;
#else
    action.sa_handler = interrupt;
#endif
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL)) fail(ERR_READ);
    if (!prepare_source_output(stdout)) fail(ERR_WRITE);
#endif

    VM *vm = vm_create(NULL, read_operand, write_output);
    if (vm) vm_set_output_flush(vm, finish_output);
    int result = EXIT_SUCCESS;
    for (;;) {
        Diagnostic d = {0};
        int status = vm ? read_line(&line, 69) : ERR_MEMORY;
        if (status == EOF) break;
        if (status) {
            d.code = status;
            if (status == ERR_TERMINAL_LINE) d.position = LINUX_CANONICAL_RECORD_LIMIT;
        } else {
            char *token;
            char *nul = memchr(line.data, 0, line.size);
            if (nul) d = (Diagnostic){ERR_DIGIT, 0, (size_t)(nul - line.data) + 1};
            else if (trimmed(&line, &token) == 2 && !memcmp(token, "63", 2)) {
                vm_destroy(vm);
                vm = vm_create(NULL, read_operand, write_output);
                if (vm) vm_set_output_flush(vm, finish_output);
            } else {
                d = execute_line(vm, &line);
            }
        }
        if (d.code && (report_diagnostic(d) || d.code == ERR_READ ||
                       d.code == ERR_WRITE || d.code == ERR_MEMORY)) {
            result = EXIT_FAILURE;
            break;
        }
    }
#ifdef _WIN32
    SetConsoleCtrlHandler(interrupt_console, FALSE);
#else
    release_io();
#endif
    vm_destroy(vm);
    free(line.data);
    return result;
}
