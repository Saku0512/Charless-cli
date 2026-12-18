#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "run.h"
#include "vm.h"
#include "utils.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

char *read_source(FILE *file) {
    if (!file) fail(ERR_OPEN_INPUT);
    if (fseek(file, 0, SEEK_END)) fail(ERR_READ);
    long len = ftell(file);
    if (len < 0 || fseek(file, 0, SEEK_SET)) fail(ERR_READ);
    char *code = malloc((size_t)len + 1);
    if (!code) fail(ERR_MEMORY);
    size_t n = fread(code, 1, (size_t)len, file);
    if (fclose(file) || n != (size_t)len) {
        free(code);
        fail(ERR_READ);
    }
    char *nul = memchr(code, 0, n);
    if (nul) {
        size_t pos = (size_t)(nul - code) + 1;
        free(code);
        fail_at(ERR_DIGIT, 0, pos);
    }
    code[n] = 0;
    return code;
}

static Program load_program(FILE *file) {
    char *code = read_source(file);
    Program program;
    Diagnostic d = parse_program(&program, code);
    free(code);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return program;
}

int check_source(FILE *file) {
    Program program = load_program(file);
    free_program(&program);
    return 0;
}

// A finite file size limit applies to the resulting offset, not the number
// of bytes written by this process. Inspect the offset without changing it.
static uintmax_t listing_budget(void) {
#ifndef _WIN32
    struct rlimit limit;
    struct stat st;
    if (getrlimit(RLIMIT_FSIZE, &limit) || limit.rlim_cur == RLIM_INFINITY) return UINTMAX_MAX;
    if (fstat(STDOUT_FILENO, &st)) return 0;
    if (!S_ISREG(st.st_mode)) return UINTMAX_MAX;
    int flags = fcntl(STDOUT_FILENO, F_GETFL);
    if (flags < 0) return 0;
    off_t start = (flags & O_APPEND) ? st.st_size : lseek(STDOUT_FILENO, 0, SEEK_CUR);
    if (start < 0 || (uintmax_t)start >= limit.rlim_cur) return 0;
    return limit.rlim_cur - (uintmax_t)start;
#else
    return UINTMAX_MAX;
#endif
}

// Use the same renderer for the optional size check and the actual write.
// Subtracting each chunk avoids both overflow and a second copy of the listing.
static int listing_bytes(uintmax_t *remaining, const char *data, size_t len) {
    if (!remaining) return fwrite(data, 1, len, stdout) == len && !ferror(stdout);
    if (len > *remaining) return 0;
    *remaining -= len;
    return 1;
}

static int listing_number(uintmax_t *remaining, size_t value, int width) {
    char digits[sizeof(size_t) * CHAR_BIT + 1];
    int n = snprintf(digits, sizeof digits, "%0*zu", width, value);
    return n > 0 && (size_t)n < sizeof digits && listing_bytes(remaining, digits, (size_t)n);
}

static int string_operand(uintmax_t *remaining, const Instruction *ins) {
    if (!listing_bytes(remaining, " \"", 2)) return 0;
    for (size_t i = 0; i < ins->length; ++i) {
        unsigned char byte = (unsigned char)ins->data[i];
        const char *escape;
        char hex[5];
        switch (byte) {
            case '\0': escape = "\\0"; break;
            case '\n': escape = "\\n"; break;
            case '\r': escape = "\\r"; break;
            case '\t': escape = "\\t"; break;
            case '"': escape = "\\\""; break;
            case '\\': escape = "\\\\"; break;
            default:
                if (byte >= ' ' && byte <= '~') {
                    if (!listing_bytes(remaining, ins->data + i, 1)) return 0;
                    continue;
                }
                if (snprintf(hex, sizeof hex, "\\x%02X", (unsigned)byte) != 4) return 0;
                escape = hex;
        }
        if (!listing_bytes(remaining, escape, strlen(escape))) return 0;
    }
    return listing_bytes(remaining, "\"", 1);
}

