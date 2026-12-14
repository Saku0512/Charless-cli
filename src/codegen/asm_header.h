#ifndef ASM_HEADER_H
#define ASM_HEADER_H

#include "../tokenizer.h"

void asm_header(FILE *out_file);
void asm_footer(FILE *out_file);
void emit_integer(FILE *out, const Instruction *ins);
void emit_input(FILE *out, const Instruction *ins);

#endif // ASM_HEADER_H
