#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "diagnostic.h"
#include "linker.h"

static const char default_output[] = "63.out";

void link_assembly(char *input_filename, char *output_filename) {
    const char *output = output_filename ? output_filename : default_output;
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

void assemble_and_link(char *asm_filename, char *final_output_name, int output_asm) {
    if (output_asm) {
        if (final_output_name && rename(asm_filename, final_output_name) != 0)
            fail(ERR_RENAME);
        printf("Compilation successful. Assembly code written to %s\n",
               final_output_name ? final_output_name : asm_filename);
        return;
    }
    link_assembly(asm_filename, final_output_name);
    remove(asm_filename);
}
