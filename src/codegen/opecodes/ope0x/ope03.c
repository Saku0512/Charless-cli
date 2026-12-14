#include "../../asm_header.h"
#include<stdio.h>

#include "../../../tokenizer.h"
#include "ope03.h"

void opecode_03(FILE *out_file){
    require_separator();
    fprintf(out_file, "    ; # PRINT_MEM_STRING\n");
    emit_integer(out_file, 30);
    fprintf(out_file, "    pop rsi\n");
    fprintf(out_file, "    lea rdi, [rip + string_output_format]\n");
    fprintf(out_file, "    call .Lprintf\n");
}