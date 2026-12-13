#include "ope13.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_13(FILE *out) {
    require_separator();
    emit_input(out, 102);
    // Numeric local labels refer to the nearest matching definition.
    fputs("    lea rdi, string_build_buffer[rip]\n"
          "    push rdi\n"
          "1:\n"
          "    call .Lread_byte\n"
          "    mov [rdi], al\n"
          "    inc rdi\n"
          "    cmp byte ptr [rsi], 0\n"
          "    jne 1b\n"
          "    mov byte ptr [rdi], 0\n", out);
}
