#include<stdio.h>
#include<stdlib.h>
#include<string.h>

#include "../../../vm.h"
#include "../../../tokenizer.h"
#include "ope01.h"

void opecode_01(FILE *out_file){
    require_separator();
    fprintf(out_file, "    # PRINT_STRING\n");

    while (strncmp(ip, "200", 3) != 0 && *ip != '\0') {
        if (*ip < '1' || *ip > '9') syntax_error(ERR_CHAR_LENGTH);
        int len = *ip++ - '0';
        long val = 0;
        for (int i = 0; i < len; i++) {
            if (!isdigit((unsigned char)*ip)) syntax_error(ERR_DIGIT);
            val = val * 10 + (*ip++ - '0');
        }

        fprintf(out_file, "    mov rsi, %ld\n", val);
        fprintf(out_file, "    lea rdi, char_format[rip]\n");
        fprintf(out_file, "    mov al, 0\n");
        fprintf(out_file, "    call printf\n");
    }

    require_separator();
}