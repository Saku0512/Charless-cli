#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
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

// Return diagnostics to the caller so the listing command can check the
// destination before reporting failures, including input and parse errors.
static Diagnostic read_source_data(FILE *file, char **source) {
    if (!file) return (Diagnostic){ERR_OPEN_INPUT, 0, 0};
    long len = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
    if (len < 0 || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return (Diagnostic){ERR_READ, 0, 0};
    }
    char *code = malloc((size_t)len + 1);
    if (!code) {
        fclose(file);
        return (Diagnostic){ERR_MEMORY, 0, 0};
    }
    size_t n = fread(code, 1, (size_t)len, file);
    if (fclose(file) || n != (size_t)len) {
        free(code);
        return (Diagnostic){ERR_READ, 0, 0};
    }
    char *nul = memchr(code, 0, n);
    if (nul) {
        size_t pos = (size_t)(nul - code) + 1;
        free(code);
        return (Diagnostic){ERR_DIGIT, 0, pos};
    }
    code[n] = 0;
    *source = code;
    return (Diagnostic){0};
}

char *read_source(FILE *file) {
    char *code;
    Diagnostic d = read_source_data(file, &code);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return code;
}

static Diagnostic parse_source(FILE *file, Program *program) {
    char *code;
    Diagnostic d = read_source_data(file, &code);
    if (d.code) return d;
    d = parse_program(program, code);
    free(code);
    return d;
}

static Program load_program(FILE *file) {
    Program program;
    Diagnostic d = parse_source(file, &program);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return program;
}

int check_source(FILE *file) {
    Program program = load_program(file);
    free_program(&program);
    return 0;
}

// Capture identities while input is open. The parser closes its stream.
typedef struct {
    int regular;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info;
#else
    struct stat info;
#endif
} ListingFile;

static int inspect_file(FILE *stream, ListingFile *file) {
#ifdef _WIN32
    int fd = _fileno(stream);
    if (fd < 0) return 0;
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    DWORD type = GetFileType(handle);
    if (type == FILE_TYPE_UNKNOWN) return 0;
    file->regular = type == FILE_TYPE_DISK;
    return !file->regular || GetFileInformationByHandle(handle, &file->info);
#else
    if (fstat(fileno(stream), &file->info)) return 0;
    file->regular = S_ISREG(file->info.st_mode);
    return 1;
#endif
}

static int same_file(const ListingFile *a, const ListingFile *b) {
    if (!a->regular || !b->regular) return 0;
#ifdef _WIN32
    return a->info.dwVolumeSerialNumber == b->info.dwVolumeSerialNumber &&
           a->info.nFileIndexHigh == b->info.nFileIndexHigh &&
           a->info.nFileIndexLow == b->info.nFileIndexLow;
#else
    return a->info.st_dev == b->info.st_dev && a->info.st_ino == b->info.st_ino;
#endif
}

// Argument and open errors have no input stream to compare. Check every
// possible input by metadata, including unreadable files and hard links.
static int separate_from_candidates(const ListingFile *dest, SourceChar *const *args) {
    for (; *args; ++args) {
        ListingFile candidate = {.regular = 1};
#ifdef _WIN32
        HANDLE file = CreateFileW(*args, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) continue;
            return 0;
        }
        BOOL ok = GetFileInformationByHandle(file, &candidate.info);
        CloseHandle(file);
        if (!ok) return 0;
#else
        if (stat(*args, &candidate.info)) {
            if (errno == ENOENT || errno == ENOTDIR) continue;
            return 0;
        }
#endif
        if (same_file(&candidate, dest)) return 0;
    }
    return 1;
}

// Lock the entire file, including future appends. Process-owned POSIX locks
// also exclude siblings that inherited the same open file description.
static int listing_lock(FILE *stream, int acquire) {
#ifdef _WIN32
    HANDLE out = (HANDLE)_get_osfhandle(_fileno(stream));
    OVERLAPPED range = {0};
    if (acquire)
        return LockFileEx(out, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                          0, MAXDWORD, MAXDWORD, &range);
    return UnlockFileEx(out, 0, MAXDWORD, MAXDWORD, &range);
#else
    struct flock range = {.l_type = acquire ? F_WRLCK : F_UNLCK, .l_whence = SEEK_SET};
    return fcntl(fileno(stream), F_SETLK, &range) == 0;
#endif
}

