#include "vm.h"
#define CHARLESS_PORTABLE
#include "../runtime/integer.c"

struct VM {
    const Program *program;
    size_t pc;
    OperandStack stack;
    uintptr_t variables[MEMORY_SIZE];
    Heap heap;
    Services io;
    VMStatus status;
    int error;
};

VM *vm_create(const Program *program, int (*read_char)(void), int (*write_char)(int)) {
    VM *vm = calloc(1, sizeof(*vm));
    if (vm) {
        vm_set_program(vm, program);
        vm->io = (Services){calloc, free, read_char, write_char, NULL};
    }
    return vm;
}

void vm_set_program(VM *vm, const Program *program) {
    vm->program = program;
    vm->pc = 0;
    vm->status = program ? VM_RUNNING : VM_HALTED;
    vm->error = 0;
}

void vm_set_output_flush(VM *vm, int (*flush)(void *)) {
    vm->io.flush = flush;
}

void vm_destroy(VM *vm) {
    if (!vm) return;
    while (vm->heap.head) discard(&vm->io, &vm->heap.head, 0);
    for (size_t i = 0; i < MEMORY_SIZE; ++i) free((void *)vm->variables[i]);
    for (size_t i = 0; i < vm->stack.depth; ++i) free((void *)vm->stack.items[i]);
    free(vm->stack.items);
    free(vm);
}

static int execute(VM *vm, const Instruction *ins, size_t *next) {
    int op = ins->opcode;
    uintptr_t arg = (uintptr_t)&vm->heap;
    switch (op) {
        case 10: return write_bytes(&vm->io, (const unsigned char *)ins->data, ins->length);
        case 210: return write_newline(&vm->io);
        case 700: *next = ins->argument; return 0;
        case 500: arg = (uintptr_t)ins->data; break;
        case 510: case 511: arg = (uintptr_t)&vm->variables[ins->argument]; break;
    }
    bool branch = false;
    int err = stack_step(&vm->io, &vm->stack, op, arg,
                         ins->inputs, ins->outputs, &branch);
    if (!err && branch) *next = ins->argument;
    return err;
}

VMStatus vm_step(VM *vm) {
    if (vm->status != VM_RUNNING) return vm->status;
    const Instruction *ins = vm_instruction(vm);
    if (!ins->opcode) return vm->status = VM_HALTED;
    size_t next = vm->pc + 1;
    vm->error = execute(vm, ins, &next);
    if (vm->error) return vm->status = VM_ERROR;
    vm->pc = next;
    return VM_RUNNING;
}

const Instruction *vm_instruction(const VM *vm) {
    return vm->program ? &vm->program->items[vm->pc] : NULL;
}

Diagnostic vm_location(const VM *vm) {
    const Instruction *ins = vm_instruction(vm);
    if (!ins) return (Diagnostic){0};
    return (Diagnostic){vm->error, ins->opcode, ins->position};
}

size_t vm_depth(const VM *vm) {
    return vm->stack.depth;
}

static size_t decimal(const Integer *n, char *buf, size_t size) {
    size_t needed = n && n->len ? n->len + n->negative + 1 : 2;
    if (buf && size >= needed) {
        if (!n || !n->len) *buf++ = '0';
        else {
            if (n->negative) *buf++ = '-';
            for (size_t i = n->len; i; --i) *buf++ = '0' + n->digit[i - 1];
        }
        *buf = 0;
    }
    return needed;
}

size_t vm_stack(const VM *vm, size_t offset, char *buf, size_t size) {
    if (offset >= vm->stack.depth) return 0;
    return decimal((Integer *)vm->stack.items[vm->stack.depth - 1 - offset], buf, size);
}

size_t vm_variable(const VM *vm, size_t id, char *buf, size_t size) {
    if (id >= MEMORY_SIZE) return 0;
    return decimal((Integer *)vm->variables[id], buf, size);
}

size_t vm_block_index(const VM *vm, uint64_t base) {
    size_t index = 0;
    for (const Block *b = vm->heap.head; b; b = b->next, ++index) {
        if (((uint64_t)b->id << 32) == base) return index;
    }
    return SIZE_MAX;
}

uint64_t vm_block(const VM *vm, size_t index, uint32_t *count) {
    const Block *block = vm->heap.head;
    while (block && index--) block = block->next;
    if (!block) return 0;
    *count = block->count;
    return (uint64_t)block->id << 32;
}

size_t vm_cell(const VM *vm, uint64_t address, char *buf, size_t size) {
    for (const Block *b = vm->heap.head; b; b = b->next) {
        if (b->id == address >> 32 && (uint32_t)address < b->count)
            return decimal(b->cells[(uint32_t)address], buf, size);
    }
    return 0;
}
