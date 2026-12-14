#include "asm_header.h"
#include "../tokenizer.h"
#include "../vm.h"

#ifdef CHARLESS_PE64
#include "../../windows/pe64.h"
#endif

// Assemble the same self-contained numeric runtime into .s and native builds.
// runtime/build.sh links runtime/integer.c for the target's CRT calling convention.
static void integer_runtime(FILE *out) {
    static const unsigned char code[] = {
#ifdef CHARLESS_PE64
#include "win_integer.inc"
#else
#include "integer.inc"
#endif
    };
#ifdef CHARLESS_PE64
    const char *directive = "db";
#else
    const char *directive = ".byte";
#endif
    fputs(".Linteger:\n"
          "    push rbp\n"
          "    mov rbp, rsp\n"
          "    and rsp, -16\n"
          "    call .Linteger_impl\n"
          "    leave\n"
          "    ret\n"
          ".Linteger_impl:\n", out);
    for (size_t i = 0; i < sizeof code; ++i) {
        if (i % 16 == 0) fprintf(out, "    %s ", directive);
        fprintf(out, "%u%c", (unsigned)code[i],
                (i % 16 == 15 || i + 1 == sizeof code) ? '\n' : ',');
    }
}

// rcx carries a literal, variable address, input word or heap state. The helper
// writes its result into the appropriate stack slot before we adjust rsp.
void emit_integer(FILE *out, int opcode) {
    if (opcode == 30 || opcode == 102 || opcode == 800 ||
        (opcode >= 520 && opcode <= 524))
        fputs("    lea rcx, [rip + heap_state]\n", out);
    switch (opcode) {
        case 100: case 101: case 102: case 500: case 511:
            fputs("    push 0\n", out);
            break;
    }
    fprintf(out, "    lea rdi, [rip + numeric_api]\n"
                 "    mov esi, %d\n"
                 "    mov rdx, rsp\n"
                 "    call .Linteger\n"
                 "    mov edx, eax\n"
                 "    mov ecx, %d\n"
                 "    mov r8, %zu\n"
                 "    test eax, eax\n"
                 "    jnz .Lerror\n", opcode, opcode, opcode_position());
    if (opcode == 523)
        fputs("    add rsp, 16\n", out);
    else if (opcode == 20 || opcode == 30 || opcode == 501 || opcode == 510 ||
        opcode == 521 || opcode == 522 ||
        (opcode >= 600 && opcode <= 604) || (opcode >= 800 && opcode <= 805))
        fputs("    add rsp, 8\n", out);
}

void asm_header(FILE *out) {
#ifdef CHARLESS_PE64
    pe_header(out);
#else
    fprintf(out, ".intel_syntax noprefix\n.globl main\n.data\n"
                 "memory: .zero %d\n", MEMORY_SIZE * 8);
    fputs("numeric_api: .quad calloc, free, getchar, putchar\n"
          "input_buffer: .zero 1024\n"
          "heap_state: .zero 16\n"
          "string_build_buffer: .zero 1024\n"
          "char_format: .asciz \"%c\"\n"
          "input_format_str: .asciz \"%1023s\"\n"
          "newline: .asciz \"\\n\"\n"
          ".text\n", out);

    // The operand stack may have either parity. Save the exact stack pointer
    // in a frame before aligning for each variadic System V call.
    const char *calls[] = {"printf", "scanf"};
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i) {
        fprintf(out, ".L%s:\n"
                     "    push rbp\n"
                     "    mov rbp, rsp\n"
                     "    and rsp, -16\n"
                     "    xor eax, eax\n"
                     "    call %s@PLT\n"
                     "    leave\n"
                     "    ret\n", calls[i], calls[i]);
    }

#endif
    integer_runtime(out);
    // 100 and 102 use the same length-prefixed byte format. Advance rsi
    // past one complete byte; keep edx/ecx/r8 available for .Lerror.
    fputs(".Lread_byte:\n"
          "    movzx r9d, byte ptr [rsi]\n"
          "    sub r9d, '0'\n"
          "    cmp r9d, 1\n"
          "    jl .Lerror\n"
          "    cmp r9d, 9\n"
          "    jg .Lerror\n"
          "    inc rsi\n"
          "    xor eax, eax\n"
          ".Lread_digit:\n"
          "    movzx r10d, byte ptr [rsi]\n"
          "    sub r10d, '0'\n"
          "    cmp r10d, 9\n"
          "    ja .Lerror\n"
          "    imul eax, eax, 10\n"
          "    add eax, r10d\n"
          "    inc rsi\n"
          "    dec r9d\n"
          "    jnz .Lread_digit\n"
          "    cmp eax, 255\n"
          "    ja .Lerror\n"
          "    ret\n", out);
#ifdef CHARLESS_PE64
    fputs(".Lstart:\n", out);
#else
    fputs("main:\n"
          "    push rbp\n"
          "    mov rbp, rsp\n\n", out);
#endif
}

void emit_input(FILE *out, int opcode) {
    fprintf(out, "    lea rdi, [rip + input_format_str]\n"
                 "    lea rsi, [rip + input_buffer]\n"
                 "    call .Lscanf\n"
                 "    mov edx, %d\n"
                 "    mov ecx, %d\n"
                 "    mov r8, %zu\n"
                 "    cmp eax, 1\n"
                 "    jne .Lerror\n"
                 "    lea rsi, [rip + input_buffer]\n",
            ERR_INPUT, opcode, opcode_position());
}

void asm_footer(FILE *out_file) {
#ifdef CHARLESS_PE64
    pe_footer(out_file);
#else
    fputs(".Lhalt:\n", out_file);
    fprintf(out_file, "    # Implicit HALT\n");
    fprintf(out_file, "    mov rax, 0\n");
    fprintf(out_file, "    mov rsp, rbp\n");
    fprintf(out_file, "    pop rbp\n");
    fprintf(out_file, "    ret\n");

    // Restore stack alignment before calling libc, even with operands left.
    fputs(".Lerror:\n"
          "    mov rsp, rbp\n"
          "    mov edi, 2\n"
          "    lea rsi, [rip + .Lerror_format]\n"
          "    xor eax, eax\n"
          "    call dprintf@PLT\n"
          "    mov eax, 1\n"
          "    pop rbp\n"
          "    ret\n"
          ".section .rodata\n"
          ".Lerror_format: .asciz \"%04d%03d%zu\\n\"\n", out_file);
#endif
}
