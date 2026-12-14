#include "ope13.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_13(FILE *out) {
    require_separator();
    emit_input(out, 102);
    fprintf(out, "    lea rdi, [rip + string_build_buffer]\n"
          ".Lstr%zu:\n"
          "    call .Lread_byte\n"
          "    mov [rdi], al\n"
          "    inc rdi\n"
          "    cmp byte ptr [rsi], 0\n"
          "    jne .Lstr%zu\n"
          "    mov byte ptr [rdi], 0\n", opcode_position(), opcode_position());
    fputs("    lea rcx, [rip + string_build_buffer]\n", out);
    emit_integer(out, 102);
}
