// Exercise the CLI with an unavailable resource limit. Keep fault injection
// out of the installed binary and independent of platform linker options.
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <sys/resource.h>

static int unavailable_limit(int resource, struct rlimit *limit) {
    (void)resource;
    (void)limit;
    errno = EPERM;
    return -1;
}

#define getrlimit unavailable_limit
#define CHARLESS_VM_ONLY
#include "../src/run.c"
