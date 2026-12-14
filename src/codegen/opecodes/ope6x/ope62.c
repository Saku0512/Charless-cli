#include "ope62.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_62(FILE *out) {
    require_separator();
    emit_integer(out, 601);
}