static int render_listing(const Program *program, uintmax_t *remaining) {
    // The parser's final instruction represents EOF, with no bytes of its own.
    for (size_t i = 0; i + 1 < program->count; ++i) {
        const Instruction *ins = &program->items[i];
        const char *name = opcode_name(ins->opcode);
        if (!listing_number(remaining, ins->position - 1, 4) ||
            !listing_bytes(remaining, "  ", 2) ||
            !listing_bytes(remaining, name, strlen(name))) return 0;
        switch (ins->opcode) {
            case 10:
                if (!string_operand(remaining, ins)) return 0;
                break;
            case 500:
                if (!listing_bytes(remaining, " ", 1) ||
                    !listing_bytes(remaining, ins->data, ins->length)) return 0;
                break;
            case 510: case 511:
                if (!listing_bytes(remaining, " ", 1) ||
                    !listing_number(remaining, ins->argument, 0)) return 0;
                break;
            case 700: case 701: case 702:
                if (!listing_bytes(remaining, " ", 1) ||
                    !listing_number(remaining, program->items[ins->argument].position - 1, 4)) return 0;
                break;
        }
        if (!listing_bytes(remaining, "\n", 1)) return 0;
    }
    return 1;
}

int disassemble_source(FILE *file) {
    Program program = load_program(file);
    prepare_source_stdout();
    uintmax_t budget = listing_budget();
    int fits = budget == UINTMAX_MAX || render_listing(&program, &budget);
    int ok = fits && render_listing(&program, NULL) && !fflush(stdout);
    free_program(&program);
    if (!ok) fail(ERR_WRITE);
    return 0;
}

int run_source(FILE *file) {
    Program program = load_program(file);
    VM *vm = vm_create(&program, getchar, putchar);
    if (!vm) {
        free_program(&program);
        fail(ERR_MEMORY);
    }
    while (vm_step(vm) == VM_RUNNING) {}
    Diagnostic d = vm_location(vm);
    vm_destroy(vm);
    free_program(&program);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return 0;
}

#ifndef _WIN32
// read_source needs a seekable file. Do not wait for a FIFO writer just to
// reject the stream, and inspect the opened file rather than a path lookup.
static FILE *open_regular_input(const char *path) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) fail(ERR_OPEN_INPUT);
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        fail(ERR_READ);
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        fail(ERR_OPEN_INPUT);
    }
    return file;
}

int source_command(int argc, char **argv) {
    if (argc < 2) fail(ERR_NO_INPUT);
    int check = !strcmp(argv[1], CHARLESS_CHECK_COMMAND);
    int disassemble = !strcmp(argv[1], CHARLESS_DISASSEMBLE_COMMAND);
    int format = !strcmp(argv[1], CHARLESS_FORMAT_COMMAND);
    if (!check && !disassemble && !format && strcmp(argv[1], CHARLESS_RUN_COMMAND))
        fail(ERR_RUN_MODE);
    int write = format && argc > 2 && !strcmp(argv[2], CHARLESS_WRITE_OPTION);
    int first = 2 + write;
    if (argc <= first) fail(ERR_NO_INPUT);
    for (int i = first; i < argc; ++i)
        if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-o") || ends_with(argv[i], ".s"))
            fail(ERR_RUN_MODE);
    if (argc > first + 1) fail(ERR_MULTIPLE_INPUTS);
    if (!ends_with(argv[first], ".63")) fail(ERR_EXTENSION);
    if (write) return format_in_place(argv[first]);
    if (check) return check_source(open_regular_input(argv[first]));
    if (disassemble) return disassemble_source(open_regular_input(argv[first]));
    if (format) return print_formatted(open_regular_input(argv[first]));
    return run_source(fopen(argv[first], "rb"));
}

#ifdef CHARLESS_VM_ONLY
int main(int argc, char **argv) {
    return source_command(argc, argv);
}
#endif
#endif
