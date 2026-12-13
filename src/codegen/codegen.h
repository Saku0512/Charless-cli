#ifndef CODEGEN_H
#define CODEGEN_H

#include <stdio.h>

// Function to generate assembly code from .63 code
void generate_code(FILE *out_file, char *code);

#endif // CODEGEN_H
