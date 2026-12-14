#ifndef CHARLESS_PE64_H
#define CHARLESS_PE64_H

#include <stdio.h>

// Self-contained FASM source. Only the system CRT is needed at run time.
static void pe_header(FILE *out) {
    fputs("format PE64 console 6.0 NX\n"
          "stack 1048576,4096\n"
          "entry main\n"
          "section '.idata' import data readable writeable\n"
          "dd 0,0,0,rva crt_name,rva imports\n"
          "dd 0,0,0,0,0\n"
          "align 8\n"
          "imports:\n"
          "crt_printf dq rva n_printf\n"
          "crt_scanf dq rva n_scanf\n"
          "crt_sprintf dq rva n_sprintf\n"
          "crt_write dq rva n_write\n"
          "crt_exit dq rva n_exit\n"
          "numeric_api:\n"
          "dq rva n_calloc,rva n_free,rva n_getchar,rva n_putchar\n"
          "dq 0\n"
          "crt_name db 'msvcrt.dll',0\n"
          "align 2\n"
          "n_printf dw 0\n db 'printf',0\n"
          "align 2\n"
          "n_scanf dw 0\n db 'scanf',0\n"
          "align 2\n"
          "n_sprintf dw 0\n db 'sprintf',0\n"
          "align 2\n"
          "n_write dw 0\n db '_write',0\n"
          "align 2\n"
          "n_exit dw 0\n db 'exit',0\n"
          "align 2\nn_calloc dw 0\n db 'calloc',0\n"
          "align 2\nn_free dw 0\n db 'free',0\n"
          "align 2\nn_getchar dw 0\n db 'getchar',0\n"
          "align 2\nn_putchar dw 0\n db 'putchar',0\n"
          "section '.data' data readable writeable\n", out);
    fprintf(out, "memory rb %d\n", MEMORY_SIZE * 8);
    fputs("input_buffer rb 1024\n"
          "string_build_buffer rb 1024\n"
          "error_buffer rb 64\n"
          "error_format_ptr dq error_format\n"
          "error_format db '%04d%03d%I64u',10,0\n"
          "input_format_str db '%1023s',0\n"
          "string_output_format db '%s',10,0\n"
          "char_format db '%c',0\n"
          "newline db 10,0\n"
          "section '.text' code readable executable\n"
          "ptr equ\nPTR equ\nrip equ 0\n"
          "main:\n"
          "    and rsp, -16\n"
          "    mov rbp, rsp\n"
          "    jmp .Lstart\n", out);
    // Map the emitter's rdi/rsi arguments to Win64 and reserve shadow space.
    const char *names[] = {"printf", "scanf"};
    for (int i = 0; i < 2; ++i) {
        fprintf(out, ".L%s:\n"
                     "    push rbp\n"
                     "    mov rbp, rsp\n"
                     "    and rsp, -16\n"
                     "    sub rsp, 32\n"
                     "    mov rcx, rdi\n"
                     "    mov rdx, rsi\n"
                     "    call [crt_%s]\n"
                     "    leave\n"
                     "    ret\n", names[i], names[i]);
    }
}

// The format pointer gives FASM an absolute address to relocate. An empty
// final fixups section can cause the Windows image loader to reject the PE.
static void pe_footer(FILE *out) {
    // .Lerror receives the numeric code in edx, opcode in ecx and offset in r8.
    fputs(".Lhalt:\n"
          "    mov rsp, rbp\n"
          "    sub rsp, 32\n"
          "    xor ecx, ecx\n"
          "    call [crt_exit]\n"
          ".Lerror:\n"
          "    mov rsp, rbp\n"
          "    sub rsp, 48\n"
          "    mov [rsp+32], r8\n"
          "    mov r9d, ecx\n"
          "    mov r8d, edx\n"
          "    mov rdx, [error_format_ptr]\n"
          "    lea rcx, [error_buffer]\n"
          "    call [crt_sprintf]\n"
          "    mov r8d, eax\n"
          "    lea rdx, [error_buffer]\n"
          "    mov ecx, 2\n"
          "    call [crt_write]\n"
          "    mov ecx, 1\n"
          "    call [crt_exit]\n"
          "section '.reloc' fixups data readable discardable\n", out);
}
#endif
