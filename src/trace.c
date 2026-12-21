// The debugger alone owns control stdin. VM input is an explicitly framed
// byte queue, so a blocked input instruction never blocks the control loop.
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <poll.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#endif
#include "run.h"
#include "vm.h"
#ifdef __linux__
#include "../runtime/linux_input.h"
#endif
#include "utils.h"
#include "output_guard.h"
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <string.h>

#define LINE_MAX_BYTES 4094
#define PAGE_MAX 256

typedef struct {
    unsigned char *data;
    size_t start, end, capacity, scan;
    int token, ready, eof;
} Input;

typedef struct {
    char line[LINE_MAX_BYTES + 1];
    size_t length;
    int overflow, eof;
    unsigned char chunk[LINUX_CANONICAL_RECORD_LIMIT + 1];
    size_t next, end;
#ifdef _WIN32
    HANDLE handle;
    int console;
    WCHAR key;
    WORD repeat;
#endif
} Control;

typedef struct {
    const Program *program;
    VM *vm;
    unsigned char *breaks;
    Input input;
    Control control;
    VMStatus status;
    int mode, waiting, quit, fatal;
} Trace;

enum { PAUSED, STEP, CONTINUE };
enum { NO_LINE, LINE, CONTROL_EOF, CONTROL_ERROR, BAD_LINE, BAD_TERMINAL_RECORD };

// vm_create callbacks have no context pointer; only one session lives in a
// CLI process. No worker thread executes VM instructions or reads state.
static Input *active_input;
static int output_ready;

static int read_program_byte(void) {
    return active_input->start < active_input->end
        ? active_input->data[active_input->start++] : EOF;
}

static int write_program_byte(int c) {
    return output_ready ? putchar(c) : EOF;
}

static int flush_program(void *unused) {
    (void)unused;
    return fflush(stdout);
}

// The VM's three input instructions read whitespace-delimited tokens. Do not
// synthesize EOF at a packet boundary. Readiness scans each byte at most once
// until the VM consumes input; actual interpretation remains in the VM.
static int input_ready(Input *input) {
    if (input->eof || input->ready) return 1;
    while (input->scan < input->end) {
        int c = input->data[input->scan++];
        if (c == ' ' || (c >= '\t' && c <= '\r')) {
            if (input->token) return input->ready = 1;
        } else input->token = 1;
    }
    return 0;
}

