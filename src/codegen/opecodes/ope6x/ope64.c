#include <stdio.h>
#include <stdlib.h>

#include "../../../tokenizer.h"
#include "ope64.h"

void opecode_64(FILE *out_file) {
    require_separator();
    fprintf(out_file, "    ; # DIV\n");
    // pop divisor into rbx, pop dividend into rax, perform signed divide
    fprintf(out_file, "    pop rbx\n");
    fprintf(out_file, "    pop rax\n");
    // sign-extend rax into rdx:rax, then idiv rbx -> quotient in rax
    fprintf(out_file, "    cqo\n");
    fprintf(out_file, "    idiv rbx\n");
    fprintf(out_file, "    push rax\n");
}