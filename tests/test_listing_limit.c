// Exercise the CLI with unavailable resource limits and file identities. Keep fault injection
// out of the installed binary and independent of platform linker options.
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <sys/resource.h>
#include <stdlib.h>
#include "../src/file_identity.h"

static int unavailable_limit(int resource, struct rlimit *limit) {
    (void)resource;
    (void)limit;
    errno = EPERM;
    return -1;
}

// Model a disk handle for which GetFileInformationByHandle could not supply
// an identity. The stream is still writable, so diagnostics need to fail closed.
static int unavailable_identity(FILE *stream, SourceFile *file) {
    int ok = inspect_file(stream, file);
    if (file->regular && getenv("CHARLESS_TEST_UNKNOWN_IDENTITY")) {
        file->identified = 0;
        return 0;
    }
    return ok;
}

#define inspect_file unavailable_identity
#define getrlimit unavailable_limit
#define CHARLESS_VM_ONLY
#include "../src/run.c"
