#include<stdio.h>
#include<stdlib.h>

#include "../../../tokenizer.h"
#include "ope02.h"

void opecode_02(FILE *out_file){
    require_separator();
    fprintf(out_file, "    ; # PRINT\n");
    fprintf(out_file, "    pop rsi\n");
    fprintf(out_file, "    lea rdi, [rip + output_format]\n");
    fprintf(out_file, "    call .Lprintf\n");
}