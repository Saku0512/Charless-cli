#include "ope83.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_83(FILE *out) {
    require_separator();
    emit_integer(out, 802);
}
