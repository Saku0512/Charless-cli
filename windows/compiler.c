#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <io.h>
#include <fcntl.h>
#include <string.h>
#include "../src/run.h"
#include "../src/utils.h"
#include <wchar.h>
#include "../src/codegen/codegen.h"
#include "../src/diagnostic.h"
#include "replace.h"

static wchar_t stage[MAX_PATH], assembly[MAX_PATH], binary[MAX_PATH];
static FILE *stream;

static void cleanup(void) {
    if (stream) fclose(stream);
    DeleteFileW(assembly);
    DeleteFileW(binary);
    RemoveDirectoryW(stage);
}

static int full_path(const wchar_t *name, wchar_t *path) {
    DWORD n = GetFullPathNameW(name, MAX_PATH, path, NULL);
    return n && n < MAX_PATH;
}

static BOOL file_info(const wchar_t *path, BY_HANDLE_FILE_INFORMATION *info) {
    HANDLE file = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, info);
    CloseHandle(file);
    return ok;
}

// DOS device basenames can denote a device even with a file extension.
static int reserved_output_name(const wchar_t *name) {
    size_t len = wcscspn(name, L".");
    while (len && name[len - 1] == L' ') --len;
    if (len == 3)
        return !_wcsnicmp(name, L"CON", 3) || !_wcsnicmp(name, L"PRN", 3) ||
               !_wcsnicmp(name, L"AUX", 3) || !_wcsnicmp(name, L"NUL", 3);
    if (len == 4 && (!_wcsnicmp(name, L"COM", 3) || !_wcsnicmp(name, L"LPT", 3)))
        return (name[3] >= L'1' && name[3] <= L'9') ||
               name[3] == 0x00b9 || name[3] == 0x00b2 || name[3] == 0x00b3;
    return (len == 6 && !_wcsnicmp(name, L"CONIN$", 6)) ||
           (len == 7 && !_wcsnicmp(name, L"CONOUT$", 7));
}

