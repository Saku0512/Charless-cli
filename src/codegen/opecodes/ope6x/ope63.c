#include "ope63.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_63(FILE *out) {
    require_separator();
    emit_integer(out, 602);
}