static int hex_digit(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int append_input(Input *input, const char *hex) {
    size_t n = strlen(hex);
    if (input->eof || !n || n % 2) return ERR_RUN_MODE;
    for (size_t i = 0; i < n; ++i)
        if (hex_digit((unsigned char)hex[i]) < 0) return ERR_RUN_MODE;
    n /= 2;
    if (input->start) {
        memmove(input->data, input->data + input->start, input->end - input->start);
        input->end -= input->start;
        input->scan -= input->start;
        input->start = 0;
    }
    if (n > SIZE_MAX - input->end) return ERR_MEMORY;
    size_t needed = input->end + n;
    if (needed > input->capacity) {
        size_t capacity = input->capacity ? input->capacity : 256;
        while (capacity < needed) {
            if (capacity > SIZE_MAX / 2) { capacity = needed; break; }
            capacity *= 2;
        }
        unsigned char *data = realloc(input->data, capacity);
        if (!data) return ERR_MEMORY;
        input->data = data;
        input->capacity = capacity;
    }
    for (size_t i = 0; i < n; ++i)
        input->data[input->end++] = (unsigned char)(hex_digit(hex[2*i]) * 16 + hex_digit(hex[2*i+1]));
    return 0;
}

static int emit(Trace *t, const char *format, ...) {
    if (t->fatal == ERR_WRITE) return 0;
    va_list args, copy;
    va_start(args, format);
    va_copy(copy, args);
    int length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    int regular, ok = 0;
    if (length >= 0 && begin_guarded_record(stderr, (uintmax_t)length, &regular)) {
        ok = vfprintf(stderr, format, args) == length && !fflush(stderr);
        ok = finish_guarded_record(stderr, regular, ok);
    }
    va_end(args);
    if (!ok) {
        t->fatal = ERR_WRITE;
        return 0;
    }
    return 1;
}

static void diag(Trace *t, int code, int op, size_t pos) {
    emit(t, CHARLESS_DIAGNOSTIC_FORMAT, code, op, pos);
}

static void stop(Trace *t, const char *reason) {
    const Instruction *ins = vm_instruction(t->vm);
    t->mode = PAUSED;
    t->waiting = 0;
    emit(t, "74 stop %s %zu %03d\n", reason, ins->position, ins->opcode);
}

// Read a bounded chunk only when ready. On Windows a pipe handle itself is
// not a readiness event; PeekNamedPipe distinguishes data from idle/EOF.
// Console input uses key records rather than a blocking line-mode ReadFile.
#ifdef _WIN32
static void echo_console(const WCHAR *text, DWORD length) {
    HANDLE out = GetStdHandle(STD_ERROR_HANDLE);
    DWORD mode, written;
    if (GetConsoleMode(out, &mode)) WriteConsoleW(out, text, length, &written, NULL);
}
#endif

static int fill_control(Control *c, int wait) {
#ifdef _WIN32
    for (;;) {
        if (c->console) {
            DWORD count;
            if (!c->repeat) {
                if (!GetNumberOfConsoleInputEvents(c->handle, &count)) return CONTROL_ERROR;
                if (count) {
                    INPUT_RECORD record;
                    if (!ReadConsoleInputW(c->handle, &record, 1, &count)) return CONTROL_ERROR;
                    if (count && record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown) {
                        c->key = record.Event.KeyEvent.uChar.UnicodeChar;
                        c->repeat = record.Event.KeyEvent.wRepeatCount;
                    }
                    if (!c->repeat || !c->key) {
                        c->repeat = 0;
                        if (!wait) return NO_LINE;
                        continue;
                    }
                }
            }
            if (c->repeat) {
                WCHAR w = c->key;
                --c->repeat;
                if (w == 26 && !c->length && !c->overflow) return CONTROL_EOF;
                if (w == '\b') {
                    if (c->length && !c->overflow) {
                        --c->length;
                        echo_console(L"\b \b", 3);
                    }
                } else {
                    if (w == '\r') echo_console(L"\r\n", 2);
                    else if (w >= 32 && w <= 126) echo_console(&w, 1);
                    c->chunk[0] = w == '\r' ? '\n' : w <= 127 ? (unsigned char)w : 0;
                    c->next = 0; c->end = 1;
                    return LINE;
                }
                if (!wait) return NO_LINE;
                continue;
            }
        } else {
            DWORD available = sizeof c->chunk, count;
            DWORD type = GetFileType(c->handle);
            if (type == FILE_TYPE_PIPE) {
                if (!PeekNamedPipe(c->handle, NULL, 0, NULL, &available, NULL)) {
                    DWORD e = GetLastError();
                    return e == ERROR_BROKEN_PIPE || e == ERROR_NO_DATA ? CONTROL_EOF : CONTROL_ERROR;
                }
            } else if (type != FILE_TYPE_DISK && type != FILE_TYPE_CHAR) return CONTROL_ERROR;
            if (available) {
                DWORD size = available < sizeof c->chunk ? available : sizeof c->chunk;
                if (!ReadFile(c->handle, c->chunk, size, &count, NULL)) {
                    DWORD e = GetLastError();
                    return e == ERROR_BROKEN_PIPE || e == ERROR_HANDLE_EOF ? CONTROL_EOF : CONTROL_ERROR;
                }
                if (!count) return CONTROL_EOF;
                c->next = 0; c->end = count;
                return LINE;
            }
        }
        if (!wait) return NO_LINE;
        Sleep(10);
    }
#else
    struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
    int ready = poll(&p, 1, wait ? -1 : 0);
    if (ready < 0) return errno == EINTR ? NO_LINE : CONTROL_ERROR;
    if (!ready) return NO_LINE;
    if (p.revents & POLLNVAL) return CONTROL_ERROR;
#ifdef __linux__
    struct termios settings;
    tcflag_t flags = tcgetattr(STDIN_FILENO, &settings) ? 0 : settings.c_lflag;
#endif
    ssize_t n = read(STDIN_FILENO, c->chunk, sizeof c->chunk);
    if (n < 0) return errno == EINTR || errno == EAGAIN ? NO_LINE : CONTROL_ERROR;
    if (!n) return CONTROL_EOF;
#ifdef __linux__
    if (linux_canonical_record_ambiguous(flags, (size_t)n)) {
        // Discard the whole kernel record, not a prefix up to a quoted LF.
        // A previously buffered VEOF fragment cannot complete a command
        // with any part of this rejected record.
        c->length = 0;
        c->overflow = 0;
        return BAD_TERMINAL_RECORD;
    }
#endif
    c->next = 0; c->end = (size_t)n;
    return LINE;
#endif
}

static int finish_line(Control *c) {
    int bad = c->overflow || memchr(c->line, 0, c->length) != NULL;
    if (c->length && c->line[c->length - 1] == '\r') --c->length;
    c->line[c->length] = 0;
    c->length = 0;
    c->overflow = 0;
    return bad ? BAD_LINE : LINE;
}

static int control_line(Control *c, int wait) {
    if (c->eof) return CONTROL_EOF;
    if (c->next == c->end) {
        int r = fill_control(c, wait);
        if (r == CONTROL_EOF) {
            c->eof = 1;
            return c->length || c->overflow ? finish_line(c) : CONTROL_EOF;
        }
        if (r != LINE) return r;
    }
    while (c->next < c->end) {
        unsigned char b = c->chunk[c->next++];
        if (b == '\n') return finish_line(c);
        if (c->length == LINE_MAX_BYTES) c->overflow = 1;
        else c->line[c->length++] = (char)b;
    }
    return NO_LINE;
}

static int decimal_arg(const char *s, uint64_t *value) {
    if (!s || !*s) return 0;
    uint64_t n = 0;
    do {
        if (*s < '0' || *s > '9') return 0;
        unsigned d = (unsigned)(*s - '0');
        if (n > (UINT64_MAX - d) / 10) return 0;
        n = n * 10 + d;
    } while (*++s);
    *value = n;
    return 1;
}

static size_t breakpoint_index(const Program *program, uint64_t pos) {
    size_t lo = 0, hi = program->count - 1; // Do not set a breakpoint at implicit EOF.
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (program->items[mid].position < pos) lo = mid + 1;
        else hi = mid;
    }
    return lo + 1 < program->count && program->items[lo].position == pos ? lo : SIZE_MAX;
}

