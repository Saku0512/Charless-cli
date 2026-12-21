#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "diagnostic.h"
#include "linker.h"
#include "utils.h"

static int run_linker(const char *input, const char *output) {
    // Keep external tool messages out of the numeric diagnostic stream.
    pid_t child = fork();
    if (child < 0) return 0;
    if (child == 0) {
        int sink = open("/dev/null", O_WRONLY);
        if (sink < 0 || dup2(sink, STDERR_FILENO) < 0 || dup2(sink, STDOUT_FILENO) < 0)
            _exit(1);
        if (sink > STDERR_FILENO) close(sink);
        execlp("gcc", "gcc", input, "-o", output, (char *)NULL);
        _exit(1);
    }

    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void link_assembly(const char *input_filename, const char *output) {
    if (access(input_filename, R_OK) != 0) fail(ERR_OPEN_INPUT);

    // A linker can truncate and then delete the executable on failure. Give
    // it a private sibling directory; only publish a successful executable.
    const char *slash = strrchr(output, '/');
    int prefix = slash ? (int)(slash - output + 1) : 0;
    char *stage, *binary;
    if (asprintf(&stage, "%.*s.63-link-XXXXXX", prefix, output) < 0) fail(ERR_MEMORY);
    if (mkdtemp(stage) == NULL) {
        free(stage);
        fail(ERR_OPEN_OUTPUT);
    }
    if (asprintf(&binary, "%s/output", stage) < 0) {
        rmdir(stage);
        free(stage);
        fail(ERR_MEMORY);
    }
    int error = 0;
    if (!run_linker(input_filename, binary)) error = ERR_LINK;
    else if (rename(binary, output) != 0) error = ERR_RENAME;
    if (error) unlink(binary);
    rmdir(stage);
    free(binary);
    free(stage);
    if (error) fail(error);
    report_compile_status("Linking successful. Executable created: ", output);
}
