#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include "../src/run.h"
#include <wchar.h>
#include "../src/codegen/codegen.h"
#include "../src/diagnostic.h"

static wchar_t stage[MAX_PATH], assembly[MAX_PATH], binary[MAX_PATH];
static FILE *stream;

static void cleanup(void) {
    if (stream) fclose(stream);
    DeleteFileW(assembly);
    DeleteFileW(binary);
    RemoveDirectoryW(stage);
}

static void full_path(const wchar_t *name, wchar_t *path) {
    DWORD n = GetFullPathNameW(name, MAX_PATH, path, NULL);
    if (!n || n >= MAX_PATH) fail(ERR_OPEN_OUTPUT);
}

static BOOL file_info(const wchar_t *path, BY_HANDLE_FILE_INFORMATION *info) {
    HANDLE file = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = GetFileInformationByHandle(file, info);
    CloseHandle(file);
    return ok;
}

static void check_output(const wchar_t *source, const wchar_t *dest) {
    BY_HANDLE_FILE_INFORMATION src, dst;
    if (!file_info(source, &src)) fail(ERR_OPEN_INPUT);
    if (!file_info(dest, &dst)) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) fail(ERR_OPEN_OUTPUT);
        return;
    }
    if (dst.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) fail(ERR_OPEN_OUTPUT);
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

static void compile(const wchar_t *source) {
    char *code = read_source(_wfopen(source, L"rb"));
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

int wmain(int argc, wchar_t **argv) {
    const wchar_t *input = NULL, *output = NULL;
    BOOL emit = FALSE;
    int format = argc > 1 && !wcscmp(argv[1], L"" CHARLESS_FORMAT_COMMAND);
    int source_only = format || (argc > 1 && !wcscmp(argv[1], L"" CHARLESS_RUN_COMMAND));
    for (int i = 1 + source_only; i < argc; ++i) {
        if (source_only && (!wcscmp(argv[i], L"-s") || !wcscmp(argv[i], L"-o")))
            fail(ERR_RUN_MODE);
        if (!wcscmp(argv[i], L"-s")) emit = TRUE;
        else if (!wcscmp(argv[i], L"-o")) {
            if (++i == argc) fail(ERR_MISSING_OUTPUT);
            output = argv[i];
        } else {
            if (input) fail(ERR_MULTIPLE_INPUTS);
            input = argv[i];
        }
    }
    if (!input) fail(ERR_NO_INPUT);
    wchar_t src[MAX_PATH], dst[MAX_PATH], name[MAX_PATH];
    full_path(input, src);
    const wchar_t *base = wcsrchr(src, L'\\');
    if (!base) fail(ERR_EXTENSION);
    const wchar_t *ext = wcsrchr(++base, L'.');
    BOOL is_asm = ext && !_wcsicmp(ext, L".s");
    if (!is_asm && (!ext || wcscmp(ext, L".63"))) fail(ERR_EXTENSION);
    if (source_only) {
        if (is_asm) fail(ERR_RUN_MODE);
        FILE *file = _wfopen(src, L"rb");
        return format ? format_source(file) : run_source(file);
    }
    if (is_asm && emit) fail(ERR_ASM_MODE);
    if (!output && emit) {
        wcscpy(name, base);
        wcscpy(name + (ext - base), L".s");
        output = name;
    }
    full_path(output ? output : L"63.out.exe", dst);
    check_output(src, dst);
    prepare(dst);
    if (is_asm) {
        if (!CopyFileW(src, assembly, TRUE)) fail(ERR_READ);
        SetFileAttributesW(assembly, FILE_ATTRIBUTE_NORMAL);
    } else compile(src);
    if (!emit) assemble();
    if (!MoveFileExW(emit ? assembly : binary, dst,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) fail(ERR_RENAME);
    return 0;
}
