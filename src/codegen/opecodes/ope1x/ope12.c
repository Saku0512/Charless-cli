#include "ope12.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_12(FILE *out) {
    require_separator();
    emit_input(out, 101);
    fputs("    push qword ptr [rsi]\n", out);
}
