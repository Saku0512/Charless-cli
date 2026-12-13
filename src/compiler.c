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

// fail() exits from inside the parser too. Only remove files created by us.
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

static void check_output(const char *input, const char *output) {
    struct stat src, dst;
    if (stat(input, &src) != 0) fail(ERR_OPEN_INPUT);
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
    check_output(input_filename, output_filename);
    if (assembly_input) {
        link_assembly(input_filename, output_filename);
        return 0;
    }

    FILE *file = fopen(input_filename, "r");
    if (file == NULL) {
        fail(ERR_OPEN_INPUT);
    }

    if (fseek(file, 0, SEEK_END) != 0) fail(ERR_READ);
    long file_size = ftell(file);
    if (file_size < 0 || fseek(file, 0, SEEK_SET) != 0) fail(ERR_READ);

    char *code = malloc(file_size + 1);
    if (code == NULL) {
        fail(ERR_MEMORY);
    }

    if (fread(code, 1, file_size, file) != (size_t)file_size) fail(ERR_READ);
    char *nul = memchr(code, 0, file_size);
    if (nul) fail_at(ERR_DIGIT, 0, (size_t)(nul - code) + 1);
    code[file_size] = '\0';
    fclose(file);

    if (atexit(cleanup) != 0) fail(ERR_OPEN_OUTPUT);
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