static int snapshot(Trace *t, const char *kind, uint64_t index) {
    size_t needed = !strcmp(kind, "stack") ? vm_stack(t->vm, (size_t)index, NULL, 0)
        : !strcmp(kind, "var") ? vm_variable(t->vm, (size_t)index, NULL, 0)
        : vm_cell(t->vm, index, NULL, 0);
    if (!needed) return 0;
    char *value = malloc(needed);
    if (!value) { t->fatal = ERR_MEMORY; return 0; }
    if (!strcmp(kind, "stack")) vm_stack(t->vm, (size_t)index, value, needed);
    else if (!strcmp(kind, "var")) vm_variable(t->vm, (size_t)index, value, needed);
    else vm_cell(t->vm, index, value, needed);
    emit(t, "74 %s %" PRIu64 " %s\n", kind, index, value);
    free(value);
    return 1;
}

static int range(Trace *t, const char *cmd, char **args, size_t argc) {
    uint64_t start = 0, count = 16;
    if (argc != 1 && argc != 3) return ERR_RUN_MODE;
    if (argc == 3 && (!decimal_arg(args[1], &start) || !decimal_arg(args[2], &count)))
        return ERR_RUN_MODE;
    if (count > PAGE_MAX || !count || start > UINT64_MAX - (count - 1)) return ERR_RUN_MODE;
    if (!strcmp(cmd, "cell")) {
        if (argc != 3) return ERR_RUN_MODE;
        // A range must stay inside a single live block; validate before emitting.
        if (!vm_cell(t->vm, start, NULL, 0) ||
            (start >> 32) != ((start + count - 1) >> 32) ||
            !vm_cell(t->vm, start + count - 1, NULL, 0)) return ERR_HEAP_ADDRESS;
        for (uint64_t i = 0; i < count && !t->fatal; ++i) snapshot(t, "cell", start + i);
    } else {
        if (start > SIZE_MAX) return ERR_RUN_MODE;
        if (!strcmp(cmd, "stack")) {
            size_t depth = vm_depth(t->vm);
            if (start > depth) return ERR_RUN_MODE;
            emit(t, "74 depth %zu\n", depth);
            if (count > depth - (size_t)start) count = depth - (size_t)start;
            for (uint64_t i = 0; i < count && !t->fatal; ++i) snapshot(t, "stack", start + i);
        } else if (!strcmp(cmd, "vars")) {
            if (start >= MEMORY_SIZE || count > MEMORY_SIZE - start) return ERR_VARIABLE_ID;
            for (uint64_t i = 0; i < count && !t->fatal; ++i) snapshot(t, "var", start + i);
        } else {
            for (uint64_t i = 0; i < count && !t->fatal; ++i) {
                if (start + i > SIZE_MAX) break;
                uint32_t cells;
                uint64_t base = vm_block(t->vm, (size_t)(start + i), &cells);
                if (!base) break;
                emit(t, "74 block %" PRIu64 " %" PRIu64 " %" PRIu32 "\n", start + i, base, cells);
            }
        }
    }
    if (!t->fatal) emit(t, "74 end\n");
    return 0;
}

