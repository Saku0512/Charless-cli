#include "ope85.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_85(FILE *out) {
    require_separator();
    emit_integer(out, 804);
}
