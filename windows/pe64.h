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
          "dd 0,0,0,rva kernel_name,rva kernel_imports\n"
          "dd 0,0,0,0,0\n"
          "align 8\n"
          "imports:\n"
          "crt_sprintf dq rva n_sprintf\n"
          "crt_write dq rva n_write\n"
          "crt_exit dq rva n_exit\n"
          "crt_setmode dq rva n_setmode\n"
          "numeric_api:\n"
          "dq rva n_calloc,rva n_free\n"
          "crt_getchar dq rva n_getchar\n"
          "crt_putchar dq rva n_putchar\n"
          "crt_fflush dq rva n_fflush\n"
          "dq 0\n"
          "kernel_imports:\n"
          "get_std_handle dq rva n_get_std_handle\n"
          "get_file_type dq rva n_get_file_type\n"
          "get_console_mode dq rva n_get_console_mode\n"
          "dq 0\n"
          "crt_name db 'msvcrt.dll',0\n"
          "kernel_name db 'kernel32.dll',0\n"
          "align 2\n"
          "n_sprintf dw 0\n db 'sprintf',0\n"
          "align 2\n"
          "n_write dw 0\n db '_write',0\n"
          "align 2\n"
          "n_exit dw 0\n db 'exit',0\n"
          "align 2\n"
          "n_setmode dw 0\n db '_setmode',0\n"
          "align 2\n"
          "n_get_std_handle dw 0\n db 'GetStdHandle',0\n"
          "align 2\n"
          "n_get_file_type dw 0\n db 'GetFileType',0\n"
          "align 2\n"
          "n_get_console_mode dw 0\n db 'GetConsoleMode',0\n"
          "align 2\nn_calloc dw 0\n db 'calloc',0\n"
          "align 2\nn_free dw 0\n db 'free',0\n"
          "align 2\nn_getchar dw 0\n db 'getchar',0\n"
          "align 2\nn_putchar dw 0\n db 'putchar',0\n"
          "align 2\nn_fflush dw 0\n db 'fflush',0\n"
          "section '.data' data readable writeable\n", out);
    fprintf(out, "memory rb %d\n", MEMORY_SIZE * 8);
    fputs("operand_state rb 24\n"
          "heap_state rb 1040\n"
          "error_buffer rb 64\n"
          "error_format_ptr dq error_format\n"
          "error_format db '%04d%03d%I64u',10,0\n"
          "section '.text' code readable executable\n"
          "ptr equ\nPTR equ\nrip equ 0\n"
          "main:\n"
          "    and rsp, -16\n"
          "    mov rbp, rsp\n"
          "    sub rsp, 48\n"
          // Validate Win32 handles before touching the CRT descriptors. If a
          // stream is missing (or setmode fails), the runtime callback returns
          // EOF. Input/output-free programs must still run successfully.
          "    mov ecx, -11\n" // STD_OUTPUT_HANDLE
          "    call [get_std_handle]\n"
          "    mov rcx, rax\n"
          "    call [get_file_type]\n"
          "    test eax, eax\n"
          "    jz .Lbad_output\n"
          "    mov ecx, 1\n"
          "    mov edx, 8000h\n" // _O_BINARY
          "    call [crt_setmode]\n"
          "    cmp eax, -1\n"
          "    jne .Linput_mode\n"
          ".Lbad_output:\n"
          "    lea rax, [.Lio_unavailable]\n"
          "    mov [crt_putchar], rax\n"
          ".Linput_mode:\n"
          "    mov ecx, -10\n" // STD_INPUT_HANDLE
          "    call [get_std_handle]\n"
          "    mov [rsp+40], rax\n"
          "    mov rcx, rax\n"
          "    call [get_file_type]\n"
          "    test eax, eax\n"
          "    jz .Lbad_input\n"
          "    mov rcx, [rsp+40]\n"
          "    lea rdx, [rsp+32]\n"
          "    call [get_console_mode]\n"
          "    test eax, eax\n"
          "    jnz .Lmode_done\n"
          "    xor ecx, ecx\n"
          "    mov edx, 8000h\n"
          "    call [crt_setmode]\n"
          "    cmp eax, -1\n"
          "    jne .Lmode_done\n"
          ".Lbad_input:\n"
          "    lea rax, [.Lio_unavailable]\n"
          "    mov [crt_getchar], rax\n"
          ".Lmode_done:\n"
          "    mov rsp, rbp\n"
          "    jmp .Lstart\n"
          ".Lio_unavailable:\n"
          "    mov eax, -1\n" // EOF
          "    ret\n", out);
}

// The format pointer gives FASM an absolute address to relocate. An empty
// final fixups section can cause the Windows image loader to reject the PE.
static void pe_footer(FILE *out) {
    // .Lerror receives the numeric code in edx, opcode in ecx and offset in r8.
    fputs(".Lhalt:\n"
          "    sub rsp, 32\n"
          "    xor ecx, ecx\n"
          "    call [crt_exit]\n", out);
    fprintf(out, ".Lwrite_error:\n"
                 "    mov edx, %d\n"
                 ".Lerror:\n"
                 "    cmp edx, %d\n"
                 "    jne .Lerror_location\n"
                 "    xor ecx, ecx\n"
                 "    xor r8d, r8d\n"
                 ".Lerror_location:\n", ERR_WRITE, ERR_WRITE);
    fputs("    mov rsp, rbp\n"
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
