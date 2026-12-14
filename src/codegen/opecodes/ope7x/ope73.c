#include "../../asm_header.h"
#include "ope73.h"

void opecode_73(FILE *out_file, long address) {
    fprintf(out_file, "    ; # JNZ to %ld\n", address);
    emit_integer(out_file, 702);
    fprintf(out_file, "    pop rax\n");
    fprintf(out_file, "    cmp rax, 0\n");
    fprintf(out_file, "    jne .Lop%ld\n", address);
}
