#ifndef VM_H
#define VM_H

#include "tokenizer.h"
#include "input.h"
#include <stdint.h>

typedef struct VM VM;
typedef enum { VM_RUNNING, VM_HALTED, VM_ERROR } VMStatus;

// A VM borrows a Program until vm_set_program or vm_destroy. Callbacks follow
// the byte/EOF/error contract in input.h for reads and the putchar convention
// for writes. No parse or step error exits the host.
VM *vm_create(const Program *program, int (*read_char)(void), int (*write_char)(int));
// Reset only the instruction cursor and diagnostic. NULL detaches the program
// and leaves a halted VM with no current instruction, also valid at creation.
void vm_set_program(VM *vm, const Program *program);
// Optional flush callback: called with NULL before an output opcode commits.
// Return 0 on success, nonzero on failure; NULL means the sink is unbuffered.
void vm_set_output_flush(VM *vm, int (*flush)(void *));
void vm_destroy(VM *vm);
VMStatus vm_step(VM *vm);
const Instruction *vm_instruction(const VM *vm);
Diagnostic vm_location(const VM *vm);
size_t vm_depth(const VM *vm);

// Decimal snapshots include the sign. Return required bytes including NUL,
// or zero for invalid indices/addresses. A NULL buffer queries the size.
size_t vm_stack(const VM *vm, size_t from_top, char *buffer, size_t size);
size_t vm_variable(const VM *vm, size_t id, char *buffer, size_t size);
size_t vm_cell(const VM *vm, uint64_t address, char *buffer, size_t size);
// Live blocks are newest first. A missing or non-base address returns SIZE_MAX.
size_t vm_block_index(const VM *vm, uint64_t base);
uint64_t vm_block(const VM *vm, size_t index, uint32_t *count);

#endif
