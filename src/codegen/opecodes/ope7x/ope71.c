#include "ope71.h"

void opecode_71(FILE *out_file, long address) {
    fprintf(out_file, "    ; # JUMP to %ld\n", address);
    fprintf(out_file, "    jmp .Lop%ld\n", address);
}
