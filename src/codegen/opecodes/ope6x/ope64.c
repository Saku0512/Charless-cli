#include "ope64.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_64(FILE *out) {
    require_separator();
    emit_integer(out, 603);
}
