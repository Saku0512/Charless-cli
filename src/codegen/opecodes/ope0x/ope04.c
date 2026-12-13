#include<stdio.h>

#include "../../../tokenizer.h"
#include "ope04.h"

void opecode_04(FILE *out_file){
    require_separator();
    fprintf(out_file, "    ; # PRINT_CHAR\n");
    fprintf(out_file, "    pop rsi\n");
    fprintf(out_file, "    lea rdi, [rip + char_format]\n");
    fprintf(out_file, "    call .Lprintf\n");
}