#include "ope82.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_82(FILE *out) {
    require_separator();
    emit_integer(out, 801);
}
