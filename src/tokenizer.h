#ifndef TOKENIZER_H
#define TOKENIZER_H

#include "diagnostic.h"

#define MEMORY_SIZE 256

typedef struct {
    int code, opcode;
    size_t position; // one-based source byte, or zero for host errors
} Diagnostic;

typedef struct {
    int opcode;
    unsigned inputs, outputs;
    size_t position, end_position; // one-based source bytes, end exclusive
    size_t argument; // variable ID or resolved instruction index
    const char *data; // decoded bytes (010) or NUL-terminated decimal digits (500)
    size_t length;
} Instruction;

typedef struct {
    Instruction *items;
    size_t count; // includes an implicit HALT at end of source
    char *storage;
} Program;

// Bytes of a comment at source (excluding LF), zero if absent, SIZE_MAX if unclosed.
size_t comment_length(const char *source);
// The language-spec mnemonic for an instruction, or NULL for an unknown opcode.
const char *opcode_name(int opcode);

// The program owns all operands. On failure no partial program survives.
Diagnostic parse_program(Program *program, const char *source);
void free_program(Program *program);

#endif
