#include "codegen.h"
#include "asm_header.h"

static void emit_literal(FILE *out, const Instruction *ins) {
    size_t len = ins->length, pos = ins->position;
    const char *digits = ins->data;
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
}

static void emit_instruction(FILE *out, const Program *program, const Instruction *ins) {
    if (ins->inputs) {
        fprintf(out, "    mov ecx, %d\n    mov r8, %zu\n", ins->opcode, ins->position);
        fprintf(out, "    mov edx, %d\n", ERR_STACK_UNDERFLOW);
        fprintf(out, "    lea rax, [rbp - %u]\n    cmp rsp, rax\n    ja .Lerror\n",
                ins->inputs * 8);
    }
    switch (ins->opcode) {
        case 0:
            fputs("    jmp .Lhalt\n", out);
            return;
        case 10:
            for (size_t i = 0; i < ins->length; ++i) {
                fprintf(out, "    mov rsi, %u\n", (unsigned)(unsigned char)ins->data[i]);
                fputs("    lea rdi, [rip + char_format]\n    call .Lprintf\n", out);
            }
            return;
        case 40:
            emit_integer(out, ins);
            fputs("    pop rsi\n    lea rdi, [rip + char_format]\n    call .Lprintf\n", out);
            return;
        case 100:
            emit_input(out, ins);
            fputs("    call .Lread_byte\n    cmp byte ptr [rsi], 0\n"
                  "    jne .Lerror\n    mov rcx, rax\n", out);
            break;
        case 102:
            emit_input(out, ins);
            fprintf(out, "    lea rdi, [rip + string_build_buffer]\n"
                         ".Lstr%zu:\n    call .Lread_byte\n"
                         "    mov [rdi], al\n    inc rdi\n"
                         "    cmp byte ptr [rsi], 0\n    jne .Lstr%zu\n"
                         "    mov byte ptr [rdi], 0\n", ins->position, ins->position);
            break;
        case 210:
            fputs("    lea rdi, [rip + newline]\n    call .Lprintf\n", out);
            return;
        case 500:
            emit_literal(out, ins);
            break;
        case 510: case 511:
            fprintf(out, "    lea rcx, [rip + memory + %zu]\n", ins->argument * 8);
            break;
        case 700: case 701: case 702: {
            const char *branch = "jmp";
            if (ins->opcode != 700) {
                emit_integer(out, ins);
                fputs("    pop rax\n    cmp rax, 0\n", out);
                branch = ins->opcode == 701 ? "je" : "jne";
            }
            fprintf(out, "    %s .Lop%zu\n", branch, program->items[ins->argument].position - 1);
            return;
        }
    }
    emit_integer(out, ins);
}

void generate_code(FILE *out, char *code) {
    Program program;
    Diagnostic d = parse_program(&program, code);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    asm_header(out);
    for (size_t i = 0; i < program.count; ++i) {
        const Instruction *ins = &program.items[i];
        fprintf(out, ".Lop%zu:\n", ins->position - 1);
        if (i + 1 < program.count) emit_instruction(out, &program, ins);
    }
    asm_footer(out);
    free_program(&program);
}