static void check_output(FILE *source, const wchar_t *dest) {
    BY_HANDLE_FILE_INFORMATION src, dst;
    if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(source)), &src))
        fail(ERR_OPEN_INPUT);
    // Check the namespace and metadata before opening an output handle.
    // In particular, never open named pipes or device paths as output files.
    const wchar_t *base = wcsrchr(dest, L'\\');
    base = base ? base + 1 : dest;
    if (source_device_path(dest) || wcschr(base, L':') || reserved_output_name(base))
        fail(ERR_OPEN_OUTPUT);
    DWORD attrs = GetFileAttributesW(dest);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) fail(ERR_OPEN_OUTPUT);
        return;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) fail(ERR_OPEN_OUTPUT);
    if (!file_info(dest, &dst) || (dst.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        fail(ERR_OPEN_OUTPUT);
    if (src.dwVolumeSerialNumber == dst.dwVolumeSerialNumber &&
        src.nFileIndexHigh == dst.nFileIndexHigh && src.nFileIndexLow == dst.nFileIndexLow)
        fail(ERR_SAME_FILE);
}

// Use a fresh sibling directory so failed builds never truncate the destination.
static void prepare(const wchar_t *dest) {
    const wchar_t *slash = wcsrchr(dest, L'\\');
    if (!slash || slash - dest > MAX_PATH - 48) fail(ERR_OPEN_OUTPUT);
    int prefix = (int)(slash - dest + 1);
    wmemcpy(stage, dest, prefix);
    for (int i = 0; i < 100; ++i) {
        swprintf(stage + prefix, MAX_PATH - prefix, L".63-%lu-%d", GetCurrentProcessId(), i);
        if (CreateDirectoryW(stage, NULL)) {
            swprintf(assembly, MAX_PATH, L"%ls\\input.s", stage);
            swprintf(binary, MAX_PATH, L"%ls\\output.exe", stage);
            if (atexit(cleanup)) {
                cleanup();
                fail(ERR_MEMORY);
            }
            return;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    fail(ERR_OPEN_OUTPUT);
}

static void compile(FILE *source) {
    char *code = read_source(source);
    stream = _wfopen(assembly, L"wb");
    if (!stream) fail(ERR_OPEN_OUTPUT);
    generate_code(stream, code);
    free(code);
    int failed = ferror(stream);
    int closed = fclose(stream);
    stream = NULL;
    if (failed || closed) fail(ERR_WRITE);
}

// The assembler gets only ASCII basenames. No shell or user-supplied command line.
static void assemble(void) {
    wchar_t tool[MAX_PATH], args[] = L"fasm.exe input.s output.exe";
    DWORD n = GetModuleFileNameW(NULL, tool, MAX_PATH);
    if (!n || n >= MAX_PATH) fail(ERR_LINK);
    wchar_t *slash = wcsrchr(tool, L'\\');
    if (!slash || slash - tool >= MAX_PATH - 10) fail(ERR_LINK);
    wcscpy(slash + 1, L"fasm.exe");
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE null = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    if (null == INVALID_HANDLE_VALUE) fail(ERR_LINK);
    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdError = si.hStdOutput = si.hStdInput = null;
    PROCESS_INFORMATION pi;
    BOOL started = CreateProcessW(tool, args, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                                  NULL, stage, &si, &pi);
    CloseHandle(null);
    if (!started) fail(ERR_LINK);
    CloseHandle(pi.hThread);
    DWORD status;
    BOOL ok = WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0 &&
              GetExitCodeProcess(pi.hProcess, &status) && status == 0;
    CloseHandle(pi.hProcess);
    if (!ok) fail(ERR_LINK);
}

static int safe_target(const BY_HANDLE_FILE_INFORMATION *info) {
    return info->nNumberOfLinks == 1 &&
           !(info->dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY |
                                       FILE_ATTRIBUTE_REPARSE_POINT));
}

// Takes ownership of the handle, including on failure.
static FILE *input_stream(HANDLE input) {
    int fd = _open_osfhandle((intptr_t)input, _O_RDONLY | _O_BINARY);
    if (fd == -1) {
        CloseHandle(input);
        return NULL;
    }
    FILE *file = _fdopen(fd, "rb");
    if (!file) {
        _close(fd);
        return NULL;
    }
    return file;
}

static int same_target(const wchar_t *path, const BY_HANDLE_FILE_INFORMATION *original,
                       const char *snapshot) {
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return 0;
    HANDLE input = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (input == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION now;
    if (GetFileType(input) != FILE_TYPE_DISK || !GetFileInformationByHandle(input, &now) ||
        !safe_target(&now)) {
        CloseHandle(input);
        return 0;
    }
    FILE *file = input_stream(input);
    if (!file) return 0;
    int match = source_matches(file, snapshot);
    if (fclose(file) || !match) return 0;
    attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
           file_info(path, &now) && safe_target(&now) &&
           now.dwVolumeSerialNumber == original->dwVolumeSerialNumber &&
           now.nFileIndexHigh == original->nFileIndexHigh &&
           now.nFileIndexLow == original->nFileIndexLow &&
           now.nFileSizeHigh == original->nFileSizeHigh &&
           now.nFileSizeLow == original->nFileSizeLow &&
           CompareFileTime(&now.ftLastWriteTime, &original->ftLastWriteTime) == 0;
}

static int format_in_place(const wchar_t *path) {
    // Reject alternate streams and open the final component without following links.
    if (source_device_path(path) || wcschr(path + 2, L':')) fail(ERR_UNSAFE_REPLACE);
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) fail(ERR_OPEN_INPUT);
        fail(ERR_UNSAFE_REPLACE);
    }
    if (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY))
        fail(ERR_UNSAFE_REPLACE);
    HANDLE input = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                               NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (input == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) fail(ERR_OPEN_INPUT);
        fail(ERR_UNSAFE_REPLACE);
    }
    BY_HANDLE_FILE_INFORMATION original;
    if (GetFileType(input) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(input, &original) || !safe_target(&original)) {
        CloseHandle(input);
        fail(ERR_UNSAFE_REPLACE);
    }
    FILE *file = input_stream(input);
    if (!file) fail(ERR_OPEN_INPUT);
    guard_input_streams(file, 0);
    char *snapshot;
    char *output = format_source(file, &snapshot);
    if (!output) return 0;

    // Reuse the compiler's private sibling directory and exit cleanup.
    prepare(path);
    HANDLE temp = CreateFileW(assembly, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (temp == INVALID_HANDLE_VALUE) {
        free(snapshot);
        free(output);
        fail(ERR_OPEN_OUTPUT);
    }
    size_t size = strlen(output);
    DWORD written;
    BOOL ok = size <= MAXDWORD && WriteFile(temp, output, (DWORD)size, &written, NULL) &&
              written == size && FlushFileBuffers(temp);
    free(output);
    int error = 0;
    if (!CloseHandle(temp) || !ok) error = ERR_WRITE;
    else if (!same_target(path, &original, snapshot)) error = ERR_UNSAFE_REPLACE;
    else error = replace_source(path, assembly, stage);
    free(snapshot);
    if (error) fail(error);
    return 0;
}

static BOOL is_assembly_extension(const wchar_t *ext) {
    return ext && !_wcsicmp(ext, L".s");
}

static _Noreturn void argument_error(wchar_t *const *args, int assembly, int source_only, int code) {
    if (assembly) assembly_command_error(args, code);
    if (source_only) source_command_error(args, code);
    compile_command_error(args, code);
}

