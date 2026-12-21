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

static void emit_bytes(FILE *out, const Instruction *ins) {
    size_t pos = ins->position;
    fprintf(out, "    jmp .Lprint%zu\n.Lbytes%zu:\n", pos, pos);
#ifdef CHARLESS_PE64
    const char *directive = "db";
#else
    const char *directive = ".byte";
#endif
    for (size_t i = 0; i < ins->length; ++i) {
        if (!(i % 16)) fprintf(out, "    %s ", directive);
        fprintf(out, "%u%c", (unsigned)(unsigned char)ins->data[i],
                i % 16 == 15 || i + 1 == ins->length ? '\n' : ',');
    }
    fprintf(out, ".Lprint%zu:\n    lea rcx, [rip + .Lbytes%zu]\n", pos, pos);
}

static void emit_instruction(FILE *out, const Program *program, const Instruction *ins) {
    switch (ins->opcode) {
        case 0:
            fputs("    jmp .Lhalt\n", out);
            return;
        case 10:
            emit_bytes(out, ins);
            break;
        case 500:
            emit_literal(out, ins);
            break;
        case 510: case 511:
            fprintf(out, "    lea rcx, [rip + memory + %zu]\n", ins->argument * 8);
            break;
        case 700: case 701: case 702:
            if (ins->opcode != 700) emit_integer(out, ins);
            fprintf(out, "    %s .Lop%zu\n", ins->opcode == 700 ? "jmp" : "js",
                    program->items[ins->argument].position - 1);
            return;
        default:
            // Unused arg is initialized for the runtime (including READ_CHAR).
            fputs("    xor ecx, ecx\n", out);
            break;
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