// Only query the offset and size of a locked regular file. The file may
// have grown between the identity check and acquisition of the lock.
static int output_budget(FILE *stream, uintmax_t *budget) {
    *budget = UINTMAX_MAX;
#ifdef _WIN32
    (void)stream;
#else
    struct rlimit limit;
    if (getrlimit(RLIMIT_FSIZE, &limit)) return 0;
    if (limit.rlim_cur == RLIM_INFINITY) return 1;
    int fd = fileno(stream);
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) return 0;
    off_t start;
    if (flags & O_APPEND) {
        struct stat st;
        if (fstat(fd, &st)) return 0;
        start = st.st_size;
    } else {
        start = lseek(fd, 0, SEEK_CUR);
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

// Hold the diagnostic lock until fail_at exits. This also protects errors
// raised before the listing writer runs, such as malformed source or options.
static _Noreturn void listing_error(Diagnostic d, const ListingFile *input,
                                    const ListingFile *rejected_output, SourceChar *const *args) {
    ListingFile dest = {0};
    if (!inspect_file(stderr, &dest) || !prepare_source_output(stderr)) exit(EXIT_FAILURE);
    if (dest.regular) {
        if (args) {
            if (!separate_from_candidates(&dest, args)) exit(EXIT_FAILURE);
        } else if (!input || same_file(input, &dest)) {
            exit(EXIT_FAILURE);
        }
        // Never retry a rejected listing destination via stderr, even if a
        // competing writer has released its lock in the meantime.
        if ((rejected_output && same_file(rejected_output, &dest)) ||
            !listing_lock(stderr, 1)) exit(EXIT_FAILURE);
        uintmax_t budget;
        if (!output_budget(stderr, &budget)) exit(EXIT_FAILURE);
        if (budget != UINTMAX_MAX) {
            int length = snprintf(NULL, 0, CHARLESS_DIAGNOSTIC_FORMAT, d.code, d.opcode, d.position);
            if (length < 0 || (uintmax_t)length > budget) exit(EXIT_FAILURE);
        }
    }
    fail_at(d.code, d.opcode, d.position);
}

_Noreturn void source_command_error(SourceChar *const *listing_args, int code) {
    if (listing_args) listing_error((Diagnostic){code, 0, 0}, NULL, NULL, listing_args);
    fail(code);
}

static int write_listing(const Program *program, int regular) {
    if (!prepare_source_output(stdout)) return 0;
    if (regular && !listing_lock(stdout, 1)) return 0;
    uintmax_t budget = UINTMAX_MAX;
    int ok = !regular || output_budget(stdout, &budget);
    if (ok && budget != UINTMAX_MAX) ok = render_listing(program, &budget);
    if (ok) ok = render_listing(program, NULL);
    if (fflush(stdout) || ferror(stdout)) ok = 0;
    if (regular && !listing_lock(stdout, 0)) ok = 0;
    return ok;
}

int disassemble_source(FILE *file) {
    ListingFile input = {0}, output = {0};
    int input_ok = !file || inspect_file(file, &input);
    int output_ok = inspect_file(stdout, &output);
#ifndef _WIN32
    // Opening input may have reused a closed standard descriptor.
    if (file && fileno(file) == STDOUT_FILENO) output_ok = 0;
#endif

    Program program;
    Diagnostic d = parse_source(file, &program);
    if (!d.code) {
        if (!input_ok) d.code = ERR_READ;
        else if (!output_ok) d.code = ERR_WRITE;
        else if (same_file(&input, &output)) d.code = ERR_SAME_FILE;
        else if (!write_listing(&program, output.regular)) d.code = ERR_WRITE;
        free_program(&program);
    }
    if (d.code) listing_error(d, input_ok ? &input : NULL, d.code == ERR_WRITE ? &output : NULL, NULL);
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
static FILE *open_regular_input(const char *path, char *const *listing_args) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) source_command_error(listing_args, ERR_OPEN_INPUT);
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        source_command_error(listing_args, ERR_READ);
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        source_command_error(listing_args, ERR_OPEN_INPUT);
    }
    return file;
}

int source_command(int argc, char **argv) {
    if (argc < 2) fail(ERR_NO_INPUT);
    if (!strcmp(argv[1], CHARLESS_INTERACTIVE_COMMAND)) return run_interactive(argc);
    int check = !strcmp(argv[1], CHARLESS_CHECK_COMMAND);
    int disassemble = !strcmp(argv[1], CHARLESS_DISASSEMBLE_COMMAND);
    char **listing_args = disassemble ? argv + 2 : NULL;
    int format = !strcmp(argv[1], CHARLESS_FORMAT_COMMAND);
    if (!check && !disassemble && !format && strcmp(argv[1], CHARLESS_RUN_COMMAND))
        fail(ERR_RUN_MODE);
    int write = format && argc > 2 && !strcmp(argv[2], CHARLESS_WRITE_OPTION);
    int first = 2 + write;
    if (argc <= first) source_command_error(listing_args, ERR_NO_INPUT);
    for (int i = first; i < argc; ++i)
        if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-o") || ends_with(argv[i], ".s"))
            source_command_error(listing_args, ERR_RUN_MODE);
    if (argc > first + 1) source_command_error(listing_args, ERR_MULTIPLE_INPUTS);
    if (!ends_with(argv[first], ".63")) source_command_error(listing_args, ERR_EXTENSION);
    if (write) return format_in_place(argv[first]);
    if (check || disassemble || format) {
        FILE *input = open_regular_input(argv[first], listing_args);
        if (check) return check_source(input);
        if (disassemble) return disassemble_source(input);
        return print_formatted(input);
    }
    return run_source(fopen(argv[first], "rb"));
}

#ifdef CHARLESS_VM_ONLY
int main(int argc, char **argv) {
    return source_command(argc, argv);
}
#endif
#endif