int wmain(int argc, wchar_t **argv) {
    if (!prepare_source_output(stderr)) fail(ERR_WRITE);
    if (info_command(argc, argv) == 0) return 0;
    if (argc > 1 && !wcscmp(argv[1], L"" CHARLESS_INTERACTIVE_COMMAND))
        return interactive_command(argc, argv);
    wchar_t *input = NULL, *output = NULL;
    BOOL numeric_asm = argc > 1 && !wcscmp(argv[1], L"" CHARLESS_ASSEMBLY_COMMAND);
    BOOL emit = numeric_asm;
    BOOL multiple_inputs = FALSE;
    int check = argc > 1 && !wcscmp(argv[1], L"" CHARLESS_CHECK_COMMAND);
    int disassemble = argc > 1 && !wcscmp(argv[1], L"" CHARLESS_DISASSEMBLE_COMMAND);
    int format = argc > 1 && !wcscmp(argv[1], L"" CHARLESS_FORMAT_COMMAND);
    int trace = argc > 1 && !wcscmp(argv[1], L"" CHARLESS_TRACE_COMMAND);
    if (trace && !control_streams_safe()) return EXIT_FAILURE;
    int inspect = check || disassemble || format || trace;
    int source_only = inspect || (argc > 1 && !wcscmp(argv[1], L"" CHARLESS_RUN_COMMAND));
    int write_back = format && argc > 2 && !wcscmp(argv[2], L"" CHARLESS_WRITE_OPTION);
    wchar_t **source_args = source_only ? argv + 2 + write_back : argv + 1;
    int assembly_requested = numeric_asm ||
        (!source_only && legacy_assembly_requested(argv + 1));
    if (assembly_requested) source_args = argv + 1 + numeric_asm;
    if (numeric_asm) {
        AssemblyArguments args = assembly_arguments(argv + 2);
        input = args.input;
        output = args.output;
        source_args = argv + 2;
    } else for (int i = 1 + source_only + write_back; i < argc; ++i) {
        if (source_only && (!wcscmp(argv[i], L"-s") || !wcscmp(argv[i], L"-o")))
            source_command_error(source_args, ERR_RUN_MODE);
        if (!wcscmp(argv[i], L"-s")) emit = TRUE;
        else if (!wcscmp(argv[i], L"-o")) {
            if (++i == argc) argument_error(source_args, assembly_requested, source_only, ERR_MISSING_OUTPUT);
            output = argv[i];
        } else if (inspect && is_assembly_extension(wcsrchr(argv[i], L'.'))) {
            source_command_error(source_args, ERR_RUN_MODE);
        } else if (!input) {
            input = argv[i];
        } else {
            if (!inspect) argument_error(source_args, assembly_requested, source_only, ERR_MULTIPLE_INPUTS);
            // Check all arguments for unsupported options and extensions first.
            multiple_inputs = TRUE;
        }
    }
    if (multiple_inputs) source_command_error(source_args, ERR_MULTIPLE_INPUTS);
    if (!input) argument_error(source_args, assembly_requested, source_only, ERR_NO_INPUT);
    wchar_t src[MAX_PATH], dst[MAX_PATH];
    if (!full_path(input, src)) argument_error(source_args, assembly_requested, source_only, ERR_OPEN_INPUT);
    const wchar_t *base = wcsrchr(src, L'\\');
    if (!base) argument_error(source_args, assembly_requested, source_only, ERR_EXTENSION);
    const wchar_t *ext = wcsrchr(++base, L'.');
    BOOL is_asm = is_assembly_extension(ext);
    if (!is_asm && (!ext || wcscmp(ext, L".63")))
        argument_error(source_args, assembly_requested, source_only, ERR_EXTENSION);
    if (source_only) {
        if (is_asm) source_command_error(source_args, ERR_RUN_MODE);
        if (write_back) {
            wchar_t *paths[] = {src, NULL};
            guard_diagnostic_paths(paths);
            return format_in_place(src);
        }
        FILE *file = open_regular_input(src, source_args);
        if (trace) return trace_source(file);
        if (check) return check_source(file);
        if (disassemble) return disassemble_source(file);
        return format ? print_formatted(file) : run_source(file);
    }
    if (is_asm && emit) assembly_command_error(source_args, ERR_ASM_MODE);
    wchar_t *derived = NULL;
    if (!output && emit) {
        derived = assembly_default_output(src);
        if (!derived) assembly_command_error(source_args, ERR_MEMORY);
        output = derived;
    }
    int output_ok = full_path(output ? output : L"63.out.exe", dst);
    free(derived);
    if (!output_ok) argument_error(source_args, assembly_requested, source_only, ERR_OPEN_OUTPUT);
    wchar_t *paths[] = {src, dst, NULL};
    if (emit) guard_assembly_streams(paths);
    else guard_diagnostic_paths(paths);
    FILE *file = open_regular_input(src, paths);
    guard_input_streams(file, emit);
    check_output(file, dst);
    prepare(dst);
    if (is_asm) {
        FILE *out = _wfopen(assembly, L"wb");
        if (!out) fail(ERR_OPEN_OUTPUT);
        int error = copy_assembly(file, out);
        if (error) fail(error);
    } else compile(file);
    if (!emit) assemble();
    if (!MoveFileExW(emit ? assembly : binary, dst,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) fail(ERR_RENAME);
    return 0;
}
