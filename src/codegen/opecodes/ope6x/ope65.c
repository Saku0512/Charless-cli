#include <stdio.h>
#include <stdlib.h>

#include "../../../tokenizer.h"
#include "ope65.h"

void opecode_65(FILE *out_file) {
    require_separator();
    fprintf(out_file, "    ; # MOD\n");
    // pop divisor into rbx, pop dividend into rax, perform idiv -> remainder in rdx
    fprintf(out_file, "    pop rbx\n");
    fprintf(out_file, "    pop rax\n");
    fprintf(out_file, "    cqo\n");
    fprintf(out_file, "    idiv rbx\n");
    fprintf(out_file, "    push rdx\n");
}