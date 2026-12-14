#include "ope02.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_02(FILE *out) {
    require_separator();
    emit_integer(out, 20);
}
