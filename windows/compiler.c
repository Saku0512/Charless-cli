#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <winternl.h>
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
static HANDLE stage_handle = INVALID_HANDLE_VALUE;
static HANDLE stage_parent = INVALID_HANDLE_VALUE;
static wchar_t requested_parent[MAX_PATH], anchored_dest[MAX_PATH];
static BY_HANDLE_FILE_INFORMATION compile_source, compile_destination;
static int destination_exists;

static void cleanup(void) {
    if (stream) fclose(stream);
    DeleteFileW(assembly);
    DeleteFileW(binary);
    if (stage_handle != INVALID_HANDLE_VALUE) CloseHandle(stage_handle);
    RemoveDirectoryW(stage);
    if (stage_parent != INVALID_HANDLE_VALUE) CloseHandle(stage_parent);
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

static int same_identity(const BY_HANDLE_FILE_INFORMATION *a, const BY_HANDLE_FILE_INFORMATION *b);

static void check_output_name(const wchar_t *dest) {
    // Check the namespace before opening even the output parent.
    const wchar_t *base = wcsrchr(dest, L'\\');
    base = base ? base + 1 : dest;
    if (source_device_path(dest) || wcschr(base, L':') || reserved_output_name(base))
        fail(ERR_OPEN_OUTPUT);
}

static void check_output(FILE *source, const wchar_t *dest) {
    BY_HANDLE_FILE_INFORMATION *src = &compile_source, *dst = &compile_destination;
    if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(source)), src))
        fail(ERR_OPEN_INPUT);
    check_output_name(dest);
    DWORD attrs = GetFileAttributesW(dest);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) fail(ERR_OPEN_OUTPUT);
        return;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) fail(ERR_OPEN_OUTPUT);
    if (!file_info(dest, dst) || (dst->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        fail(ERR_OPEN_OUTPUT);
    if (same_identity(src, dst)) fail(ERR_SAME_FILE);
    destination_exists = 1;
}

// The source (and any formatter backup) can be more restrictive than its
// parent directory. Create staging with a protected, inheritable DACL from
// the start, never by changing permissions after opening a public file.
// A held directory handle denies rename/delete while path-based tools use it.
static int private_stage(const wchar_t *name) {
    HANDLE token;
    DWORD length = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &length);
    TOKEN_USER *user = length ? malloc(length) : NULL;
    if (!user || !GetTokenInformation(token, TokenUser, user, length, &length)) {
        CloseHandle(token);
        free(user);
        return 0;
    }
    CloseHandle(token);
    PSID sid = user->User.Sid;
    DWORD acl_size = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(sid);
    PACL acl = malloc(acl_size);
    SECURITY_DESCRIPTOR security;
    int result = 0;
    if (!acl || !InitializeAcl(acl, acl_size, ACL_REVISION) ||
        !AddAccessAllowedAceEx(acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_ALL_ACCESS, sid) ||
        !InitializeSecurityDescriptor(&security, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&security, sid, FALSE) ||
        !SetSecurityDescriptorDacl(&security, TRUE, acl, FALSE) ||
        !SetSecurityDescriptorControl(&security, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        goto done;
    // Atomically obtain the protected directory handle at creation, relative
    // to a pinned parent. A prior abandoned same-owner directory cannot be
    // substituted between a Win32 create-by-path and an open-by-path.
    USHORT bytes = (USHORT)(wcslen(name) * sizeof(wchar_t));
    UNICODE_STRING relative = {bytes, bytes, (PWSTR)name};
    OBJECT_ATTRIBUTES attrs;
    InitializeObjectAttributes(&attrs, &relative, OBJ_CASE_INSENSITIVE, stage_parent, &security);
    IO_STATUS_BLOCK io = {0};
    HANDLE handle = INVALID_HANDLE_VALUE;
    NTSTATUS status = NtCreateFile(&handle,
        READ_CONTROL | FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY | SYNCHRONIZE,
        &attrs, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
        FILE_CREATE, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (status < 0) {
        DWORD error = RtlNtStatusToDosError(status);
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) result = -1;
        goto done;
    }
    // Verify the filesystem honored the protected DACL before placing data.
    // FILE_LIST_DIRECTORY participates in Windows sharing checks, unlike
    // metadata-only opens, so the held handle prevents directory deletion.
    BY_HANDLE_FILE_INFORMATION info;
    PSID owner = NULL;
    PACL actual = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;
    ACCESS_ALLOWED_ACE *ace = NULL;
    if (GetFileInformationByHandle(handle, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        GetSecurityInfo(handle, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, NULL, &actual, NULL, &descriptor) == ERROR_SUCCESS &&
        owner && EqualSid(owner, sid) && actual && actual->AceCount == 1 &&
        GetSecurityDescriptorControl(descriptor, &control, &revision) &&
        (control & SE_DACL_PROTECTED) &&
        GetAce(actual, 0, (void **)&ace) &&
        ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
        ace->Header.AceFlags == (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE) &&
        ace->Mask == FILE_ALL_ACCESS && EqualSid(&ace->SidStart, sid)) {
        stage_handle = handle;
        result = 1;
    } else {
        // Don't remove a pathname whose ownership could not be established.
        CloseHandle(handle);
    }
    if (descriptor) LocalFree(descriptor);
done:
    free(acl);
    free(user);
    return result;
}

static int same_identity(const BY_HANDLE_FILE_INFORMATION *a,
                         const BY_HANDLE_FILE_INFORMATION *b) {
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber &&
           a->nFileIndexHigh == b->nFileIndexHigh && a->nFileIndexLow == b->nFileIndexLow;
}

static int destination_matches(void) {
    DWORD attributes = GetFileAttributesW(anchored_dest);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return !destination_exists && GetLastError() == ERROR_FILE_NOT_FOUND;
    BY_HANDLE_FILE_INFORMATION current;
    return destination_exists && !(attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        file_info(anchored_dest, &current) &&
        !(current.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !same_identity(&compile_source, &current) &&
        same_identity(&compile_destination, &current) &&
        current.nFileSizeLow == compile_destination.nFileSizeLow &&
        current.nFileSizeHigh == compile_destination.nFileSizeHigh &&
        CompareFileTime(&current.ftLastWriteTime, &compile_destination.ftLastWriteTime) == 0;
}

static int parent_matches(void) {
    BY_HANDLE_FILE_INFORMATION held, current;
    return stage_parent != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandle(stage_parent, &held) &&
        file_info(requested_parent, &current) && same_identity(&held, &current);
}

// Use a fresh sibling directory so failed builds never truncate the destination.
static void prepare(const wchar_t *dest) {
    const wchar_t *slash = wcsrchr(dest, L'\\');
    if (!slash || slash - dest > MAX_PATH - 48) fail(ERR_OPEN_OUTPUT);
    int prefix = (int)(slash - dest + 1);
    wmemcpy(requested_parent, dest, prefix);
    requested_parent[prefix] = 0;
    if (prefix > 3 && !(prefix == 7 && requested_parent[5] == L':') &&
        !(requested_parent[prefix - 2] == L'}' && !wcsncmp(requested_parent, L"\\\\?\\Volume{", 11)))
        requested_parent[prefix - 1] = 0;
    stage_parent = CreateFileW(requested_parent,
        FILE_LIST_DIRECTORY | FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | READ_CONTROL | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (stage_parent == INVALID_HANDLE_VALUE) fail(ERR_OPEN_OUTPUT);
    DWORD flags;
    if (!GetVolumeInformationByHandleW(stage_parent, NULL, 0, NULL, NULL, &flags, NULL, 0) ||
        !(flags & FILE_PERSISTENT_ACLS)) fail(ERR_OPEN_OUTPUT);
    // Resolve the pinned parent, not the user's potentially redirected
    // junction/alias, for all subsequent path-only tool operations.
    wchar_t canonical[MAX_PATH];
    DWORD length = GetFinalPathNameByHandleW(stage_parent, canonical, MAX_PATH,
                                             FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length >= MAX_PATH) fail(ERR_OPEN_OUTPUT);
    // Preserve the extended canonical form for filesystem operations.
    // Stripping it would normalize explicit names ending in dots/spaces.
    const wchar_t *parent = canonical;
    wchar_t leaf[MAX_PATH];
    wcscpy(leaf, slash + 1);
    // An ordinary DOS name is normalized, unlike an explicit extended
    // name. Preserve that distinction while anchoring the physical parent.
    if (wcsncmp(dest, L"\\\\?\\", 4)) {
        size_t n = wcslen(leaf);
        while (n && (leaf[n - 1] == L'.' || leaf[n - 1] == L' ')) leaf[--n] = 0;
    }
    size_t parent_len = wcslen(parent);
    const wchar_t *separator = parent_len && parent[parent_len - 1] == L'\\' ? L"" : L"\\";
    if (!*leaf || !parent_len || parent_len + 48 >= MAX_PATH ||
        swprintf(anchored_dest, MAX_PATH, L"%ls%ls%ls", parent, separator, leaf) < 0 ||
        !parent_matches()) fail(ERR_OPEN_OUTPUT);
    for (int i = 0; i < 100; ++i) {
        wchar_t name[48];
        swprintf(name, 48, L".63-%lu-%d", GetCurrentProcessId(), i);
        if (swprintf(stage, MAX_PATH, L"%ls%ls%ls", parent, separator, name) < 0) break;
        int created = private_stage(name);
        if (created == 1) {
            swprintf(assembly, MAX_PATH, L"%ls\\input.s", stage);
            swprintf(binary, MAX_PATH, L"%ls\\output.exe", stage);
            if (atexit(cleanup)) {
                cleanup();
                fail(ERR_MEMORY);
            }
            if (!parent_matches()) fail(ERR_OPEN_OUTPUT);
            return;
        }
        if (created != -1) break;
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
    // Ordinary DOS/UNC cwd for the external assembler, but only when it
    // denotes the actual pinned staging directory. All file operations in
    // this process retain the extended canonical path.
    wchar_t working[MAX_PATH];
    wcscpy(working, stage);
    const wchar_t *cwd = working;
    if (!wcsncmp(working, L"\\\\?\\UNC\\", 8)) {
        working[6] = L'\\';
        cwd = working + 6;
    } else if (!wcsncmp(working, L"\\\\?\\", 4) && wcslen(working) >= 7 && working[5] == L':') {
        cwd = working + 4;
    }
    BY_HANDLE_FILE_INFORMATION held, actual;
    if (!GetFileInformationByHandle(stage_handle, &held) ||
        !file_info(cwd, &actual) || !same_identity(&held, &actual)) {
        CloseHandle(null);
        fail(ERR_LINK);
    }
    BOOL started = CreateProcessW(tool, args, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                                  NULL, cwd, &si, &pi);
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
    else if (!parent_matches() || !same_target(anchored_dest, &original, snapshot)) error = ERR_UNSAFE_REPLACE;
    else error = replace_source(anchored_dest, assembly, stage);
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
    const wchar_t *output_name = output ? output : L"63.out.exe";
    // Explicit device/extended paths can denote literal trailing dots or
    // spaces. Do not rely on full-path or publication APIs preserving this
    // distinction: reject the ambiguous spelling before normalizing it.
    size_t output_length = wcslen(output_name);
    if (output_length > 4 &&
        (!wcsncmp(output_name, L"\\\\?\\", 4) || !wcsncmp(output_name, L"\\\\.\\", 4)) &&
        (output_name[output_length - 1] == L'.' || output_name[output_length - 1] == L' ')) {
        // Also avoid a diagnostic write to the ordinary neighboring name
        // if it is the inherited stderr destination.
        wchar_t adjacent[MAX_PATH];
        if (output_length >= MAX_PATH) suppress_diagnostic_output();
        else {
            wcscpy(adjacent, output_name);
            while (output_length > 4 &&
                   (adjacent[output_length - 1] == L'.' || adjacent[output_length - 1] == L' '))
                adjacent[--output_length] = 0;
            wchar_t *adjacent_paths[] = {adjacent, NULL};
            guard_diagnostic_paths(adjacent_paths);
        }
        free(derived);
        argument_error(source_args, assembly_requested, source_only, ERR_OPEN_OUTPUT);
    }
    int output_ok = full_path(output_name, dst);
    free(derived);
    if (!output_ok) argument_error(source_args, assembly_requested, source_only, ERR_OPEN_OUTPUT);
    wchar_t *paths[] = {src, dst, NULL};
    if (emit) guard_assembly_streams(paths);
    else guard_diagnostic_paths(paths);
    FILE *file = open_regular_input(src, paths);
    guard_input_streams(file, emit);
    check_output_name(dst);
    prepare(dst);
    wchar_t *anchored_paths[] = {src, anchored_dest, NULL};
    if (emit) guard_assembly_streams(anchored_paths);
    else guard_diagnostic_paths(anchored_paths);
    check_output(file, anchored_dest);
    if (is_asm) {
        FILE *out = _wfopen(assembly, L"wb");
        if (!out) fail(ERR_OPEN_OUTPUT);
        int error = copy_assembly(file, out);
        if (error) fail(error);
    } else compile(file);
    if (!emit) assemble();
    if (emit) guard_assembly_streams(paths);
    else guard_diagnostic_paths(paths);
    if (!parent_matches() || !destination_matches()) fail(ERR_RENAME);
    if (!MoveFileExW(emit ? assembly : binary, anchored_dest,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) fail(ERR_RENAME);
    return 0;
}
