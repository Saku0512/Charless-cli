#define _GNU_SOURCE
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libgen.h>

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
    // Stage -s beside its destination so publication is a single rename.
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
    if (!stream) fail(ERR_OPEN_OUTPUT);
    return stream;
}

static void check_output(FILE *input, const char *output) {
    struct stat src, dst;
    if (fstat(fileno(input), &src) != 0) fail(ERR_OPEN_INPUT);
    if (stat(output, &dst) == 0) {
        if (src.st_dev == dst.st_dev && src.st_ino == dst.st_ino) fail(ERR_SAME_FILE);
        if (!S_ISREG(dst.st_mode)) fail(ERR_OPEN_OUTPUT);
    }
}

int main(int argc, char *argv[]) {
    char *input_filename = NULL;
    char *output_filename = NULL;
    int output_asm = 0; // Flag to output assembly instead of object file

    // Parse command-line arguments
    if (argc > 1 && (!strcmp(argv[1], CHARLESS_CHECK_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_DISASSEMBLE_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_INTERACTIVE_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_RUN_COMMAND) ||
                     !strcmp(argv[1], CHARLESS_FORMAT_COMMAND)))
        return source_command(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 < argc) {
                output_filename = argv[i + 1];
                i++; // Skip the next argument
            } else {
                fail(ERR_MISSING_OUTPUT);
            }
        } else if (strcmp(argv[i], "-s") == 0) {
            output_asm = 1;
        } else {
            if (input_filename != NULL) {
                fail(ERR_MULTIPLE_INPUTS);
            }
            input_filename = argv[i];
        }
    }

    if (input_filename == NULL) {
        fail(ERR_NO_INPUT);
    }

    int assembly_input = ends_with(input_filename, ".s");
    if (!assembly_input && !ends_with(input_filename, ".63")) fail(ERR_EXTENSION);
    if (assembly_input && output_asm) fail(ERR_ASM_MODE);

    char *derived = NULL;
    if (!output_filename && output_asm) {
        const char *base = basename(input_filename);
        if (asprintf(&derived, "%.*s.s", (int)strlen(base) - 3, base) < 0)
            fail(ERR_MEMORY);
        output_filename = derived;
    }
    if (!output_filename) output_filename = "63.out";
    FILE *input = open_regular_input(input_filename, NULL);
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
    if (ferror(out_file) || fclose(out_file) != 0) fail(ERR_WRITE);

    if (output_asm) {
        if (rename(temporary, output_filename) != 0) fail(ERR_RENAME);
        free(temporary);
        temporary = NULL;
        printf("Compilation successful. Assembly code written to %s\n", output_filename);
    } else {
        link_assembly(temporary, output_filename);
    }
    free(derived);
    return 0;
}
