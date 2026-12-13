#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libgen.h>

#include "diagnostic.h"
#include "tokenizer.h"
#include "codegen/codegen.h"
#include "linker.h"
#include "utils.h"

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

    // If input is an assembly file, link it
    if (ends_with(input_filename, ".s")) {
        link_assembly(input_filename, output_filename);
        return 0;
    }

    // If input is a .63 file, compile it
    if (ends_with(input_filename, ".63")) {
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

        // Determine output filename
        char asm_filename[256];
        char *base = basename(input_filename);
        char *dot = strrchr(base, '.');
        if (dot != NULL) {
            size_t len = dot - base;
            snprintf(asm_filename, sizeof(asm_filename), "%.*s.s", (int)len, base);
        } else {
            snprintf(asm_filename, sizeof(asm_filename), "%s.s", base);
        }

        FILE *out_file = fopen(asm_filename, "w");
        if (out_file == NULL) {
            fail(ERR_OPEN_OUTPUT);
        }

        generate_code(out_file, code);

        if (ferror(out_file) || fclose(out_file) != 0) fail(ERR_WRITE);
        free(code);

        assemble_and_link(asm_filename, output_filename, output_asm);

        return 0;
    }

    // If we reach here, the input file is not supported
    fail(ERR_EXTENSION);
}
