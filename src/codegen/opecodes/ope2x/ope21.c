#include <stdio.h>
#include <stdlib.h>

#include "../../../tokenizer.h"
#include "ope21.h"

void opecode_21(FILE *out_file){
    require_separator();
    fprintf(out_file, "    ; # PRINT_NEWLINE\n");
    fprintf(out_file, "    lea rdi, [rip + newline]\n");
    fprintf(out_file, "    call .Lprintf\n");
}

