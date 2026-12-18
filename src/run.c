#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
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

// Inspect the open files before load_program consumes the input. Comparing
// paths would miss aliases and inherited output handles.
static int listing_destination(FILE *input, int *regular) {
    if (!input) return ERR_OPEN_INPUT;
#ifdef _WIN32
    HANDLE out = (HANDLE)_get_osfhandle(_fileno(stdout));
    DWORD type = GetFileType(out);
    if (type == FILE_TYPE_UNKNOWN) return ERR_WRITE;
    if (type != FILE_TYPE_DISK) return 0;
    BY_HANDLE_FILE_INFORMATION src, dst;
    if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(input)), &src))
        return ERR_READ;
    if (!GetFileInformationByHandle(out, &dst)) return ERR_WRITE;
    if (src.dwVolumeSerialNumber == dst.dwVolumeSerialNumber &&
        src.nFileIndexHigh == dst.nFileIndexHigh && src.nFileIndexLow == dst.nFileIndexLow)
        return ERR_SAME_FILE;
#else
    struct stat src, dst;
    // Opening input can reuse fd 1 if the caller closed stdout.
    if (fileno(input) == STDOUT_FILENO || fstat(STDOUT_FILENO, &dst)) return ERR_WRITE;
    if (!S_ISREG(dst.st_mode)) return 0;
    if (fstat(fileno(input), &src)) return ERR_READ;
    if (src.st_dev == dst.st_dev && src.st_ino == dst.st_ino) return ERR_SAME_FILE;
#endif
    *regular = 1;
    return 0;
}

// Lock the entire file, including future appends. Process-owned POSIX locks
// also exclude siblings that inherited the same open file description.
static int listing_lock(int acquire) {
#ifdef _WIN32
    HANDLE out = (HANDLE)_get_osfhandle(_fileno(stdout));
    OVERLAPPED range = {0};
    if (acquire)
        return LockFileEx(out, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                          0, MAXDWORD, MAXDWORD, &range);
    return UnlockFileEx(out, 0, MAXDWORD, MAXDWORD, &range);
#else
    struct flock range = {.l_type = acquire ? F_WRLCK : F_UNLCK, .l_whence = SEEK_SET};
    return fcntl(STDOUT_FILENO, F_SETLK, &range) == 0;
#endif
}

// Only query the offset and size of a locked regular file. The file may
// have grown between the identity check and acquisition of the lock.
static int listing_budget(uintmax_t *budget) {
    *budget = UINTMAX_MAX;
#ifndef _WIN32
    struct rlimit limit;
    if (getrlimit(RLIMIT_FSIZE, &limit)) return 0;
    if (limit.rlim_cur == RLIM_INFINITY) return 1;
    int flags = fcntl(STDOUT_FILENO, F_GETFL);
    if (flags < 0) return 0;
    off_t start;
    if (flags & O_APPEND) {
        struct stat st;
        if (fstat(STDOUT_FILENO, &st)) return 0;
        start = st.st_size;
    } else {
        start = lseek(STDOUT_FILENO, 0, SEEK_CUR);
    }
    if (start < 0) return 0;
    *budget = (uintmax_t)start >= limit.rlim_cur ? 0 : limit.rlim_cur - (uintmax_t)start;
#endif
    return 1;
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
    int regular = 0;
    int error = listing_destination(file, &regular);
    Program program = load_program(file);
    // Preserve syntax diagnostics even when stdout is unavailable.
    if (error) {
        free_program(&program);
        fail(error);
    }
    prepare_source_stdout();
    if (regular && !listing_lock(1)) {
        free_program(&program);
        fail(ERR_WRITE);
    }
    uintmax_t budget = UINTMAX_MAX;
    int ok = !regular || listing_budget(&budget);
    if (ok && budget != UINTMAX_MAX) ok = render_listing(&program, &budget);
    if (ok) ok = render_listing(&program, NULL);
    if (fflush(stdout) || ferror(stdout)) ok = 0;
    if (regular && !listing_lock(0)) ok = 0;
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
