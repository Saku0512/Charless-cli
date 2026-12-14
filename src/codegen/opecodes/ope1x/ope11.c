#include "ope11.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_11(FILE *out) {
    require_separator();
    emit_input(out, 100);
    fputs("    call .Lread_byte\n"
          "    cmp byte ptr [rsi], 0\n"
          "    jne .Lerror\n"
          "    mov rcx, rax\n", out);
    emit_integer(out, 100);
}