static void restart(Trace *t) {
    VM *next = vm_create(t->program, read_program_byte, write_program_byte);
    if (!next) { t->fatal = ERR_MEMORY; return; }
    vm_set_output_flush(next, flush_program);
    vm_destroy(t->vm);
    t->vm = next;
    t->status = VM_RUNNING;
    t->input.start = t->input.end = t->input.scan = 0;
    t->input.token = t->input.ready = t->input.eof = 0;
    stop(t, "start");
}

static int command(Trace *t) {
    char *args[4], *p = t->control.line;
    size_t argc = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (argc == sizeof args / sizeof *args) return ERR_RUN_MODE;
        args[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        if (*p) *p++ = 0;
    }
    if (!argc) return ERR_RUN_MODE;
    const char *cmd = args[0];
#define IS(x) (!strcmp(cmd, x))
    if (argc == 1 && IS("quit")) { t->quit = 1; return 0; }
    if (argc == 1 && IS("pause")) {
        if (t->status != VM_RUNNING) return ERR_RUN_MODE;
        stop(t, "pause"); return 0;
    }
    if (argc == 2 && IS("input")) {
        if (t->status != VM_RUNNING) return ERR_RUN_MODE;
        int err = append_input(&t->input, args[1]);
        if (err) return err;
        emit(t, "74 ok input\n"); return 0;
    }
    if (argc == 1 && IS("eof")) {
        if (t->status != VM_RUNNING || t->input.eof) return ERR_RUN_MODE;
        t->input.eof = 1; emit(t, "74 ok eof\n"); return 0;
    }
    if (t->mode != PAUSED) return ERR_RUN_MODE;
    if (argc == 1 && IS("restart")) { restart(t); return 0; }
    if (argc == 1 && (IS("step") || IS("continue"))) {
        if (t->status != VM_RUNNING) return ERR_RUN_MODE;
        t->mode = IS("step") ? STEP : CONTINUE; return 0;
    }
    if (argc == 1 && IS("status")) {
        const Instruction *ins = vm_instruction(t->vm);
        emit(t, "74 status %zu %03d %zu\n", ins->position, ins->opcode, vm_depth(t->vm));
        return 0;
    }
    if (argc == 2 && (IS("break") || IS("delete"))) {
        uint64_t pos;
        if (!decimal_arg(args[1], &pos)) return ERR_RUN_MODE;
        size_t index = breakpoint_index(t->program, pos);
        if (index == SIZE_MAX) return ERR_JUMP_TARGET;
        t->breaks[index] = IS("break");
        emit(t, "74 ok %s\n", cmd); return 0;
    }
    if (IS("stack") || IS("vars") || IS("heap") || IS("cell"))
        return range(t, cmd, args, argc);
#undef IS
    return ERR_RUN_MODE;
}

