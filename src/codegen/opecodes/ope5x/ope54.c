#include "ope54.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_54(FILE *out) {
    require_separator();
    long var_id = get_variable_id();
    fprintf(out, "    lea rcx, [rip + memory + %ld]\n", var_id * 8);
    emit_integer(out, 511);
}
