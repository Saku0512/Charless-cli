#include "ope86.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_86(FILE *out) {
    require_separator();
    emit_integer(out, 805);
}
