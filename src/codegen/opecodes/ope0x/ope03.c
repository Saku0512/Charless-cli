#include "ope03.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_03(FILE *out) {
    require_separator();
    emit_integer(out, 30);
}
