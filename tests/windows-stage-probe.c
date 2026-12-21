// Test-only assembler: inspect the real compiler's intermediate directory
// and input before publication. A shared parent grants Everyone access; the
// compiler's children must not inherit those rights.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static int private_acl(const wchar_t *name, PSID user, int directory) {
    PSID owner = NULL;
    PACL acl = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    DWORD status = GetNamedSecurityInfoW((LPWSTR)name, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &owner, NULL, &acl, NULL, &descriptor);
    if (status != ERROR_SUCCESS) return 0;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;
    int ok = owner && (!directory || EqualSid(owner, user)) && acl && acl->AceCount == 1 &&
        GetSecurityDescriptorControl(descriptor, &control, &revision) &&
        (!directory || (control & SE_DACL_PROTECTED));
    ACCESS_ALLOWED_ACE *ace = NULL;
    if (ok) ok = GetAce(acl, 0, (void **)&ace) &&
        ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
        EqualSid(&ace->SidStart, user) && (ace->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS;
    LocalFree(descriptor);
    return ok;
}

// The child's own working-directory handle can also deny deletion. Move
// out first so the only pin we depend on belongs to the compiler process.
static int directory_pinned(const wchar_t *dir) {
    wchar_t parent[MAX_PATH];
    wcscpy(parent, dir);
    wchar_t *slash = wcsrchr(parent, L'\\');
    if (!slash) return 0;
    slash[1] = 0;
    if (!SetCurrentDirectoryW(parent)) return 0;
    HANDLE deletion = CreateFileW(dir, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    int blocked = deletion == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION;
    if (deletion != INVALID_HANDLE_VALUE) CloseHandle(deletion);
    return SetCurrentDirectoryW(dir) && blocked;
}

// Optional test synchronization, outside the private stage. It lets the
// lifecycle test redirect a destination junction while the real compiler
// is waiting on its assembler (the fake assembler still checks stage ACL).
static int wait_for_test(void) {
    wchar_t ready[MAX_PATH], go[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"CHARLESS_STAGE_READY", ready, MAX_PATH);
    if (!n) return 1;
    DWORD m = GetEnvironmentVariableW(L"CHARLESS_STAGE_GO", go, MAX_PATH);
    if (n >= MAX_PATH || !m || m >= MAX_PATH) return 0;
    HANDLE event = CreateFileW(ready, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (event == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(event);
    for (int i = 0; i < 750; ++i) {
        if (GetFileAttributesW(go) != INVALID_FILE_ATTRIBUTES) return 1;
        Sleep(20);
    }
    return 0;
}

int wmain(void) {
    HANDLE token;
    DWORD size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 1;
    GetTokenInformation(token, TokenUser, NULL, 0, &size);
    TOKEN_USER *user = size ? malloc(size) : NULL;
    wchar_t dir[MAX_PATH];
    DWORD len = GetCurrentDirectoryW(MAX_PATH, dir);
    int ok = user && len && len < MAX_PATH && GetTokenInformation(token, TokenUser, user, size, &size) &&
        private_acl(dir, user->User.Sid, 1) && private_acl(L"input.s", user->User.Sid, 0) &&
        directory_pinned(dir);
    CloseHandle(token);
    free(user);
    if (!ok || !wait_for_test()) return 2;
    FILE *out = _wfopen(L"output.exe", L"wb");
    if (!out) return 3;
    int written = fputs("protected-stage", out) >= 0;
    return fclose(out) || !written ? 4 : 0;
}
