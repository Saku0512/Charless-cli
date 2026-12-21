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
#include <fcntl.h>
#include <io.h>
#include <fcntl.h>
#include <wchar.h>
#endif
#include "run.h"
#include "cli-version.h"
#include "vm.h"
#include "utils.h"
#include "output_guard.h"
#ifdef __linux__
#include "../runtime/linux_input.h"
#endif
#include <limits.h>
#include <stdint.h>
#include <string.h>

// Return diagnostics to the caller so read-only commands can check the
// destination before reporting failures, including input and parse errors.
Diagnostic read_source_data(FILE *file, char **source) {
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

// Handwritten assembly must not go through the numeric language parser.
int copy_assembly(FILE *input, FILE *output) {
    char block[8192];
    size_t n;
    int error = 0;
    while ((n = fread(block, 1, sizeof block, input))) {
        if (fwrite(block, 1, n, output) != n) {
            error = ERR_WRITE;
            break;
        }
    }
    if (ferror(input) && !error) error = ERR_READ;
    if (fclose(input) && !error) error = ERR_READ;
    if (fclose(output) && !error) error = ERR_WRITE;
    return error;
}

static Diagnostic parse_source(FILE *file, Program *program) {
    char *code;
    Diagnostic d = read_source_data(file, &code);
    if (d.code) return d;
    d = parse_program(program, code);
    free(code);
    return d;
}

// Capture identities while input is open. The parser closes its stream.
typedef struct {
    int regular;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info;
#else
    struct stat info;
#endif
} SourceFile;

static int inspect_file(FILE *stream, SourceFile *file) {
#ifdef _WIN32
    int fd = _fileno(stream);
    if (fd < 0) return 0;
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    DWORD type = GetFileType(handle);
    if (type == FILE_TYPE_UNKNOWN) return 0;
    file->regular = type == FILE_TYPE_DISK;
    if (!file->regular) return 1;
    if (!GetFileInformationByHandle(handle, &file->info)) return 0;
    file->regular = !(file->info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    return 1;
#else
    if (fstat(fileno(stream), &file->info)) return 0;
    file->regular = S_ISREG(file->info.st_mode);
    return 1;
#endif
}

static int same_file(const SourceFile *a, const SourceFile *b) {
    if (!a->regular || !b->regular) return 0;
#ifdef _WIN32
    return a->info.dwVolumeSerialNumber == b->info.dwVolumeSerialNumber &&
           a->info.nFileIndexHigh == b->info.nFileIndexHigh &&
           a->info.nFileIndexLow == b->info.nFileIndexLow;
#else
    return a->info.st_dev == b->info.st_dev && a->info.st_ino == b->info.st_ino;
#endif
}

#ifdef _WIN32
// Direct device paths can make CreateFile talk to a driver or a named pipe.
// Use ordinary drive, volume or UNC file paths for source files instead.
int source_device_path(const wchar_t *path) {
    wchar_t full[MAX_PATH];
    DWORD len = GetFullPathNameW(path, MAX_PATH, full, NULL);
    if (!len || len >= MAX_PATH) return 1;
    const wchar_t *unc = NULL;
    if (!wcsncmp(full, L"\\\\.\\", 4)) {
        // A drive-qualified pathname in the DOS namespace is a file path.
        return !(len >= 7 && full[5] == L':' && full[6] == L'\\');
    }
    if (!wcsncmp(full, L"\\\\?\\", 4)) {
        if (len >= 7 && full[5] == L':' && full[6] == L'\\') return 0;
        if (!_wcsnicmp(full + 4, L"Volume{", 7)) return 0;
        if (_wcsnicmp(full + 4, L"UNC\\", 4)) return 1;
        unc = full + 8;
    } else if (!wcsncmp(full, L"\\\\", 2)) {
        unc = full + 2;
    }
    if (unc) {
        const wchar_t *share = wcschr(unc, L'\\');
        if (share && !_wcsnicmp(share + 1, L"pipe\\", 5)) return 1;
    }
    return 0;
}
#endif

// Argument and open errors have no input stream to compare. Check every
// possible input by metadata, including unreadable files and hard links.
static int separate_from_candidates(const SourceFile *dest, SourceChar *const *args) {
    for (; *args; ++args) {
        SourceFile candidate = {0};
#ifdef _WIN32
        // Do not open a device or named pipe simply to report an error.
        if (source_device_path(*args)) return 0;
        DWORD attrs = GetFileAttributesW(*args);
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) continue;
            return 0;
        }
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
        HANDLE file = CreateFileW(*args, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) continue;
            return 0;
        }
        DWORD type = GetFileType(file);
        BOOL ok = type != FILE_TYPE_UNKNOWN;
        candidate.regular = type == FILE_TYPE_DISK;
        if (candidate.regular) {
            ok = GetFileInformationByHandle(file, &candidate.info);
            if (ok) candidate.regular = !(candidate.info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        }
        CloseHandle(file);
        if (!ok) return 0;
#else
        if (stat(*args, &candidate.info)) {
            if (errno == ENOENT || errno == ENOTDIR) continue;
            return 0;
        }
        candidate.regular = S_ISREG(candidate.info.st_mode);
#endif
        if (same_file(&candidate, dest)) return 0;
    }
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

// Hold the diagnostic lock until fail_at exits. This protects every read-only
// command, including parse, formatter, input and argument failures.
static _Noreturn void protected_source_error(Diagnostic d, const SourceFile *input,
                                              const SourceFile *rejected_output, SourceChar *const *args) {
    SourceFile dest = {0};
    if (!inspect_file(stderr, &dest)) exit(EXIT_FAILURE);
    if (dest.regular) {
        if (args) {
            if (!separate_from_candidates(&dest, args)) exit(EXIT_FAILURE);
        } else if (!input || same_file(input, &dest)) {
            exit(EXIT_FAILURE);
        }
        // Never retry a rejected output destination via stderr, even if a
        // competing writer has released its lock in the meantime.
        if (rejected_output && same_file(rejected_output, &dest)) exit(EXIT_FAILURE);
    }
    if (!prepare_diagnostic_stream(d.code, d.opcode, d.position)) exit(EXIT_FAILURE);
    exit_with_diagnostic(d.code, d.opcode, d.position);
}

_Noreturn void source_command_error(SourceChar *const *source_args, int code) {
    if (source_args) protected_source_error((Diagnostic){code, 0, 0}, NULL, NULL, source_args);
    fail(code);
}

#ifdef _WIN32
#define ARG_IS(arg, value) (!wcscmp((arg), L"" value))
#else
#define ARG_IS(arg, value) (!strcmp((arg), value))
#endif

int legacy_assembly_requested(SourceChar *const *args) {
    // -o consumes its following argument, even when it happens to be "-s".
    // Scan before reporting argument failures so a later -s is protected too.
    for (; *args; ++args) {
        if (ARG_IS(*args, "-s")) return 1;
        if (ARG_IS(*args, "-o") && args[1]) ++args;
    }
    return 0;
}

static int assembly_source_name(const SourceChar *name) {
#ifdef _WIN32
    size_t len = wcslen(name);
#else
    size_t len = strlen(name);
#endif
    return len >= 3 && ARG_IS(name + len - 3, ".63");
}

typedef enum {
    ASSEMBLY_NAME_ERROR = -1,
    ASSEMBLY_NAME_NOT_SOURCE = 0,
    ASSEMBLY_NAME_FOUND = 1
} AssemblyNameStatus;

static AssemblyNameStatus assembly_output_candidate(const SourceChar *input, SourceChar **output) {
#ifdef _WIN32
    wchar_t full[MAX_PATH];
    DWORD length = GetFullPathNameW(input, MAX_PATH, full, NULL);
    if (!length || length >= MAX_PATH) return ASSEMBLY_NAME_ERROR;
    // The Windows frontend validates the extension of the normalized
    // path, not the raw argument (e.g. trailing spaces and dots).
    const wchar_t *base = wcsrchr(full, L'\\');
    if (!base) return ASSEMBLY_NAME_ERROR;
    ++base;
    size_t len = wcslen(base);
#else
    const char *base = strrchr(input, '/');
    base = base ? base + 1 : input;
    size_t len = strlen(base);
#endif
    if (!assembly_source_name(base)) return ASSEMBLY_NAME_NOT_SOURCE;
    // ".63" becomes ".s" plus NUL, needing exactly len code units.
    SourceChar *name = malloc(len * sizeof *name);
    if (!name) return ASSEMBLY_NAME_ERROR;
    memcpy(name, base, (len - 3) * sizeof *name);
    name[len - 3] = '.';
    name[len - 2] = 's';
    name[len - 1] = 0;
    *output = name;
    return ASSEMBLY_NAME_FOUND;
}

SourceChar *assembly_default_output(const SourceChar *input) {
    SourceChar *name = NULL;
    return assembly_output_candidate(input, &name) == ASSEMBLY_NAME_FOUND ? name : NULL;
}

_Noreturn void assembly_command_error(SourceChar *const *args, int code) {
    SourceFile dest = {0};
    // On malformed arguments, there may be no selected input or -o yet.
    // Protect both explicit candidates and all possible default .s names.
    if (args && inspect_file(stderr, &dest) && dest.regular) {
        for (SourceChar *const *arg = args; *arg; ++arg) {
            SourceChar *name = NULL;
            AssemblyNameStatus status = assembly_output_candidate(*arg, &name);
            if (status == ASSEMBLY_NAME_NOT_SOURCE) continue;
            if (status != ASSEMBLY_NAME_FOUND) exit(EXIT_FAILURE);
            SourceChar *paths[] = {name, NULL};
            int safe = separate_from_candidates(&dest, paths);
            free(name);
            if (!safe) exit(EXIT_FAILURE);
        }
    }
    source_command_error(args, code);
}

AssemblyArguments assembly_arguments(SourceChar *const *args) {
    AssemblyArguments result = {0};
    for (SourceChar *const *arg = args; *arg; ++arg) {
        if (ARG_IS(*arg, "-o")) {
            if (result.output) assembly_command_error(args, ERR_RUN_MODE);
            if (!arg[1] || !arg[1][0] || arg[1][0] == '-')
                assembly_command_error(args, ERR_MISSING_OUTPUT);
            result.output = *++arg;
        } else {
            if ((*arg)[0] == '-') assembly_command_error(args, ERR_RUN_MODE);
            if (result.input) assembly_command_error(args, ERR_MULTIPLE_INPUTS);
            result.input = *arg;
        }
    }
    if (!result.input) assembly_command_error(args, ERR_NO_INPUT);
    return result;
}

// The default native executable is also a candidate on malformed compile
// arguments, before the frontend knows whether an explicit -o is usable.
_Noreturn void compile_command_error(SourceChar *const *args, int code) {
#ifdef _WIN32
    SourceChar *paths[] = {L"63.out.exe", NULL};
#else
    SourceChar *paths[] = {"63.out", NULL};
#endif
    SourceFile dest = {0};
    if (inspect_file(stderr, &dest) && dest.regular &&
        !separate_from_candidates(&dest, paths)) exit(EXIT_FAILURE);
    source_command_error(args, code);
}

static int diagnostic_paths_safe(SourceChar *const *paths) {
    SourceFile dest = {0};
    return !inspect_file(stderr, &dest) || !dest.regular ||
           separate_from_candidates(&dest, paths);
}

void guard_diagnostic_paths(SourceChar *const *paths) {
    // A command that would otherwise succeed need not emit a diagnostic.
    // Remember unsafe aliases for any later fail()/fail_at() call.
    if (!diagnostic_paths_safe(paths)) suppress_diagnostic_output();
}

void guard_input_streams(FILE *file, int status) {
    SourceFile input = {0}, dest = {0};
    int input_ok = inspect_file(file, &input);
    if (inspect_file(stderr, &dest) && dest.regular &&
        (!input_ok || same_file(&input, &dest))) suppress_diagnostic_output();
    if (status && inspect_file(stdout, &dest) && dest.regular &&
        (!input_ok || same_file(&input, &dest))) fail(ERR_SAME_FILE);
}

void guard_status_stream(SourceChar *const *paths) {
    SourceFile dest = {0};
    if (inspect_file(stdout, &dest) && dest.regular &&
        !separate_from_candidates(&dest, paths))
        source_command_error(paths, ERR_SAME_FILE);
}

void guard_assembly_streams(SourceChar *const *paths) {
    // Assembly emission has always rejected inherited aliases of either path.
    if (!diagnostic_paths_safe(paths)) exit(EXIT_FAILURE);
    guard_status_stream(paths);
}

// Capture the source identity before parsing consumes/closes its FILE. Only
// reject an alias if the command would actually write to that stream.
static int capture_input(FILE *file, SourceFile *input) {
    return !file || inspect_file(file, input);
}

static int capture_output(FILE *file, SourceFile *output) {
    // Opening input can reuse a closed standard descriptor. Never treat it
    // as an output even if the CRT still has a stdout stream for that number.
#ifdef _WIN32
    if (file && _fileno(file) == _fileno(stdout)) return 0;
#else
    if (file && fileno(file) == STDOUT_FILENO) return 0;
#endif
    return inspect_file(stdout, output);
}

static int source_output_error(int input_ok, int output_ok,
                               const SourceFile *input, const SourceFile *output) {
    if (!input_ok) return ERR_READ;
    if (!output_ok) return ERR_WRITE;
    if (same_file(input, output)) return ERR_SAME_FILE;
    return 0;
}

int check_source(FILE *file) {
    SourceFile input = {0};
    int input_ok = capture_input(file, &input);
    Program program;
    Diagnostic d = parse_source(file, &program);
    if (!d.code) {
        if (!input_ok) d.code = ERR_READ;
        free_program(&program);
    }
    if (d.code) protected_source_error(d, input_ok ? &input : NULL, NULL, NULL);
    return 0;
}

// Use the same whole-file lock and size preflight for listing and formatted
// output, so the read-only writers also cooperate with each other.
static int begin_source_output(int regular, uintmax_t *budget) {
    *budget = UINTMAX_MAX;
    if (!prepare_source_output(stdout)) return 0;
    if (!regular) return 1;
    if (!source_output_lock(stdout, 1)) return 0;
    if (output_budget(stdout, budget)) return 1;
    source_output_lock(stdout, 0);
    return 0;
}

static int finish_source_output(int regular, int ok) {
    if (fflush(stdout) || ferror(stdout)) ok = 0;
    if (regular && !source_output_lock(stdout, 0)) ok = 0;
    return ok;
}

static int write_listing(const Program *program, int regular) {
    uintmax_t budget;
    if (!begin_source_output(regular, &budget)) return 0;
    int ok = budget == UINTMAX_MAX || render_listing(program, &budget);
    if (ok) ok = render_listing(program, NULL);
    return finish_source_output(regular, ok);
}

static int write_formatted(const char *formatted, int regular) {
    uintmax_t budget;
    if (!begin_source_output(regular, &budget)) return 0;
    size_t size = strlen(formatted);
    int ok = (uintmax_t)size <= budget && fwrite(formatted, 1, size, stdout) == size;
    return finish_source_output(regular, ok);
}

// Use the command constants shared with all frontends; only the native
// compiler advertises compilation/assembly emission.
static const char cli_help[] =
#ifdef CHARLESS_VM_ONLY
    "Charless CLI (VM-only)\n"
#else
    "Charless CLI (native compiler and VM)\n"
#endif
    "Usage:\n"
#ifndef CHARLESS_VM_ONLY
    #ifdef _WIN32
    "  63 <file.63> [-o <output>]            Compile source (default: 63.out.exe)\n"
#else
    "  63 <file.63> [-o <output>]            Compile source (default: 63.out)\n"
#endif
    "  63 <file.s> [-o <output>]             Assemble/link to an executable\n"
    "  63 " CHARLESS_ASSEMBLY_COMMAND " <file.63> [-o <output>]         Emit assembly (default: basename.s)\n"
    "  63 -s <file.63> [-o <output>]         Legacy assembly output option\n"
#endif
    "  63 " CHARLESS_CHECK_COMMAND " <file.63>                       Check syntax and jump targets\n"
    "  63 " CHARLESS_DISASSEMBLE_COMMAND " <file.63>                       List instructions and byte offsets\n"
    "  63 " CHARLESS_FORMAT_COMMAND " <file.63>                       Format to standard output\n"
    "  63 " CHARLESS_FORMAT_COMMAND " " CHARLESS_WRITE_OPTION " <file.63>                    Format and replace source\n"
    "  63 " CHARLESS_HELP_COMMAND "                                 Show this help\n"
    "  63 " CHARLESS_INTERACTIVE_COMMAND "                                 Start interactive execution\n"
    "  63 " CHARLESS_RUN_COMMAND " <file.63>                       Run source using the VM\n"
    "  63 " CHARLESS_TRACE_COMMAND " <file.63>                       Debug source (step, continue, break, pause, quit)\n"
    "  63 " CHARLESS_VERSION_COMMAND "                                 Show build version\n"
#ifdef CHARLESS_VM_ONLY
    "Unavailable:\n"
    "  Native compilation, assembly input, 61 and -s require the native compiler.\n"
#endif
    "Debugger commands: step, continue, pause, quit, restart, break POS, delete POS, status,\n"
    "  stack [START COUNT], vars [START COUNT], heap [START COUNT], cell ADDRESS COUNT,\n"
    "  input HEX, eof. Control stdin; program-only stdout; debug and diagnostics stderr.\n"
    "Errors: numeric diagnostics on standard error.\n";

int info_command(int argc, SourceChar *const *argv) {
    if (argc < 2) return -1;
    const char *message;
    if (ARG_IS(argv[1], CHARLESS_HELP_COMMAND)) message = cli_help;
    else if (ARG_IS(argv[1], CHARLESS_VERSION_COMMAND))
        message = "Charless " CHARLESS_BUILD_VERSION "\n";
    else return -1;
    if (argc != 2) source_command_error(argv + 2, ERR_RUN_MODE);
    SourceFile output = {0};
    if (!capture_output(NULL, &output) || !write_formatted(message, output.regular))
        protected_source_error((Diagnostic){ERR_WRITE, 0, 0}, NULL, &output, argv + 2);
    return 0;
}
#undef ARG_IS

int disassemble_source(FILE *file) {
    SourceFile input = {0}, output = {0};
    int input_ok = capture_input(file, &input);
    int output_ok = capture_output(file, &output);
    Program program;
    Diagnostic d = parse_source(file, &program);
    if (!d.code) {
        d.code = source_output_error(input_ok, output_ok, &input, &output);
        if (!d.code && !write_listing(&program, output.regular)) d.code = ERR_WRITE;
        free_program(&program);
    }
    if (d.code) protected_source_error(d, input_ok ? &input : NULL, d.code == ERR_WRITE ? &output : NULL, NULL);
    return 0;
}

int print_formatted(FILE *file) {
    SourceFile input = {0}, output = {0};
    int input_ok = capture_input(file, &input);
    int output_ok = capture_output(file, &output);
    char *formatted;
    Diagnostic d = format_source_data(file, NULL, &formatted);
    if (!d.code) {
        d.code = source_output_error(input_ok, output_ok, &input, &output);
        if (!d.code && !write_formatted(formatted, output.regular)) d.code = ERR_WRITE;
        free(formatted);
    }
    if (d.code) protected_source_error(d, input_ok ? &input : NULL, d.code == ERR_WRITE ? &output : NULL, NULL);
    return 0;
}

#ifdef _WIN32
static int runtime_input_ready, runtime_output_ready;

// At startup the CRT's standard descriptor may be detached (-2), or its
// underlying Win32 standard handle may be absent. Don't invoke invalid-fd
// CRT operations, and don't fail programs that never use that stream.
static int runtime_stdio_mode(FILE *stream, DWORD standard, int input) {
    HANDLE handle = GetStdHandle(standard);
    if (GetFileType(handle) == FILE_TYPE_UNKNOWN) return 0;
    int fd = _fileno(stream);
    if (fd < 0) return 0;
    DWORD mode;
    return (input && GetConsoleMode(handle, &mode)) || _setmode(fd, _O_BINARY) != -1;
}

static int write_runtime_char(int c) {
    return runtime_output_ready ? putchar(c) : EOF;
}
#endif

static int read_runtime_char(void) {
#ifdef __linux__
    static LinuxInput input;
    return read_linux_input(&input, read, tcgetattr);
#else
#ifdef _WIN32
    if (!runtime_input_ready) return VM_READ_ERROR;
#endif
    int c = getchar();
    return c == EOF && ferror(stdin) ? VM_READ_ERROR : c;
#endif
}

static int flush_runtime_output(void *unused) {
    (void)unused;
    return fflush(stdout);
}

int trace_source(FILE *file) {
    SourceFile input = {0}, output = {0}, debug = {0};
    if (!capture_input(file, &input)) {
        fclose(file);
        // No reliable input identity; avoid an unsafe diagnostic.
        return EXIT_FAILURE;
    }
    if (!inspect_file(stderr, &debug) || same_file(&input, &debug) ||
        !prepare_source_output(stderr)) {
        fclose(file);
        return EXIT_FAILURE;
    }
    if (capture_output(file, &output) && same_file(&input, &output)) {
        fclose(file);
        protected_source_error((Diagnostic){ERR_SAME_FILE, 0, 0}, &input, NULL, NULL);
    }
    // Reject explicitly merged regular output files: the two streams have
    // distinct protocols. Terminals may display both naturally.
    if (same_file(&output, &debug)) { fclose(file); return EXIT_FAILURE; }
    Program program;
    Diagnostic d = parse_source(file, &program);
    if (d.code) protected_source_error(d, &input, NULL, NULL);
    int result = trace_program(&program);
    free_program(&program);
    return result;
}

int run_source(FILE *file) {
    // The parser consumes the stream. Capture its identity before parsing so
    // both syntax and runtime errors are safe, even with inherited aliases.
    SourceFile input = {0}, output = {0};
    int input_ok = capture_input(file, &input);
    int output_ok = capture_output(file, &output);
    guard_input_streams(file, 0);
    Program program;
    Diagnostic parsed = parse_source(file, &program);
    if (parsed.code) fail_at(parsed.code, parsed.opcode, parsed.position);
    if (!input_ok || (output_ok && same_file(&input, &output))) {
        free_program(&program);
        fail(input_ok ? ERR_SAME_FILE : ERR_READ);
    }
#ifdef _WIN32
    runtime_input_ready = runtime_stdio_mode(stdin, STD_INPUT_HANDLE, 1);
    runtime_output_ready = runtime_stdio_mode(stdout, STD_OUTPUT_HANDLE, 0);
    VM *vm = vm_create(&program, read_runtime_char, write_runtime_char);
#else
    if (!prepare_source_output(stdout)) fail(ERR_WRITE);
    VM *vm = vm_create(&program, read_runtime_char, putchar);
#endif
    if (!vm) {
        free_program(&program);
        fail(ERR_MEMORY);
    }
    vm_set_output_flush(vm, flush_runtime_output);
    while (vm_step(vm) == VM_RUNNING) {}
    Diagnostic d = vm_location(vm);
    vm_destroy(vm);
    free_program(&program);
    // Every output instruction has already flushed before committing.
    if (d.code == ERR_WRITE) fail(ERR_WRITE);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return 0;
}

// Check the path first to avoid opening known special devices. Check the
// opened handle again; on POSIX nonblocking open also covers a FIFO swapped
// in between the two checks.
FILE *open_regular_input(const SourceChar *path, SourceChar *const *source_args) {
#ifdef _WIN32
    if (source_device_path(path)) source_command_error(source_args, ERR_READ);
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) source_command_error(source_args, ERR_OPEN_INPUT);
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) source_command_error(source_args, ERR_READ);
    HANDLE handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) source_command_error(source_args, ERR_OPEN_INPUT);
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(handle);
        source_command_error(source_args, ERR_READ);
    }
    int fd = _open_osfhandle((intptr_t)handle, _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(handle);
        source_command_error(source_args, ERR_OPEN_INPUT);
    }
    // The CRT may allocate a closed standard slot. Reserve the low slots
    // temporarily while duplicating the handle, then close them again.
    int low[3], count = 0;
    while (fd >= 0 && fd <= 2) {
        low[count++] = fd;
        fd = _dup(fd);
    }
    for (int i = 0; i < count; ++i) _close(low[i]);
    if (fd < 0) source_command_error(source_args, ERR_OPEN_INPUT);
    FILE *file = _fdopen(fd, "rb");
    if (!file) {
        _close(fd);
        source_command_error(source_args, ERR_OPEN_INPUT);
    }
