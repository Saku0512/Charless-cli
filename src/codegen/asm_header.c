#include "asm_header.h"
#include "../tokenizer.h"
#include "../vm.h"

#ifdef CHARLESS_PE64
#include "../../windows/pe64.h"
#endif

void asm_header(FILE *out) {
#ifdef CHARLESS_PE64
    pe_header(out);
#else
    fprintf(out, ".intel_syntax noprefix\n.globl main\n.data\n"
                 "memory: .zero %d\n", MEMORY_SIZE * 8);
    fputs("input_buffer: .zero 1024\n"
          "string_build_buffer: .zero 1024\n"
          "output_format: .asciz \"%ld\\n\"\n"
          "char_format: .asciz \"%c\"\n"
          "input_format_num: .asciz \"%ld\"\n"
          "input_format_str: .asciz \"%1023s\"\n"
          "string_output_format: .asciz \"%s\\n\"\n"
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
    fprintf(out, "    lea rdi, [rip + input_format_%s]\n"
                 "    lea rsi, [rip + input_buffer]\n"
                 "    call .Lscanf\n"
                 "    mov edx, %d\n"
                 "    mov ecx, %d\n"
                 "    mov r8, %zu\n"
                 "    cmp eax, 1\n"
                 "    jne .Lerror\n"
                 "    lea rsi, [rip + input_buffer]\n",
            opcode == 101 ? "num" : "str", ERR_INPUT, opcode, opcode_position());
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
