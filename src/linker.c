#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "diagnostic.h"
#include "linker.h"

void link_assembly(const char *input_filename, const char *output) {
    if (access(input_filename, R_OK) != 0) fail(ERR_OPEN_INPUT);

    // Keep external tool messages out of the numeric diagnostic stream.
    pid_t child = fork();
    if (child < 0) fail(ERR_LINK);
    if (child == 0) {
        int sink = open("/dev/null", O_WRONLY);
        if (sink < 0 || dup2(sink, STDERR_FILENO) < 0 || dup2(sink, STDOUT_FILENO) < 0)
            _exit(1);
        if (sink > STDERR_FILENO) close(sink);
        execlp("gcc", "gcc", input_filename, "-o", output, (char *)NULL);
        _exit(1);
    }

    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) fail(ERR_LINK);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) fail(ERR_LINK);
    printf("Linking successful. Executable created: %s\n", output);
}
