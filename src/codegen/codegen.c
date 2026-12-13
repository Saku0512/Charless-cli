#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen.h"
#include "../vm.h"
#include "../tokenizer.h"
#include "asm_header.h"
#include "opecodes/ope0x/ope00.h"
#include "opecodes/ope0x/ope01.h"
#include "opecodes/ope0x/ope02.h"
#include "opecodes/ope0x/ope03.h"
#include "opecodes/ope0x/ope04.h"
#include "opecodes/ope1x/ope11.h"
#include "opecodes/ope1x/ope12.h"
#include "opecodes/ope1x/ope13.h"
#include "opecodes/ope2x/ope21.h"
#include "opecodes/ope5x/ope51.h"
#include "opecodes/ope5x/ope52.h"
#include "opecodes/ope5x/ope53.h"
#include "opecodes/ope5x/ope54.h"
#include "opecodes/ope6x/ope61.h"
#include "opecodes/ope6x/ope62.h"
#include "opecodes/ope6x/ope63.h"
#include "opecodes/ope6x/ope64.h"
#include "opecodes/ope6x/ope65.h"
#include "opecodes/ope7x/ope71.h"
#include "opecodes/ope7x/ope72.h"
#include "opecodes/ope7x/ope73.h"
#include "opecodes/ope8x/ope82.h"
#include "opecodes/ope8x/ope83.h"
#include "opecodes/ope8x/ope84.h"
#include "opecodes/ope8x/ope85.h"
#include "opecodes/ope8x/ope86.h"

// The native operand stack grows down from rbp. Check it before popping.
// The shared handler takes the error, opcode and source position in the
// three integer argument registers following dprintf's fd and format.
static void emit_runtime_checks(FILE *out, int opcode) {
    int operands;
    switch (opcode) {
        case 20: case 30: case 40: case 501: case 510: case 701: case 702:
            operands = 1;
            break;
        case 600: case 601: case 602: case 603: case 604:
        case 801: case 802: case 803: case 804: case 805:
            operands = 2;
            break;
        default:
            return;
    }
    fprintf(out, "    mov ecx, %d\n    mov r8, %zu\n", opcode, opcode_position());
    fprintf(out, "    mov edx, %d\n", ERR_STACK_UNDERFLOW);
    fprintf(out, "    lea rax, [rbp - %d]\n    cmp rsp, rax\n    ja .Lerror\n", operands * 8);
    if (opcode == 603 || opcode == 604) {
        fprintf(out, "    mov edx, %d\n", opcode == 603 ? ERR_DIV_ZERO : ERR_MOD_ZERO);
        fprintf(out, "    cmp QWORD PTR [rsp], 0\n    je .Lerror\n");
    }
}

typedef struct {
    int opcode;
    size_t source;
    size_t target;
} Jump;

void generate_code(FILE *out_file, char *code) {
    // Resolve branches against the same tokens that generate the assembly.
    // Keep a byte map for instruction boundaries, including the implicit HALT.
    size_t length = strlen(code);
    unsigned char *boundary = calloc(length + 1, 1);
    if (!boundary) fail(ERR_MEMORY);
    Jump *jumps = NULL;
    size_t count = 0, capacity = 0;
    init_tokenizer(code);
    asm_header(out_file);

    while (1) {
        long opcode = get_opcode();
        size_t offset = opcode_position() - 1;
        boundary[offset] = 1;
        fprintf(out_file, ".Lop%zu:\n", offset);
        if (opcode == -1) break;

        emit_runtime_checks(out_file, opcode);
        switch (opcode) {
            case 0: // HALT (000 in v3, but parsed as 0)
                opecode_00(out_file);
                break;
            
            case 10: // PRINT_STRING (010 in v3, but parsed as 10)
                opecode_01(out_file);
                break;
            
            case 20: // PRINT (020 in v3, but parsed as 20)
                opecode_02(out_file);
                break;

            case 30: // PRINT_MEM_STRING (030 in v3, but parsed as 30)
                opecode_03(out_file);
                break;

            case 40: // PRINT_CHAR (040 in v3, but parsed as 40)
                opecode_04(out_file);
                break;

            case 100: // INPUT_CHAR (v3, 旧11)
                opecode_11(out_file);
                break;

            case 101: // INPUT_NUM (v3, 旧12)
                opecode_12(out_file);
                break;

            case 102: // INPUT_STRING (v3, 旧13)
                opecode_13(out_file);
                break;

            case 210: // PRINT_NEWLINE (v3, 旧21)
                opecode_21(out_file);
                break;

            case 500: // PUSH (v3)
                opecode_51(out_file);
                break;

            case 501: // POP (v3)
                opecode_52(out_file);
                break;

            case 510: // STORE (v3)
                opecode_53(out_file);
                break;

            case 511: // LOAD (v3, 旧54)
                opecode_54(out_file);
                break;

            case 600: // ADD (v3, 旧61)
                opecode_61(out_file);
                break;

            case 601: // SUB (v3, 旧62)
                opecode_62(out_file);
                break;

            case 602: // MUL (v3, 旧63)
                opecode_63(out_file);
                break;

            case 603: // DIV (v3, 旧64)
                opecode_64(out_file);
                break;

            case 604: // MOD (v3, 旧65)
                opecode_65(out_file);
                break;

            case 700:
            case 701:
            case 702: {
                require_separator();
                require_number_prefix();
                long address = get_number_literal();
                if (count == capacity) {
                    capacity = capacity ? capacity * 2 : 8;
                    jumps = realloc(jumps, capacity * sizeof(*jumps));
                    if (!jumps) fail(ERR_MEMORY);
                }
                jumps[count++] = (Jump){opcode, opcode_position(), address};
                if (opcode == 700) opecode_71(out_file, address);
                if (opcode == 701) opecode_72(out_file, address);
                if (opcode == 702) opecode_73(out_file, address);
                break;
            }

            case 800:
                fail_at(ERR_EQS, opcode, opcode_position());
            case 801: // EQN (v3, 旧82)
                opecode_82(out_file);
                break;
            case 802: // GT (v3, 旧83)
                opecode_83(out_file);
                break;
            case 803: // LT (v3, 旧84)
                opecode_84(out_file);
                break;
            case 804: // GTE (v3, 旧85)
                opecode_85(out_file);
                break;
            case 805: // LTE (v3, 旧86)
                opecode_86(out_file);
                break;

            default:
                fail_at(ERR_UNKNOWN_OPCODE, opcode, opcode_position());
        }
        fprintf(out_file, "\n");
    }

    for (size_t i = 0; i < count; ++i) {
        Jump jump = jumps[i];
        if (jump.target > length || !boundary[jump.target])
            fail_at(ERR_JUMP_TARGET, jump.opcode, jump.source);
    }
    free(jumps);
    free(boundary);

    // --- Assembly Footer ---
    fprintf(out_file, "    # Implicit HALT\n");
    fprintf(out_file, "    mov rax, 0\n");
    fprintf(out_file, "    mov rsp, rbp\n");
    fprintf(out_file, "    pop rbp\n");
    fprintf(out_file, "    ret\n");
    
    // Restore stack alignment before calling libc, even with operands left.
    fputs(".Lerror:\n"
          "    mov rsp, rbp\n"
          "    mov edi, 2\n"
          "    lea rsi, .Lerror_format[rip]\n"
          "    xor eax, eax\n"
          "    call dprintf@PLT\n"
          "    mov eax, 1\n"
          "    pop rbp\n"
          "    ret\n"
          ".section .rodata\n"
          ".Lerror_format: .asciz \"%04d%03d%zu\\n\"\n", out_file);

}
