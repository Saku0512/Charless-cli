#define _GNU_SOURCE
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#include "diagnostic.h"
#include "codegen/codegen.h"
#include "linker.h"
#include "utils.h"
#include "run.h"

// Only remove temporary files created by us, including on parse failure.
static char *temporary;

static void cleanup(void) {
    if (temporary) unlink(temporary);
    free(temporary);
}

static FILE *open_assembly(const char *dest) {
    // Stage assembly beside its destination so publication is a single rename.
    char *path;
    const char *slash = dest ? strrchr(dest, '/') : NULL;
    if (dest) {
        int len = slash ? (int)(slash - dest + 1) : 0;
        if (asprintf(&path, "%.*s.63-XXXXXX.s", len, dest) < 0) fail(ERR_MEMORY);
    } else {
        const char *dir = getenv("TMPDIR");
        if (asprintf(&path, "%s/63-XXXXXX.s", dir && *dir ? dir : "/tmp") < 0)
            fail(ERR_MEMORY);
    }
    int fd = mkstemps(path, 2);
    if (fd == -1) {
        free(path);
        fail(dest ? ERR_RENAME : ERR_OPEN_OUTPUT);
    }
    temporary = path;
    FILE *stream = fdopen(fd, "w");
    if (!stream) {
        close(fd);
        fail(ERR_OPEN_OUTPUT);
    }
    return stream;
}

static void check_output(FILE *input, const char *output) {
    struct stat src, dst;
    if (fstat(fileno(input), &src) != 0) fail(ERR_OPEN_INPUT);
    if (stat(output, &dst) == 0) {
        if (src.st_dev == dst.st_dev && src.st_ino == dst.st_ino) fail(ERR_SAME_FILE);
        if (!S_ISREG(dst.st_mode)) fail(ERR_OPEN_OUTPUT);
    } else if (errno != ENOENT && errno != ENOTDIR) {
        fail(ERR_OPEN_OUTPUT);
    }
}

int main(int argc, char *argv[]) {
    if (info_command(argc, argv) == 0) return 0;
    char *input_filename = NULL;
    char *output_filename = NULL;
    int numeric_asm = argc > 1 && !strcmp(argv[1], CHARLESS_ASSEMBLY_COMMAND);
    int output_asm = numeric_asm; // Assembly output instead of linking

    // Parse command-line arguments
    if (argc > 1 && (!strcmp(argv[1], CHARLESS_CHECK_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_DISASSEMBLE_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_INTERACTIVE_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_RUN_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_TRACE_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_FORMAT_COMMAND)))
        return source_command(argc, argv);
    char **assembly_args = (numeric_asm || legacy_assembly_requested(argv + 1))
                          ? argv + 1 + numeric_asm : NULL;
    if (numeric_asm) {
        AssemblyArguments args = assembly_arguments(argv + 2);
        input_filename = args.input;
        output_filename = args.output;
    } else for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 < argc) {
                output_filename = argv[i + 1];
                i++; // Skip the next argument
            } else {
                assembly_command_error(assembly_args, ERR_MISSING_OUTPUT);
            }
        } else if (strcmp(argv[i], "-s") == 0) {
            output_asm = 1;
        } else {
            if (input_filename != NULL) {
                assembly_command_error(assembly_args, ERR_MULTIPLE_INPUTS);
            }
            input_filename = argv[i];
        }
    }

    if (input_filename == NULL) {
        assembly_command_error(assembly_args, ERR_NO_INPUT);
    }

    int assembly_input = ends_with(input_filename, ".s");
    if (!assembly_input && !ends_with(input_filename, ".63"))
        assembly_command_error(assembly_args, ERR_EXTENSION);
    if (assembly_input && output_asm) assembly_command_error(assembly_args, ERR_ASM_MODE);

    char *derived = NULL;
    if (!output_filename && output_asm) {
        derived = assembly_default_output(input_filename);
        if (!derived) assembly_command_error(assembly_args, ERR_MEMORY);
        output_filename = derived;
    }
    if (!output_filename) output_filename = "63.out";
    char *paths[] = {input_filename, output_filename, NULL};
    if (output_asm) guard_assembly_streams(paths);
    FILE *input = open_regular_input(input_filename, output_asm ? paths : NULL);
    check_output(input, output_filename);
    if (atexit(cleanup) != 0) fail(ERR_OPEN_OUTPUT);
    if (assembly_input) {
        // Stage handwritten assembly from the validated handle rather than
        // letting the external assembler reopen a path that might be a FIFO.
        FILE *out = open_assembly(NULL);
        int error = copy_assembly(input, out);
        if (error) fail(error);
        link_assembly(temporary, output_filename);
        free(derived);
        return 0;
    }

    char *code = read_source(input);
    FILE *out_file = open_assembly(output_asm ? output_filename : NULL);
    generate_code(out_file, code);
    free(code);
    int failed = ferror(out_file);
    if (fclose(out_file) != 0 || failed) fail(ERR_WRITE);

    if (output_asm) {
        if (rename(temporary, output_filename) != 0) fail(ERR_RENAME);
        free(temporary);
        temporary = NULL;
        if (!numeric_asm)
            printf("Compilation successful. Assembly code written to %s\n", output_filename);
    } else {
        link_assembly(temporary, output_filename);
    }
    free(derived);
    return 0;
}