static void advance(Trace *t) {
    const Instruction *ins = vm_instruction(t->vm);
    if (ins->opcode >= 100 && ins->opcode <= 102 && !input_ready(&t->input)) {
        if (!t->waiting) emit(t, "74 stop input %zu %03d\n", ins->position, ins->opcode);
        t->waiting = 1;
        return;
    }
    t->waiting = 0;
    t->status = vm_step(t->vm);
    t->input.scan = t->input.start;
    t->input.token = t->input.ready = 0;
    if (t->status == VM_ERROR) {
        Diagnostic d = vm_location(t->vm);
        stop(t, "error");
        if (d.code == ERR_WRITE) diag(t, d.code, 0, 0);
        else diag(t, d.code, d.opcode, d.position);
    } else if (t->status == VM_HALTED) {
        stop(t, ins->position == ins->end_position ? "eof" : "halt");
    } else if (t->mode == STEP) {
        stop(t, "step");
    } else if (t->breaks[vm_instruction(t->vm) - t->program->items]) {
        stop(t, "break");
    }
}

int trace_program(const Program *program) {
    if (!control_streams_safe()) return EXIT_FAILURE;
    Trace t = {.program = program};
#ifdef _WIN32
    t.control.handle = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    t.control.console = GetConsoleMode(t.control.handle, &mode);
    if (GetFileType(t.control.handle) == FILE_TYPE_UNKNOWN || _fileno(stdin) < 0)
        fail(ERR_READ);
    output_ready = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN &&
        _fileno(stdout) >= 0 && _setmode(_fileno(stdout), _O_BINARY) != -1;
#else
    output_ready = 1;
#endif
    active_input = &t.input;
    t.breaks = calloc(program->count, 1);
    if (!t.breaks) t.fatal = ERR_MEMORY;
    if (!t.fatal) restart(&t);
    while (!t.quit && !t.fatal) {
        // Idle or waiting for a program token: sleep until control input.
        // Running: check control before each instruction, including loops.
        int r = control_line(&t.control, t.mode == PAUSED || t.waiting);
        if (r == CONTROL_EOF) break;
        if (r == CONTROL_ERROR) { t.fatal = ERR_READ; break; }
        int err = r == LINE ? command(&t) : r == BAD_LINE ? ERR_RUN_MODE : 0;
        if (err == ERR_MEMORY) t.fatal = err;
        else if (err) diag(&t, err, 0, 0);
        else if (r == BAD_TERMINAL_RECORD)
            diag(&t, ERR_TERMINAL_LINE, 0, LINUX_CANONICAL_RECORD_LIMIT);
        if (!t.quit && !t.fatal && t.mode != PAUSED) advance(&t);
    }
    if (t.fatal && t.fatal != ERR_WRITE) diag(&t, t.fatal, 0, 0);
    int result = t.fatal || t.status == VM_ERROR ? EXIT_FAILURE : EXIT_SUCCESS;
    vm_destroy(t.vm);
    free(t.breaks);
    free(t.input.data);
    active_input = NULL;
    return result;
}
