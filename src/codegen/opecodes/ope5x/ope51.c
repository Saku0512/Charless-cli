#include<stdio.h>
#include<stdlib.h>
#include<string.h>

#include "../../../tokenizer.h"
#include "../../../vm.h"
#include "ope51.h"

void opecode_51(FILE *out_file){
    require_separator();
    require_number_prefix();
    long long val = get_number_literal();
    fprintf(out_file, "    ; # PUSH %lld\n", val);
    fprintf(out_file, "    mov rax, %lld\n", val);
    fprintf(out_file, "    push rax\n");
}
