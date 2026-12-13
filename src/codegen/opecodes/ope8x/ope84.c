#include <stdio.h>
#include <stdlib.h>
#include "ope84.h"
#include "../../../tokenizer.h"

void opecode_84(FILE *out_file) {
    require_separator();
    fprintf(out_file, "    ; # LT (Less Than)\n");
    fprintf(out_file, "    pop rax      ; # Pop right operand\n");
    fprintf(out_file, "    pop rbx      ; # Pop left operand\n");
    fprintf(out_file, "    cmp rbx, rax\n");
    fprintf(out_file, "    mov rax, 0\n");
    fprintf(out_file, "    setl al      ; # Set al to 1 if left < right\n");
    fprintf(out_file, "    push rax\n");
}

