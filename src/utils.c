#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <signal.h>
#endif

#include "diagnostic.h"
#include "utils.h"

// Function to check if a filename ends with a specific extension
int ends_with(const char *str, const char *suffix) {
    if (!str || !suffix) return 0;
    size_t len_str = strlen(str);
    size_t len_suffix = strlen(suffix);
    if (len_suffix > len_str) return 0;
    return strncmp(str + len_str - len_suffix, suffix, len_suffix) == 0;
}

void prepare_source_stdout(void) {
#ifdef _WIN32
    // Keep line endings identical across platforms.
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) fail(ERR_WRITE);
#else
    // Let the caller report EPIPE and EFBIG using the numeric diagnostic.
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR || signal(SIGXFSZ, SIG_IGN) == SIG_ERR)
        fail(ERR_WRITE);
#endif
}
