#include "ope12.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_12(FILE *out) {
    require_separator();
    emit_integer(out, 101);
}
