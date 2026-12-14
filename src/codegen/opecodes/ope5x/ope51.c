#include "ope51.h"
#include "../../asm_header.h"
#include "../../../tokenizer.h"

void opecode_51(FILE *out) {
    require_separator();
    require_number_prefix();
    size_t len, pos = opcode_position();
    const char *digits = get_digits(&len);
    fprintf(out, "    jmp .Lpush%zu\n.Ldigits%zu:\n", pos, pos);
    while (len) {
        int count = len > 64 ? 64 : (int)len;
#ifdef CHARLESS_PE64
        fprintf(out, "    db '%.*s'\n", count, digits);
#else
        fprintf(out, "    .ascii \"%.*s\"\n", count, digits);
#endif
        digits += count;
        len -= count;
    }
#ifdef CHARLESS_PE64
    fputs("    db 0\n", out);
#else
    fputs("    .byte 0\n", out);
#endif
    fprintf(out, ".Lpush%zu:\n    lea rcx, [rip + .Ldigits%zu]\n", pos, pos);
    emit_integer(out, 500);
}
