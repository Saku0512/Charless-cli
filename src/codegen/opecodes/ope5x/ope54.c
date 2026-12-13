#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../tokenizer.h"
#include "../../../vm.h"
#include "ope54.h"

void opecode_54(FILE *out_file) {
    require_separator();
    require_number_prefix();
    long var_id = get_number_literal();
    fprintf(out_file, "    # LOAD %ld\n", var_id);
    fprintf(out_file, "    lea rbx, memory[rip]\n");
    fprintf(out_file, "    mov rax, [rbx + %ld]\n", var_id * 8);
    fprintf(out_file, "    push rax\n");
}
