#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <signal.h>
#endif

#include "utils.h"

// Function to check if a filename ends with a specific extension
int ends_with(const char *str, const char *suffix) {
    if (!str || !suffix) return 0;
    size_t len_str = strlen(str);
    size_t len_suffix = strlen(suffix);
    if (len_suffix > len_str) return 0;
    return strncmp(str + len_str - len_suffix, suffix, len_suffix) == 0;
}

int prepare_source_output(FILE *stream) {
#ifdef _WIN32
    // Listings and formatted sources use LF. Keep native diagnostic endings.
    return stream == stderr || _setmode(_fileno(stream), _O_BINARY) != -1;
#else
    // Both listing and diagnostic writes can encounter EPIPE or EFBIG.
    (void)stream;
    return signal(SIGPIPE, SIG_IGN) != SIG_ERR && signal(SIGXFSZ, SIG_IGN) != SIG_ERR;
#endif
}
