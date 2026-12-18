#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#endif
#include "run.h"
#include "utils.h"
#include "vm.h"
#include <ctype.h>
#include <signal.h>
#include <string.h>

#define STEP_LIMIT 1000000

// Only the CLI owns stdin. Never let a VM read through a line boundary,
// including when the operand is malformed or the decoder skips whitespace.
static const unsigned char *operand;
static volatile sig_atomic_t interrupted;

static int read_operand(void) {
    return *operand ? *operand++ : EOF;
}

static void interrupt(int sig) {
    (void)sig;
    interrupted = 1;
}

typedef struct {
    char *data;
    size_t size, capacity;
    int terminal;
} Line;

// A line excludes its LF or CRLF. Keep the byte count to reject embedded NULs.
static int read_line(Line *line, int prompt) {
    if (fflush(stdout) || ferror(stdout)) return ERR_WRITE;
    if (line->terminal && (fprintf(stderr, "%d> ", prompt) < 0 || fflush(stderr)))
        return ERR_WRITE;
    line->size = 0;
    for (;;) {
        int c = interrupted ? EOF : getchar();
        if (interrupted) {
            clearerr(stdin);
            return ERR_INTERRUPTED;
        }
        if (c == EOF && ferror(stdin)) return ERR_READ;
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
        if (ferror(stdout)) {
            d = (Diagnostic){ERR_WRITE, ins->opcode, ins->position};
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
    line.terminal = _isatty(_fileno(stdin)) && _isatty(_fileno(stderr));
    if (!_isatty(_fileno(stdin)) && _setmode(_fileno(stdin), _O_BINARY) == -1)
        fail(ERR_READ);
    if (signal(SIGINT, interrupt) == SIG_ERR) fail(ERR_READ);
#else
    line.terminal = isatty(STDIN_FILENO) && isatty(STDERR_FILENO);
    struct sigaction action = {0};
    action.sa_handler = interrupt;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL)) fail(ERR_READ);
#endif
    if (!prepare_source_output(stdout)) fail(ERR_WRITE);

    VM *vm = vm_create(NULL, read_operand, putchar);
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
                vm = vm_create(NULL, read_operand, putchar);
            } else {
                d = execute_line(vm, &line);
            }
        }
        if (interrupted) {
            interrupted = 0;
#ifdef _WIN32
            signal(SIGINT, interrupt);
#endif
        }
        if (fflush(stdout) || ferror(stdout)) d = (Diagnostic){ERR_WRITE, 0, 0};
        if (d.code && (fprintf(stderr, CHARLESS_DIAGNOSTIC_FORMAT,
                              d.code, d.opcode, d.position) < 0 || fflush(stderr) ||
                       d.code == ERR_READ || d.code == ERR_WRITE || d.code == ERR_MEMORY)) {
            result = EXIT_FAILURE;
            break;
        }
    }
    vm_destroy(vm);
    free(line.data);
    return result;
}
