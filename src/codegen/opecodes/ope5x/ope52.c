#include "ope52.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_52(FILE *out) {
    require_separator();
    emit_integer(out, 501);
}
