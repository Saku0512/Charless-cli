#ifndef ASM_HEADER_H
#define ASM_HEADER_H

#include<stdio.h>

void asm_header(FILE *out_file);
void asm_footer(FILE *out_file);
void emit_integer(FILE *out, int opcode);
void emit_input(FILE *out, int opcode);

#endif // ASM_HEADER_H