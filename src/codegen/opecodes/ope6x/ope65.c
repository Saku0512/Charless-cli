#include "ope65.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_65(FILE *out) {
    require_separator();
    emit_integer(out, 604);
}