#else
    struct stat st;
    if (stat(path, &st)) source_command_error(source_args, ERR_OPEN_INPUT);
    if (!S_ISREG(st.st_mode)) source_command_error(source_args, ERR_READ);
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) source_command_error(source_args, ERR_OPEN_INPUT);
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        source_command_error(source_args, ERR_READ);
    }
    // Do not reuse a closed standard descriptor for source reads.
    if (fd <= STDERR_FILENO) {
        int original = fd;
        fd = fcntl(original, F_DUPFD, STDERR_FILENO + 1);
        close(original);
        if (fd < 0) source_command_error(source_args, ERR_OPEN_INPUT);
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        source_command_error(source_args, ERR_OPEN_INPUT);
    }
#endif
    return file;
}

#ifndef _WIN32
int source_command(int argc, char **argv) {
    if (info_command(argc, argv) == 0) return 0;
    if (argc < 2) fail(ERR_NO_INPUT);
    if (!strcmp(argv[1], CHARLESS_ASSEMBLY_COMMAND))
        assembly_command_error(argv + 2, ERR_RUN_MODE);
    if (!strcmp(argv[1], CHARLESS_INTERACTIVE_COMMAND)) return run_interactive(argc);
    int trace = !strcmp(argv[1], CHARLESS_TRACE_COMMAND);
    int check = !strcmp(argv[1], CHARLESS_CHECK_COMMAND);
    int disassemble = !strcmp(argv[1], CHARLESS_DISASSEMBLE_COMMAND);
    int format = !strcmp(argv[1], CHARLESS_FORMAT_COMMAND);
    if (!trace && !check && !disassemble && !format && strcmp(argv[1], CHARLESS_RUN_COMMAND)) {
        if (legacy_assembly_requested(argv + 1)) assembly_command_error(argv + 1, ERR_RUN_MODE);
        compile_command_error(argv + 1, ERR_RUN_MODE);
    }
    int write = format && argc > 2 && !strcmp(argv[2], CHARLESS_WRITE_OPTION);
    int first = 2 + write;
    char **source_args = argv + first;
    if (argc <= first) source_command_error(source_args, ERR_NO_INPUT);
    for (int i = first; i < argc; ++i)
        if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-o") || ends_with(argv[i], ".s"))
            source_command_error(source_args, ERR_RUN_MODE);
    if (argc > first + 1) source_command_error(source_args, ERR_MULTIPLE_INPUTS);
    if (!ends_with(argv[first], ".63")) source_command_error(source_args, ERR_EXTENSION);
    if (write) {
        guard_diagnostic_paths(source_args);
        return format_in_place(argv[first]);
    }
    FILE *input = open_regular_input(argv[first], source_args);
    if (trace) return trace_source(input);
    if (check) return check_source(input);
    if (disassemble) return disassemble_source(input);
    if (format) return print_formatted(input);
    return run_source(input);
}

#ifdef CHARLESS_VM_ONLY
int main(int argc, char **argv) {
    if (!prepare_source_output(stderr)) fail(ERR_WRITE);
    return source_command(argc, argv);
}
#endif
#endif
