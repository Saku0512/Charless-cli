#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../tokenizer.h"
#include "../../../vm.h"
#include "ope53.h"

void opecode_53(FILE *out_file) {
    require_separator();
    require_number_prefix();
    long var_id = get_number_literal();
    fprintf(out_file, "    # STORE %ld\n", var_id);
    fprintf(out_file, "    pop rax\n");
    fprintf(out_file, "    lea rbx, memory[rip]\n");
    fprintf(out_file, "    mov [rbx + %ld], rax\n", var_id * 8);
}
