#include "asm_header.h"

#ifdef CHARLESS_PE64
#include "../../windows/pe64.h"
#else
#include <signal.h>
#include "../../runtime/linux_input.h"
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
    fputs(".Linteger:\n", out);
    for (size_t i = 0; i < sizeof code; ++i) {
        if (i % 16 == 0) fprintf(out, "    %s ", directive);
        fprintf(out, "%u%c", (unsigned)code[i],
                (i % 16 == 15 || i + 1 == sizeof code) ? '\n' : ',');
    }
}

// rcx carries a literal or variable address, or the heap state. The runtime
// owns the operand stack and returns a signed branch/error indication.
void emit_integer(FILE *out, const Instruction *ins) {
    int opcode = ins->opcode;
    if (opcode == 30 || opcode == 102 || opcode == 800 ||
        (opcode >= 520 && opcode <= 524))
        fputs("    lea rcx, [rip + heap_state]\n", out);
    fprintf(out, "    lea rdi, [rip + numeric_api]\n"
                 "    mov esi, %d\n"
                 "    lea rdx, [rip + operand_state]\n"
                 "    mov r8d, %u\n"
                 "    mov r9, %zu\n"
                 "    call .Linteger\n"
                 "    mov edx, eax\n"
                 "    mov ecx, %d\n"
                 "    mov r8, %zu\n"
                 "    test eax, eax\n"
                 "    jg .Lerror\n", opcode, ins->inputs,
                 opcode == 10 ? ins->length : (size_t)ins->outputs, opcode, ins->position);
}

void asm_header(FILE *out) {
#ifdef CHARLESS_PE64
    pe_header(out);
#else
    fprintf(out, ".intel_syntax noprefix\n.globl main\n.data\n"
                 "memory: .zero %d\n", MEMORY_SIZE * 8);
    fprintf(out, "numeric_api: .quad calloc, free, 0, putchar, fflush, input_state, read, tcgetattr\n"
                 "diagnostic_api: .quad fstat, fcntl, getrlimit, lseek, write\n"
                 "operand_state: .zero 24\n"
                 "heap_state: .zero 1040\n"
                 "input_state: .zero %zu\n"
                 ".text\n", sizeof(LinuxInput));
#endif
    integer_runtime(out);
#ifdef CHARLESS_PE64
    fputs(".Lstart:\n", out);
#else
    fputs("main:\n"
          "    push rbp\n"
          "    mov rbp, rsp\n", out);
    // Like 63 72, turn broken pipes and file-size-limit writes into errors
    // reported by putchar/fflush, rather than terminating with a signal.
    fprintf(out, "    mov edi, %d\n"
                 "    mov esi, 1\n"
                 "    call signal@PLT\n"
                 "    cmp rax, -1\n"
                 "    je .Lwrite_error\n"
                 "    mov edi, %d\n"
                 "    mov esi, 1\n"
                 "    call signal@PLT\n"
                 "    cmp rax, -1\n"
                 "    je .Lwrite_error\n",
            SIGPIPE, SIGXFSZ);
#endif
}

void asm_footer(FILE *out_file) {
#ifdef CHARLESS_PE64
    pe_footer(out_file);
#else
    // All output instructions have already flushed before reaching HALT.
    fputs(".Lhalt:\n"
          "    xor eax, eax\n"
          "    pop rbp\n"
          "    ret\n", out_file);

    // Output sink errors are stream-level diagnostics, just as in the REPL.
    fprintf(out_file, ".Lwrite_error:\n"
                      "    mov edx, %d\n"
                      ".Lerror:\n"
                      "    cmp edx, %d\n"
                      "    jne .Lerror_location\n"
                      "    xor ecx, ecx\n"
                      "    xor r8d, r8d\n"
                      ".Lerror_location:\n",
            ERR_WRITE, ERR_WRITE);
    fputs("    mov r9d, ecx\n"
          "    mov rcx, r8\n"
          "    mov r8d, edx\n"
          "    xor edx, edx\n"
          "    mov esi, -1\n"
          "    lea rdi, [rip + diagnostic_api]\n"
          "    call .Linteger\n"
          "    mov eax, 1\n"
          "    pop rbp\n"
          "    ret\n", out_file);
#endif
}
