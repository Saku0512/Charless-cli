#include "../../asm_header.h"
#include "ope72.h"

void opecode_72(FILE *out_file, long address) {
    fprintf(out_file, "    ; # JZ to %ld\n", address);
    emit_integer(out_file, 701);
    fprintf(out_file, "    pop rax\n");
    fprintf(out_file, "    cmp rax, 0\n");
    fprintf(out_file, "    je .Lop%ld\n", address);
}
