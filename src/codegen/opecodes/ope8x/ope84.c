#include "ope84.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_84(FILE *out) {
    require_separator();
    emit_integer(out, 803);
}
