#include "ope61.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_61(FILE *out) {
    require_separator();
    emit_integer(out, 600);
}
