#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#else
#define WIN32_LEAN_AND_MEAN
#endif
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <signal.h>
#endif

#include "utils.h"
#include "output_guard.h"
#include "file_identity.h"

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

static int diagnostic_suppressed;

void suppress_diagnostic_output(void) {
    diagnostic_suppressed = 1;
}

_Noreturn void exit_with_diagnostic(enum ErrorCode code, int opcode, size_t position) {
    if (!diagnostic_suppressed) {
        fprintf(stderr, CHARLESS_DIAGNOSTIC_FORMAT, (int)code, opcode, position);
        fflush(stderr);
    }
    exit(EXIT_FAILURE);
}

_Noreturn void fail_at(enum ErrorCode code, int opcode, size_t position) {
    if (diagnostic_suppressed || !prepare_diagnostic_stream(code, opcode, position))
        exit(EXIT_FAILURE);
    exit_with_diagnostic(code, opcode, position);
}

void report_compile_status(const char *message, const char *path) {
    // The output file has already been published. Status is informational;
    // never report a successful compilation as failed just because its status
    // destination is unavailable. Do not touch a contended/undersized file.
    int regular;
    if (!prepare_source_output(stdout) || !output_stream_regular(stdout, &regular)) return;
    if (regular) {
        if (!source_output_lock(stdout, 1)) return;
        uintmax_t budget;
        size_t message_len = strlen(message), path_len = strlen(path);
        if (!output_budget(stdout, &budget) || message_len > budget ||
            path_len >= budget - message_len) {
            source_output_lock(stdout, 0);
            return;
        }
    }
    fprintf(stdout, "%s%s\n", message, path);
    fflush(stdout);
    if (regular) source_output_lock(stdout, 0);
}

int control_streams_safe(void) {
    SourceFile input = {0}, output = {0}, debug = {0};
    int input_ok = inspect_file(stdin, &input);
    // Closed/nonregular control streams are handled by the CLI's existing
    // input path. Terminals and pipes may deliberately share a connection.
    if (!input.regular) return 1;
    if (!input_ok) return 0;
    inspect_file(stdout, &output);
    inspect_file(stderr, &debug);
    // Reject before *any* protocol or diagnostic can become new input.
    // same_file also rejects a regular stream with unverifiable identity.
    return !same_file(&input, &output) && !same_file(&input, &debug);
}
