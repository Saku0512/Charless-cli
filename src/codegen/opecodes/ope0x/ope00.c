#include<stdio.h>

#include "../../../tokenizer.h"
#include "ope00.h"

void opecode_00(FILE *out_file) {
    // HALT命令の後のセパレータを消費（存在する場合）
    consume_separator();
    fputs("    jmp .Lhalt\n", out_file);
}
